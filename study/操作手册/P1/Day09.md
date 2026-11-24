# Day 9 · 系统调用读写（mycat + strace）

> 阶段 **P1** · 由 `P1-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：
`fopen/fread/printf` 是**用户态的缓冲层**，它们最终都会落到 `open/read/write/close` 这四个系统调用上。为什么要分两层？

- **系统调用有固定开销**：每次都要从用户态陷入内核（模式切换 + 参数检查 + 返回），单次成本是"几十到几百纳秒"量级；
- 所以 stdio 用**用户态缓冲区**把小操作合并：`fgetc` 调 1000 次，可能只触发 1 次 `read(4096)`；
- 反过来，**缓冲区也带来两个后果**：① 数据"写成功"只到了缓冲区，没到内核（更没到磁盘）；② 进程被 `kill -9` 时，缓冲区里的东西直接丢。

**内核视角**：文件 = inode + **页缓存**。`read` 是把页缓存拷到你的缓冲区；`write` 是把你的缓冲区拷进页缓存。**两者都不保证已经到磁盘**——那是 `fsync` 的事（Day 11）。
这也解释了 `read` 为什么有三种返回值：`>0` 读到的字节数、**`0` = EOF**、`-1` = 错误。

**学习目标**：用系统调用写出一个 `cat` 的替代品，并能用 `strace` 看见"`printf` 背后到底发生了什么"

**具体任务**：

1. **手写 `mycat`（不用 stdio 读写，只用系统调用）**
   ```bash
   mkdir -p ~/lab/day09 && cd ~/lab/day09
   cat > mycat.c <<'EOF'
   #include <fcntl.h>
   #include <unistd.h>
   #include <stdio.h>

   #ifndef BUF
   #define BUF 4096
   #endif

   int main(int argc, char **argv)
   {
       if (argc < 2) { fprintf(stderr, "usage: %s file\n", argv[0]); return 1; }
       int fd = open(argv[1], O_RDONLY);
       if (fd < 0) { perror("open"); return 1; }

       char buf[BUF];
       ssize_t n;
       while ((n = read(fd, buf, sizeof buf)) > 0) {
           ssize_t off = 0;
           while (off < n) {                       /* 写也可能短写，必须循环 */
               ssize_t w = write(STDOUT_FILENO, buf + off, (size_t)(n - off));
               if (w < 0) { perror("write"); close(fd); return 1; }
               off += w;
           }
       }
       if (n < 0) { perror("read"); close(fd); return 1; }
       close(fd);
       return 0;
   }
   EOF

   gcc -Wall -Wextra mycat.c -o mycat
   ./mycat /etc/os-release
   ```
   命令说明：
   - `#include <fcntl.h>`：提供 `open()` 和 `O_RDONLY` 等标志
   - `#include <unistd.h>`：提供 `read/write/close` 和 `ssize_t`
   - `open(路径, O_RDONLY)`：返回**文件描述符 fd**（失败返回 **-1**，**不是 0**）
   - `read(fd, buf, len)`：返回**实际读到的字节数**；`0` = EOF；`-1` = 错误
   - `write(STDOUT_FILENO, ...)`：`STDOUT_FILENO` 就是 **1**（标准输出）
   - 内层 `while (off < n)`：`write` 可能只写一部分（**短写**），所以要循环
   - `perror("open")`：打印"前缀: 错误描述"（读 `errno`）

   **你应该看到**：`/etc/os-release` 的内容，和 `cat` 一样。

2. **用 `strace` 看内核在做什么**
   ```bash
   strace -e trace=openat,read,write,close ./mycat /etc/os-release
   ```
   命令说明：
   - `strace 程序`：跟踪程序发出的**所有系统调用**
   - `-e trace=...`：只看这几类（不然输出太多）
   - `openat`：现代 Linux 上 `open` 实际走 `openat`（多了目录 fd 参数）

   **你应该看到**：`openat(...) = 3`（fd 是 3，因为 0/1/2 被占了）→ 一次或两次 `read(...) = 字节数` → 若干 `write(1, ...) = ...` → `read(...) = 0`（EOF）→ `close(3) = 0`。

   **重点看最后那个 `read(...) = 0`**——它是 EOF，不是错误。

3. **缓冲区大小对系统调用次数的影响**
   ```bash
   gcc -Wall -DBUF=4096 mycat.c -o mycat4k
   gcc -Wall -DBUF=1    mycat.c -o mycat1
   strace -c -e trace=read ./mycat4k /etc/os-release
   strace -c -e trace=read ./mycat1  /etc/os-release
   ```
   命令说明：
   - `-DBUF=4096`：编译时把宏 `BUF` 定义为 4096（覆盖源码里的默认值）
   - `strace -c`：**统计**每个系统调用的次数与耗时

   **你应该看到**：4KB 版本只有几次 `read`；1 字节版本有**上千次** `read`（文件多大就多少次）。

4. **亲眼看到 stdio 缓冲（日志"丢失"的根源）**
   ```bash
   cat > buf.c <<'EOF'
   #include <stdio.h>
   #include <unistd.h>
   int main(void){
       for (int i = 0; i < 3; i++) { printf("line %d\n", i); sleep(1); }
       return 0;
   }
   EOF
   gcc -Wall buf.c -o buf

   ./buf                # ① 直接输出到终端
   ./buf | cat          # ② 输出到管道
   ```
   命令说明：
   - `| cat`：把 stdout 接到管道 → **stdio 从"行缓冲"切换成"全缓冲"**
   - 终端是**行缓冲**（遇 `\n` 就刷）；管道/文件是**全缓冲**（攒满 4KB 或退出才刷）

   **你应该看到**：
   - ① 直接跑：**每秒出现一行**（三行分三次出现）
   - ② 管道：**3 秒内什么都没有，结束后瞬间出现三行**

   **这就是"日志丢了"的真相**：进程被 `kill -9` 时，全缓冲里的数据没机会刷出去。

