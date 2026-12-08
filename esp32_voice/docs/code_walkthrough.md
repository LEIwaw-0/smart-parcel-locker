# ESP32 语音对话项目 · 代码走查（脱离黑盒版）

> 目标：读完能对着任何面试官把这条链路讲清楚，并解释每个设计决策的"为什么"。

---

## 0. 一句话版本

**ESP32-S3 采集麦克风 → 讯飞云端识别成文字 → 本地 Ollama 大模型生成回复 → 讯飞云端合成语音 → 喇叭播放；若识别到 6 位取件码，则通过 UART 发给 STM32 开柜。**

---

## 1. 数据流（全局图）

```
  ┌──────────┐  I2S  ┌──────────┐  TLS/WebSocket   ┌──────────┐
  │ INMP441  │──────▶│ ESP32-S3 │─────────────────▶│ 讯飞 ASR │
  │  麦克风  │       │          │◀─────────────────│ (iat)    │
  └──────────┘       │          │   文字            └──────────┘
                     │          │
                     │          │  HTTP POST       ┌──────────┐
                     │          │─────────────────▶│  Ollama  │
                     │          │◀─────────────────│(本机 PC) │
                     │          │   回复文字         └──────────┘
                     │          │
                     │          │  TLS/WebSocket   ┌──────────┐
                     │          │─────────────────▶│ 讯飞 TTS │
                     │          │◀─────────────────│ (tts)    │
                     └────┬─────┘   PCM 音频         └──────────┘
                          │ I2S
                     ┌────▼─────┐
                     │MAX98357A │──▶ 喇叭
                     └──────────┘

  另一条支路：识别到 6 位取件码 → UART(17/18) → STM32 → 开柜
```

**这个项目本质是三个云端/本机服务 + 两个 I2S 硬件的编排（orchestration）。**

---

## 2. 模块地图（9 个文件）

| 文件 | 职责 | 核心技术点 |
|---|---|---|
| `main.c` | 入口，创建对话任务 | FreeRTOS 任务/栈 |
| `config.h` | 集中配置（WiFi/密钥/IP/引脚） | — |
| `wifi.c` | WiFi 连接 + 事件回调 | esp_event / esp_netif |
| `dialog.c` | **总调度**：录音→识别→决策→回复 | 状态机、回调 |
| `audio.c` | I2S 采音 + 播放 | I2S 标准模式、位对齐 |
| `xf_auth.c` | 讯飞 HMAC-SHA256 鉴权 | mbedtls HMAC |
| `asr.c` | 讯飞语音听写 WebSocket | TLS + WS 传输栈 |
| `llm.c` | 请求 Ollama | esp_http_client + cJSON |
| `tts.c` | 讯飞语音合成 WebSocket | 多帧音频解码 |
| `uart.c` | 发给 STM32 | UART |

---

## 3. 逐模块拆解

### 3.1 main.c —— 为什么要有独立任务？

```c
xTaskCreate(dialog_task, "dialog", 24576, NULL, 5, NULL);
```

**为什么不在 `app_main` 里直接跑对话？**

ESP-IDF 的 `app_main` 任务默认栈只有 **3584 字节**（`CONFIG_ESP_MAIN_TASK_STACK_SIZE`）。而 `asr_init` 里有 `char path[2048]`，`xf_build_auth_url` 里还有一堆局部数组（`auth_b64[768]`、`auth_enc[1024]`、`auth_origin[512]`……），加起来 5KB 以上，**直接把栈撑爆**。

栈溢出后不是简单崩溃，而是**踩坏相邻内存 → 表现为随机的看门狗超时（Interrupt wdt timeout）**，崩溃栈还落在看似无关的 `mbedtls_md_setup` 里，极难定位。

**面试讲法**：`app_main` 栈小，大局部变量要放堆或 static，或者给任务单独开大栈（这里开 24KB，因为 TLS 握手本身也要栈）。

### 3.2 wifi.c —— 事件驱动

WiFi 是**异步**的：调用 `esp_wifi_start()` 后要等事件回调。

```c
IP_EVENT_STA_GOT_IP → s_connected = true;   // 拿到 IP 才算真连上
WIFI_EVENT_STA_DISCONNECTED → 重新 esp_wifi_connect();
```

`dialog_init` 里用轮询等 `wifi_is_connected()`，最多等 15 秒。

### 3.3 dialog.c —— 总调度（最重要）

`dialog_once()` 每轮做：

