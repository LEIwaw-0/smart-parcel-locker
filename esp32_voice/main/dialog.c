#include "dialog.h"
#include "config.h"
#include "audio.h"
#include "wifi.h"
#include "asr.h"
#include "llm.h"
#include "tts.h"
#include "uart.h"
#include "weather.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

static const char *TAG = "dialog";

/* SNTP 校时：ESP32-S3 没有 RTC 电池，不校时的话 time() 是 1970，
 * 而讯飞鉴权签名里的 date 必须是当前时间，否则握手被拒（Sec-WebSocket-Accept not found）。 */
static bool sntp_sync(void)
{
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_setservername(1, "cn.pool.ntp.org");
    esp_sntp_init();

    time_t now = 0;
    for (int i = 0; i < 150; i++) {   /* 最多等 15 秒 */
        vTaskDelay(pdMS_TO_TICKS(100));
        time(&now);
        if (now > 1600000000) break;  /* 大于 2020-09 视为成功 */
    }
    struct tm t;
    gmtime_r(&now, &t);
    ESP_LOGI(TAG, "sntp: %04d-%02d-%02d %02d:%02d:%02d (%s)",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
             t.tm_hour, t.tm_min, t.tm_sec,
             now > 1600000000 ? "OK" : "FAIL");
    return now > 1600000000;
}

#define RECORD_SECONDS   8
#define CHUNK_SAMPLES    1600    /* 100ms @16kHz */

static char s_asr_text[1024];
static bool s_asr_done = false;

static void on_asr_result(const char *text)
{
    strncpy(s_asr_text, text, sizeof(s_asr_text) - 1);
    s_asr_text[sizeof(s_asr_text) - 1] = 0;
    s_asr_done = true;
    ESP_LOGI(TAG, "ASR: %s", text);
}

static void on_tts_audio(const int16_t *pcm, int samples)
{
    audio_play(pcm, samples);
}

