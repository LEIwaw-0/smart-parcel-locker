#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "mbedtls/base64.h"
#include "audio.h"
#include "config.h"
#include "dialog.h"
#include "tts.h"
#include "asr.h"
#include "uart.h"
#include "wifi.h"

static const char *TAG = "app";

static void play_tone(int freq_hz, int dur_ms)
{
    int n = AUDIO_SAMPLE_RATE * dur_ms / 1000;
    int16_t *buf = (int16_t *)malloc(n * sizeof(int16_t));
    if (!buf) return;
    for (int i = 0; i < n; i++) {
        buf[i] = (int16_t)(28000.0 * sin(2.0 * M_PI * freq_hz * i / AUDIO_SAMPLE_RATE));
    }
    audio_play(buf, n);
    free(buf);
    vTaskDelay(pdMS_TO_TICKS(dur_ms + 200));
}

static void capture_test(int dur_ms)
{
    int n = AUDIO_SAMPLE_RATE * dur_ms / 1000;
    int16_t *buf = (int16_t *)malloc(n * sizeof(int16_t));
    if (!buf) return;
    int got = audio_capture(buf, n, dur_ms + 2000);
    int32_t maxv = 0, sum = 0;
    for (int i = 0; i < got; i++) {
        int v = buf[i]; if (v < 0) v = -v;
        if (v > maxv) maxv = v;
        sum += v;
    }
    ESP_LOGI(TAG, "mic: read %d samples, max=%ld avg=%ld",
             got, (long)maxv, got ? (long)(sum / got) : 0);
    free(buf);
}

/* 对话跑在独立任务里，给足栈（16KB）：
 * app_main 默认栈只有 3584 字节，asr_init/鉴权里的大数组会撑爆。 */
