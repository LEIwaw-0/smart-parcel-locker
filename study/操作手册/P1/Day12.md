# Day 12 · 目录与元数据（写一个 mini `ls -l`）

> 阶段 **P1** · 由 `P1-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：

**① 目录本身就是一个"文件"**，内容是 **"名字 → inode 号"的映射表**。
所以"改名"只改目录项，不动数据（Day 2 学过：inode 不变）。

**② inode 存的是"元数据"，不存文件名**：

| inode 里有什么 | 说明 |
|---|---|
| 权限 / 属主 / 属组 | `st_mode` / `st_uid` / `st_gid` |
| 大小 | `st_size`（目录的大小 = 目录项占用的字节数，通常 4096） |
| **三个时间** | `atime` 访问 / `mtime` 内容改 / `ctime` inode 改 |
| 链接数 | `st_nlink`（**目录的链接数 = 2 + 子目录个数**） |
| 数据块指针 | 指向真正数据的位置 |

**文件名在目录项里，不在 inode 里**——这就是硬链接能"一个文件多个名字"的原因（多个目录项指向同一 inode）。

**③ `stat` / `lstat` / `fstat` 的区别（最容易踩的坑）**

| 函数 | 参数 | 遇到符号链接 |
|---|---|---|
| `stat(path, &st)` | 路径 | **追进去**，返回目标文件的信息 |
| **`lstat(path, &st)`** | 路径 | **不追**，返回链接本身的信息 |
| `fstat(fd, &st)` | 文件描述符 | 按 fd 拿 |

**写 `ls -l` 必须用 `lstat`**：否则一个软链接会显示成目标文件的大小和权限，而 `ls -l` 应该显示 `lrwxrwxrwx ... link -> target`。

**④ 三个时间别搞混**

| 时间 | 什么时候变 | 谁改了它 |
|---|---|---|
| `atime` | **读**文件时 | `cat`/`read` |
| `mtime` | **内容**变化时 | `write` |
| `ctime` | **inode** 变化时（权限/属主/链接数） | `chmod`/`chown`/`rename` |

**注意**：`chmod` 只改 ctime，**不改 mtime**——这就是为什么"改了权限但 make 不重编"是正常的。

**学习目标**：写一个能替代 `ls -l` 的小工具，能解释"为什么用 `lstat` 而不是 `stat`"

**具体任务**：

1. **写 `mini_ls.c`**
   ```bash
   mkdir -p ~/lab/day12 && cd ~/lab/day12
   cat > mini_ls.c <<'EOF'
   #include <stdio.h>
   #include <string.h>
   #include <dirent.h>
   #include <sys/stat.h>
   #include <time.h>
   #include <pwd.h>
   #include <grp.h>

   static void mode_str(mode_t m, char out[11])
   {
       out[0] = S_ISDIR(m) ? 'd' : S_ISLNK(m) ? 'l' : S_ISCHR(m) ? 'c'
              : S_ISBLK(m) ? 'b' : S_ISFIFO(m) ? 'p' : S_ISSOCK(m) ? 's' : '-';
       const char *rwx = "rwxrwxrwx";
       for (int i = 0; i < 9; i++)
           out[1 + i] = (m & (mode_t)(1u << (8 - i))) ? rwx[i] : '-';
       if (m & S_ISUID) out[3] = (m & S_IXUSR) ? 's' : 'S';
       if (m & S_ISGID) out[6] = (m & S_IXGRP) ? 's' : 'S';
       if (m & S_ISVTX) out[9] = (m & S_IXOTH) ? 't' : 'T';
       out[10] = 0;
   }

   int main(int argc, char **argv)
   {
       const char *dir = (argc > 1) ? argv[1] : ".";
       DIR *d = opendir(dir);
       if (!d) { perror("opendir"); return 1; }

       struct dirent *e;
       char path[4096];
       while ((e = readdir(d)) != NULL) {
           if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
           snprintf(path, sizeof path, "%s/%s", dir, e->d_name);

           struct stat st;
           if (lstat(path, &st) < 0) { perror(path); continue; }   /* ★ lstat */

           char ms[11]; mode_str(st.st_mode, ms);

           struct passwd *pw = getpwuid(st.st_uid);
           struct group  *gr = getgrgid(st.st_gid);

           char tb[32];
           struct tm *tm = localtime(&st.st_mtime);
           strftime(tb, sizeof tb, "%b %e %H:%M", tm);

           printf("%s %2lu %-8s %-8s %8ld %s %s\n",
                  ms, (unsigned long)st.st_nlink,
                  pw ? pw->pw_name : "?", gr ? gr->gr_name : "?",
                  (long)st.st_size, tb, e->d_name);
       }
       closedir(d);
       return 0;
   }
   EOF
   gcc -Wall -Wextra mini_ls.c -o mini_ls
   ```
   命令说明：
   - `opendir` / `readdir` / `closedir`：目录的"打开/读一项/关闭"，来自 `<dirent.h>`
   - `readdir` 返回的 `struct dirent` 有 **`d_name`**（名字）和 **`d_ino`**（inode 号）
   - **`lstat`**：不追符号链接（`stat` 会追）
   - `st_mode` 的**高 4 位是类型**（`S_ISDIR` 等宏判断），**低 12 位是权限**
   - `S_ISUID`/`S_ISGID`/`S_ISVTX`：那三个特殊位（显示成 `s`/`S`/`t`/`T`）
   - `getpwuid` / `getgrgid`：把 uid/gid 转成名字（`<pwd.h>`、`<grp.h>`）
   - `localtime` + `strftime`：`mtime` 是 `time_t`，要转成本地时间再格式化

2. **跑起来，和系统 `ls -l` 对比**
   ```bash
   ./mini_ls ~/lab/day12
   ls -l ~/lab/day12
   ```
   **你应该看到**：权限串、链接数、属主、大小、时间、名字——**顺序和内容基本一致**（时间格式可能差一点，`ls` 对半年前的文件会显示年份）。

3. **验证 `lstat` 和 `stat` 的差别（今天的核心）**
   ```bash
   ln -sf /etc/os-release  shortcut
   ls -l shortcut                    # 注意看：l 开头、大小很小
   ./mini_ls . | grep shortcut      # 你的程序应该也是 l 开头、小尺寸

   # 把它改成 stat 再看
   sed 's/lstat(path, &st)/stat(path, \&st)/' mini_ls.c > mini_ls_stat.c
   gcc -Wall -Wextra mini_ls_stat.c -o mini_ls_stat
   ./mini_ls_stat . | grep shortcut  # 变成 - 开头、大小是目标文件的大小
   ```
   命令说明：
   - `ln -sf 目标 链接名`：建软链接
   - `sed` 那行把 `lstat` 换成 `stat`（`\&` 是转义 `&`）

   **你应该看到对比**：

   | 用 `lstat`（正确） | 用 `stat`（错误） |
   |---|---|
   | `lrwxrwxrwx ... 13 ... shortcut` | `-rw-r--r-- ... 370 ... shortcut` |

4. **看 inode 与硬链接**
   ```bash
   echo hello > a.txt
   ln a.txt b.txt            # 硬链接（不是 ln -s）
   ls -li a.txt b.txt        # 第一列 inode 号：两个一样
   rm a.txt
   cat b.txt                 # 还能读到 → 因为 inode 还在，链接数从 2 变 1
   ```
   **你应该看到**：`a.txt` 和 `b.txt` 的 inode 号相同、链接数是 2；`rm a.txt` 后 `b.txt` 内容仍在。

5. **看目录的链接数**
   ```bash
   mkdir d1 d2 && ls -ld . d1
   ```
   **你应该看到**：`.` 的链接数 = **2 + 子目录数**（`. ` 自己 1 个 + 父目录里的名字 1 个 + 每个子目录的 `..` 1 个）。

6. **【改坏】不跳过 `.` 和 `..`**
   把 `if (!strcmp(e->d_name, ".") ...) continue;` 那行注释掉，重编译运行。
   **你会看到**：输出里出现 `.` 和 `..`——这就是"为什么 `ls -a` 才显示它们"的原因（`ls` 默认过滤）。

7. **盲敲**：删掉 `~/lab/day12`，不看文档重写 `mode_str()` + 主循环

**知识点**：
- **目录 = "名字→inode"的映射表**；文件名在目录项里，**不在 inode 里**
- **`lstat` 不追符号链接、`stat` 追** → 写 `ls -l` 必须用 `lstat`
- **`st_mode` 高 4 位是类型、低 12 位是权限**；`S_ISDIR` 等宏判类型
- **三个时间**：`atime` 读 / `mtime` 内容 / `ctime` inode；`chmod` 只改 ctime
- **目录链接数 = 2 + 子目录数**；文件链接数 = 指向它的目录项个数
- `readdir` 会返回 `.` 和 `..`，**要自己过滤**

**面试题**：

**Q1（概念）**：`stat` 和 `lstat` 的区别？写 `ls -l` 应该用哪个，为什么？
**答案**：`stat` 会**跟随符号链接**，返回目标文件的信息；`lstat` **不跟随**，返回链接本身的信息。`ls -l` 要显示"这是一个链接、指向哪里"，所以必须用 `lstat`。用 `stat` 会把软链接显示成普通文件（大小/权限都是目标的），误导使用者。

**Q2（概念）**：文件名存在 inode 里吗？硬链接为什么能"一个文件多个名字"？
**答案**：**不在**。文件名存在**目录项**里（目录文件的内容是"名字→inode 号"）。硬链接就是**在另一个目录项里写同一个 inode 号**，所以两个名字指向同一份数据；inode 里的 `st_nlink` 记录有多少个目录项指向它，减到 0 才真正删数据。软链接则是**独立的一个文件**，内容是目标路径字符串。

**Q3（概念）**：`atime`、`mtime`、`ctime` 分别在什么时候变？`chmod` 改哪个？
**答案**：`atime` 读文件时变；`mtime` 文件**内容**变时变；`ctime` 文件**inode 元数据**变时变（权限、属主、链接数、改名）。`chmod` 只改 **ctime**，不改 `mtime`——所以"改了权限但 `make` 不重编"是正确的。注意 `ctime` 不是"创建时间"，创建时间在 Linux 上要看 `statx` 的 `stx_btime`。

**Q4（代码）**：写伪代码实现 `ls -l` 的核心循环，并说明要处理哪些边界。
**答案**：
```c
DIR *d = opendir(dir);
while ((e = readdir(d))) {
    跳过 "." 和 "..";
    snprintf(path, "%s/%s", dir, e->d_name);
    if (lstat(path, &st) < 0) { perror; continue; }   /* 断链/无权限 */
    打印 mode_str(st.st_mode)、st_nlink、属主/组、st_size、mtime、e->d_name;
}
closedir(d);
```
边界：① 过滤 `.`/`..`；② `lstat` 失败要跳过而不是退出（无权限的目录项）；③ 路径拼接要防溢出；④ `getpwuid` 可能返回 NULL（uid 无对应名字）；⑤ 大文件用 `%lld`；⑥ `d_type` 可能是 `DT_UNKNOWN`，要 fallback 到 `lstat`。

**学完你应该理解**：
1. **目录是文件**，内容是"名字→inode"的表；所以改名/硬链接都很"便宜"
2. **inode 里没有文件名**——这是理解硬链接/软链接/`rm` 的关键
3. **`lstat` vs `stat` 是一个"界面正确性"问题**，不是细节
4. **三个时间各有语义**，`ctime` 不是创建时间
5. **读目录是"流式"的**：`readdir` 一项一项返回，不保证顺序

---