```
清状态 → record_and_asr() → 判断
  ├─ 没识别到 / 全是 "?"  → 丢弃，返回
  ├─ 有 6 位数字 → 取件！UART 发 "CODE:xxxxxx" + TTS 回应
  └─ 其它 → llm_chat() → tts_speak()
```

`record_and_asr()` 内部：
```c
asr_init(...);          // 连讯飞（~1秒）
audio_beep(1200, 150);  // "嘀"提示——此时才真正开始录
for (50 次) {           // 5 秒 = 50 × 100ms
    audio_capture(...); // 采 100ms
    asr_send_audio(...);// 实时发给讯飞
}
asr_stop(4000);         // 发"说完了"，收识别结果
```

**关键设计**：为什么分 100ms 一块实时发？因为讯飞 IAT 是**流式识别**，边发边出结果，延迟低。如果等录完 5 秒再一次性发，延迟会变大。

### 3.4 audio.c —— I2S 与"位对齐"（最硬核）

**麦克风 INMP441 是 24 位数字麦克风**，输出 24 位数据、左对齐。

```
32 位槽里的数据: [24 位音频][8 位 0]
读成 int32_t 后:  0x800000 << 8 = 0x80000000
右移 16 位:       0x8000 = -32768（16 位最小值）✅
```

所以代码里是：
```c
i2s_channel_read(... 读 32 位 ...);
buf[i] = (int16_t)(tmp[i] >> 16);   // 取高 16 位
```

**还有一个坑**：如果按"读左右两个声道"，会得到 `[mic, 0, mic, 0]` 交替（右声道是空的）。所以：
```c
rx_slot.slot_mask = I2S_STD_SLOT_LEFT;   // 只读左声道
```

**播放端 MAX98357A 是 16 位**，所以 TX 用 16 位槽（正常）。

`audio_stop_tx()` 很重要：I2S 发送通道**只要还开着，就会一直循环 DMA 里的最后一帧** → 喇叭持续响"嗡嗡/嘟"。所以放完音必须关。

### 3.5 xf_auth.c —— 讯飞鉴权（面试高频）

讯飞用 **HMAC-SHA256** 签名，四步：

```
1) 拼"签名原文"：
   "host: iat-api.xfyun.cn\ndate: Wed, 03 Dec 2026 ... GMT\nGET /v2/iat HTTP/1.1"

2) HMAC-SHA256(api_secret, 签名原文) → 32 字节

3) 拼"授权原文"：
   'api_key="...", algorithm="hmac-sha256", headers="host date request-line", signature="<上一步的base64>"'

4) 再 base64 一次，作为 authorization 查询参数
```

**最容易错的一点**：签名里的 `request-line` 必须和**实际发出的请求行逐字节一致**。WebSocket 握手永远是 `GET`，所以签名必须用 `GET`——我们之前把它写成 `POST`，导致签名校验失败（报错却是 `Sec-WebSocket-Accept not found`，很迷惑）。

**还有一个隐蔽前提**：`date` 必须是当前时间。ESP32 没 RTC 电池，不校时就是 1970 年 → 签名 `date` 全错 → 握手被拒。所以要先 SNTP 校时。

### 3.6 asr.c —— 讯飞听写（协议要背下来）

**WebSocket 帧的"状态机"**：

| 帧 | `data.status` | 内容 |
|---|---|---|
| 第一帧 | 0 | `common`(app_id) + `business`(语言/领域/口音) + 40ms 静音 |
| 中间帧 | 1 | 每 100ms 一块音频（base64 后放进 `data.audio`） |
| 最后一帧 | 2 | 空音频，告诉服务器"说完了" |

**返回结构**：
```json
{"data":{"status":2,"result":{"ws":[{"cw":[{"w":"你好"}]}]}}}
```
代码要逐层取：`data.result.ws[].cw[].w`，拼起来就是识别文本。

**音频处理（容易被忽略）**：
- 一阶高通去直流：`y = x - x_prev + 0.977*y_prev`（讯飞 VAD 对直流偏置敏感）
- 放大 8 倍（带削顶）

### 3.7 llm.c —— 调 Ollama

标准 HTTP POST：
```
POST http://192.168.137.1:11434/api/chat
{"model":"qwen2.5:1.5b","stream":false,
 "messages":[{"role":"system",...},{"role":"user","content":"..."}]}
```
响应里取 `message.content`。

`on_http_event` 里用 `realloc` 动态累积响应（因为长度未知）——这是 **HTTP 客户端流式接收**的通用写法。

