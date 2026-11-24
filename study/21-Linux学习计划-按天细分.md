# 21 · 白天 Linux 学习计划 · 按天细分（Day 1–14）

> **学习者背景**：STM32 标准库功底扎实，FreeRTOS 项目在整理中，有 **GEC6818 开发板**（S5P6818，八核 Cortex-A53）+ 虚拟机 Ubuntu
> **本文件覆盖**：第 1 周（P0 工作方式）+ 第 2 周（P1 文件 IO），共 **14 天**
> **每日投入**：白天 2 个单元 ≈ 110 分钟（课内完成）；晚上另算（项目 Day，见 [20](20-84天逐日任务与面试题.md)）
> **面试题**：**每天 4 题**，概念 + 代码混合，答案当天可见
> **后续**：Day 15–84 按同样密度续写（第 3 周起为系统编程/网络/构建/驱动）
> **配套**：晚上 19:00–21:00 的项目部分见 **[22-晚上项目学习计划-按天细分](22-晚上项目学习计划-按天细分.md)**（同格式）。
> **⚠️ 实际执行请看 [23-白天 Linux·逐日讲解版](23-白天Linux-逐日讲解版.md)**：
> 本文件是**计划版**（题 + 答案），23 是**讲解版**（每条命令都解释、知识点贴在代码旁边）。**照着 23 敲。**
>
> ⚠️ **一处事实更正**：GEC6818 的 SoC 是 **S5P6818（八核 Cortex-A53，1.4GHz）**，**不是 Exynos 4412 / Cortex-A9**。
> Exynos 4412（四核 A9）对应的是粤嵌另一块板（GEC-4412）。面试被问"你这块板什么架构"答错，是硬伤。

---

## 第 1 周 · P0 工作方式

### Day 1 · 环境自检 + 学会求助（man 体系）

**学习目标**：确认虚拟机、编译器、串口、SSH 四条链路都通，并建立"不会就查 man"的习惯——这是 Linux 里最重要的元能力

**具体任务**：

1. 确认虚拟机可用，并记录版本信息：
   ```bash
   uname -a          # 内核名称/主机名/内核版本/架构
   cat /etc/os-release   # 发行版信息
   nproc             # 逻辑 CPU 数量
   free -h           # 内存
   df -h             # 磁盘
   ```
2. 确认编译环境（第 2 周要用）：
   ```bash
   gcc -v
   make -v
   gdb --version
   ```
3. 确认串口与开发板链路：USB-TTL 接 GEC6818 的调试口，115200 8N1 打开串口，上电看有没有启动打印；
   能进系统就跑 `uname -a` 和 `cat /proc/cpuinfo`，**记下 CPU 架构是 `armv7l` 还是 `aarch64`**。
4. 建立实验目录并学会求助：
   ```bash
   mkdir -p ~/lab && cd ~/lab
   man man            # 先读 man 自己的手册
   man 5 passwd       # 指定第 5 节（文件格式）
   man -k "copy file" # 按关键字搜索手册（apropos 的等价写法）
   ```
5. 用三种方式查同一个命令，对比差别：
   ```bash
   type ls            # 它是内建命令、别名，还是外部程序？
   which ls           # 只在 PATH 里找外部可执行
   whereis ls         # 二进制 + 手册 + 源码位置
   ```
6. **【改坏】**：`man 一个不存在的命令`，观察报错与退出码：
   ```bash
   man nosuchcmd; echo "exit=$?"
   ```

**知识点**：
- **man 手册的 8 个节**：1 用户命令 / 2 系统调用 / 3 库函数 / 4 设备与特殊文件 / 5 文件格式与约定 / 6 游戏 / 7 杂项 / 8 系统管理命令。查 `open` 要 `man 2 open`（系统调用），查 `printf` 要 `man 3 printf`（库函数），查 `passwd` 要 `man 5 passwd`（文件格式）
- **`type` 比 `which` 更可信**：`type` 是 shell 内建，能识别别名（alias）、shell 函数和内建命令；`which` 只在 PATH 里找外部可执行，对别名/内建无能为力
- **退出码 `$?`**：0 表示成功，非 0 表示失败。这是写脚本和排障的基础——**任何命令都可能失败，先看退出码**
- **`man -k`（apropos）**：按关键字搜手册页的描述行，不知道命令名时用它

**面试题**：

**Q1（概念）**：`man` 手册分哪几节？你想查 `open` 这个函数的用法，应该用哪条命令？为什么直接 `man open` 可能看到错的东西？  
**答案**：man 分 8 节：1 用户命令、2 系统调用、3 库函数、4 设备与特殊文件、5 文件格式与约定、6 游戏、7 杂项、8 系统管理。查 `open` 应写 `man 2 open`（系统调用）。直接 `man open` 时 man 按节的默认顺序（通常 1→8）找到第一个匹配就停下，可能返回的是某个叫 open 的**用户命令**而不是系统调用，所以必须显式指定节号：查系统调用写 `man 2 xxx`，查 C 库函数写 `man 3 xxx`。

**Q2（概念）**：命令提示 "command not found"，你怎么区分是"没装"还是"不在 PATH 里"？  
**答案**：分三步：① `which <cmd>` / `type <cmd>`——两者都找不到，说明 shell 在 PATH 里没看到它；② `ls -l /usr/bin/<cmd> /bin/<cmd>` 或 `dpkg -L <包名>`——文件存在说明是 PATH 问题，不存在说明没装；③ `echo $PATH` 看当前 PATH，用绝对路径直接执行验证（如 `/usr/sbin/ifconfig`），能执行 = 纯 PATH 问题（常见于 `ifconfig` 这类在 `/sbin`、`/usr/sbin` 的命令，普通用户默认不在 PATH 里）。补充：`command not found` 与 `Permission denied` 是两种不同错误，后者是找到了但没有 x 权限。

**Q3（代码）**：写出三条命令，分别完成：① 查 `stat` 的系统调用手册；② 按关键字搜索"列出目录"相关的手册页；③ 查看 `cp` 命令的可执行文件、手册页和源码位置。  
**答案**：
```bash
# ① 查系统调用
man 2 stat

# ② 按关键字搜索手册（等价 apropos）
man -k "list directory"

# ③ 查二进制/手册/源码位置
whereis cp
# 输出示例：cp: /usr/bin/cp /usr/share/man/man1/cp.1.gz
```
补充：`whereis` 只按固定目录查找，比 `find /` 快得多；查命令实际调用的是哪个（PATH 中第一个）用 `which`；查是别名/内建/函数用 `type -a`。

**Q4（概念）**：Linux 里"一切皆文件"具体指什么？举两个你板子上能验证的例子。  
**答案**：Linux 把设备、内核状态、进程信息都抽象成文件，用统一接口（open/read/write/close）访问。两个可验证的例子：① 串口设备 `/dev/ttyS0`，`echo hi > /dev/ttyS0` 就是往串口发数据，等价于操作 STM32 的 USART 数据寄存器，但用的是文件接口；② 进程信息 `/proc/<pid>/status`，`cat` 它就能看到进程状态/内存/线程数，这些内容由内核实时生成，磁盘上并不存在。好处是用户程序不需要为每种硬件写专用 API。

---

### Day 2 · 文件与目录操作 + inode 入门

**学习目标**：熟练创建/复制/移动/删除，并理解"文件名只是 inode 的一个引用"——这是后面理解硬链接、删除正在使用的文件、磁盘不释放的基础

**具体任务**：

1. 建立练习目录结构并观察 inode：
   ```bash
   mkdir -p ~/lab/day02/d1/d2
   cd ~/lab/day02
   touch f1.txt && echo "hello" > f1.txt
   ls -li              # -i 显示 inode 号
   stat f1.txt         # 看 inode/大小/权限/三个时间戳
   ```
2. 复制与移动（注意 `-r` 和"跨文件系统"的差别）：
   ```bash
   cp f1.txt f1_copy.txt          # 文件复制，新 inode
   cp -r d1 d1_copy               # 目录复制必须 -r
   mv f1_copy.txt d1/             # 移动（同文件系统只是改目录项）
   mv d1/f1_copy.txt f1_renamed.txt   # 同目录 mv = 重命名
   ```
3. 软链接与硬链接，并用 inode 验证区别：
   ```bash
   ln f1.txt hard_link            # 硬链接：inode 相同
   ln -s f1.txt soft_link         # 软链接：新 inode
   ls -li f1.txt hard_link soft_link
   rm f1.txt
   cat hard_link                  # 还能读到 hello
   cat soft_link                  # 报错：No such file or directory
   ```
4. 观察"删除后磁盘为什么不释放"：
   ```bash
   # 终端 A：造一个大文件并让进程一直打开它
   dd if=/dev/zero of=~/lab/day02/big.bin bs=1M count=100
   tail -f ~/lab/day02/big.bin &
   # 终端 B：删除它，再看 df 和 lsof
   rm ~/lab/day02/big.bin
   df -h | grep -E "Filesystem|/$"
   lsof +L1            # 列出已删除但仍被打开的文件
   ```
5. **【改坏】**：删掉软链接指向的源文件后，再 `cat` 软链接，记下报错原文；然后用 `readlink` 看它指向什么：
   ```bash
   readlink soft_link; echo "exit=$?"
   ```

