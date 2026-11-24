# -*- coding: utf-8 -*-
"""
fake_locker.py —— 用 Python 冒充一台柜机，验证 cloud/server.py 的协议。

对应材料：study/03-疑点清单与实验.md 的实验 3。

前置：
    1) cd cloud && pip install -r requirements.txt
    2) python server.py            （另开一个终端，它会监听 8090 和 8000）

跑法：
    python study/labs/fake_locker.py            # 默认 127.0.0.1:8090
    python study/labs/fake_locker.py 192.168.1.5 8090

它会：
    - 连上服务器，发 HELLO
    - 发一条 STATUS（占用 1 和 3，门 2 开着）
    - 发 DEPOSITED 1 / PICKED 3
    - 打印收到的所有下行指令

然后你去浏览器打开 http://127.0.0.1:8000 看后台是否同步，
再点"远程开锁"，观察这个脚本是否收到 OPEN n。

注意：协议是 GBK 字节，不是 UTF-8。这就是 server.py 里 .encode("gbk") 的原因。
"""
import socket
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8090


def send(sock, line):
    """柜机上行：一行一条，\n 结尾，GBK 编码。"""
    print("  >> %s" % line)
    sock.sendall((line + "\n").encode("gbk", errors="ignore"))


def drain(sock, seconds=1.0):
    """收服务器下行，直到静默。"""
    sock.settimeout(0.3)
    end = time.time() + seconds
    buf = b""
    while time.time() < end:
        try:
            chunk = sock.recv(1024)
            if not chunk:
                print("  << [服务器关闭连接]")
                return
            buf += chunk
        except socket.timeout:
            continue
        except OSError:
            return
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            if line.strip():
                print("  << %s" % line.decode("gbk", "replace"))


def main():
    print("连接 %s:%d ..." % (HOST, PORT))
    with socket.create_connection((HOST, PORT), timeout=5) as s:
        print("已连接\n")

        print("[1] 上线握手")
        send(s, "HELLO")
        drain(s, 0.5)

        print("\n[2] 上报状态：1/3 格占用，2 格门开")
        # STATUS <occ_mask> <door_mask> <snapshot>
        #   occ  = 0b0101 = 5   (box1, box3)
        #   door = 0b0010 = 2   (box2)
        send(s, "STATUS 5 2 1:123456|2:------|3:654321|4:------")
        drain(s, 0.5)

        print("\n[3] 投件完成 / 取件完成")
        send(s, "DEPOSITED 1")
        send(s, "PICKED 3")
        drain(s, 0.5)

        print("\n[4] 故意发一条非法指令（看服务器容错，不应崩溃）")
        send(s, "OPEN abc")
        send(s, "TOTALLY_UNKNOWN 1 2 3")
        drain(s, 0.5)

        print("\n[5] 等 20 秒，看后台是否给你下发指令")
        print("    现在去 http://%s:8000 点'远程开锁'，或等柜机的 2s STATUS 节奏" % HOST)
        try:
            drain(s, 20)
        except KeyboardInterrupt:
            pass

        print("\n[6] 断开（服务器应在 90s 宽限期后判定离线）")
    print("结束")


if __name__ == "__main__":
    main()
