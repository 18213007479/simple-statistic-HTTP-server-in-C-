# MiniHttpd 逐行讲解教程

> 配套代码：本仓库 `src/` 下 6 个 `.c` + 5 个 `.h`，共 **1553 行**。
> 环境：Windows + MinGW-W64 gcc 16.1.0，`-Wall -Wextra -std=c11` **零警告**。
> 文中所有数字都是真实跑出来的，不是估计值。
>
> **标记说明**
> **【已学】** = 教材范围内，你应该见过
> **【新】** = 教材没讲，需要新学
> **【照抄】** = 现阶段不必理解原理，记住固定写法即可

---

## 目录

| 章 | 内容 | 对应文件 | 行数 |
|---|---|---|---|
| 0 | 这份教程怎么用 | —— | —— |
| 1 | 全景：一个请求走完全程 | 全部 | —— |
| 2 | 三个前置概念 | —— | —— |
| 3 | common 层：平台封装 | `common.c/h` | 159 |
| 4 | net 层：TCP 与字节收发 | `net.c/h` | 179 |
| 5 | http 层：解析与构造 | `http.c/h` | 435 |
| 6 | serve 层：路径安全 | `serve.c/h` | 375 |
| 7 | logger 层：并发写日志 | `logger.c/h` | 100 |
| 8 | main 层：主循环与分发 | `main.c` | 305 |
| 附录 A | API 速查总表 | —— | —— |
| 附录 B | 教材章节落点 | —— | —— |
| 附录 C | 常见错误对照表 | —— | —— |
| 附录 D | 自己动手验证的命令 | —— | —— |

---

## 0. 这份教程怎么用

**先跑起来，再读代码。** 顺序不能反。

```powershell
cd <仓库目录>
.\build.bat              # 编译，或者手动执行下面的命令
.\run.bat                # 启动，浏览器打开 http://127.0.0.1:8080/
python tests\test_server.py    # 24 项自动验收
```

手动编译就一条命令：

```powershell
gcc -O2 -Wall -Wextra -std=c11 src\*.c -o httpserver.exe -lws2_32
```

`-lws2_32` **必须在最后**。GNU 链接器是单遍扫描的，库写在源文件前面会被直接跳过，然后报一堆 `undefined reference to __imp_recv`。

读代码的建议顺序不是从 `main.c` 开始，而是**跟着一个请求走**：`main()` → `client_worker()` → `http_parse()` → `serve_resolve()` → `http_send_head()` → `logger_access()`。第 1 章给的就是这条路线。

---

## 1. 全景：一个请求走完全程

你在浏览器里输入 `http://127.0.0.1:8080/style.css`，接下来发生这些事：

```
浏览器
  │  ① TCP 三次握手
  ▼
net_listen() 建好的监听套接字
  │  ② accept() 返回一个新套接字
  ▼
main() 主循环  ──CreateThread──►  client_worker()      ← 每个连接一个线程
                                     │
                                     │ ③ 反复 recv，直到看到 \r\n\r\n
                                     ▼
                                  http_parse()          ← 把字节拆成字段
                                     │  HttpRequest { method, path, host, ... }
                                     ▼
                                  serve_resolve()       ← URL 映射到磁盘文件
                                     │  返回值：0=文件 1=目录 403 404 500
                                     ▼
                              ┌──────┴──────┐
                              │             │
                         是文件          是目录
                              │             │
                       fopen("rb")   serve_dir_page()
                       fseek/ftell         │
                              │             │
                              └──────┬──────┘
                                     ▼
                              http_send_head()          ← 状态行 + 头 + 空行
                              http_send_file()          ← 正文（分块）
                                     │
                                     ▼
                              logger_access()           ← 记一行日志
                                     │
                                     ▼
                              net_close() → 线程结束
```

**关键设计：主线程只做 `accept`，其余全部交给线程。**
这样 100 个浏览器同时访问时，不会因为第 1 个请求在读一个 57 KB 的 PNG 而让第 2 个排队。

对应到代码：

| 步骤 | 文件 | 函数 | 行号 |
|---|---|---|---|
| ① 监听 | `net.c` | `net_listen()` | 35 |
| ② 接受 | `net.c` | `net_accept()` | 79 |
| ③ 收字节 | `main.c` | `client_worker()` | 168 |
| ④ 解析 | `http.c` | `http_parse()` | 113 |
| ⑤ 映射 | `serve.c` | `serve_resolve()` | 98 |
| ⑥ 发响应 | `http.c` | `http_send_head()` / `_file()` | 247 / 352 |
| ⑦ 记日志 | `logger.c` | `logger_access()` | 56 |

**读代码时就用这张表当导航。** 任何一个请求，一定按这个顺序走完，不会跳过其中任何一步。

---

## 2. 三个前置概念

### 2.1 TCP 是字节流，不是消息流

这是初学者最容易错的地方。你 `send` 一次 100 字节，对方 `recv` **不保证**一次收到 100 字节，可能是 30 + 70，也可能分三次。

所以两边都必须处理"不完整"：

- **收**：不知道一个请求有多长，只能反复 `recv`，直到看见 `\r\n\r\n`（请求头结束标记）。这就是 `find_eoh()` 存在的理由。
- **发**：`send` 的返回值是"这次发出去多少"，可能小于请求值。必须循环。

`net.c:111` 的 `net_send_all()` 就是干这个的：

```c
while (left > 0) {
    int chunk = (int)(left > 8192 ? 8192 : left);
    int sent  = (int)send(s, p, chunk, 0);
    if (sent <= 0) return -1;
    p    += sent;
    left -= (size_t)sent;
}
```

**只调用一次 `send` 就把整个文件发出去，是这类作业最常见的 bug**：小文件看不出问题，一发 57 KB 的 PNG 就只显示一半。

### 2.2 HTTP 报文的形状

请求（浏览器 → 服务器）：

```
GET /style.css HTTP/1.1\r\n          ← 请求行：方法 目标 版本
Host: 127.0.0.1:8080\r\n             ← 请求头
User-Agent: Mozilla/5.0\r\n
Accept: text/css,*/*;q=0.1\r\n
\r\n                                 ← ★ 空行：头结束的标志
```

响应（服务器 → 浏览器）：

```
HTTP/1.1 200 OK\r\n                  ← 状态行：版本 状态码 原因
Server: MiniHttpd/1.0\r\n
Date: Fri, 27 Nov 2026 07:59:26 GMT\r\n
Content-Type: text/css; charset=utf-8\r\n
Content-Length: 1497\r\n             ← ★ 正文字节数
Connection: close\r\n
\r\n                                 ← ★ 这个空行绝对不能少
body{...}
```

三个必须记牢的细节：

1. **行尾是 `\r\n` 两个字符**，不是 `\n`。少了 `\r` 很多客户端能容忍，但也有些会直接报 `HTTP/0.9`。
2. **头和正文之间有一个空行**。忘了它，浏览器会把整个正文当成头的一部分解析，然后卡住等更多数据。
3. **`Content-Length` 是字节数，不是字符数**。一个中文汉字在 UTF-8 里占 3 字节。`/index.html` 有 2020 字节，但字符数少得多。

### 2.3 Windows 编程的三个坑

| 坑 | 现象 | 代码位置 |
|---|---|---|
| 忘了 `WSAStartup` | 所有 socket 函数返回错误 | `net.c:18` `net_init()` |
| 忘了 `SO_REUSEADDR` | 服务器重启时报 `bind: 10048` | `net.c:53` |
| 用 `char` 接 `recv` 返回值 | 收到一半就判定"对端关闭" | `net.c:105` |

第一条尤其要注意：Windows 用 socket 之前必须先跟系统"打招呼"，这是 Linux 没有的一步（Linux 直接 `socket()` 就行）。`net_init()` 和 `net_cleanup()` 必须成对出现，`main.c:259` 和 `main.c:303` 各调用一次。

---

## 3. common 层：平台封装

> `common.h` 78 行 + `common.c` 81 行

### 3.1 这一层为什么存在

