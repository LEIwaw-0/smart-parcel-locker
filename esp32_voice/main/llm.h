#ifndef LLM_H
#define LLM_H

#ifdef __cplusplus
extern "C" {
#endif

/* 调用本地 Ollama /api/chat，把 assistant 回复写进 reply（最多 reply_cap-1 字节）。
 * 返回 0 = 成功，非 0 = 失败。 */
int llm_chat(const char *user_text, char *reply, int reply_cap);

#ifdef __cplusplus
}
#endif

#endif
