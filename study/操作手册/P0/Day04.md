# Day 4 · 权限与属主

> 阶段 **P0** · 由 `P0-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：权限系统只回答三个问题——**谁能访问**（属主/组/其他）、**能做什么**（rwx）、**作用在什么对象上**（文件 vs 目录）。内核在每次 `open`/`exec` 时都做这套检查。
关键是"**同一个位在文件和目录上含义不同**"：文件上的 `w` 是"改内容"，目录上的 `w` 是"增删条目"——因为改一个文件的内容，并不会改变目录那张"名字→inode"的表。
再往上一层，权限只是**四层里的一层**：文件权限 → 目录权限 → 属主/组是否匹配 → 是否只读挂载。

**学习目标**：看到 `Permission denied` 知道查哪**四层**

**具体任务**：

1. **默认权限由 umask 决定**
   ```bash
   mkdir -p ~/lab/day04 && cd ~/lab/day04
   umask
   touch f.txt; mkdir d
   ls -ld f.txt d
   ```
   命令说明：
   - `umask`：打印**权限掩码**（新建对象要"扣掉"哪些位）
   - `touch`：创建空文件；`mkdir`：创建目录
   - `ls -ld`：`-d` = **列出目录本身**（看目录权限必须加，否则列的是里面的文件）

2. **数字法与符号法**
   ```bash
   chmod 600 f.txt; ls -l f.txt
   chmod 755 d;     ls -ld d
   chmod u=rwx,g=rx,o=r f.txt; ls -l f.txt
   ```
   命令说明：
   - `chmod 数字`：三位八进制 = 属主/组/其他，`r=4 w=2 x=1` 相加
   - `u`=属主、`g`=组、`o`=其他、`a`=全部；`+` 加、`-` 去、`=` **直接设定**
   - 预期：600→`rw-------`；755→`rwxr-xr-x`；`u=rwx,g=rx,o=r` → 754

3. **造三种"写不进"**
   ```bash
   mkdir -p data && echo "log line" > data/app.log
   chmod 555 data
   echo "x" > data/app.log
   touch data/new.txt
   rm data/app.log
   chmod 755 data
   chmod 444 data/app.log; echo "x" > data/app.log; chmod 644 data/app.log
   sudo chown root data/app.log; echo "x" > data/app.log; sudo chown gec:gec data/app.log
   ```
   命令说明：
   - `chmod 555 data`：目录变 `r-xr-xr-x`——**能进能列，不能创建/删除条目**
   - `echo > 已有文件`：**仍然成功**（目录 `w` 不管文件内容）
   - `touch 新文件` / `rm 文件`：**失败**（要改目录项）
   - `chmod 444 文件`：文件只读 → 写内容失败
   - `chown root 文件`：属主变成 root，且无 other 写位 → 写失败

4. **四层定位法**
   ```bash
   ls -ld data data/app.log
   id
   namei -l ~/lab/day04/data/app.log
   findmnt -T ~/lab/day04
   ```
   命令说明：
   - `ls -ld`：看文件与目录的**权限位和属主属组**
   - `id`：你是谁、uid、**在哪些组**（组权限是否生效）
   - `namei -l 路径`：**逐级**列出路径上每个目录的权限，定位卡在哪一级
   - `findmnt -T 路径`：这个路径挂在哪个挂载点、是 `rw` 还是 `ro`

5. **特殊权限位**
   ```bash
   ls -l /usr/bin/passwd
   ls -ld /tmp
   find / -xdev -perm -4000 -type f 2>/dev/null | head
   ```
   命令说明：
   - `/usr/bin/passwd` 的 `rws` 里的 `s` = **SUID**（数字 4）：执行时以**文件属主**身份运行
   - `/tmp` 末尾 `t` = **sticky**（数字 1）：目录内只有属主能删自己的文件
   - `find -perm -4000`：`-` 表示"**至少包含这些位**"（不是减号）；`-xdev` 只扫本文件系统
   - `2>/dev/null`：丢掉"权限不足"的报错

6. **【改坏】目录 r/w/x 各管什么**
   ```bash
   mkdir -p probe && echo a > probe/f
   chmod 400 probe; ls probe; cd probe; cat probe/f
   chmod 100 probe; ls probe; cd probe && cat f
   chmod 000 probe; ls probe; cd probe
   chmod 700 probe
   ```
   命令说明：
   - `400`（有 r 无 x）：能列名字，**进不去、读不了里面的文件**
   - `100`（只有 x）：列不出名字，但**能进、知道文件名就能读**
   - `000`：全都不行

7. **盲敲**：不看文档，重做第 3 条三个故障 + 第 4 条四条定位

**知识点**：
- **新建权限 = 基准 & ~umask**（文件 666、目录 777），**位与非不是减法**
- **目录 r/w/x**：`r` 列名字、`x` 进入并解析 inode、`w` 创建/删除/改名条目
- **`-perm -4000` 的 `-`**：至少包含；4000=SUID、2000=SGID、1000=sticky
- **四层排查**：文件权限 → 目录权限 → 属主/组 → 只读挂载（只读时 `chmod` 无效）

**面试题**：

**Q1（概念）**：目录的 `x` 权限是什么意思？为什么目录通常 755？
**答案**：`x` = 可以**进入目录并解析其中文件的 inode**（能 `cd`、能访问里面的文件）；`r` 是能列出内容。目录 644（有 r 无 x）时 `ls` 能看到名字但 `cd` 和访问文件失败。755 = 属主可读写进入、其他人可进入可列。

**Q2（概念）**：为什么新建文件是 644 而不是 777？
**答案**：基准 666（目录 777），实际 = `基准 & ~umask`。默认 umask 022 → 644/755；桌面版常见 002 → 664/775。正确说法是"取决于 umask"，不是背 644。

**Q3（代码）**：`echo hi > /data/app.log` 报 `Permission denied`，排查序列？
**答案**：
```bash
ls -ld /data/app.log   # 文件权限/属主
ls -ld /data           # 目录是否有 w
id                     # 是否在属组
namei -l /data/app.log # 逐级定位
findmnt -T /data       # 是否只读挂载
lsattr /data/app.log   # 是否 chattr +i
```

**Q4（概念）**：`/usr/bin/passwd` 里的 `s` 是什么？风险？
**答案**：SUID（数字 4），执行时以文件属主（root）身份运行，所以普通用户也能改 `/etc/shadow`。风险是 SUID 程序若有漏洞等于提权通道，排查时用 `find / -perm -4000 -type f`。

**学完你应该理解**：
1. 权限是"**三元组 × 三对象**"：三种身份 × 文件/目录两种对象，含义不同
2. umask 是**位运算**（`基准 & ~umask`），不是减法
3. 目录的 `r`/`w`/`x` 分别管"列名字/增删条目/进入并解析 inode"
4. SUID 为什么天然是**提权面**（执行时以属主身份运行）
5. 排查权限问题的**四层顺序**，以及为什么"只读挂载"那一层最容易被忽略

---