**知识点**：
- **inode**：每个文件唯一的索引节点，存元数据（权限、属主、大小、时间、数据块指针）。**文件名不是 inode 的属性**，目录项才是"名字 → inode 号"的映射
- **硬链接**：多一个文件名指向同一 inode，`ls -l` 第二列（link count）加 1；删除其中一个不影响其他；**不能跨文件系统、不能给目录建**
- **软链接**：独立文件，内容是目标路径字符串，有自己的 inode（类型为 `l`）；源文件删除后悬空（dangling）
- **`df` 不释放的原因**：`rm` 只删目录项，inode 和数据块要等引用计数归零才回收。进程还开着该文件时，引用还在，空间不释放。要用 `lsof +L1` 找到进程，重启它（或用 `> /proc/<pid>/fd/<n>` 截断）后空间才回来

**面试题**：

**Q1（概念）**：硬链接和软链接的本质区别？删掉原文件后各自会怎样？  
**答案**：硬链接是"同一 inode 的另一个文件名"，软链接是"内容为目标路径的独立文件"。删原文件后：硬链接仍可正常访问（inode 引用计数减 1，仍 >0，数据块不释放）；软链接变成悬空链接，访问报 `No such file or directory`。另外硬链接不能跨文件系统（inode 号在各自文件系统内独立）、不能指向目录；软链接两者都可以。`ls -li` 看 inode 号相同 = 硬链接。

**Q2（概念）**：删掉一个正在被程序打开的大文件，`df` 为什么没变小？怎么查、怎么救？  
**答案**：`rm` 只删除了目录项，inode 和数据块由引用计数管理；进程仍持有打开的文件描述符，引用未归零，空间不释放。查：`lsof +L1`（或 `lsof | grep deleted`）列出"已删除但仍打开"的文件及其进程。救：重启该进程让 fd 关闭，或在不重启服务的前提下截断：`> /proc/<pid>/fd/<n>`（对日志类文件可用）。这是线上磁盘告警的经典原因。

**Q3（代码）**：写命令：① 找出 `~/lab` 下所有 7 天内修改过的 `.c` 文件；② 找出 `/var` 下大于 100MB 的文件并按大小倒序。  
**答案**：
```bash
# ① 7 天内修改的 .c
find ~/lab -name "*.c" -mtime -7

# ② 大于 100MB，按大小倒序
find /var -type f -size +100M -print0 | xargs -0 du -h | sort -rh | head -20
```
说明：`-mtime -7` 是"小于 7 天"（`+7` 是大于 7 天，`7` 是恰好第 7 天）；`-print0` + `xargs -0` 是为了兼容文件名里的空格/换行。

**Q4（概念）**：`cp` 和 `mv` 在"同一文件系统内"和"跨文件系统"时，内部行为有什么不同？  
**答案**：同一文件系统内：`mv` 只修改目录项（重命名/改路径），不搬运数据，瞬间完成；`cp` 要真的读数据再写一份新数据块。跨文件系统：`mv` 退化为"复制 + 删除源"，速度取决于文件大小，且**可能中途失败导致两份都不完整**（大文件搬运要注意）。这个差别在嵌入式里很实际：SD 卡和 eMMC 是两个文件系统，`mv` 大文件会很慢。

---

### Day 3 · 查看与搜索（grep / find / sort / uniq / xargs）

**学习目标**：用一条命令从几千行日志里捞出你要的那几行——这是排障时最高频的动作

**具体任务**：

1. 生成一份假日志，练习从里面捞东西：
   ```bash
   cd ~/lab && mkdir -p day03 && cd day03
   for i in $(seq 1 200); do
     echo "2026-11-12 10:0$((i%9)):00 INFO ip=10.0.0.$((i%7)) uid=$((i%5)) msg=ok" 
   done > access.log
   ```
2. `grep` 常用参数各用一次：
   ```bash
   grep -c "INFO" access.log        # 计数
   grep -n "uid=3" access.log       # 带行号
   grep -i "info" access.log        # 忽略大小写
   grep -v "msg=ok" access.log      # 反选
   grep -E "uid=(2|4)" access.log   # 扩展正则
   ```
3. 管道组合：统计出现次数最多的 IP 前 3：
   ```bash
   awk '{print $4}' access.log | cut -d= -f2 | sort | uniq -c | sort -rn | head -3
   ```
4. `find` 三种条件各一次：
   ```bash
   find ~/lab -type f -name "*.log"
   find ~/lab -type f -mmin -60        # 一小时内改过
   find ~/lab -type f -size +1k -exec ls -lh {} \;
   ```
5. `xargs` 与 `-print0`（处理带空格的文件名）：
   ```bash
   touch "a b.txt"
   find ~/lab/day03 -name "*.txt" -print0 | xargs -0 ls -l
   ```
6. **【改坏】**：把上面的 `grep -E "uid=(2|4)"` 写成 `grep "uid=(2|4)"`（不加 `-E`），观察匹配结果为什么变成 0 行——记下"基本正则里 `|` 和 `()` 需要转义"这件事。

**知识点**：
- **BRE / ERE / 固定串**：`grep` 默认基本正则（BRE），`+ ? | ( ) { }` 需要转义；`grep -E` 是扩展正则（ERE），直接可用；`grep -F` 不解析正则，纯字符串匹配最快。`egrep`/`fgrep` 是它们的旧写法
- **`sort | uniq -c | sort -rn`**：统计频次的固定套路——先排序让相同项相邻（`uniq` 只能处理相邻重复），再计数，再按次数倒序
- **`find -exec {} +` 与 `xargs`**：`-exec ... +` 会把多个文件合并成一条命令的参数（快）；`-exec ... \;` 每个文件调一次（慢）。`xargs` 默认按空白切分，**文件名带空格会切错**，必须配 `-print0` + `xargs -0`
- **`-mtime` 与 `-mmin`**：前者以天（24h 为粒度），后者以分钟。`-mtime 0` ≈ 24 小时内，`-mtime +1` 是超过 1 天

**面试题**：

**Q1（概念）**：`find -exec {} \;` 和 `find ... | xargs` 有什么区别？文件名带空格时哪个会出错？  
**答案**：`-exec ... \;` 由 find 自己逐个调用命令，参数不经 shell 再切分，天然安全；`-exec ... +` 会把参数批量合并，效率高。`xargs` 默认按空白字符切分输入，**文件名含空格或换行就会被拆成两个参数**，必须用 `find -print0 | xargs -0`。此外 `-exec` 不能接管道，`xargs` 可以配合任意命令。

**Q2（概念）**：`grep`、`grep -E`、`grep -F` 三者的区别？什么时候必须用 `-E`？  
**答案**：`grep` 用基本正则（BRE），元字符 `+ ? | ( ) { }` 必须加反斜杠转义；`grep -E` 用扩展正则（ERE），这些元字符直接生效；`grep -F` 完全按固定字符串匹配，不解析任何正则，速度最快（适合搜索含大量 `.` `*` 的代码片段）。要写 `(a|b)+` 这类组合时用 `-E` 更可读；要搜含特殊字符的字面量时用 `-F`。

**Q3（代码）**：统计访问日志里出现次数最多的前 5 个 IP，写出完整管道。  
**答案**：
```bash
awk '{print $1}' access.log | sort | uniq -c | sort -rn | head -5
```
思路：字段提取 → 排序（让相同项相邻）→ `uniq -c` 计数 → 按次数倒序 → 取前 5。若日志字段位置不同，把 `$1` 改成对应列；也可用 `cut -d' ' -f1` 替代 awk。

**Q4（概念）**：`find / -name "*.conf"` 很慢，为什么？有什么更快的替代？  
**答案**：`find` 是实时遍历目录树，`/` 下几十万文件，每个都要读目录项，慢在 IO 与遍历。更快的做法：① `locate *.conf`（读预建索引数据库 `/var/lib/mlocate`，毫秒级，但可能不是最新，需 `updatedb` 更新）；② 缩小范围（`find /etc`）；③ 嵌入式板上常没有 mlocate，就用 `find` 限定目录 + `-maxdepth` 控制深度。

---

### Day 4 · 权限与属主（亲手造一个"写不进"的故障）

**学习目标**：把权限从"背数字"变成"能定位"——目标是你看到一个"Permission denied"就知道该查哪三层

**具体任务**：

1. 观察默认权限与 umask：
   ```bash
   umask               # 通常是 0022
   cd ~/lab && mkdir -p day04 && cd day04
   touch f.txt && mkdir d
   ls -ld f.txt d       # 文件 644，目录 755
   ```
2. 数字法与符号法各改一次：
   ```bash
   chmod 600 f.txt; ls -l f.txt        # rw-------
   chmod u+x,g+r,o-rwx f.txt; ls -l f.txt
   chmod 755 d; ls -ld d
   ```
3. **造故障（今天的核心）**：让普通用户写不进自己的目录：
   ```bash
   # 三种典型原因，逐个造一遍
   chmod 555 d                       # 原因 A：目录没有 w 权限
   touch d/x.txt                     # 报 Permission denied
   chmod 755 d && chmod 444 f.txt    # 原因 B：文件本身只读
   echo hi > f.txt                   # 报 Permission denied
   sudo chown root f.txt             # 原因 C：属主不是你
   echo hi > f.txt                   # 仍然 Permission denied
   ```
4. 定位三层原因的命令组合：
   ```bash
   ls -ld d f.txt        # 看目录/文件的权限与属主
   id                    # 我是谁、在哪些组
   namei -l ~/lab/day04/d/x.txt   # 逐级列出路径上每一层的权限
   findmnt -T ~/lab      # 是否只读挂载（ro）
   ```