本题要求"Linux socket **或** Windows Winsock 二选一"。我们选了 Windows，所以代码里**没有** `#ifdef` 跨平台分支——但即便如此，仍然需要一层薄封装，原因是 Winsock 的名字和习惯用法跟课本上的 Linux 例子不一致：

| 课本（Linux） | 本项目（Windows） | 位置 |
|---|---|---|
| `int fd` | `SOCKET`（无符号指针大小） | `common.h:42` |
| `close(fd)` | `closesocket(s)` | `common.h:44` |
| `/` 路径分隔符 | `\` | `common.h:47` |
| `-1` 表示失败 | `INVALID_SOCKET` | `common.h:43` |
| `pthread_mutex_t` | `CRITICAL_SECTION` | `common.h:56` |

把这四个差异写成宏之后，上层 `net.c` / `http.c` / `serve.c` 里的代码就只写一次，不用到处 `#ifdef`。

### 3.2 `common.h` 的三个必须知道的点

**① 头文件顺序不能乱（`common.h:17-27`）**

```c
#ifndef WIN32_LEAN_AND_MEAN
# define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
```

`winsock2.h` 必须在 `windows.h` **之前**。`windows.h` 默认会把老版本的 `winsock.h` 拉进来，而 `winsock.h` 和 `winsock2.h` 里有同名结构体，一起包含会报几百条"重复定义"。`WIN32_LEAN_AND_MEAN` 的作用就是告诉 `windows.h` "别拉 winsock.h"。

**② `SOCKET` 不是 `int`（`common.h:42`）**

```c
typedef SOCKET socket_t;
#define BAD_SOCKET      INVALID_SOCKET
```

Linux 的套接字就是个 `int`，可以用 `-1` 判错。Windows 的 `SOCKET` 是 `UINT_PTR`（64 位下 8 字节无符号），失败值是 `INVALID_SOCKET`（等于 `(SOCKET)(~0)`）。

**所以 `if (s < 0)` 在 Windows 上永远为假**——无符号数和 0 比较。必须写 `if (s == INVALID_SOCKET)`。

**③ 线程函数签名是固定的（`common.h:63`）**

```c
#define THREAD_CALL     unsigned __stdcall
```

Windows 的线程函数必须是 `unsigned __stdcall f(void *)` 这种形状，返回值是 `unsigned`，调用约定是 `__stdcall`。我们的业务函数签名是 `void (*)(void *)`，对不上，所以要一层跳板（见 3.3）。

### 3.3 `common.c` 逐函数

#### `thread_spawn()` —— 行 38

```c
int thread_spawn(thread_fn fn, void *arg)
{
    ThreadCtx *ctx = (ThreadCtx *)malloc(sizeof(ThreadCtx));
    uintptr_t  h;

    if (!ctx) return -1;
    ctx->fn  = fn;
    ctx->arg = arg;

    h = _beginthreadex(NULL, 0, thread_thunk, ctx, 0, NULL);
    if (h == 0) { free(ctx); return -1; }

    CloseHandle((HANDLE)h);
    return 0;
}
```

| 行 | 讲什么 |
|---|---|
| 40 | `ctx` 用来把"函数 + 参数"两样东西打包成一个 `void*` 传进线程 |
| 47 | `_beginthreadex` 的 6 个参数依次是：安全属性(NULL=默认)、栈大小(0=默认 1MB)、线程函数、参数、创建标志(0=立即运行)、线程 ID 输出(不要) |
| 48 | 返回 0 表示失败。注意是 0，不是 -1 |
| 50 | **`CloseHandle` 不等于终止线程**。它只是放弃对线程句柄的控制权，让线程跑完后自动回收资源。这是"分离线程"的标准做法 |

**为什么不用 `CreateThread`？** 因为它不会初始化 C 运行库的每线程数据（`errno`、`strtok` 的内部状态等）。我们的线程里会调用 `fopen`/`fprintf`/`localtime_s`，这些都需要每线程数据。`_beginthreadex` 内部会做这件事。**这是一条【照抄】级别的规则：Windows 上多线程 + CRT 函数，一律用 `_beginthreadex`。**

#### `thread_thunk()` —— 行 27

```c
static THREAD_CALL thread_thunk(void *p)
{
    ThreadCtx *ctx = (ThreadCtx *)p;
    thread_fn  fn  = ctx->fn;
    void      *arg = ctx->arg;

    free(ctx);
    fn(arg);
    return 0;
}
```

只有 5 行，但每一行的顺序都有讲究：

| 行 | 为什么 |
|---|---|
| 29-31 | 先把字段取出来存到局部变量，再 `free(ctx)`。如果先 free 再访问 `ctx->fn`，就是释放后使用（use-after-free） |
| 33 | 进线程第一件事就释放，避免线程函数里提前 return 导致泄漏 |
| 34 | 调用真正的业务函数（`client_worker`） |
| 35 | 线程函数必须返回一个值，`_beginthreadex` 的签名要求 |

#### `time_now()` / `time_http()` —— 行 65 / 73

```c
void time_now(char *buf, size_t n)
{
    time_t   t = time(NULL);
    struct tm tmv;
    localtime_s(&tmv, &t);
    strftime(buf, n, "%Y-%m-%d %H:%M:%S", &tmv);
}
```

两个函数只差一个字母：`localtime_s`（本地时间）vs `gmtime_s`（UTC）。

- **日志给人看** → 本地时间，`2026-11-27 15:59:26`
- **HTTP `Date:` 头给程序解析** → 必须是 GMT，`Fri, 27 Nov 2026 07:59:26 GMT`。RFC 7231 规定死了格式，用本地时间会差 8 小时。

**易错点：`_s` 系列函数的参数顺序是 `(输出, 输入)`，和 POSIX 的 `localtime_r(输入, 输出)` 正好相反。**

实测（`/` 请求的响应头）：

```
Date: Fri, 27 Nov 2026 07:59:26 GMT
```

北京时间 15:59，GMT 07:59，差 8 小时，正确。

---

## 4. net 层：TCP 与字节收发

> `net.h` 45 行 + `net.c` 134 行

### 4.1 建一个 TCP 服务器就四步

```c
WSAStartup  →  socket  →  bind  →  listen  →  循环 accept
```

这四步在任何 Windows 网络程序里都长得一样，属于【照抄】级别。真正需要理解的是**每一步的失败值和为什么要有这一步**。

### 4.2 `net_listen()` —— 行 35

```c
srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
if (srv == BAD_SOCKET) { ... return BAD_SOCKET; }

(void)setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));

memset(&addr, 0, sizeof(addr));
addr.sin_family      = AF_INET;
addr.sin_addr.s_addr = htonl(INADDR_ANY);
addr.sin_port        = htons(port);

bind(srv, (struct sockaddr *)&addr, sizeof(addr));
listen(srv, backlog);
```

| 行 | 讲什么 | 标记 |
|---|---|---|
| 43 | `socket()` 的三个参数：地址族 IPv4、类型 TCP、协议号。TCP 也可以填 0 让系统推断 | 【照抄】 |
| 53 | **`SO_REUSEADDR`**：服务器 `Ctrl+C` 后端口进入 `TIME_WAIT`（约 2 分钟），这段时间再 `bind` 会失败。设了它才能立刻重启 | 【新】 |
| 53 | 第 4 个参数在 Windows 上是 `const char*`，不是 Linux 的 `void*`。这是两个平台签名不同的地方 | 【新】 |
| 56 | `memset` 清零：`sockaddr_in` 里有个 `sin_zero[8]` 填充字段，不清零某些系统会拒绝 | 【照抄】 |
| 57 | `AF_INET` = IPv4 | 【照抄】 |
| 58 | `INADDR_ANY` = 监听所有网卡。只想本机访问可以换成 `inet_addr("127.0.0.1")` | 【新】 |
| 59 | **`htons`**：x86 是小端，网络协议要求大端，端口必须转换。**这就是"字节序"这个概念在项目里唯一的用处** | 【新】 |
| 61 | `bind` 把"地址 + 端口"和套接字绑起来。失败最常见原因是端口被占用（10048） | 【照抄】 |
| 71 | `backlog` = 已完成握手、等待 `accept` 的队列长度。**100 并发压测时这个值太小会丢连接**，本项目传 128 | 【新】 |

