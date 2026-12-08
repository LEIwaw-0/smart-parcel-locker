#include "audio.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

static const char *TAG = "audio";

/* 接线：INMP441 -> 4/5/6，MAX98357A -> 7/8/9 */
#define MIC_BCLK_IO    4
#define MIC_WS_IO      5
#define MIC_DIN_IO     6
#define DAC_BCLK_IO    7
#define DAC_WS_IO      8
#define DAC_DOUT_IO    9

static i2s_chan_handle_t rx_chan = NULL;   /* 麦克风 */
static i2s_chan_handle_t tx_chan = NULL;   /* 喇叭 */
static bool tx_on = false;

void audio_init(void)
{
    /* 麦克风（I2S0，主模式，RX）
     * INMP441 是 24 位 I2S 麦克风，数据左对齐；用 32 位槽读，再右移 16 位 */
    i2s_chan_config_t rx_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&rx_cfg, NULL, &rx_chan));   /* tx=NULL, rx=&rx_chan */
    i2s_std_slot_config_t rx_slot =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO);
    rx_slot.slot_mask = I2S_STD_SLOT_LEFT;   /* 只读左声道，避免右声道空数据造成 [mic,0,mic,0] 交替 */

    i2s_std_config_t rx_std = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = rx_slot,
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = MIC_BCLK_IO,
            .ws   = MIC_WS_IO,
            .dout = I2S_GPIO_UNUSED,
            .din  = MIC_DIN_IO,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx_chan, &rx_std));
    ESP_ERROR_CHECK(i2s_channel_enable(rx_chan));

    /* 喇叭（I2S1，主模式，TX） */
    i2s_chan_config_t tx_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    /* DMA 缓冲从默认 6×240(=90ms) 加到 8×512(=256ms)：
     * 播放不吃 CPU，但 WiFi/TLS 突发会抢总线，90ms 撑不住就会断流——听感就是「口吃」。 */
    tx_cfg.dma_desc_num  = 12;    /* 12×512 = 384ms 硬缓冲：WiFi 突发抢 CPU 也不至于断 */
    tx_cfg.dma_frame_num = 512;
    /* 关键：DMA 没数据时不要循环重放最后一块缓冲，而是清成静音。
     * 不开的话，收尾阶段 DMA 会把最后一段音频反复播 → 听感是"最后一个字卡死"，
     * 而且这段残留会在下一次 i2s_channel_enable 时又被吐出来（表现为
     * "重新唤醒时才冒出上一句的尾巴"）。 */
    tx_cfg.auto_clear = true;
    ESP_ERROR_CHECK(i2s_new_channel(&tx_cfg, &tx_chan, NULL));   /* tx=&tx_chan, rx=NULL */
    i2s_std_config_t tx_std = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = DAC_BCLK_IO,
            .ws   = DAC_WS_IO,
            .dout = DAC_DOUT_IO,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_chan, &tx_std));
    ESP_ERROR_CHECK(i2s_channel_enable(tx_chan));
    tx_on = true;

    ESP_LOGI(TAG, "audio init done");
}

static int audio_capture_raw(int16_t *buf, int samples, int timeout_ms)
{
    if (!rx_chan || samples <= 0) return 0;

    /* I2S DMA 临时缓冲必须放内部 RAM；但内部 RAM 小，所以切成小块循环读，
     * 避免一次性要 128KB 内部 RAM 分配失败。 */
    const int CHUNK = 4000;   /* 16KB 内部 RAM */
    int32_t *tmp = (int32_t *)heap_caps_malloc((size_t)CHUNK * sizeof(int32_t),
                                               MALLOC_CAP_INTERNAL);
    if (!tmp) return 0;

    int total = 0;
    while (total < samples) {
        int want = samples - total;
        if (want > CHUNK) want = CHUNK;
        size_t bytes_read = 0;
        i2s_channel_read(rx_chan, tmp, (size_t)want * sizeof(int32_t), &bytes_read, timeout_ms);
        int n = (int)(bytes_read / sizeof(int32_t));
        for (int i = 0; i < n; i++) {
            buf[total + i] = (int16_t)(tmp[i] >> 16);
        }
        total += n;
        if (n < want) break;   /* 超时/数据不足，结束 */
    }
    free(tmp);
    return total;
}