5. 特殊权限位（知道就行，第 9 周用得上）：
   ```bash
   ls -l /usr/bin/passwd     # 看到 rws，s 就是 SUID
   ls -ld /tmp               # 看到 rwt，t 是 sticky（只有属主能删自己的文件）
   ```
6. **【改坏】**：把目录权限改成 `700`（别人进不去），用另一个用户或 sudo -u 试 `cd`，记下报错；再改成 `400`（有 r 无 x），先 `ls` 成功、再 `cd` 失败——**这个对比就是"目录 x 权限"的含义**。

**知识点**：
- **三位数字**：属主/组/其他，r=4 w=2 x=1，7=rwx、6=rw-、5=r-x、4=r--
- **目录的 x 不是"执行"**：是"能进入并解析路径"（cd、访问目录内文件）。只有 r 能 `ls` 看到名字，但没有 x 就进不去、也打不开里面的文件
- **umask**：新建文件基准 666、目录基准 777，umask 是"屏蔽掉的位"（不是减法，是位与非）。umask 022 → 文件 644、目录 755
- **三层排查顺序**：文件权限 → 所在目录权限 → 属主/组是否匹配 → 是否只读挂载（`ro`）。嵌入式里第四层最容易被忽略：根文件系统挂载成 `ro` 时，`chmod` 根本改不动

**面试题**：

**Q1（概念）**：目录的 `x` 权限到底是什么意思？为什么目录通常设 755 而不是 644？  
**答案**：目录的 `x` 表示"可以进入该目录、并能解析其中文件的 inode"，也就是能 `cd` 进去、能访问里面的文件；`r` 是能列出目录内容（`ls`）；`w` 是能在目录内创建/删除文件（**注意：删文件看的是目录的 w，不是文件的 w**）。若目录是 644（有 r 无 x），`ls` 能看到文件名但 `cd` 和访问文件都会失败。755 = 属主可读写进入、其他人可进入可列目录，这是"共享只读目录"的常用设置。

**Q2（概念）**：为什么我新建的文件是 644 而不是 777？umask 是怎么参与计算的？  
**答案**：新建文件的基准权限是 666（目录是 777），实际权限 = 基准 & ~umask（按位与非，不是减法）。Ubuntu 默认 umask=022，则文件 666 & ~022 = 644、目录 777 & ~022 = 755。设计的初衷是"默认最小权限"：新建文件默认不给其他人写权限，避免误改。注意用 `umask 077` 后新文件是 600，但**只对之后新建的生效，已存在的文件不变**。

**Q3（代码）**：你执行 `echo hi > /data/app.log` 报 `Permission denied`，写出你的排查命令序列（至少 4 条），并说明每条能排除什么。  
**答案**：
```bash
ls -ld /data/app.log      # 文件权限/属主：属主不是你且无 o+w，或文件只读
ls -ld /data              # 目录是否有 w：目录 555 时连 root 都要看 DAC_OVERRIDE
id                        # 我是否在属组里（组权限是否生效）
namei -l /data/app.log    # 逐级列出路径每层权限，找出到底卡在哪一级
findmnt -T /data          # 是否只读挂载（ro），只读时任何 chmod 都无效
```
再补一条：`lsattr` 查不可变位（`i` 属性，`chattr +i` 后 root 也写不进）。

**Q4（概念）**：`/usr/bin/passwd` 的权限是 `rwsr-xr-x`，那个 `s` 是什么？为什么改密码需要它？给了什么风险？  
**答案**：`s` 是 SUID（Set User ID，数字 4）。进程执行时**以文件属主身份运行**，而不是调用者身份。`passwd` 属主是 root，所以普通用户执行它时能临时获得 root 权限去改写 `/etc/shadow`——这正是改密码必须的。风险：SUID 程序若有漏洞，等于给了提权通道，所以线上排查提权时常查 `find / -perm -4000 -type f`。相对地 SGID（2）作用于组，sticky（1，目录上的 `t`）作用是"目录内只有文件属主能删自己的文件"，`/tmp` 就是典型。

---

### Day 5 · 进程与信号（kill / ps / pstree / jobs）

**学习目标**：能从"系统卡了"一路查到"具体哪个进程、什么状态、怎么处理"

**具体任务**：

1. 看进程的全貌（三套视角）：
   ```bash
   ps aux | head -20              # BSD 风格，看 CPU/MEM/STAT
   ps -ef                         # System V 风格，看 PPID
   top -b -n 1 | head -15         # 快照式
   ```
2. 制造一个后台进程并用三种方式找到它：
   ```bash
   sleep 300 &
   jobs                # 当前 shell 的任务表
   ps -ef | grep sleep | grep -v grep
   pstree -p $$        # 以当前 shell 为根看进程树
   ```
3. 信号：优雅终止 vs 强杀：
   ```bash
   kill -TERM %1       # 15，可被捕获，程序能清理后退出
   kill -9 %1          # 9，不可捕获，直接死
   ```
4. 看一个进程的"内脏"（`/proc` 视角，第 9 周会深挖）：
   ```bash
   PID=$(pgrep -n sleep || pgrep -n bash)
   ls /proc/$PID/
   cat /proc/$PID/status | head -20     # 状态/内存/线程数
   ls -l /proc/$PID/fd | head           # 打开的文件描述符
   cat /proc/$PID/cmdline | tr '\0' ' ' # 完整命令行
   ```
5. `nohup` 与 SIGHUP（断开 SSH 后进程还在的原理）：
   ```bash
   nohup sleep 600 > /dev/null 2>&1 &
   ps -ef | grep -v grep | grep "sleep 600"
   ```
6. **【改坏】**：`kill -9` 一个进程后再 `ps -ef | grep defunct`，如果看到 `Z` 状态，记下它——僵尸进程长什么样。再对比：`kill -TERM` 一个前台进程，看它是否有机会打印"正在退出"。

**知识点**：
- **STAT 列**：`R` 运行、`S` 可中断睡眠、`D` 不可中断睡眠（多在等 IO，**杀不掉**）、`T` 停止、`Z` 僵尸
- **`-9` 与 `-15`**：15 是 SIGTERM，进程可捕获，能关文件、写日志、释放锁；9 是 SIGKILL，内核直接回收，程序没有清理机会。**所以"优雅重启"永远先 TERM，等几秒再 9**
- **僵尸进程**：子进程已退出但父进程没 `wait`，内核保留一条状态记录（不含内存）。占 PID 表，不占 CPU，但大量僵尸会耗尽 PID
- **`D` 状态杀不掉**：进程卡在不可中断睡眠（通常是 IO/驱动），`kill -9` 也不会立即生效，要等 IO 返回或重启设备。嵌入式里常见于 Flash/SD 卡挂死

**面试题**：

**Q1（概念）**：`kill -9` 和 `kill -15` 的区别？为什么生产环境一般不先上 `-9`？  
**答案**：`-15`（SIGTERM）可被捕获，进程能执行清理（关文件、提交事务、删临时文件、通知对端）后退出；`-9`（SIGKILL）不可捕获、不可忽略，内核直接回收，可能留下半写文件、未释放的锁、孤儿子进程。正确流程：先 `-15`，等待几秒，不退出再 `-9`。补充：`kill` 本质是发信号，不是"杀"；`kill -l` 可列出所有信号；`SIGHUP`（1）常用于"重载配置"。

**Q2（概念）**：僵尸进程是怎么产生的？为什么它`ps`里还在但几乎不占资源？怎么处理？  
**答案**：子进程先退出，内核保留它的退出状态等待父进程读取；父进程未调用 `wait()/waitpid()` 读取，这条记录就一直留着，表现为 `STAT=Z`。它不占内存和 CPU，只占一个 PID 和内核里一条 task 记录。处理：让父进程正确 `wait`（或注册 `SIGCHLD` 处理），父进程退出后被 init/systemd 收养并回收；**给僵尸发信号无效**，因为它已经死了。

**Q3（代码）**：写命令：① 找出占用 8080 端口的进程并终止；② 列出当前登录用户打开的所有文件；③ 查看某进程打开了哪些文件。  
**答案**：
```bash
# ① 找端口 → PID → 杀
ss -lntp | grep :8080            # 或 lsof -i:8080
ss -lntp | grep :8080 | awk -F'pid=' '{print $2}' | cut -d, -f1 | xargs -r kill

# ② 某个用户打开的所有文件
lsof -u ubuntu

# ③ 某个进程打开的文件
lsof -p <PID>                    # 或 ls -l /proc/<PID>/fd
```
补：`ss` 替代 `netstat`（更快、信息更新），`lsof` 需要 root 才能看全系统。

**Q4（概念）**：`nohup cmd &` 为什么能让你断开 SSH 后进程还活着？  
**答案**：`nohup` 做了两件事：**忽略 SIGHUP**（断开终端时系统会向前台进程组发 SIGHUP，默认行为是终止）+ 把 stdout/stderr 重定向到 `nohup.out`（否则写已关闭的终端会得到 `SIGHUP`/EIO）。`&` 只是放到后台。但严格说"还活着"还依赖进程没有 controlling terminal 依赖；更彻底的做法是做成服务（systemd）或用 `setsid` 开新会话——这就是第 3 周要做的 daemon。

---