static void dialog_task(void *arg)
{
    (void)arg;
    dialog_init();
    for (;;) {
        dialog_once();
        /* 不要在这里睡：以前睡 2 秒，用户一听完提示就接话，那 2 秒里说的话全被丢掉，
         * 表现为「说完提示没反应，得再喊一遍」。 */
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void tts_test_task(void *arg)
{
    (void)arg;
    dialog_init();   /* audio + wifi + sntp + tts_init（含播放回调） */
    for (;;) {
        ESP_LOGI(TAG, "tts test: speak fixed sentence ...");
        tts_speak("你好，我是快递柜语音助手。");
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

static void known_wav_asr_cb(const char *text)
{
    ESP_LOGI(TAG, "known-wav ASR RESULT: [%s]", text ? text : "(null)");
}

/* 已知 WAV 自测：把烧进 flash 的 16kHz PCM（「你好你好」）原样发给讯飞 ASR。
 * 这段音频在 PC 上已验证能被讯飞正确识别，所以：
 *   识别成功 → 发送链路没问题 → 问题在麦克风采集
 *   识别失败 → 发送链路有问题 → 逐字节对比帧格式 */
static void known_wav_test_task(void *arg)
{
    (void)arg;
    dialog_init();   /* audio + wifi + sntp + tts_init */

    extern const uint8_t _binary_test_pcm_bin_start[];
    extern const uint8_t _binary_test_pcm_bin_end[];
    size_t bytes = (size_t)(_binary_test_pcm_bin_end - _binary_test_pcm_bin_start);
    int nsamp = (int)(bytes / 2);
    ESP_LOGI(TAG, "known-wav: %d samples (%d bytes, %.2f s)",
             nsamp, (int)bytes, (double)nsamp / 16000.0);

    for (;;) {
        ESP_LOGI(TAG, "known-wav: sending to xfyun ASR ...");
        asr_init(XF_APP_ID, XF_API_KEY, XF_API_SECRET, known_wav_asr_cb);

        const int16_t *pcm = (const int16_t *)_binary_test_pcm_bin_start;
        for (int i = 0; i < nsamp; i += 1600) {
            int n = nsamp - i;
            if (n > 1600) n = 1600;
            asr_send_audio(pcm + i, n);
            vTaskDelay(pdMS_TO_TICKS(40));
        }
        asr_stop(5000);
        ESP_LOGI(TAG, "known-wav: round done");
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

/* WS 回显测试：把同一段 PCM 用同样的帧格式发到 PC 的回显服务器，
 * 由服务器抓原始字节，和 Python 客户端发的做对比。 */
static void echo_test_task(void *arg)
{
    (void)arg;
    wifi_connect();
    for (int i = 0; i < 2000 && !wifi_is_connected(); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGI(TAG, "echo test: wifi %s", wifi_is_connected() ? "ok" : "FAIL");

    extern const uint8_t _binary_test_pcm_bin_start[];
    extern const uint8_t _binary_test_pcm_bin_end[];
    int nsamp = (int)((_binary_test_pcm_bin_end - _binary_test_pcm_bin_start) / 2);

    for (;;) {
        ESP_LOGI(TAG, "echo test: sending to PC echo server ...");
        asr_test_echo(ECHO_HOST, ECHO_PORT,
                      (const int16_t *)_binary_test_pcm_bin_start, nsamp);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

/* 音色试听：轮流用不同 vcn 念同一句话，听哪个顺耳 */
static void voice_test_task(void *arg)
{
    (void)arg;
    static const char *voices[] = {
        "xiaoyan", "xiaoyu", "xiaomei", "xiaolin", "xiaofeng",
        "xiaoxin", "xiaokun", "aisjiuxu", "x4_yezi", "x4_ziyu",
    };
    dialog_init();
    for (;;) {
        for (size_t i = 0; i < sizeof(voices) / sizeof(voices[0]); i++) {
            ESP_LOGI(TAG, "======== voice test: %s ========", voices[i]);
            tts_set_voice(voices[i]);
            tts_speak("你好，我是快递柜语音助手小樱。");
            vTaskDelay(pdMS_TO_TICKS(1500));
        }
    }
}

/* UART 联调自测：只验 ESP32 <-> STM32 的行协议，不连 WiFi、不开麦克风。
 * 开机发一条 CODE:<UART_TEST_CODE>（见 config.h），只发一次，避免反复开门：
 *   收到 FAIL   → 链路通、STM32 在做核对（默认码"000000"走这条）
 *   收到 OK:n   → 码真存在、第 n 号格口已开（双向协议全通）
 *   一直没回复  → 查接线（GPIO17→PA3、PA2→GPIO18、共地），或 STM32 没烧新固件 */
static void uart_test_task(void *arg)
{
    (void)arg;
    uart_init();
    vTaskDelay(pdMS_TO_TICKS(500));

    char cmd[24];
    snprintf(cmd, sizeof(cmd), "CODE:%s", UART_TEST_CODE);
    uart_rx_flush();
    uart_send_line(cmd);
    ESP_LOGI(TAG, "uart test: sent %s", cmd);

    char resp[64];
    int n = uart_read_line(resp, sizeof(resp), 4000);
    if (n > 0) {
        ESP_LOGI(TAG, "uart test: reply(%d) [%s]", n, resp);
    } else {
        ESP_LOGW(TAG, "uart test: NO REPLY (check wiring / STM32 firmware)");
    }

    for (;;) vTaskDelay(pdMS_TO_TICKS(10000));   /* 只测一次，防止反复开门 */
}

void app_main(void)
{
#if APP_MODE == 1
    ESP_LOGI(TAG, "=== dialog mode ===");
    xTaskCreate(dialog_task, "dialog", 24576, NULL, 5, NULL);
#elif APP_MODE == 2
    /* 回放自检：录 2 秒 → 立刻从喇叭播出来。听回放判断麦克风音质。 */
    ESP_LOGI(TAG, "=== loopback mode: speak 2s, hear it back ===");
    audio_init();
    static int16_t lbuf[AUDIO_SAMPLE_RATE * 2];
    for (;;) {
        ESP_LOGI(TAG, "recording 2s ...");
        int got = audio_capture(lbuf, AUDIO_SAMPLE_RATE * 2, 3000);
        ESP_LOGI(TAG, "playing back %d samples ...", got);
        if (got > 0) {
            audio_start_tx();
            audio_play(lbuf, got);
            audio_stop_tx();
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#elif APP_MODE == 3
    /* 音频转储：录 1 秒，PCM 以 base64 打到串口，PC 端还原 WAV 用讯飞 API 直接测 */
    ESP_LOGI(TAG, "=== audio dump mode ===");
    audio_init();
    static int16_t dbuf[AUDIO_SAMPLE_RATE * 2];
    for (;;) {
        ESP_LOGI(TAG, "===== DUMP BEGIN =====");
        int got = audio_capture(dbuf, AUDIO_SAMPLE_RATE * 2, 3000);
        ESP_LOGI(TAG, "dump samples=%d", got);
        if (got > 0) {
            size_t blen = (size_t)got * 2;
            size_t b64cap = blen * 2 + 8;
            char *b64 = (char *)malloc(b64cap);
            if (b64) {
                size_t olen = 0;
                if (mbedtls_base64_encode((unsigned char *)b64, b64cap, &olen,
                                          (const unsigned char *)dbuf, blen) == 0) {
                    for (size_t i = 0; i < olen; i += 180) {
                        ESP_LOGI(TAG, "D%.180s", b64 + i);
                    }
                }
                free(b64);
            }
        }
        ESP_LOGI(TAG, "===== DUMP END =====");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
#elif APP_MODE == 4
    /* TTS 单独测试：连 WiFi + 校时后，直接把固定文字发给讯飞 TTS 并播放。
     * 跑在独立任务里（app_main 里跑会触发 vTaskGenericNotifyGiveFromISR 断言）。 */
    ESP_LOGI(TAG, "=== tts test mode ===");
    xTaskCreate(tts_test_task, "tts_test", 24576, NULL, 5, NULL);
#elif APP_MODE == 5
    /* 已知 WAV 自测：绕过麦克风，把 flash 里的 PCM 直接发给讯飞 ASR */
    ESP_LOGI(TAG, "=== known-wav asr test ===");
    xTaskCreate(known_wav_test_task, "kwt", 24576, NULL, 5, NULL);
#elif APP_MODE == 6
    /* WS 回显测试：连 PC 的明文回显服务器，发同样的帧，抓原始字节对比 */
    ESP_LOGI(TAG, "=== ws echo test ===");
    xTaskCreate(echo_test_task, "echo", 24576, NULL, 5, NULL);
#elif APP_MODE == 7
    /* 音色试听：轮流用不同 vcn 念同一句话 */
    ESP_LOGI(TAG, "=== voice test mode ===");
    xTaskCreate(voice_test_task, "voice_test", 24576, NULL, 5, NULL);
#elif APP_MODE == 8
    /* UART 联调：只验 ESP32 <-> STM32 的 CODE:/OK: 协议 */
    ESP_LOGI(TAG, "=== uart co-op test mode ===");
    xTaskCreate(uart_test_task, "uart_test", 4096, NULL, 5, NULL);
#else
    ESP_LOGI(TAG, "=== audio self-test start ===");
    audio_init();

    ESP_LOGI(TAG, "playing 1kHz tone 0.5s (short beep) ...");
    play_tone(1000, 500);
    audio_stop_tx();

    ESP_LOGI(TAG, "loop: capture 1s per round (speak, watch max change) ...");
    for (;;) {
        capture_test(1000);
    }
#endif
}
