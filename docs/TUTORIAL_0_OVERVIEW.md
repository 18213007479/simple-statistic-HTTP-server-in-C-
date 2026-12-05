# 逐行精读教程 · 0 总览与前置补课（组长必读）

> **适用读者**：刚系统学完基础 C 语言，需要读懂全部 6 个源码文件（共 1575 行，含 8 项基本功能 + 配置文件 `server.conf` + 访问统计 `/stats`）、为两位组员兜底并从容应付老师现场答辩的组长。
> **阅读顺序**：先读完本篇（约 20 分钟）→ 再按 **B（HTTP）→ C（文件安全与日志）→ A（网络与线程池）** 的顺序精读对应模块，因为 B 和 C 是纯逻辑、最好上手，A 是把 B 和 C 串起来的“总控”。

---

## 一、这套 4 份教程怎么用（发给组员也很方便）

| 文档 | 对应源码（真实行数） | 给谁看 | 建议用时 |
|---|---|---|---|
| **[TUTORIAL_0_OVERVIEW.md](TUTORIAL_0_OVERVIEW.md)**（本篇） | 全项目总览 | **三人必看**（先建立全局地图） | 20 分钟 |
| **[TUTORIAL_B_HTTP.md](TUTORIAL_B_HTTP.md)** | `http.h`（43 行）+ `http.c`（324 行） | **成员 B 主攻**，组长精读兜底 | 1 小时 |
| **[TUTORIAL_C_FILES_LOG.md](TUTORIAL_C_FILES_LOG.md)** | `files.h`（47 行）+ `files.c`（557 行） | **成员 C 主攻**，组长精读兜底 | 1.5 小时 |
| **[TUTORIAL_A_NET_POOL.md](TUTORIAL_A_NET_POOL.md)** | `net.h`（52 行）+ `main.c`（552 行） | **成员 A 主攻**，组长精读兜底 | 1.5 小时 |

> **组长带队法**：把 B 和 C 两份教程分别发给两位队友，让他们先啃完自己那份并回答文末的 **5 道答辩抽查题**；你自己在答辩前一天拿那 15 道题抽查他们一遍，全组稳过！

---

## 二、三级标记说明（不用平均用力）

后面三份逐行教程的每一行都会标上以下三种标记之一：

| 标记 | 含义 | 你应该怎么学 |
|---|---|---|
| **【已学】** | 基础 C 语言课讲过的内容（`if/for/while`、数组、结构体、基本指针、`fopen/fclose`） | 扫一眼确认逻辑即可，不用重复背 |
| **【新】** | 基础课没展开但答辩核心会考的知识（字符串原地 `\0` 切分、HTTP 协议、三层路径防御、线程池信号量与临界区） | **重点精读**，理解“为什么要这么写” |
| **【照抄】** | Windows 平台固定样板写法（`WSAStartup`、`sockaddr_in`、`SetConsoleOutputCP`、`unsigned __stdcall`） | 记住“它干什么用”即可，写代码直接照抄模板 |

---

## 三、刚学完基础 C 语言最容易卡壳的 5 个小课堂

### 小课堂 1：输出参数（为什么函数参数经常传 `char *out, size_t outsz`？）
C 语言函数只能 `return` 一个值。如果想同时返回“是否成功”和“结果字符串”，标准做法是：
- 返回值用 `int`（`0` 成功、`-1` 失败）；
- 调用方提前准备好数组，把**数组首地址 + 容量**传进去，函数往里面填结果。

```c
char path[2048];
int rc = url_decode("/a%20b.txt", path, sizeof(path));
/* rc == 0 表示成功，此时 path 里已经填好了 "/a b.txt" */
```
记住规律：**只要看到 `char *dst, size_t dstsz` 成对出现，就是防缓冲区溢出的安全写法**。

### 小课堂 2：字符串“原地 `\0` 切分”（`http.c` 里最常用的技巧）
C 语言判断字符串结束，只认 `'\0'`（ASCII 值为 0）。假设内存里有：
```text
G E T ' ' / s t y l e . c s s ' ' H T T P / 1 . 1 '\0'
^     ^                       ^
line  sp1                     sp2
```
只要把两个空格改成 `'\0'`（`*sp1 = '\0'; *sp2 = '\0';`），内存就立刻变成三个独立字符串：
- `line` 指向 `"GET"`
- `sp1 + 1` 指向 `"/style.css"`
- `sp2 + 1` 指向 `"HTTP/1.1"`

**一字节都没拷贝，瞬间把一行切成了三段！** 这就是为什么 `http_parse()` 先把只读的 `raw` 复制到可写堆缓冲区 `buf` 再原地切分。

### 小课堂 3：为什么 `.h` 只放声明，`.c` 放实现？
- `.h` 是“菜单”（告诉别人有哪些结构体和函数原型）；`.c` 是“后厨”（真正的实现代码）。
- 编译命令 `gcc -O2 -Wall -Wextra -std=c11 src\main.c src\http.c src\files.c -o httpserver.exe -lws2_32` 会把 3 个 `.c` 各自编译成机器码，最后由链接器把 `main.c` 调用的 `http_parse`、`files_resolve` 自动连上。
- 每个 `.h` 开头都有 `#ifndef XXX_H / #define XXX_H`、末尾 `#endif`，用来防止同一个头文件被重复 `#include` 时报重定义错误。