### Day 6 · 管道、重定向与系统状态命令

**学习目标**：把"看系统状态"变成一套肌肉记忆：时间、磁盘、端口、内存，四条命令各查什么

**具体任务**：

1. 三种重定向各做一次，并验证顺序陷阱：
   ```bash
   ls /etc /nosuch  > /dev/null 2>&1    # 正确：错误也被丢弃
   ls /etc /nosuch  2>&1 > /dev/null    # 陷阱：错误仍打到屏幕
   ls /etc /nosuch &> all.log           # bash 简写
   ```
2. 管道组合三连（从大到小、从多到少）：
   ```bash
   du -sh ~/lab/* | sort -rh | head -5
   ps aux --sort=-%mem | head -5
   ss -lnt | head -20
   ```
3. 系统状态四查（**这四条是面试高频，要能背出各查什么**）：
   ```bash
   date; timedatectl 2>/dev/null || date +%Z   # 系统时间与时区
   sudo hwclock -r 2>/dev/null                  # RTC 硬件时钟
   df -h                                        # 文件系统剩余空间
   free -h                                      # 内存与 swap
   ss -lntp                                     # 监听端口与所属进程
   ip addr                                      # 网卡与 IP
   ```
4. 时间相关的三处配置（第 9 周会再讲 NTP）：
   ```bash
   ls -l /etc/localtime          # 指向哪个时区文件
   cat /etc/timezone 2>/dev/null
   echo $TZ                      # 环境变量优先级最高
   ```
5. **【改坏】**：把 `2>&1` 写成 `2>1`，再执行一次 `ls /etc /nosuch 2>1`，然后用 `ls -l 1` 看看——**它真的创建了一个名叫 `1` 的文件**。记下这个坑。

**知识点**：
- **fd 0/1/2**：stdin/stdout/stderr。`> file` 等价 `1> file`；`2>&1` 的意思是"把 fd2 指向 fd1 **当前**指向的位置"，所以**顺序决定结果**
- **`df` vs `du`**：`df` 看文件系统层面（超级块统计），`du` 逐目录累加。两者不一致的原因通常是"被删除但仍被打开的文件"或"被 `chattr +i` 保留的块"
- **`ss` 替代 `netstat`**：`ss -lntp` = 监听中的 TCP 端口 + 进程；`ss -tan state time-wait` 看连接状态分布（排查 TIME_WAIT 堆积）
- **时间三层**：RTC（硬件，`hwclock`）→ 系统时间（`date`）→ 时区（`/etc/localtime`/`TZ`）。三者任一层错都会导致日志时间错

**面试题**：

**Q1（概念）**：`2>&1` 是什么？为什么 `cmd 2>&1 > file` 和 `cmd > file 2>&1` 结果不同？  
**答案**：`2>&1` 表示"让 fd2 复制 fd1 当前的指向"。重定向是从左到右执行的：`cmd > file 2>&1` 先把 fd1 指向 file，再让 fd2 复制 fd1（也是 file），所以标准和错误都进文件；`cmd 2>&1 > file` 先让 fd2 复制 fd1（此时 fd1 还指向终端），再把 fd1 指向 file，结果**错误仍打到终端**。顺序是考点。

**Q2（概念）**：`df -h` 显示磁盘快满，但 `du -sh` 加起来没那么多，可能是什么原因？怎么查？  
**答案**：最常见是"文件已被删除但进程还打开着"，空间由 inode 引用计数控制，未释放。查：`lsof +L1`（或 `lsof | grep deleted`）找到进程，重启或在 `/proc/<pid>/fd/` 上截断。其他原因：文件系统保留块（ext4 默认 5% 给 root）、`chattr +i` 导致块未回收、NFS 挂载点被遮住（mount 覆盖后原目录数据仍占空间）、快照/日志文件（如 journal）占用。

**Q3（代码）**：写命令：① 查看 80 端口被谁占用；② 列出所有 LISTEN 的 TCP 端口；③ 查看本机所有网卡的 IP。  
**答案**：
```bash
# ①
ss -lntp | grep :80          # 需要 root 才显示进程名
lsof -i:80

# ②
ss -lnt

# ③
ip addr show                 # 或 ip a
hostname -I                  # 只列 IP（简洁）
```
注：`ifconfig` 属于 `net-tools`，新系统默认不装，面试时说 `ip` 更专业。

**Q4（概念）**：客户说"设备上的日志时间不对"，你怎么分层查？  
**答案**：三层：① **系统时间** `date`——是否本身就不对；② **RTC/硬件时钟** `sudo hwclock -r`——断电重启后时间会回到 RTC，若 RTC 电池没电就会回到出厂时间；③ **时区** `ls -l /etc/localtime`、`cat /etc/timezone`、`echo $TZ`——时间对但差 8 小时就是时区问题。修复：RTC 有电但漂移 → 上 NTP（`chrony`/`timedatectl set-ntp true`）；无网络 → 每次启动从一个可信源（如 GPS/服务器下发）同步；时区 → `timedatectl set-timezone Asia/Shanghai`。另外提醒：时间跳变会影响定时器和日志排序，应用里做超时应该用 `CLOCK_MONOTONIC`（第 4 周会讲）。

---

### Day 7 · P0 验收 + 复盘

**学习目标**：用 10 个真实任务证明"命令这一层毕业了"，并留下第一份可复用的排障清单

**具体任务**：

1. 打开一个空文件记分，逐条完成下面 10 个任务（**不许查教程**，忘了就 `man`）：
   1. 找出 `/var` 下最大的 5 个文件
   2. 查 22 端口被哪个进程占用，并把它优雅停掉
   3. 找出一条进程树：从某个进程一路找到它的父进程
   4. 把 `/data/x` 的属主改成当前用户、权限改成只有自己可读写
   5. 写一条 cron：每天 02:30 清空 `/tmp/*.log`
   6. 统计一个日志里出现最多的前 5 个错误码
   7. 批量把 `~/lab/day07/*.c` 改名为 `.cpp`
   8. 看磁盘剩余、内存剩余、当前时间与时区、本机 IP
   9. 造一个"写不进"的故障并用 3 条命令定位
   10. 找出一个"已删除但仍被占用"的文件
2. 把每条任务实际用的命令抄进 `~/lab/day07/cheatsheet.md`（这张表以后天天用）
3. 复盘：写出本周 3 个"我原来以为 X，实际是 Y"，进 [log.md](log.md) §5
4. **【改坏】**：故意让第 2 项失败（把 `ss` 换成 `netstat`，如果没装），记下报错与解决过程

**知识点**：
- 这 10 个任务覆盖了 **文件/权限/进程/网络/时间/定时** 六类，是技术支持岗第一现场的最小集合
- **cron 的 PATH 问题**：cron 环境的 PATH 比登录 shell 短得多，脚本里要用绝对路径或自己设 PATH——这是最常见的"手动能跑、定时不跑"
- 命令记不住不要紧，**能说清"查什么用什么"就够了**；面试考的是路径，不是背参数

**面试题**：

**Q1（概念）**：一个服务起不来，你按什么顺序查？（说出至少 5 步）  
**答案**：① **看进程在不在**：`ps -ef | grep xxx`、`systemctl status xxx`；② **看端口**：`ss -lntp | grep <port>`——端口被占或被防火墙挡；③ **看日志**：`journalctl -u xxx -n 100`、`/var/log/xxx.log`、`dmesg`（内核级）；④ **看权限**：程序/配置/日志目录的属主与模式，是否只读挂载；⑤ **看依赖**：`ldd ./xxx` 缺库、配置文件是否存在、环境变量是否齐全（cron/systemd 下 PATH 不同）；⑥ **看资源**：磁盘是否满（`df -h`）、内存是否耗尽、inode 是否耗尽（`df -i`）。

**Q2（概念）**：为什么 cron 里能跑的命令，手动敲却"手动能跑、定时不跑"？  
**答案**：cron 启动的进程环境极简：PATH 通常只有 `/usr/bin:/bin`，没有 `~/.bashrc`（那是交互式 shell 才读），HOME、LANG 等也可能不同。所以用了 `/usr/local/bin` 里的工具、依赖相对路径、依赖环境变量的脚本都会失败。解决：脚本里写绝对路径、显式 `export PATH=...`、用 `cd $(dirname $0)` 固定工作目录、日志重定向到文件（`>> /tmp/cron.log 2>&1`）便于排查。

**Q3（代码）**：一条命令：找出 `/var/log` 下 30 天内修改过、且大于 10M 的日志文件，删除前先列出来。  
**答案**：
```bash
find /var/log -type f -name "*.log" -mtime -30 -size +10M -print
# 确认无误后删除：
find /var/log -type f -name "*.log" -mtime -30 -size +10M -delete
```
安全写法：先 `-print` 看清单，再执行删除；或 `-print0 | xargs -0 rm -v` 留痕。生产环境更稳的做法是 `logrotate`。

**Q4（概念）**：（复盘题）你这周最大的一个"以为懂了其实没懂"是什么？怎么发现的？  
**答案**：参考答案只给标准：好的回答必须包含三件事——① 具体的技术点（不是"权限"这种大词）；② 触发的具体现象（报错原文/异常输出）；③ 你怎么验证的（哪条命令、哪个实验）。例："我以为目录 400 也能 ls 进去，直到我造了 400 的目录，ls 能列出名字但 cd 报 Permission denied，才明白 r 和 x 是两件事。"——这种回答面试官会信。

