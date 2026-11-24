# 27 · P2 阶段 · 网络与 IPC（Day 29–42，14 天）

> **阶段定位**：让程序**能跟外部世界对话**。这一阶段直接对接你项目里的 ESP8266/AT 链路和云端——是"两个平台同一件事"的接口层。
> **验收**：服务端扛住 **半包 + 粘包 + 断线重连 + 1000 连接压测**
> 每天 2 个单元 ≈ 110 分钟

---

## 27.1 学完你应该能

1. 写 TCP 服务端/客户端，不依赖任何框架
2. 说清**粘包/半包**，并用**长度前缀**解决
3. 用 `epoll` 处理 1000 连接，知道 ET/LT 差别
4. 在四种 IPC 之间做选型，并说出代价

---

## 27.2 逐日表

### 第 5 周 · 网络（Day 29–35）

| Day | 目标 | 敲什么 | 你应该看到 | 坑 |
|---|---|---|---|---|
| 29 | socket 基础 | 最小 echo server + `nc` 验证 | `nc 127.0.0.1 9000` 能收发 | `bind` 失败多为端口占用/权限 |
| 30 | 阻塞与超时 | `SO_RCVTIMEO` | 客户端不发音时服务端不再永久卡 | 阻塞 IO 下慢客户端拖死整个服务 |
| 31 | **长度前缀定帧** | 发半包/粘包，服务端正确切包 | 定长头 + 变长体 | 用字符串搜索定帧会被**载荷内容**骗 |
| 32 | 多客户端 | 每连接一线程 | 10 客户端并发 | 1000 连接时线程数爆炸 |
| 33 | select/poll | 用 `poll` 重写 | 代码量 vs CPU 对比 | `select` 有 1024 fd 上限 |
| 34 | epoll | ET/LT 两版 + 1000 连接压测 | ET 事件数明显少 | **ET 必须读读到 `EAGAIN`**，且配非阻塞 |
| 35 | **验收** | 半包+粘包+重连+压测 | 压测数据 | 心跳不能靠 `SO_KEEPALIVE` 默认 2 小时 |

### 第 6 周 · IPC + C-Locker 起步（Day 36–42）

| Day | 目标 | 敲什么 | 你应该看到 | 坑 |
|---|---|---|---|---|
| 36 | pipe/FIFO | 各写一遍 | 半双工 vs 命名管道 | 读端关闭后写 → **SIGPIPE 默认杀进程** |
| 37 | 共享内存 | `shm` + 信号量生产者消费者 | 吞吐远高于 pipe | 少了同步就数据错乱 |
| 38 | 消息队列 | `msgq` 版 | 有界/阻塞点对比 | 队列满时阻塞发送会卡 |
| 39 | 选型 | 一页决策表（吞吐/复杂度/场景） | 四种对照 | 高频大数据用 pipe 是错的 |
| 40 | 排障工具 | `tcpdump`／`ss`／`strace` | 抓到自己的定帧 | `tcpdump` 要 root |
| 41 | 复盘补漏 | 补本周最卡 2 个坑 | — | — |
| 42 | **C-Locker 阶段 A 起步** | 状态机骨架跑通菜单循环 | 能进"投件/取件"菜单 | 非法输入不能死循环 |

---

## 27.3 Day 31 详解 · 长度前缀定帧（P2 的核心）

### 第 1 步 · 先复现问题：为什么 TCP 会"粘包"

```bash
cat > frag_client.c <<'EOF'
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <string.h>
int main(void){
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(9000);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, (struct sockaddr*)&a, sizeof a) < 0) return 1;
    /* 一条"消息"拆成三次发 */
    write(fd, "HEL", 3); usleep(100000);
    write(fd, "LO:", 3); usleep(100000);
    write(fd, "1", 1);
    sleep(1);
    close(fd);
    return 0;
}
EOF
gcc frag_client.c -o frag_client
```

**命令解释**：
- `socket(AF_INET, SOCK_STREAM, 0)`：建 TCP 套接字
- `struct sockaddr_in`：IPv4 地址结构，`htons(9000)` 把端口转成**网络字节序**
- `inet_pton`：把 `"127.0.0.1"` 转成二进制地址
- `connect`：三次握手，成功后 fd 可读写
- **三次 `write` 之间 `usleep`**：故意让内核把它们分成多个 TCP 段

