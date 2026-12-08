#ifndef XF_AUTH_H
#define XF_AUTH_H

#ifdef __cplusplus
extern "C" {
#endif

/* 生成讯飞鉴权的 HTTP path（含 query，不含 scheme/host），写到 url。
 * 返回值形如 "/v2/iat?authorization=...&date=...&host=..."，直接用作
 * WebSocket 的 ws_path。
 * host   如 "iat-api.xfyun.cn"
 * path   如 "/v2/iat"
 * method "GET"（听写）或 "POST"（合成）
 * 返回 0 成功，非 0 失败。 */
int xf_build_auth_url(char *url, int url_cap, const char *host, const char *path,
                      const char *method, const char *api_key, const char *api_secret);

#ifdef __cplusplus
}
#endif

#endif