---

## 第 2 周 · P1 文件 IO（系统调用层）

### Day 8 · gcc 四阶段与编译错误定位

**学习目标**：搞清"一个 .c 变成可执行文件"经历了什么，能根据报错判断问题出在哪一阶段

**具体任务**：

1. 写一个最小程序，把四个阶段各跑一次并观察中间产物：
   ```bash
   cd ~/lab && mkdir -p day08 && cd day08
   cat > hello.c <<'EOF'
   #include <stdio.h>
   int main(void){ printf("hello\n"); return 0; }
   EOF
   gcc -E hello.c -o hello.i      # 预处理：展开头文件与宏
   gcc -S hello.i -o hello.s      # 编译：生成汇编
   gcc -c hello.s -o hello.o      # 汇编：生成目标文件
   gcc hello.o -o hello           # 链接：生成可执行
   ls -l hello.i hello.s hello.o hello
   ```
2. 看目标文件与可执行文件的差别：
   ```bash
   file hello.o hello
   readelf -h hello.o | head -12
   nm hello.o | head              # 符号表里 main 是 T（已定义）
   ```
3. 制造三类错误，记下报错原文（**这是今天的核心**）：
   ```bash
   # a) 预处理阶段：头文件不存在
   echo '#include <nosuch.h>' > e1.c; gcc -c e1.c
   # b) 编译阶段：语法错
   echo 'int main(void){ retrun 0; }' > e2.c; gcc -c e2.c
   # c) 链接阶段：函数未定义
   echo 'int f(void); int main(void){ return f(); }' > e3.c; gcc e3.c -o e3
   ```
4. 常用编译选项各用一次：
   ```bash
   gcc -Wall -Wextra -O2 -g hello.c -o hello_g   # 全警告+优化+调试信息
   gcc -std=c99 -pedantic hello.c -o hello_c99
   gcc -M hello.c | head                          # 看头文件依赖
   ```
5. **【改坏】**：给 `printf` 少传一个参数（`printf("%d %d\n", 1);`），用 `-Wall` 编一次看警告，**再去掉 `-Wall` 编一次**，比较两次的输出——体会"不报警不等于没错"。

**知识点**：
- **四阶段**：预处理（`-E`，展开 `#include`/`#define`）→ 编译（`-S`，生成 `.s`）→ 汇编（`-c`，生成 `.o`）→ 链接（把 `.o` 和库合成可执行）
- **报错定位**：`No such file or directory`（头文件/路径）多为预处理期；`expected ';'` 是编译期；`undefined reference to 'xxx'` 是**链接期**（说明声明有、实现没找到）
- **`.o` 与可执行**：都是 ELF，但 `.o` 是可重定位文件（符号地址未定），可执行是已定位的；`file` 会告诉你类型
- **`-Wall -Wextra`**：默认不开的警告；**`-O2` 会影响"未定义行为"的表现**（这也是为什么 `volatile` 和严格别名很重要）

**面试题**：

**Q1（概念）**：gcc 编译分哪四个阶段？"undefined reference to `foo`"是在哪个阶段报的？怎么排查？  
**答案**：预处理、编译、汇编、链接。`undefined reference` 是**链接阶段**的错——说明编译器看到了 `foo` 的声明（否则是编译期的隐式声明警告/错误），但链接时没找到它的定义。排查：① 是否忘了把实现所在的 `.o`/`.c` 加进链接命令；② 是否忘了 `-lxxx` 库名或库路径 `-L`；③ C++ 调用 C 库时是否缺 `extern "C"`（名字修饰不匹配）；④ 库里确实没这个符号，用 `nm`/`readelf -s` 查。

**Q2（概念）**：静态链接和动态链接的区别？嵌入式里为什么常选静态？  
**答案**：静态链接把库代码直接拷进可执行文件，产物大但运行时不依赖库；动态链接在运行时由 `ld-linux.so` 加载 `.so`，产物小、多进程共享内存，但依赖目标机上有对应版本的库。嵌入式选静态的常见原因：① 板子 rootfs 缺库或版本不匹配，`ldd` 一看全是 `not found`；② 免去部署库；③ 减少"改了库没同步"的坑。代价是体积（片上 flash 小的时候要掂量）和多个进程不共享。

**Q3（代码）**：写出把一个文件编译为"带调试信息、开全部警告、O2 优化"的可执行文件，并用 `nm` 确认 `main` 符号存在的命令。  
**答案**：
```bash
gcc -Wall -Wextra -O2 -g hello.c -o hello
nm hello | grep -w main        # 显示 T main（T = 已定义的代码段符号）
```
`-g` 生成调试信息（gdb 用），`-O2` 优化（注意优化会让单步调试跳行），`-Wall -Wextra` 打开警告。

**Q4（概念）**：`#include <stdio.h>` 和 `#include "mylib.h"` 的区别？为什么写了头文件还要在链接时加库？  
**答案**：`<...>` 优先在系统头文件目录（`/usr/include`、`-I` 指定）里找，`"..."` 优先在源文件所在目录找。头文件只提供**声明**（函数原型、类型定义、宏），让编译器能做类型检查；真正的**实现**在库或 `.o` 里，链接阶段才去找。所以"声明和定义分离"是 C 的基本结构：漏了链接就是 `undefined reference`。

---

### Day 9 · 文件 IO 基础：open / read / write / close

**学习目标**：第一次用系统调用而不是 stdio 操作文件，并用 `strace` 看见"printf 背后发生了什么"

**具体任务**：

1. 手写一个 `mycat`（不用 stdio），20 行：
   ```c
   // mycat.c
   #include <fcntl.h>
   #include <unistd.h>
   #include <stdio.h>
   int main(int argc, char **argv) {
       char buf[4096];
       int fd = open(argv[1], O_RDONLY);
       if (fd < 0) { perror("open"); return 1; }
       ssize_t n;
       while ((n = read(fd, buf, sizeof buf)) > 0)
           if (write(STDOUT_FILENO, buf, n) != n) { perror("write"); return 1; }
       if (n < 0) { perror("read"); return 1; }
       close(fd);
       return 0;
   }
   ```
2. 编译并对比 `cat` 的行为：
   ```bash
   gcc -Wall mycat.c -o mycat
   ./mycat /etc/os-release
   ```
3. 用 `strace` 看系统调用序列（**重点看 read/write 的返回值**）：
   ```bash
   strace -e trace=openat,read,write,close ./mycat /etc/os-release
   ```
4. 看 stdio 的缓冲真相：`printf` 不会马上 write：
   ```bash
   cat > buf.c <<'EOF'
   #include <stdio.h>
   #include <unistd.h>
   int main(void){ printf("A"); write(1,"B",1); printf("C\n"); return 0; }
   EOF
   gcc buf.c -o buf && ./buf | cat
   ```
5. **【改坏】**：把 `read` 的缓冲区改成 1 字节再跑一次，用 `strace -c` 统计系统调用次数，比较 4096 和 1 的差距（体会系统调用开销）。

**知识点**：
- **文件描述符（fd）**：进程内的小整数索引，指向内核的文件表项。0/1/2 已被占用，新打开的最小可用从 3 开始
- **`read` 返回值**：>0 读到的字节数；**0 表示 EOF**；-1 表示错误（看 `errno`）。**"0 是正常结束，不是错误"** 是新手最常搞错的地方
- **`open` 的 flags**：`O_RDONLY/O_WRONLY/O_RDWR` 三选一，可附加 `O_CREAT|O_TRUNC|O_APPEND|O_EXCL`
- **stdio 缓冲**：终端是行缓冲（遇到 `\n` flush），重定向到文件/管道是**全缓冲**（默认 4KB 或 8KB），所以 `printf` 之后立刻 `write` 会导致顺序错乱——日志程序里必须显式 `fflush`

**面试题**：

**Q1（概念）**：系统调用和库函数的区别？`printf` 最终变成了哪个系统调用？  
**答案**：库函数运行在用户态（如 `printf`、`strcpy`），系统调用是用户态通过 `syscall` 指令陷入内核（如 `write`）。`printf` 先格式化到用户态缓冲区，满足条件（满、遇换行、`fflush`、进程退出）时调用 `write` 落到内核。区别的实践意义：库函数更快（无模式切换），系统调用有固定开销；排障时要分清"程序卡在用户态算"还是"卡在系统调用"（`strace`/`perf` 能区分）。

**Q2（概念）**：`read` 返回 0 和返回 -1 分别意味着什么？写一个循环读取时要注意什么？  
**答案**：返回 0 表示 EOF（对普通文件是读到末尾；对 socket 表示对端关闭了写方向）；返回 -1 表示出错，要查 `errno`——其中 `EINTR`（被信号中断）和 `EAGAIN`（非阻塞无数据）**不是真错误**，应当重试。循环读取的规范写法：`while ((n = read(...)) > 0) { ... }`，循环后再判断 `if (n < 0)` 处理错误；不能把 `n == 0` 当错误。

**Q3（代码）**：用系统调用实现：打开 `/tmp/t.log`（不存在则创建、每次清空），写入 `"hello\n"`，然后关闭。写出完整代码。  
**答案**：
```c
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
int main(void){
    int fd = open("/tmp/t.log", O_WRONLY|O_CREAT|O_TRUNC, 0644);
    if (fd < 0) { perror("open"); return 1; }
    const char *s = "hello\n";
    if (write(fd, s, 6) != 6) { perror("write"); close(fd); return 1; }
    close(fd);
    return 0;
}
```
注意 `open` 的第三个参数 `mode` 只在带 `O_CREAT` 时生效，且会被 umask 修正（0644 & ~022 = 0644）。

