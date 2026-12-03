# 外部 API 参考：这一版到底调用了哪些函数

> 本文回答三个问题：**调用了什么**、**它属于哪个库**、**怎么用**。
> 所有结论都用 `objdump -p httpserver.exe` 的导入表验证过，不是凭记忆写的。
>
> 阅读顺序建议：先看第 1 节建立「三层依赖」的概念，再按需查后面的表。

---

## 1. 先分清两种「归属」

同一个函数，「归属」可以问两件事，答案不一样，混淆了就会在链接阶段卡住：

| 归属维度 | 回答的问题 | 出错时的表现 |
|---|---|---|
| **头文件**（`#include` 哪个 `.h`） | 编译器怎么知道它的声明 | `implicit declaration of function`（C99 起是警告，C11 严格模式是错误） |
| **链接库**（哪个 `.dll` / 要不要 `-l`） | 链接器去哪找它的实现 | `undefined reference to '__imp_xxx'` |

### 1.1 本项目 exe 的真实依赖（`objdump -p` 输出）

```
DLL Name: KERNEL32.dll
DLL Name: api-ms-win-crt-convert-l1-1-0.dll
DLL Name: api-ms-win-crt-environment-l1-1-0.dll
DLL Name: api-ms-win-crt-filesystem-l1-1-0.dll
DLL Name: api-ms-win-crt-heap-l1-1-0.dll
DLL Name: api-ms-win-crt-locale-l1-1-0.dll
DLL Name: api-ms-win-crt-math-l1-1-0.dll
DLL Name: api-ms-win-crt-private-l1-1-0.dll
DLL Name: api-ms-win-crt-runtime-l1-1-0.dll
DLL Name: api-ms-win-crt-stdio-l1-1-0.dll
DLL Name: api-ms-win-crt-string-l1-1-0.dll
DLL Name: api-ms-win-crt-time-l1-1-0.dll
DLL Name: api-ms-win-crt-utility-l1-1-0.dll
DLL Name: WS2_32.dll
```

`api-ms-win-crt-*` 是 Windows 10 之后引入的 **API set**，可以理解成「转发层」，
实际落地都在 `ucrtbase.dll`（Universal C Runtime，C 运行时库）。
所以整个项目的外部依赖只有三大块：

```
       你的代码（6 个 .c）
              │
   ┌──────────┼───────────┐
   ▼          ▼           ▼
 WS2_32    KERNEL32     UCRT
（网络）   （线程/控制台）（C 标准库 + MSVC 扩展）
   │          │           │
 需 -lws2_32  自动链接    自动链接
```

**只有 WS2_32 需要手工加 `-lws2_32`**，另外两个 gcc 默认就链上了。
这就是为什么漏写 `-lws2_32` 只会报 socket 相关的错，而 `printf` 从来不出问题。

### 1.2 数量统计

| 归属 | 函数个数 | 本项目用在哪 |
|---|---|---|
| WS2_32（Winsock 2） | **14** | 全部集中在 `net.c` |
| KERNEL32（同步 + 控制台） | **7** | `logger.c`（锁）、`common.c`（关句柄）、`main.c`（控制台） |
| UCRT（C 运行时） | 约 **40** | 六个文件都有 |

一个值得注意的事实：**14 个网络 API 全部关在 `net.c` 一个文件里**，
另外五个文件没有任何一行 Winsock 调用。这不是巧合，是分层的结果——
`http.c` / `serve.c` / `main.c` 只认 `net_*` 这 8 个函数，不认 `send/recv`。

---

## 2. WS2_32：网络层的 14 个函数

链接：`-lws2_32`（**必须放在所有 `.c` 和 `-o` 之后**，GNU 链接器单遍扫描，写前面会被跳过）
头文件：`winsock2.h`（主）+ `ws2tcpip.h`（`inet_ntop`）

### 2.1 生命周期：两个必须成对的函数

#### `WSAStartup` — 启动 Winsock

```c
int WSAStartup(WORD wVersionRequested, LPWSADATA lpWSAData);
```

| 项 | 说明 |
|---|---|
| 作用 | 加载 `ws2_32.dll`，协商版本，初始化 Winsock 内部状态 |
| 参数 1 | 请求的版本，用 `MAKEWORD(2, 2)` 拼成 `0x0202`（高字节主版本、低字节次版本） |
| 参数 2 | 输出参数，填一个 `WSADATA` 结构体（本项目只当容器，不读字段） |
| 返回 | 0 成功；非 0 是错误码（如 10091 = 版本不支持） |
| **本项目** | `net.c:22`，在 `net_init()` 里，`main` 一开始就调 |

**为什么必须有它**：Windows 的 socket 实现在 DLL 里，不初始化就直接调 `socket()` 会返回
`WSANOTINITIALISED`。这一点和 Linux 不同——Linux 的 socket 是系统调用，没有初始化步骤。

