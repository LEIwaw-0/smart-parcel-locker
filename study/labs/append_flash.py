# -*- coding: utf-8 -*-
"""
append_flash.py —— 追加式存储（档 2）与 AB 双扇区（档 3）的 PC 掉电模拟器。

对应契约：study/43-取件码追加式存储契约.md
    档 2 = 单扇区追加式 + seq + CRC32 + magic 最后写
    档 3 = 两个扇区各自追加式 + 全局 seq + GC 轮换

跑法：
    python study/labs/append_flash.py

它证明三件事：
    1) 追加式把"每次操作擦一次"变成"每 1927 次操作擦一次"（判据 6）
    2) 档 2 在 GC 擦除窗口掉电会全空；档 3 不会（判据 8 / 9）
    3) 半截记录永不被采纳，且半截槽不可复用（契约 §13.5）

NOR Flash 的物理约束在这里是硬约束，不是注释：
    擦除把整扇区置 0xFF；编程只能把 1 变 0。
    往已编程的字节再写 = PGPERR，模型直接抛异常（板上那个
    while(FLASH_ProgramByte(...) != FLASH_COMPLETE); 会死循环）。
"""

import zlib

MAGIC = 0xCFB88126          # 契约 §2：旧值 0xCFB88125 + 1
REC = 68                    # magic(4) + seq(4) + CodeEntry[4](56) + crc32(4)
TABLE_LEN = 56
SLOTS = 4                   # 加速脚手架：每扇区只容 4 条（真实是 1927）
SECTOR = REC * SLOTS


class ProgramError(Exception):
    pass


def u32(b):
    return int.from_bytes(b, "little")


def p32(v):
    return (v & 0xFFFFFFFF).to_bytes(4, "little")


def seq_newer(a, b):
    """契约 §4：有符号差值天然处理 uint32 回绕"""
    return ((a - b) & 0xFFFFFFFF) > 0 and ((a - b) & 0xFFFFFFFF) < 0x80000000


class Flash:
    """一个扇区。crash_at 是"本次操作已写入多少字节后掉电"。"""

    def __init__(self, size=SECTOR):
        self.data = bytearray(b"\xff" * size)
        self.size = size
        self.erase_count = 0

    def erase(self, budget):
        """擦除。budget 是掉电预算（字节数）；None = 不掉的。
        掉电时模型取"前 k 字节已擦成 FF、其余保持原值"这种最坏残留。"""
        self.erase_count += 1
        if budget is None:
            self.data = bytearray(b"\xff" * self.size)
            return None
        k = min(budget, self.size)
        for i in range(k):
            self.data[i] = 0xFF
        return budget - k          # 剩余预算；<=0 表示电就在这里断的

    def program(self, off, buf, budget):
        """编程。返回剩余预算；None = 不掉电；<=0 表示电在这里断的。"""
        for i, b in enumerate(buf):
            if budget is not None:
                if budget <= 0:
                    return 0
                budget -= 1
            cur = self.data[off + i]
            if (cur & b) != b:
                raise ProgramError("offset %d: %02X -> %02X 需要 0->1" %
                                   (off + i, cur, b))
            self.data[off + i] = cur & b
        return budget


def build_record(seq, table):
    """返回按**物理写入顺序**排列的 (偏移, 字节) 块：seq -> table -> crc -> magic。
    CRC 覆盖偏移 0..63（含 magic），所以先算好再写，magic 仍然最后落。"""
    body = bytearray(b"\xff" * REC)
    body[0:4] = p32(MAGIC)
    body[4:8] = p32(seq)
    body[8:8 + TABLE_LEN] = bytes(table)
    body[64:68] = p32(zlib.crc32(bytes(body[0:64])))
    return [(4, body[4:8]), (8, body[8:64]), (64, body[64:68]), (0, body[0:4])]


def scan(flash):
    """契约 §4 + §13.5。返回 (最优记录, 第一个全 FF 空槽偏移)。
    最优记录 = (seq, table) 或 None。

    **必须扫完整个扇区，不能遇到第一个全 FF 槽就 break。**
    擦除被掉电打断时，扇区前段可能已变成 FF 而后段仍是有效记录；
    提前 break 会把这些仍然有效的记录当成不存在（本模拟器实测抓到过）。
    """
    best = None
    next_off = None
    for off in range(0, flash.size - REC + 1, REC):
        rec = flash.data[off:off + REC]
        if all(b == 0xFF for b in rec):
            if next_off is None:
                next_off = off           # 只有整槽全 FF 才算空
            continue
        if u32(rec[0:4]) != MAGIC:
            continue                     # 半截 / 旧格式 → 废弃该槽，继续往后
        if zlib.crc32(bytes(rec[0:64])) != u32(rec[64:68]):
            continue                     # CRC 坏 → 废弃
        seq = u32(rec[4:8])
        if best is None or seq_newer(seq, best[0]):
            best = (seq, list(rec[8:8 + TABLE_LEN]))
    return best, next_off


