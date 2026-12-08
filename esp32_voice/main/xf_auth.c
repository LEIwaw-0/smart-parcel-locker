#include "xf_auth.h"
#include "mbedtls/md.h"
#include "mbedtls/base64.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

static void rfc1123(char *buf, size_t cap, time_t t)
{
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(buf, cap, "%a, %d %b %Y %H:%M:%S GMT", &tm);
}

/* URL query 值编码（空格→%20，逗号→%2C 等） */
static void urlencode(const char *src, char *dst, size_t dst_cap)
{
    static const char *hex = "0123456789ABCDEF";
    size_t i = 0, o = 0;
    for (; src[i] && o + 4 < dst_cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[o++] = (char)c;
        } else {
            dst[o++] = '%';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 0x0F];
        }
    }
    dst[o] = 0;
}

int xf_build_auth_url(char *url, int url_cap, const char *host, const char *path,
                      const char *method, const char *api_key, const char *api_secret)
{
    char date[64];
    char request_line[96];
    char sig_origin[256];
    unsigned char sig_sha[32];
    char sig_b64[128];
    size_t sig_b64_len = 0;
    char auth_origin[512];
    char auth_b64[768];
    size_t auth_b64_len = 0;
    char date_enc[160], auth_enc[1024], host_enc[64];

    time_t now = time(NULL);
    rfc1123(date, sizeof(date), now);

    snprintf(request_line, sizeof(request_line), "%s %s HTTP/1.1", method, path);
    snprintf(sig_origin, sizeof(sig_origin), "host: %s\ndate: %s\n%s", host, date, request_line);

    /* HMAC-SHA256(api_secret, sig_origin) */
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_setup(&ctx, info, 1); /* 1 = HMAC */
    mbedtls_md_hmac_starts(&ctx, (const unsigned char *)api_secret, strlen(api_secret));
    mbedtls_md_hmac_update(&ctx, (const unsigned char *)sig_origin, strlen(sig_origin));
    mbedtls_md_hmac_finish(&ctx, sig_sha);
    mbedtls_md_free(&ctx);

    mbedtls_base64_encode((unsigned char *)sig_b64, sizeof(sig_b64), &sig_b64_len, sig_sha, 32);
    sig_b64[sig_b64_len] = 0;

    snprintf(auth_origin, sizeof(auth_origin),
             "api_key=\"%s\", algorithm=\"hmac-sha256\", headers=\"host date request-line\", signature=\"%s\"",
             api_key, sig_b64);

    mbedtls_base64_encode((unsigned char *)auth_b64, sizeof(auth_b64), &auth_b64_len,
                          (const unsigned char *)auth_origin, strlen(auth_origin));
    auth_b64[auth_b64_len] = 0;

    urlencode(date, date_enc, sizeof(date_enc));
    urlencode(auth_b64, auth_enc, sizeof(auth_enc));
    urlencode(host, host_enc, sizeof(host_enc));

    /* 返回 path + query（不含 scheme/host），用作 WebSocket 的 HTTP path */
    snprintf(url, url_cap, "%s?authorization=%s&date=%s&host=%s",
             path, auth_enc, date_enc, host_enc);
    return 0;
}