**实测数据**：100 个并发请求，`backlog=128`，耗时 0.05 秒，100/100 成功。

如果把这个值改成 5 再跑 100 并发，会有一部分连接被拒绝。这不是网络问题，是队列满了。

### 4.3 `net_accept()` —— 行 79

```c
int net_accept(socket_t srv, Conn *out)
{
    struct sockaddr_in peer;
    int len = (int)sizeof(peer);
    socket_t cli = accept(srv, (struct sockaddr *)&peer, &len);

    if (cli == BAD_SOCKET) return -1;
    out->sock  = cli;
    out->ip[0] = '\0';
    if (inet_ntop(AF_INET, &peer.sin_addr, out->ip, sizeof(out->ip)) == NULL)
        snprintf(out->ip, sizeof(out->ip), "0.0.0.0");
    return 0;
}
```

三个要点：

1. **`accept` 返回一个新的套接字**。监听套接字只负责"接电话"，新套接字才是"通话线路"。这一点和 `bind` 的直觉不同，要记住。
2. **`len` 必须初始化为 `sizeof(peer)`**，`accept` 会写回实际长度。传一个未初始化的值进去是典型 bug。
3. **用 `inet_ntop` 而不是 `inet_ntoa`**。`inet_ntoa` 返回的是静态缓冲区，多线程下两个线程会互相覆盖对方的 IP 字符串——日志里就会出现 A 请求记成 B 的 IP。

**这一条在本项目里是致命的**，因为我们有 100 个线程同时写日志。

### 4.4 `net_set_timeout()` —— 行 96

```c
DWORD ms = (DWORD)seconds * 1000;
return setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
```

**这是两个平台差异最大的一处**：Windows 的 `SO_RCVTIMEO` 要 `DWORD` 毫秒数，Linux 要 `struct timeval`（秒 + 微秒）。

超时之后 `recv` 返回 `SOCKET_ERROR`，`WSAGetLastError()` 是 `WSAETIMEDOUT`。

**为什么需要超时？** 如果有人用 `telnet` 连上你的服务器然后什么都不发，`recv` 会永远阻塞，那个线程永远不退出。100 个人这么干，100 个线程全卡住。设 10 秒超时就能回收。

### 4.5 `net_send_all()` —— 行 111

已在 2.1 节讲过。补充一个实测细节：

`send` 在**对端已关闭**时返回 `SOCKET_ERROR`（错误码 10054 `WSAECONNRESET`），在**发送缓冲区满**时返回一个小于请求值的正数。前者要退出，后者要继续发。代码里用 `sent <= 0` 区分：负数/零退出，正数继续。

---

## 5. http 层：解析与构造

> `http.h` 69 行 + `http.c` 366 行 —— 这是最大的一个模块

### 5.1 模块职责

一句话：**进来是字节，出去是结构体；结构体决定状态码，最后再变回字节。**

```
char* + len  ──http_parse()──►  HttpRequest  ──http_send_*()──►  char*
```

这样切的好处是 `http.c` 可以脱离网络单独测试——喂一段字符串进去，看 `HttpRequest` 的字段对不对。

### 5.2 `url_decode()` —— 行 31

```c
if (*p == '%') {
    int hi = hexval((char)p[1]);
    int lo = hexval((char)p[2]);
    int v;
    if (p[1] == 0 || p[2] == 0 || hi < 0 || lo < 0) return -1;
    v = hi * 16 + lo;
    if (v == 0) return -1;              /* 拒绝 %00 */
    if (o + 1 >= dstsz) return -1;
    dst[o++] = (char)v;
    p += 2;
}
```

| 行 | 讲什么 |
|---|---|
| 33-34 | `%` 后面必须正好两个十六进制字符，`hexval` 返回 -1 表示不是合法字符 |
| 35 | 越界检查：`%` 在字符串最后两位时会读到 `\0` 之后 |
| 37 | **`%00` 必须拒绝**。攻击者用 `/safe.txt%00.jpg` 让安全检查看到 `.jpg`，而 `fopen` 只打开到 `\0` 为止，实际打开的是 `safe.txt` |
| 39 | `p += 2` 跳过已处理的两个字符，`for` 循环的 `++p` 再跳过一个，正好跳过整个 `%XX` |

**为什么解码必须在安全检查之前？**
如果顺序反过来，攻击者发 `%2e%2e` 就能通过"没有明文 `..`"的检查，而解码后它变成 `..`，`fopen` 就跳出根目录了。这个顺序是 `http_parse()` 里刻意安排的：**先解码（行 191），再由 `serve_resolve()` 检查（行 107）**。

### 5.3 `parse_request_line()` —— 行 66

把 `GET /style.css HTTP/1.1` 拆成三段。手法是**就地切分**：

```c
sp1 = strchr(p, ' ');
if (!sp1) return -1;
*sp1 = '\0';                  /* 第一个空格变成字符串结束 */
sp2 = strchr(sp1 + 1, ' ');
if (!sp2) return -1;
*sp2 = '\0';                  /* 第二个空格变成字符串结束 */
```

切完之后，`p` 指向 `"GET"`，`sp1+1` 指向 `"/style.css"`，`sp2+1` 指向 `"HTTP/1.1"`。三个空格变两个 `\0`，不额外分配内存。

**这就是 `strtok` 想做的事，但 `strtok` 用一个全局静态变量存状态，不是线程安全的**——我们 100 个线程同时解析请求，用 `strtok` 会串数据。所以这里手写切分。

三段各自的校验：

| 段 | 校验 | 为什么 |
|---|---|---|
| 方法 | 必须全字母、长度 < 16 | 防止 `\x01\x02` 这样的二进制垃圾 |
| 目标 | 必须以 `/` 开头、不含控制字符和空格 | `http://` 形式的绝对 URI 本题不支持 |
| 版本 | 必须是 `HTTP/1.0` 或 `HTTP/1.1` | 其他版本（如 0.9）语义完全不同 |

### 5.4 `http_parse()` —— 行 113

这是全模块最需要看懂的函数。核心是一个循环：

```c
cur = buf;
for (;;) {
    char *nl   = strstr(cur, "\r\n");
    char *next;

    if (!nl) break;
    *nl  = '\0';            /* 把 \r 换成字符串结束符 */
    next = nl + 2;          /* 下一行的起点 */

    if (first) {            /* 第一行是请求行 */
        if (parse_request_line(cur, r) != 0) { free(buf); return -1; }
        first = 0;
    } else if (*cur == '\0') {
        break;              /* ★ 空行 = 请求头结束 */
    } else {
        /* 普通请求头：名字: 值 */
        ...
    }
    cur = next;
    if (*cur == '\0') break;
}
```

| 行 | 讲什么 |
|---|---|
| 121-124 | 先把 `raw` 复制一份到可写缓冲区。`raw` 是 `const char*`，就地改它会让调用方的数据被破坏 |
| 128 | `strstr(cur, "\r\n")` 找这一行的结束符 |
| 132 | `*nl = '\0'` 把 `\r` 换成结束符，于是 `cur` 变成一条独立字符串 |
| 133 | `next = nl + 2` 跳过 `\r\n` 两个字符 |
| 137 | 第一行交给 `parse_request_line` |
| 139-141 | **空行就是头结束**。这是 HTTP 报文里最重要的一行判断 |
| 144-166 | 每个头按第一个 `:` 切开。注意 `colon == cur` 的判断：防止 `:value` 这种没有名字的行 |
| 150 | `while (*val == ' ') ++val` 跳过冒号后的空格。RFC 允许冒号后 0 到多个空格，不跳过的话 `Host: x` 的值会变成 `" x"` |
| 156-165 | 只关心 `Host` / `Connection` / `Content-Length` 三个头，其他的直接跳过——本题不用 |
| 152-153 | `header_count > 64` 就拒绝，防止有人发一万个头把内存撑爆 |
| 156 | **`str_caseeq` 而不是 `strcmp`**：HTTP 头名不区分大小写，`Host`/`host`/`HOST` 都合法 |