**你应该看到**：服务端如果直接 `recv` 一次就 `printf`，会打出 `HEL`、`LO:`、`1` 三次或 `HELLO:1` 一次——**取决于网络和内核调度，这就是"没有消息边界"**。

### 第 2 步 · 正确做法：4 字节长度前缀 + 完整读取循环

```bash
cat > framed_server.c <<'EOF'
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static int read_full(int fd, void *buf, size_t n){
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, (char*)buf + got, n - got);
        if (r == 0) return 0;          /* 对端关闭 */
        if (r < 0)  return -1;
        got += r;
    }
    return 1;
}

int main(void){
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1; setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(9000);
    if (bind(lfd, (struct sockaddr*)&a, sizeof a) < 0) { perror("bind"); return 1; }
    listen(lfd, 16);
    for (;;) {
        int c = accept(lfd, NULL, NULL);
        if (c < 0) continue;
        for (;;) {
            uint32_t len_be = 0;
            int st = read_full(c, &len_be, 4);
            if (st <= 0) break;
            uint32_t len = ntohl(len_be);
            if (len == 0 || len > 4096) { printf("bad len\n"); break; }
            char buf[4096];
            if (read_full(c, buf, len) <= 0) break;
            printf("msg[%u]: %.*s\n", len, (int)len, buf);
        }
        close(c);
    }
    return 0;
}
EOF
gcc framed_server.c -o framed_server && ./framed_server &
```

**命令解释**（这是整段的精华）：
- `read_full`：**循环读到"够数"为止**——因为 `read` 可能只返回一部分（半包）
- `read_full` 返回 0 表示**对端关闭**，-1 表示错误
- `uint32_t len_be`：先读 **4 字节定长头**
- `ntohl(len_be)`：把**网络字节序**（大端）转成主机序
- `len == 0 || len > 4096`：**必须校验长度**，否则对端发一个 `0xFFFFFFFF` 就把你栈打爆
- `%.*s`：按长度打印，**不假设有 `\0`**

**你应该看到**：
- 用 `frag_client` 连：服务端打出 `msg[7]: HELLO:1` —— **三次 write 被合并成一条消息**
- 用 `printf 'hello' | nc 127.0.0.1 9000`：服务端报 `bad len` —— 因为开头 4 字节不是合法长度

### 第 3 步 · 为什么"用字符串搜索定帧"一定会出错

```bash
printf '\x00\x00\x00\x0fHELLO:1\x00\x00' | nc -q1 127.0.0.1 9000 | cat -v
```

**解释**：如果服务端靠"找 `\r\n` 或找 `+IPD,`"来切分，那么**载荷里出现同样字节时就会被误判成边界**——这正是你项目里 `+IPD` 解析踩的坑（用字符串搜索，而不是维护"已消费偏移"）。

**你应该看到**：长度前缀方案下，载荷里含 `HEL`、`\r\n`、`+IPD` 都不影响切分。

**这一步的坑（面试要说的那句话）**：
> **TCP 是字节流，没有消息边界。**
> 三种定帧：**定长**（简单但浪费）、**分隔符**（省空间，但载荷不能含分隔符）、**长度前缀**（最稳，但要校验长度且防超大值攻击）。
> 我项目里的 `+IPD,<len>:` 就是长度前缀思路。

---

## 27.4 常见卡点

| 卡点 | 表现 | 怎么办 |
|---|---|---|
| 以为 TCP 有消息边界 | 收到半包就解崩 | 写一个"客户端发 3 字节就断"的测试 |
| ET 用错 | 事件丢了怪内核 | ET 必须**读到 `EAGAIN`** + 非阻塞 |
| 忘记 `SIGPIPE` | 对端关闭后进程被杀 | 往已关闭 socket 写一次，看它怎么死 |
| 阻塞 IO 拖死全服 | 一个慢客户端卡住所有人 | 加 `SO_RCVTIMEO` 复现一次 |

## 27.5 过关信号

> **你能把"粘包"讲给一个不懂网络的人听明白**，并说出三种定帧各自的漏洞。
> 讲得清 → P2 过；讲不清 → 说明你只是背了"粘包"这个词。
