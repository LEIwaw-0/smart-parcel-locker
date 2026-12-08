#ifndef ASR_H
#define ASR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 识别出最终文本时回调（整句）。 */
typedef void (*asr_result_cb_t)(const char *text);

/* 初始化讯飞听写（连接 WebSocket，发第一帧参数）。
 * app_id/api_key/api_secret：讯飞三个值。cb：最终识别结果回调。 */
void asr_init(const char *app_id, const char *api_key, const char *api_secret,
              asr_result_cb_t cb);

/* 送入一段 16kHz 16bit 单声道 PCM（内部 base64 + 分帧上传）。 */
void asr_send_audio(const int16_t *pcm, int samples);

/* 结束识别：发最后一帧，等待最终结果（阻塞，最多 wait_ms）。 */
void asr_stop(int wait_ms);

/* 诊断用：把同一段 PCM 用完全相同的帧格式发到指定的 WebSocket 服务器
 * （明文，不做讯飞鉴权），用于在 PC 端抓原始字节对比。 */
void asr_test_echo(const char *host, int port, const int16_t *pcm, int nsamp);

#ifdef __cplusplus
}
#endif

#endif