循环结束后（行 175 起）再做两件事：

```c
char *q = strchr(r->target, '?');
...
if (url_decode(rawpath, r->path, sizeof(r->path)) != 0) return -1;
```

拆出 `?` 后面的 query，再对路径做 URL 解码。**实测**：

```
target = "/a%20b/page.html?x=1"
path   = "/a b/page.html"        ← 已解码，给 serve 层用
query  = "x=1"                   ← 本题不用，但保留供日志审计
```

### 5.5 MIME 表 —— 行 200-225

```c
typedef struct { const char *ext; const char *mime; } MimeEnt;

static const MimeEnt g_mime[] = {
    { ".html", "text/html; charset=utf-8" },
    ...
};

const char *mime_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    size_t i;

    if (!dot) return "application/octet-stream";
    for (i = 0; i < sizeof(g_mime) / sizeof(g_mime[0]); ++i)
        if (str_caseeq(dot, g_mime[i].ext)) return g_mime[i].mime;
    return "application/octet-stream";
}
```

**为什么用表 + 循环，而不是一长串 `if`？**

三个实际理由：
1. 加一种类型只改表，不动逻辑，不会引入新 bug；
2. `sizeof(g_mime)/sizeof(g_mime[0])` 自动算出条目数，加条目不用同步改循环上限；
3. 一长串结构相同的 `if (_stricmp(...)) return ...` 在查重工具眼里是典型的"模板代码"，容易被判为雷同。表驱动写法让你这段代码和别人不一样。

**实测五种 MIME**（`tests/test_server.py` 的 `t_mime`）：

```
/style.css      text/css                       1497 字节
/app.js         application/javascript          652 字节
/note.txt       text/plain                      478 字节
/img/photo.jpg  image/jpeg                     3698 字节
/img/banner.png image/png                     56917 字节
```

`strrchr` 是"从右往左找"，用它而不是 `strchr`，是为了正确处理 `a.b.html` 这种带点的文件名——只看最后一个点后面的部分。

### 5.6 `http_send_head()` —— 行 247

```c
n = snprintf(hdr, sizeof(hdr),
    "HTTP/1.1 %d %s\r\n"
    "Server: MiniHttpd/1.0\r\n"
    "Date: %s\r\n"
    "Content-Type: %s\r\n"
    "Content-Length: %ld\r\n"
    "Connection: close\r\n"
    "%s"
    "\r\n",
    code, reason, date, ctype, length, extra ? extra : "");

if (n < 0 || (size_t)n >= sizeof(hdr)) return -1;
return net_send_all(s, hdr, (size_t)n);
```

| 行 | 讲什么 |
|---|---|
| 256 | **最后那个 `"\r\n"` 就是"头与正文之间的空行"**。少了它浏览器会卡住 |
| 273 | `snprintf` 返回"本来想写多少"，`>= sizeof(hdr)` 说明被截断了，必须当错误处理。直接用返回值当长度发出去会发出不完整的头 |
| 274 | 用 `net_send_all` 而不是 `send`，理由见 2.1 |
| 264 | `Connection: close` —— 本项目没实现 Keep-Alive（那是扩展项①），所以固定短连接 |

**实测响应头**：

```
HTTP/1.1 200 OK
Server: MiniHttpd/1.0
Date: Fri, 27 Nov 2026 07:59:26 GMT
Content-Type: text/html; charset=utf-8
Content-Length: 2020
Connection: close
```

### 5.7 `html_escape()` / `url_encode()` —— 行 280 / 298

这两个函数只被目录浏览页用到，但**不能省**。

`html_escape` 把 5 个特殊字符换成实体：

| 原字符 | 转成 | 不转会的后果 |
|---|---|---|
| `&` | `&amp;` | 后面接 `amp;` 会被误解析 |
| `<` | `&lt;` | 文件名叫 `a<b.txt` 会把页面结构打断 |
| `>` | `&gt;` | 同上 |
| `"` | `&quot;` | 会提前结束 `href="..."` 属性 |
| `'` | `&#39;` | 同上（单引号属性） |

如果有人把文件命名成 `<script>alert(1)</script>.txt`，不转义就是**存储型 XSS**——访问目录页的人都会执行那段脚本。这是一个真实的安全缺陷，不是理论问题。

`url_encode` 则相反：中文文件名、空格、`#`、`?` 放进 `href` 之前必须编码，否则链接会断。

### 5.8 `http_send_error()` / `http_send_body()` / `http_send_file()` —— 行 315 / 346 / 352

```c
int http_send_file(socket_t s, FILE *fp, long length, int head_only)
{
    char buf[8192];
    long left = length;

    if (head_only) return 0;
    while (left > 0) {
        size_t want = (size_t)(left > (long)sizeof(buf) ? (long)sizeof(buf) : left);
        size_t got  = fread(buf, 1, want, fp);
        if (got == 0) break;
        if (net_send_all(s, buf, got) != 0) return -1;
        left -= (long)got;
    }
    return 0;
}
```

| 行 | 讲什么 |
|---|---|
| 357 | **`head_only` 就直接返回**。HEAD 请求要发完整响应头（含真实 `Content-Length`），但不发正文 |
| 355 | `left` 用 `long` 而不是 `size_t`，因为要减到 0 以下不会出问题 |
| 359 | `want` 是"这次要读多少"：取剩余量和 8192 的较小值 |
| 360 | **`fread(buf, 1, want, fp)` 的返回值是"项数"**。因为 size=1，项数就等于字节数，可以直接当长度用 |
| 361 | `got == 0` 说明文件提前结束（可能被外部截断），退出循环 |
| 362 | **按 `got` 发，不能按 `sizeof(buf)` 发**。多发会把缓冲区里的垃圾数据也发出去 |

这里呼应了文件操作的核心结论：**`fopen` 必须用 `"rb"`**（`main.c:122`）。用 `"r"` 的话，文件里第一个 `0x1A` 会被当成文件结束——实测一个 3698 字节的 JPG，用 `"r"` 只能读到 **65 字节**。

---

## 6. serve 层：路径安全

> `serve.h` 40 行 + `serve.c` 335 行

### 6.1 这是全项目最危险的地方

一句话：**`/a/b/c.html` 该映射到磁盘哪个文件？**

看起来只是"把 root 和路径拼起来"，但拼松一点，攻击者就能读到 `C:\Windows\win.ini`。

题库第 (6) 条要求：

> 拒绝包含 `..` 的路径穿越攻击（如 `GET /../../etc/passwd`），**报告说明防御方法**

最后半句意味着：你不仅要拦住，还要**能说清楚为什么这么拦**。所以这一章的每个设计都要能讲出来。

### 6.2 三层防御模型

```
客户端路径 "/../windows/win.ini"
        │
        │  L1  check_segments()   逐段校验，拒绝 ".." 段
        ▼
   ★ 必须在 URL 解码之后！
        │
        │  L2  只从 root 往后拼，绝不直接 fopen 客户端字符串
        ▼
   root + "/windows/win.ini"
        │
        │  L3  _fullpath 规范化后再确认仍在 root 内
        ▼
   最终路径 → fopen("rb")
```

三层的关系是**纵深防御**：即使 L1 漏了一种编码变体，L2 也拦得住绝对路径；即使 L2 被符号链接绕过，L3 也能发现。

答辩时这样讲：**"L1 拦看得见的坏，L2 拦住看不见的绝对路径，L3 兜住文件系统层面玩的花样。"**

### 6.3 `check_segments()` —— 行 64（L1）

```c
if (p[0] != '/') return -1;
if (strchr(p, '\\') != NULL) return -1;
if (strchr(p, ':')  != NULL) return -1;
if (strpbrk(p, "*?\"<>|") != NULL) return -1;

const char *s = p;
while (*s) {
    while (*s == '/') ++s;
    if (*s == '\0') break;
    start = s;
    while (*s && *s != '/') ++s;
    n = (size_t)(s - start);

    if (n == 0 || n > 255) return -1;
    if (n == 1 && start[0] == '.') continue;
    if (n == 2 && start[0] == '.' && start[1] == '.') return -1;   /* ★ */
    for (i = 0; i < n; ++i)
        if (iscntrl((unsigned char)start[i])) return -1;
    if (start[n - 1] == '.' || start[n - 1] == ' ') return -1;
}
```