### 小课堂 4：HTTP/1.1 请求与响应到底长什么样？
浏览器访问 `http://127.0.0.1:8080/style.css` 时，通过 TCP 发给我们的就是一段纯文本（每行末尾都是 `\r\n`，最后多一个空行 `\r\n\r\n` 表示“请求头说完了”）：
```http
GET /style.css HTTP/1.1\r\n
Host: 127.0.0.1:8080\r\n
User-Agent: Chrome/...\r\n
\r\n
```
我们的服务器回复的也是一段“响应头 + 空行 + 文件字节”：
```http
HTTP/1.1 200 OK\r\n
Server: MiniHttpd/2.0\r\n
Date: Sat, 05 Dec 2026 07:30:00 GMT\r\n
Content-Type: text/css; charset=utf-8\r\n
Content-Length: 1497\r\n
Connection: close\r\n
\r\n
<后面紧跟 style.css 的 1497 个原始字节>
```

### 小课堂 5：16 个固定线程怎么抗住 100 并发？（银行大厅模型）
- **门外排号**：`listen(srv, 128)` 让操作系统先帮 100 个同时涌来的连接完成三次握手并排好队。
- **大厅叫号机**：主线程什么重活都不干，微秒级把 100 个连接 `accept()` 进 `g_queue[256]` 环形数组，每放一个就给信号量 `g_q_sem` 发一张票。
- **16 个固定窗口飞速翻台**：16 个常驻线程同时干活，每单静态文件不到 1 毫秒，100 单只要翻台 6~7 轮，总计 **0.1 秒左右**全办完！

---

## 四、一次完整请求 `GET /style.css` 的 14 步源码接力表

答辩时老师问“一个请求进来代码怎么跑的”，按这张表从上到下讲最清楚：

| 步骤 | 文件与真实行号 | 执行函数 | 干了什么 |
|---|---|---|---|
| 1 | `main.c:522` | `accept()` | 主线程接到浏览器的 TCP 连接，拿到新套接字 `cli` 与客户端 IP |
| 2 | `main.c:534` → `272` | `pool_push()` | 加锁把 `Conn{cli, ip}` 放入环形队列 `g_queue[256]`，信号量 `+1` 叫醒空闲线程 |
| 3 | `main.c:309` → `288` | `pool_pop()` | 16 个常驻线程之一领到号，取出 `Conn` 交给 `handle_connection()` |
| 4 | `main.c:236` → `97` | `set_socket_timeout()` | 给连接设 10 秒收发超时，防慢速连接占死线程 |
| 5 | `main.c:237` → `215` | `recv_http_header()` | 循环 `net_recv()` 直到 `find_eoh()` 找到 `\r\n\r\n` |
| 6 | `main.c:249` → `http.c:172` | `http_parse()` | 拆出请求行、请求头、`?query` 并做 `url_decode()`，得到 `req.path = "/style.css"` |
| 7 | `main.c:117,125` | 方法检查 + `stats_record()` | 确认是 `GET` 或 `HEAD`（否则回 `405`），累加访问统计（若路径是 `/stats` 则在 128 行直接渲染统计页返回） |
| 8 | `main.c:146` → `files.c:153` | `files_resolve()` | 经过 **L1 分段校验 → L2 根拼接 → L3 `_fullpath` 校验**，查 `_stat` 并调 `mime_of()` |
| 9 | `main.c:180` | `fopen(full, "rb")` | 二进制只读打开磁盘上的 `www\style.css` |
| 10 | `main.c:187,194` | `fseek/ftell/rewind` | 精确测出文件大小 `1497` 字节，再回到文件开头 |
| 11 | `main.c:196` → `http.c:252` | `http_send_head()` | 发送 `200 OK`、GMT `Date`、`Content-Type: text/css`、`Content-Length: 1497` 与空行 |
| 12 | `main.c:197` → `http.c:283` | `http_send_file()` | 按 8192 字节分块循环 `fread` + `net_send_all` 发完 1497 字节 |
| 13 | `main.c:255` → `files.c:397` | `log_access()` | 锁外算时间，临界区加锁写入五字段日志并 `fflush` 立即刷盘 |
| 14 | `main.c:258` | `closesocket()` | 关闭客户端连接，工作线程回到 `pool_pop()` 等待下一单 |

---

## 五、全项目 5 个核心结构体速查

| 结构体 | 定义位置 | 核心字段 | 一句话作用 |
|---|---|---|---|
| `Conn` | `net.h:39-42` | `SOCKET sock; char ip[64];` | 打包一个客户端连接（插座 + IP）放进线程池队列 |
| `HttpRequest` | `http.h:14-24` | `method / target / version / path / query / host / connection / content_length / header_count` | 存放解析后的完整 HTTP 请求（`target` 留给日志，`path` 解码后找文件） |
| `FileServerConfig` | `files.h:13-16` | `char root[1024]; char index_file[128];` | 保存启动时规范化好的网站根目录绝对路径与默认首页名 |
| `DirEnt` | `files.c:15-20` | `char name[260]; int is_dir; long size; char mtime[32];` | 目录浏览页的一条文件/子目录信息 |
| `StatEntry` | `files.c:418-421` | `char path[256]; long count;` | `/stats` 访问统计表的一条“路径 → 访问次数”记录 |

---

**下一步**：打开 **[TUTORIAL_B_HTTP.md](TUTORIAL_B_HTTP.md)**，从最好懂的 HTTP 协议层开始逐行精读！