**为什么用 `MAKEWORD` 而不是直接写 `0x0202`**：`MAKEWORD(a,b)` 展开成 `((WORD)((a)|((b)<<8)))`，
可读性更好，也不依赖你对小端的记忆。它是 `<windows.h>` 里的宏，不产生任何函数调用。

#### `WSACleanup` — 清理

```c
int WSACleanup(void);
```

| 项 | 说明 |
|---|---|
| 作用 | 释放 Winsock 占用的资源，与 `WSAStartup` 配对 |
| **本项目** | `net.c:32`，在 `net_cleanup()` 里 |

**必须成对的原因**：`WSAStartup` 内部维护一个引用计数，不成对会让 DLL 卸载不掉。
本项目用 `g_wsa_ok` 标志保证「只在初始化成功后才清理」，避免对未初始化的状态调 `WSACleanup`。

### 2.2 错误处理：一个函数管所有

#### `WSAGetLastError` — 取最近一次错误码

```c
int WSAGetLastError(void);
```

| 项 | 说明 |
|---|---|
| 作用 | 返回**当前线程**最近一次 Winsock 调用失败的错误码 |
| **本项目** | `net.c:23, 45, 63, 72`，每处失败分支都打印它 |

**这条最容易踩**：Winsock 的错误码**不在 `errno` 里**。用 `perror()` 或读 `errno` 得到的
是上一次 CRT 调用的错误，和 socket 无关。必须先 `WSAGetLastError()`，再格式化输出。

常见的几个值（答辩时可能被问）：

| 值 | 宏名 | 含义 |
|---|---|---|
| 10048 | `WSAEADDRINUSE` | 端口已被占用 |
| 10060 | `WSAETIMEDOUT` | 连接/接收超时 |
| 10054 | `WSAECONNRESET` | 对端强制关闭（浏览器关标签页常见） |
| 10038 | `WSAENOTSOCK` | 传了个不是套接字的值 |
| 10093 | `WSANOTINITIALISED` | 忘了 `WSAStartup` |

**线程局部性**：错误码是 per-thread 的，所以多线程里各线程互不干扰，不需要加锁。

### 2.3 建连接：四个函数一条固定流水线

```
socket()  →  setsockopt(可选)  →  bind()  →  listen()  →  accept()
建端点        设选项              绑地址      转监听       取连接
```

#### `socket` — 创建通信端点

```c
SOCKET socket(int af, int type, int protocol);
```

| 项 | 说明 |
|---|---|
| 参数 1 | `AF_INET` = IPv4 地址族 |
| 参数 2 | `SOCK_STREAM` = 流式（即 TCP，可靠、有序、面向连接） |
| 参数 3 | `IPPROTO_TCP` = 6；写 `0` 也可以，系统按前两个参数推断 |
| 返回 | 成功返回套接字句柄；失败返回 `INVALID_SOCKET` |
| **本项目** | `net.c:43` |

**这一行只是「建了一个空端点」**，还没有任何地址绑定，也没有开始监听。
括号里的三个参数像是「声明我要用哪种协议」，真正的动作在 `bind`。

**`INVALID_SOCKET` 的坑（全项目最容易错的一处）**：

```c
SOCKET s = socket(...);
if (s < 0) { ... }          /* ❌ 永远为假 */
if (s == INVALID_SOCKET) { ... }  /* ✅ 唯一正确写法 */
```

因为 `SOCKET` 在 64 位下是 `UINT_PTR`（**无符号** 8 字节），`INVALID_SOCKET` 的值是
`(SOCKET)(~0)`，即全 1 的 `0xFFFFFFFFFFFFFFFF`。无符号数跟 0 比「小于」永远是假，
所以错误分支永远进不去——程序看起来正常，实际在用一个无效句柄。

#### `setsockopt` — 设置套接字选项

```c
int setsockopt(SOCKET s, int level, int optname,
               const char *optval, int optlen);
```

| 项 | 说明 |
|---|---|
| 参数 2 | 选项所在的层，`SOL_SOCKET` = 套接字层通用选项 |
| 参数 3 | 具体选项 |
| 参数 4 | **值的地址**（不是值本身），TypeScript 里叫「传引用」 |
| 参数 5 | 值的字节数 |
| **本项目** | `net.c:53`（`SO_REUSEADDR`）、`net.c:102`（`SO_RCVTIMEO`） |

本项目用了两个选项，各有明确目的：

**① `SO_REUSEADDR`（`net.c:53`）—— 调试刚需**

服务器被 Ctrl+C 停掉后，端口会进入 `TIME_WAIT` 状态（约 2 分钟）。这段时间内重新 `bind`
同一端口会失败（`WSAEADDRINUSE`）。设了这个选项就允许复用，改代码→重编译→重启不用等两分钟。

```c
int on = 1;
setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
```