**Q4（概念）**：为什么 `printf` 的内容在重定向到文件时会"丢失"或顺序错乱？怎么解决？  
**答案**：因为 stdio 对非终端输出使用全缓冲，数据先攒在用户态 4KB 缓冲区里，只有满、`fflush`、或进程正常退出才写内核。若进程被 `kill -9` 或崩溃，缓冲区里的数据就丢了；若同时混用 `printf` 和 `write`，两者顺序会错乱（write 直接进内核，printf 还在缓冲区）。解决：① 关键日志后 `fflush(stdout)` 或 `setvbuf(stdout, NULL, _IONBF, 0)` 关闭缓冲；② 直接用 `write`/`dprintf`；③ 崩溃前用信号处理里 `fflush`（但信号处理函数里只能调 async-signal-safe 函数，`fflush` 不安全，更稳的是用 `write`）。

---

### Day 10 · 打开方式与原子追加（O_APPEND）

**学习目标**：搞清"多进程同时写一个文件"为什么 `O_APPEND` 是安全的、`lseek+write` 是不安全的

**具体任务**：

1. 三种打开方式对比（用同一个文件）：
   ```bash
   cd ~/lab/day10
   echo -e "line1\nline2" > a.txt
   # 观察 O_TRUNC 的破坏性
   ./w trunc  a.txt     # 内容被清空
   ./w append a.txt     # 追加
   ```
   写一个小工具 `w.c`：参数决定 flags：
   ```c
   #include <fcntl.h>
   #include <unistd.h>
   #include <string.h>
   #include <stdio.h>
   int main(int argc, char **argv){
       int flags = O_WRONLY|O_CREAT;
       if (!strcmp(argv[1],"trunc"))  flags |= O_TRUNC;
       if (!strcmp(argv[1],"append")) flags |= O_APPEND;
       int fd = open(argv[2], flags, 0644);
       if (fd < 0) { perror("open"); return 1; }
       write(fd, "X\n", 2);
       close(fd);
       return 0;
   }
   ```
2. 验证 `O_APPEND` 的原子性（两个进程各写 1000 行，看是否交错损坏）：
   ```bash
   : > race.log
   for i in 1 2; do ( for n in $(seq 200); do printf "P%s-%s\n" "$i" "$n" >> race.log; done ) & done
   wait; sort -c race.log && echo "行完整"; wc -l race.log
   ```
3. 对比 `lseek+write` 的非原子性（概念上理解即可）：seek 到末尾和 write 之间，若另一进程也 seek 并写，就会覆盖
4. 用 `O_EXCL` 做"单实例锁"：
   ```bash
   ./lock            # 第一次成功；第二次失败，说明已有实例
   ```
5. **【改坏】**：把 `O_TRUNC` 用到日志文件上，跑一次看日志被清空——这就是"为什么日志必须用 `O_APPEND`"。

**知识点**：
- **`O_APPEND` 的语义**：每次 `write` 前由**内核**原子地把偏移挪到文件末尾再写。所以多进程各自 `write` 不会互相覆盖
- **`lseek + write` 不是原子的**：中间可能被其他进程插入写入，导致覆盖（经典竞态）
- **`O_TRUNC` 会清空**：用于"重写整个文件"，绝不能用于日志
- **`O_EXCL` 与 `O_CREAT` 连用**：文件已存在则打开失败（`EEXIST`），可做简单的单实例锁

**面试题**：

**Q1（概念）**：`O_APPEND` 为什么能保证多进程写日志不互相覆盖？为什么 `lseek` 到末尾再 `write` 不可靠？  
**答案**：`O_APPEND` 的"定位到末尾 + 写入"是内核在一次 `write` 系统调用内**原子完成**的，不需要用户在用户态先定位。而 `lseek` + `write` 是两次系统调用，两步之间其他进程可能也 seek 到同一位置并写入，后写者覆盖先写者（或在同一偏移上覆盖）。所以日志、审计这类多写者场景必须用 `O_APPEND`。

**Q2（概念）**：`O_TRUNC` 和 `O_APPEND` 能同时用吗？为什么？  
**答案**：技术上可以打开（不冲突），语义上是"先清空、再每次追加到末尾"，一般没有实际用途，属于自相矛盾的组合，应避免。常见的正确组合：日志 = `O_WRONLY|O_CREAT|O_APPEND`；重写配置 = `O_WRONLY|O_CREAT|O_TRUNC`；只读 = `O_RDONLY`。

**Q3（代码）**：写一个"单实例"检查：如果程序已经在运行则不启动第二次。给出用 `O_CREAT|O_EXCL` 实现的思路与关键代码。  
**答案**：
```c
int fd = open("/var/run/myapp.pid", O_WRONLY|O_CREAT|O_EXCL, 0644);
if (fd < 0 && errno == EEXIST) {
    fprintf(stderr, "already running\n"); return 1;
}
dprintf(fd, "%d\n", getpid());
close(fd);          /* 程序退出时 unlink("/var/run/myapp.pid") */
```
注意：`O_EXCL` 在 NFS 上历史上不可靠；更工业化的做法是 `flock()`/`fcntl` 加锁（进程崩溃时锁自动释放，不会留下死锁文件）。这是面试加分点。

**Q4（概念）**：`O_RDONLY` 是 0，`O_WRONLY` 是 1，`O_RDWR` 是 2——为什么不能用 `fd == 0` 判断打开失败？  
**答案**：因为 `open` 失败返回 **-1**，成功返回的是**最小可用 fd**，正常从 3 开始（0/1/2 已被占用）。若进程中 0/1/2 被关闭过，成功的 `open` 也可能返回 0——所以"返回 0 表示失败"是错的。判定必须写 `if (fd < 0)`。同理，`fd == 0` 只能说明它拿到了标准输入的编号。

---

### Day 11 · 原子落盘：write + fsync + rename

**学习目标**：写出一个"拔电也不丢、不损坏"的保存函数——这是你项目里 Flash 掉电问题的 Linux 版答案

**具体任务**：

1. 先看"直接覆写"有多脆：写一个程序持续覆写 `data.bin`，中途用 `kill -9` 打断，再读文件检查是否损坏
2. 实现"临时文件 → fsync → rename"的原子保存：
   ```c
   // atomic_save.c（核心片段）
   int fd = open("data.tmp", O_WRONLY|O_CREAT|O_TRUNC, 0644);
   write(fd, buf, len);
   fsync(fd);              /* 数据落盘 */
   close(fd);
   if (rename("data.tmp", "data.bin") < 0) { perror("rename"); return 1; }
   /* 可选：fsync 父目录，保证目录项也落盘 */
   int dfd = open(".", O_RDONLY|O_DIRECTORY);
   fsync(dfd); close(dfd);
   ```
3. 压力验证：循环"写一版 → 随机 `kill -9`"100 次，每次校验 `data.bin` 的 CRC/魔数是否完整：
   ```bash
   for i in $(seq 100); do ./atomic_save & sleep 0.0$((RANDOM%9)); pkill -9 atomic_save; ./check data.bin || echo "损坏 at $i"; done
   ```
4. 对比实验：把 `fsync` 去掉，重复上面的循环，统计损坏/丢失次数（**这个数字要记进 log**）
5. 理解 `fsync` vs `fdatasync` vs `sync`：
   ```bash
   man 2 fsync | head -30
   ```
6. **【改坏】**：把 `rename` 换成"直接 `open(data.bin,O_TRUNC)` 再写"，重复压力测试，看是否会读到"半个文件"。

**知识点**：
- **为什么 rename 是原子的**：同一文件系统内 `rename` 只改目录项，是内核的原子操作。某一时刻 `data.bin` 要么是旧版本、要么是新版本，不存在"写了一半"的中间态
- **为什么必须 fsync**：`write` 只是把数据放进内核页缓存，掉电就丢。`fsync` 才把数据和元数据刷到存储介质
- **还要 fsync 目录**：`rename` 改的是目录项，若目录项没落盘，掉电后可能"文件内容新、名字还是旧"或文件消失。工业级写法会 `fsync` 父目录
- **`fsync` 贵**：一次可能要毫秒到几十毫秒（eMMC/Flash 更慢）。所以不能每条日志都 fsync，要按"关键数据 vs 普通日志"分级

**面试题**：

**Q1（概念）**：为什么"写临时文件 + fsync + rename"能保证不损坏？掉电发生在 rename 之前和之后，分别是什么状态？  
**答案**：rename 在同一文件系统内是原子操作，只换目录项。掉电在 rename **之前**：`data.bin` 还是旧版本（可能有个残留的 `.tmp`，下次启动可清理），数据完整；掉电在 **之后**：`data.bin` 已是新版本（数据在 rename 前已 fsync 落盘），也完整。中间不存在"写了一半的 data.bin"。**前提**：① 同一文件系统（跨文件系统 rename 会退化成复制，不原子）；② rename 前必须 fsync，否则可能出现"数据没落盘但名字已换"→ 新文件是空/半的。

