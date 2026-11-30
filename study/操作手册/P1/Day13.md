# Day 13 · 进程与 fork / exec

> 阶段 **P1** · 由 `P1-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：

**① 进程 = 程序 + 运行状态**

| 进程里有什么 | 说明 |
|---|---|
| 地址空间 | 代码段、数据段、堆、栈（**每个进程独立**） |
| **fd 表** | 打开的文件（`fork` 会复制，`exec` 保留） |
| 寄存器 / PC | 执行到哪 |
| 信号处理表、PID、PPID | 身份与配置 |

**同一个程序跑两次 = 两个进程**，各有独立地址空间。

**② `fork()`：复制一个几乎一样的自己**

```c
pid_t pid = fork();
if (pid == 0)        { /* 子进程 */ }
else if (pid > 0)    { /* 父进程，pid 是子进程号 */ }
else                 { /* 失败，errno */ }
```

**返回值是唯一区分点**——这不是 bug，是设计：**一次调用，两个返回值**，父子各自拿一条路径往下走。

**内核用「写时复制（COW）」实现**：fork 时不真的复制内存，父子共享同一份物理页，**谁写谁才复制**。所以 fork 很便宜。

**③ `exec*()`：替换自己，不是新建**

```
fork → 得到一个新进程（还是原来那个程序）
exec → 把这个进程的代码段换成另一个程序
```

**关键**：`exec` **不创建新进程**，**PID 不变**，而且是**一次性**的——成功就不返回，只有失败才返回 -1。

**④ `wait / waitpid`：回收子进程**

- 子进程退出后，内核保留它的**退出状态**，等父进程来取
- **父进程不 wait** → 子进程变**僵尸（Z）**：已死但占着 PID 和进程表项
- **父进程先死** → 子进程变**孤儿**。教科书说归 **PID 1**，**本机实测不是**：11-24 测得 `ppid=1394`、11-30 复现 `ppid=1409`，那是你用户的 `systemd --user` 实例（它用 `PR_SET_CHILD_SUBREAPER` 把收养权拿走了，**它的 PPID 才是 1**）。见本文末尾实测与 [Day16.md](Day16.md) §1.4

**⑤ `exit()` vs `_exit()`**

| 函数 | 做什么 |
|---|---|
| `exit(status)` | 刷 **stdio 缓冲**、调用 `atexit` 钩子、再退出 |
| `_exit(status)` | **直接死**，不刷缓冲、不跑钩子 |

**fork 之后子进程应该用 `_exit`**——否则父进程缓冲区里没刷的数据会被**刷两次**（父子各一次）。

**学习目标**：用 `fork`/`exec`/`wait` 写一个能跑 `ls`、`echo` 的 mini shell，并能解释僵尸、孤儿、缓冲重复

**具体任务**：

1. **fork 基本：看返回值分叉**
   ```bash
   mkdir -p ~/lab/day13 && cd ~/lab/day13
   cat > f1.c <<'EOF'
   #include <stdio.h>
   #include <unistd.h>
   #include <sys/wait.h>
   int main(void)
   {
       printf("before fork: pid=%d\n", (int)getpid());
       pid_t pid = fork();
       if (pid == 0)       printf("child : pid=%d ppid=%d (fork 返回 0)\n", (int)getpid(), (int)getppid());
       else if (pid > 0) { printf("parent: pid=%d (fork 返回 %d)\n", (int)getpid(), (int)pid); wait(NULL); }
       else                perror("fork");
       printf("after  fork: pid=%d\n", (int)getpid());
       return 0;
   }
   EOF
   gcc -Wall -Wextra f1.c -o f1
   ./f1
   ```
   命令说明：
   - `getpid()` 自己 PID；`getppid()` 父 PID
   - `fork()` 在父进程里返回**子 PID**，在子进程里返回 **0**
   - `wait(NULL)` 父等子结束（不取状态）

   **你应该看到**：`before fork` **只出现一次**（fork 前的代码只跑一次），`after fork` 出现**两次**（父子各一次）。

2. **★ fork 与 stdio 缓冲：输出凭空多一份**
   ```bash
   cat > f2.c <<'EOF'
   #include <stdio.h>
   #include <unistd.h>
   #include <sys/wait.h>
   int main(void)
   {
       printf("hello");          /* 注意：没有 \n → 留在缓冲区里 */
       fork();
       wait(NULL);
       return 0;
   }
   EOF
   gcc -Wall -Wextra f2.c -o f2
   ./f2; echo
   ./f2 | cat; echo
   ```
   命令说明：
   - `printf("hello")` **没有换行**，输出到终端时是行缓冲 → 还没刷出去
   - `fork` 会**复制整个用户态缓冲区**→ 父子各有一份 "hello"
   - 各自退出时刷新 → **打印两次**

   **你应该看到**：直接跑可能一次或两次（看终端缓冲模式）；**接管道时一定两次** `hellohello`。

   **结论**：**fork 之前一定要 `fflush(stdout)`，或者子进程用 `_exit`。**

3. **fork + exec：跑别的程序**
   ```bash
   cat > f3.c <<'EOF'
   #include <stdio.h>
   #include <unistd.h>
   #include <sys/wait.h>
   int main(void)
   {
       pid_t pid = fork();
       if (pid == 0) {
           execlp("ls", "ls", "-l", "/etc", (char *)NULL);
           perror("execlp");      /* 只有 exec 失败才会到这里 */
           _exit(127);            /* ★ 用 _exit，不用 exit */
       }
       int st = 0;
       waitpid(pid, &st, 0);
       if (WIFEXITED(st)) printf("child exit code = %d\n", WEXITSTATUS(st));
       return 0;
   }
   EOF
   gcc -Wall -Wextra f3.c -o f3
   ./f3 | head -5
   ```
   命令说明：
   - `execlp("ls", "ls", "-l", "/etc", NULL)`：`l`=参数列表形式，`p`=用 `PATH` 找程序
   - **成功时 exec 不返回**；返回就是失败
   - `_exit(127)`：约定用 127 表示"命令找不到"
   - `waitpid(pid, &st, 0)`：等指定子进程
   - `WIFEXITED(st)` 判断是否正常退出，`WEXITSTATUS(st)` 取退出码

   **你应该看到**：`/etc` 的列表 + `child exit code = 0`。

4. **【改坏】不 wait → 僵尸进程**
   ```bash
   cat > f4.c <<'EOF'
   #include <stdio.h>
   #include <unistd.h>
   int main(void)
   {
       pid_t pid = fork();
       if (pid == 0) { _exit(0); }        /* 子进程立刻退出 */
       printf("child pid = %d, parent sleeps 20s (not waiting)\n", (int)pid);
       sleep(20);                          /* 父不 wait，直接睡 */
       return 0;
   }
   EOF
   gcc -Wall -Wextra f4.c -o f4
   ./f4 &
   sleep 1
   ps -o pid,ppid,stat,cmd -p $(pgrep -n f4) --ppid $(pgrep -n f4) 2>/dev/null
   ps -eo pid,ppid,stat,cmd | grep -E "f4|defunct"
   ```
   命令说明：
   - `defunct` 就是僵尸的标记，`STAT` 列显示 `Z`
   - 僵尸**杀不掉**（它已经死了，`kill -9` 无效）

   **你应该看到**：一行 `Z` 状态的 `[f4] <defunct>`，PPID 是父进程。

5. **【改坏】父进程先死 → 孤儿**
   ```bash
   cat > f5.c <<'EOF'
   #include <stdio.h>
   #include <unistd.h>
   int main(void)
   {
       pid_t pid = fork();
       if (pid == 0) { sleep(30); _exit(0); }     /* 子进程活着 */
       printf("parent exits immediately, child pid=%d\n", (int)pid);
       return 0;                                   /* 父立刻退出 → 子成孤儿 */
   }
   EOF
   gcc -Wall -Wextra f5.c -o f5
   ./f5
   sleep 1
   ps -o pid,ppid,stat,cmd -p $(pgrep -n -f "f5" ) 2>/dev/null || true
   pgrep -af f5
   ```
   **你应该看到**：子进程还活着，但 **PPID 变了**——**不是变成 1**，而是变成你那个 `systemd --user` 实例的号（11-24 = 1394，11-30 = 1409，**每次登录都可能不同**）。跑之前先拿到它：`pgrep -u "$USER" -x systemd`

6. **写一个 mini shell（今天的产出）**
   ```bash
   cat > mini_sh.c <<'EOF'
   #include <stdio.h>
   #include <string.h>
   #include <unistd.h>
   #include <sys/wait.h>

   int main(void)
   {
       char line[256];
       while (1) {
           printf("mysh> ");
           fflush(stdout);                       /* ★ 提示符必须立刻出来 */
           if (!fgets(line, sizeof line, stdin)) break;
           line[strcspn(line, "\n")] = 0;        /* 去掉换行 */
           if (line[0] == 0) continue;
           if (!strcmp(line, "exit")) break;

           pid_t pid = fork();
           if (pid == 0) {
               execlp(line, line, (char *)NULL); /* 只支持"命令 + 无参数" */
               perror(line);
               _exit(127);
           }
           int st = 0;
           waitpid(pid, &st, 0);
           if (WIFEXITED(st) && WEXITSTATUS(st) != 0)
               printf("[exit %d]\n", WEXITSTATUS(st));
       }
       return 0;
   }
   EOF
   gcc -Wall -Wextra mini_sh.c -o mini_sh
   ./mini_sh
   ```
   试：`ls`、`pwd`、`date`、`nosuchcmd`（看 127）、`exit`。

7. **盲敲**：删掉 `~/lab/day13`，不看文档重写 `mini_sh.c`

**知识点**：
- **`fork` 返回值三态**：`>0` 父（子 PID）/ `0` 子 / `-1` 失败
- **COW（写时复制）**：fork 便宜的原因
- **`exec` 不创建进程**：PID 不变，成功不返回
- **僵尸 Z**：子已死、父未 `wait`；`kill -9` **杀不掉**
- **孤儿**：父先死，被**子收割者（subreaper）**收养——本机是 `systemd --user`（实测 1394 / 1409），只有没有 subreaper 时才落到 PID 1
- **`fork` 后子进程用 `_exit`**：避免把父的 stdio 缓冲刷两次
- **`waitpid` + `WIFEXITED/WEXITSTATUS`** 才能拿到子进程退出码

**面试题**：

**Q1（概念）**：`fork` 的返回值为什么父子不同？怎么用它区分？
**答案**：`fork` 在**父进程**里返回**子进程 PID**（父需要知道去 wait 谁），在**子进程**里返回 **0**（子进程本来就知道自己是谁，用 `getpid()` 即可）。失败返回 -1。所以标准写法是 `if (pid == 0) 子逻辑; else if (pid > 0) 父逻辑; else 错误`。这是"一次调用、两个返回值"的经典设计。

**Q2（概念）**：僵尸进程和孤儿进程有什么区别？怎么避免僵尸？
**答案**：**僵尸**是"子进程已退出，但父进程没 `wait`"，内核保留其退出状态 → 占用 PID/进程表项，**`kill -9` 也杀不掉**（它已经死了）。**孤儿**是"父进程先退出"，子进程被**子收割者**收养、正常运行——本机实测收养者是 `systemd --user`（1394 / 1409），**不是 PID 1**；只有没有 subreaper 时才轮到 1 号。避免僵尸：父进程要 `wait/waitpid`；或设置 `SIGCHLD` 处理；或 `signal(SIGCHLD, SIG_IGN)` 让内核自动回收。

**Q3（概念）**：`exec` 之后原来的程序还在吗？PID 会变吗？为什么"exec 成功不返回"？
**答案**：`exec` 用新程序的镜像**替换**当前进程的代码段/数据段/堆栈，原程序的代码**不再存在**；但 **PID 不变**（还是同一个进程，只是换了"内容"）。成功时新程序从 `main` 开始执行，**原来的调用栈已经没了**，所以 `exec` 不可能"返回"；只有失败（找不到程序/没权限）才返回 -1。

**Q4（概念）**：为什么 `fork` 之后子进程要用 `_exit()` 而不是 `exit()`？
**答案**：`exit()` 会**刷新 stdio 缓冲区**并执行 `atexit` 钩子。而 `fork` 时**父进程的缓冲区被完整复制**给子进程，如果父子都用 `exit`，缓冲区内容会被**刷两次**（输出重复）。`_exit()` 直接终止、不刷缓冲，所以子进程应该用它。另外 `exit` 还会跑父进程注册的清理函数，在子进程里执行通常是不对的。

**学完你应该理解**：
1. **进程 = 程序 + 独立状态**（地址空间、fd 表、寄存器）
2. **`fork` 复制自己、`exec` 替换自己**——两个动作配合才是"启动一个新程序"
3. **`fork` 的返回值**是区分父子的唯一手段（也是它的设计精髓）
4. **僵尸和孤儿是两种完全不同的现象**，前者是父的疏忽，后者由 init 兜底
5. **`fork` 之后必须小心缓冲区**（`fflush` 或 `_exit`）

---

# Day 13 · 附录 A：Q&A 与速查（提问沉淀）

**Q：什么叫"钩子"（文档 Day 13 原理 ⑤ 里那句"调用 `atexit` 钩子"）？**

**A**：**你登记函数地址，由别人在约定时刻反过来调用你**——控制权反转。最贴近的类比是中断服务函数：你不叫 `USART1_IRQHandler`，是 NVIC 叫它。

`exit()` 的三步顺序（依据 `man 3 exit`，不是推断）：

| 顺序 | 动作 | `_exit()` |
|---|---|---|
| 1 | 跑 `atexit`/`on_exit` 登记的函数，**LIFO：后登记的先跑** | ❌ 不跑 |
| 2 | 刷新并关闭所有 stdio 流（等价 `fflush(NULL)`） | ❌ 不做 |
| 3 | 调 `_exit(status)` | 就是它本身 |

`int atexit(void (*function)(void));`：返回值 **0 成功 / 非 0 = 队列满登记失败**（几乎没人判，但该判）；函数必须**无参无返回值**，因为调用方是 C 库，它不知道该传什么。上限：**`man 3 atexit` 写"至少 32 个"**，本机上实测为准。

**只在"正常终止"时跑**：`exit()`、`main` 返回会跑；**`_exit()`、`SIGKILL`/`SIGTERM` 杀死、崩溃都不跑**。

**钩子家族（同一个形状）**：`atexit`（C 库，退出时）｜`sigaction` handler（内核，信号投递时）｜`vApplicationStackOverflowHook`（调度器，栈越界时——本项目 `app/hooks.c` 就有）｜`file_operations`（VFS，`open()` 时，P5）。共同点：**你不知道自己写的函数何时、被谁调用**，所以钩子代码读起来"看不见调用点"。

**两个坑**：

1. **保障不能挂在能被强杀跳过的路径上**——清理/落盘/断电不许只靠钩子；要靠外部监督（父进程 `wait` 到的退出码、看门狗、事务日志）。与 D3"任务级看门狗单点故障"同源。
2. **`fork` 会把钩子列表一起复制**，子进程用 `exit()` 就会**再跑一遍父进程注册的清理函数**（重复 `fclose`、重复删文件、重复扣款）。这是"子进程必须用 `_exit`"的**第二个理由**（第一个是 stdio 缓冲被刷两次）。

**可验证实验**：`~/lab/day13/x1.c`（登记 `h1`/`h2`，`./x1` 看 LIFO 顺序、`./x1 x` 走 `_exit`、`./x1 k` 走 `SIGKILL`，比较少打哪几行）；把 `atexit` 换成 `for (int i=0;i<64;i++) if (atexit(h2)!=0) { printf("第 %d 个失败\n", i); break; }` 即可测出本机上限。
**LIFO 已实测成立（11-24）**：`./x1` 输出顺序是 `in main` → `hook2` → `hook1`（**后登记的先跑**），退出码 0——这句从转述 man 手册升级成自己见过的现象。

**面试怎么说**："`exit` 会先跑 `atexit` 钩子（LIFO）再刷 stdio 缓冲再 `_exit`；`_exit` 三步全跳。所以 `fork` 之后子进程要用 `_exit`，否则父进程的缓冲和钩子都会被执行第二遍。另外钩子只在正常终止时跑，`kill -9` 不跑——所以清理逻辑不能只挂在钩子上，得有外部监督。"

---

# Day 13 · 附录 B：进程与缓冲（2026-11-24 实测沉淀，12 条）

> 本附录**全部来自当天 VM 实测输出**，除标注"待验证"的以外都不是推断。
> 实测机器：`gec@ubuntu`（**Ubuntu 20.04.2**，bash + procps；11-26 用 `lsb_release -a` 核实，本文旧版误写 16.04——16.04 是那台 `gec@comeon`），目录 `~/lab/day13`。

### B1 · 缓冲区会被 `fork` 复制——次数由"谁执行 × fork 时它还在不在缓冲区"决定

**公式（当天 12/12 格验证通过）**：

> **某行出现次数 = 执行这行的进程数 ×（fork 那一刻它还在缓冲区里 → 每进程各一份）**

| 代码 | 终端（行缓冲） | 管道/文件（全缓冲） |
|---|---|---|
| `printf("one\n")` | `\n` 立刻刷走 → **1 次** | `\n` 不触发刷 → 被复制 → **2 次** |
| `printf("two")` | 没 `\n` → 留着 → **2 次** | 留着 → **2 次** |
| `printf("three-%d\n")` 在 fork **之后** | 父子各执行 → **2 次** | 2 次 |
| `printf(...); fflush(stdout);` 再 fork | 1 次 | **1 次**（刷干净了，管道也无从复制） |

**当天实测**：`./f1` 5 行 → `./f1 | cat` 6 行，且两行 `before fork` 的 `pid=` **数字相同**（重放，不是重新执行）；`./f1 | cat | cat | cat | grep -c "two"` = **2**（**管道不会减少任何数据**，只推迟交出）；`xxd f3.txt` 直接看到字节顺序 `one\ntwothree=…`。

**管道下输出是"成块"的**：每个进程退出时整块倒出，块与块不交错。

**面试怎么说**："`fork` 连 stdio 缓冲区一起复制。终端是行缓冲、管道和文件是全缓冲，所以同一段代码重定向到文件会多打几行——`fflush(stdout)` 放在 `fork` 之前就能消除这个差异。"

### B2 · `gets` 不是"另一个名字"，是已删除的危险函数

`gets(buf)` **只接 1 个参数、不检查长度**，**C11 已从标准删除**。写命令 shell 时必须用 `fgets(line, sizeof(line), stdin)`——`sizeof` 那个参数就是它存在的理由。
**当天错误实录**：盲敲时把 `fgets` 记成 `gets(line,sizeof(line),stdin)` → 编译期参数个数不匹配，当场暴露。**造 API 名字这件事，编译器只能救一半，另一半靠自己查。**

### B3 · `'0'` 和 `'\0'` 差 48

| 写法 | 值 | 用途 |
|---|---|---|
| `'0'` | **`0x30`（48）** | 字符零 |
| `0` / `'\0'` | `0` | 字符串结束 |

**当天错误实录**：`line[strcspn(line,"\n")]='0';` → 换行被换成字符 `0`，`ls` 变成 `ls0` → `execlp` 找不到文件，而**代码语法完全合法、编译器不警告**。
用 STM32 的话记：这等于把 `u8 x = 0x30;` 当成 0 用。

### B4 · `sentinel`（哨兵）这个词他今天已经用过三次

哨兵值 = 放在变长数据末尾、告诉读取方"到此为止"的那个特殊值。

| 场景 | 哨兵 |
|---|---|
| C 字符串 | `\0` |
| `execlp(line, line, (char *)NULL)` | 结尾的 `NULL` |
| `char *argv[]` | 末尾的 `NULL` |

**由此读警告**：`not enough variable arguments to fit a sentinel [-Wformat=]` = 哨兵**之后**该跟的必需参数没给（`execle` 的 `envp`）。

### B5 · `exec` 六个变体：名字里的每个字母都是一个决策

| 函数 | 参数 | 查 `$PATH` | 显式带环境 |
|---|---|---|---|
| `execl` | list 逐个 | ❌ 要全路径 | ❌ |
| `execle` | list | ❌ | ✅ 必须传 `envp` |
| `execlp` | list | ✅ | ❌ |
| `execv` | vector 数组 | ❌ | ❌ |
| `execve` | vector | ❌ | ✅（**唯一真正打到内核的那个**，其余是 libc 包装） |
| `execvp` | vector | ✅ | ❌ |

记法：**`l`=list，`v`=vector，`p`=PATH，`e`=environment**。
**当天错误实录**：写成 `execle` → 报 warning（少 `envp`），同时**还不查 PATH**（`ls` 该失败）——**一个函数名同时买两个 bug**；改名成 `execlp` 一处修两件。

**边界（当天撞上 3 次）**：`execlp(line, line, NULL)` 把**整行当程序名** → `ls -l` 必然失败；`|` 是 **shell 的语法**不是 grep 的参数；`jobs`/`fg`/`cd` 是 **bash 内建**（`type ps jobs fg cd` 实测：`ps is hashed (/usr/bin/ps)`，其余三个 `is a shell builtin`），磁盘上没有对应文件 → **任何 `exec` 都跑不了它们**。

### B6 · `status` 是打包的合数，四个宏是四把拆包钥匙

```
status = [ 退出码（8–15 位） | core 标志（第 7 位） | 致死信号号（0–6 位） ]
```

| 孩子怎么死 | `status` 原始值 | `WIFEXITED` | `WEXITSTATUS` | `WIFSIGNALED` | shell 报的退出码 |
|---|---|---|---|---|---|
| `exit(0)` | `0` | 真 | 0 | 假 | `0` |
| `_exit(127)` | `32512`（127<<8） | 真 | **127** | 假 | `127` |
| `SIGKILL`(9) | `9` | **假** | ⚠️ 读出来是 **0** | 真（`WTERMSIG`=9） | **137** |
| `SIGSEGV`(11) | `11` | **假** | ⚠️ 读出来是 **0** | 真（=11） | **139** |

**`x1.c` 那天屏幕上那个 `退出码 139` 在这里闭合**：`139 = 128 + 11`。
**必须先 `WIFEXITED` 再 `WEXITSTATUS`**，否则被信号打死的孩子会被报成"退出码 0"。

### B7 · 僵尸：`kill -9` 打不死，打它爹才有用（当天双次实测）

```
kill -9 11531   → Z 行原样还在     ← 僵尸已经没有可执行的上下文，信号没人接
kill -9 11473   → 父子两行同时消失  ← 父亲死了，init/收尸者接手 wait
```

| 判据 | |
|---|---|
| 僵尸是什么 | **已经终止、等父 `wait` 取退出码**；只剩内核表项 |
| 危害 | 占 PID 表项，能刷爆 → `fork` 失败 |
| 唯一解法 | 父 `wait`/`waitpid`；或父死 → 被收尸者接管 |
| 数量规律 | **`grep -w Z` 的行数 = 偷懒没 `wait` 的命令条数**（当天 3 次 `ls` → 3 行 `ls <defunct>`，`PPID` 全等于 mini_sh 自己） |

**RTOS 同构（本项目源码，已核对行号）**：任务 `vTaskDelete` 之后 TCB 和栈由 **idle task** 释放——
`freertos/tasks.c:344` 链表 `xTasksWaitingTermination`（注释原文"deleted - but their memory not yet freed"）、`:1155` 入列、`:3444` idle 里调 `prvCheckTasksWaitingTermination()`、`:3964` `vPortFreeStack` + `vPortFree` 才是真正"收尸"。
**只要有任务把 CPU 吃满、idle 抢不到时间片，已删任务的栈就一直挂着——这就是 RTOS 版僵尸。**

**项目里对偶的一件事**：`app/app_rtos.c:150` 队列满就丢 + `:152` `s_drop_link++` + `:226` `[DIAG] drops` 打印。
> **Linux 让"没人取的死亡"变成资源泄漏；他的 RTOS 让"没人取的事件"变成静默丢弃 + 计数。所以 `drops` 必须有人看。**
> **要么消费它，要么给它留痕；两者都不做才叫 bug。**

### B8 · 孤儿：过继目标不一定是 PID 1，且 `pgid` 比组长活得久

当天实测（`ps -o pid,ppid,pgid,stat,comm -C f5`）：

```
11662  ppid=1967  pgid=11662  S  f5     ← 父，pgid==自己 → 进程组组长
11664  ppid=11662 pgid=11662  S  f5     ← 子，同组
（kill 11662 之后）
11664  ppid=1394  pgid=11662  S  f5     ← ppid 变了，pgid 没变，而那个组长的进程已经死了
```

| 结论 | 来源 |
|---|---|
| **`pgid` 出生时定，不随过继改变** | 实测，一个组号可以比组长活得久 |
| **`kill %1` 发给整个进程组**（父子一起死）；**`kill <PID>` 只发一个**（孩子活下来变孤儿） | 两轮对照实测；bash `help kill` 的原文用词是复数 *processes* |
| **"孤儿一定归 PID 1"这个说法不准**：当天实测 `ppid=1394`，不是 1 | **我的原说法被实测推翻** |
| **1394 = `gec` 自己的 systemd 用户实例**，它爹才是 PID 1 | 实测（下面这块） |

```
gec@ubuntu:~/lab/day13$ ps -o pid,ppid,user,comm -p 1394
    PID    PPID USER     COMMAND
   1394       1 gec      systemd
