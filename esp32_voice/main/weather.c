/* 天气/时间这类"实时信息"本地小模型答不了，也没必要让它编。
 * 这里起一个后台任务，每 12 分钟拉一次 wttr.in 的纯文本天气，结果放 RAM 里，
 * 用户问的时候直接念缓存 —— 不用现场等几秒的 HTTPS。 */
#include "weather.h"
#include "config.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "weather";

#define WEATHER_REFRESH_MS  (12 * 60 * 1000)

static char s_weather[128] = {0};      /* 已格式化好的中文，如"附近有零星降雨，9 度" */
static volatile bool s_ready = false;

/* wttr.in 返回形如："附近有零星降雨  +9°C"
 * 这里把它整理成："附近有零星降雨，9 度" */
static void format_weather(const char *raw, char *out, int cap)
{
    char cond[64] = {0};
    char tmp[24] = {0};

    /* 条件：最后一段带数字前的文字；温度：最后出现的 +/-数字 */
    const char *temp = NULL;
    for (const char *p = raw; *p; p++) {
        if ((*p == '+' || *p == '-') && p[1] >= '0' && p[1] <= '9') temp = p;
    }
    if (temp) {
        int t = 0;
        sscanf(temp + 1, "%d", &t);
        snprintf(tmp, sizeof(tmp), "%d 度", t);
    }

    /* 条件 = 去掉温度那段的剩余部分 */
    size_t n = temp ? (size_t)(temp - raw) : strlen(raw);
    while (n > 0 && (raw[n - 1] == ' ' || raw[n - 1] == '\t' ||
                     raw[n - 1] == '\r' || raw[n - 1] == '\n')) n--;
    if (n >= sizeof(cond)) n = sizeof(cond) - 1;
    memcpy(cond, raw, n);
    cond[n] = 0;

    if (cond[0] && temp) snprintf(out, cap, "%s，%s", cond, tmp);
    else if (cond[0])    snprintf(out, cap, "%s", cond);
    else                 snprintf(out, cap, "暂时查不到");
}

static bool fetch_once(void)
{
    char url[160];
    snprintf(url, sizeof(url), "https://wttr.in/%s?format=%%C+%%t&lang=zh-cn",
             WEATHER_CITY);

    char buf[256] = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 8000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    esp_http_client_set_header(c, "User-Agent", "curl/8");
    esp_err_t err = esp_http_client_open(c, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "open fail: %s", esp_err_to_name(err));
        esp_http_client_cleanup(c);
        return false;
    }
    int len = esp_http_client_fetch_headers(c);
    (void)len;
    int r = esp_http_client_read(c, buf, sizeof(buf) - 1);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);

    if (r <= 0) {
        ESP_LOGW(TAG, "read fail r=%d", r);
        return false;
    }
    buf[r] = 0;
    {
        char fmt[128];
        format_weather(buf, fmt, sizeof(fmt));
        strncpy(s_weather, fmt, sizeof(s_weather) - 1);
        s_weather[sizeof(s_weather) - 1] = 0;
        s_ready = true;
        ESP_LOGI(TAG, "weather: %s (raw: %s)", s_weather, buf);
    }
    return true;
}

static void weather_task(void *arg)
{
    (void)arg;
    /* 等 WiFi 起来（wifi_connect 由 dialog_init 负责，这里只是轮询） */
    vTaskDelay(pdMS_TO_TICKS(3000));
    for (;;) {
        if (!fetch_once()) ESP_LOGW(TAG, "refresh failed, keep old: %s", s_weather);
        vTaskDelay(pdMS_TO_TICKS(WEATHER_REFRESH_MS));
    }
}

void weather_start(void)
{
    xTaskCreate(weather_task, "weather", 6144, NULL, 3, NULL);
}

bool weather_get(char *out, int cap)
{
    if (!out || cap <= 0) return false;
    if (!s_ready || !s_weather[0]) { out[0] = 0; return false; }
    strncpy(out, s_weather, (size_t)cap - 1);
    out[cap - 1] = 0;
    return true;
}
