# 逐行精读教程 · A 模块：网络层、固定线程池与主控分发（`net.h` + `main.c`）

> **对应分工**：成员 A（对应题库第 (1)(7) 条 + 扩展项 3：TCP 监听、配置文件 `server.conf`、命令行参数、16 线程固定线程池、请求主控分发）
> **源码文件**：`src/net.h`（52 行）+ `src/main.c`（552 行），共 **604 行**。
> **阅读建议**：因为前面已经看懂了 `http.c` 和 `files.c`，这里你只需要重点理解 **TCP 监听套路** 和 **45 行固定线程池**，就能把整套服务器彻底贯通！

---

## 一、`src/net.h` 逐行精读（1～52 行）

| 真实行号 | 代码内容 / 作用详解 | 标记 |
|---|---|---|
| 1–8 | 文件头注释：交代 3 模块 1 对 1 的三人分工结构 | 【已学】 |
| 9–10 | `#ifndef NET_H` / `#define NET_H`：头文件防重复包含保护（与第 52 行配对） | 【已学】 |
| 12–14 | `#define WIN32_LEAN_AND_MEAN`：阻止 `<windows.h>` 自动引入旧版 `winsock.h`，避免与 `winsock2.h` 重定义冲突 | 【照抄】 |
| 17–22 | Windows 系统头文件（**顺序硬要求：`winsock2.h` 必须在 `windows.h` 之前！**）：`winsock2.h`/`ws2tcpip.h`（网络 API 与 `inet_ntop`）、`windows.h`（锁/信号量/控制台）、`process.h`（`_beginthreadex`）、`io.h`（`_findfirst`）、`sys/stat.h`（`_stat`） | 【照抄】 |
| 24–30 | C 标准库头文件：`stdio` / `stdlib` / `string` / `errno` / `stdint` / `time` / `ctype` | 【已学】 |
| 32 | `#define PATH_SEP '\\'`：Windows 路径分隔符反斜杠（字符字面量里需要写两个） | 【已学】 |
| 33–34 | `IS_DIR(st)` / `IS_REG(st)`：用位掩码判断 `_stat` 结果是目录还是普通文件（宏参数 `(st)` 必须加括号防优先级出错） | 【新】 |
| 35–36 | `str_caseeq(a, b)` / `str_ncaseeq(a, b, n)`：封装 `_stricmp`/`_strnicmp == 0`，返回 1 表示忽略大小写相等，避免把 `== 0` 写反 | 【已学】 |
| 39–42 | `Conn` 结构体：`SOCKET sock`（客户端套接字）+ `char ip[64]`（客户端 IP 字符串），用于放进线程池任务队列 | 【已学】 |
| 45–50 | 对外声明 4 个基础函数：`net_recv`、`net_send_all`、`time_now`、`time_http`（实现在 `main.c` 第 24～59 行，供 `http.c` 和 `files.c` 调用） | 【已学】 |
| 52 | `#endif /* NET_H */`：头文件保护结束 | 【已学】 |

---

## 二、`src/main.c` 逐行精读（1～552 行）

### 1. 头文件、常量与全局变量（9～19 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 9–11 | 包含 `net.h`、`http.h`、`files.h`，把三个模块串起来 | 【已学】 |
| 13–15 | 三个核心配置宏：`CONN_TIMEOUT_SEC = 10`（10 秒收发超时）、`POOL_THREADS = 16`（16 个常驻工作线程）、`QUEUE_CAP = 256`（环形队列最多暂存 256 个连接） | 【已学】 |
| 17 | `static FileServerConfig g_cfg;`：全局配置（存规范化后的网站根目录和默认首页） | 【已学】 |
| 18 | `static volatile int g_running = 1;`：**易错点！** `volatile` 告诉编译器“该变量会被 Ctrl+C 回调异步修改，每次循环都必须从内存重新读，不能优化成死循环” | 【新】 |
| 19 | `static SOCKET g_listen_sock = INVALID_SOCKET;`：保存监听套接字，方便 Ctrl+C 回调里关闭它以唤醒阻塞的 `accept()` | 【新】 |

