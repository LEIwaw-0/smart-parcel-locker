# Day 11-R · 重过（闭卷版，2026-11-19）

> 阶段 **P1** · 由 `P1-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

> **目的**：把"跟着敲过一遍"变成"合上文档能写、能预测改动后果"。
> **规则**：**前 40 分钟不许翻文档**。卡住了先在纸上写个"卡"字，继续往下做。
> **总时长**：约 75 分钟。

### 阶段 1 · 闭卷诊断（15 分钟，不许查）

在白纸上回答这 6 题，**每题的答案是"一句话"，不是一段话**：

| # | 题 | 我的答案 |
|---|---|---|
| 1 | `write` 返回成功后，数据在哪？ | |
| 2 | `fsync` 和 `fdatasync` 差什么？ | |
| 3 | 为什么 `fsync` 必须在 `rename` **之前**？ | |
| 4 | 为什么还要 `fsync` 父目录？ | |
| 5 | `kill -9` 和"掉电"丢的是**同一层**的东西吗？ | |
| 6 | 临时文件为什么必须和目标**同目录**？ | |

**判据**：6 题里答不出 3 题以上 → 说明之前确实是复刻，这次重过很必要（正常，不丢人）。

### 阶段 2 · 凭记忆重写（25 分钟）

```bash
mv ~/lab/day11 ~/lab/day11.bak     # 先把旧的挪走，不许偷看
mkdir -p ~/lab/day11 && cd ~/lab/day11
vi atomic_save.c                   # 不看文档，凭记忆写
```

**必须包含的五步**（写不出就卡在那，别翻文档）：

```
① 同目录 tmp 名
② open + write + 检查返回值
③ fsync(fd)
④ rename(tmp, path)
⑤ open(".") + fsync(dir)
```

写完编译、跑通、自己写个 check 验证：

```bash
gcc -Wall -Wextra atomic_save.c -o atomic_save
./atomic_save && ls -l data.bin
```

**然后才允许翻文档对照**，把"我漏了什么/写错了什么"记下来——**这些就是你的盲区清单**。

### 阶段 3 · 删一行实验（20 分钟）★ 本次重过的核心

**不用写四份代码**：一个程序 + 一个参数就能跑完四个变体。

```bash
cd ~/lab/day11
cat > atomic_variants.c <<'EOF'
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* variant: 0=完整 1=直接覆写 2=删fsync(fd) 3=tmp跨盘 4=删fsync(目录) */
static int save(int variant, const char *path, char fill)
{
    char tmp[256];
    if (variant == 3) snprintf(tmp, sizeof tmp, "/tmp/atomic_cross.tmp");
    else              snprintf(tmp, sizeof tmp, "%s.tmp", path);

    char buf[65536];
    memset(buf, fill, sizeof buf);

    if (variant == 1) {                       /* B：直接覆写，不用 tmp/rename */
        int fd = open(path, O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if (fd < 0) { perror("open"); return -1; }
        if (write(fd, buf, 32768) != 32768) { perror("write"); close(fd); return -1; }
        usleep(200000);                       /* ★ 只写一半就停住，给 kill 留窗口 */
        if (write(fd, buf, 32768) != 32768) { perror("write2"); close(fd); return -1; }
        close(fd);
        return 0;
    }

    int fd = open(tmp, O_WRONLY|O_CREAT|O_TRUNC, 0644);
    if (fd < 0) { perror("open tmp"); return -1; }
    if (write(fd, buf, sizeof buf) != (ssize_t)sizeof buf) { perror("write"); close(fd); return -1; }

    if (variant != 2) {                       /* A：删 fsync(fd) */
        if (fsync(fd) < 0) { perror("fsync"); close(fd); return -1; }
    }
    close(fd);

    usleep(200000);                           /* ★ 窗口：fsync 之后、rename 之前 */

    if (rename(tmp, path) < 0) { perror("rename"); return -1; }

    if (variant != 4) {                       /* C：删 fsync(目录) */
        int dfd = open(".", O_RDONLY|O_DIRECTORY);
        if (dfd >= 0) { fsync(dfd); close(dfd); }
    }
    return 0;
}

int main(int argc, char **argv)
{
    int  v    = (argc > 1) ? atoi(argv[1]) : 0;
    char fill = (argc > 2) ? argv[2][0] : 'B';
    return save(v, "data.bin", fill) < 0 ? 1 : 0;
}
EOF
gcc -Wall -Wextra atomic_variants.c -o av

# 基线（必须先过）
rm -f data.bin data.bin.tmp /tmp/atomic_cross.tmp
./av 0 B && ./check2                        # 必须 OK (version B)
```

**命令说明**：
- `variant` 用参数传，所以**一份代码跑四个实验**
- `usleep(200000)` = 200ms 窗口，`sleep 0.1` 一定打得中（不用赌）
- `variant == 1` 只写 32768 字节就停 → 故意制造"半截"
- `variant == 3` 把 tmp 放 `/tmp` → 跨文件系统

**先填预测表（动手前）**：

| # | 变体 | 跑法 | 你的预测 | 实际 | 对? |
|---|---|---|---|---|---|
| **0** | 完整（基线） | 正常跑 | 应 `OK (version B)` | | |
| **1** | 直接覆写 | kill 在写一半 | | | |
| **2** | 删 `fsync(fd)` | kill 在窗口内 | | | |
| **3** | tmp 跨盘 | 正常跑（不用 kill） | | | |
| **4** | 删 `fsync(目录)` | kill 在 rename 之后 | | | |

**跑法（一条一条来）**：

```bash
cd ~/lab/day11

# 变体 1：直接覆写，杀在"只写了一半"的那一刻
./av 1 C & pid=$!; sleep 0.1; ps -p $pid >/dev/null && kill -9 $pid; wait $pid 2>/dev/null
ls -l data.bin; ./check2

# 变体 2：删 fsync(fd)，杀在 fsync 那一步
./av 2 C & pid=$!; sleep 0.1; ps -p $pid >/dev/null && kill -9 $pid; wait $pid 2>/dev/null
ls -l data.bin data.bin.tmp 2>/dev/null; ./check2

# 变体 3：tmp 跨盘（不用 kill，看 rename 报什么）
./av 3 C; echo "exit=$?"; ./check2

# 变体 4：删 fsync(目录)，杀在 rename 之后
./av 4 C & pid=$!; sleep 0.1; ps -p $pid >/dev/null && kill -9 $pid; wait $pid 2>/dev/null
ls -l data.bin data.bin.tmp 2>/dev/null; ./check2
```

**命令说明**：
- `pid=$!` 紧跟 `&`，抓住刚启动的后台进程（比 `%1` 可靠）
- `ps -p $pid >/dev/null && kill -9 $pid`：**先确认它还在，再杀**（避免"打空"）
- `wait $pid 2>/dev/null`：回收子进程，防止僵尸

**关键提示（做完再看）**：

| 变体 | 正确预期 | 为什么 |
|---|---|---|
| **1** | `data.bin` 变成 **32768 字节**，`check2` 报 `SHORT` | 直接覆写毁掉了旧数据，新数据只写一半 |
| **2** | `data.bin` 仍是**完整的旧版本**，`check2` 仍 `OK` | `kill -9` **不丢页缓存**！所以测不出"缺 fsync" |
| **3** | `rename` **立刻失败**：`rename: Invalid cross-device link`，`exit=1` | 跨文件系统返回 **EXDEV**，**不会**自动复制 |
| **4** | `data.bin` 是**完整的新版本**，`check2` 仍 `OK` | 同上，`kill -9` 测不出"缺 fsync(目录)" |

**做完这四个，你就拿到了面试要的三句话**：
1. "`kill -9` 丢用户态缓冲，掉电丢页缓存——**测 fsync 必须真断电**。"
2. "直接覆写会留下半截文件；临时文件 + rename 才保证只有完整新旧两态。"
3. "跨文件系统 rename 返回 EXDEV，所以 tmp 必须同目录。"

**★ 本轮最重要的收获不是结果，是"变体 2、4 测不出来"这件事**：

> **两个实验"通过"了，但它们证明不了任何东西**——因为 `kill -9` 根本碰不到页缓存这一层。
> **"通过"和"证明了"是两件事。** 这是可观测性里最贵的教训。

### 阶段 4 · 出声讲（10 分钟）

**不看任何材料**，录 3 分钟，讲这四句：

```
① write 只进页缓存 → ② fsync 才落盘 → ③ rename 原子换名 → ④ fsync 目录让名字也落盘
```

然后回答一个问题：**"如果只能保留其中一步，你会保留哪一步？为什么？"**
（提示：想"哪一步缺了会导致数据彻底不可恢复"）

### 阶段 5 · 归档（5 分钟）

把阶段 1 的"答不出的题"和阶段 3 的"预测错的项"写进 [log.md](../log.md) §5（我以为 X 实际 Y）。

**这两类东西，就是你真正的盲区。**

### 通过判据

| # | 判据 |
|---|---|
| 1 | 阶段 1 的 6 题，能答出 **≥5 题** |
| 2 | 阶段 2 能**不看文档**写出五步 |
| 3 | 阶段 3 的 4 个变体，**预测对了 ≥3 个** |
| 4 | 阶段 4 能讲满 2 分钟不卡 |

**全过 = Day 11 真的通了**；有 2 条没过 → 明天再重过一轮阶段 3、4。

---