/* ================= 常驻采集：PSRAM 环形缓冲 =================
 * 麦克风由 audio_rx 任务一直读，数据进环形缓冲；对话逻辑用 audio_capture()
 * 从缓冲取。这样 ASR/TTS 期间的声音也不会丢，用户随时说话都能被听到。 */
#define RX_RING_SAMPLES (320 * 1024)   /* 20 秒 @16kHz，640KB PSRAM */

static int16_t *s_rx_ring = NULL;
static size_t s_rx_head = 0, s_rx_tail = 0;

/* 插话那一刻的麦克风写入位置：下一轮录音从这儿开始，别把用户打断时的前半句丢掉 */
static volatile size_t s_barge_mark = 0;
static volatile bool   s_barge_mark_valid = false;
static SemaphoreHandle_t s_rx_lock = NULL;

static void audio_rx_task(void *arg)
{
    (void)arg;
    static int16_t buf[1600];   /* 静态，避免 3.2KB 占用任务栈 */
    for (;;) {
        int n = audio_capture_raw(buf, 1600, 500);
        if (n > 0 && s_rx_ring) {
            xSemaphoreTake(s_rx_lock, portMAX_DELAY);
            for (int i = 0; i < n; i++) {
                s_rx_ring[s_rx_head] = buf[i];
                s_rx_head = (s_rx_head + 1) % RX_RING_SAMPLES;
            }
            xSemaphoreGive(s_rx_lock);
        }
        vTaskDelay(1);
    }
}

void audio_rx_start(void)
{
    if (!s_rx_ring) {
        s_rx_ring = (int16_t *)heap_caps_malloc((size_t)RX_RING_SAMPLES * sizeof(int16_t),
                                                MALLOC_CAP_SPIRAM);
        if (!s_rx_ring) {
            ESP_LOGE(TAG, "rx ring alloc fail");
            return;
        }
    }
    if (!s_rx_lock) s_rx_lock = xSemaphoreCreateMutex();
    if (!s_rx_lock) return;

    s_rx_head = 0;
    s_rx_tail = 0;
    xTaskCreate(audio_rx_task, "audio_rx", 8192, NULL, 7, NULL);
    ESP_LOGI(TAG, "continuous rx started (%d samples = %.0f s ring)",
             RX_RING_SAMPLES, (double)RX_RING_SAMPLES / AUDIO_SAMPLE_RATE);
}

void audio_rx_flush(void)
{
    if (!s_rx_ring) return;
    xSemaphoreTake(s_rx_lock, portMAX_DELAY);
    s_rx_tail = s_rx_head;   /* 丢弃积压的旧音频 */
    xSemaphoreGive(s_rx_lock);
}

/* 取当前写入位置：先记住它，做完耗时的事（比如 ASR 的 TLS 握手）再 set_tail，
 * 就能「丢掉握手之前的旧音频（自己的 TTS 尾音），保留握手期间用户说的话」。 */
size_t audio_rx_mark(void)
{
    size_t m;
    if (!s_rx_ring) return 0;
    xSemaphoreTake(s_rx_lock, portMAX_DELAY);
    m = s_rx_head;
    xSemaphoreGive(s_rx_lock);
    return m;
}

void audio_rx_set_tail(size_t mark)
{
    if (!s_rx_ring) return;
    xSemaphoreTake(s_rx_lock, portMAX_DELAY);
    s_rx_tail = mark % RX_RING_SAMPLES;
    xSemaphoreGive(s_rx_lock);
}

/* 从环形缓冲取样本（阻塞到取满或超时） */
int audio_capture(int16_t *buf, int samples, int timeout_ms)
{
    if (!s_rx_ring) return 0;

    int total = 0;
    int waited = 0;
    while (total < samples) {
        size_t avail;
        xSemaphoreTake(s_rx_lock, portMAX_DELAY);
        avail = (s_rx_head + RX_RING_SAMPLES - s_rx_tail) % RX_RING_SAMPLES;
        if (avail > 0) {
            int n = samples - total;
            if ((size_t)n > avail) n = (int)avail;
            for (int i = 0; i < n; i++) {
                buf[total + i] = s_rx_ring[s_rx_tail];
                s_rx_tail = (s_rx_tail + 1) % RX_RING_SAMPLES;
            }
            total += n;
        }
        xSemaphoreGive(s_rx_lock);

        if (total >= samples) break;
        vTaskDelay(pdMS_TO_TICKS(10));
        waited += 10;
        if (waited >= timeout_ms) break;
    }
    return total;
}