class Store2:
    """档 2：单扇区追加式"""

    name = "档2 单扇区追加式"

    def __init__(self, flashes):
        self.flashes = flashes
        self.seq = 0
        self.table = None
        self.next_off = 0

    def load(self):
        best, nxt = scan(self.flashes[0])
        if best is None:
            self.seq, self.table, self.next_off = 0, None, 0
        else:
            self.seq, self.table = best
            self.next_off = nxt if nxt is not None else None
        return self.table

    def save(self, table, budget=None):
        if self.next_off is None:                 # 写满 → GC
            budget = self.flashes[0].erase(budget)
            if budget is not None and budget <= 0:
                return
            self.next_off = 0
        for off, buf in build_record(self.seq + 1, table):
            budget = self.flashes[0].program(self.next_off + off, buf, budget)
            if budget is not None and budget <= 0:
                return
        self.seq += 1
        self.table = list(table)
        self.next_off += REC
        if self.next_off + REC > self.flashes[0].size:
            self.next_off = None


class Store3:
    """档 3：AB 双扇区，各自追加式，全局 seq，GC 只擦非当前有效扇区"""

    name = "档3 AB双扇区+追加式"

    def __init__(self, flashes):
        self.flashes = flashes
        self.seq = 0
        self.table = None
        self.active = 0
        self.next_off = 0

    def load(self):
        best = None
        act = 0
        nxt = 0
        for i, fl in enumerate(self.flashes):
            b, n = scan(fl)
            if b is not None and (best is None or seq_newer(b[0], best[0])):
                best, act, nxt = b, i, (n if n is not None else None)
        if best is None:
            self.seq, self.table, self.active, self.next_off = 0, None, 0, 0
        else:
            self.seq, self.table = best
            self.active, self.next_off = act, nxt
        return self.table

    def save(self, table, budget=None):
        if self.next_off is None:                 # 活动扇区写满 → GC
            other = 1 - self.active
            budget = self.flashes[other].erase(budget)  # ← 此刻活动扇区仍满且有效
            if budget is not None and budget <= 0:
                return
            self.active, self.next_off = other, 0
        fl = self.flashes[self.active]
        for off, buf in build_record(self.seq + 1, table):
            budget = fl.program(self.next_off + off, buf, budget)
            if budget is not None and budget <= 0:
                return
        self.seq += 1
        self.table = list(table)
        self.next_off += REC
        if self.next_off + REC > fl.size:
            self.next_off = None


def fresh(cls):
    n = 1 if cls is Store2 else 2
    return cls([Flash() for _ in range(n)])


def verdict(got, old, new):
    if got is None:
        return "全空"
    if got == new:
        return "完整新版"
    if got == old:
        return "完整旧版"
    return "!! 脏数据"


def crash_matrix(cls, warm_writes):
    """在 save() 的每一个字节边界掉电，重启后 load()，看拿到什么。

    warm_writes = 预热写入条数。等于 SLOTS 的整数倍时，活动扇区恰好写满，
    被测的那次 save 会先走 GC（擦除）再追加 —— 这才是擦除窗口。
    """
    rows = []
    warm = fresh(cls)
    old = [0x11] * TABLE_LEN
    warm.save(old)
    for k in range(1, warm_writes):
        old = [0x20 + k] * TABLE_LEN
        warm.save(old)
    new = [0x99] * TABLE_LEN

    gc = (warm_writes % SLOTS == 0)
    total = REC + (SECTOR if gc else 0)
    for cut in range(0, total + 1):
        st = fresh(cls)
        for i in range(len(warm.flashes)):
            st.flashes[i].data = bytearray(warm.flashes[i].data)
            st.flashes[i].erase_count = 0
        st.load()
        st.save(new, budget=cut)
        got = fresh(cls)
        for i in range(len(st.flashes)):
            got.flashes[i].data = bytearray(st.flashes[i].data)
        rows.append((cut, verdict(got.load(), old, new)))
    ok = fresh(cls)
    for i in range(len(warm.flashes)):
        ok.flashes[i].data = bytearray(warm.flashes[i].data)
    ok.load()
    ok.save(new)
    got = fresh(cls)
    for i in range(len(ok.flashes)):
        got.flashes[i].data = bytearray(ok.flashes[i].data)
    rows.append(("无", verdict(got.load(), old, new)))
    return rows


