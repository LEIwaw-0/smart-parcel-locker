#include "asr.h"
#include "config.h"
#include "xf_auth.h"
#include "esp_transport.h"
#include "esp_transport_tcp.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"
#include "esp_crt_bundle.h"
#include "mbedtls/base64.h"
#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "asr";

#define ASR_HOST  "iat-api.xfyun.cn"

static esp_transport_handle_t ws = NULL;
static esp_transport_handle_t tls_priv = NULL;
static asr_result_cb_t s_cb = NULL;
static bool s_final = false;
static char s_result[1024];
static int  s_result_len = 0;
static int32_t s_amp_max = 0;
static int s_send_fail = 0;
static int s_frame_no = 0;
static bool s_logged_speech = false;

static void append_text(const char *w)
{
    int n = (int)strlen(w);
    if (s_result_len + n >= (int)sizeof(s_result) - 1) return;
    memcpy(s_result + s_result_len, w, n);
    s_result_len += n;
    s_result[s_result_len] = 0;
}

static void parse_response(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, (size_t)len);
    if (!root) {
        ESP_LOGW(TAG, "json parse fail: %.200s", data);
        return;
    }
    /* 讯飞出错误时没有 data 字段，只有 code/message —— 必须打出来 */
    cJSON *code = cJSON_GetObjectItem(root, "code");
    if (code && cJSON_IsNumber(code) && code->valueint != 0) {
        cJSON *msg = cJSON_GetObjectItem(root, "message");
        ESP_LOGE(TAG, "xfyun error code=%d msg=%s",
                 code->valueint,
                 (msg && cJSON_IsString(msg)) ? msg->valuestring : "?");
    }
    cJSON *data_obj = cJSON_GetObjectItem(root, "data");
    if (data_obj) {
        cJSON *result = cJSON_GetObjectItem(data_obj, "result");
        if (result && cJSON_IsObject(result)) {
            cJSON *ws_arr = cJSON_GetObjectItem(result, "ws");
            cJSON *ws_item = NULL;
            if (ws_arr) cJSON_ArrayForEach(ws_item, ws_arr) {
                cJSON *cw_arr = cJSON_GetObjectItem(ws_item, "cw");
                cJSON *cw_item = NULL;
                if (cw_arr) cJSON_ArrayForEach(cw_item, cw_arr) {
                    cJSON *w = cJSON_GetObjectItem(cw_item, "w");
                    if (w && cJSON_IsString(w)) append_text(w->valuestring);
                }
            }
        }
        cJSON *status = cJSON_GetObjectItem(data_obj, "status");
        if (status && cJSON_IsNumber(status) && status->valueint == 2) {
            s_final = true;
        }
    }
    cJSON_Delete(root);
}

void asr_init(const char *app_id, const char *api_key, const char *api_secret,
              asr_result_cb_t cb)
{
    char path[2048];
    s_cb = cb;
    s_final = false;
    s_result_len = 0;
    s_result[0] = 0;
    s_amp_max = 0;
    s_send_fail = 0;

    xf_build_auth_url(path, sizeof(path), ASR_HOST, "/v2/iat", "GET", api_key, api_secret);
    ESP_LOGI(TAG, "path: %.120s", path);

    tls_priv = esp_transport_ssl_init();
    esp_transport_ssl_crt_bundle_attach(tls_priv, esp_crt_bundle_attach);
    esp_transport_set_default_port(tls_priv, 443);

    ws = esp_transport_ws_init(tls_priv);
    esp_transport_ws_set_path(ws, path);

    if (esp_transport_connect(ws, ASR_HOST, 443, 10000) < 0) {
        ESP_LOGE(TAG, "ws connect failed");
        esp_transport_destroy(ws);
        esp_transport_destroy(tls_priv);
        ws = NULL;
        tls_priv = NULL;
        return;
    }
    ESP_LOGI(TAG, "ws connected");

    /* 第一帧（status=0）：参数 + 40ms 静音占位 */
    uint8_t silent[640] = {0};
    char b64[900];
    size_t b64_len = 0;
    mbedtls_base64_encode((unsigned char *)b64, sizeof(b64), &b64_len, silent, 640);
    b64[b64_len] = 0;

    char frame[1536];
    snprintf(frame, sizeof(frame),
        "{\"common\":{\"app_id\":\"%s\"},"
        "\"business\":{\"language\":\"zh_cn\",\"domain\":\"iat\",\"accent\":\"mandarin\",\"vad_eos\":10000},"
        "\"data\":{\"status\":0,\"format\":\"audio/L16;rate=16000\",\"encoding\":\"raw\",\"audio\":\"%s\"}}",
        app_id, b64);
    ESP_LOGI(TAG, "first frame: %s", frame);
    s_frame_no = 0;
    s_logged_speech = false;
    esp_transport_ws_send_raw(ws, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN,
                              frame, (int)strlen(frame), 5000);
}