注意第 4 个参数的类型：**Windows 上是 `const char *`，Linux 上是 `void *`**。
这是两个平台函数签名不同的地方之一，跨平台代码要转换。

**② `SO_RCVTIMEO`（`net.c:102`）—— 防线程被占死**

如果客户端连上之后一个字节都不发，`recv` 会永久阻塞，那个线程就再也回不来了。
压测时几十个这样的连接就能把服务器拖死。

```c
DWORD ms = (DWORD)seconds * 1000;
setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
```

**这里参数类型又和 Linux 不同**：Windows 要一个 `DWORD` 毫秒数，Linux 要 `struct timeval`。
超时后 `recv` 返回 `SOCKET_ERROR`，`WSAGetLastError()` 为 `WSAETIMEDOUT`（10060）。

#### `bind` — 把地址和端口绑到套接字

```c
int bind(SOCKET s, const struct sockaddr *name, int namelen);
```

| 项 | 说明 |
|---|---|
| 参数 2 | 通用地址结构 `sockaddr*`，实际传 `sockaddr_in*` 再强制转换 |
| 参数 3 | 结构的字节数 |
| 返回 | 0 成功，`SOCKET_ERROR`（-1）失败 |
| **本项目** | `net.c:61` |

**为什么参数 2 要强制转换**：`bind` 设计成通用接口，能接 IPv4、IPv6、Unix 域套接字等
不同地址结构。C 没有继承和多态，只能用一个「通用指针 + 长度」来表达，靠调用方转换。
这是 C 里实现「多态」的经典手法。

**为什么必须先 `memset(&addr, 0, sizeof(addr))`**：`sockaddr_in` 有个 `sin_zero[8]` 填充字段，
协议要求全 0。不清零就是栈上的随机垃圾，某些系统会拒绝 `bind`。

**`INADDR_ANY`**：值是 0，意思是「本机所有网卡都监听」。想只允许本机访问就写
`inet_addr("127.0.0.1")`。本项目用 `INADDR_ANY`，所以局域网内其他机器也能连。

#### `listen` — 从「主动」变「被动」

```c
int listen(SOCKET s, int backlog);
```

| 项 | 说明 |
|---|---|
| 参数 2 | `backlog`：已完成三次握手、等待 `accept` 的连接队列上限 |
| **本项目** | `net.c:71`，传 **128** |

**`backlog` 不是「最大并发数」**——这是最容易被误解的参数。它是**等待队列长度**；
真正的并发数由线程数（或事件循环）决定。但队列太小会直接拒绝连接：
如果 `backlog` 是 5，第 6 个并发连接可能在握手阶段就被丢弃，压测时表现为「偶发连接失败」。

本项目 100 并发全部成功，`backlog=128` 是原因之一。

#### `accept` — 取出一个已建立的连接

```c
SOCKET accept(SOCKET s, struct sockaddr *addr, int *addrlen);
```

| 项 | 说明 |
|---|---|
| 返回 | **一个全新的套接字**，专门用于和这个客户端通信 |
| 参数 2/3 | 「值-结果」参数：进去时告诉函数缓冲区多大，出来时改成实际写了多少 |
| 行为 | **阻塞**，队列空就一直等 |
| **本项目** | `net.c:83` |

**关键理解：`accept` 返回的是新套接字，原来的监听套接字继续监听。**
一个服务器能同时服务多个客户端，靠的就是这个机制——每个连接一个独立的套接字。

参数 3 必须是变量，不能直接写 `sizeof(peer)`：

```c
int len = (int)sizeof(peer);         /* 变量 */
cli = accept(srv, (struct sockaddr *)&peer, &len);   /* 传地址 */
```

因为函数要把「实际写入的字节数」写回给调用方，需要一块可写的内存。

### 2.4 收发：两个函数，两种坑

#### `recv` — 接收数据

```c
int recv(SOCKET s, char *buf, int len, int flags);
```

| 项 | 说明 |
|---|---|
| 参数 3 | 最多收多少字节。类型是 `int`，所以传 `size_t` 要显式转换（64 位下会截断警告） |
| 参数 4 | 标志位，不用就写 0（`MSG_PEEK` 表示「只看不取」） |
| 返回 | 实际收到的字节数；0 = 对端正常关闭；`SOCKET_ERROR`(-1) = 出错 |
| **本项目** | `net.c:108` |

**返回值必须是 `int` 不是 `char`**：`char` 范围 -128~127，收到 200 字节会变成负数，
被误判成「对端关闭」。这是很隐蔽的一类 bug。

**又一次调用不可能收完整个请求**：TCP 是字节流，没有消息边界。一个 HTTP 请求
（请求行 + 若干头）可能分多次到达。本项目的做法是循环 `recv` 直到遇到 `\r\n\r\n`
（见 `http.c` 的 `find_eoh`）。

#### `send` — 发送数据

```c
int send(SOCKET s, const char *buf, int len, int flags);
```

