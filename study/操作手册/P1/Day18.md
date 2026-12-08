# Day 18 · 信号基础（sigaction）

> 阶段 **P1** · 第 3 周 · 2026-12-02 实测 · 索引见 [00-说明.md](00-说明.md)
> 主题定义在 [26-P1-系统编程.md:44](../../26-P1-系统编程.md)：`sigaction` 捕获 SIGINT/SIGTERM，打印「正在退出」再优雅退出。坑 = **优先用 `sigaction`，不用 `signal`**。

**验收结果：过。** 任务 1–3 全过 + 4 道面试题（Q2 全对，Q1/Q4 半，Q3 引子）。

---

## 1. 原理

### 1.1 信号是什么

内核发给进程的**异步通知**：进程在跑自己的事，信号一到，内核打断它，让它去处理（默认动作或你的 handler）。不是进程主动查，是内核硬塞进来。

| 信号 | 编号 | 谁发的 | 默认动作 | 能捕获？ |
|---|---|---|---|---|
| SIGINT | 2 | Ctrl+C | 终止 | 能 |
| SIGTERM | 15 | `kill`（默认） | 终止 | 能 |
| SIGKILL | 9 | `kill -9` | 终止 | **不能**（不可捕获/忽略/阻塞） |

### 1.2 两条路装 handler

- `signal(signo, fn)`：老接口，语义因系统而异（SysV 触发一次就重置、BSD 保持），**不可移植**；Linux 上它只是 `sigaction` 的包装。
- `sigaction(signo, &act, NULL)`：POSIX 标准、行为确定，还能用 `sa_mask` 精确屏蔽「处理期间临时屏蔽哪些信号」、`sa_flags` 控制 `SA_RESTART`。

### 1.3 优雅退出 vs 一刀砍死

SIGTERM 能被捕获 → 进程收到后先打印、**清理资源**（关 fd、刷缓存、释放锁、保存状态）、再退出 = **优雅退出**。SIGKILL 不给这个机会，直接杀。shell 层面的可见判据：

| `jobs` 状态词 | 含义 |
|---|---|
| `Done` | handler 跑完、`_exit(0)` 正常退出 = 优雅退出 |
| `Terminated` | handler 没装、被默认动作杀 = 没捕获 |

---

## 2. 学习目标

用 `sigaction` 捕获 SIGINT/SIGTERM，实现「优雅退出」。

---

## 3. 具体任务（`~/lab/day18/`）

### 任务 1 · 捕获 SIGINT（Ctrl+C）— `s1.c`

```c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

static void on_sigint(int signo)
{
    write(1, "got SIGINT, exiting\n", sizeof("got SIGINT, exiting\n") - 1);
    _exit(0);
}

int main(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    sigaction(SIGINT, &sa, NULL);

    printf("my pid = %d, press Ctrl+C\n", (int)getpid());
    for (;;)
        pause();
    return 0;
}
```

**要点**：`pause()` 挂起等信号；handler 里用 `write` 不用 `printf`（Day19 的伏笔）；`_exit` 不是 `exit`。

### 任务 2 · 捕获 SIGTERM（`kill` 优雅退出，共享 handler）— `s2.c`

```c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

static void on_signal(int signo)
{
    if (signo == SIGINT)
        write(1, "got SIGINT, exiting\n", sizeof("got SIGINT, exiting\n") - 1);
    else if (signo == SIGTERM)
        write(1, "got SIGTERM, exiting\n", sizeof("got SIGTERM, exiting\n") - 1);
    _exit(0);
}

int main(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("my pid = %d\n", (int)getpid());
    for (;;)
        pause();
    return 0;
}
```

**跑法**：`./s2 &` → `jobs`（`Running`）→ `kill -TERM <真实 PID>` → `jobs`（`Done`）。

**今天亲手抓的 bug**：第一次 `jobs` 显示 **`Terminated`**（不是 `Done`）——漏了 `sigaction(SIGTERM, &sa, NULL)` 这一行，SIGTERM 还是默认「直接杀」。补上后变 `Done`。**`Done` vs `Terminated` 就是「优雅退出 vs 一刀砍死」的可见判据。**

### 任务 3 ·【改坏】换回 `signal()` — `s3.c`

```c
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>

static void on_signal(int signo)
{
    if (signo == SIGINT)
        write(1, "got SIGINT, exiting\n", sizeof("got SIGINT, exiting\n") - 1);
    else if (signo == SIGTERM)
        write(1, "got SIGTERM, exiting\n", sizeof("got SIGTERM, exiting\n") - 1);
    _exit(0);
}

int main(void)
{
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    printf("my pid = %d\n", (int)getpid());
    for (;;)
        pause();
    return 0;
}
```

**结果**：Linux 上 `signal` 也能捕获（`Done`），和 `sigaction` 一样——差异在别的 Unix（SysV 触发一次就重置），**跨平台才爆**。

---

## 4. 知识点

1. 信号是内核的**异步通知**，随时打断主流程。
2. **sigaction > signal**（POSIX 标准、可移植、能屏蔽）。
3. SIGKILL / SIGSTOP **不可捕获、不可忽略、不可阻塞**。
4. handler 里只能调 **async-signal-safe** 函数（`write`、`_exit`），不能 `printf`/`malloc`（Day19 展开）。

---

## 5. 面试题

**Q1**：SIGTERM 和 SIGKILL 哪个能捕获？「优雅退出」怎么做？

> SIGTERM(15) 能捕获，SIGKILL(9) 不能（不可捕获/忽略/阻塞）。优雅退出 = 进程收到 SIGTERM 后，先打印「正在退出」、清理资源（关 fd、刷缓存、释放锁、保存状态），再退出。SIGKILL 是最后手段——进程卡死、不响应时才 `kill -9`。

**Q2**：`sigaction` 和 `signal` 的区别？为什么优先 `sigaction`？

> `signal` 是老接口，语义因系统而异（SysV 触发一次就重置为默认、BSD 保持），不可移植；Linux 上 `signal` 只是 `sigaction` 的包装。`sigaction` 是 POSIX 标准、行为确定，还能用 `sa_mask` 精确控制屏蔽、`sa_flags` 控制 `SA_RESTART`。所以工程统一用 `sigaction`。

**Q3**（Day19 引子）：handler 里为什么不能调用 `printf`/`malloc`？

> handler 可能任意时刻打断主流程，而 `printf`/`malloc` 不是 async-signal-safe 的——内部用锁（stdio 锁 / 堆锁）。信号若打断「已拿到锁、正在 `printf`/`malloc`」的主流程，handler 里再调它们就**死锁**。handler 只能用 `write`、`_exit` 等安全函数。

**Q4**：Ctrl+C 发什么信号？后台任务为什么收不到？

> Ctrl+C 发 SIGINT(2)。终端驱动把 SIGINT 发给「前台进程组」（foreground process group），不是发给某个具体进程；后台任务（`&`）在另一个进程组，所以收不到。要杀后台任务只能用 `kill` 点名。

---

## 6. 学完你应该理解

1. 能写 `sigaction` 捕获 SIGINT/SIGTERM 的程序。
2. 说清 `Done` vs `Terminated` 的区别（优雅退出 vs 直接杀）。
3. 说清 `signal` vs `sigaction`，以及为什么工程用 `sigaction`。
4. 说清 SIGKILL 为什么不可捕获。
5. 知道优雅退出的本质是「**清理资源再退出**」，不是「收到信号就 `_exit`」。