---

### 2. 基础网络收发与时间格式化（24～59 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 24–28 | `net_recv()`：把最多读取字节数钳在 65536 以内并转成 `int`（Winsock `recv` 第 3 参数要求 `int`），返回实际收到字节数，`<= 0` 表示对端关闭、超时或出错 | 【新】 |
| 30–43 | `net_send_all()`：**网络编程必考！** TCP 是字节流，单次 `send()` 可能只发出一部分。用 `while (left > 0)` 每次最多发 `8192` 字节，指针 `p += sent`、剩余 `left -= sent`，直到全部发完返回 `0`；途中对端断开返回 `-1` | 【新】 |
| 45–51 | `time_now()`：用线程安全的 `localtime_s(&tmv, &t)` 格式化本地时间（`2026-12-05 15:30:00`），给访问日志用 | 【照抄】 |
| 53–59 | `time_http()`：用线程安全的 `gmtime_s(&tmv, &t)` 格式化 GMT 格林尼治时间（`Sat, 05 Dec 2026 07:30:00 GMT`），给 HTTP `Date:` 响应头用（与本地时间差 8 小时，符合 RFC 7231） | 【照抄】 |

---

### 3. TCP 监听与连接超时（64～102 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 64–74 | `create_listen_socket()`：调用 `socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)` 建 IPv4 TCP 套接字。**易错点**：Windows 下 `SOCKET` 是无符号数，**必须用 `== INVALID_SOCKET` 判失败**，不能写 `srv < 0`！ | 【照抄】/【新】 |
| 76 | `setsockopt(..., SO_REUSEADDR, ...)`：**调试刚需！** 允许端口处于 `TIME_WAIT` 时立即复用，避免重启服务器报 `bind` 错误码 `10048` | 【新】 |
| 78–81 | `memset(&addr, 0, sizeof(addr))` 清零地址结构；`INADDR_ANY` 监听本机所有网卡；`htons(port)` 把端口号从主机小端转成网络大端（不转 8080 会变成 36895！） | 【照抄】/【新】 |
| 83–94 | `bind()` 绑定端口、`listen(srv, backlog)` 开启监听队列（传 `128` 足够接住 100 并发握手）；失败时先 `closesocket(srv)` 再返回 `INVALID_SOCKET` | 【照抄】 |
| 97–102 | `set_socket_timeout()`：Windows 下 `SO_RCVTIMEO` 和 `SO_SNDTIMEO` 接收**毫秒数 `DWORD`**（Linux 用 `struct timeval`，这是两平台最大差异之一），同时防慢速读和慢速写把工作线程占死 | 【新】 |

---

### 4. 单连接 HTTP 请求处理流程（107～259 行）

#### `handle_request()`（107～202 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 107–115 | 接收连接 `c`、解析好的请求 `req` 和输出字节数指针 `*bytes`；`head_only = strcmp(req->method, "HEAD") == 0` 判断是否为 HEAD 请求 | 【已学】 |
| 117–123 | **第 1 关：方法检查**。既不是 `GET` 也不是 `HEAD` 时，调用 `http_send_error` 返回 `405` 并带上必选头 `"Allow: GET, HEAD\r\n"` | 【新】 |
| 125–144 | **扩展项 4：访问统计与 `/stats` 路由**。125 行先调 `stats_record(req->path)` 累加总请求数与路径次数；128 行若路径正好是 `"/stats"`，调 `stats_render_html()` 生成 Top10 网页，发 `200 OK` 头与正文（支持 HEAD），142 行 `free(html)` 后直接返回 `200` | 【新】 |
| 146 | **第 2 关：路径解析与安全防御**。调用 `files_resolve(&g_cfg, req->path, ...)`（注意传解码后的 `req->path`！） | 【新】 |
| 148–164 | **第 3 关：目录浏览（`rc == 1`）**。调用 `files_render_dir` 生成 HTML，算出 `strlen(html)`，先发 `200 OK` 头再发正文，162 行**务必 `free(html)`** 防内存泄漏 | 【已学】 |
| 166–178 | **第 4 关：错误处理（`rc != 0`）**。`403` 或 `404` 拼出带 `req->target` 原文的错误说明，调用 `http_send_error` 发送并返回对应状态码 | 【已学】 |
| 180–186 | **第 5 关：打开静态文件**。**必须用 `"rb"` 二进制模式**（Windows 文本模式 `"r"` 遇到 `0x1A` 会把 JPG 提前截断！） | 【新】 |
| 187–194 | `fseek(fp, 0, SEEK_END)` + `ftell(fp)` 精确求文件字节数；**第 194 行 `rewind(fp)` 绝不能漏**，否则指针留在文件末尾读出 0 字节！ | 【已学】 |
| 196–201 | 先发响应头 `http_send_head`，成功后再分块发文件 `http_send_file`；HEAD 请求日志字节数记 `0`；`fclose(fp)` 关闭文件并返回 `200` | 【已学】 |