| 项 | 说明 |
|---|---|
| 返回 | **这次实际发出去多少字节**，可能小于请求的 `len` |
| **本项目** | `net.c:123`，在 `net_send_all` 的循环里 |

**这是网络编程第二大坑**：`send` 不保证一次发完。发一个 56 KB 的 PNG，可能只发出去 8 KB。
如果只调一次就当完成，客户端会一直等剩余数据——表现为「图片显示一半」「浏览器转圈」。

所以本项目包了一层 `net_send_all`：

```c
while (left > 0) {
    int chunk = (int)(left > 8192 ? 8192 : left);
    int sent  = (int)send(s, p, chunk, 0);
    if (sent <= 0) return -1;        /* 对端断开 */
    p    += sent;
    left -= (size_t)sent;
}
```

每次最多发 8192 字节：TCP 发送缓冲区通常就是这个量级，一次请求太大会被内核拆开，
分块发反而更容易控制进度和错误处理。

#### `closesocket` — 关闭套接字

```c
int closesocket(SOCKET s);
```

| 项 | 说明 |
|---|---|
| 作用 | 释放套接字，向对端发 FIN |
| **本项目** | `net.c:64, 73`（失败回滚）、`net.c:133`（`net_close` 里） |

**不能写成 `close`**：`close` 在 `<io.h>` 里关的是**文件描述符**，两者不是一回事。
Windows 把文件句柄和套接字句柄分成两套体系，混用会得到 `WSAENOTSOCK`。

### 2.5 字节序与地址转换：三个小函数

#### `htons` / `htonl` — 主机序转网络序

```c
u_short htons(u_short hostshort);   /* s = short，16 位，用于端口 */
u_long  htonl(u_long hostlong);     /* l = long，32 位，用于地址 */
```

| 项 | 说明 |
|---|---|
| 作用 | 把整数从「主机字节序」转成「网络字节序」（大端） |
| **本项目** | `htons` 在 `net.c:59`（端口）；`htonl` 在 `net.c:58`（`INADDR_ANY`） |

**x86 是小端，网络协议要求大端。** 不转会发生什么，有一个具体的数字：

```
端口 8080 = 0x1F90
不转换直接放进 sin_port（小端存储）→ 对端按大端解析 → 0x901F = 36895
```

服务器监听在 36895，你用 8080 怎么都连不上，而且没有任何报错——只是「连不上」。
这类 bug 极难查，因为服务器自己认为一切正常。

记忆法：**`s` 结尾管 16 位（端口），`l` 结尾管 32 位（地址），`n` 是 network，`h` 是 host。**

#### `inet_ntop` — 二进制地址转字符串

```c
const char *inet_ntop(int af, const void *src, char *dst, socklen_t size);
```

| 项 | 说明 |
|---|---|
| 参数 2 | 指向 4 字节（IPv4）地址的指针，即 `&peer.sin_addr` |
| 参数 3/4 | 输出缓冲区 + 它的容量 |
| 返回 | 成功返回 `dst`；失败返回 `NULL` |
| **本项目** | `net.c:91`，把客户端 IP 转成 `"127.0.0.1"` 存进 `Conn.ip`，供日志使用 |

**为什么不用 `inet_ntoa`**（老教程里常见）：它返回一个**静态缓冲区**的指针。
多线程同时调用时，第二个线程会把第一个线程的结果覆盖掉——日志里的 IP 会莫名变成
别人的地址，而且是偶发的，极难复现。

**规则：多线程程序里，凡是「返回静态缓冲区」的函数都不能用。**
同类的还有 `asctime`、`strtok`、`localtime`（所以本项目用 `localtime_s`）。

`inet_ntop` 由**调用方提供缓冲区**，天然线程安全。

---

## 3. KERNEL32 与线程：同步、控制台

链接：**不需要 `-l`**，gcc 默认链 kernel32。

### 3.1 线程：`_beginthreadex` + `CloseHandle`

> 这两个函数归属不同：`_beginthreadex` 属 **UCRT**（`<process.h>`），
> `CloseHandle` 属 **KERNEL32**。放在一起讲是因为它们配对使用——
> 一个创建线程、一个放弃句柄。

#### `_beginthreadex` — 创建线程

```c
uintptr_t _beginthreadex(void *security, unsigned stack_size,
                         unsigned (__stdcall *start)(void *),
                         void *arglist, unsigned initflag, unsigned *thrdaddr);
```

| 项 | 说明 |
|---|---|
| 归属 | **C 运行时（UCRT）**，不是 kernel32；声明在 `<process.h>` |
| 参数 3 | 线程入口，签名固定为 `unsigned __stdcall f(void *)` |
| 参数 5 | 0 = 立即运行；`CREATE_SUSPENDED` = 挂起 |
| 返回 | 句柄；**失败返回 0**（不是 -1，和多数 Windows API 不同） |
| **本项目** | `common.c:47`，包在 `thread_spawn()` 里 |