/* 中文数字 → 数字（支持 零一二三…九 和 〇幺两叁肆伍陆柒捌玖） */
static int cn_digit(const char *p)
{
    static const char *cn[] = {"零", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    static const char *alt[] = {"〇", "幺", "两", "叁", "肆", "伍", "陆", "柒", "捌", "玖"};
    for (int i = 0; i < 10; i++) {
        if (strncmp(p, cn[i], 3) == 0) return i;
        if (strncmp(p, alt[i], 3) == 0) return i;
    }
    return -1;
}

/* 从文本里抠出 6 位取件码：优先阿拉伯数字，其次中文数字序列。
 * 讯飞可能把 123456 识别成「一二三四五六」，也可能插空格逗号（「123 456」），都要认。 */
static bool extract_code(const char *text, char code_out[7])
{
    /* 1) 阿拉伯数字，允许数字之间夹空格/逗号/顿号/点 */
    int n = 0;
    for (const char *p = text; *p && n < 6; ) {
        if (*p >= '0' && *p <= '9') {
            code_out[n++] = *p;
            p++;
        } else if (n > 0 && (*p == ' ' || *p == ',' || *p == '，' || *p == '、' ||
                             *p == '.' || *p == '。' || *p == '-')) {
            p++;                      /* 分隔符：继续数同一串 */
        } else {
            n = 0;                    /* 别的字：从头再数 */
            p++;
        }
    }
    if (n == 6) {
        code_out[6] = 0;
        return true;
    }

    /* 2) 中文数字序列 */
    n = 0;
    for (const char *p = text; *p && n < 6; ) {
        int d = cn_digit(p);
        if (d >= 0) {
            code_out[n++] = (char)('0' + d);
            p += 3;
        } else {
            n = 0;
            p++;
        }
    }
    if (n == 6) {
        code_out[6] = 0;
        return true;
    }
    return false;
}

/* 退出/告别意图：用户说「再见/拜拜/退出/结束」等 → 播告别语 */
static bool is_exit_intent(const char *text)
{
    static const char *kw[] = {
        "再见", "拜拜", "退出", "结束", "先这样", "不聊了", "走了", "拜了", "byebye"
    };
    for (size_t i = 0; i < sizeof(kw) / sizeof(kw[0]); i++) {
        if (strstr(text, kw[i])) return true;
    }
    return false;
}

/* ---- 本地 FAQ：高频问题直接答，避免小模型（1.5B）答偏 ---- */
typedef struct {
    const char *kw[4];
    const char *reply;
} faq_entry_t;

static const faq_entry_t s_faq[] = {
    { {"怎么取件", "如何取件", "取件流程"},
      "在屏幕输入，或直接对我说 6 位取件码，格口门就会打开。" },
    { {"怎么投件", "如何投件", "投件流程"},
      "在屏幕输入收件人手机号后 6 位，系统分配格口并生成 6 位取件码，放进包裹关好门。" },
    { {"格口满", "满了", "没空位"},
      "格口先到先得，满了要等别人取走包裹腾出格子。" },
    { {"打不开", "开不了", "门不开"},
      "门打不开可能是故障，请稍等或找现场工作人员。" },
    { {"你是谁", "你叫什么", "你是什么"},
      "我是快递柜语音助手小樱，可以帮你取件，也能解答投件取件的问题。" },
    { {"你能做什么", "会什么", "能干什么"},
      "我会帮你取件，也能回答投件、取件、格口和取件码的问题。" },
    { {"取件码是什么", "取件码忘了", "不知道取件码", "码忘了"},
      "取件码是 6 位数字，投件时会显示在屏幕上，也可以找工作人员查询。" },
};

static bool answer_faq(const char *text)
{
    for (size_t i = 0; i < sizeof(s_faq) / sizeof(s_faq[0]); i++) {
        for (int k = 0; k < 4; k++) {
            if (s_faq[i].kw[k] && strstr(text, s_faq[i].kw[k])) {
                ESP_LOGI(TAG, "faq hit: %s", s_faq[i].kw[k]);
                tts_speak(s_faq[i].reply);
                return true;
            }
        }
    }
    return false;
}

/* ---- 语音取件状态机：问码 → 复述确认 → 发 UART 开柜 ---- */
typedef enum { PICK_NONE = 0, PICK_ASK_CODE, PICK_CONFIRM } pick_state_t;
static pick_state_t s_pick = PICK_NONE;
static char s_pending_code[7];

static void pickup_confirm_and_send(void);

static bool handle_pickup(const char *text)
{
    switch (s_pick) {
    case PICK_NONE:
        /* ASR 对短句容易听岔，所以同义说法多列几个 */
        if (strstr(text, "取件") || strstr(text, "取快递") || strstr(text, "拿快递") ||
            strstr(text, "取包裹") || strstr(text, "开柜") || strstr(text, "取一下")) {
            s_pick = PICK_ASK_CODE;
            tts_speak_cached("请说出 6 位取件码。");
            return true;
        }
        return false;

    case PICK_ASK_CODE: {
        if (strstr(text, "取消") || strstr(text, "算了")) {
            s_pick = PICK_NONE;
            tts_speak_cached("好的，已取消。");
            return true;
        }
        char code[7];
        if (extract_code(text, code)) {
            memcpy(s_pending_code, code, 7);
#if PICKUP_NEED_CONFIRM
            s_pick = PICK_CONFIRM;
            char reply[64];
            snprintf(reply, sizeof(reply), "取件码 %s，确认吗？", code);
            tts_speak(reply);
#else
            s_pick = PICK_NONE;          /* 直接送核对，省一轮往返 */
            pickup_confirm_and_send();
#endif
            return true;
        }
        tts_speak_cached("请再清楚地说一遍 6 位取件码。");
        return true;
    }

    case PICK_CONFIRM:
        if (strstr(text, "不对") || strstr(text, "错") || strstr(text, "不是")) {
            s_pick = PICK_ASK_CODE;
            tts_speak_cached("请重新说 6 位取件码。");
            return true;
        }
        if (strstr(text, "取消") || strstr(text, "算了")) {
            s_pick = PICK_NONE;
            tts_speak_cached("好的，已取消。");
            return true;
        }
        if (strstr(text, "对") || strstr(text, "是") || strstr(text, "确认") ||
            strstr(text, "没错") || strstr(text, "好")) {
            ESP_LOGI(TAG, "pickup confirmed");
            pickup_confirm_and_send();
            s_pick = PICK_NONE;
            return true;
        }
        tts_speak_cached("请回答对或不对。");
        return true;
    }
    return false;
}

/* ---- 唤醒 / 对话模式 ---- */
typedef enum { MODE_STANDBY = 0, MODE_ACTIVE } dialog_mode_t;
static dialog_mode_t s_mode = MODE_STANDBY;
static int64_t s_last_active_ms = 0;
#define ACTIVE_TIMEOUT_MS  30000   /* 对话中 30 秒没说话就自动退下 */

/* 唤醒词：小樱。
 * 两个字没有上下文，讯飞听写对短词基本是「同音彩票」——实测拿到过
 *   「小音小音。」「小云助手。」「小樱小樱小樱。」「小英小英。」
 * 所以不枚举整词，改成「小/晓 + 一个同音字」就算唤醒：
 *   樱 英 音 因 鹰 莹 赢 颖 莺 瑛 迎 影 营 婴 缨 映 楹（ying 系）
 *   云 芸 匀 韵 允 运 耘 筠 荣 容 蓉 绒 溶（yun / rong 系，实测听成过）
 * 待机态误唤醒的代价只是多说一句「我在，请讲。」，比叫不醒好得多。 */
static bool is_wake_word(const char *text)
{
    static const char *host[] = {"小", "晓"};
    static const char *homophone[] = {
        "樱", "英", "音", "因", "鹰", "莹", "赢", "颖", "莺", "瑛", "迎", "影", "营",
        "婴", "缨", "映", "楹",
        "云", "芸", "匀", "韵", "允", "运", "耘", "筠", "荣", "容", "蓉", "绒", "溶",
    };
    for (size_t h = 0; h < sizeof(host) / sizeof(host[0]); h++) {
        const char *p = strstr(text, host[h]);
        if (!p) continue;
        const char *q = p + strlen(host[h]);
        for (size_t k = 0; k < sizeof(homophone) / sizeof(homophone[0]); k++) {
            if (strncmp(q, homophone[k], 3) == 0) return true;   /* 中文都是 3 字节 UTF-8 */
        }
    }
    return false;
}

/* 取件开柜：发 CODE:xxxxxx 给 STM32，等回传，按结果播报。
 * 等待窗口 3.5 秒：STM32 回执现在约 0.66 秒（历史上它先画整页取件键盘、开门、
 * 再发 SYN6288 语音，实测要 1.83 秒；已改成"核对完立刻回执"）。留 3.5 秒是给
 * 冷启动/总线抖动留余量，不必再收紧。 */
static void pickup_confirm_and_send(void)
{
    char cmd[16];
    snprintf(cmd, sizeof(cmd), "CODE:%s", s_pending_code);

    uart_rx_flush();          /* 丢掉上一条的残留 */
    uart_send_line(cmd);
    ESP_LOGI(TAG, "pickup: sent %s, waiting stm32 reply ...", cmd);

    char resp[64];
    int n = uart_read_line(resp, sizeof(resp), 3500);
    ESP_LOGI(TAG, "pickup: reply len=%d [%s]", n, n > 0 ? resp : "");

    if (n > 0 && (strstr(resp, "OK") || strstr(resp, "ok") || strstr(resp, "OPEN"))) {
        /* STM32 回 "OK:<格口号>"；能解出号就报号，解不出退化成通用话术 */
        const char *colon = strchr(resp, ':');
        int box = colon ? atoi(colon + 1) : 0;
        if (box > 0) {
            char say[72];
            snprintf(say, sizeof(say), "%d 号格口已打开，请取走包裹后关好门。", box);
            tts_speak(say);
        } else {
            tts_speak("好的，正在为您开柜，请取走包裹后关好门。");
        }
        /* 取件完成 → 回待机。用户拿完就走，没必要一直陪着聊；
         * 也避免把 STM32 的 SYN6288 播报当成新语音再识别一遍。 */
        s_mode = MODE_STANDBY;
        s_last_active_ms = 0;
        return;
    }
    if (n > 0) {
        ESP_LOGW(TAG, "pickup failed: %s", resp);
        tts_speak_cached("这个取件码没查到，请核对后再说一遍，或者到屏幕上确认。");
        return;
    }
    /* STM32 没回传：提示去屏幕确认，避免误以为已开 */
    tts_speak_cached("开柜指令已发送，请在屏幕上确认。");
}

static void record_and_asr(void)
{
    /* 记住当前麦克风写入位置，然后去建 ASR 连接（TLS 握手 0.6~1.1 秒）。
     * 握手期间麦克风照录，握完再把 tail 挪到这个位置：
     * 丢掉握手之前的（自己刚播完的 TTS 尾音），保留握手期间用户已经开口的话。
     * 以前直接 flush，那 1 秒里说的话全丢，用户就必须重复一遍。 */
    size_t mark = audio_rx_mark();
    asr_init(XF_APP_ID, XF_API_KEY, XF_API_SECRET, on_asr_result);
    /* 如果上一句是被用户"插话"打断的，从打断那一刻开始录，
     * 而不是从现在开始 —— 否则用户打断时说的前半句会被丢掉。 */
    size_t bmark;
    if (audio_barge_mark_get(&bmark)) {
        audio_rx_set_tail(bmark);
        ESP_LOGI(TAG, "recording from barge-in point");
    } else {
        audio_rx_set_tail(mark);
    }

    /* 流式 ASR：边录边发（不再等全部录完再发）。
     * 能量 VAD 自动断句：连续 2 块够响算开口，之后连续静音 0.7 秒算说完；
     * 8 秒还没开口则放弃。阈值见 config.h（VAD_RMS_START / KEEP）。 */
    const int NSAMP = 8 * AUDIO_SAMPLE_RATE;   /* 上限 8 秒 */
    int16_t *chunk = (int16_t *)heap_caps_malloc(CHUNK_SAMPLES * sizeof(int16_t),
                                                 MALLOC_CAP_SPIRAM);
    int16_t amp[CHUNK_SAMPLES];
    if (!chunk) {
        ESP_LOGE(TAG, "record buf alloc fail");
        asr_stop(0);
        return;
    }
    int total = 0;
    bool started = false;
    int silence_ms = 0;
    int wait_ms = 0;
    int blk = 0;
    int start_cnt = 0;
    int rms_max = 0;              /* 本轮最大 RMS，用来标定阈值 */
    int32_t peak_raw = 0;         /* 本轮原始峰值（未放大） */
    while (total < NSAMP) {
        int n = audio_capture(chunk, CHUNK_SAMPLES, 200);
        if (n <= 0) break;
        int64_t sum = 0;
        int32_t pmax = 0;
        for (int i = 0; i < n; i++) {
            int32_t v = chunk[i];
            sum += (int64_t)v * v;
            int32_t a = v < 0 ? -v : v;
            if (a > pmax) pmax = a;
        }
        int rms = (int)sqrt((double)sum / (double)n);
        if (rms > rms_max) rms_max = rms;
        if (pmax > peak_raw) peak_raw = pmax;
        /* 有人说话 = rms 够高，或者峰值突出且不是单点脉冲（环境噪声峰值上不去） */
        bool loud = (rms > VAD_RMS_START) ||
                    (pmax > VAD_PEAK_START && rms > VAD_RMS_FLOOR);
        /* 这一块算静音 = rms 和峰值都低 */
        bool quiet = (rms <= VAD_RMS_KEEP) && (pmax <= VAD_PEAK_KEEP);
        if (VAD_LOG_BLOCKS) {
            ESP_LOGI(TAG, "vad blk#%d rms=%d pmax=%ld%s", blk, rms, (long)pmax,
                     loud ? "  <-- loud" : (quiet ? "  quiet" : ""));
        }
        blk++;

        /* 放大 6 倍后立刻送讯飞（流式） */
        for (int i = 0; i < n; i++) {
            int32_t v = (int32_t)chunk[i] * 10;   /* 增益 6→10：实测远距离/小声时
                                                    * 送 ASR 的电平只有原来的 1/4，
                                                    * 讯飞只识别出「我。」这种碎片 */
            if (v > 32767) v = 32767;
            else if (v < -32768) v = -32768;
            amp[i] = (int16_t)v;
        }
        asr_send_audio(amp, n);
        total += n;

        if (!started) {
            if (loud) {
                if (++start_cnt >= VAD_START_BLOCKS) {   /* 连续 2 块够响 → 真的开口了 */
                    started = true;
                    silence_ms = 0;
                }
            } else {
                start_cnt = 0;
            }
            if (!started) {
                wait_ms += 100;
                if (wait_ms >= 8000) {   /* 8 秒还没开口 → 放弃（放宽，给用户充足时间） */
                    ESP_LOGI(TAG, "vad: no speech in 8s");
                    break;
                }
            }
        } else if (quiet) {
            silence_ms += 100;       /* 每块 100ms */
            if (silence_ms >= 500) {   /* 连续静音 0.5 秒 → 说完了（从 0.7 秒降下来，省 200ms） */
                ESP_LOGI(TAG, "vad: speech ended at %d ms", total * 1000 / AUDIO_SAMPLE_RATE);
                break;
            }
        } else {
            silence_ms = 0;          /* 有声音（哪怕小声）→ 静音计时清零，别把话说一半切掉 */
        }
    }
    ESP_LOGI(TAG, "record done, n=%d rms_max=%d peak=%ld started=%d",
             total, rms_max, (long)peak_raw, started ? 1 : 0);
    free(chunk);
    asr_stop(6000);
}

void dialog_init(void)
{
    audio_init();
    audio_rx_start();   /* 常驻采集：麦克风一直在录，随时说话都能听到 */
    uart_init();
    wifi_connect();

    for (int i = 0; i < 1500 && !wifi_is_connected(); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGI(TAG, "wifi %s", wifi_is_connected() ? "connected" : "NOT connected");

    /* 先用 NTP 把时钟校准，讯飞签名必须用当前时间 */
    if (wifi_is_connected()) {
        sntp_sync();
    }
    /* 设本地时区（东八区），否则 localtime 出来是 UTC，问"现在几点"会差 8 小时 */
    setenv("TZ", "CST-8", 1);
    tzset();

    tts_init(XF_APP_ID, XF_API_KEY, XF_API_SECRET, on_tts_audio);

    /* 后台预取天气：问的时候直接念缓存，不用现场等 HTTPS */
    weather_start();
}

    /* 实时信息意图：时间 / 日期 / 星期 / 天气。
 * 这些问题小模型答不了（它没有实时数据），硬让它答就会编 —— 所以本地直接回答：
 *   时间/日期 → SNTP 校过的系统时钟，零延迟
 *   天气      → weather 后台任务预先拉好缓存的文本，零延迟 */
static bool answer_realtime(const char *text)
{
    /* 天气优先：句子里可能同时出现"今天"和"天气" */
    if (strstr(text, "天气") || strstr(text, "下雨") || strstr(text, "气温") ||
        strstr(text, "温度") || strstr(text, "冷不冷") || strstr(text, "热不热")) {
        char w[128];
        if (weather_get(w, sizeof(w))) {
            char say[192];
            snprintf(say, sizeof(say), WEATHER_CITY_CN "现在%s。", w);
            tts_speak(say);
        } else {
            tts_speak("天气还没查到，过一会儿再问我。");
        }
        return true;
    }

    if (strstr(text, "几点") || strstr(text, "什么时间") || strstr(text, "现在时间") ||
        strstr(text, "报时")) {
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char say[64];
        snprintf(say, sizeof(say), "现在是%d点%d分。", tmv.tm_hour, tmv.tm_min);
        tts_speak(say);
        return true;
    }

    if (strstr(text, "星期几") || strstr(text, "周几") || strstr(text, "礼拜几")) {
        static const char *wd[] = {"日", "一", "二", "三", "四", "五", "六"};
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char say[64];
        snprintf(say, sizeof(say), "今天是星期%s。", wd[tmv.tm_wday % 7]);
        tts_speak(say);
        return true;
    }

    if (strstr(text, "几号") || strstr(text, "日期") || strstr(text, "今天多少")) {
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        char say[64];
        snprintf(say, sizeof(say), "今天是%d月%d号。", tmv.tm_mon + 1, tmv.tm_mday);
        tts_speak(say);
        return true;
    }
    return false;
}

void dialog_once(void)
{
    s_asr_done = false;
    s_asr_text[0] = 0;

    /* 提前建 TTS 连接：TLS 握手约 1 秒，藏在录音/识别的时间里 */
    tts_preconnect();

    /* 对话中给个「叮」提示音，告诉用户「现在轮到你说了」。
     * 提示音的回声由 record_and_asr 里的 mark/set_tail 一并丢掉，不用在这里 flush。 */
    if (s_mode == MODE_ACTIVE) {
        audio_beep(1200, 80);
    }

    ESP_LOGI(TAG, "[%s] listening ...", s_mode == MODE_ACTIVE ? "ACTIVE" : "STANDBY");
    record_and_asr();

    int64_t now_ms = esp_timer_get_time() / 1000;

    /* 没听到有效语音 */
    if (!s_asr_done || !s_asr_text[0]) {
        if (s_mode == MODE_ACTIVE && s_last_active_ms > 0 &&
            now_ms - s_last_active_ms > ACTIVE_TIMEOUT_MS) {
            ESP_LOGI(TAG, "idle %ld ms, go standby", (long)(now_ms - s_last_active_ms));
            s_mode = MODE_STANDBY;
            s_last_active_ms = 0;
            tts_speak_cached("小樱先退下了，需要时叫我。");
        }
        return;
    }

    /* 讯飞认不出时会用 "?" 占位，直接丢弃，不送 LLM/TTS */
    bool has_good = false;
    for (const char *p = s_asr_text; *p; p++) {
        if ((unsigned char)*p >= 0x20 && *p != '?') { has_good = true; break; }
    }
    if (!has_good) {
        ESP_LOGW(TAG, "ASR garbage, discard: %s", s_asr_text);
        return;
    }

    /* 待机模式：只听唤醒词 */
    if (s_mode == MODE_STANDBY) {
        if (is_wake_word(s_asr_text)) {
            ESP_LOGI(TAG, "wake word detected: %s", s_asr_text);
            s_mode = MODE_ACTIVE;
            s_last_active_ms = now_ms;
            tts_speak_cached("我在，请讲。");
        } else {
            ESP_LOGI(TAG, "standby, ignore: %s", s_asr_text);
        }
        return;
    }

    /* 对话模式：刷新活跃时间（静默 30 秒才退下） */
    s_last_active_ms = now_ms;

/* 意图 0：退出 / 告别 → 回待机 */
    if (is_exit_intent(s_asr_text)) {
        ESP_LOGI(TAG, "intent=exit");
        s_mode = MODE_STANDBY;
        s_last_active_ms = 0;
        tts_speak_cached("好的，小樱先休息啦，再见！");
        return;
    }

    /* 安全边界：投件必须本人到屏幕前操作，语音一律不办理。
     * 理由：投件等于"往柜子里放东西并绑定收件人手机号"，如果语音能做，
     * 非工作人员在远处喊一声就能占格口/塞东西，无法核验身份。
     * 取件不受影响：取件必须知道 6 位码，本身就是凭据。 */
    if (strstr(s_asr_text, "投件") || strstr(s_asr_text, "寄件") ||
        strstr(s_asr_text, "存件") || strstr(s_asr_text, "放快递") ||
        strstr(s_asr_text, "寄快递") || strstr(s_asr_text, "存快递")) {
        tts_speak_cached("投件请本人到屏幕上操作，语音这边不办理。");
        return;
    }

    /* 意图 1：实时信息（时间 / 日期 / 星期 / 天气）——本地直答，不等 LLM */
    if (answer_realtime(s_asr_text)) {
        return;
    }

    /* 意图 2：本地 FAQ（高频问题直接答，避免小模型答偏） */
    if (answer_faq(s_asr_text)) {
        return;
    }

    /* 意图 2：先看有没有 6 位取件码——有码一律按取件处理 */
    char code[7];
    if (extract_code(s_asr_text, code)) {
        memcpy(s_pending_code, code, 7);
#if PICKUP_NEED_CONFIRM
        s_pick = PICK_CONFIRM;
        char ask[64];
        snprintf(ask, sizeof(ask), "取件码 %s，确认吗？", code);
        tts_speak(ask);
#else
        s_pick = PICK_NONE;              /* 直接送核对开门 */
        pickup_confirm_and_send();
#endif
        return;
    }

    /* 意图 3：语音取件状态机（问码 / 复述确认 / 发 UART 开柜） */
    if (handle_pickup(s_asr_text)) {
        return;
    }

    /* 意图 4：普通对话 → LLM → TTS */
    char reply[512];
    if (llm_chat(s_asr_text, reply, sizeof(reply)) == 0 && reply[0]) {
        ESP_LOGI(TAG, "LLM: %s", reply);
        tts_speak(reply);
    } else {
        ESP_LOGI(TAG, "LLM failed");
    }
}