```

**读数**：`USER=gec` 而 **`PPID=1`** → 它**不是** 1 号本身，而是**被 1 号管着的一个普通服务**，专管你这个登录用户的进程树。所以收养链是：`f5 的孩子 → 1394（用户实例）`，而不是 `→ 1`。

| 机制 | 定性 |
|---|---|
| 这个号叫 **child subreaper**：进程给自己打了这个标记，**它的所有后代在变成孤儿时先过继给它**，而不是直接掉到 PID 1 | 内核特性，`man 2 prctl` 里是 `PR_SET_CHILD_SUBREAPER`（可查） |
| "systemd（含用户实例）启动时会把自己设成 subreaper" | **推断**——今天只证明了"1394 收到了孤儿"和"1394 是 gec 的 systemd"这两件事，中间那句没证。真要证：读 systemd 源码或 `strace -e prctl systemd` |
| 面试怎么说不越界 | "孤儿由**最近的**收尸祖先接管，通常说成 PID 1，但在我机器上实测是 systemd 的用户实例，因为现代发行版用 subreaper 把用户会话的进程树圈起来了。" |

### B9 · 作业控制四个动作，对应四种意图

| 动作 | 发什么 | 结果 |
|---|---|---|
| `Ctrl+Z` | SIGTSTP | **Stopped，进程还活着、循环位置和变量都在原地冻着**，失去终端输入权 |
| `fg` / `fg %1` | SIGCONT | **还它键盘**，接着干 |
| `bg` | SIGCONT | 后台继续跑，**不给键盘** |
| `kill %1` | SIGTERM(15)，**整个进程组** | 终止 |

| bash 报的作业状态词 | 含义 |
|---|---|
| `Done` | 正常退出码 0，**自己跑完的**（当天 f4 跑到 25 秒就是这个，**不是 Ctrl+C 杀的**） |
| `Terminated` | 被 SIGTERM(15) 杀 |
| `Killed` | 被 SIGKILL(9) 杀 |
| `Interrupted` | 被 SIGINT(2) 杀 |

**`&` 放后台的任务收不到 Ctrl+C**（SIGINT 只给**前台进程组**）→ 判据：看 bash 报的状态词，别猜自己按了什么键。
**跨层提示符**：`mini> ` = 在自己写的 shell 里，`gec@ubuntu:~$` = 在 bash 里；`ps`/`jobs`/`fg` 只有在后者才有效。
`type ps` 出 `is hashed` = bash 缓存了路径，改 `PATH` 后用 `hash -r` 清（配交叉编译工具链会遇到）。

### B10 · 今天三次撞上同一个陷阱：**"没有报错" ≠ "正确"**

| # | 现场 | 为什么编译器/运行时无声 |
|---|---|---|
| 1 | 注释掉 `waitpid` 却保留 `printf(...WEXITSTATUS(status))` → **照样打印 `[PID]退出码0`，而且顺序跑到命令输出**前面** | `status` 从没被填写，`WIFEXITED(0)` 为真 → **凭空造一个成功** |
| 2 | 不查 `WIFEXITED` 直接读 `WEXITSTATUS(9)` → 退出码 **0**，而孩子是被 `kill -9` 打死的 | 语法完全合法 |
| 3 | `execle` 不查 PATH → 所有命令失败，**GCC 对这一半一个字没说**（只说了少 `envp`） | 拼出来的函数名是真实存在的合法函数 |
| 4 | `line[…]='0'` → 命令末尾多一个字符 `0` | 合法字符常量 |

**这一组就是他项目 13 个 P0/P1 的形态**。面试可讲：
> "我把 `waitpid` 注释掉之后，程序不崩、不警告，还继续打印退出码 0——我第一次亲眼看到'没有报错'和'结果正确'是两件事。"

### B11 · 当天最后一条缺口：`getpid()` 打的是**自己**

盲敲时写 `printf("[%d]退出码%d\n", getpid(), WEXITSTATUS(status))` → 三次 `ls` 打出**同一个数字**，重启程序才变。
**父进程只有一个 PID、每敲一条命令孩子 PID 都不同** → 三次相同即证明打的是父。
**正解**：`pid`（父进程里 `fork()` 的返回值，就是孩子 PID）。

**当天晚些时候闭合（改完实测，同一次会话 8 条命令）**：

```
ceshi> ls  → [12189]退出码0      ceshi> ls → [12193]退出码0
ceshi> ls  → [12190]退出码0      ceshi> s  → 错误s  [12195]退出码127
ceshi> ls  → [12192]退出码0      ceshi> ls  → [12196]退出码0
                                 ceshi> ls  → [12197]退出码0