**为什么不用 `CreateThread`**：`CreateThread` 不初始化 C 运行库的「每线程数据」
（`errno`、`strtok` 的内部状态等）。如果线程里调 `printf` / `fopen` / `malloc`，
行为是未定义的——可能正常，也可能偶发乱码。

`_beginthreadex` 内部会先分配一份 CRT 线程数据，再调 `CreateThread`，
线程结束时自动清理。**只要线程里会碰 CRT 函数，就必须用它。**

**签名对不上的问题**：`_beginthreadex` 要求入口是 `unsigned __stdcall f(void *)`，
但业务代码更希望写 `void f(void *)`。所以本项目加了一个跳板函数：

```c
static unsigned __stdcall thread_thunk(void *p)   /* 系统要的形状 */
{
    ThreadCtx *ctx = (ThreadCtx *)p;
    thread_fn  fn  = ctx->fn;
    void      *arg = ctx->arg;
    free(ctx);        /* 参数已经取出来，立刻释放 */
    fn(arg);          /* 真正的业务函数，void (*)(void *) */
    return 0;
}
```

参数用 `malloc` 在堆上传递，因为线程可能在创建它的函数返回之后才真正开始跑，
栈上的局部变量那时已经失效。

#### `CloseHandle` — 关闭句柄

```c
BOOL CloseHandle(HANDLE hObject);
```

| 项 | 说明 |
|---|---|
| 作用 | 释放句柄引用。**不会终止线程** |
| **本项目** | `common.c:52` |

**这一行最容易误解**：`CloseHandle(线程句柄)` 不是「杀掉线程」，而是「我不要这个句柄了」。
效果是线程跑完后系统自动回收它的资源，主线程不用 `WaitForSingleObject` 等它——
这叫「分离线程」（detached thread）。

要真正终止线程，得有另外的机制（标志位 + 线程自己检查），本项目没做，
因为每个连接一个线程、执行完自然结束，不需要强制终止。

### 3.2 临界区：四个函数一套锁

```c
VOID InitializeCriticalSection(LPCRITICAL_SECTION lpcs);   /* 初始化 */
VOID EnterCriticalSection(LPCRITICAL_SECTION lpcs);        /* 加锁 */
VOID LeaveCriticalSection(LPCRITICAL_SECTION lpcs);        /* 解锁 */
VOID DeleteCriticalSection(LPCRITICAL_SECTION lpcs);       /* 销毁 */
```

| 项 | 说明 |
|---|---|
| 作用 | 保证同一时刻只有一个线程进入被保护的代码段 |
| 变量类型 | `CRITICAL_SECTION`（结构体，**不是指针**，传它的地址） |
| **本项目** | `logger.c:33`（init）、`logger.c:49/67`（lock）、`logger.c:52/73`（unlock）、`logger.c:53`（delete） |

**为什么日志要加锁**：`fprintf` 内部虽然有自己的锁，但保证不了「一次请求 = 完整一行」。
两个线程同时写，输出会交错成半行：

```
2026-12-01 10:00:01 | 127.0.0.12 7.0.0.1 | GET /index.html | 200 | 2020
                      ↑ 两个线程的输出粘在一起了
```

所以本项目把「取时间 + fprintf + fflush」整段包在临界区里。

**三个使用规则**：

1. `InitializeCriticalSection` 必须在任何 `Enter` 之前调用一次；
2. `Enter` 和 `Leave` 必须一一配对，中途 `return` 会导致死锁；
3. `Delete` 必须在所有线程都不再使用之后调用（本项目放在 `logger_close` 末尾）。

**为什么用临界区而不是互斥量（Mutex）**：临界区是**用户态**的，加锁失败时
只做几次自旋再进内核等待，开销比 Mutex（每次都要进内核）小得多。
适用范围：同一进程内的线程同步。跨进程才需要 Mutex。

### 3.3 控制台：两个函数

#### `SetConsoleOutputCP` — 设置输出代码页

```c
BOOL SetConsoleOutputCP(UINT wCodePageID);
```

| 项 | 说明 |
|---|---|
| 作用 | 改控制台输出用的字符编码 |
| 参数 | `CP_UTF8` = 65001 |
| **本项目** | `main.c:256` |

**为什么需要**：源码是 UTF-8，`printf("正在启动...")` 输出的是 UTF-8 字节，
但中文 Windows 的控制台默认代码页是 936（GBK）。不切换就会看到乱码。

注意它**只管输出**，输入编码是另一个函数（`SetConsoleCP`）。本项目不需要读控制台输入。

#### `SetConsoleCtrlHandler` — 注册 Ctrl+C 处理函数

```c
BOOL SetConsoleCtrlHandler(PHANDLER_ROUTINE handler, BOOL add);
```

