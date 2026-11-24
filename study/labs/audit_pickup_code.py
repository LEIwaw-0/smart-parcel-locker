# -*- coding: utf-8 -*-
"""
audit_pickup_code.py —— 复现「存取件码」链路的 6 个缺陷（见 study/36 号文档）
================================================================================
为什么要有这个脚本
  取件码这条链横跨 云端 DB / 柜机 Flash / 物理格口 三个状态源，
  很多问题是"时序"问题，光看代码不容易说服自己。这个脚本把
  `cloud/server.py` 的业务函数直调一遍，把失败路径打印出来。

怎么做到"不污染 locker.db"
  把 server.DB_PATH 指到临时文件（%TEMP%），再 init_db()。
  跑完后临时库自动删除；仓库里的 cloud/locker.db 一个字节都不会动。

跑法
  cd portfolio
  python study/labs/audit_pickup_code.py

对应的结论编号（study/36-存取件码环节问题清单与方案.md）
  场景1 = P0-1 + P0-2   离线 SET 被吞 -> 仍发通知 -> STATUS 把失败洗白成 picked
  场景2 = P0-3          并发投件分到同一格口（20 轮里 20 轮复现）
  场景3 = P0-3 衍生     同箱两条记录 -> 两个会话两个码 -> 只有一个生效 + 格口被堵
  场景4 = P1-4          云端码不排除柜机本地码 -> 两箱同码 -> 开错箱
"""
import sqlite3
import sys
import tempfile
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "cloud"))
import server  # noqa: E402

TMP = Path(tempfile.gettempdir()) / "locker_audit.db"
if TMP.exists():
    TMP.unlink()
server.DB_PATH = TMP
server.init_db()


def reset(keep_locker=False):
    """清空台账，回到"4 个空格口、柜机离线"的初始状态。"""
    with server.get_db() as db:
        db.execute("DELETE FROM packages")
        db.execute("DELETE FROM notifications")
    server.locker_socket = None
    server.locker_online = False
    server.locker_status_mask = 0
    server.locker_last_seen = None
    if not keep_locker:
        server.locker_box_codes.clear()
    server.start_deposit.__globals__["notifier"].send = (
        lambda *a, **k: (True, {"channel": "log"})
    )


def rows():
    with server.get_db() as db:
        return [tuple(r) for r in db.execute(
            "SELECT id, box_id, status, code, phone_tail FROM packages ORDER BY id"
        ).fetchall()]


def scenario1():
    print("=== 场景1 (P0-1/P0-2)：柜机离线投件 ===")
    reset()
    data, err = server.start_deposit("13800001234")
    print("  start_deposit -> box=%s code=%s locker_ok=%s err=%s"
          % (data["box_id"], data["code"], data["locker_ok"], err))
    res, err = server.confirm_deposit(data["box_id"])
    print("  confirm_deposit -> code=%s notify_ok=%s（离线也发了通知）"
          % (res["code"], res["notify_ok"]))
    print("  台账:", rows())
    server.handle_locker_line("HELLO")
    server.handle_locker_line("STATUS 0 0 1:------|2:------|3:------|4:------")
    print("  柜机上线且码表为空后:", rows())
    print("  -> 用户拿到 %s 却取不出件，台账已变成 picked\n" % res["code"])


def scenario2(rounds=20):
    print("=== 场景2 (P0-3)：并发投件是否分到同一格口（%d 轮）===" % rounds)
    reset()
    dup = 0
    for _ in range(rounds):
        barrier = threading.Barrier(2)
        out, lock = [], threading.Lock()

        def worker(n):
            barrier.wait()
            d, _e = server.start_deposit("1390000000%d" % n)
            with lock:
                out.append(d["box_id"])

        ts = [threading.Thread(target=worker, args=(k,)) for k in (1, 2)]
        [t.start() for t in ts]
        [t.join() for t in ts]
        if out[0] == out[1]:
            dup += 1
        with server.get_db() as db:
            db.execute("DELETE FROM packages")
    print("  %d 轮中有 %d 轮两个请求拿到同一个格口\n" % (rounds, dup))


def scenario3():
    print("=== 场景3 (P0-3 衍生)：两个会话的码只有一个生效 ===")
    reset()
    barrier = threading.Barrier(2)
    got = []

    def worker(phone):
        barrier.wait()
        d, _e = server.start_deposit(phone)
        got.append((phone, d["box_id"], d["code"]))

    ts = [threading.Thread(target=worker, args=(p,))
          for p in ("13800000001", "13800000002")]
    [t.start() for t in ts]
    [t.join() for t in ts]
    for phone, box, code in got:
        print("  会话 %s -> 格口 %d, 屏幕上的取件码 %s" % (phone, box, code))
    res, _e = server.confirm_deposit(got[0][1])
    print("  点『完成投件』实际写入柜机的码 =", res["code"])
    print("  台账:", rows())
    server.finish_pickup(got[0][1])
    print("  取件后台账:", rows())
    print("  box_occupied(%d) = %s  <- 残留 depositing 记录把格口堵住\n"
          % (got[0][1], server.box_occupied(got[0][1])))


def scenario4():
    print("=== 场景4 (P1-4)：云端码与柜机本地码碰撞 ===")
    reset()
    server.locker_box_codes = {2: "111111"}   # 柜机 2 号箱有一个本地生成的码
    server.locker_status_mask = 0b0010        # 2 号占用，1/3/4 空闲

    class FakeRandom(object):
        @staticmethod
        def choice(_seq):
            return "1"

    server.random = FakeRandom()              # 强制生成的码是 111111
    d, _e = server.start_deposit("13800000004")
    print("  新分配的码: %s   柜机 2 号已有的码: %s   同码? %s"
          % (d["code"], server.locker_box_codes[2],
             d["code"] == server.locker_box_codes[2]))
    print("  -> 固件 CodeBox_PickupByCode() 命中第一个槽就返回，可能开错箱\n")


def main():
    scenario1()
    scenario2()
    scenario3()
    scenario4()
    print("临时库：", TMP, "（可手动删除）")


if __name__ == "__main__":
    try:
        main()
    finally:
        try:
            sqlite3.connect(TMP).close()
        except Exception:
            pass