```

**8 个数字互不相同、基本逐次 +1** → 打的就是**孩子** PID（父进程只有一个号，重启程序才会变，这正是之前 `[12126]` 连打三次的形态）。
中间跳过了 `12191`：**PID 是全机递增分配的**，不是他程序里连续的——别拿"必须 +1"当判据，判据是"**变不变**"。
`错误s` 那一条同时证明 `_exit(127)` 这条路走通了：**父进程报的 127 就是孩子在 exec 失败分支里写进去的那个数**（对应 B6 的 `127<<8 = 32512` → `WEXITSTATUS` 拆回 127）。
**已闭合（终局验证，把 `ps` 塞进自己的 shell 跑）**：

```
gec@ubuntu:~/lab/day13$ ./1        ← 我盲敲的那个程序，二进制叫 1
ceshi> ps
    PID TTY          TIME CMD
   1967 pts/0    00:00:03 bash     ← 终端的登录 shell（爷爷）
  12234 pts/0    00:00:00 1        ← 我的 shell 自己 = 父，整个会话这个号不变
  12235 pts/0    00:00:00 ps       ← 这一次的孩子
[12235]退出码0                     ← 打印的正是 12235，不是 12234
```

**判据成立**：打印值 = `ps` 那一行的 PID，**不等于** shell 自己那行的 PID → 打的确实是 `fork()` 在父进程里返回的**孩子 PID**。
**顺带看见的三件事**：进程链 `bash(1967) → 1(12234) → ps(12235)`；`ps` 不带参数只显示**本终端 pts/0** 的进程；命令名列显示 `1` 是**可执行文件名**，不是数字常量。
**方法记下来**：想验证"某个号到底是谁"，**让那个号自己出列**（`ps` / `type` / 打印给自己看），比在外面猜列名含义快。

### B12 · 到 GEC6818 板上，今天的命令要打折

| VM（Ubuntu + bash + procps） | 板上（BusyBox ash + BusyBox ps） |
|---|---|
| `jobs` / `fg` / `bg` 完整 | BusyBox ash 有，但**串口终端上作业控制常不可靠**，`fg` 可能拿不回输入权 |
| `ps -eo pid,ppid,stat,comm` | **不认 `-eo`，没有 `stat` 列** → 今天这几条全部失效 |
| `grep -w Z` 看僵尸 | 换 **`cat /proc/<PID>/status | grep State`** → `State: Z (zombie)`；只依赖 `/proc`，**板上一定能用** |
| `kill %1` | shell 挂了就没了 → 用数字 PID |

**习惯**：**板子上排查一律走 `/proc`，不依赖 `ps` 的参数。**

### B13 · 留给 Day 14 的欠账

| # | 项 | 类型 |
|---|---|---|
| 1 | `x1.c` 无参数就段错误（139）——**已定性**：旧版写的是 `if (argv[1][0]=='k')`，**没有 `argc>1&&` 短路保护** → `argc==1` 时 `argv[1]` 按标准保证是 NULL → `NULL[0]` 解引用 → SIGSEGV(11) → shell 报 `128+11=139`。加上保护后实测：`in main` / `hook2` / `hook1` / **退出码 0**。**"拆了保护能不能稳定复现 139"这步没做**，所以本条是"源码自证 + 现象消失"，**不是实测** | 已定性，未复现 |
| 2 | **`execlp` 失败时打印 `errno`**（现在只有自造的那句"错误%s"，看不到 `No such file or directory`）→ 加 `perror("execlp")` | 功能改进 |
| 3 | **`main(void)` 不读 `argv`** → `./1 ls` 里那个参数被完全忽略；支持命令行参数 + 拆词（或偷懒用 `execlp("/bin/sh","sh","-c",line,(char*)NULL)` 一次解决管道和参数）。**今天已经亲手撞上两次**：`ps -f` 和 `ls -l` 在 `ceshi> ` 里必失败 | 功能改进 |
| 4 | **断网时 link 任务会不会继续 `xQueueReceive` 把 `q_link` 排空丢掉**——会 = 重连不补发；不会 = 积压 4 条后一次性倾泻。快递柜这两种是不同的事故，**至今没实测** | 项目待测 |

**当天已闭合（原来挂在这张表上）**：`1394` 是谁 → 见 B8；`getpid()` 打的是自己 → 见 B11 终局验证。

---

*Day 14 = P1 验收：写一个"掉电不丢 + 不会重复输出 + 能 fork 后台"的小工具。*