int audio_play(const int16_t *pcm, int samples)
{
    if (!tx_chan) return 0;
    size_t bytes_written = 0;
    i2s_channel_write(tx_chan, pcm, (size_t)samples * sizeof(int16_t), &bytes_written, 5000);
    return (int)(bytes_written / sizeof(int16_t));
}

void audio_stop_tx(void)
{
    if (tx_chan && tx_on) {
        i2s_channel_disable(tx_chan);
        tx_on = false;
    }
}

void audio_start_tx(void)
{
    if (tx_chan && !tx_on) {
        i2s_channel_enable(tx_chan);
        tx_on = true;
    }
}

void audio_beep(int freq_hz, int dur_ms)
{
    if (!tx_chan || dur_ms <= 0) return;
    audio_start_tx();
    int n = AUDIO_SAMPLE_RATE * dur_ms / 1000;
    int16_t *buf = (int16_t *)malloc((size_t)n * sizeof(int16_t));
    if (!buf) { audio_stop_tx(); return; }
    for (int i = 0; i < n; i++) {
        /* 振幅 9000（约 27%），短促提示音，避免功放大电流触发欠压 */
        buf[i] = (int16_t)(9000.0 * sin(2.0 * M_PI * freq_hz * i / AUDIO_SAMPLE_RATE));
    }
    i2s_channel_write(tx_chan, buf, (size_t)n * sizeof(int16_t), NULL, 5000);
    vTaskDelay(pdMS_TO_TICKS(dur_ms + 20));   /* 等它播完，否则被截断 */
    free(buf);
    audio_stop_tx();   /* 关键：播完立刻关，否则 I2S 循环最后一帧 → 持续"滴" */
}

/* ================= 流式播放：PSRAM 环形缓冲 + 播放任务 =================
 * TTS 每收到一帧就 audio_pb_push() 进来；播放任务持续喂 I2S，
 * 缓冲空时写静音（不断流、无爆音），因此能「边收边播」。 */

#define PB_RING_SAMPLES  (512 * 1024)   /* 1MB PSRAM，约 32 秒 @16kHz */

static int16_t *s_pb_ring = NULL;
static size_t s_pb_head = 0, s_pb_tail = 0;
static SemaphoreHandle_t s_pb_lock = NULL;
static volatile bool s_pb_run = false;
static volatile bool s_pb_started = false;   /* 播放任务是否已起来（预缓冲期间为 false） */
static volatile bool s_pb_drain = false;     /* 收尾灌静音阶段：这时的"空"不算 underrun */
static volatile int  s_pb_underrun = 0;      /* 缓冲空、被迫写静音的次数（诊断口吃用） */
static volatile int  s_pb_late = 0;          /* 写 DMA 被拖太久（>60ms）的次数：真·断流 */
static volatile int  s_pb_late_ms = 0;       /* 被拖最长的一次（毫秒） */

static void audio_pb_task(void *arg)
{
    (void)arg;
    int16_t chunk[512];
    while (s_pb_run) {
        size_t avail;
        xSemaphoreTake(s_pb_lock, portMAX_DELAY);
        avail = (s_pb_head + PB_RING_SAMPLES - s_pb_tail) % PB_RING_SAMPLES;
        xSemaphoreGive(s_pb_lock);

        if (avail == 0) {
            /* 缓冲空：输出静音，保持 I2S 时钟不停（避免爆音） */
            if (!s_pb_drain) s_pb_underrun++;   /* 收尾阶段故意灌的静音不算卡顿 */
            memset(chunk, 0, sizeof(chunk));
            size_t w = 0;
            i2s_channel_write(tx_chan, chunk, 256 * sizeof(int16_t), &w, 1000);
            continue;
        }

        int n = avail > 512 ? 512 : (int)avail;
        xSemaphoreTake(s_pb_lock, portMAX_DELAY);
        for (int i = 0; i < n; i++) {
            chunk[i] = s_pb_ring[s_pb_tail];
            s_pb_tail = (s_pb_tail + 1) % PB_RING_SAMPLES;
        }
        xSemaphoreGive(s_pb_lock);

        size_t w = 0;
        int64_t t0 = esp_timer_get_time();
        i2s_channel_write(tx_chan, chunk, (size_t)n * sizeof(int16_t), &w, 1000);
        /* 一次写 512 样本本该 ~32ms。明显更长说明 DMA 已空、被 CPU 抢占，
         * 这段就是听感上的"嗑"——环形缓冲再满也看不出来。 */
        int dt = (int)((esp_timer_get_time() - t0) / 1000);
        if (dt > 60) {
            if (!s_pb_drain) s_pb_late++;
            if (dt > s_pb_late_ms) s_pb_late_ms = dt;
        }
    }
    vTaskDelete(NULL);
}