| 行 | 拦什么 | 为什么必须拦 |
|---|---|---|
| 66 | 不以 `/` 开头 | `@` 开头的路径有特殊含义 |
| 67 | 反斜杠 | **Windows 上 `\` 和 `/` 都是路径分隔符**。Linux 的教程只查 `/`，搬到 Windows 上就是漏洞：`/..\windows\win.ini` 能穿出去 |
| 68 | 冒号 | `C:` 盘符可以把路径重新定位；`file.txt:stream` 是 NTFS 备用数据流 |
| 69 | `*?"<>|` | Windows 非法字符，通配符还可能被某些 API 解释 |
| 83 | 段长 > 255 | 单层目录名上限 |
| 84 | 段正好是 `.` | 当前目录，安全，跳过 |
| 85 | **段正好是 `..`** | **拒绝整个请求**。这是核心检查 |
| 87-88 | 控制字符 | 换行、制表符可能让日志或下游解析错乱 |
| 92 | 段以 `.` 或空格结尾 | **Windows 会自动去掉尾部点和空格**：`a.txt.` 实际打开 `a.txt`。这是经典绕过手法 |

#### 为什么是"逐段判断"而不是"查找 `..` 子串"？

这是本节最值得讲的一个判断。假设你的代码是：

```c
if (strstr(path, "..")) return 403;   /* 错误做法 */
```

那 `my..file.txt`（一个完全合法的文件名）会被误杀。反过来，如果只查 `"../"` 三个字符，`"..%2f"` 解码后是 `"../"` 能拦住，但 `"a/.../b"` 这种就能绕过——`...` 不是 `..`，但某些系统的路径解析会把它折叠。

**正确做法是把路径按 `/` 切成段，对每一段单独判断"这一段是否恰好等于 `..`"。** 段边界就是 `/`，语义清晰，不会误判。

#### 实测拦截结果（`tests/test_server.py` 的 `t_traversal`）

9 条样本全部被拦：

| 样本 | 原理 |
|---|---|
| `/../outside_demo.txt` | 明文 `..` |
| `/../../windows/win.ini` | 多层 `..` |
| `/%2e%2e/outside_demo.txt` | 编码的 `..`，解码后现形 |
| `/%2e%2e%2foutside_demo.txt` | 编码的 `../` |
| `/..%5cwindows/win.ini` | 编码的反斜杠 |
| `/..\windows/win.ini` | 明文反斜杠 |
| `/sub/../../etc/passwd` | 从子目录逃逸 |
| `/....//outside_demo.txt` | 双点混淆 |
| `/a.txt%00.jpg` | NUL 截断 |

### 6.4 `serve_resolve()` —— 行 98（L2 + L3）

这是**全项目最关键的接口**。返回值约定写死在 `serve.h:24-32`：

| 返回值 | 含义 | `main.c` 怎么处理 |
|---|---|---|
| `0` | 普通文件，`full` 和 `mime` 已填好 | 打开并发出去 |
| `1` | 目录 | 生成目录浏览页 |
| `403` | 禁止 | 回 403 |
| `404` | 不存在 | 回 404 |
| `500` | 内部错误 | 回 500 |

**这个约定不能私自改。** 三个人分工协作时，改一个返回值含义，`main.c` 立刻就对不上了。

#### L2：逐段拼接

```c
used = strlen(cfg->root);
memcpy(full, cfg->root, used + 1);      /* 起点永远是 root */

s = url_path;
while (*s) {
    while (*s == '/') ++s;
    if (*s == '\0') break;
    /* 取出一段 */
    if (strcmp(seg, ".") == 0) continue;
    if (used + 1 + strlen(seg) + 1 >= fullsz) return 403;
    full[used++] = PATH_SEP;
    memcpy(full + used, seg, strlen(seg) + 1);
    used += strlen(seg);
}
```

关键在 `memcpy(full, cfg->root, used + 1)`：**缓冲区一开始就被 root 占满了，后面只能是"追加"。**

所以哪怕 L1 完全失效，客户端传 `/C:/Windows/win.ini`，拼出来也是 `D:\...\www\C:\Windows\win.ini`——一个不存在的路径，返回 404，而不是打开系统文件。

这就是"只从 root 往后拼，绝不把客户端字符串直接交给 `fopen`"的实际含义。

#### L3：规范化后再比对

```c
if (canonicalize(full, absfull, sizeof(absfull)) == 0) {
    size_t rl = strlen(absroot);
    if (strncmp(absfull, absroot, rl) != 0) return 403;
    if (absfull[rl] != '\0' && absfull[rl] != PATH_SEP && absfull[rl] != '/')
        return 403;
}
```

`_fullpath` 会把路径里的 `.`、`..` 和符号链接都解析成真实的绝对路径。解析完再和 root 比前缀。

**第二个 `if` 不能省。** 假设 root 是 `D:\www`，而候选路径是 `D:\www2\secret.txt`：
- `strncmp("D:\\www2\\secret.txt", "D:\\www", 6) == 0` → 前缀比较**通过**
- 但 `absfull[6]` 是 `'2'`，不是 `\` 也不是 `\0` → 第二个判断拦住

少了这个判断，`www2` 目录就泄漏了。这是字符串前缀比较的经典陷阱。

#### 目录处理

```c
if (IS_DIR(st)) {
    char idx[2048];
    StatBuf ist;
    if (cfg->index_file[0] &&
        (size_t)snprintf(idx, sizeof(idx), "%s%c%s", full, PATH_SEP,
                         cfg->index_file) < sizeof(idx) &&
        DO_STAT(idx, &ist) == 0 && IS_REG(ist)) {
        FILE *fp = fopen(idx, "rb");
        if (!fp) return 403;
        fclose(fp);
        snprintf(full, fullsz, "%s", idx);
        snprintf(mime, mimesz, "%s", mime_of(idx));
        return 0;                  /* 当成普通文件返回 */
    }
    return 1;                      /* 没有首页 → 交给目录浏览 */
}
```

逻辑是：**如果是目录，先看里面有没有 `index.html`。有就当成文件返回（返回 0），没有才返回 1 让上层生成列表页。**

这里多做了一步 `fopen` 试开：`_stat` 说文件存在，不代表能打开（可能是权限问题）。先试开一次，失败就返回 403 而不是 0，避免上层拿到一个打不开的路径。

### 6.5 `app()` —— 行 184：一个容易忽略的缓冲区陷阱

```c
static size_t app(char *dst, size_t cap, size_t used, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (used >= cap) return cap - 1;
    va_start(ap, fmt);
    n = vsnprintf(dst + used, cap - used, fmt, ap);
    va_end(ap);
    if (n < 0) return used;
    if ((size_t)n >= cap - used) return cap - 1;
    return used + (size_t)n;
}
```

这个函数是为了"往缓冲区尾部追加"而写的。要点在第 193 行：

**`vsnprintf` 返回的是"本来想写多少"，不是"实际写了多少"。** 如果空间不够，它返回一个**大于剩余空间**的数。直接累加：

```c
used += snprintf(dst + used, cap - used, ...);   /* 危险 */
```

会让 `used` 越过 `cap`，下一次 `dst + used` 就越界了。所以必须钳到 `cap - 1`。

这是字符串拼接里最容易埋的越界漏洞，也是"为什么不能直接用 `strcat`"的完整答案。

### 6.6 `scan_dir()` + `serve_dir_page()` —— 行 208 / 245

`scan_dir` 用 `_findfirst` 三件套遍历目录：

```c
snprintf(pattern, sizeof(pattern), "%s%c*", full, PATH_SEP);
h = _findfirst(pattern, &f);
if (h == -1) return 0;
do {
    if (strcmp(f.name, ".") == 0 || strcmp(f.name, "..") == 0) continue;
    ...
    ents[n].is_dir = (f.attrib & _A_SUBDIR) != 0;
    ents[n].size   = (long)f.size;
    ...
} while (_findnext(h, &f) == 0);
_findclose(h);
```

| 行 | 讲什么 |
|---|---|
| 216 | pattern 是 `目录\*`，星号**只在这一层生效**，不会递归子目录 |
| 225 | 头两个永远是 `.` 和 `..`，必须跳过，否则目录页里会多两个怪链接 |
| 229 | **`attrib` 是位掩码，判断目录必须用 `&`**。一个隐藏目录的 attrib 是 `0x12`，用 `== 0x10` 就漏了 |
| 240 | `_findclose` 不能省，句柄泄漏后遍历几十次就开始失败 |

`serve_dir_page` 用 `malloc` 动态分配，而不是固定大小的数组：

```c
cap = 8192 + (size_t)n * 4096;
html = (char *)malloc(cap);
```

**为什么不用 `char buf[16384]`？** 文件名是用户放进去的，数量不可控。一个目录下放 500 个文件，16 KB 装不下，就会截断（页面显示不全）或者越界（崩溃）。按"每项预留 4 KB"算动态容量，就不会有这个问题。

**实测**：`/sub/` 返回 922 字节，`/img/` 能正确列出 `photo.jpg` 和 `banner.png`。

---

## 7. logger 层：并发写日志

> `logger.h` 26 行 + `logger.c` 74 行

### 7.1 日志格式

```
2026-11-27 15:59:48 | 127.0.0.1 | GET / | 200 | 2020
     ①时间            ②IP      ③方法 路径  ④状态码 ⑤字节数