#### `find_eoh()`、`recv_http_header()` 与 `handle_connection()`（204～259 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 204–213 | `find_eoh()`：扫描已收到的数据，找连续 4 字节 `\r\n\r\n`（请求头结束标志），找到返回头总长度 `i + 4`，没找齐返回 `0` | 【已学】 |
| 215–229 | `recv_http_header()`：循环调用 `net_recv` 把数据追加到 `buf + used`，每次收完补 `'\0'` 并调 `find_eoh()` 检查头是否收齐 | 【新】 |
| 231–237 | `handle_connection()`：栈上开 `buf[HTTP_MAX_RAW + 1]`（16 KB），先设 10 秒超时，再收完整请求头 | 【已学】 |
| 239–244 | 没收全头（`eoh == 0`）：如果 `used == 0`（对方连上秒断，如探活），静默关闭不记噪音日志；如果 `used > 0`（残缺或超 16 KB），回 `400` 并记日志 | 【新】 |
| 245–257 | 收全了头：截断到 `buf[eoh] = '\0'`，调 `http_parse()`；失败回 `400` 记日志；成功调 `handle_request()` 并调 `log_access()` 记录五字段日志 | 【已学】 |
| 258 | `closesocket(c->sock);`：短连接处理完毕立刻释放套接字 | 【照抄】 |

---

### 5. 16 线程固定线程池（264～349 行，核心加分亮点！）

