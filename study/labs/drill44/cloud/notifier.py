# -*- coding: utf-8 -*-
"""
通知模块：投件后向收件人发送“取件码通知”。

免费通道（毕设/演示推荐）：
  - log      默认，模拟短信：不真正发送，记录在系统内，H5“通知”页可查看（答辩演示用）
  - serverchan  Server酱：微信推送，需先到 https://sct.ftqq.com 用 GitHub 登录获取 SendKey
  - pushplus     PushPlus：微信推送，需先到 https://www.pushplus.plus 获取 token
  - feishu       飞书群机器人：在飞书群添加“自定义机器人”，复制 webhook 地址

修改 config.json 中的 channel 与对应密钥即可切换，无需改代码。

重试策略：
  - 可重试：网络异常（超时/连接失败）、HTTP 5xx
  - 不重试：配置错误（未配置密钥）、通道名写错、HTTP 4xx
  - 共 3 次尝试，间隔 1s、2s；sleep 可注入，便于测试
"""
import json
import time
from pathlib import Path

import requests

MAX_RETRIES = 2          # 首次 + 重试 2 次 = 3 次尝试
BACKOFF_BASE = 1.0       # 退避 1s, 2s
SUPPORTED = ("log", "serverchan", "pushplus", "feishu")


class Notifier:
    def __init__(self, config_path, sleep=time.sleep):
        self.config_path = Path(config_path)
        self._cfg = {}
        self._sleep = sleep

    def load(self):
        try:
            self._cfg = json.loads(self.config_path.read_text(encoding="utf-8"))
        except Exception:
            self._cfg = {}
        return self._cfg

    def _call_with_retry(self, fn):
        """执行 fn()，对网络异常与 5xx 重试。

        返回 (resp, attempts, error)：成功时 resp 有值、error 为 None；
        失败时 resp 为 None、error 为最后一次的错误描述。
        """
        attempts = 0
        last_err = None
        for i in range(MAX_RETRIES + 1):
            attempts += 1
            try:
                resp = fn()
            except Exception as e:                      # 网络异常：可重试
                last_err = "网络异常: %s" % e
            else:
                if resp.status_code < 500:              # 2xx/4xx：不再重试
                    return resp, attempts, None
                last_err = "HTTP %d" % resp.status_code  # 5xx：可重试
            if i < MAX_RETRIES:
                self._sleep(BACKOFF_BASE * (2 ** i))    # 1s, 2s
        return None, attempts, last_err

    def send(self, phone, box_id, code, content):
        """发送通知。返回 (ok, detail)，detail 含 channel 与 attempts，供记录。"""
        cfg = self.load()
        channel = (cfg.get("channel") or "log").lower()

        if channel not in SUPPORTED:
            return False, {
                "channel": channel,
                "error": "不支持的通道: %s（支持 %s）" % (channel, "/".join(SUPPORTED)),
                "attempts": 1,
            }

        # 默认 log：模拟短信，不实际发送
        if channel == "log":
            return True, {
                "channel": "log",
                "note": "模拟短信（未实际发送，仅演示）",
                "attempts": 1,
            }

        # 配置错误：重试没有意义，直接失败
        if channel == "serverchan":
            key = (cfg.get("serverchan_key") or "").strip()
            if not key:
                return False, {"channel": channel, "error": "未配置 serverchan_key", "attempts": 1}
            fn = lambda: requests.get(
                "https://sctapi.ftqq.com/%s.send" % key,
                params={"title": "快递柜取件通知", "desp": content},
                timeout=10,
            )
            want_code = 0
        elif channel == "pushplus":
            token = (cfg.get("pushplus_token") or "").strip()
            if not token:
                return False, {"channel": channel, "error": "未配置 pushplus_token", "attempts": 1}
            fn = lambda: requests.post(
                "http://www.pushplus.plus/send",
                json={"token": token, "title": "快递柜取件通知", "content": content},
                timeout=10,
            )
            want_code = 200
        else:  # feishu
            webhook = (cfg.get("feishu_webhook") or "").strip()
            if not webhook:
                return False, {"channel": channel, "error": "未配置 feishu_webhook", "attempts": 1}
            fn = lambda: requests.post(
                webhook,
                json={"msg_type": "text", "content": {"text": content}},
                timeout=10,
            )
            want_code = 0

        resp, attempts, err = self._call_with_retry(fn)
        if resp is None:
            return False, {"channel": channel, "error": err, "attempts": attempts}

        try:
            ok = resp.status_code == 200 and resp.json().get("code") == want_code
        except Exception as e:                          # 返回体不是 JSON
            return False, {
                "channel": channel,
                "error": "响应解析失败: %s" % e,
                "resp": resp.text[:120],
                "attempts": attempts,
            }
        return ok, {"channel": channel, "resp": resp.text[:120], "attempts": attempts}
