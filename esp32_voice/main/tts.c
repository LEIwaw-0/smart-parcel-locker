#include "tts.h"
#include "config.h"
#include "xf_auth.h"
#include "audio.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"
#include "esp_crt_bundle.h"
#include "mbedtls/base64.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "tts";

#define TTS_HOST  "tts-api.xfyun.cn"
#define AUDIO_BUF_BYTES 16384

static char s_appid[64];
static char s_apikey[128];
static char s_secret[128];
static char s_voice[32] = TTS_VOICE;
static tts_audio_cb_t s_cb = NULL;
static bool s_last_barged = false;   /* 上一次 tts_speak 是否被插话打断 */

/* ---- 固定话术 PCM 缓存 ----
 * 「我在，请讲。」这类句子每次都要等讯飞合成 ~0.4~0.9 秒。
 * 第一次合成后把 PCM 留在 PSRAM，之后直接喂 I2S，出声几乎无延迟。 */
#define TTS_CACHE_N 8
static const char *s_cache_text[TTS_CACHE_N];
static int16_t    *s_cache_pcm[TTS_CACHE_N];
static int         s_cache_len[TTS_CACHE_N];
static int         s_cache_used = 0;

static int16_t *s_cap = NULL;      /* 正在采集（本次合成结果留给缓存） */
static int      s_cap_len = 0, s_cap_max = 0;
static int      s_cap_slot = -1;

static void cap_append(const int16_t *pcm, int ns)
{
    if (s_cap_slot < 0) return;
    if (s_cap_len + ns > s_cap_max) {
        int ncap = s_cap_max ? s_cap_max * 2 : 16000;
        while (ncap < s_cap_len + ns) ncap *= 2;
        int16_t *n = (int16_t *)heap_caps_realloc(s_cap, (size_t)ncap * sizeof(int16_t),
                                                   MALLOC_CAP_SPIRAM);
        if (!n) n = (int16_t *)realloc(s_cap, (size_t)ncap * sizeof(int16_t));
        if (!n) return;
        s_cap = n;
        s_cap_max = ncap;
    }
    memcpy(s_cap + s_cap_len, pcm, (size_t)ns * sizeof(int16_t));
    s_cap_len += ns;
}

/* 复用的 TTS 连接：提前建好（TLS 握手约 1 秒），藏在录音/识别/LLM 的时间里 */
static esp_transport_handle_t s_ws = NULL;
static esp_transport_handle_t s_tls = NULL;

void tts_init(const char *app_id, const char *api_key, const char *api_secret,
              tts_audio_cb_t cb)
{
    strncpy(s_appid, app_id, sizeof(s_appid) - 1);
    strncpy(s_apikey, api_key, sizeof(s_apikey) - 1);
    strncpy(s_secret, api_secret, sizeof(s_secret) - 1);
    s_cb = cb;
}

void tts_set_voice(const char *vcn)
{
    if (!vcn || !vcn[0]) return;
    strncpy(s_voice, vcn, sizeof(s_voice) - 1);
    s_voice[sizeof(s_voice) - 1] = 0;
    ESP_LOGI(TAG, "voice = %s", s_voice);
}

void tts_disconnect(void)
{
    if (s_ws) { esp_transport_destroy(s_ws); s_ws = NULL; }
    if (s_tls) { esp_transport_destroy(s_tls); s_tls = NULL; }
}

bool tts_preconnect(void)
{
    if (s_ws) {
        /* 已有连接：讯飞会把空闲的 WS 关掉（会发 CLOSE 帧，socket 变为可读）。
         * poll 一下，可读就说明连接已废，必须重连，否则发文本后收到 CLOSE、拿不到音频。 */
        if (esp_transport_poll_read(s_ws, 0) > 0) {
            ESP_LOGW(TAG, "idle tts connection closed by server, reconnect");
            tts_disconnect();
        } else {
            return true;
        }
    }

    char path[2048];
    xf_build_auth_url(path, sizeof(path), TTS_HOST, "/v2/tts", "GET", s_apikey, s_secret);

    s_tls = esp_transport_ssl_init();
    if (!s_tls) return false;
    esp_transport_ssl_crt_bundle_attach(s_tls, esp_crt_bundle_attach);
    esp_transport_set_default_port(s_tls, 443);

    s_ws = esp_transport_ws_init(s_tls);
    if (!s_ws) { esp_transport_destroy(s_tls); s_tls = NULL; return false; }
    esp_transport_ws_set_path(s_ws, path);

    if (esp_transport_connect(s_ws, TTS_HOST, 443, 10000) < 0) {
        ESP_LOGE(TAG, "preconnect failed");
        tts_disconnect();
        return false;
    }
    ESP_LOGI(TAG, "tts preconnected @ %lu ms",
             (unsigned long)(esp_timer_get_time() / 1000));
    return true;
}