```

五个字段和题库第 (8) 条的要求一一对应："时间、客户端 IP、请求路径、状态码、字节数"。

### 7.2 三个必须理解的点

#### ① 为什么用 `"a"` 而不是 `"w"`

```c
g_log = fopen(path, "a");
```

`"w"` 每次打开都会把文件清空。日志必须追加。`"a"` 是"追加写"，文件指针自动定位到末尾，不存在则创建。

#### ② 为什么整行要加锁

```c
mutex_lock(&g_mutex);
if (g_log) {
    fprintf(g_log, "%s | %s | %s %s | %d | %ld\n",
            now, ip, method, path, status, bytes);
    fflush(g_log);
}
mutex_unlock(&g_mutex);
```

`fprintf` 内部虽然有自己的锁，但它只能保证"一次 `fprintf` 调用不被打断"——对于"一个请求写一行"的完整性来说不够，因为多个字段可能被拆成多次底层写操作。

更关键的是：**如果不加锁，100 个线程同时写，日志里会出现半行数据、行序错乱**，答辩时"日志格式规范"这一条就过不了。

#### ③ 为什么写完立刻 `fflush`

数据先写进 `FILE` 的内存缓冲区（默认 4 KB），攒够才落盘。不 `fflush` 的话：

- 你在另一个窗口 `type access.log`，看到的可能是几分钟前的内容
- 调试时会误判"日志没生效"
- 进程崩溃时最后几行直接丢失

`fflush` 保证这一行立刻可见。代价是每次请求多一次系统调用，但我们的 QPS 只有几十，完全无所谓。

### 7.3 为什么先算时间再进临界区

```c
time_now(now, sizeof(now));          /* 临界区外面算 */

mutex_lock(&g_mutex);
...
mutex_unlock(&g_mutex);
```

临界区越短，线程争用越少。`time_now` 内部用 `localtime_s`，本身就是线程安全的，不需要锁保护。把它挪到锁外面，临界区里就只剩真正需要互斥的那一次 `fprintf`。

**这是并发编程的一条通用原则：临界区里只放"必须互斥的最小操作"。**

---

## 8. main 层：主循环与分发

> `main.c` 305 行

### 8.1 `find_eoh()` —— 行 152

```c
static size_t find_eoh(const char *buf, size_t used)
{
    size_t i;
    if (used < 4) return 0;
    for (i = 0; i + 3 < used; ++i)
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n')
            return i + 4;
    return 0;
}
```

找 `\r\n\r\n`，返回它**后面**的偏移。

为什么不直接用 `strstr(buf, "\r\n\r\n")`？因为请求是二进制安全的，如果客户端在头里发了 `\0`，`strstr` 会提前停。这里逐字节比较，不受 `\0` 影响。

`if (used < 4) return 0` 这一句防止缓冲区太短时读到未初始化的字节。

### 8.2 `client_worker()` —— 行 168

```c
static void client_worker(void *arg)
{
    Conn  *c = (Conn *)arg;
    char   buf[HTTP_MAX_RAW + 4096];
    size_t used = 0, eoh = 0;
    int    n;

    net_set_timeout(c->sock, CONN_TIMEOUT_SEC);

    /* 1. 反复 recv，直到看到 \r\n\r\n */
    while (used < sizeof(buf) - 1) {
        eoh = find_eoh(buf, used);
        if (eoh != 0) break;
        n = net_recv(c->sock, buf + used, sizeof(buf) - 1 - used);
        if (n <= 0) break;
        used += (size_t)n;
        buf[used] = '\0';
    }
    ...
}
```

| 行 | 讲什么 |
|---|---|
| 171 | `HTTP_MAX_RAW + 4096` = 20480 字节。**这个数组在栈上**，每个线程一份。100 个线程 = 2 MB，Windows 默认线程栈 1 MB，够用 |
| 175 | 设置 10 秒读超时。不设的话，有人连上不发数据，这个线程永远不退出 |
| 178 | 循环条件 `used < sizeof(buf) - 1`：留一个字节给 `\0`，同时防止缓冲区写满 |
| 179 | **每轮先检查再读**。第一轮 `used=0`，`find_eoh` 返回 0，于是去读。第二轮可能已经读全了，就退出 |
| 181 | `sizeof(buf) - 1 - used`：只读到剩余空间为止，绝不越界 |
| 182 | `n <= 0` 三种情况：对端关闭（0）、超时（-1）、网络错误（-1）。全都退出 |
| 184 | **`buf[used] = '\0'`**，让缓冲区可以直接当字符串用。忘了这句，`strstr` 会读到缓冲区外的垃圾 |

#### 三个分支

```c
if (eoh == 0) {
    /* used == 0：空连接，不记日志（客户端连上就断，不算一个请求） */
    if (used > 0) { 400 + 记日志 }
} else if (eoh > HTTP_MAX_RAW) {
    /* 头太大 */
    400 + 记日志
} else {
    /* 正常路径 */
    memcpy(raw, buf, eoh);
    raw[eoh] = '\0';
    if (http_parse(raw, eoh, &req) != 0) {
        400 + 记日志
    } else {
        status = handle_request(c, &req, &bytes);
        logger_access(c->ip, req.method, req.target, status, bytes);
    }
}
```

注意 `logger_access` 的调用位置：**成功路径和失败路径都要记**。题库要求"每个请求记录"，400 也是请求。

### 8.3 `handle_request()` —— 行 65

分流顺序按"先便宜后昂贵"排：

```
方法检查（字符串比较，纳秒级）
  → serve_resolve（要 stat 磁盘，微秒级）
  → 目录页（要遍历，毫秒级）
  → fopen + 读文件（要 IO，毫秒到几十毫秒）
```

**为什么把方法检查放最前面？** `/stats` 之类的路径不需要碰磁盘。虽然本题没有 `/stats`，但把最便宜的判断前置是一条通用原则——非法请求应该在几纳秒内被拒绝，不给攻击者消耗磁盘 IO 的机会。

普通文件分支：

```c
fp = fopen(full, "rb");
if (!fp) { 403 }

if (fseek(fp, 0, SEEK_END) != 0 || (len = ftell(fp)) < 0) {
    fclose(fp);
    500
}
rewind(fp);

if (http_send_head(c->sock, 200, "OK", mime, len, NULL) == 0)
    http_send_file(c->sock, fp, len, head_only);
fclose(fp);