5. **【改坏】把 `read` 返回 0 当成错误**
   ```bash
   cat > mycat_bad.c <<'EOF'
   #include <fcntl.h>
   #include <unistd.h>
   #include <stdio.h>
   int main(int argc, char **argv)
   {
       int fd = open(argv[1], O_RDONLY);
       if (fd < 0) { perror("open"); return 1; }
       char buf[256];
       ssize_t n;
       while ((n = read(fd, buf, sizeof buf)) >= 0) {     /* ← 错：0 也进循环 */
           if (n == 0) { perror("read"); return 1; }      /* ← 错：EOF 当错误 */
           write(STDOUT_FILENO, buf, (size_t)n);
       }
       close(fd);
       return 0;
   }
   EOF
   gcc -Wall mycat_bad.c -o mycat_bad
   ./mycat_bad /etc/os-release | tail -3
   ./mycat_bad /etc/os-release > /dev/null; echo "exit=$?"
   ```
   命令说明：
   - `read` 返回 0 表示**正常读到文件末尾**，此时 `errno` 根本没被设置
   - `perror("read")` 于是打印出 **`read: Success`**——这是 Linux 上最经典的误导性报错

   **你应该看到**：内容打完（或没打完）后出现 `read: Success`，退出码 **1**（本该 0）。

6. **【改坏】把 `write` 当成"一次写完"**
   在 `mycat.c` 里把内层 `while (off < n)` 删掉，只留一次 `write(fd, buf, n)`，然后用管道喂大数据测：
   ```bash
   gcc -Wall mycat.c -o mycat_ok
   head -c 20000000 /dev/zero > big.bin       # 20MB
   ./mycat_ok big.bin | md5sum                # 记录正确值
   ./mycat_noshort big.bin | md5sum           # 一次 write 版本
   ```
   > 在普通文件/管道上短写通常不出现，所以这条**不一定能复现失败**——但要知道它是真实存在的风险（socket、非阻塞 fd、信号中断时都会短写）。

7. **盲敲**：删掉 `~/lab/day09`，不看文档重做第 1、2 步

**知识点**：
- **fd 从 3 开始**（0/1/2 被 stdin/stdout/stderr 占用）；`open` 失败返回 **-1**，不是 0
- **`read` 的三种返回**：`>0` 字节数、**`0` = EOF**、`-1` = 错误（`errno`）；`EINTR`/`EAGAIN` 要重试
- **短读/短写是常态**，必须循环到凑够或到 EOF
- **stdio 缓冲模式随目标变化**：终端=行缓冲，文件/管道=全缓冲 → 这是"日志丢失"和"顺序错乱"的根源
- **系统调用有固定开销**：1 字节 vs 4096 字节 buffer，`read` 次数差上千倍

**面试题**：

**Q1（概念）**：库函数和系统调用的区别？`printf` 最终变成了哪个系统调用？
**答案**：库函数在用户态运行（`printf`/`strcpy`），系统调用通过陷入内核执行（`write`/`read`）。`printf` 先把内容格式化进**用户态缓冲区**，满足条件（缓冲满、遇换行且有终端、`fflush`、进程正常退出）时调用 `write` 落进内核。实践意义：① 库函数快（无模式切换）；② 排障时能分清"卡在用户态"还是"卡在系统调用"（`strace`）。

**Q2（概念）**：`read` 返回 0 和 -1 分别意味着什么？哪些 `errno` 应该重试？
**答案**：`0` = **EOF**（普通文件读到末尾；socket 上表示对端关闭写方向）；`-1` = 错误，看 `errno`。其中 **`EINTR`（被信号打断）** 和 **`EAGAIN`（非阻塞暂无数据）** 不是真错误，应重试。规范写法：`while ((n = read(...)) > 0) {...}`，循环后统一判断 `if (n < 0)`。

**Q3（概念）**：为什么 `printf` 重定向到文件/管道时，进程被杀会丢日志？
**答案**：stdio 对非终端输出使用**全缓冲**（默认 4KB/8KB），数据先攒在用户态缓冲区；被 `kill -9` 时进程没有机会 `fflush`，缓冲区内容直接丢失。解决：① 关键行后 `fflush`；② 用 `setvbuf(stdout, NULL, _IONBF, 0)` 关缓冲；③ 直接用 `write`/`dprintf`；④ 用专门日志服务（journald）。

**Q4（代码）**：写出 `cat` 的核心读写循环，并说明为什么要用内层循环。
**答案**：
```c
while ((n = read(fd, buf, sizeof buf)) > 0) {
    ssize_t off = 0;
    while (off < n) {
        ssize_t w = write(STDOUT_FILENO, buf + off, (size_t)(n - off));
        if (w < 0) return 1;
        off += w;
    }
}
```
外层判断 EOF（`n == 0` 退出）；内层处理**短写**——`write` 可能只写一部分（信号中断、非阻塞 fd、socket 缓冲区满时都会发生），必须循环到 `off == n`。

**学完你应该理解**：
1. **stdio 是用户态的缓冲层**，系统调用才是内核接口；两层各有代价
2. **`read` 返回 0 是正常结束**，把它当错误会得到 `read: Success` 这种自相矛盾的报错
3. **缓冲模式随输出目标改变**（终端 vs 文件/管道），这是"日志丢失"的根因
4. **短读/短写是常态而不是异常**，循环是必须的
5. `write` 成功 **只代表进了页缓存**，离"落盘"还差一个 `fsync`（Day 11）

---

---

