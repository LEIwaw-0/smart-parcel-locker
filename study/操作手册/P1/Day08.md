# Day 8 · gcc 四阶段与编译错误定位

> 阶段 **P1** · 由 `P1-每日操作.md` 拆分（2026-11-24）· 索引见 [00-说明.md](00-说明.md)

**原理**：
源码变成程序要经过**四级**，每一级解决一个独立问题——这就是为什么要分级：

| 级 | 解决什么问题 | 产物 | 出错特征 |
|---|---|---|---|
| 预处理 | **文本层**：展开 `#include`、替换宏、处理 `#if` | `.i`（还是 C） | `fatal error: xxx.h: No such file` |
| 编译 | **语言层**：语法/语义检查，生成汇编 | `.s` | `error: 'x' undeclared` / `expected ';'` |
| 汇编 | **机器层**：把汇编编码成机器码 | `.o`（可重定位） | 极少报错（一般是汇编器语法） |
| 链接 | **符号层**：把所有 `.o` 和库里的符号接上，分配地址 | 可执行 | `undefined reference to 'x'` |

**关键推论**：报错发生在哪一级，就能立刻判断"是谁的问题"。
- `undefined reference` = **前面都过了，只是某个符号找不到定义** → 查链接命令、库、`extern "C"`
- `undeclared` = 语言层没过 → 拼写/声明/头文件
- `.o` 与可执行都是 ELF，但 `.o` 是 **REL（可重定位，地址未定）**，可执行是 **EXEC/DYN（已定位）**；`nm` 里 `U` 表示"未定义符号"，链接器的全部工作就是消灭所有 `U`。

**学习目标**：能说清四个阶段各自的产物与报错特征，并独立制造、识别三类编译/链接错误

**具体任务**：

1. **把一条命令拆成四步，看中间产物**
   ```bash
   mkdir -p ~/lab/day08 && cd ~/lab/day08
   cat > hello.c <<'EOF'
   #include <stdio.h>
   int main(void){ printf("hello\n"); return 0; }
   EOF

   gcc -E hello.c -o hello.i
   gcc -S hello.i -o hello.s
   gcc -c hello.s -o hello.o
   gcc    hello.o -o hello
   ls -l hello.c hello.i hello.s hello.o hello
   ```
   命令说明：
   - `gcc -E`：只做**预处理**，输出仍是 C 代码（但很长）
   - `gcc -S`：**编译**，输出汇编 `.s`
   - `gcc -c`：**汇编**，输出目标文件 `.o`
   - `gcc hello.o -o hello`：**链接**，合成可执行文件
   - `ls -l`：看五个文件的大小关系（`-l` 长格式）

   **你应该看到**：`hello.c` ~70B → `hello.i` **~17KB**（`stdio.h` 全文被贴进来了）→ `hello.s` ~700B → `hello.o` ~1.5KB → `hello` ~16KB。

2. **看 `.o` 和可执行文件的差别**
   ```bash
   file hello.o hello
   readelf -h hello.o | grep -E "Type|Entry"
   readelf -h hello | grep -E "Type|Entry"
   nm hello.o | head -20
   ```
   命令说明：
   - `file`：读 ELF 头判断文件类型
   - `readelf -h`：看 ELF 头，重点是 `Type`（REL / DYN / EXEC）
   - `nm`：列**符号表**——`T` 已定义代码、`U` 未定义、`D/B` 数据段

   **你应该看到**：
   ```
   hello.o: ELF 64-bit LSB relocatable      ← 可重定位
   hello:   ELF 64-bit LSB pie executable   ← PIE 可执行
   Type: REL (Relocatable file)             ← hello.o
   Type: DYN (Shared object file)           ← hello（Ubuntu 默认 PIE）
   nm：T main   /   U puts
   ```

   > ⚠️ **`U puts` 而不是 `U printf`（2026-11-17 实测）**：
   > gcc 会把 `printf("纯字符串\n")` **优化成 `puts()`**（少一次格式解析），`-O0` 也会发生（builtin 折叠）。
   > 所以 `nm | grep printf` 可能什么都找不到——**查符号要 `grep -iE "printf|puts"`**，别假设符号名不会被改。
   >
   > **对照三种链接方式的 `U`**：
   > | 文件 | `puts` 的形态 | 谁来解决 |
   > |---|---|---|
   > | `hello.o` | `U puts` | 静态链接器 |
   > | `hello`（动态） | `U puts@@GLIBC_2.2.5`（`@@` = 默认版本） | **动态链接器（运行时）** |
   > | `hello_static`（`gcc -static`） | **`W puts`**（weak）或 `T _IO_puts` | 已解决（库代码被拷进来） |
   >
   > 一句话：**动态链接没有"解决" `U`，只是推迟到运行时；静态链接才把它变成已定义符号。**
   > **体积参考（实测）**：`hello` 16,696 字节 → `hello_static` **871,896 字节（52 倍）**。
   >
   > ⚠️ **两个反直觉点（2026-11-17 实测）**：
   > 1. 静态链接里 `puts` **不一定是 `T`**——glibc 中它是 `_IO_puts` 的 **weak alias**，
   >    `nm` 常显示 `W puts`。所以 grep 要写宽：`nm hello_static | grep -w puts`。
   > 2. `-no-pie` 后 `_GLOBAL_OFFSET_TABLE_` **不会消失**，而是从 `U`（外部引用）
   >    变成 `d`（局部数据段、有地址）。`-no-pie` 不是"去掉 GOT"，而是"把 GOT 变成本地数据"。

   > ⚠️ **反直觉点（2026-11-16 实测）**：`file hello` 会显示 **`shared object`** 而不是 `executable`，
   > 因为 Ubuntu 默认编译成 **PIE**，其 ELF 类型是 `DYN`（和 `.so` 同类型）。
   > **怎么区分"库"和"可执行"**：看 `readelf -h` 的 **`Entry point`**——有非 0 入口地址的就是可执行；
   > 或 `readelf -l | grep interpreter` 看动态链接器路径。
   > 想要传统可执行：`gcc -no-pie hello.c -o hello_exec`，`Type` 变成 `EXEC`。

   > 💡 **顺带记住 `interpreter` 那一行**：`/lib64/ld-linux-x86-64.so.2` 是**动态链接器**。
   > 第 7 周交叉编译时它变成 `/lib/ld-linux-armhf.so.3`——**板子上缺这个文件，运行时会报
   > `No such file or directory`（文件明明在）**。今天认识它，P3 就不慌。

