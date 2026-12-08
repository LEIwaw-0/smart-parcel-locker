#ifndef CONFIG_LOCAL_H
#define CONFIG_LOCAL_H

/* 本机私有配置模板
 * ================
 * 用法：把本文件复制为同目录下的 `config.local.h`，填入自己的值。
 *      `config.local.h` 已经在 .gitignore 里，不会被提交。
 *
 * 为什么单独拆出来：WiFi 密码和讯飞 APISecret 属于凭据，
 * 放进公共仓库等于公开泄露；config.h 只保留占位符。 */

/* WiFi：ESP32 连的热点（演示时用电脑/手机热点） */
#define WIFI_SSID       "YOUR_WIFI_SSID"
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"

/* PC 上 Ollama 的地址（Windows 移动热点网关通常是 192.168.137.1） */
#define OLLAMA_HOST     "192.168.137.1"
#define OLLAMA_PORT     11434

/* 讯飞开放平台：语音听写（IAT）+ 在线合成（TTS）共用一套凭据
 * 控制台：https://console.xfyun.cn/  →  创建应用 → 语音听写/在线合成 */
#define XF_APP_ID       "YOUR_APP_ID"
#define XF_API_KEY      "YOUR_API_KEY"
#define XF_API_SECRET   "YOUR_API_SECRET"

#endif
