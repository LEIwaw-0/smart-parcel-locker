# Day 5 · 进程与信号

> 阶段 **P0** · 由 `P0-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：**进程 = 跑起来的程序 + 它占的资源**。内核为每个进程维护一个 task 结构，并通过 `/proc` 暴露出来——所以你 `cat /proc/<pid>/status` 其实是在读内核状态。
进程之间**不能直接互相调用**，只能请求内核代为发送**信号**——这就是 `kill` 的本质（它是"发通知"，不是"杀"）。
进程退出后也不立即消失：退出状态要由父进程读取（`wait`），否则内核保留一条僵尸记录。

**学习目标**：能从"系统卡了"查到"哪个进程、什么状态、怎么处理"

**具体任务**：

1. **造后台进程并找到它**
   ```bash
   sleep 300 &
   jobs -l
   echo $!
   ```
   命令说明：
   - `sleep 300 &`：`&` = 放**后台**运行，立刻还提示符
   - `jobs -l`：当前 shell 的任务表，`-l` 附带 **PID**
   - `$!`：bash 特殊变量 = **最后一个后台进程的 PID**（和上面一致）

2. **三种视角看进程**
   ```bash
   ps aux | head -5
   ps -ef | head -5
   ps -eo pid,ppid,stat,cmd | grep -v grep | grep sleep
   pstree -p $$
   ```
   命令说明：
   - `ps aux`：BSD 风格（含 %CPU/%MEM/STAT）
   - `ps -ef`：System V 风格（含 **PPID** 父进程）
   - `ps -eo ...`：`-e` 所有进程、`-o` **自定义输出列**
   - `grep -v grep`：排除 grep 自己这一行（否则多一条假结果）
   - `pstree -p $$`：`$$` = 当前 shell 的 PID，`-p` 显示 PID，看进程树

3. **看进程内脏**
   ```bash
   PID=$(pgrep -n -x sleep); echo "[${PID}]"
   head -5 /proc/$PID/status
   ls -l /proc/$PID/fd
   ls -l /proc/$PID/cwd; ls -l /proc/$PID/exe
   cat /proc/$PID/wchan; echo
   ```
   命令说明：
   - `pgrep -n -x sleep`：按名字精确匹配（`-x`），`-n` 取最新一个
   - `PID=$(...)`：命令替换赋值；`echo "[${PID}]"` 加方括号能看出空值
   - `/proc/<pid>/status`：状态、内存、线程数
   - `fd`：打开的所有文件描述符（0/1/2 指向终端）
   - `cwd`/`exe`：工作目录 / 可执行文件（符号链接）
   - `wchan`：卡在哪个内核函数（查 `D` 状态用）

4. **两种 kill**
   ```bash
   kill -TERM %1; sleep 1; jobs
   kill -9 %1
   ```
   命令说明：
   - `kill -TERM %1`：发 **SIGTERM(15)**，进程可捕获、能清理后退出
   - `kill -9 %1`：发 **SIGKILL(9)**，不可捕获，内核直接回收
   - `%1`：`jobs` 里的作业号

5. **亲手造僵尸**
   ```bash
   cat > zombie.c <<'EOF'
   #include <unistd.h>
   int main(void){ if (fork() == 0) return 0; sleep(300); }
   EOF
   gcc zombie.c -o zombie && ./zombie &
   sleep 1
   ps -eo stat,pid,ppid,cmd | grep -v grep | grep -E "Z|defunct"
   ```
   命令说明：
   - `fork() == 0`：**子进程分支**（fork 在子进程返回 0），立刻 `return 0` 退出
   - 父进程**不 `wait`**，直接 `sleep` → 内核保留子进程退出状态 → 僵尸
   - `grep -E "Z|defunct"`：僵尸的 `STAT` 是 `Z`，命令行显示 `<defunct>`
   - 后续：对**僵尸** `kill -9` 无反应；对**父进程** `kill -9` 后僵尸消失

6. **【改坏】体会 write ≠ 落盘**
   ```bash
   time (./writer_fsync & sleep 1; kill -9 %1)
   wc -l out_sync.txt
   ```
   命令说明：
   - `writer_fsync` 每行都 `fflush` + `fsync`，强制落盘
   - `time (...)`：统计括号内命令的耗时
   - 预期：1 秒只写几百行（不带 fsync 的版本 0.2 秒写 100 万行）

7. **盲敲**：不看文档，重做第 3 条和第 5 条

**知识点**：
- **`kill` 是发信号不是杀**：`-15` 可捕获能清理；`-9` 不可捕获无清理机会
- **`STAT`**：`R` 运行、`S` 可中断睡眠、`D` 不可中断睡眠（杀不掉）、`T` 停止、`Z` 僵尸（杀不掉）
- **僵尸**：已死，不占内存/CPU，只占 PID；大量会耗尽 `pid_max` 导致 `fork` 失败
- **`/proc/<pid>/wchan`**：显示进程卡在哪个内核函数，是 `D` 状态的关键线索

**面试题**：

**Q1（概念）**：`kill -9` 和 `-15` 的区别？为什么不先上 `-9`？
**答案**：`-15`（TERM）可捕获，能关文件、提交事务、释放锁后退出；`-9`（KILL）不可捕获不可忽略，内核直接回收，可能留半写文件/孤儿进程/未释放的锁。正确流程：先 `-15` 等几秒，不退再 `-9`。本质：`kill` 只是发信号。

**Q2（概念）**：僵尸怎么产生？为什么不占资源却有害？
**答案**：子进程退出后内核保留退出状态等父进程读取，父不 `wait` 就留 `Z`。它不占内存/CPU，只占 PID 和 task 记录；大量僵尸会耗尽 PID 表导致 `fork` 失败。处理：父进程 `wait` 或处理 `SIGCHLD`，或杀父进程让 init 收养；**给僵尸发信号无效**。

**Q3（概念）**：`D` 状态为什么 `kill -9` 杀不掉？
**答案**：`D` 是不可中断睡眠（等 IO/驱动）。内核在这类等待期间**不接受信号中断该等待**——它常处在"硬件/文件系统操作做到一半"的状态，中途打断会数据不一致。信号要等 IO 返回后才处理，`-9` 只是挂了待杀标记。

**Q4（概念）**：`nohup cmd &` 为什么断开 SSH 后进程还活着？
**答案**：`nohup` 忽略 **SIGHUP**（断开终端时发给前台进程组的终止信号），并把输出重定向到 `nohup.out`（否则写已关闭终端会 EIO）；`&` 只是后台。更彻底用 `setsid`，生产用 systemd。

**学完你应该理解**：
1. 进程有"状态机"：`R/S/D/T/Z` 不是随便列的，而是内核 task 结构的状态字段
2. 信号是**异步通知**，不是"调用"——所以 `-9` 无法被捕获
3. 僵尸与孤儿的区别，以及回收路径（父 `wait` / init 收养）
4. 为什么 `D` 状态杀不掉（不可中断等待不接受信号）
5. `/proc` 是**可观测性的入口**：`status`/`fd`/`wchan` 各自能回答什么问题

---

