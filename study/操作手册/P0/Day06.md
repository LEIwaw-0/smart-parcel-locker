# Day 6 · 管道、重定向与系统状态

> 阶段 **P0** · 由 `P0-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：程序不直接操作"文件、设备、管道"，而是操作 **fd 表**里的小整数（0/1/2/3…）。
**重定向 = 在程序启动前改 fd 表的指向**；**管道 = 把两个进程的 fd 接在一起**。所以"重定向顺序决定结果"不是怪癖，而是"按顺序改表"的直接后果。
`/proc` 和 `/sys` 把内核状态变成**文件**，这才让"看状态"和"写脚本"变成同一件事——这是 Linux 可观测性的地基。

**学习目标**：把"看系统状态"变成肌肉记忆，彻底搞清 `2>&1` 的顺序

**具体任务**：

1. **三种重定向**
   ```bash
   mkdir -p ~/lab/day06 && cd ~/lab/day06
   ls /etc > out.txt
   ls /etc >> out.txt
   ls /nosuch 2> err.txt
   wc -l out.txt; cat err.txt
   ```
   命令说明：
   - `>`：把 **stdout** 写进文件（**覆盖**）
   - `>>`：追加
   - `2>`：只重定向 **stderr**（fd 2）
   - 预期：out.txt 行数是两次 ls 的和；err.txt 里是错误信息

2. **`2>&1` 对称对照**
   ```bash
   rm -f a.log b.log
   ls /etc /nosuch >  a.log 2>&1
   ls /etc /nosuch 2>&1 > b.log
   wc -l a.log b.log
   ```
   命令说明：
   - `2>&1`：让 **fd2 复制 fd1 当前指向**
   - 重定向**从左到右**执行 → 顺序决定结果
   - 预期：a.log 含错误行；b.log **只有目录内容**，错误打在屏幕

3. **`tee` 同时看和存**
   ```bash
   ls -l /etc | tee ls_etc.txt | wc -l
   wc -l ls_etc.txt
   ```
   命令说明：
   - `tee 文件`：一份给屏幕、一份给文件（三通管）
   - 管道**只传 stdout**，不传 stderr

4. **时间三层**
   ```bash
   date; date -R
   timedatectl 2>/dev/null
   sudo hwclock -r
   ls -l /etc/localtime; echo "[$TZ]"
   TZ=UTC date
   ```
   命令说明：
   - `date`：系统时间；`date -R`：RFC 2822 格式（带时区偏移）
   - `timedatectl`：systemd 的时间/时区/NTP 状态
   - `hwclock -r`：读 **RTC 硬件时钟**（需 root）
   - `/etc/localtime`：指向时区文件；`$TZ`：环境变量，**优先级最高**
   - `TZ=UTC date`：临时变量只影响这一条命令 → 小时数与 `date` 不同

5. **系统四查 + 端口定位**
   ```bash
   df -h; df -i; free -h; uptime
   ss -lntp; ip -4 addr show | grep inet

   python3 -m http.server 8080 &
   sleep 1
   sudo ss -lntp | grep :8080
   sudo ss -lntp 'sport = :8080'
   PID=$(pgrep -f "http.server 8080"); ps -p $PID -o pid,ppid,cmd
   kill -TERM $PID
   ```
   命令说明：
   - `df -h`/`df -i`：磁盘空间 / **inode** 使用率
   - `free -h`：内存，**看 available**
   - `uptime`：负载与运行时长
   - `ss -lntp`：`-l` 监听、`-n` 数字、`-t` TCP、`-p` 进程（需 root）
   - `ip -4 addr`：网卡与 IPv4
   - `python3 -m http.server 8080`：起一个占 8080 的测试服务
   - `pgrep -f "..."`：按**完整命令行**匹配（`-f`），适合匹配带参数的命令
   - `ps -p PID -o ...`：看指定 PID 的信息
   - **空输出也是结论**：说明该端口没有进程监听

6. **找最大文件/目录**
   ```bash
   du -sh ~/lab/* | sort -rh | head -5
   du -ah ~/lab | sort -rh | head -10
   ```
   命令说明：
   - `du -sh`：`-s` 只汇总不展开、`-h` 人类可读
   - `du -ah`：`-a` 连文件也列出
   - `sort -rh`：`-h` 按"人类可读大小"比较、`-r` 倒序

7. **【改坏】`2>1` 会造出一个文件**
   ```bash
   ls /nosuch 2>1; ls -l 1; cat 1; rm -f 1
   ```
   命令说明：
   - `2>1` 不是"把 2 指向 1"，而是"把 fd2 重定向到**名为 `1` 的文件**"（`>` 后跟的是文件名）
   - 正确写法是 `2>&1`（`&` 表示"这是 fd 号"）

8. **盲敲**：不看文档，重做第 2 条和第 5 条的端口定位

**知识点**：
- **三个出口**：0 stdin / 1 stdout / 2 stderr；`>` 等价 `1>`
- **`2>&1` 复制的是"此刻" fd1 的指向**，所以顺序（`>file 2>&1` vs `2>&1 >file`）决定结果
- **管道只传 stdout**；要连 stderr 必须 `2>&1 | ...`
- **时间三层**：RTC / 系统时间 / 时区；`$TZ` 优先级最高

**面试题**：

**Q1（概念）**：`cmd > file 2>&1` 和 `cmd 2>&1 > file` 为什么结果不同？
**答案**：重定向从左到右。前者先把 fd1 指向 file，再让 fd2 复制 fd1（也是 file）→ 都进文件；后者先让 fd2 复制 fd1（此时还指终端），再把 fd1 指向 file → 错误仍打屏幕。

**Q2（概念）**：`df` 快满但 `du` 加起来不多，原因？
**答案**：最常见"文件已删但仍被进程打开"——引用未归零空间不释放，用 `lsof +L1` 查。其他：ext4 保留块、`chattr +i`、NFS 挂载点被覆盖、日志/快照。

**Q3（概念）**：设备时间不对怎么分层查？
**答案**：① 系统时间 `date`；② RTC `hwclock -r`（断电重启回老时间 = 电池没电）；③ 时区 `/etc/localtime`、`$TZ`（差整小时）。修复：`timedatectl set-timezone`、`set-ntp true`、`hwclock -w`。

**Q4（代码）**：查 80 端口占用并安全停掉。
**答案**：
```bash
sudo ss -lntp | grep :80        # 或 lsof -i :80
ps -p <PID> -o pid,ppid,cmd     # 先确认是什么服务
sudo kill -TERM <PID>           # 优雅停
# 仍不退出再 sudo kill -9 <PID>
```
**没有输出也是结论**：该端口当前没人监听。

**学完你应该理解**：
1. **fd 表**是重定向和管道的底层——所有"奇怪行为"都能用它解释
2. 为什么 `2>&1` 的位置决定结果（复制"此刻"的指向）
3. 管道只传 stdout，以及为什么"错误丢失"是线上排障的常见坑
4. 时间的**三层模型**（RTC / 系统 / 时区），以及查顺序
5. **空输出也是结论**——"没找到"和"命令错了"是两件事

---