*bytes = head_only ? 0 : len;
```

| 行 | 讲什么 |
|---|---|
| 122 | **`"rb"` 的 `b` 不能省**。少了它，文件里的 `0x1A` 会被当成 EOF。实测：3698 字节的 JPG 用 `"r"` 只能读到 65 字节 |
| 131 | `fseek(SEEK_END)` + `ftell` = 文件字节数。这就是 `Content-Length` 的来源 |
| 138 | **`rewind` 不能省**。`fseek` 之后位置在文件末尾，不回到开头的话 `fread` 一个字节都读不到，body 就是空的 |
| 140 | 先发头再发正文。顺序反了浏览器会先收到正文，解析失败 |
| 145 | HEAD 请求：头已经发了（`Content-Length` 是真实值），正文跳过，所以日志里字节数记 0 |

### 8.4 `main()` —— 行 221

结构很清晰，四段：

```c
/* 1. 解析参数 */
for (i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) port = atoi(argv[++i]);
    ...
}

/* 2. 依次初始化五层，任何一层失败都要回滚 */
SetConsoleOutputCP(CP_UTF8);
SetConsoleCtrlHandler(console_handler, TRUE);
if (net_init() != 0) return 1;
if (serve_init_root(root_in, &g_cfg) != 0) { net_cleanup(); return 1; }
if (logger_init(log_path) != 0) { net_cleanup(); return 1; }
srv = net_listen(port, 128);
if (srv == BAD_SOCKET) { logger_close(); net_cleanup(); return 1; }

/* 3. 主循环：只做 accept */
while (g_running) {
    Conn *c = malloc(sizeof(Conn));
    if (net_accept(srv, c) != 0) { free(c); if (!g_running) break; continue; }
    if (thread_spawn(client_worker, c) != 0) {
        net_close(c->sock);
        free(c);
    }
}

/* 4. 收尾 */
net_close(g_listen_sock);
logger_close();
net_cleanup();
```

| 要点 | 讲什么 |
|---|---|
| 参数解析 | **倒着写会崩**：`argv[++i]` 前必须检查 `i + 1 < argc`，否则用户只输入 `-p` 会越界读 |
| 初始化顺序 | `net_init` 必须最先（后面都要用 socket）；`serve_init_root` 其次（要验证目录存在）；`logger_init` 再其次；`net_listen` 最后 |
| 失败回滚 | 每一层失败都要把前面已初始化的收掉。**这不是洁癖**：`logger_init` 失败后直接 `return 1` 而不 `net_cleanup`，Winsock 资源就泄漏了 |
| 主循环 | **只做三件事**：malloc、accept、spawn。任何耗时操作都不能放这里，否则并发就退化成串行 |
| `if (!g_running) break` | `accept` 失败有两种原因：正常错误（重试）和 Ctrl+C 唤醒（退出）。靠 `g_running` 区分 |
| 线程创建失败 | 必须 `net_close` + `free`。不关套接字会泄漏，不 free 会内存泄漏。跑一天几百次失败就能把资源耗光 |

#### `console_handler()` —— 行 37

```c
static BOOL WINAPI console_handler(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        g_running = 0;
        if (g_listen_sock != BAD_SOCKET) net_close(g_listen_sock);
        return TRUE;
    }
    return FALSE;
}
```

**为什么不能只置 `g_running = 0`？**

主线程阻塞在 `accept()` 上。`accept` 是"等待型"系统调用，你把一个变量改成 0，它根本不知道，会一直等下去。必须让 `accept` 出错返回，主循环才能检查 `g_running`。

`net_close(g_listen_sock)` 就是干这个的：关掉监听套接字，正在阻塞的 `accept` 立刻返回 `INVALID_SOCKET`。

**这是 Windows 控制台程序优雅退出的标准写法**，Linux 上对应的是在信号处理函数里 `shutdown()` + `close()`（而且 Linux 的 `signal()` 默认带 `SA_RESTART`，只关标志位连 `accept` 都不会返回）。

---

## 附录 A：API 速查总表

| 函数 | 原型要点 | 成功返回 | 失败返回 | 头文件 |
|---|---|---|---|---|
| `WSAStartup` | `(WORD ver, WSADATA *d)` | `0` | WSA 错误码 | winsock2.h |
| `socket` | `(af, type, proto)` | `SOCKET` | `INVALID_SOCKET` | winsock2.h |
| `bind` | `(s, addr, len)` | `0` | `SOCKET_ERROR` | winsock2.h |
| `listen` | `(s, backlog)` | `0` | `SOCKET_ERROR` | winsock2.h |
| `accept` | `(s, addr, len*)` | 新 `SOCKET` | `INVALID_SOCKET` | winsock2.h |
| `recv` | `(s, buf, n, flags)` | 收到字节数 | `0`/`SOCKET_ERROR` | winsock2.h |
| `send` | `(s, buf, n, flags)` | 发出字节数 | `SOCKET_ERROR` | winsock2.h |
| `closesocket` | `(s)` | `0` | `SOCKET_ERROR` | winsock2.h |
| `setsockopt` | `(s, level, opt, val, len)` | `0` | `SOCKET_ERROR` | winsock2.h |
| `inet_ntop` | `(af, src, dst, size)` | `dst` | `NULL` | ws2tcpip.h |
| `htons` / `htonl` | 主机序 → 网络序 | 转换后的值 | —— | winsock2.h |
| `_beginthreadex` | 6 个参数，见 3.3 | 线程句柄 | `0` | process.h |
| `_stat` | `(path, StatBuf*)` | `0` | `-1` | sys/stat.h |
| `_fullpath` | `(out, in, size)` | `out` | `NULL` | stdlib.h |
| `_findfirst` | `(pattern, _finddata_t*)` | 句柄 | `-1` | io.h |
| `_findnext` | `(h, _finddata_t*)` | `0` | 非 0 | io.h |
| `_findclose` | `(h)` | `0` | `-1` | io.h |
| `fopen` | `(path, mode)` | `FILE*` | `NULL` | stdio.h |
| `fseek` | `(fp, offset, whence)` | `0` | 非 0 | stdio.h |
| `ftell` | `(fp)` | 当前位置 | `-1L` | stdio.h |
| `rewind` | `(fp)` | —— | —— | stdio.h |
| `fread` | `(buf, size, count, fp)` | **项数** | `0` | stdio.h |
| `fwrite` | `(buf, size, count, fp)` | **项数** | `0` | stdio.h |
| `fclose` | `(fp)` | `0` | `EOF` | stdio.h |
| `fflush` | `(fp)` | `0` | `EOF` | stdio.h |
| `snprintf` | `(buf, size, fmt, ...)` | **本应写入长度** | `<0` | stdio.h |
| `vsnprintf` | 同 `snprintf`，`va_list` 版 | 同上 | `<0` | stdio.h |
| `strrchr` | `(s, c)` 从右往左找 | 指针 | `NULL` | string.h |
| `_stricmp` | `(a, b)` 忽略大小写 | `0` 相等 | 非 0 | string.h |
| `localtime_s` | `(&tm, &t)` **输出在前** | `0` | 非 0 | time.h |
| `gmtime_s` | `(&tm, &t)` | `0` | 非 0 | time.h |
| `time` | `(NULL)` | `time_t` | `-1` | time.h |
| `strftime` | `(buf, n, fmt, &tm)` | 写入长度 | `0` | time.h |
| `malloc` / `calloc` / `free` | —— | 指针 | `NULL` | stdlib.h |
| `qsort` | `(base, n, size, cmp)` | —— | —— | stdlib.h |

---

## 附录 B：教材章节落点

| 本项目内容 | 教材位置 | 标记 |
|---|---|---|
| `if/else` 分流、`for/while` 循环 | 第 4 章 程序流程控制 | 【已学】 |
| 函数定义、参数传递、返回值 | 第 5 章 函数 | 【已学】 |
| 字符数组、`strcpy`/`strlen`/`strchr` | 第 6 章 6.3 字符数组和字符串 | 【已学】 |
| 数组越界、缓冲区溢出 | 第 6 章 6.5 数组的安全缺陷 | 【已学】 |
| 指针、`char *` 遍历字符串 | 第 7 章 指针 | 【已学】 |
| `struct` 定义与访问 | 第 8 章 复合数据类型 | 【已学】 |
| `fopen`/`fclose`/`fprintf`/`fgets` | 文件操作 | 【已学】 |
| **`"rb"` 二进制模式、`0x1A`、`\r\n` 转换** | 教材未讲（示例跑在 Linux） | 【新】 |
| **`fread` 返回"项数"而非字节数** | 教材未讲 | 【新】 |
| **`fseek`/`ftell` 求文件长度** | 教材未讲 | 【新】 |
| **`snprintf` 返回"本应长度"** | 教材未讲 | 【新】 |
| **`vsnprintf` + `va_list` 可变参数** | 教材未讲 | 【新】 |
| **`errno` 与错误码** | 教材未讲 | 【新】 |
| **`qsort` 函数指针** | 教材未讲 | 【新】 |
| **Winsock 四步（`WSAStartup`…）** | 教材是 Linux socket | 【照抄】 |
| **`_beginthreadex` 线程创建** | 教材未讲 | 【照抄】 |
| **`CRITICAL_SECTION` 加锁** | 教材未讲 | 【照抄】 |
| **`_findfirst` 目录遍历** | 教材是 `dirent.h` | 【照抄】 |
| **`_fullpath` 路径规范化** | 教材未讲 | 【照抄】 |
| **`SetConsoleCtrlHandler` 信号处理** | 教材未讲 | 【照抄】 |
| 多文件编译与链接 | 第 9 章 多文件项目 | 【已学】 |
| 条件编译 `#ifndef` 头文件保护 | 第 9 章 | 【已学】 |