> **零基础图解：环形数组队列 + 信号量是怎么配合的？**
> 想象一个 256 格的圆盘 `g_queue[256]`，主线程往 `g_q_tail` 格放任务，16 个工人从 `g_q_head` 格取任务：
> ```text
> [主线程 pool_push]                          [16 个工作线程 pool_pop]
>  1. 加锁 g_q_lock                             1. 等票 WaitForSingleObject(g_q_sem)（没票就睡！）
>  2. 队满(count>=256)→解锁回-1(发503)           2. 领到票醒来，加锁 g_q_lock
>  3. 放入 g_queue[tail]                        3. 取出 g_queue[head]
>  4. tail = (tail + 1) % 256; count++          4. head = (head + 1) % 256; count--
>  5. 解锁 g_q_lock                             5. 解锁 g_q_lock
>  6. 发一张票 ReleaseSemaphore(g_q_sem, 1)     6. 调用 handle_connection(&c) 办业务！
> ```
> **为什么叫“环形”队列？** 因为 `(tail + 1) % 256` 走到第 255 格后会绕回第 0 格，永远不用搬动数组元素，入队出队都是 $O(1)$！

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 264–270 | 线程池全部 7 个状态变量：环形数组 `g_queue[256]`、队头 `g_q_head`、队尾 `g_q_tail`、当前元素数 `g_q_count`、队列锁 `g_q_lock`、信号量 `g_q_sem`、16 个线程句柄 `g_workers[16]` | 【新】 |
| 272–286 | `pool_push()`：主线程入队。先锁 `g_q_lock` 检查队列是否满（满则解锁返回 `-1`）；未满就写入 `g_queue[g_q_tail]`、更新 `tail` 和 `count`、解锁，最后 `ReleaseSemaphore(g_q_sem, 1, NULL)` 唤醒一个空闲线程 | 【新】 |
| 288–303 | `pool_pop()`：工作线程出队。先在 `WaitForSingleObject(g_q_sem, INFINITE)` 零 CPU 休眠等票；醒来后加锁取走 `g_queue[g_q_head]` 返回 `1`；若队列已空且 `!g_running`（收到 Ctrl+C 停机信号）则返回 `0` 让线程优雅退出 | 【新】 |
| 305–313 | `pool_worker()`：16 个常驻线程的入口函数（`_beginthreadex` 固定要求 `unsigned __stdcall (void *)` 签名）。死循环 `while (pool_pop(&c)) handle_connection(&c);`，干完一单立刻领下一单 | 【新】/【照抄】 |
| 315–339 | `pool_init()`：初始化 `g_q_lock`，创建初始值 0、上限 `QUEUE_CAP + POOL_THREADS` 的信号量 `g_q_sem`，循环用 `_beginthreadex` 启动 16 个常驻线程并存下句柄；若中途启动失败则回滚已启动的线程 | 【新】 |
| 341–349 | `pool_shutdown()`：**优雅停机！** 一次性发 `POOL_THREADS`（16）张唤醒票叫醒所有正在睡觉的线程，用 `WaitForMultipleObjects(..., TRUE, 3000)` 最多等 3 秒让 16 个线程全部收尾退出，最后关闭线程句柄、信号量并销毁临界区 | 【新】 |

---

### 6. Ctrl+C 退出、配置文件加载（扩展项 3）与 `main()` 主函数（354～552 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 354–365 | `console_handler()`：收到 Ctrl+C 或 Ctrl+Break 时，把 `g_running = 0` **并立刻 `closesocket(g_listen_sock)`**（光改标志位叫不醒阻塞在 `accept()` 的主线程，关掉监听 socket 才会让 `accept()` 立刻返回错误跳出循环） | 【照抄】/【新】 |
| 367–375 | `usage()`：打印 `-c / -p / -r / -l / -h` 命令行帮助 | 【已学】 |
| 378–388 | `trim_spaces()`：跳过字符串开头空白/换行，再从末尾把空白/换行改成 `'\0'`，返回整理后的首地址 | 【已学】 |
| 391–420 | `load_config_file()`（**扩展项 3**）：`fopen(path, "r")` 逐行 `fgets` 读取配置文件；401–404 行截掉 `#` 注释；405–407 行按 `=` 原地 `\0` 切分出 `key` 和 `val` 并 `trim_spaces`；413–416 行忽略大小写识别 `port`/`root`/`index`/`log` 四项并写入输出参数 | 【已学】/【新】 |
| 422–453 | `main()` **第 1 遍 `argv` 扫描**：先设内置默认值，再专门找 `-h`（立即打印帮助退出）和 `-c <文件>`（记 `conf_explicit = 1`），随后调 `load_config_file()` 加载配置；若未传 `-c` 且默认 `server.conf` 不存在则静默用默认值，若显式传了 `-c` 但打不开则报错退出 | 【新】 |
| 455–474 | `main()` **第 2 遍 `argv` 扫描**：用 `-p / -r / -l` 覆盖配置文件中的对应项（严格实现 `默认值 < 配置文件 < 命令行参数`），最后校验端口必须在 `1 ~ 65535` 之间 | 【已学】 |
| 476–477 | `SetConsoleOutputCP(CP_UTF8)` 让 Windows 控制台正常显示中文不乱码；`SetConsoleCtrlHandler` 注册 Ctrl+C 回调 | 【照抄】 |
| 479–502 | **顺序初始化 + 逆序回滚**：`WSAStartup` → `files_init_root` → `log_init` → `stats_init` → `create_listen_socket` → `pool_init`。任何一步失败都按逆序清理前面已成功的资源再返回 `1` | 【新】 |
| 504–517 | 打印启动信息横幅（配置文件路径、端口、规范化根目录、默认首页、日志路径、`/stats` 入口、线程池参数）并 `fflush(stdout)` | 【已学】 |
| 519–540 | **主循环**：阻塞在 `accept()` 等连接；若失败且 `!g_running` 说明是 Ctrl+C 正常退出，`break`；否则用线程安全的 `inet_ntop()` 转出客户端 IP，调用 `pool_push(conn)` 投进队列；若队列满（返回 `-1`），当场回 `503 Service Unavailable`、记日志并关闭连接 | 【新】 |
| 542–551 | **按逆序优雅收尾**：关监听套接字 → `pool_shutdown()` 等 16 个工作线程全退出 → `stats_close()` 销毁统计锁 → `log_close()` 刷盘关日志 → `WSACleanup()` 卸载 Winsock → `return 0` | 【新】 |