| 项 | 说明 |
|---|---|
| 参数 1 | 回调函数，签名 `BOOL WINAPI f(DWORD type)` |
| 参数 2 | `TRUE` = 添加，`FALSE` = 移除 |
| **本项目** | `main.c:257` |

**为什么需要它**：主线程阻塞在 `accept()` 上。默认情况下 Ctrl+C 会直接杀掉进程，
连接线程来不及收尾，日志缓冲区里的内容会丢。

注册处理函数后，Ctrl+C 变成一次回调，可以「优雅退出」：

```c
static BOOL WINAPI console_handler(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        g_running = 0;
        if (g_listen_sock != INVALID_SOCKET) net_close(g_listen_sock);
        return TRUE;
    }
    return FALSE;
}
```

**这里有个隐蔽的坑：只置标志位是叫不醒 `accept` 的。** 主线程卡在 `accept` 里，
根本不会去检查 `g_running`。必须同时 `closesocket` 监听套接字，
让 `accept` 立刻返回错误，主循环才有机会看到标志位并退出。

（Linux 上同理，但 glibc 的 `signal()` 带 `SA_RESTART`，`accept` 会自动重启，
所以还得额外 `shutdown()`。Windows 这边没有 `SA_RESTART`，关掉套接字就够了。）

---

## 4. UCRT：C 运行时库

链接：**不需要 `-l`**，gcc 默认链。头文件就是标准的 `stdio.h` / `string.h` 等。

这部分是教材内容，只列**本项目用到的**和**值得注意的点**。

### 4.1 文件 I/O

| 函数 | 作用 | 本项目位置 | 注意 |
|---|---|---|---|
| `fopen` | 打开文件 | `serve.c:167`（试读）、`main.c:122`（发文件）、`logger.c:28` | **必须用 `"rb"`**，见下 |
| `fclose` | 关闭 | 同上 | 与 `fopen` 配对 |
| `fread` | 读二进制块 | `http.c:360` | 返回「项数」不是字节数 |
| `fseek` / `ftell` | 定位 / 求长度 | `main.c:131` | 求文件大小的标准手法 |
| `rewind` | 回到开头 | `main.c:138` | 求完长度必须回到 0，否则发出去的是空内容 |
| `fflush` | 强制落盘 | `logger.c:41,50,71` | 不刷新则日志延迟可见 |
| `fprintf` | 格式化写 | `logger.c` 多处 | 错误信息写 `stderr` |
| `printf` | 格式化到屏幕 | `main.c` 多处 | 启动横幅 |
| `snprintf` | 格式化到缓冲区（带长度） | 全项目 26 处 | **返回「本来想写多少」，可用于检测截断** |
| `vsnprintf` | 同上，接受 `va_list` | `serve.c:190` | 可变参数转发用 |

**`"rb"` 里 `b` 的必要性（本项目实测）**：同一个 3698 字节的 JPG，
用 `"r"` 只能读出 **65 字节**。原因是 Windows 的 CRT 在文本模式下把 `0x1A`（Ctrl+Z）
当文件结束标记——DOS 时代留下的行为。而 HTTP 头里写着 `Content-Length: 3698`，
浏览器收到 65 字节就报「图片损坏」。

### 4.2 字符串

| 函数 | 作用 | 注意 |
|---|---|---|
| `strlen` | 求长度 | 返回 `size_t`（无符号），和 `int` 混算会告警 |
| `strcmp` / `strncmp` | 比较 | 返回 0 表示相等（**不是 1**） |
| `strcpy` | 复制 | **无长度检查**，本项目只在确定目标够大时用 |
| `strchr` / `strrchr` | 找字符（首个/最后一个） | 返回指针，找不到返回 `NULL` |
| `strstr` | 找子串 | 用于找 `\r\n` |
| `strpbrk` | 找「任意一个字符」 | `serve.c:69` 检查非法字符集 |
| `strtol` | 字符串转长整数 | 带 `endptr` 可检测「有没有解析成功」 |
| `_stricmp` | 忽略大小写比较 | 通过 `str_caseeq` 宏调用，用于 HTTP 头名 |

**为什么 HTTP 头名要用 `_stricmp`**：RFC 7230 规定头名**不区分大小写**，
`Host:`、`host:`、`HOST:` 都是合法的同一个头。用 `strcmp` 会漏掉大部分请求。

**`_` 前缀的含义**：这些是 MSVC CRT 的「POSIX 兼容函数」。
微软为了避免和用户代码重名，给它们加了下划线前缀（`_stricmp` vs POSIX 的 `strcasecmp`）。
纯 POSIX 名在新版 MSVC 里会报「deprecated」。

### 4.3 内存

