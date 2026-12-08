#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_SAMPLE_RATE 16000

/* 初始化 I2S 麦克风（INMP441）+ 喇叭（MAX98357A）。 */
void audio_init(void);

/* 启动常驻采集任务：麦克风一直读进 PSRAM 环形缓冲。
 * 必须在 audio_init() 之后调用；之后 audio_capture() 从缓冲取数据。 */
void audio_rx_start(void);

/* 丢弃环形缓冲里积压的旧音频（开始新一句录音前调用，保证处理的是最新语音）。 */
void audio_rx_flush(void);

/* 记下当前写入位置 / 之后从它开始保留。
 * 典型用法：mark = audio_rx_mark(); 做 TLS 握手; audio_rx_set_tail(mark);
 * 这样握手里用户说的话不会被丢掉，而握手之前（自己 TTS 的尾音）仍然被丢弃。 */
size_t audio_rx_mark(void);
void audio_rx_set_tail(size_t mark);

/* 从麦克风采 samples 个样本（16bit mono），阻塞到采满或超时。
 * 返回实际采到的样本数。 */
int audio_capture(int16_t *buf, int samples, int timeout_ms);

/* 把 PCM 样本写进喇叭。返回写入的样本数。 */
int audio_play(const int16_t *pcm, int samples);

/* 关闭喇叭（放完音后调用，否则 I2S 一直循环最后一帧会持续嗡嗡）。 */
void audio_stop_tx(void);

/* 重新打开喇叭发送通道（播放前调用）。 */
void audio_start_tx(void);

/* 短提示音（录音开始提示用），音量已压低防欠压复位。 */
void audio_beep(int freq_hz, int dur_ms);

/* ---- 流式播放（TTS 边收边播）----
 * 播放任务持续从 PSRAM 环形缓冲取数据喂 I2S，缓冲空时输出静音（不断流）。
 * 用法：audio_pb_begin() → 反复 audio_pb_push() → audio_pb_start()（攒够预缓冲后
 * 才真正开播，避免帧间断流听成「口吃」）→ audio_pb_end() */
void audio_pb_begin(void);
void audio_pb_push(const int16_t *pcm, int n);
void audio_pb_start(void);
void audio_pb_end(void);

/* 本轮播放里「缓冲空、被迫插静音」的次数：>0 说明还是断流过，可据此调预缓冲。 */
int audio_pb_underruns(void);

/* 真正反映"嗑一下"的两个指标：写 I2S DMA 被拖 >60ms 的次数 / 最长一次(ms)。
 * 环形缓冲再满也可能因为 CPU 被抢而断流，此时 underrun 仍是 0。 */
int audio_pb_late_count(void);
int audio_pb_late_ms(void);

/* 立即停止播放：丢掉环里没播的音频并关 I2S（用于"插话"打断）。 */
void audio_pb_abort(void);

/* ---- 插话（barge-in）----
 * 播放 TTS 期间开一个小任务盯麦克风：人声盖过喇叭回声就判定被打断。
 * 判据用自适应基线（回声的滑动平均），避免喇叭自己的声音误触发。 */
void audio_barge_watch_start(void);
void audio_barge_watch_stop(void);
/* 上一轮是否被插话打断（读到即清零）。 */
bool audio_barge_hit(void);

/* 取"插话起点"的录音环位置（读到即清）。true = 有，下一轮录音要从这里开始。 */
bool audio_barge_mark_get(size_t *out);

#ifdef __cplusplus
}
#endif

#endif