### 3.8 tts.c —— 讯飞合成（最绕）

**和 ASR 最大的不同**：TTS 的音频放在 **TEXT 帧的 `data.audio` 字段（base64 PCM）**，而不是二进制帧，而且**分多帧**返回。

代码的解法：
```
1) 用大括号配平切分每一帧 JSON（base64 里不会有 { }）
2) 每帧取 "audio":"..." → base64 解码成 PCM
3) 把 4 帧的 PCM 全部累积到一块内存
4) 最后一次性 audio_play（避免"解一帧响一帧"的卡顿）
5) 播完 audio_stop_tx（避免持续音）
```

**为什么不能边解码边播？** 每帧解码要几毫秒，帧之间就会有空隙 → 听感是"卡顿"。先攒齐再一次播才顺。

### 3.9 uart.c —— 和 STM32 的协议

9600 8N1，发一行 `CODE:123456\n`。STM32 那边解析 6 位数字 → 开柜。**协议极简，面试可以讲"为什么用简单文本协议"：调试直观、跨平台、易扩展。**

---

## 4. 面试必问的 5 个技术点

### ① FreeRTOS 栈
- `app_main` 默认 3584 字节，大局部变量会溢出。
- 栈溢出**不一定**报 stack overflow，可能表现为随机 WDT / 内存踩坏。
- 解决：独立任务 + 大栈（24KB），大数组放 static/堆。

### ② I2S 数据格式
- 位宽（16/24/32）、声道（MONO/STEREO）、左右对齐。
- INMP441 24 位左对齐 → 用 32 位槽读 + 右移 16。
- 声道选错会出现"一半是 0"的交替数据。

### ③ 加密鉴权（HMAC）
- 签名覆盖"方法 + 路径 + host + date"。
- 任何一项不一致签名就废。
- 时间必须准（NTP）。

### ④ WebSocket over TLS
- 传输栈：`TLS` 是底层，`WS` 是上层（parent）。
- **销毁必须两层都 destroy**，否则 TLS 上下文泄漏（每轮几十 KB）。
- 泄漏的后果是"跑几轮后证书验签随机失败"，非常隐蔽。

### ⑤ 内存管理
- 动态缓冲区要 `realloc` 扩容 + 设上限（防 OOM）。
- 每轮开始打印 `free heap`，发现"只降不升"就是泄漏。

---

## 5. 你踩过的坑（讲成故事）

| 现象 | 根因 | 一句话教训 |
|---|---|---|
| 录音 0、放音噪音 | `i2s_new_channel` 的 TX/RX 参数传反 | **函数参数顺序要对照文档** |
| 喇叭一直嗡嗡 | 发送通道没关，DMA 循环最后一帧 | 音频流"放完即停" |
| `max` 恒为 32768 | INMP441 24 位数据，用 16 位读错位 | **位宽/对齐要匹配数据源** |
| 随机看门狗超时 | app_main 栈被大数组撑爆 | 栈溢出会踩坏堆，最难查 |
| 讯飞握手被拒 | 没校时，签名 date 是 1970 | **TLS/签名服务，先校时** |
| 跑几轮后证书失败 | WS 只 destroy 外层，TLS 泄漏 | 销毁要销毁整条链 |
| TTS 连不上 | 签名写 POST，实际握手 GET | **签名方法必须和请求一致** |
| TTS 只播 2 个字 | 音频在 TEXT 帧 `data.audio` 且分多帧 | 协议要看清"数据放哪" |
| 播报卡顿 + 持续音 | 帧间空隙 + 播完没关 TX | 先攒齐再播，播完即停 |
| 播报触发欠压复位 | 功放抽电流把 3.3V 拉塌 | **数字系统也要看供电** |

---

## 6. 自测 8 题（能答上来就算出师）

1. 为什么 `app_main` 里不能直接跑对话？
2. INMP441 为什么用 32 位槽读、再右移 16？
3. 讯飞签名里的 `request-line` 为什么必须是 `GET`？
4. 为什么 WiFi 连上后要先做 SNTP 校时？
5. `esp_transport_ws_init(tls)` 之后，为什么 `destroy(ws)` 不够？
6. 讯飞 ASR 的三帧（status 0/1/2）各是什么？
7. TTS 的音频为什么在 `TEXT` 帧里，而不是二进制帧？
8. 播放完为什么必须 `audio_stop_tx()`？

（答案都能在本文前面找到。答不出来的那题，就是下次要补的。）