| 函数 | 作用 | 本项目位置 |
|---|---|---|
| `malloc` | 分配（不清零） | `common.c:40`（线程参数）、`http.c`、`serve.c:256`（目录页） |
| `calloc` | 分配 + 清零 | `serve.c:246`（`DirEnt` 数组） |
| `free` | 释放 | 11 处，与分配配对 |
| `memcpy` | 块复制 | `http.c`（拷贝请求原文） |
| `memset` | 块填充 | `net.c:56`（`sockaddr_in` 清零）、`http.c` |
| `qsort` | 排序 | `serve.c:240`（目录项排序） |

**`calloc` vs `malloc`**：目录页用 `calloc` 是必须的——`DirEnt` 数组里没被写到的字段
如果是垃圾值，后面拼 HTML 时会输出乱码。清零省掉了逐个初始化的代码。

**`qsort` 的比较函数签名**是 `int (*)(const void *, const void *)`，不能改成具体类型，
否则类型不匹配。本项目 `serve.c:200` 的 `ent_cmp` 就是这么写的。

### 4.4 时间

| 函数 | 作用 | 本项目位置 |
|---|---|---|
| `time` | 取当前时间戳（`time_t`） | `common.c:67,75` |
| `localtime_s` | 时间戳 → 本地时间结构 | `common.c:69`、`serve.c:45` |
| `gmtime_s` | 时间戳 → UTC 时间结构 | `common.c:77` |
| `strftime` | 时间结构 → 格式化字符串 | `common.c:70,80`、`serve.c:46` |

**为什么要两个不同的转换函数**：

- 日志给人看 → 本地时间（`localtime_s`）→ `2026-12-01 14:30:00`
- HTTP `Date:` 头给程序解析 → 必须是 GMT（`gmtime_s`）→ `Tue, 01 Dec 2026 06:30:00 GMT`

两者差 8 小时（中国时区）。如果把 `gmtime_s` 误写成 `localtime_s`，浏览器照样能打开网页，
但 `Date` 头会声称自己是 GMT 却给出本地时间——缓存和 `If-Modified-Since` 会算错。
**这类错误不会崩，只会「悄悄地不对」，最难查。**

**`_s` 后缀的函数参数顺序是反的**：

```c
localtime_s(&tmv, &t);   /* Windows：输出在前，输入在后 */
localtime_r(&t, &tmv);   /* POSIX：输入在前，输出在后 */
```

这是从 Linux 代码移植过来时最高频的编译错误。

### 4.5 目录与路径（MSVC 扩展）

| 函数 | 头文件 | 作用 | 本项目位置 |
|---|---|---|---|
| `_findfirst` | `<io.h>` | 开始遍历目录，返回句柄 | `serve.c:216` |
| `_findnext` | `<io.h>` | 取下一项 | `serve.c:237` |
| `_findclose` | `<io.h>` | 关闭遍历句柄 | `serve.c:239` |
| `_stat` | `<sys/stat.h>` | 取文件状态（类型/大小/时间） | `serve.c:53,145,153,232` |
| `_fullpath` | `<stdlib.h>` | 相对路径 → 绝对路径 | `serve.c:39` |

**`_findclose` 必须调**：不调就是句柄泄漏。每访问一次目录泄漏一个句柄，
压测几千次后 `_findfirst` 会开始失败，表现为「目录页打不开」，但没有任何报错。

**`_stat` 的第 2 个参数要传地址**（`&st`），因为函数要把结果写回去。
判断类型时用位掩码：

```c
(st.st_mode & _S_IFDIR) != 0   /* 是目录 */
(st.st_mode & _S_IFREG) != 0   /* 是普通文件 */
```

本项目把这两句包成 `IS_DIR` / `IS_REG` 宏——这是少数几个「值得保留的宏」，
因为表达式又长又容易把位名写错。

**`_fullpath(in, NULL, 0)`**：传 `NULL` 表示「你自己分配内存」。
本项目原来写 `_fullpath(in, buf[2048], ...)` 被 `_FORTIFY_SOURCE` 判为可能溢出而 abort，
改成 `NULL` 才通过。

---

## 5. 完整清单（一张表查完）

