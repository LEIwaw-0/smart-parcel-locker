# Day 11 · 原子落盘（write → fsync → rename）

> 阶段 **P1** · 由 `P1-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

> **这是 P1 最重要的一天**。你项目里"魔数写在前、掉电读到脏表"的问题，在 Linux 上有成熟解法。

**原理**：
**第一层：`write` 不落盘。**
`write()` 只是把数据从**你的用户缓冲区**拷进**内核页缓存（page cache）**，返回成功只代表"内核收下了"。真正的落盘是内核**异步**做的（默认几十秒，或内存压力时）。**掉电丢的就是页缓存里的东西。**

**第二层：`fsync` 才落盘。**
`fsync(fd)` 把该文件的**数据 + 元数据**刷到存储设备。`fdatasync(fd)` 只刷数据（更快）；`sync()` 刷全系统（应用里不用）。

**第三层：但"写完一半就掉电"仍然会坏。**
所以需要**原子替换**：

```
① 写临时文件  target.tmp      → 此时 target 完全没动
② fsync(tmp)                 → 保证 tmp 的内容真落盘
③ rename(tmp, target)        → 同一文件系统内，原子换目录项
④ fsync(父目录)               → 保证"名字→inode"这个映射也落盘
```

**为什么 `rename` 能保证不坏**：在同一文件系统内，`rename` 只改**目录项**，是内核的原子操作。所以目标文件在任意时刻**要么是完整旧版、要么是完整新版**，不存在中间态——这正是你项目里缺的那条性质。

**为什么还要 `fsync` 父目录**：目录项也是元数据。不刷的话，掉电后可能出现"**数据在、名字没了**"或"**名字指向旧 inode**"。

**学习目标**：写出一个"掉电不坏"的保存函数，并用破坏性测试证明它可靠；能说清 `write`/`fsync`/`rename` 各自保证什么

**具体任务**：

1. **先看"直接覆写"有多脆**
   ```bash
   mkdir -p ~/lab/day11 && cd ~/lab/day11
   cat > unsafe_save.c <<'EOF'
   #include <fcntl.h>
   #include <unistd.h>
   #include <string.h>
   #include <stdio.h>
   int main(int argc, char **argv)
   {
       (void)argc;
       int fd = open("data.bin", O_WRONLY|O_CREAT|O_TRUNC, 0644);
       if (fd < 0) { perror("open"); return 1; }
       char buf[65536];
       memset(buf, 'A', sizeof buf);
       for (int i = 0; i < 64; i++)                      /* 4MB */
           if (write(fd, buf, sizeof buf) != sizeof buf) { perror("write"); return 1; }
       close(fd);
       return 0;
   }
   EOF
   gcc -Wall -Wextra unsafe_save.c -o unsafe_save

   printf 'OLD-DATA-IS-HERE\n' > data.bin
   ./unsafe_save & sleep 0.02; kill -9 %1
   ls -l data.bin; head -c 40 data.bin | cat -v
   ```
   命令说明：
   - `O_TRUNC`：**打开就把旧数据清空**——这一步已经无法回头
   - 循环写 4MB：把"写到一半"的窗口做大，容易抓到
   - `kill -9 %1`：在写的中途强杀

   **你应该看到**：`data.bin` 大小是 4MB 的某个中间值（如 1.3MB），**旧数据 `OLD-DATA-IS-HERE` 已被摧毁，新数据又不完整**。

   > ⚠️ **重要认知**：`kill -9` 只丢掉**用户态缓冲**（Day 9 学的），而**掉电会丢页缓存**（今天学的）。**两者层级不同**，`kill -9` 是"温柔版"的破坏测试。

2. **正确写法：临时文件 + fsync + rename + fsync(目录)**
   ```bash
   cat > atomic_save.c <<'EOF'
   #include <fcntl.h>
   #include <unistd.h>
   #include <string.h>
   #include <stdio.h>
   #include <errno.h>

   static int atomic_save(const char *path, const void *buf, size_t len)
   {
       char tmp[256];
       snprintf(tmp, sizeof tmp, "%s.tmp", path);

       int fd = open(tmp, O_WRONLY|O_CREAT|O_TRUNC, 0644);
       if (fd < 0) { perror("open tmp"); return -1; }

       if (write(fd, buf, len) != (ssize_t)len) { perror("write"); close(fd); return -1; }
       if (fsync(fd) < 0) { perror("fsync tmp"); close(fd); return -1; }
       close(fd);

       if (rename(tmp, path) < 0) { perror("rename"); return -1; }

       int dfd = open(".", O_RDONLY|O_DIRECTORY);
       if (dfd >= 0) { fsync(dfd); close(dfd); }
       return 0;
   }

   int main(int argc, char **argv)
   {
       (void)argc; (void)argv;
       char buf[65536];
       memset(buf, 'B', sizeof buf);
       if (atomic_save("data.bin", buf, sizeof buf) < 0) return 1;
       return 0;
   }
   EOF
   gcc -Wall -Wextra atomic_save.c -o atomic_save
   ```
   命令说明：
   - `snprintf(tmp, ...)`：拼出 `data.bin.tmp`
   - `write` + **检查返回值**：`!= len` 就失败（短写要处理，这里直接判失败）
   - `fsync(fd)`：**数据落盘**
   - `rename(tmp, path)`：**原子换名**（同一文件系统内）
   - `open(".", O_RDONLY|O_DIRECTORY)` + `fsync`：**目录项落盘**

3. **压力测试：100 次"写 + 随机强杀"，验证不损坏**
   ```bash
   cat > check.c <<'EOF'
   #include <stdio.h>
   #include <string.h>
   int main(int argc, char **argv)
   {
       (void)argc;
       FILE *f = fopen("data.bin", "rb");
       if (!f) { printf("MISSING\n"); return 2; }
       char buf[65536];
       size_t n = fread(buf, 1, sizeof buf, f);
       fclose(f);
       if (n != sizeof buf) { printf("SHORT %zu\n", n); return 1; }
       for (size_t i = 0; i < n; i++)
           if (buf[i] != 'B') { printf("CORRUPT at %zu\n", i); return 1; }
       printf("OK\n");
       return 0;
   }
   EOF
   gcc -Wall -Wextra check.c -o check

   bad=0
   for i in $(seq 100); do
     ./atomic_save & sleep 0.00$((RANDOM % 9 + 1)); kill -9 %1 2>/dev/null; wait 2>/dev/null
     ./check > /tmp/chk.txt || { bad=$((bad+1)); echo "第 $i 次: $(cat /tmp/chk.txt)"; }
   done
   echo "损坏/缺失次数 = $bad / 100"
   ```
   命令说明：
   - `$((RANDOM % 9 + 1))`：让每个 sleep 随机在 0.001–0.009 秒之间，**随机打在写入窗口的不同位置**
   - `./check`：校验文件**长度正确 + 内容全是 'B'**
   - `bad` 累计失败次数

   **你应该看到**：`损坏/缺失次数 = 0 / 100`（或者极少数是 `MISSING`——那是 `.tmp` 存在但 target 还没生成，属于"完整旧版"的一种，可接受）。

4. **对照实验：去掉 fsync，看它会不会坏**
   ```bash
   sed 's/if (fsync(fd) < 0) { perror("fsync tmp"); close(fd); return -1; }//' atomic_save.c > no_fsync.c
   gcc -Wall -Wextra no_fsync.c -o no_fsync

   bad=0
   for i in $(seq 100); do
     ./no_fsync & sleep 0.00$((RANDOM % 9 + 1)); kill -9 %1 2>/dev/null; wait 2>/dev/null
     ./check > /tmp/chk.txt || bad=$((bad+1))
   done
   echo "去掉 fsync 后损坏次数 = $bad / 100"
   ```
   **说明**：在 `kill -9` 场景下，页缓存**不会被丢**（内核继续回写），所以你**可能测出 0 次损坏**——这正好说明：

   > **`kill -9` 测不出"缺 fsync"的问题，因为缺的是"掉电"。**

   要真测，需要**真的掉电**（见第 5 步）。

5. **真·掉电测试（VM 里可做，务必先打快照）**
   ```bash
   # ① 先确认 sysrq 可用
   sudo sh -c 'echo 1 > /proc/sys/kernel/sysrq'

   # ② 用 no_fsync 写，然后立刻"硬重启"（不 umount、不 sync，等同掉电）
   ./no_fsync
   sudo sh -c 'echo b > /proc/sysrq-trigger'      # 立即重启
   ```
   重启后检查：
   ```bash
   ls -l ~/lab/day11/data.bin*
   ~/lab/day11/check
   ```
   **你应该看到**：可能 `MISSING`、可能 `SHORT`、可能内容不对——**这就是没 fsync 的后果**。
   再把 `atomic_save` 做同样的测试，结果应该是**完整旧版或完整新版**。

   > ⚠️ **`echo b` 会立即重启、不给你保存机会**。**先在 VMware 打快照**，否则未保存的工作全丢。

6. **【改坏】量化 fsync 的代价**
   ```bash
   cat > bench.c <<'EOF'
   #include <fcntl.h>
   #include <unistd.h>
   #include <stdio.h>
   #include <stdlib.h>
   int main(int argc, char **argv)
   {
       (void)argc;
       int do_sync = atoi(argv[1]);
       int fd = open("bench.bin", O_WRONLY|O_CREAT|O_TRUNC, 0644);
       if (fd < 0) return 1;
       for (int i = 0; i < 500; i++) {
           if (write(fd, "0123456789abcdef\n", 17) != 17) return 1;
           if (do_sync) fsync(fd);
       }
       close(fd);
       return 0;
   }
   EOF
   gcc -Wall -Wextra bench.c -o bench
   time ./bench 0        # 不 fsync
   time ./bench 1        # 每行 fsync
   ```
   **你应该看到**：`real` 时间差**几十到上百倍**。这就是"每条日志都 fsync"的代价。

7. **盲敲**：删掉 `~/lab/day11`，不看文档重写 `atomic_save()` 的核心四步

**知识点**：
- **`write` 成功 ≠ 落盘**：数据只进了**页缓存**；掉电丢的就是它
- **`fsync` 才落盘**；`fdatasync` 只刷数据；`sync()` 是全局的，应用别用
- **`rename` 在同一文件系统内原子**→ 目标文件只会是"完整旧版"或"完整新版"
- **必须 `fsync` 父目录**：目录项也是元数据，不刷会"数据在、名字没了"
- **`kill -9` ≠ 掉电**：前者丢用户态缓冲，后者丢页缓存；测试要分清
- **`fsync` 很贵**：500 次 fsync 可能比 500 次 write 慢几十倍 → 要按"关键性"分级刷

**面试题**：

**Q1（概念）**：`write` 返回成功就代表数据已经存到磁盘了吗？`fsync`、`fdatasync`、`sync` 有什么区别？
**答案**：不代表。`write` 只把数据拷进**内核页缓存**，由内核异步回写。`fsync(fd)` 刷该文件的数据+元数据；`fdatasync(fd)` 只刷数据（更快，元数据只在影响读取时刷）；`sync()` 刷全系统脏页（影响所有进程，应用里不用）。这就是数据库/WAL 必须 fsync 的原因。

**Q2（概念）**：为什么"写临时文件 + fsync + rename"能保证不损坏？掉电在 rename 之前和之后分别是什么状态？
**答案**：`rename` 在同一文件系统内只改目录项，是**原子操作**。掉电在 rename **之前**：target 还是**完整旧版**（可能残留一个 `.tmp`，下次启动清理）；掉电在 **之后**：target 已是**完整新版**（数据在 rename 前已 fsync）。中间不存在"半个 target"。前提：① 同一文件系统（跨文件系统 rename 会退化成复制）；② rename 前必须 fsync，否则可能"名字换了、内容没落盘"。

**Q3（概念）**：为什么 `fsync(file)` 之后还要 `fsync(父目录)`？
**答案**：文件名到 inode 的映射（目录项）也是**文件系统元数据**。只刷文件不刷目录，掉电后可能出现"数据在、名字没了"或"名字指向旧 inode"。工业级实现（数据库、配置保存）都会 `fsync` 父目录。

**Q4（概念）**：嵌入式设备上频繁 `fsync` 有什么代价？你会怎么权衡？
**答案**：① **性能**：eMMC/SD 每次 fsync 可能几毫秒到几十毫秒，会阻塞实时任务；② **寿命**：Flash 擦写次数有限，频繁刷加速磨损。权衡：关键数据（码表、配置、计费）必须 fsync；普通运行日志按时间/条数批量刷（攒 10 条或 1 秒）；用 `fdatasync` 代替 `fsync`；日志放 tmpfs 或按天轮转。

**学完你应该理解**：
1. **`write` / `fsync` / `rename` 是三层不同的保证**：进内核 / 进磁盘 / 原子换名
2. **原子替换的本质是"先建好新的，再一次换名"**——不是"小心地覆盖旧的"
3. **`fsync` 父目录**这步最容易被忽略，也是"数据在、名字没了"的根源
4. **`kill -9` 和掉电不是一回事**：层级不同（用户态缓冲 vs 页缓存），测试要选对工具
5. **可靠性是用性能换来的**：要按"关键数据 / 普通日志"分级，而不是全刷或全不刷

---

---

# Day 11 · 附录 A：Q&A 与速查（提问沉淀）

### A1. `fsync(fd)` 速查

```c
#include <unistd.h>
int fsync(int fd);        /* 0 成功，-1 失败（看 errno） */
```

| 项 | 内容 |
|---|---|
| 作用 | 把该 fd 的**数据 + 元数据**从页缓存刷到设备，**阻塞到写完** |
| 必须检查返回值 | 可能返回 `EIO`（设备写失败），忽略 = "以为存了其实没有" |
| `fsync` 后仍要 `close` | `fsync` 不关文件；反过来 `close` **不保证**落盘 |
| 目录也要刷 | `open(".", O_RDONLY\|O_DIRECTORY)` 后 `fsync(dfd)`，否则"数据在、名字没了" |

| 兄弟函数 | 刷什么 |
|---|---|
| `fdatasync(fd)` | 只刷数据（元数据按需）→ 更快 |
| `sync(void)` | 全系统脏页（应用里别用） |
| `O_SYNC` / `O_DSYNC` | 每次 `write` 都等落盘（极慢） |

### A2. `rename(old, new)` 速查

```c
#include <stdio.h>          /* 注意：stdio.h，不是 unistd.h */
int rename(const char *old, const char *new);   /* 0 成功，-1 失败 */
```

| 情况 | 结果 |
|---|---|
| 同一文件系统内 | ✅ **原子替换**（目标存在也一样） |
| **跨文件系统** | ❌ `EXDEV`（`Invalid cross-device link`），**不会自动复制** |
| 目标是非空目录 | ❌ `ENOTEMPTY` |
| `old` 是文件、`new` 是目录 | ❌ `EISDIR` |
| `old == new` | ✅ 什么都不做，返回 0 |

权限：需要对**两个目录**都有 `w` + `x`。

### A3. ★ 为什么要"换名"（为什么要 `rename`）

**核心理由：原地覆写没有"取消"能力，`rename` 有。**

| | 原地覆写（`O_TRUNC` 直接写） | tmp + `rename` |
|---|---|---|
| 写入中别人看到的 | **半新半旧**（撕裂） | **完整旧版** |
| 写一半失败/掉电 | **旧毁了、新不全** | **旧版完好**，丢 tmp 即可 |
| 能撤销吗 | ❌ | ✅ 删 tmp 就当没发生 |
| 并发读要加锁吗 | ✅ 要 | ❌ 不用（替换原子） |
| 崩溃恢复 | 要判断"半截文件怎么办" | 删 `.tmp` 即可 |

**本质**：

```
原地覆写 = 逐字节改"已生效的那份数据"   → 不可能原子
rename   = 改一个目录项指针指向新数据    → 一次操作，原子
```

**`rename` 是"切换"，不是"覆盖"。** 工业界全这么干：vim（写新文件+rename）、数据库（WAL+提交点）、apt（`.dpkg-new`+rename）、你的 Flash 码表（commit 标记最后写——同一个思想）。

### A4. Q&A：为什么 `kill -9` 测不出"缺 fsync"

| 手段 | 丢什么 | 能测什么 |
|---|---|---|
| `kill -9` | **用户态 stdio 缓冲** | 有没有 `fflush` |
| 掉电（`echo b > /sysrq-trigger`） | **内核页缓存** | 有没有 `fsync` |

**所以变体 2（删 fsync）和变体 4（删 fsync 目录）用 `kill -9` 跑，结果仍是 OK——但那是"假通过"。**

> **"通过"和"证明了"是两件事。** 这是可观测性里最贵的一句话。

### A5. Q&A：`%1` 和 `$!` 有什么差别

| 写法 | 指什么 | 可靠性 |
|---|---|---|
| `kill %1` | **作业号 1**（bash 自己的编号，shell 概念） | ❌ 作业结束就报 `no such job`；脚本里容易指错 |
| `kill -9 $!` / `kill $pid` | **PID**（内核编号） | ✅ 精确 |

**标准写法**：`cmd & pid=$!; ...; kill -9 $pid; wait $pid 2>/dev/null`

### A6. Q&A：`head -c` 和 `cat -v` 是什么

| 命令 | 作用 | 为什么用它 |
|---|---|---|
| `head -c 40 file` | 取前 **40 字节**（`-c` = 字节，`-n` = 行） | 文件没有换行时，`head -n 1` 会打印整个文件刷屏 |
| `cat -v file` | 把**不可打印字符**显示成可见形式（`^@`、`M-^?`） | 直接 `cat` 二进制会搞乱终端 |

**更好用的替代**：`xxd file | head`（看十六进制）。

---

