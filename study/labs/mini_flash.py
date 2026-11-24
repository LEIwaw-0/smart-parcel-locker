# -*- coding: utf-8 -*-
"""
mini_flash.py —— 用 60 行在 PC 上复刻"Flash 掉电半写"这个坑。

目的：证明一件事
    【魔数校验】只能识别"这不是我的数据"，
    识别不了"这是我的数据，但只写了一半"。

对应材料：study/02-分层白盒讲义.md 的 L2，study/03-疑点清单与实验.md 的实验 2。

跑法：
    python study/labs/mini_flash.py

你会看到两种布局在同一批"掉电时刻"下的不同结局：
    方案 A（本项目现状）: magic 在偏移 0，先写
    方案 B（改进）      : commit flag 在最后写，数据先写

判据只有一条：load() 返回的表如果不能被信任，就是**脏数据被当成有效数据**。
"""

MAGIC = 0xCFB88125
SECTOR = 1024           # 假装一个扇区 1KB（真实是 128KB）
HDR = 8                 # magic(4) + reserved(4)
TABLE_LEN = 56          # 4 个 CodeEntry × 14 字节
COMMIT_OFF = HDR + TABLE_LEN     # 方案 B 的提交标记位置


def build_A(table):
    """方案 A：magic 在最前面（本项目 codebox.c 的做法）"""
    img = bytearray(b"\xff" * SECTOR)
    img[0:4] = MAGIC.to_bytes(4, "little")
    img[HDR:HDR + TABLE_LEN] = bytes(table)
    return img


def build_B(table):
    """方案 B：数据先写，最后写 magic 作为提交标记"""
    img = bytearray(b"\xff" * SECTOR)
    img[HDR:HDR + TABLE_LEN] = bytes(table)
    img[COMMIT_OFF:COMMIT_OFF + 4] = MAGIC.to_bytes(4, "little")
    return img


def erase_and_write(img, crash_at):
    """模拟 '擦除 → 逐字节写 → 掉电'。crash_at=None 表示正常完成。

    返回 (成功?, 实际写入字节数)
    """
    sector = bytearray(b"\xff" * SECTOR)      # 擦除：整扇区变 0xFF
    for i, b in enumerate(img):
        if crash_at is not None and i >= crash_at:
            return False, i                  # 掉电：后面的字节保持 0xFF
        sector[i] = b
    sector_holder[0] = sector
    return True, len(img)


def load(sector):
    """方案 A 的读取：只看偏移 0 的 magic（= codebox.c:89-101 的逻辑）"""
    if len(sector) < HDR + TABLE_LEN:
        return None, "太短"
    if int.from_bytes(sector[0:4], "little") != MAGIC:
        return None, "magic 不匹配 → 重建（正确）"
    return list(sector[HDR:HDR + TABLE_LEN]), "magic 通过"


def load_B(sector):
    """方案 B 的读取：提交标记在最后"""
    if int.from_bytes(sector[COMMIT_OFF:COMMIT_OFF + 4], "little") != MAGIC:
        return None, "commit 不匹配 → 重建（正确）"
    return list(sector[HDR:HDR + TABLE_LEN]), "commit 通过"


sector_holder = [None]


def run():
    table = [i for i in range(TABLE_LEN)]
    imgA = build_A(table)
    imgB = build_B(table)

    print("=" * 78)
    print("方案 A：magic 在偏移 0（本项目现状）")
    print("=" * 78)
    print("%-10s %-10s %-14s %s" % ("掉电于", "写入字节", "判定", "结论"))
    dirtyA = 0
    for crash in [0, 2, 4, 6, 8, 20, 40, 60, 63, None]:
        ok, n = erase_and_write(imgA, crash)
        sec = bytearray(b"\xff" * SECTOR)
        for i, b in enumerate(imgA[:n]):
            sec[i] = b
        got, why = load(sec)
        if got is not None and got != table:
            verdict = "!! 脏数据被当成有效数据"
            dirtyA += 1
        elif got is None:
            verdict = "重建（可接受）"
        else:
            verdict = "正确"
        print("%-10s %-10s %-14s %s" % ("无" if crash is None else crash, n, why, verdict))

    print()
    print("=" * 78)
    print("方案 B：commit flag 最后写（改进）")
    print("=" * 78)
    print("%-10s %-10s %-14s %s" % ("掉电于", "写入字节", "判定", "结论"))
    dirtyB = 0
    for crash in [0, 2, 4, 6, 8, 20, 40, 60, 63, None]:
        ok, n = erase_and_write(imgB, crash)
        sec = bytearray(b"\xff" * SECTOR)
        for i, b in enumerate(imgB[:n]):
            sec[i] = b
        got, why = load_B(sec)
        if got is not None and got != table:
            verdict = "!! 脏数据被当成有效数据"
            dirtyB += 1
        elif got is None:
            verdict = "重建（可接受）"
        else:
            verdict = "正确"
        print("%-10s %-10s %-14s %s" % ("无" if crash is None else crash, n, why, verdict))

    print()
    print("-" * 78)
    print("方案 A 出现 %d 次 '脏数据被当成有效数据'" % dirtyA)
    print("方案 B 出现 %d 次 '脏数据被当成有效数据'" % dirtyB)
    print()
    print("结论：")
    print("  1) 方案 A 在 'magic 已写、表未写完' 的窗口里，校验会通过但内容是 0xFF。")
    print("     本项目 codebox.c 正是方案 A，所以它防不住这一类掉电。")
    print("  2) 方案 B 把 '最后一个字节' 当作提交点，掉电只会导致'重建'，")
    print("     不会导致'读到脏数据'。这就是最小形态的原子提交。")
    print("  3) 方案 B 依然有窗口：commit 写完、但扇区内容其实被后续改写破坏。")
    print("     工业级做法是 A/B 双扇区轮换 + 序列号 + CRC32。")
    print()
    print("面试怎么说：")
    print("  '我的魔数只能识别格式，不能保证原子性；要真正原子，要么 commit flag，")
    print("   要么 A/B 双扇区 + CRC。我写过模拟器验证过这一点；结果是 A 方案在")
    print("   magic 写完、表没写完的窗口里会读到 0xFF 的脏表。'")


if __name__ == "__main__":
    run()