---

## 三、组长抽查 / 答辩自测题（6 题，含参考答案）

1. **Q：16 个固定线程怎么抗住测试时 100 个并发请求的？**
   - **A**：靠三层接力：① `listen(srv, 128)` 内核队列先完成握手接住连接；② 主线程只做 `accept()` 和微秒级入队 `g_queue[256]`；③ 16 个常驻线程每单静态文件不到 1 毫秒，翻台 6~7 轮（总计约 0.1 秒）就把 100 个请求全处理完了，且避免了反复创建/销毁线程的开销。
2. **Q：`main.c:18` 的 `g_running` 为什么要加 `volatile`？按下 Ctrl+C 时只把 `g_running` 设为 0 为什么停不下来？**
   - **A**：`volatile` 防止编译器把 `while (g_running)` 优化成从寄存器读旧值的死循环；只置 0 停不下来是因为主线程正阻塞在 `accept()` 里，必须在 `console_handler` 里同时 `closesocket(g_listen_sock)` 让 `accept()` 立刻返回错误才能跳出循环。
3. **Q：为什么线程池退出时要先调用 `pool_shutdown()`，再调用 `log_close()`？顺序反过来会怎样？**
   - **A**：如果先 `log_close()`，日志互斥锁 `g_log_lock` 会被销毁、文件指针 `g_log` 被关闭，而此时可能还有工作线程正在写最后一行日志，会导致程序崩溃或丢日志。必须先等 16 个工作线程全部退出，再关日志和 Winsock。
4. **Q：`net_send_all`（第 30 行）为什么要写 `while (left > 0)` 循环，不能直接调一次 `send()` 吗？**
   - **A**：TCP 发送缓冲区有限，发一张 56 KB 的 PNG 图片时单次 `send()` 可能只发出去 8 KB 就返回。不循环发送会导致浏览器只收到半张图，一直卡住等待剩余字节。
5. **Q：`create_listen_socket()` 第 76 行 `SO_REUSEADDR` 和第 81 行 `htons(port)` 分别起什么作用？**
   - **A**：`SO_REUSEADDR` 允许服务器刚关闭处于 `TIME_WAIT` 时立即重启绑定同一端口；`htons(port)` 把 16 位端口号从 x86 小端序转成网络大端序，否则 8080 会被当成 36895 端口监听。
6. **Q：`main()` 第 436–470 行为什么要把 `argv` 扫描两遍，而不是一遍 `for` 循环同时解析 `-c` 和 `-p`？**
   - **A**：如果只扫一遍，当用户敲 `httpserver.exe -p 9090 -c server.conf` 时，后读到的 `server.conf` 会把前面 `-p 9090` 覆盖掉；分两遍扫描能保证无论参数顺序怎么写，都严格满足 `默认值 < 配置文件 < 命令行参数`。

---

**恭喜通关！** 到这里你已经把全部 6 个源码文件（1575 行）逐行读透。答辩前再快速过一遍 **[DEFENSE_GUIDE.md](DEFENSE_GUIDE.md)** 的 4 步现场台词，就可以自信上台了！
