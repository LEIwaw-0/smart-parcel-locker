# esp32_voice · ESP32-S3 语音对话前端

用 ESP32-S3(N16R8) 替换 LD3320，做快递柜的语音对话前端。

## 数据流

```
INMP441 采音 → 讯飞 ASR(WebSocket) → 文字
  ├─ 6位取件码 → UART → STM32 开柜
  └─ 其它 → PC Ollama(qwen2.5:1.5b) → 回复 → 讯飞 TTS → MAX98357A 播放
```

## 目录（main/）

| 文件 | 作用 |
|---|---|
| `config.h` | **配置入口**：APP_MODE / WiFi / 讯飞 / Ollama / STM32 串口 |
| `main.c` | 入口：按 APP_MODE 走自检或对话 |
| `audio.c/h` | I2S 采音 + 播放 |
| `asr.c/h` | 讯飞听写（tcp_transport WebSocket 流式） |
| `tts.c/h` | 讯飞合成（二进制音频帧 → 回调播放） |
| `llm.c/h` | Ollama 对话 |
| `wifi.c/h` | WiFi 接入 |
| `xf_auth.c/h` | 讯飞 HMAC-SHA256 鉴权 |
| `dialog.c/h` | 对话状态机 + 意图识别 |
| `uart.c/h` | 发指令给 STM32 |

## 接线

| 模块 | 引脚 → ESP32-S3 |
|---|---|
| INMP441 | SCK→4，WS→5，SD→6，L/R→GND |
| MAX98357A | BCLK→7，LRC→8，DIN→9，SD_MODE/GAIN 悬空 |
| STM32 | ESP32 TX（config.h，默认 GPIO43）→ STM32 PA3，共地 |

## 运行步骤

1. **填 `config.h`**：
   - `APP_MODE` 保持 `0`（自检）先测硬件
   - WiFi SSID/密码、讯飞 APPID/APIKey/APISecret、Ollama 的 PC IP
2. **烧自检**：
   ```powershell
   . "E:\Espressif\Initialize-Idf.ps1" -IdfId esp-idf-f4e8f1cad328717030f9a9c2b4cc225f
   cd D:\STM32\demo\locker\portfolio\esp32_voice
   idf.py -p COMx flash monitor
   ```
   （或直接开开始菜单「ESP-IDF 5.4 PowerShell」）
   预期：先哔一声，然后说话时 `mic: max=...` 明显 > 0。
3. **切对话**：`config.h` 里 `APP_MODE` 改成 `1`，重新 `idf.py build && flash`。
4. **装 Ollama**：`ollama pull qwen2.5:1.5b`（默认监听 `11434`）。

## 注意

- 本项目用内置 `tcp_transport` 的 WebSocket（`esp_websocket_client` 是托管组件，注册表连不上，不能用）。
- 分区表用 `SINGLE_APP_LARGE`（1.5MB app），切换分区后需 `idf.py fullclean` 生效。
- STM32 固件**不用改**：它已解析 `CODE:<6位码>`（原 LD3320 协议），波特率 9600。