void asr_send_audio(const int16_t *pcm, int samples)
{
    if (!ws) return;

    /* 直接发送原始 PCM（曾经加过放大/滤波器，实测会破坏音质导致讯飞认不出） */
    int bytes = samples * 2;
    int32_t pmax = 0;
    for (int i = 0; i < samples; i++) {
        int32_t a = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (a > pmax) pmax = a;
    }
    if (pmax > s_amp_max) s_amp_max = pmax;

    size_t cap = (size_t)bytes * 2 + 16;
    char *b64 = (char *)malloc(cap);
    if (!b64) { ESP_LOGE(TAG, "b64 malloc fail"); return; }
    size_t b64_len = 0;
    mbedtls_base64_encode((unsigned char *)b64, cap, &b64_len,
                          (const unsigned char *)pcm, (size_t)bytes);
    b64[b64_len] = 0;

    char *frame = (char *)malloc(b64_len + 200);
    if (!frame) { ESP_LOGE(TAG, "frame malloc fail"); free(b64); return; }
    snprintf(frame, b64_len + 200,
        "{\"data\":{\"status\":1,\"format\":\"audio/L16;rate=16000\",\"encoding\":\"raw\",\"audio\":\"%s\"}}",
        b64);
    s_frame_no++;
    if (!s_logged_speech && pmax > 100) {
        s_logged_speech = true;
        ESP_LOGI(TAG, "speech chunk #%d: samples=%d b64len=%zu pmax=%ld",
                 s_frame_no, samples, b64_len, (long)pmax);
        ESP_LOGI(TAG, "speech pcm[0..7]=%d,%d,%d,%d,%d,%d,%d,%d",
                 pcm[0], pcm[1], pcm[2], pcm[3], pcm[4], pcm[5], pcm[6], pcm[7]);
        ESP_LOGI(TAG, "speech b64 head: %.80s", b64);
        ESP_LOGI(TAG, "speech frame head: %.100s", frame);
    }
    int sent = esp_transport_ws_send_raw(ws, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN,
                                         frame, (int)strlen(frame), 5000);
    if (sent < 0) {
        s_send_fail++;
        if (s_send_fail <= 3) ESP_LOGE(TAG, "send frame failed ret=%d", sent);
    }
    free(b64);
    free(frame);
}

void asr_stop(int wait_ms)
{
    if (!ws) return;
    ESP_LOGI(TAG, "upload done: amp_max=%ld send_fail=%d", (long)s_amp_max, s_send_fail);
    /* 注意：必须是可变数组！esp_transport_ws_send_raw 内部会原地加/解 WebSocket 掩码，
     * 传字符串常量（存在 flash）会导致 "Cache disabled but cached memory region accessed" 崩溃。 */
    char final_frame[256];
    int final_len = snprintf(final_frame, sizeof(final_frame),
        "{\"data\":{\"status\":2,\"format\":\"audio/L16;rate=16000\",\"encoding\":\"raw\",\"audio\":\"\"}}");
    esp_transport_ws_send_raw(ws, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN,
                              final_frame, final_len, 5000);

    int remain = wait_ms;
    while (remain > 0 && !s_final) {
        char buf[2048];
        int r = esp_transport_read(ws, buf, sizeof(buf) - 1, 1000);
        if (r > 0) {
            buf[r] = 0;
            ESP_LOGI(TAG, "recv %d bytes: %.200s", r, buf);
            parse_response(buf, r);
        } else if (r < 0) {
            ESP_LOGW(TAG, "transport read ret %d", r);
        }
        remain -= 1000;
    }

    if (s_final && s_cb && s_result_len > 0) s_cb(s_result);

    esp_transport_destroy(ws);
    esp_transport_destroy(tls_priv);
    ws = NULL;
    tls_priv = NULL;
}

