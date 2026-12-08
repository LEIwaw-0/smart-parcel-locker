#ifndef DIALOG_H
#define DIALOG_H

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化对话：音频 + WiFi + TTS。凭据从 config.h 读。 */
void dialog_init(void);

/* 跑一轮：采音 → ASR → LLM → TTS → 播放（阻塞）。 */
void dialog_once(void);

#ifdef __cplusplus
}
#endif

#endif