bool tts_barged_last(void)
{
    return s_last_barged;
}

/* 带缓存的播报：同一句话第二次起直接从 PSRAM 播，省掉合成等待。
 * 只应用于**固定字面量**（缓存的 key 是指针，动态拼出来的句子别用）。 */
int tts_speak_cached(const char *text)
{
    if (!text) return -1;

    for (int i = 0; i < s_cache_used; i++) {
        if (s_cache_text[i] == text && s_cache_pcm[i] && s_cache_len[i] > 0) {
            ESP_LOGI(TAG, "cache hit (%d samples): %s", s_cache_len[i], text);
            audio_start_tx();
            audio_play(s_cache_pcm[i], s_cache_len[i]);
            /* i2s_channel_write 只保证数据进了 DMA，不等真的放完。
             * 等够 DMA 深度（12×512 ≈ 384ms）再关 TX，否则尾字会被截断或重放。 */
            vTaskDelay(pdMS_TO_TICKS(500));
            audio_stop_tx();
            s_last_barged = false;
            return 0;
        }
    }

    int slot = (s_cache_used < TTS_CACHE_N) ? s_cache_used : -1;
    if (slot >= 0) {                 /* 本次合成顺手录下来 */
        s_cap = NULL;
        s_cap_len = 0;
        s_cap_max = 0;
        s_cap_slot = slot;
    }
    int rc = tts_speak(text);
    if (slot >= 0) {
        if (rc == 0 && s_cap_len > 0) {
            s_cache_text[slot] = text;
            s_cache_pcm[slot] = s_cap;
            s_cache_len[slot] = s_cap_len;
            s_cache_used++;
            ESP_LOGI(TAG, "cached (%d samples): %s", s_cap_len, text);
        } else if (s_cap) {
            free(s_cap);
        }
        s_cap = NULL;
        s_cap_len = 0;
        s_cap_max = 0;
        s_cap_slot = -1;
    }
    return rc;
}

