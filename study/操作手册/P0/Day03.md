# Day 3 · 查看与搜索

> 阶段 **P0** · 由 `P0-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：排障时真正要做的事，是"**在大量文本里按模式筛行**"。整个工具链就是按这个流程拼出来的：
**筛选**（`grep` 按内容 / `find` 按属性）→ **提取字段**（`cut`/`awk`/`grep -o`）→ **排序聚合**（`sort`/`uniq`）→ **取前 N**（`head`）。
`grep` 和 `find` 是**正交的两类**：前者筛"行"，后者筛"文件"——一个看内容，一个看属性，别混。

**学习目标**：从几千行日志里用一条命令捞出你要的几行

**具体任务**：

1. **造一份假日志**
   ```bash
   mkdir -p ~/lab/day03 && cd ~/lab/day03
   for i in $(seq 1 200); do
     echo "2026-11-12 10:0$((i % 9)):00 INFO ip=10.0.0.$((i % 7)) uid=$((i % 5)) msg=ok"
   done > access.log
   wc -l access.log
   ```
   命令说明：
   - `for i in $(seq 1 200); do ... done`：循环 200 次，`i` 取 1…200
   - `$(seq 1 200)`：**命令替换**，用 `seq` 生成的数字序列作为循环列表
   - `$((i % 9))`：**算术展开**，`%` 取余（让时间在 0–8 循环）
   - `done > access.log`：**重定向加在 done 上** = 整个循环的输出都进文件
   - `wc -l`：统计行数（word count 的 `-l`）

2. **查看内容的四个工具**
   ```bash
   head -3 access.log
   tail -2 access.log
   less access.log
   wc -l access.log
   ```
   命令说明：
   - `head -3`：前 3 行（默认 10）
   - `tail -2`：最后 2 行；`tail -f` 可实时跟日志
   - `less`：分页阅读（空格翻页、`q` 退出、`/` 搜索）——**看大文件用它，别用 cat**
   - `wc -l`：行数

3. **grep 五个参数**
   ```bash
   grep -c "INFO" access.log
   grep -n "uid=3" access.log
   grep -i "info" access.log
   grep -v "msg=ok" access.log
   grep -o "ip=[0-9.]*" access.log | head -3
   ```
   命令说明：
   - `grep 模式 文件`：打印包含该模式的行
   - `-c`：只输出**匹配行数**
   - `-n`：显示**行号**
   - `-i`：忽略大小写
   - `-v`：**反选**（打印不匹配的行）
   - `-o`：只输出**匹配到的那一段**，不输出整行

4. **管道五段式：统计 Top 5 IP**
   ```bash
   grep -o "ip=[0-9.]*" access.log | cut -d= -f2 | sort | uniq -c | sort -rn | head -5
   ```
   命令说明：
   - `|`：管道，左边 **stdout** 接到右边 **stdin**
   - `cut -d= -f2`：以 `=` 为分隔符取第 2 段（去掉 `ip=`）
   - `sort`：排序（让相同 IP 相邻）
   - `uniq -c`：**合并相邻重复行并计数**
   - `sort -rn`：`-r` 反序、`-n` 按数字
   - `head -5`：前 5 行

5. **find 三种条件**
   ```bash
   find ~/lab/day03 -name "*.log"
   find ~/lab/day03 -type f -mmin -30
   find ~/lab/day03 -maxdepth 1 -name "*.log"
   ```
   命令说明：
   - `find 目录 条件`：递归遍历并按条件筛
   - `-name "*.log"`：按文件名匹配（**引号必须有**，否则 shell 先展开 `*`）
   - `-type f`：只要普通文件（`d` 目录、`l` 软链接）
   - `-mmin -30`：30 分钟内改过（`-mtime` 按天）
   - `-maxdepth 1`：只在本层找

6. **【改坏】xargs 空格坑 + 正则坑**
   ```bash
   touch "a b.log"
   find ~/lab/day03 -name "*.log" | xargs ls -l
   find ~/lab/day03 -name "*.log" -print0 | xargs -0 ls -l
   grep "uid=(2|4)" access.log; echo "exit=$?"
   grep -E "uid=(2|4)" access.log | wc -l
   ```
   命令说明：
   - `touch`：创建空文件（已存在则只更新时间戳）
   - `xargs`：把 stdin 的文本转成**命令行参数**；默认按空白切分 → 文件名带空格会被拆开
   - `-print0`：find 用 `\0` 分隔输出；`xargs -0` 按 `\0` 切分 → 解决空格问题
   - `grep` 默认 BRE，`|` `()` 是普通字符 → 匹配 0 行、退出码 1
   - `grep -E`：ERE，`|` 和 `()` 直接生效

7. **盲敲**：不看文档，从零写出第 4 条的五段式

**知识点**：
- **`uniq` 只合并相邻行**，所以统计频次必须先 `sort`
- **BRE / ERE / 固定串**：`grep`（BRE，需转义）/ `grep -E`（ERE）/ `grep -F`（不解析正则，最快）
- **`-print0` + `xargs -0`** 是处理"文件名可能含空格"的标准写法
- **`-mtime` 按天（24h 粒度）、`-mmin` 按分钟**；`-mtime 0` 也是 24 小时内

**面试题**：

**Q1（概念）**：`uniq` 为什么必须先 `sort`？
**答案**：`uniq` 只比较"当前行"和"上一行"，只合并**相邻**重复行，不维护全局哈希表。所以必须先用 `sort` 把相同内容排到一起，否则同一 IP 分散在各处会被统计成多个 1。

**Q2（概念）**：`-exec {} \;`、`-exec {} +`、`| xargs` 的区别？
**答案**：`{} \;` 每个文件调用一次（慢、安全）；`{} +` 批量合并参数（快、安全）；`xargs` 也批量，但默认按空白切分，文件名含空格会出错，必须 `-print0 | xargs -0`。另外 `-exec` 不能接管道，`xargs` 可以。

**Q3（概念）**：`grep` / `-E` / `-F` 的区别？什么时候必须 `-E`？
**答案**：`grep` 用 BRE（`+ ? | ( )` 需转义）；`-E` 用 ERE（直接可用）；`-F` 按固定字符串匹配、不解析正则，最快。要写 `(a|b)+` 这类组合必须 `-E`。

**Q4（代码）**：写出统计日志 Top 5 IP 的完整管道。
**答案**：
```bash
grep -o "ip=[0-9.]*" access.log | cut -d= -f2 | sort | uniq -c | sort -rn | head -5
```
`grep -o` 取片段 → `cut` 去前缀 → `sort` 让相同项相邻 → `uniq -c` 计数 → `sort -rn` 倒序 → `head -5` 取前五。

**学完你应该理解**：
1. 为什么统计频次必须先 `sort`——`uniq` 只看相邻行
2. `grep`（内容）与 `find`（属性）的分工，以及什么时候两者要配合用
3. `xargs` 为什么会因文件名里的空格出错，`-print0`/`-0` 到底解决了什么
4. BRE 与 ERE 的差别——为什么 `grep "uid=(2|4)"` 匹配不到

---