/* 诊断用：把同一段 PCM 用完全相同的帧格式发到 PC 的回显服务器（明文 WS），
 * 用于抓原始字节和 Python 客户端对比。 */
void asr_test_echo(const char *host, int port, const int16_t *pcm, int nsamp)
{
    esp_transport_handle_t tcp = esp_transport_tcp_init();
    if (!tcp) { ESP_LOGE(TAG, "tcp init fail"); return; }
    esp_transport_handle_t wsx = esp_transport_ws_init(tcp);
    if (!wsx) { ESP_LOGE(TAG, "ws init fail"); esp_transport_destroy(tcp); return; }
    esp_transport_ws_set_path(wsx, "/");

    if (esp_transport_connect(wsx, host, port, 10000) < 0) {
        ESP_LOGE(TAG, "echo connect %s:%d fail", host, port);
        esp_transport_destroy(wsx);
        esp_transport_destroy(tcp);
        return;
    }
    ESP_LOGI(TAG, "echo connected to %s:%d", host, port);

    uint8_t silent[640] = {0};
    char b64[900];
    size_t bl = 0;
    mbedtls_base64_encode((unsigned char *)b64, sizeof(b64), &bl, silent, 640);
    b64[bl] = 0;
    char f0[1536];
    snprintf(f0, sizeof(f0),
        "{\"common\":{\"app_id\":\"%s\"},"
        "\"business\":{\"language\":\"zh_cn\",\"domain\":\"iat\",\"accent\":\"mandarin\",\"vad_eos\":10000},"
        "\"data\":{\"status\":0,\"format\":\"audio/L16;rate=16000\",\"encoding\":\"raw\",\"audio\":\"%s\"}}",
        XF_APP_ID, b64);
    esp_transport_ws_send_raw(wsx, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN,
                              f0, (int)strlen(f0), 5000);

    int sent = 0;
    for (int i = 0; i < nsamp; i += 1600) {
        int n = nsamp - i;
        if (n > 1600) n = 1600;
        int bytes = n * 2;
        size_t bcap = (size_t)bytes * 2 + 16;
        char *b = (char *)malloc(bcap);
        if (!b) break;
        size_t bl2 = 0;
        mbedtls_base64_encode((unsigned char *)b, bcap, &bl2,
                              (const unsigned char *)(pcm + i), (size_t)bytes);
        char *fr = (char *)malloc(bl2 + 200);
        if (!fr) { free(b); break; }
        snprintf(fr, bl2 + 200,
            "{\"data\":{\"status\":1,\"format\":\"audio/L16;rate=16000\",\"encoding\":\"raw\",\"audio\":\"%s\"}}",
            b);
        esp_transport_ws_send_raw(wsx, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN,
                                  fr, (int)strlen(fr), 5000);
        free(b);
        free(fr);
        sent++;
        vTaskDelay(pdMS_TO_TICKS(40));
    }

    char final_frame[256];
    snprintf(final_frame, sizeof(final_frame),
        "{\"data\":{\"status\":2,\"format\":\"audio/L16;rate=16000\",\"encoding\":\"raw\",\"audio\":\"\"}}");
    esp_transport_ws_send_raw(wsx, WS_TRANSPORT_OPCODES_TEXT | WS_TRANSPORT_OPCODES_FIN,
                              final_frame, (int)strlen(final_frame), 5000);
    vTaskDelay(pdMS_TO_TICKS(500));
    ESP_LOGI(TAG, "echo test done: %d audio frames", sent);

    esp_transport_destroy(wsx);
    esp_transport_destroy(tcp);
}