void audio_pb_begin(void)
{
    if (!s_pb_ring) {
        s_pb_ring = (int16_t *)heap_caps_malloc(PB_RING_SAMPLES * sizeof(int16_t),
                                                MALLOC_CAP_SPIRAM);
        if (!s_pb_ring) {
            ESP_LOGE(TAG, "pb ring alloc fail");
            return;
        }
    }
    if (!s_pb_lock) s_pb_lock = xSemaphoreCreateMutex();
    if (!s_pb_lock) return;

    s_pb_head = 0;
    s_pb_tail = 0;
    s_pb_run = true;
    s_pb_started = false;
    s_pb_drain = false;
    s_pb_underrun = 0;
    s_pb_late = 0;
    s_pb_late_ms = 0;
    audio_start_tx();
    /* 注意：这里只准备缓冲、开 I2S，不立刻建播放任务。
     * 让调用方先攒一点预缓冲（audio_pb_start 再起任务），
     * 否则第一帧刚到就开播、第二帧还在路上，中间就插静音听成「口吃」。 */
}

void audio_pb_start(void)
{
    if (!s_pb_run || s_pb_started) return;
    s_pb_started = true;
    xTaskCreate(audio_pb_task, "audio_pb", 4096, NULL, 10, NULL);
}

int audio_pb_underruns(void)
{
    return s_pb_underrun;
}

/* 写 DMA 被拖 >60ms 的次数 / 最长一次（毫秒）。这两个才是"真卡顿"指标。 */
int audio_pb_late_count(void)
{
    return s_pb_late;
}

int audio_pb_late_ms(void)
{
    return s_pb_late_ms;
}

void audio_pb_push(const int16_t *pcm, int n)
{
    if (!s_pb_ring || !s_pb_run) return;
    xSemaphoreTake(s_pb_lock, portMAX_DELAY);
    for (int i = 0; i < n; i++) {
        s_pb_ring[s_pb_head] = pcm[i];
        s_pb_head = (s_pb_head + 1) % PB_RING_SAMPLES;
    }
    xSemaphoreGive(s_pb_lock);
}