3. **制造三类错误，记住报错原文**
   ```bash
   echo '#include <nosuch.h>' > e1.c
   gcc -c e1.c

   echo 'int main(void){ retrun 0; }' > e2.c
   gcc -c e2.c

   printf 'int f(void);\nint main(void){ return f(); }\n' > e3.c
   gcc e3.c -o e3
   ```
   命令说明：
   - `echo ... > 文件`：把一行内容写进文件（`>` 覆盖）
   - `printf ... > 文件`：`printf` 支持 `\n` 转义（`echo` 在不同 shell 下不一定）
   - 三条分别是：**头文件不存在 / 语法拼写错 / 声明有实现无**

   **你应该看到**：
   | 阶段 | 报错关键行 |
   |---|---|
   | 预处理 | `fatal error: nosuch.h: No such file or directory` |
   | 编译 | `error: 'retrun' undeclared` + `warning: implicit declaration` |
   | 链接 | `undefined reference to 'f'` + `collect2: error: ld returned 1 exit status` |

4. **常用选项各用一次**
   ```bash
   gcc -Wall -Wextra -O2 -g hello.c -o hello_full
   gcc -std=gnu99 hello.c -o hello99
   gcc -M hello.c | head -5
   objdump -d hello | head -20
   strip hello -o hello_stripped; ls -l hello hello_stripped
   ```
   命令说明：
   - `-Wall`：开常见警告；`-Wextra`：更多警告（如未使用参数）
   - `-O2`：优化级别 2（`-O0` 不优化、`-Os` 体积优先）
   - `-g`：生成调试信息（`gdb` 需要）
   - `-std=gnu99`：语言标准（板厂 gcc 5.4.0 支持 gnu99/gnu11）
   - `-M`：打印**头文件依赖**（Makefile 自动依赖的原理）
   - `objdump -d`：反汇编，看生成的实际指令
   - `strip`：去掉符号表和调试信息（**体积能小一半**）

   **你应该看到**：`hello_stripped` 明显更小；`nm hello_stripped` 显示 `no symbols`。

5. **【改坏】`-Wall` 到底加了什么警告（2026-11-17 实测修正）**
   ```bash
   cat > bad2.c <<'EOF'
   #include <stdio.h>
   int main(void){
       int unused;                 /* 定义但没用 */
       printf("%d %d\n", 1);       /* 少传一个参数 */
       return 0;
   }
   EOF

   gcc        bad2.c -o bad2_a; echo "无 -Wall exit=$?"
   gcc -Wall  bad2.c -o bad2_b; echo "有 -Wall exit=$?"
   ./bad2_a; ./bad2_b
   ```

   命令说明：
   - `-Wformat`（格式化参数检查）**gcc 默认就开**，不需要 `-Wall`
   - `-Wall` 增加的是另一批：未使用变量（`-Wunused`）、未初始化、缺 `return`、括号歧义等
   - **`warning` 不会阻止生成产物**，退出码仍是 0；只有 `error` 才中断

   **你应该看到**：

   | | 未用变量 | 格式化参数缺失 | 退出码 | 产物 |
   |---|---|---|---|---|
   | 无 `-Wall` | **不报** | **报**（默认开 `-Wformat`） | 0 | 生成 |
   | `-Wall` | **报** | 报 | 0 | 生成 |

   > ⚠️ **原版这里写错了**：原来说"不加 `-Wall` 就静默通过"，**实测是错的**——format 警告默认就有。
   > 这就是"文档会漂移、实测才是真相"的又一例（第一例是目录 `w`）。

