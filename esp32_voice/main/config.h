#ifndef CONFIG_H
#define CONFIG_H

/* ---- 应用模式：0=自检，1=对话，2=回放自检，3=音频转储，4=TTS单独测试，
 *      5=已知WAV测ASR，6=WS回显测试，7=音色试听，8=UART 与 STM32 联调 ---- */
#define APP_MODE  1

/* ---- 本地私有配置：WiFi / 讯飞密钥 / PC 地址 ----
 * 这些**不入库**。用法：把 config.local.example.h 拷成同目录的 config.local.h，
 * 填上自己的账号和局域网地址。没有 config.local.h 时用下面的占位符，
 * 能编译通过，但联网会失败（这是刻意设计，避免把密钥提交到公开仓库）。 */
#if defined(__has_include)
#  if __has_include("config.local.h")
#    include "config.local.h"
#  endif
#endif

#ifndef WIFI_SSID
#define WIFI_SSID       "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"
#endif
#ifndef OLLAMA_HOST
#define OLLAMA_HOST     "192.168.137.1"     /* PC 的局域网地址（Windows 热点通常是这个网关） */
#endif
#ifndef OLLAMA_PORT
#define OLLAMA_PORT     11434
#endif
#ifndef XF_APP_ID
#define XF_APP_ID       "YOUR_APP_ID"
#endif
#ifndef XF_API_KEY
#define XF_API_KEY      "YOUR_API_KEY"
#endif
#ifndef XF_API_SECRET
#define XF_API_SECRET   "YOUR_API_SECRET"
#endif

/* ---- PC 端 WebSocket 回显服务器（APP_MODE=6 调试用，非必需）---- */
#ifndef ECHO_HOST
#define ECHO_HOST  "192.168.137.1"
#endif
#ifndef ECHO_PORT
#define ECHO_PORT  8765
#endif

/* ---- 集中配置（Phase 2/3/4 起用，现在先填对）---- */

/* PC 上的 Ollama 模型名 */
#define OLLAMA_MODEL    "qwen2.5:1.5b"

/* ---- TTS 音色（讯飞 vcn 参数）。常用：
 *      xiaoyan 小燕(女)   xiaoyu 小宇(男)     xiaomei 小美(女)
 *      xiaolin 小林(女)   xiaofeng 小峰(男)   xiaoxin 小新(男童)
 *      xiaokun 小坤(男)   x4_yezi 叶子(女)    x4_ziyu 子瑜(男)
 *      aisjiuxu 许久(男)  aisxping 小萍(女)   aisbabyxu 许小宝(童声)
 * 注意：能否用取决于讯飞账号开通的发音人权限。 */
#define TTS_VOICE       "xiaoyan"

/* ---- VAD（语音活动检测，dialog.c record_and_asr）----
 * 实测数据（12-08，763 个 100ms 块的原始 RMS/峰值，未放大）：
 *   安静：rms 5~19（真静）或 20~60（环境噪声），pmax < 400
 *   说话：rms 150~733，pmax 900~1800；小声说话会出现 rms 60~120 + pmax 800~1200
 * 只卡 rms 会两头挨打：阈值高→小声叫不醒；阈值低→环境噪声乱触发。
 * 所以同时看峰值：环境噪声的峰值上不去，人声的峰值很突出。 */
#define VAD_RMS_START       100  /* 起判条件一：一块 RMS 超过它 */
#define VAD_PEAK_START      700  /* 起判条件二：峰值超它且 RMS 也过底线 */
#define VAD_RMS_FLOOR       30   /* 条件二配套的 RMS 底线，挡掉单点脉冲 */
#define VAD_RMS_KEEP        60   /* 断句条件一：RMS 低于它 */
#define VAD_PEAK_KEEP       400  /* 断句条件二：峰值也低于它，才算“这一块是静音” */
#define VAD_START_BLOCKS    2    /* 连续 2 块（200ms）满足起判才真的开始录 */
#define VAD_LOG_BLOCKS      0    /* 1=每 100ms 打一行电平日志，调完改 0 免得刷屏 */

/* STM32 串口（17/18，避开控制台口 43/44） */
#define STM32_UART_NUM  1
#define STM32_TX_PIN    17
#define STM32_RX_PIN    18

/* ---- 天气（wttr.in 纯文本，无需 API key；后台每 12 分钟刷新一次）----
 * WEATHER_CITY 用英文/拼音（wttr.in 认这个），WEATHER_CITY_CN 是念出来的中文。 */
#define WEATHER_CITY      "Chengdu"
#define WEATHER_CITY_CN   "成都"

/* 语音取件是否要"再说一遍确认"。
 *   0 = 说完 6 位码直接送去核对，对上就开门（省一整轮往返，约 3 秒）
 *   1 = 先复述「取件码 xxxxxx，确认吗？」，等用户说"确认"再开（更保险） */
#define PICKUP_NEED_CONFIRM  1

/* APP_MODE=8 联调自测时发的取件码。
 * 默认 "000000"：不存在，只会收到 FAIL，不会真的开门。
 * 想验开门链路就填一个真实存在的码（会开柜）。 */
#define UART_TEST_CODE  "000000"

#endif