void audio_pb_end(void)
{
    if (!s_pb_run) return;
    if (!s_pb_started) {            /* 一个样本都没攒够就直接收尾 */
        s_pb_run = false;
        audio_stop_tx();
        return;
    }
    /* 等缓冲播完（最多 20 秒） */
    for (int t = 0; t < 2000; t++) {
        size_t avail;
        xSemaphoreTake(s_pb_lock, portMAX_DELAY);
        avail = (s_pb_head + PB_RING_SAMPLES - s_pb_tail) % PB_RING_SAMPLES;
        xSemaphoreGive(s_pb_lock);
        if (avail == 0) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    /* 关键顺序：先让播放任务继续跑并写静音，把 I2S DMA 里的最后一段音频冲出去；
     * 如果先停任务再等待，DMA 断流会循环重复最后一段，听起来像「卡住/拖尾」。
     * 等待必须 > DMA 深度：12×512 帧 = 384ms，取 600ms 留余量。
     * （以前是 300ms < 384ms，于是最后一个字会被截断/重放。） */
    s_pb_drain = true;              /* 这段静音是故意的，不计入 underrun */
    vTaskDelay(pdMS_TO_TICKS(500));
    s_pb_run = false;
    vTaskDelay(pdMS_TO_TICKS(100));   /* 让播放任务退出 */
    audio_stop_tx();
    s_pb_drain = false;
}

/* 立即停播：丢掉环里没播的音频、马上关 I2S。插话打断用，不做 DMA 冲刷。 */
void audio_pb_abort(void)
{
    if (!s_pb_run) return;
    if (s_pb_lock) {
        xSemaphoreTake(s_pb_lock, portMAX_DELAY);
        s_pb_tail = s_pb_head;      /* 丢掉未播数据 */
        xSemaphoreGive(s_pb_lock);
    }
    s_pb_run = false;
    vTaskDelay(pdMS_TO_TICKS(40));  /* 等播放任务从 i2s_channel_write 返回 */
    audio_stop_tx();
    s_pb_started = false;
}

/* ===================== 插话检测（barge-in） ===================== */
/* 在 TTS 播放期间调用：从麦克风环里取数据算 RMS，用「回声基线」做自适应判决。
 *   - 基线 echo = 播放期间 RMS 的滑动平均（基本就是喇叭自己的声音）
 *   - 判决：rms 比基线高出 1.9 倍、且绝对值过 350、且峰值过 1200，连续 3 块（~50ms）
 * 前 400ms 不判决，让基线先收敛。 */
static volatile bool s_barge_en   = false;
static volatile bool s_barge_hit  = false;
static TaskHandle_t  s_barge_task = NULL;

static void barge_task(void *arg)
{
    (void)arg;
    int16_t buf[256];               /* 16ms @16k */
    float echo = 0.0f;
    int   hit_blocks = 0;
    int64_t t0 = esp_timer_get_time();

    while (s_barge_en) {
        int n = audio_capture(buf, 256, 60);
        if (n <= 0) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }

        int64_t sum = 0;
        int peak = 0;
        for (int i = 0; i < n; i++) {
            int v = buf[i];
            int a = v < 0 ? -v : v;
            if (a > peak) peak = a;
            sum += (int32_t)v * v;
        }
        int rms = (int)(sqrt((double)sum / (double)n));

        if (echo == 0.0f) echo = (float)rms;
        echo = echo * 0.85f + (float)rms * 0.15f;     /* 慢速跟随（≈几十毫秒） */

        /* 标定用：打印回声底噪（默认关闭，开 1 会每 160ms 刷一行，本身也影响实时性） */
#define BARGE_DBG 0
#if BARGE_DBG
        {
            static int dbg_cnt;
            if (++dbg_cnt >= 10) {
                dbg_cnt = 0;
                ESP_LOGI(TAG, "barge dbg: rms=%d peak=%d echo=%d", rms, peak, (int)echo);
            }
        }
#endif

        bool warm = (esp_timer_get_time() - t0) > 400000;   /* 前 400ms 不判 */
        bool loud = (rms > 350) && (peak > 1200) && (rms > (int)(echo * 1.9f));

        if (warm && loud) {
            if (++hit_blocks >= 3) {
                ESP_LOGI(TAG, "barge-in! rms=%d peak=%d echo=%d", rms, peak, (int)echo);
                s_barge_mark = s_rx_head;       /* 从"开始打断"这刻起保留音频 */
                s_barge_mark_valid = true;
                s_barge_hit = true;
                audio_pb_abort();
                break;
            }
        } else {
            hit_blocks = 0;
        }
    }
    s_barge_task = NULL;
    vTaskDelete(NULL);
}

void audio_barge_watch_start(void)
{
    if (s_barge_task || !s_pb_run) return;
    s_barge_en  = true;
    s_barge_hit = false;
    xTaskCreate(barge_task, "barge", 3072, NULL, 5, &s_barge_task);
}

void audio_barge_watch_stop(void)
{
    if (!s_barge_en) return;
    s_barge_en = false;
    for (int i = 0; i < 30 && s_barge_task; i++) vTaskDelay(pdMS_TO_TICKS(10));
}

bool audio_barge_hit(void)
{
    bool v = s_barge_hit;
    s_barge_hit = false;
    return v;
}

/* 取一次"插话起点"标记（读到即清）。下一轮录音应从它开始，才能保住打断时的前半句。 */
bool audio_barge_mark_get(size_t *out)
{
    if (!s_barge_mark_valid || !out) return false;
    *out = s_barge_mark;
    s_barge_mark_valid = false;
    return true;
}