int tts_speak(const char *text)
{
    if (!s_cb || !text || !text[0]) return -1;
    if (!tts_preconnect()) return -1;

    esp_transport_handle_t ws = s_ws;
    esp_transport_handle_t tls = s_tls;

    /* base64 文本 */
    size_t tlen = strlen(text);
    size_t b64_cap = tlen * 2 + 16;
    char *b64 = (char *)malloc(b64_cap);
    if (!b64) { tts_disconnect(); return -1; }
    size_t b64_len = 0;
    mbedtls_base64_encode((unsigned char *)b64, b64_cap, &b64_len,
                          (const unsigned char *)text, tlen);
    b64[b64_len] = 0;

    char *frame = (char *)malloc(b64_len + 400);
    if (!frame) { free(b64); tts_disconnect(); return -1; }
    snprintf(frame, b64_len + 400,
        "{\"common\":{\"app_id\":\"%s\"},"
        "\"business\":{\"aue\":\"raw\",\"auf\":\"audio/L16;rate=16000\",\"vcn\":\"%s\",\"tte\":\"UTF8\"},"
        "\"data\":{\"status\":2,\"text\":\"%s\"}}",
        s_appid, s_voice, b64);
    int sent = esp_transport_ws_send_raw(ws, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN,
                              frame, (int)strlen(frame), 5000);
    ESP_LOGI(TAG, "tts frame sent=%d text_len=%d @ %lu ms", sent, (int)tlen,
             (unsigned long)(esp_timer_get_time() / 1000));
    free(b64);
    free(frame);

    /* 分帧接收：每收到一帧解码后立刻推入播放环形缓冲 → 边收边播。
     * 用户不用等讯飞把整段合成完（之前要等 12 秒才播）。 */
    ESP_LOGI(TAG, "tts free heap: %lu, free psram: %lu",
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    int total = 0, frames = 0;
    char chunk[2048];
    size_t cap = 8192, len = 0;
    char *acc = (char *)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!acc) acc = (char *)malloc(cap);
    if (!acc) { tts_disconnect(); return -1; }
    audio_pb_begin();
    ESP_LOGI(TAG, "pb started @ %lu ms", (unsigned long)(esp_timer_get_time() / 1000));
    /* 预缓冲：攒够 0.5 秒音频（或最后一帧，或等满 400ms）再开播。
     * 以前第一帧到了就播，第二帧晚到 800ms 就在句子中间插一段静音——听感就是「口吃」。 */
    bool pb_started = false;
    bool barged = false;
    int  idle_ms = 0;
    int64_t t_send = esp_timer_get_time();
    for (;;) {
        /* 插话：播放中被人声盖过就把这次合成掐掉 */
        if (audio_barge_hit()) { barged = true; ESP_LOGI(TAG, "barged in, stop tts"); break; }
        int r = esp_transport_read(ws, chunk, sizeof(chunk), 200);
        if (r == 0) {
            idle_ms += 200;
            if (idle_ms >= 10000) { ESP_LOGW(TAG, "read timeout frames=%d total=%d", frames, total); break; }
            continue;
        }
        if (r < 0) { ESP_LOGW(TAG, "read end r=%d frames=%d total=%d", r, frames, total); break; }
        idle_ms = 0;
        if (len + (size_t)r + 1 > cap) {
            size_t ncap = len + (size_t)r + 1;          /* 精确扩容 */
            char *n = (char *)heap_caps_realloc(acc, ncap, MALLOC_CAP_SPIRAM);
            if (!n) n = (char *)realloc(acc, ncap);
            if (!n) { ESP_LOGE(TAG, "acc realloc fail (%zu)", ncap); break; }
            acc = n;
            cap = ncap;
        }
        memcpy(acc + len, chunk, (size_t)r);
        len += (size_t)r;
        acc[len] = 0;

        int brace = 0, started = 0;
        for (size_t i = 0; i < len; i++) {
            if (acc[i] == '{') { brace++; started = 1; }
            else if (acc[i] == '}') brace--;
        }
        if (started && brace == 0) {
            char *ap = strstr(acc, "\"audio\":\"");
            if (ap) {
                ap += 9;
                char *q = strchr(ap, '"');
                size_t blen = q ? (size_t)(q - ap) : strlen(ap);
                blen &= ~(size_t)3;
                if (blen >= 4) {
                    size_t maxpcm = blen / 4 * 3 + 3;
                    int16_t *tmp = (int16_t *)malloc(maxpcm);
                    if (tmp) {
                        size_t out = 0;
                        if (mbedtls_base64_decode((unsigned char *)tmp, maxpcm, &out,
                                                  (const unsigned char *)ap, blen) == 0 && out >= 2) {
                            int ns = (int)(out / 2);
                            for (int i = 0; i < ns; i++)
                                tmp[i] = (int16_t)(tmp[i] / 2);   /* 音量减半防欠压 */
                            cap_append(tmp, ns);              /* 需要缓存的话顺手留一份 */
                            audio_pb_push(tmp, ns);
                            total += ns;
                            if (!pb_started &&
                                (total >= 8000 || frames >= 1 ||   /* 够 0.5 秒，或已收到整帧 */
                                 (esp_timer_get_time() - t_send) / 1000 >= 400)) {
                                audio_pb_start();
                                audio_barge_watch_start();     /* 开播后才开始监听插话 */
                                pb_started = true;
                            }
                        }
                        free(tmp);
                    }
                }
            }
            frames++;
            len = 0;
            ESP_LOGI(TAG, "frame %d done @ %lu ms", frames,
                     (unsigned long)(esp_timer_get_time() / 1000));
            /* status==2 是最后一帧，立刻停读；否则会白等 10 秒读超时 */
            char *st = strstr(acc, "\"status\":");
            if (st && atoi(st + 9) == 2) {
                ESP_LOGI(TAG, "last frame, stop reading");
                break;
            }
        }
    }
    free(acc);

    audio_barge_watch_stop();
    if (barged) {
        audio_pb_abort();
        (void)audio_barge_hit();        /* 清掉标志 */
        s_last_barged = true;
        tts_disconnect();               /* 响应没收完，连接不能再复用 */
        ESP_LOGI(TAG, "tts aborted by barge-in (had %d samples)", total);
        return 1;
    }
    s_last_barged = false;

    /* 等缓冲播完再收尾 */
    if (!pb_started) audio_pb_start();
    audio_pb_end();
    ESP_LOGI(TAG, "tts done, played %d samples in %d frames, underrun %d, late %d (max %d ms)",
             total, frames, audio_pb_underruns(),
             audio_pb_late_count(), audio_pb_late_ms());
    tts_disconnect();   /* 讯飞发完 status=2 会关闭连接，下一轮重新 preconnect */
    return 0;
}
