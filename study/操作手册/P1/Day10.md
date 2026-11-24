# Day 10 · 打开方式（O_TRUNC / O_APPEND / O_EXCL）

> 阶段 **P1** · 由 `P1-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：
`open()` 的 flags 决定了**三件事**，而这三件事在并发场景下直接决定安全：

| 决策 | 由谁决定 |
|---|---|
| ① 能读还是能写 | `O_RDONLY` / `O_WRONLY` / `O_RDWR`（三选一） |
| ② 文件不存在时怎么办 | `O_CREAT`（创建）+ `O_EXCL`（已存在就失败） |
| ③ 现有的内容怎么处理 | `O_TRUNC`（清空）/ `O_APPEND`（追加到末尾） |

**为什么 `O_APPEND` 是原子的**：
打开时内核把 `file` 描述符的 flags 记下；每次 `write` 时，**内核持有 inode 锁，在一次系统调用内完成"定位到末尾 + 写入"**。所以多个进程各自 `write`，不会互相覆盖。

**为什么 `lseek + write` 不安全**：
它是**两次系统调用**。两次之间别的进程可能也 lseek 到同一位置并写入 → 后写者覆盖先写者（经典竞态）。

**`O_TRUNC` 的危险**：它在 **open 的那一刻**就把文件截断成 0 字节。也就是说，**打开动作本身就是破坏性的**——哪怕你一个字节都还没写。

**`O_EXCL` 的用途**：与 `O_CREAT` 连用，文件**已存在则 open 失败**（`errno = EEXIST`）。这是"原子地创建"——可以用来做**单实例锁**，或者安全地创建临时文件（防止符号链接攻击）。

**学习目标**：说清"打开方式"决定的三件事，并用实验证明：`O_APPEND` 原子、`lseek+write` 不安全、`O_EXCL` 能做单实例

**具体任务**：

1. **写一个小工具，用参数选择打开方式**
   ```bash
   mkdir -p ~/lab/day10 && cd ~/lab/day10
   cat > wflag.c <<'EOF'
   #include <fcntl.h>
   #include <unistd.h>
   #include <string.h>
   #include <stdio.h>

   int main(int argc, char **argv)
   {
       if (argc < 3) { fprintf(stderr, "usage: %s trunc|append|excl file\n", argv[0]); return 1; }
       int flags = O_WRONLY | O_CREAT;
       if (!strcmp(argv[1], "trunc"))  flags |= O_TRUNC;
       if (!strcmp(argv[1], "append")) flags |= O_APPEND;
       if (!strcmp(argv[1], "excl"))   flags |= O_EXCL;

       int fd = open(argv[2], flags, 0644);
       if (fd < 0) { perror("open"); return 1; }
       if (write(fd, "X\n", 2) != 2) { perror("write"); close(fd); return 1; }
       close(fd);
       return 0;
   }
   EOF
   gcc -Wall -Wextra wflag.c -o wflag
   ```
   命令说明：
   - `O_WRONLY | O_CREAT`：只写 + 不存在就创建（`|` 是**按位或**，flags 是位掩码）
   - `O_TRUNC`：打开时清空
   - `O_APPEND`：每次写都到末尾
   - `O_EXCL`：必须与 `O_CREAT` 一起用，文件已存在则失败
   - `0644`：只在 `O_CREAT` 生效，且会被 umask 修正

2. **看 `O_TRUNC` 的破坏性（打开即销毁）**
   ```bash
   printf 'line1\nline2\nline3\n' > a.txt
   wc -l a.txt                     # 3
   ./wflag append a.txt; wc -l a.txt   # 4（追加，原内容还在）
   ./wflag trunc  a.txt; wc -l a.txt   # 1（原内容没了！）
   ```
   **你应该看到**：`trunc` 之后只剩 1 行——**而且这一行是 `wflag` 写的**，原 3 行已被 open 抹掉。

3. **证明 `O_APPEND` 的原子性（两进程各写 200 行）**
   ```bash
   : > race.log
   for i in 1 2; do
     ( for n in $(seq 200); do printf "P%s-%03d\n" "$i" "$n" >> race.log; done ) &
   done
   wait
   wc -l race.log          # 期望 400
   sort -c race.log && echo "行完整、无交错"    # sort -c 检查顺序，无输出即正常
   grep -c '^P1-' race.log; grep -c '^P2-' race.log   # 各 200
   ```
   命令说明：
   - `: > race.log`：把文件截断成空（`:` 是空命令）
   - `( ... ) &`：子 shell 后台运行，两个进程**并发**写同一文件
   - `>>`：shell 的追加重定向，**底层用的就是 `O_APPEND`**
   - `sort -c`：检查文件是否已排序（这里靠"每行完整"来间接证明没有交错撕裂）

   **你应该看到**：400 行，两个 `grep -c` 都是 200。**没有一行被劈开。**

4. **【改坏】用 `lseek + write` 替代 `O_APPEND`，复现覆盖**
   ```bash
   cat > lsseek.c <<'EOF'
   #include <fcntl.h>
   #include <unistd.h>
   #include <stdio.h>
   int main(int argc, char **argv)
   {
       int fd = open(argv[1], O_WRONLY | O_CREAT, 0644);
       if (fd < 0) { perror("open"); return 1; }
       for (int i = 0; i < 2000; i++) {
           off_t end = lseek(fd, 0, SEEK_END);        /* ① 定位到末尾 */
           char line[32];
           int n = snprintf(line, sizeof line, "N%05d\n", i);
           write(fd, line, (size_t)n);                /* ② 再写 —— 中间可能被插队 */
           (void)end;
       }
       close(fd);
       return 0;
   }
   EOF
   gcc -Wall -Wextra lsseek.c -o lsseek
   ```
   从**两个**终端同时跑：
   ```bash
   # 终端 A
   ./lsseek race2.log
   # 终端 B（几乎同时）
   ./lsseek race2.log
   ```
   然后检查：
   ```bash
   wc -l race2.log            # 期望 4000
   sort -c race2.log          # 若报错，说明行被劈开/覆盖
   ```

   **说明**：这个竞态**不一定每次都复现**（取决于调度）。如果要稳定复现，可以让每次写之前 `usleep(1)` 放大窗口：
   ```bash
   sed 's|off_t end = lseek|usleep(100); off_t end = lseek|' lsseek.c > lsseek_slow.c
   ```
   原理：**`lseek` 和 `write` 之间被拉长，另一个进程就有机会在同一偏移写入**。

5. **`O_EXCL` 做单实例锁**
   ```bash
   rm -f lock.pid
   ./wflag excl lock.pid; echo "第一次 exit=$?"
   ./wflag excl lock.pid; echo "第二次 exit=$?"
   ls -l lock.pid
   ```
   命令说明：
   - 第一次：文件不存在 → 创建成功，写入 `X`，exit 0
   - 第二次：文件已存在 → `open` 失败，`perror` 打出 `open: File exists`，exit 1

   **你应该看到**：
   ```
   第一次 exit=0
   open: File exists
   第二次 exit=1
   ```

   **这一步的坑**：`O_EXCL` 的判断是"**文件是否存在**"，不是"**程序是否在运行**"。所以：
   - 程序**崩溃后文件会残留** → 第二次永远起不来（需要人工删）
   - 更稳的做法是 `flock()`/`fcntl` 记录锁——**进程退出时内核自动释放**

6. **【改坏】把日志文件用 `O_TRUNC` 打开**
   ```bash
   cp /etc/os-release app.log
   wc -l app.log
   ./wflag trunc app.log
   wc -l app.log          # 只剩 1 行
   ```
   **结论**：**日志永远用 `O_WRONLY|O_CREAT|O_APPEND`**，绝不带 `O_TRUNC`。

7. **盲敲**：删掉 `~/lab/day10`，不看文档重做第 1、2、5 步

**知识点**：
- **flags 决定三件事**：读写方向 / 不存在怎么办 / 是否清空（`O_RDONLY|O_WRONLY|O_RDWR` 三选一，`O_CREAT|O_EXCL|O_TRUNC|O_APPEND` 按需组合）
- **`O_APPEND` 原子**：定位+写在**一次 `write`** 内由内核完成；`lseek+write` 是两步，中间可被插队
- **`O_TRUNC` 在 open 时就生效**——破坏发生在打开动作本身
- **`O_EXCL` 失败返回 `EEXIST`**；它判"文件在不在"，不判"进程在不在"
- 还有两个常用 flag：`O_CLOEXEC`（`exec` 时不把 fd 继承给子进程）、`O_NONBLOCK`（非阻塞）

**面试题**：

**Q1（概念）**：`O_APPEND` 为什么能保证多进程写日志不覆盖？`lseek + write` 为什么不行？
**答案**：`O_APPEND` 的"定位到末尾 + 写入"由**内核在一次 `write` 系统调用内原子完成**（持有 inode 锁），不需要用户态先定位。而 `lseek` + `write` 是**两次系统调用**，两步之间其他进程可能也 seek 到同一位置写入，导致互相覆盖或同一偏移覆盖。所以多写者日志必须用 `O_APPEND`。

**Q2（概念）**：`O_TRUNC` 有什么危险？日志文件应该用哪些 flags？
**答案**：`O_TRUNC` 在 **open 的时刻**就把文件截断为 0 字节，**即使一个字节都没写**。若用在日志上，程序启动就把历史日志清空。日志应该用 `O_WRONLY|O_CREAT|O_APPEND`；重写配置文件才用 `O_TRUNC`。

**Q3（概念）**：`O_EXCL` 有什么用？失败时 `errno` 是什么？它有什么局限？
**答案**：与 `O_CREAT` 连用时，**文件已存在则 open 失败**（`EEXIST`），是"原子地创建"。用途：做单实例锁、安全创建临时文件（防符号链接攻击）。局限：① 它判断"文件是否存在"而非"进程是否运行"，**程序崩溃会留残留文件**导致下次起不来；② 历史实现在 NFS 上不可靠。工业上更稳的是 `flock`/`fcntl` 记录锁（进程退出由内核释放）。

**Q4（代码）**：实现"同一程序只允许运行一个实例"，给出两种写法并比较。
**答案**：
```c
/* ① O_EXCL 锁文件 */
int fd = open("/var/run/myapp.pid", O_WRONLY|O_CREAT|O_EXCL, 0644);
if (fd < 0 && errno == EEXIST) { fprintf(stderr, "already running\n"); return 1; }
dprintf(fd, "%d\n", getpid());
/* 退出时 unlink，否则崩溃会残留 */
```
```c
/* ② flock 文件锁（推荐） */
int fd = open("/var/run/myapp.lock", O_WRONLY|O_CREAT, 0644);
if (flock(fd, LOCK_EX|LOCK_NB) < 0) { fprintf(stderr, "already running\n"); return 1; }
```
**比较**：`O_EXCL` 简单但**崩溃会留残留**（需人工清）、NFS 上历史不可靠；`flock` 由内核持有，**进程退出自动释放**，无需清理。生产环境优先 `flock`。

**学完你应该理解**：
1. `open` 的 flags 决定**三件事**，而这三件事在并发下就是安全边界
2. **`O_APPEND` 的原子性来自"内核在一次 write 内完成定位+写"**，不是来自"我小心地先 seek 了"
3. **`O_TRUNC` 是"打开即销毁"**——破坏发生在 open 那一刻
4. **`O_EXCL` 判"文件在不在"，不判"进程活不活"** → 崩溃会留残留，所以工业上用 `flock`
5. **并发安全的第一道防线是 `open` 的参数，不是后面的代码逻辑**

---

---