| # | 函数 | 归属 | 头文件 | 链接 | 项目位置 |
|---|---|---|---|---|---|
| 1 | `WSAStartup` | WS2_32 | winsock2.h | `-lws2_32` | net.c:22 |
| 2 | `WSACleanup` | WS2_32 | winsock2.h | 同上 | net.c:32 |
| 3 | `WSAGetLastError` | WS2_32 | winsock2.h | 同上 | net.c:23,45,63,72 |
| 4 | `socket` | WS2_32 | winsock2.h | 同上 | net.c:43 |
| 5 | `bind` | WS2_32 | winsock2.h | 同上 | net.c:61 |
| 6 | `listen` | WS2_32 | winsock2.h | 同上 | net.c:71 |
| 7 | `accept` | WS2_32 | winsock2.h | 同上 | net.c:83 |
| 8 | `recv` | WS2_32 | winsock2.h | 同上 | net.c:108 |
| 9 | `send` | WS2_32 | winsock2.h | 同上 | net.c:123 |
| 10 | `closesocket` | WS2_32 | winsock2.h | 同上 | net.c:64,73,133 |
| 11 | `setsockopt` | WS2_32 | winsock2.h | 同上 | net.c:53,102 |
| 12 | `htons` | WS2_32 | winsock2.h | 同上 | net.c:59 |
| 13 | `htonl` | WS2_32 | winsock2.h | 同上 | net.c:58 |
| 14 | `inet_ntop` | WS2_32 | ws2tcpip.h | 同上 | net.c:91 |
| 15 | `CloseHandle` | KERNEL32 | windows.h | 自动 | common.c:52 |
| 16 | `InitializeCriticalSection` | KERNEL32 | windows.h | 自动 | logger.c:33 |
| 17 | `EnterCriticalSection` | KERNEL32 | windows.h | 自动 | logger.c:49,67 |
| 18 | `LeaveCriticalSection` | KERNEL32 | windows.h | 自动 | logger.c:52,73 |
| 19 | `DeleteCriticalSection` | KERNEL32 | windows.h | 自动 | logger.c:53 |
| 20 | `SetConsoleOutputCP` | KERNEL32 | windows.h | 自动 | main.c:256 |
| 21 | `SetConsoleCtrlHandler` | KERNEL32 | windows.h | 自动 | main.c:257 |
| 22 | `_beginthreadex` | UCRT | process.h | 自动 | common.c:47 |
| 23 | `_stat` | UCRT | sys/stat.h | 自动 | serve.c:53,145,153,232 |
| 24 | `_fullpath` | UCRT | stdlib.h | 自动 | serve.c:39 |
| 25 | `_findfirst` | UCRT | io.h | 自动 | serve.c:216 |
| 26 | `_findnext` | UCRT | io.h | 自动 | serve.c:237 |
| 27 | `_findclose` | UCRT | io.h | 自动 | serve.c:239 |
| 28 | `localtime_s` | UCRT | time.h | 自动 | common.c:69, serve.c:45 |
| 29 | `gmtime_s` | UCRT | time.h | 自动 | common.c:77 |

其余 `snprintf` / `strcmp` / `malloc` / `fopen` 等标准库函数归属 UCRT，
位置分散在六个文件里，见第 4 节的分类表。

---

## 6. 答辩可能被问到的三个问题

**Q1：为什么只有 `-lws2_32`，别的库不用写？**

gcc 的默认链接集合里已经包含 `kernel32`、`ucrt`（以及 `msvcrt` 的兼容层），
所以 `printf`、`fopen`、`CreateThread` 这类函数不用额外指定。
Winsock 不在默认集合里，必须显式 `-lws2_32`。这不是「网络是特殊功能」，
纯粹是链接器的默认库清单没包含它。

**Q2：`-lws2_32` 为什么要放在命令最后？**

GNU 链接器是**单遍扫描**的：从左到右处理输入文件时，遇到未解析的符号就去**已经读过的**
库文件里找。库写在源文件前面，链接器那时还不知道有哪些符号要解析，库就被跳过了；
写在后面才能匹配上。

```bash
gcc ... src/*.c -o httpserver.exe -lws2_32     # ✅ 正确
gcc -lws2_32 ... src/*.c -o httpserver.exe     # ❌ undefined reference
```

**Q3：为什么网络代码全在 `net.c`，别的文件一行都没有？**

这是分层的结果，也是三个人能并行开发的前提：`http.c` / `serve.c` / `main.c` 只调
`net_send_all` / `net_recv` 这类语义明确的名字，不直接碰 `send` / `recv`。
好处有三个：

1. **换平台只改一个文件**——Linux 版只需重写 `net.c`（`socket_t` → `int`，
   `closesocket` → `close`，去掉 `WSAStartup`）；
2. **测试容易**——想验证 HTTP 解析，不用起真服务器，给 `http_parse` 一段字符串即可；
3. **分工清晰**——`net.c` 归 A，`http.c` 归 B，改一个不影响另一个。

代价是**多了一层函数调用**（`net_send_all` → `send`）。对这个项目来说可以忽略：
一次请求的数据量在 KB 级，多一层调用的开销远小于一次系统调用。

---

## 附：本文数据的获取方式

```bash
# 看依赖哪些 DLL
objdump -p httpserver.exe | grep "DLL Name"

# 看某个 DLL 里导入了哪些函数
objdump -p httpserver.exe | awk '/DLL Name: WS2_32/{f=1;next} /DLL Name:/{f=0} f'

# 只编译不链接，看单个模块引用了什么外部符号
gcc -c src/net.c -o net.o
nm net.o | grep ' U '          # U = undefined，即「需要别人提供」
```

这三条命令任何一条都可以现场演示，比口头说「我用了 socket API」有说服力。