6. **【改坏】"不报警 ≠ 没错"的正确例子：数组越界**
   ```bash
   cat > oob.c <<'EOF'
   #include <stdio.h>
   int main(void){
       int a[4] = {0};
       a[10] = 1;              /* 越界写 */
       printf("%d\n", a[10]);
       return 0;
   }
   EOF
   gcc -Wall -Wextra oob.c -o oob && ./oob; echo "exit=$?"
   ```
   命令说明：
   - 加了 `-Wall -Wextra` 也**一声不吭**（越界在编译期不可判定）
   - 运行时可能静默跑完（栈上的越界写"碰巧"没踩坏别的变量），也可能崩

   **结论**：编译器只能抓它能定义的问题；**越界、泄漏、竞态要换工具**（ASan / Valgrind / 静态分析）。

7. **【改坏】观察 PIE 与 `-no-pie`**
   ```bash
   gcc hello.c -o hello_pie
   gcc -no-pie hello.c -o hello_exec
   readelf -h hello_pie  | grep Type
   readelf -h hello_exec | grep Type
   ```
   命令说明：
   - 默认编译会开 **PIE**（位置无关可执行），`Type` 显示 `DYN`
   - `-no-pie` 得到传统 `EXEC`
   - 两者都能运行，但加载方式与地址布局不同（PIE 有 ASLR 加持）

8. **盲敲**（五步法第 ④ 步）
   删掉整个 `~/lab/day08`，**不看文档**重做：
   - 四阶段各一次
   - 用 `file` + `nm` 说出 `.o` 与可执行的差别
   - 制造一次 `undefined reference`

**知识点**：
- **四阶段**：预处理（`-E`）→ 编译（`-S`）→ 汇编（`-c`）→ 链接
- **`.o` 是 REL（可重定位）**，可执行是 EXEC/DYN；`nm` 里 `U` = 未定义符号
- **报错分级**：`fatal error`（预处理）→ `undeclared`（编译）→ `undefined reference`（链接）
- **`-Wall -Wextra` 必开**；`-O2` 会影响单步调试与未定义行为的表现；`strip` 能大幅减体积

**面试题**：

**Q1（概念）**：gcc 编译分哪四个阶段？`undefined reference to 'foo'` 在哪阶段报？怎么排查？
**答案**：预处理、编译、汇编、链接。`undefined reference` 是**链接阶段**——编译器看到了声明，但链接时找不到定义。排查：① 是否忘了把实现所在的 `.o`/`.c` 加入链接；② 是否忘了 `-l库名`/`-L路径`；③ C++ 调 C 库是否缺 `extern "C"`（名字修饰不匹配）；④ 库里确实没有该符号（`nm`/`readelf -s` 查）。

**Q2（概念）**：`.o` 文件和可执行文件有什么区别？为什么 `.o` 里的 `printf` 是 `U`？
**答案**：`.o` 是可重定位文件（`Type: REL`），机器码已生成但地址未定，等待链接时重定位；可执行是已定位并完成链接的（`EXEC` 或 `DYN`）。`printf` 标 `U` 是因为它的实现不在这个 `.o` 里，而在 C 库中——链接阶段才接上，链接器的核心工作就是消灭所有 `U`。

**Q3（概念）**：静态链接和动态链接的区别？嵌入式里为什么常选静态？
**答案**：静态把库代码拷进可执行（体积大、零依赖）；动态运行时由 `ld-linux.so` 加载 `.so`（体积小、多进程共享，但依赖目标机库版本）。嵌入式常选静态：板上 rootfs 缺库或版本不匹配、免部署库、减少"改了库没同步"的坑；代价是体积。

**Q4（概念）**：`#include <stdio.h>` 和 `#include "mylib.h"` 的区别？为什么写了头文件还要在链接时加库？
**答案**：`<...>` 优先在系统头文件目录（`/usr/include`、`-I` 指定）找，`"..."` 优先在源文件所在目录找。头文件只提供**声明**（让编译器做类型检查），**实现**在库或 `.o` 里，链接阶段才去找——这就是"声明与定义分离"，漏了链接就是 `undefined reference`。

**学完你应该理解**：
1. **编译是四级流水线**：文本 → 语言 → 机器 → 符号，每级只解决一个问题
2. **报错位置 = 责任划分**：看到 `undefined reference` 就不该再去查语法
3. `.o` 里 `U` 的符号清单，就是链接器要解决的"待办事项"
4. 为什么 `-Wall -Wextra` 是习惯而不是选项（不报警 ≠ 没错）
5. 为什么嵌入式里"体积"和"依赖"是两个独立的取舍维度（`-static` / `strip` / `-Os`）

---

---

