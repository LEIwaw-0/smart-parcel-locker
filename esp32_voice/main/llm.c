#include "llm.h"
#include "config.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "llm";

typedef struct {
    char *buf;
    int   len;
    int   cap;
} resp_buf_t;

static esp_err_t on_http_event(esp_http_client_event_t *evt)
{
    resp_buf_t *rb = (resp_buf_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA) {
        int need = rb->len + evt->data_len;
        if (need + 1 > rb->cap) {
            int ncap = rb->cap ? rb->cap : 1024;
            while (ncap < need + 1) ncap *= 2;
            char *nb = (char *)realloc(rb->buf, ncap);
            if (!nb) return ESP_FAIL;
            rb->buf = nb;
            rb->cap = ncap;
        }
        memcpy(rb->buf + rb->len, evt->data, evt->data_len);
        rb->len += evt->data_len;
        rb->buf[rb->len] = 0;
    }
    return ESP_OK;
}

int llm_chat(const char *user_text, char *reply, int reply_cap)
{
    if (!user_text || !reply || reply_cap <= 0) return -1;
    reply[0] = 0;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "model", OLLAMA_MODEL);
    cJSON_AddFalseToObject(root, "stream");
    /* 让 Ollama 把模型常驻显存：默认 5 分钟不活跃就卸载，
     * 下一句要重新加载 1.5B 模型，实测首字慢 2~5 秒。 */
    cJSON_AddStringToObject(root, "keep_alive", "30m");
    cJSON *msgs = cJSON_AddArrayToObject(root, "messages");

    cJSON *sys = cJSON_CreateObject();
    cJSON_AddStringToObject(sys, "role", "system");
    cJSON_AddStringToObject(sys, "content",
        "你是快递柜语音助手小樱，口语化回答，不超过25字，一次只说一件事，直接回答不要绕。"
        "柜子共4个格口。"
        "投件：屏幕输入收件人手机号后6位，系统自动分配空闲格口并生成6位取件码，放包裹关门。"
        "取件：屏幕输入或对我说6位取件码，格口门打开，取走包裹后30秒内关门。"
        "格口先到先得，满了要等别人取件；取件码取件后作废。"
        "投件只能本人到屏幕上输入手机号后6位办理，语音不办理，也不要建议用户用语音投件。"
        "码不对、门打不开、格口满，建议找现场工作人员。"
        "你没有联网和实时信息，不知道当前时间、天气、新闻，被问到就说不知道，绝对不要编。"
        "与快递柜无关的闲聊，用一句话友好回应即可。");
    cJSON_AddItemToArray(msgs, sys);

    cJSON *usr = cJSON_CreateObject();
    cJSON_AddStringToObject(usr, "role", "user");
    cJSON_AddStringToObject(usr, "content", user_text);
    cJSON_AddItemToArray(msgs, usr);

    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!body) return -1;

    char url[128];
    snprintf(url, sizeof(url), "http://%s:%d/api/chat", OLLAMA_HOST, OLLAMA_PORT);

    resp_buf_t rb = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 30000,
        .event_handler = on_http_event,
        .user_data = &rb,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, body, (int)strlen(body));
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = esp_http_client_perform(client);
    int64_t llm_ms = (esp_timer_get_time() - t0) / 1000;
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    free(body);
    ESP_LOGI(TAG, "llm_chat took %lld ms (status=%d)", llm_ms, status);

    int rc = -1;
    if (err == ESP_OK && status == 200 && rb.buf && rb.len > 0) {
        cJSON *resp = cJSON_Parse(rb.buf);
        if (resp) {
            cJSON *msg = cJSON_GetObjectItem(resp, "message");
            cJSON *content = msg ? cJSON_GetObjectItem(msg, "content") : NULL;
            if (content && cJSON_IsString(content)) {
                strncpy(reply, content->valuestring, reply_cap - 1);
                reply[reply_cap - 1] = 0;
                rc = 0;
            }
            cJSON_Delete(resp);
        }
    }
    if (rb.buf) free(rb.buf);

    if (rc != 0) ESP_LOGW(TAG, "llm_chat failed err=%d status=%d", (int)err, status);
    return rc;
}