**Q2（概念）**：`write` 返回成功就代表数据已经存到磁盘了吗？`fsync`、`fdatasync`、`sync` 有什么区别？  
**答案**：不代表。`write` 成功只表示数据进了内核页缓存（page cache），真正落盘由内核异步回写（默认几秒到几十秒）。`fsync(fd)` 刷该文件的数据+元数据；`fdatasync(fd)` 只刷数据（元数据只在影响读取时刷），更快；`sync()` 刷全系统所有脏页（影响所有进程，极少在应用里用）。这就是"掉电丢数据"的本质原因，也是数据库/WAL 必须 fsync 的原因。

**Q3（代码）**：写一个 `atomic_write(path, buf, len)` 函数（伪代码即可），要求掉电安全，并说明为什么还要 fsync 父目录。  
**答案**：
```c
int atomic_write(const char *path, const void *buf, size_t len) {
    char tmp[PATH_MAX]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY|O_CREAT|O_TRUNC, 0644);
    if (fd < 0) return -1;
    if (write(fd, buf, len) != (ssize_t)len) { close(fd); unlink(tmp); return -1; }
    if (fsync(fd) < 0) { close(fd); unlink(tmp); return -1; }
    close(fd);
    if (rename(tmp, path) < 0) { unlink(tmp); return -1; }
    /* 目录项也要落盘 */
    char dir[PATH_MAX]; strcpy(dir, path); char *s = strrchr(dir,'/');
    if (s) *s = 0; else strcpy(dir, ".");
    int dfd = open(dir, O_RDONLY|O_DIRECTORY);
    if (dfd >= 0) { fsync(dfd); close(dfd); }
    return 0;
}
```
为什么要 fsync 目录：文件名到 inode 的映射（目录项）也是文件系统元数据，若不刷，掉电后可能出现"数据在、名字没了"或"名字指向旧 inode"。

**Q4（概念）**：嵌入式设备上频繁 `fsync` 会有什么问题？你项目里怎么权衡？  
**答案**：① **性能**：eMMC/SD 每次 fsync 可能几毫秒到几十毫秒，实时任务会被拖慢（对应你 STM32 项目里"Flash 擦除冻结 MCU"的同类问题）；② **寿命**：Flash 有擦写次数限制（SLC 约 10 万次、MLC/TLC 更低），每次都刷会加速磨损。权衡：关键数据（取件码、配置、计费）必须 sync；普通运行日志可以按时间/条数批量刷（攒 10 条或 1 秒刷一次）；用"原子写 + 版本号"避免频繁擦写同一条记录；日志建议放 tmpfs 或按天轮转。

---

### Day 12 · 目录与元数据（stat / opendir / readdir）

**学习目标**：能自己写 `ls -l`——理解 `ls` 看到的一切都来自 `stat`，而不是"文件名里带的"

**具体任务**：

1. 先用 `stat` 看一个真实文件，逐字段对应：
   ```bash
   stat /etc/passwd
   ls -l /etc/passwd
   ```
2. 写 `mini_ls`：遍历目录 + 打印权限/大小/mtime：
   ```c
   #include <dirent.h>
   #include <sys/stat.h>
   #include <stdio.h>
   #include <time.h>
   int main(int argc, char **argv){
       DIR *d = opendir(argv[1] ? argv[1] : ".");
       if (!d) { perror("opendir"); return 1; }
       struct dirent *e;
       while ((e = readdir(d))) {
           struct stat st;
           char p[4096]; snprintf(p, sizeof p, "%s/%s", argv[1]?argv[1]:".", e->d_name);
           if (stat(p, &st) < 0) continue;
           char t[64]; strftime(t, sizeof t, "%Y-%m-%d %H:%M", localtime(&st.st_mtime));
           printf("%8ld  %s  %s\n", (long)st.st_size, t, e->d_name);
       }
       closedir(d);
       return 0;
   }
   ```
3. 从 `st_mode` 里抠出权限与类型（**核心练习**）：
   ```c
   printf("type: %s\n", S_ISDIR(st.st_mode) ? "dir" :
                        S_ISLNK(st.st_mode) ? "link" : "file");
   printf("perm: %04o\n", st.st_mode & 07777);
   ```
4. 对比 `stat` 与 `lstat`（软链接的区别）：
   ```bash
   ln -s /etc/passwd ~/lab/day12/soft 2>/dev/null
   stat -c '%N %i %F' ~/lab/day12/soft      # 跟随软链接
   stat  -c '%N %i %F' ~/lab/day12/soft     # 默认不跟随（lstat 行为）
   ```
5. **【改坏】**：把 `st_mode` 直接按十进制 `printf("%d")` 打出来，观察数值为什么看不出权限位（提示：权限在低位，类型在高位 4 位）。

**知识点**：
- **`struct stat` 关键字段**：`st_mode`（类型+权限）、`st_ino`（inode 号）、`st_size`、`st_nlink`（硬链接数）、`st_mtime/atime/ctime`
- **`st_mode` 位布局**：高 4 位是文件类型（`S_IFREG/S_IFDIR/S_IFLNK/...`），低 12 位是权限（含 SUID/SGID/sticky）。用 `S_ISDIR()` 等宏判断类型，用 `& 0777` 取权限
- **`stat` vs `lstat`**：`stat` 跟随软链接（看目标），`lstat` 不跟随（看链接本身）。`ls -l` 对软链接用的是 `lstat`
- **`readdir` 返回 `.` 和 `..`**，写 `ls` 类工具要过滤

**面试题**：

**Q1（概念）**：`ls -l` 的输出里，文件权限和文件类型都来自哪个字段？怎么分别取出来？  
**答案**：都来自 `stat->st_mode`。高 4 位是类型：用宏 `S_ISDIR/S_ISREG/S_ISLNK/S_ISCHR/S_ISBLK` 判断；低 12 位是权限，`mode & 0777` 取 rwx 三位组，`mode & 07777` 连 SUID/SGID/sticky 一起取。直接按十进制打印就看不出位模式，应按八进制 `printf("%04o")` 输出。

**Q2（概念）**：`stat` 和 `lstat` 有什么区别？为什么 `ls -l` 显示软链接时看到的是链接本身而不是目标？  
**答案**：`stat()` 会解析路径中的符号链接（跟随到目标），`lstat()` 不跟随（返回链接本身的信息）。`ls -l` 对符号链接使用 `lstat`，所以显示 `lrwxrwxrwx ... link -> target`，其中权限 `rwxrwxrwx` 是软链接本身的（软链接权限恒为 777，实际无意义，因为访问权限由目标决定）。要拿目标信息必须先 `readlink` 或直接用 `stat()`。

**Q3（代码）**：写代码片段：遍历当前目录，只打印"普通文件且大于 1KB"的文件名与大小。  
**答案**：
```c
DIR *d = opendir(".");
struct dirent *e;
while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    struct stat st;
    if (lstat(e->d_name, &st) < 0) continue;
    if (S_ISREG(st.st_mode) && st.st_size > 1024)
        printf("%-32s %8ld\n", e->d_name, (long)st.st_size);
}
closedir(d);
```
要点：过滤 `.`/`..`；用 `lstat` 避免跟随软链接；用 `S_ISREG` 判断普通文件。

**Q4（概念）**：一个文件有三个时间 `atime/ctime/mtime`，分别是什么？`touch` 改哪个？`chmod` 改哪个？  
**答案**：`mtime`（修改时间）——文件**内容**最后修改时间；`ctime`（状态变更时间）——inode **元数据**（权限、属主、链接数）最后变更时间；`atime`（访问时间）——最后被读取时间（现代系统常用 `relatime` 减少写盘）。`touch file` 默认改 `mtime`（和 `atime`）；`chmod`/`chown` 改 `ctime`；读文件改 `atime`。排查"文件被谁改了"时，`ctime` 往往才是真相。

---

### Day 13 · 错误处理：errno 与返回值检查

**学习目标**：养成"每个系统调用都检查返回值"的习惯——这是从"能跑"到"可信"的分水岭

**具体任务**：

1. 把 Day 9 的 `mycat` 改成"每个返回值都检查"的完整版（含 `EINTR` 重试）
2. 主动触发 5 种常见 errno，并打印 `errno` 与 `strerror`：
   ```c
   // errno_demo.c
   #include <errno.h>
   #include <string.h>
   #include <stdio.h>
   #include <fcntl.h>
   #include <unistd.h>
   static void show(const char *what) {
       printf("%-24s errno=%d (%s)\n", what, errno, strerror(errno));
   }
   int main(void){
       errno = 0; open("/no/such/file", O_RDONLY); show("ENOENT");
       errno = 0; open("/etc/passwd", O_WRONLY);  show("EACCES");
       errno = 0; write(-1, "x", 1);              show("EBADF");
       errno = 0; open("/", O_WRONLY);            show("EISDIR");
       errno = 0; kill(999999, 0);                show("ESRCH");
       return 0;
   }
   ```
3. 用一个必然失败的调用，验证"不检查返回值的后果"：
   ```bash
   ./nocheck            # 不检查 open → 直接 write(fd=-1) → 程序行为异常/段错误
   ```
4. 练习 `perror` 与自定义错误包装：
   ```c
   #define CHK(expr) do { if ((expr) < 0) { perror(#expr); return -1; } } while (0)
   ```
5. **【改坏】**：把 `read` 的 `EINTR` 分支删掉，然后用 `kill -TERM` 打断一个正在 `read` 的进程，观察是否提前退出/数据错乱（现代 syscall 通常自动重启，但信号处理里配 `SA_RESTART` 与否行为不同——体会一下）。

