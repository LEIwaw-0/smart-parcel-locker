# -*- coding: utf-8 -*-
"""notifier 重试改造的验收测试。只用标准库，不联网。

跑法（在 cloud/ 目录下）：
    python -m unittest test_notifier -v
"""
import json
import os
import tempfile
import unittest
from unittest import mock

import notifier


class FakeResp:
    def __init__(self, status=200, payload=None, text="ok"):
        self.status_code = status
        self._payload = {"code": 0} if payload is None else payload
        self.text = text

    def json(self):
        return self._payload


def build(cfg, sleeps):
    """在临时目录写一份配置，返回 (Notifier, sleep记录列表)。"""
    tmp = tempfile.mkdtemp()
    path = os.path.join(tmp, "config.json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(cfg, f, ensure_ascii=False)
    n = notifier.Notifier(path, sleep=lambda s: sleeps.append(s))
    return n


class TestNotifierRetry(unittest.TestCase):

    def test_01_log_channel_unchanged(self):
        """默认 log 通道：成功，且不重试。"""
        sleeps = []
        n = build({"channel": "log"}, sleeps)
        ok, detail = n.send("13800138000", 1, "123456", "测试")
        self.assertTrue(ok)
        self.assertEqual(detail["channel"], "log")
        self.assertEqual(detail.get("attempts", 1), 1)
        self.assertEqual(sleeps, [])

    def test_02_unknown_channel_is_error(self):
        """拼错的通道必须报错，不能假装成功。"""
        sleeps = []
        n = build({"channel": "feishuu"}, sleeps)
        ok, detail = n.send("13800138000", 1, "123456", "测试")
        self.assertFalse(ok)
        self.assertIn("feishuu", json.dumps(detail, ensure_ascii=False))
        self.assertEqual(detail.get("attempts", 1), 1)
        self.assertEqual(sleeps, [])

    def test_03_missing_key_no_retry(self):
        """没配 key 是配置错误，不重试、不 sleep。"""
        sleeps = []
        n = build({"channel": "serverchan"}, sleeps)
        ok, detail = n.send("13800138000", 1, "123456", "测试")
        self.assertFalse(ok)
        self.assertEqual(detail["attempts"], 1)
        self.assertEqual(sleeps, [])

    def test_04_network_error_three_attempts(self):
        """网络异常：共 3 次尝试，间隔 1s、2s。"""
        sleeps = []
        n = build({"channel": "serverchan", "serverchan_key": "K"}, sleeps)
        with mock.patch("notifier.requests.get", side_effect=TimeoutError("boom")):
            ok, detail = n.send("13800138000", 1, "123456", "测试")
        self.assertFalse(ok)
        self.assertEqual(detail["attempts"], 3)
        self.assertEqual(sleeps, [1, 2])

    def test_05_success_on_second_attempt(self):
        """第一次失败、第二次成功：不再重试，只 sleep 一次。"""
        sleeps = []
        n = build({"channel": "serverchan", "serverchan_key": "K"}, sleeps)
        with mock.patch(
            "notifier.requests.get",
            side_effect=[TimeoutError("boom"), FakeResp(200, {"code": 0})],
        ):
            ok, detail = n.send("13800138000", 1, "123456", "测试")
        self.assertTrue(ok)
        self.assertEqual(detail["attempts"], 2)
        self.assertEqual(sleeps, [1])

    def test_06_server_5xx_retried(self):
        """服务端 500 属于可重试，三次都 500 则失败。"""
        sleeps = []
        n = build({"channel": "serverchan", "serverchan_key": "K"}, sleeps)
        with mock.patch("notifier.requests.get", return_value=FakeResp(500, {})):
            ok, detail = n.send("13800138000", 1, "123456", "测试")
        self.assertFalse(ok)
        self.assertEqual(detail["attempts"], 3)

    def test_07_signature_unchanged(self):
        """send 仍是 4 个位置参数 + 返回二元组。"""
        sleeps = []
        n = build({"channel": "log"}, sleeps)
        result = n.send("13800138000", 1, "123456", "测试")
        self.assertIsInstance(result, tuple)
        self.assertEqual(len(result), 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)