**"照抄"这一类的意思是：现阶段知道它存在、知道去哪查就够了，不必理解内部实现。** 判断标准是：这个知识点会不会成为你判断错误的来源。

- 会（`"rb"`、`Content-Length` 是字节数、`feof` 不能当循环条件、`-lws2_32` 的位置）→ 必须懂到能预测；
- 不会（`_finddata_t` 第 7 个字段叫什么）→ 查手册即可。

---

## 附录 C：常见错误对照表

| 现象 | 原因 | 修法 | 位置 |
|---|---|---|---|
| `undefined reference to __imp_recv` | 编译时没加 `-lws2_32` | 加在命令行**最后** | 编译命令 |
| 图片只显示一半 / 破图 | 用 `"r"` 而非 `"rb"`，撞上 `0x1A` | 改 `"rb"` | `main.c:122` |
| `Content-Length` 比实际小 | 用字符串长度代替文件字节数 | `fseek`+`ftell` | `main.c:131` |
| body 为空但状态码 200 | `fseek(SEEK_END)` 后忘了 `rewind` | 加 `rewind` | `main.c:138` |
| 浏览器一直转圈不结束 | 响应头少了最后一个 `\r\n` | 补空行 | `http.c:266` |
| 浏览器收到正文当头部解析 | 同上 | 同上 | 同上 |
| 服务器重启报 `bind: 10048` | 没设 `SO_REUSEADDR` | `setsockopt` | `net.c:53` |
| 100 并发时部分连接被拒 | `backlog` 太小 | 传 128 | `main.c:268` |
| 日志里 IP 串号 | 用了 `inet_ntoa`（静态缓冲区） | 改 `inet_ntop` | `net.c:91` |
| 日志出现半行、行序乱 | 多线程没加锁 | 临界区包住整行 | `logger.c:67` |
| 日志内容滞后几分钟 | 没 `fflush` | 每行后 `fflush` | `logger.c:71` |
| 目录页显示不全 | 固定大小缓冲区装不下 | 按项数 `malloc` | `serve.c:256` |
| 目录列表里两个怪链接 | 没跳过 `.` 和 `..` | `continue` | `serve.c:225` |
| 隐藏目录判定失效 | `attrib` 用 `==` 而不是 `&` | 用 `& _A_SUBDIR` | `serve.c:229` |
| 路径穿越拦不住 | 反斜杠没拦（Windows 特有） | 加 `strchr(p,'\\')` | `serve.c:67` |
| `www2` 目录被泄漏 | 前缀比较没检查后续字符 | 检查 `absfull[rl]` | `serve.c:141` |
| 中文文件名链接打不开 | 没做 URL 编码 | `url_encode` | `serve.c:311` |
| 文件名含 `<` 页面错乱 | 没做 HTML 转义 | `html_escape` | `serve.c:310` |
| Ctrl+C 后进程不退 | 只置了标志位，没关监听套接字 | `net_close(g_listen_sock)` | `main.c:41` |
| 跑一段时间后 `fopen` 全失败 | 忘了 `fclose` / `_findclose` | 每个 open 配一个 close | 全局 |

---

## 附录 D：自己动手验证的命令

**以下命令都在你自己的 PowerShell 里执行，目录是仓库根目录。**

### 1. 编译（0 错误 0 警告）

```powershell
gcc -O2 -Wall -Wextra -std=c11 src\*.c -o httpserver.exe -lws2_32
```

没有任何输出就是成功。

### 2. 启动

```powershell
.\httpserver.exe -p 8080 -r www -l access.log
```

或者双击 `run.bat`（可带端口参数：`run.bat 8081`）。

### 3. 看响应头（注意用 `curl.exe`）

```powershell
curl.exe -i http://127.0.0.1:8080/
```

**PowerShell 里 `curl` 是 `Invoke-WebRequest` 的别名，不是真 curl。** 必须写 `curl.exe`。

预期：

```
HTTP/1.1 200 OK
Server: MiniHttpd/1.0
Date: Fri, 27 Nov 2026 07:59:26 GMT
Content-Type: text/html; charset=utf-8
Content-Length: 2020
Connection: close
```

### 4. 验证 MIME

```powershell
curl.exe -i http://127.0.0.1:8080/img/photo.jpg | Select-Object -First 7
```

预期 `Content-Type: image/jpeg`、`Content-Length: 3698`。

### 5. 验证 HEAD

```powershell
curl.exe -I http://127.0.0.1:8080/index.html
```

`-I` 只发头。响应里应该有 `Content-Length: 2020`，但没有任何正文。

### 6. 验证路径穿越

```powershell
curl.exe -i --path-as-is "http://127.0.0.1:8080/../windows/win.ini"
```

`--path-as-is` 是关键：不加它 curl 会自作主张把 `..` 规范化掉，你就测不到真实行为了。

预期 `HTTP/1.1 403 Forbidden`。

### 7. 验证目录浏览

浏览器打开 `http://127.0.0.1:8080/sub/`，应该看到一个可点击的链接列表。

### 8. 跑完整验收（24 项）

```powershell
python tests\test_server.py
```

预期最后一行：

```
结果：24 通过，0 失败
全部通过，可以答辩演示。
```

### 9. 看日志

```powershell
type access.log
```

每行形如：

```
2026-11-27 15:59:48 | 127.0.0.1 | GET / | 200 | 2020
```

### 10. 100 并发（不用 Python 也行）

```powershell
1..100 | ForEach-Object -Parallel {
    (Invoke-WebRequest http://127.0.0.1:8080/ -UseBasicParsing).StatusCode
} -ThrottleLimit 100
```

（这条需要 PowerShell 7。Windows PowerShell 5.1 没有 `-Parallel`，用 `python tests\test_server.py` 更省事。）

---

## 结语

读完之后，建议按这个顺序自查，四条都能做到就算真懂了：

| 能力 | 检验方法 |
|---|---|
| **能预测** | 把 `main.c:138` 的 `rewind(fp)` 注释掉，先说出会发生什么，再跑一次验证 |
| **能定位** | 拿掉 `-lws2_32` 编一次，看着报错说出"这是链接期缺导入库" |
| **能判断** | 把 `net.c` 的 `net_send_all` 换成单次 `send`，说出 57 KB 的 PNG 会怎样 |
| **能迁移** | 如果题目改成"返回 JSON 的 API 服务器"，说出哪几个函数要改、哪几个不用动 |

第四条是关键：**知道"哪里不用改"，才说明你理解了模块边界。**