def collapse(rows):
    """把连续相同结论压成区间，便于阅读"""
    out = []
    for cut, v in rows:
        if out and out[-1][2] == v:
            out[-1][1] = cut
        else:
            out.append([cut, cut, v])
    return out


def show(title, rows):
    print("=" * 74)
    print(title)
    print("=" * 74)
    print("%-14s %s" % ("掉电字节区间", "重启后 load() 拿到"))
    for a, b, v in collapse(rows):
        span = str(a) if a == b else "%s..%s" % (a, b)
        print("%-14s %s" % (span, v))
    print()


def endurance_check():
    print("=" * 74)
    print("判据 6：擦除次数（每扇区容量 %d 条的加速脚手架）" % SLOTS)
    print("=" * 74)
    for cls in (Store2, Store3):
        st = fresh(cls)
        st.load()
        for k in range(40):
            st.save([k] * TABLE_LEN)
        er = sum(f.erase_count for f in st.flashes)
        print("%-22s 写 40 次 → 擦除 %d 次" % (cls.name, er))
    print("现状（整擦整写）        写 40 次 → 擦除 40 次")
    print()


def rotation_check():
    print("=" * 74)
    print("判据 10：档 3 两扇区轮换")
    print("=" * 74)
    st = fresh(Store3)
    st.load()
    seq_act = []
    for k in range(20):
        st.save([k] * TABLE_LEN)
        seq_act.append("AB"[st.active])
    print("活动扇区序列: " + "".join(seq_act))
    print("擦除次数: A=%d B=%d" % (st.flashes[0].erase_count, st.flashes[1].erase_count))
    print()


def halfslot_check():
    print("=" * 74)
    print("契约 §13.5：半截槽不可复用")
    print("=" * 74)
    st = fresh(Store2)
    st.load()
    st.save([0x11] * TABLE_LEN)
    st.save([0x22] * TABLE_LEN, budget=20)      # 第二条写一半掉电
    got = fresh(Store2)
    got.flashes[0].data = bytearray(st.flashes[0].data)
    got.load()
    print("半截后 load() = %s" % verdict(got.table, [0x11] * TABLE_LEN, None))
    print("next_off = %s（必须是 %d，不能是 %d）" % (got.next_off, 2 * REC, REC))
    got.save([0x33] * TABLE_LEN)                # 若误复用半截槽 → ProgramError
    chk = fresh(Store2)
    chk.flashes[0].data = bytearray(got.flashes[0].data)
    print("跳过半截槽再写 → %s" % verdict(chk.load(), None, [0x33] * TABLE_LEN))
    print()


def seqwrap_check():
    print("=" * 74)
    print("契约 §4：seq 回绕比较")
    print("=" * 74)
    for a, b in [(0, 0xFFFFFFFF), (1, 0xFFFFFFFF), (0xFFFFFFFF, 0), (5, 3)]:
        print("seq_newer(%d, %d) = %s" % (a, b, seq_newer(a, b)))
    print()


def run():
    print("记录 %d 字节，每扇区 %d 条（脚手架；真实 131072/68 = 1927 条）" % (REC, SLOTS))
    print()
    endurance_check()
    show("档 2 · 普通追加中掉电（不触发 GC）", crash_matrix(Store2, 2))
    show("档 2 · 首次 GC 擦除窗口掉电（判据 8）", crash_matrix(Store2, SLOTS))
    show("档 3 · 普通追加中掉电", crash_matrix(Store3, 2))
    show("档 3 · 首次 GC 掉电（擦空扇区 B）", crash_matrix(Store3, SLOTS))
    show("档 3 · 第二次 GC 掉电（擦掉曾持有数据的 A）判据 9", crash_matrix(Store3, 2 * SLOTS))
    rotation_check()
    halfslot_check()
    seqwrap_check()
    print("-" * 74)
    print("读法：")
    print("  '完整旧版' / '完整新版' 都算通过 —— 掉电只允许回退到上一个提交点。")
    print("  '全空' 在档 2 的 GC 窗口里是**预期结果**（契约判据 8）；")
    print("  在档 3 里出现 '全空' 或 '!! 脏数据' 就是设计错了（契约判据 9）。")


if __name__ == "__main__":
    run()