**知识点**：
- **`errno` 是线程局部的**（glibc 里是 `__thread int`），所以多线程下每个线程有独立副本，**安全**
- **`errno` 只在调用失败时有效**，成功调用不保证清 0。所以规范：**先把 `errno=0`，调用后判返回值，再看 errno**
- **必须重试的两种**：`EINTR`（被信号打断）、`EAGAIN`（非阻塞暂无数据）。**`EINTR` 不是错误**
- **`perror`/`strerror`**：前者直接打印 `"前缀: 描述"`，后者返回字符串。生产代码里应把 errno 和上下文一起记日志

**面试题**：

**Q1（概念）**：`errno` 为什么在多线程下是安全的？它是什么类型的？  
**答案**：`errno` 在线程库实现里是**线程局部存储**（TLS，glibc 中通过 `__thread int errno` 或 `_Thread_local` 实现），每个线程有独立副本，所以一个线程的失败不会污染另一个线程的判断。但注意：它仍是"最后一次失败的原因"，若你在两次调用之间做了别的失败调用，值会被覆盖，所以应在失败后立即读取。

**Q2（概念）**：为什么 `EINTR` 不该当成错误？正确的处理方式是什么？  
**答案**：`EINTR` 表示系统调用被信号中断，内核让调用返回以便进程处理信号——这是设计行为，不是故障。正确方式：对可重启的调用（`read/write/accept/connect`）在返回 -1 且 `errno==EINTR` 时**重试**；也可用 `sigaction` 设置 `SA_RESTART` 让内核自动重启（但 `read` 在已经读了部分数据时不会重启）。**不能**简单地把 `-1` 一律当致命错误，否则有信号（如 `SIGCHLD`）时程序会莫名失败。

**Q3（代码）**：写出"完整检查返回值 + EINTR 重试"的 read 循环。  
**答案**：
```c
ssize_t n;
do { n = read(fd, buf, sizeof buf); } while (n < 0 && errno == EINTR);
if (n < 0) { perror("read"); return -1; }
if (n == 0) { /* EOF */ }
```
要点：循环条件只吸收 `EINTR`；循环后统一处理真错误和 EOF；不要用 `while (n != sizeof buf)`（read 可能短读）。

**Q4（概念）**：为什么说"能跑的程序"和"可信的程序"差在错误处理上？举一个嵌入式场景。  
**答案**：真实设备上错误是常态：磁盘满、Flash 写超时、串口被拔、网络断开、被信号打断。"能跑"的程序只在 happy path 正确；"可信"的程序在每一步都考虑失败，并给出**可观测**的后果（返回值、日志、状态机迁移）。场景对比：`write(fd,...)` 不检查返回值时，Flash 写满只会静默丢数据，设备看起来正常但数据已丢；检查后可以上报错误码、置降级标志、亮故障灯，用户和运维都能看到。

---

### Day 14 · P1 验收（一）：能掉电不丢的日志器

**学习目标**：把本周学的 open/read/write/fsync/错误处理拼成一个真正可用的东西，并用破坏性测试证明它可靠

**具体任务**：

1. 实现 `logsvc`（约 80 行）：追加写日志，每行带时间戳与 PID：
   ```c
   /* 关键点：O_APPEND 保证多进程不覆盖；write 一次写完整行，避免交错 */
   int fd = open("app.log", O_WRONLY|O_CREAT|O_APPEND, 0644);
   char line[256];
   int n = snprintf(line, sizeof line, "%s pid=%d msg=%s\n", now(), getpid(), msg);
   if (write(fd, line, n) != n) { /* 错误处理 */ }
   ```
2. 关键数据（如配置/计数）用"原子落盘 + fsync"（复用 Day 11 的函数），每次更新后校验
3. 跑 1000 条写入，再用 `kill -9` 打断，检查：
   ```bash
   ./logsvc 1000 & sleep 0.3; pkill -9 logsvc
   wc -l app.log; tail -1 app.log        # 行是否完整（不能有半行）
   ```
4. 破坏性测试三连，把结果记进 log：
   - 去掉 `O_APPEND` 改成 `lseek+write`，看多进程是否覆盖
   - 去掉 `fsync`，反复 `kill -9`，统计丢数据次数
   - 把一次 `write` 拆成两次（时间戳写一次、正文写一次），看是否出现半行交错
5. **【改坏】**：让磁盘满（`dd` 灌满一个 tmpfs 挂载点），观察 `write` 返回什么、你的程序怎么反应：
   ```bash
   sudo mkdir -p /mnt/tiny && sudo mount -t tmpfs -o size=1M tmpfs /mnt/tiny
   dd if=/dev/zero of=/mnt/tiny/fill bs=1K count=1024 2>/dev/null
   ./logsvc 100         # 看 ENOSPC 的处理
   ```

**知识点**：
- **"一次 write 写完整行"是日志的基本功**：即使有 `O_APPEND`，若一行分两次写，其他进程可能插在中间（`O_APPEND` 只保证每次 write 原子，不保证跨 write 的连续性）
- **`ENOSPC`**（磁盘满）、`EIO`（硬件错误）、`EROFS`（只读）是嵌入式最常见的写失败三种，必须有明确处理
- **验收标准不是"跑通了"，而是"被破坏后仍符合预期"**

**面试题**：

**Q1（概念）**：多进程写同一个日志文件，怎么保证每行完整、不交错？  
**答案**：① 用 `O_APPEND` 打开（内核原子定位到末尾）；② **把一整行拼好，用一次 `write` 写出**——这样"定位+写入"在一次系统调用内原子完成，其他进程的写入只能发生在行与行之间。若分两次 `write`（如先写时间戳再写正文），中间可能被插入其他进程的内容，出现半行交错。更严格的做法是加文件锁（`flock`）或用 syslog/journald 这类专门日志服务。

**Q2（概念）**：`kill -9` 之后日志最后一行可能不完整，为什么？程序里怎么避免？  
**答案**：`kill -9` 不可捕获，进程在任意指令处终止。若数据还在用户态缓冲区（stdio 全缓冲），会整块丢失；若正在 `write` 中间（一次 write 未完成），可能留下半行。避免：① 用 `write` 一次写完整行（不要用 `printf`，或写后 `fflush`）；② 关键日志后 `fsync`（牺牲性能换可靠）；③ 接收 `SIGTERM` 做优雅退出；④ 读日志的一方要能容忍最后一行不完整（按行解析时丢弃不完整的尾行）。

**Q3（概念）**：磁盘满时 `write` 会怎样？你的程序应该怎么处理？  
**答案**：`write` 返回 -1，`errno=ENOSPC`（写元数据时也可能先成功一部分——这就是"短写"）。程序应：① 检查每次 write 的返回值（不能只看 >0）；② 对 `ENOSPC` 做降级（丢弃非关键日志、告警、停止接收新数据）；③ 日志轮转（`logrotate`）与配额；④ 监控 `df` 并提前告警。嵌入式上还要考虑：写满后文件系统可能变只读（ext4 的 `errors=remount-ro`）。

**Q4（概念）**：这一周你写了 4 个程序（mycat/logsvc/atomic_write/mini_ls），如果面试官问"你写过什么 Linux 代码"，你怎么讲？  
**答案**：讲**问题和取舍**，不是讲功能。示例："我写过一个小日志服务。核心不是写文件，是两件事：一是多进程用 O_APPEND + 一次写完整行保证不交错；二是关键数据用临时文件+fsync+rename 保证掉电不损坏。我还专门做了破坏测试——去掉 O_APPEND 看到覆盖、去掉 fsync 统计丢数据次数、灌满 tmpfs 看 ENOSPC 的处理。这些测试让我明白一个事：可靠不是写出来的，是测出来的。"（这个回答有细节、有取舍、有验证，任何追问都接得住。）

---

## 下一步（Day 15–84）

后续按同样密度续写，每周一档：

| 周 | Day | 主题 | 关键验收 |
|---|---|---|---|
| 3 | 15–21 | 进程与信号（fork/wait/exec/信号/daemon） | daemon 服务 + SIGHUP 重载 |
| 4 | 22–28 | 线程与并发（pthread/mutex/cond/优先级反转） | 拔电 20 次数据不坏 |
| 5 | 29–35 | 网络（socket/定帧/epoll/重连） | 1000 连接压测 |
| 6 | 36–42 | IPC + C-Locker 起步 | 状态机骨架跑通 |
| 7 | 43–49 | 构建与交叉编译 | GEC6818 上跑通 + QEMU 起 shell |
| 8 | 50–56 | rootfs 与设备树 | 改 dts 让驱动 probe |
| 9 | 57–63 | 启动链与服务 | dmesg 证明 probe |
| 10 | 64–70 | 驱动模型 | platform 驱动 probe |
| 11 | 71–77 | 驱动实战 | `/dev/locker` 四路可控 |
| 12 | 78–84 | 收口与稳定性 | 24h 压测 + 简历版本 C |

> 每天的任务与面试题骨架已在 [20-84天逐日任务与面试题](20-84天逐日任务与面试题.md) 里；
> 本文件负责把它们展开成"学习目标 / 具体任务 / 知识点 / 答案"四段式。

---

*v1.0 · 2026-11-11 · 覆盖 Day 1–14。第 1 周跑完后按你的实际耗时的 1.2 倍校正每日任务量。*
