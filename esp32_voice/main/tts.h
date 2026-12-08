#ifndef TTS_H
#define TTS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 收到一段 PCM 音频（16kHz 16bit 单声道）时回调 */
typedef void (*tts_audio_cb_t)(const int16_t *pcm, int samples);

/* 初始化讯飞合成（存凭据 + 音频回调）。 */
void tts_init(const char *app_id, const char *api_key, const char *api_secret,
              tts_audio_cb_t cb);

/* 切换发音人（讯飞 vcn，如 xiaoyan / xiaoyu / xiaomei ...）。 */
void tts_set_voice(const char *vcn);

/* 提前建立 TTS 连接（TLS 握手约 1 秒，可藏在录音/识别/LLM 时间里）。
 * 成功或已有连接返回 true。 */
bool tts_preconnect(void);

/* 关闭连接（tts_speak 内部会自动调用）。 */
void tts_disconnect(void);

/* 合成一句话并把音频通过回调送出。返回 0 成功，1 被插话打断，-1 失败。 */
int tts_speak(const char *text);

/* 上一次 tts_speak 是否被"插话"打断（用户打断后应立刻进入下一轮录音）。 */
bool tts_barged_last(void);

/* 带 PCM 缓存的播报：**只能传固定字面量**（按指针做 key）。
 * 第二次起直接播缓存，省掉 0.4~0.9 秒合成等待。 */
int tts_speak_cached(const char *text);

#ifdef __cplusplus
}
#endif

#endif
