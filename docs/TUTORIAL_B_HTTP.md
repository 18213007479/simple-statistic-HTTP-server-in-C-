# 逐行精读教程 · B 模块：HTTP 协议层（`http.h` + `http.c`）

> **对应分工**：成员 B（对应题库第 (2)(3)(5) 条：请求解析、GET/HEAD、MIME 与 Content-Length、错误页）
> **源码文件**：`src/http.h`（43 行）+ `src/http.c`（324 行），共 **367 行**。
> **模块特点**：**完全不碰磁盘、不碰线程、不碰锁**，全部是纯 C 字符串和数组操作，是最容易读懂的模块！

---

## 一、`src/http.h` 逐行精读（1～43 行）

`http.h` 定义了本模块对外暴露的 **3 个上限宏、1 个核心结构体 `HttpRequest`、9 个函数声明**。

| 真实行号 | 代码内容 / 作用详解 | 标记 |
|---|---|---|
| 1–5 | 文件头注释，声明职责边界：只做协议翻译，不碰磁盘和线程 | 【已学】 |
| 6–7 | `#ifndef HTTP_H` / `#define HTTP_H`：头文件防重复包含保护宏（与第 43 行 `#endif` 配对） | 【已学】 |
| 8 | `#include "net.h"`：引入基础类型 `SOCKET`、宏 `str_caseeq` 及 `net_send_all` / `time_http` 声明 | 【已学】 |
| 10–12 | `HTTP_MAX_TARGET` (2048)、`HTTP_MAX_QUERY` (1024)、`HTTP_MAX_RAW` (16 KB)：给所有缓冲区定上限，防止恶意超长请求撑爆线程栈 | 【新】 |
| 14–24 | `typedef struct { ... } HttpRequest;`：保存一个 HTTP 请求的全部解析结果（字段详解见下表） | 【已学】 |
| 27 | `int http_parse(const char *raw, size_t len, HttpRequest *r);`：把原始字节流解析成结构体。**参数**：`raw` 原始请求头、`len` 长度、`r` 输出结构体。**返回**：`0` 成功，`-1` 畸形请求（主控回 `400`） | 【新】 |
| 30 | `int url_decode(const char *src, char *dst, size_t dstsz);`：把 `%20` 还原为空格、`%2e` 还原为 `.`。**失败表现**：遇到残缺 `%`、非法十六进制或 `%00` 返回 `-1` | 【新】 |
| 31 | `void url_encode(const char *in, char *out, size_t outsz);`：给目录页 `<a href="...">` 编码空格和中文 | 【新】 |
| 32 | `void html_escape(const char *in, char *out, size_t outsz);`：把 `< > & " '` 转成 HTML 实体，防 XSS 注入 | 【新】 |
| 33 | `const char *mime_of(const char *path);`：按文件后缀查 `Content-Type`，返回静态常量字符串（调用方不可修改、不用 `free`）；未知后缀返回 `"application/octet-stream"` | 【已学】 |
| 36–37 | `int http_send_head(SOCKET s, int code, const char *reason, const char *ctype, long length, const char *extra);`：拼装并发送状态行 + 响应头 + 空行 `\r\n`。`extra` 可传 `"Allow: GET, HEAD\r\n"` 或 `NULL`。返回 `0` 成功，`-1` 失败 | 【新】 |
| 38 | `int http_send_body(SOCKET s, const char *body, size_t len, int head_only);`：发内存正文；`head_only == 1` 时跳过不发（HEAD 语义） | 【新】 |
| 39 | `int http_send_file(SOCKET s, FILE *fp, long length, int head_only);`：从已打开的 `fp` 分块（8 KB）读并发出；`head_only == 1` 时跳过 | 【新】 |
| 40–41 | `int http_send_error(SOCKET s, int code, const char *reason, const char *detail, int head_only, const char *extra);`：一步发完带状态码的 HTML 错误页。**返回**：正文字节数（供写日志），失败返回 `-1` | 【新】 |
| 43 | `#endif /* HTTP_H */`：头文件保护结束 | 【已学】 |

### `HttpRequest` 结构体字段速查（`http.h:14-24`）
| 行号 | 字段 | 类型 | 为什么需要它？ |
|---|---|---|---|
| 15 | `method` | `char[16]` | 存 `"GET"` / `"HEAD"` 等方法名 |
| 16 | `target` | `char[2048]` | 存浏览器发来的**原始路径**（含 `?query`），写日志和错误页提示时保留原文 |
| 17 | `version` | `char[16]` | 存 `"HTTP/1.1"` 或 `"HTTP/1.0"` |
| 18 | `path` | `char[2048]` | 去掉 `?query` 且**已 URL 解码**的路径，专门交给 `files_resolve()` 找文件 |
| 19 | `query` | `char[1024]` | 存 `?` 后面的查询参数（静态文件服务器不用它找文件，单独拆出来） |
| 20 | `host` | `char[256]` | 存 `Host:` 请求头的值 |
| 21 | `connection` | `char[32]` | 存 `Connection:` 请求头的值 |
| 22 | `content_length` | `long` | 存 `Content-Length:` 数值（没有时为 0） |
| 23 | `header_count` | `int` | 统计请求头数量，超过 64 个直接拒绝防 DoS |

---

## 二、`src/http.c` 逐行精读（1～324 行）

### 1. URL 解码 / 编码 与 HTML 转义（6～77 行）

#### `hex_val()`（11～17 行）与 `url_decode()`（19～43 行）
> **代入举例**：`src = "/a%20b/%2e%2e"` → `dst` 变成 `"/a b/.."`。
> 遇到 `/a%20` 正常（`2*16+0=32` 空格）；遇到 `/safe.txt%00.jpg` 在第 32 行直接返回 `-1` 拦截！

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 6 | `#include "http.h"`：包含自己的头文件，确保声明与实现签名一致 | 【已学】 |
| 11–17 | `static int hex_val(char c)`：`static` 表示仅本文件可见；把 `'0'~'9'`、`'a'~'f'`、`'A'~'F'` 转成 `0~15`，非法字符返回 `-1`（不能返回 0，因为 `'0'` 合法值就是 0） | 【已学】 |
| 19–21 | `url_decode()` 定义：`i` 是读取 `src` 的下标，`o` 是写入 `dst` 的下标 | 【已学】 |
| 23 | `while (src[i] != '\0')`：逐字符扫描到字符串结尾 | 【已学】 |
| 24–29 | 遇到 `'%'` 时：先检查后面两位不能是 `'\0'`（防越界读，拦 `/100%`），再调用 `hex_val` 分别求高 4 位 `hi` 和低 4 位 `lo`，任一 `< 0` 返回 `-1` | 【新】 |
| 31 | `val = hi * 16 + lo;`：把两位十六进制合成 1 个字节（例：`%2e` → `2*16+14 = 46` = `'.'`） | 【已学】 |
| 32 | `if (val == 0) return -1;`：**安全关键行！** 拦截 `%00` 空字节截断攻击（否则 C 字符串函数看到 `\0` 会提前截断，绕过后缀检查） | 【新】 |
| 33–35 | 检查 `o + 1 >= dstsz`（必须给末尾 `'\0'` 留 1 字节），写入 `(char)val`，`i += 3` 跳过 `%XX` 三个字符 | 【已学】 |
| 36–39 | 普通字符：检查容量后原样拷贝并 `i++`、`o++` | 【已学】 |
| 41–42 | 末尾补 `dst[o] = '\0'`，返回 `0` 成功 | 【已学】 |

#### `url_encode()`（45～61 行）与 `html_escape()`（63～77 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 47 | `static const char hex[] = "0123456789ABCDEF";`：十六进制查表字符数组 | 【已学】 |
| 50 | `for (; *in != '\0' && o + 4 < outsz; ++in)`：留 4 字节余量（最坏 1 字节变成 `%XX` 占 3 字节 + 结尾 `\0`），循环内不用反复判断溢出 | 【新】 |
| 51 | `unsigned char c = (unsigned char)*in;`：**易错点！** 中文 UTF-8 字节 `> 127`，用有符号 `char` 会变负数导致 `hex[c / 16]` 越界崩溃，必须转 `unsigned char` | 【新】 |
| 52–53 | 字母数字及 `- _ . ~ /` 属于 URL 安全字符，原样保留 | 【新】 |
| 54–58 | 其他字符（空格、中文、`#`、`?` 等）转成 `%` + `hex[c / 16]`（高 4 位）+ `hex[c % 16]`（低 4 位） | 【已学】 |
| 60 | 补结尾 `'\0'` | 【已学】 |
| 63–77 | `html_escape()`：预留 8 字节余量（最长 `&quot;` 6 字节 + `\0`），把 `& < > " '` 分别替换为 HTML 实体，防止文件名含 `<script>` 导致页面破坏或 XSS 攻击 | 【新】 |

---

### 2. HTTP 请求解析（82～206 行）

> **代入举例**：假设收到 `"GET /note.txt?v=1 HTTP/1.1\r\nHost: 127.0.0.1:8080\r\n\r\n"`：
> 1. `http_parse()` 按 `\r\n` 切出第一行交给 `parse_request_line()` → 得到 `method="GET"`, `target="/note.txt?v=1"`, `version="HTTP/1.1"`；
> 2. 第二行交给 `parse_header_line()` → 得到 `host="127.0.0.1:8080"`, `header_count=1`；
> 3. 第三行是空行 `*cur == '\0'` → `found_end = 1; break;`；
> 4. `split_target_query()` 拆出 `rawpath="/note.txt"`, `query="v=1"`, 解码得 `path="/note.txt"`！

#### `parse_request_line()`（82～114 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 82–85 | 接收可写行 `line` 与输出结构 `r`；`sp1`/`sp2` 分别指向第 1、2 个空格 | 【已学】 |
| 87–93 | 用 `strchr` 找两个空格并**原地改成 `'\0'`**（小课堂 2 讲过的一刀切分法）；找不到任一空格说明字段不全，返回 `-1`（回 `400`） | 【新】 |
| 95–97 | `method` 指向第一段、`target` 指向第二段、`ver` 指向第三段 | 【已学】 |
| 99–103 | 校验 `method`：非空、不超数组长度、逐字符 `isalpha()` 全为英文字母；用 `memcpy(..., n + 1)` 连 `'\0'` 一起拷入 `r->method` | 【已学】 |
| 105–109 | 校验 `target`：非空、不超长、**必须以 `'/'` 开头**、不能含控制字符（防 `\r\n` 请求走私）或多余空格 | 【新】 |
| 111–113 | 校验 `ver`：只认 `"HTTP/1.1"` 或 `"HTTP/1.0"`，存入 `r->version`，返回 `0` | 【已学】 |

#### `parse_header_line()`（116～150 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 118–125 | 用 `strchr(line, ':')` 找冒号；没冒号或冒号在开头（空头名）返回 `-1`；原地把 `':'` 改成 `'\0'` 拆成 `name` 和 `val` | 【新】 |
| 127–129 | 校验头名 `name` 里不能有空格、制表符或控制字符（RFC 7230 规范） | 【新】 |
| 131 | `while (*val == ' ' || *val == '\t') ++val;`：跳过冒号后的空白（如 `Host: 127.0.0.1` 跳过空格） | 【已学】 |
| 133 | `if (++r->header_count > 64) return -1;`：限制最多 64 个请求头，防超多请求头攻击 | 【新】 |
| 135–138 | 用大小写无关宏 `str_caseeq` 匹配 `"Host"` 和 `"Connection"`，用 `snprintf` 安全写入对应数组（防栈溢出） | 【已学】 |
| 139–148 | 匹配 `"Content-Length"`：用 `strtol(val, &endp, 10)` 转长整型；校验 `errno == ERANGE`（防溢出）、`v < 0`、`endp == val`（非数字），再跳过尾部空白并检查 `*endp == '\0'`（拒绝 `"12abc"` 这种畸形值） | 【新】 |

#### `split_target_query()`（152～170 行）与 `http_parse()`（172～206 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 154–166 | 用 `strchr(r->target, '?')` 找查询串起点：有 `?` 时用指针相减 `q - r->target` 算出路径长度拷入 `rawpath`，`q + 1` 存入 `r->query`；无 `?` 时整体拷入 `rawpath` 且 `query` 置空 | 【已学】 |
| 168–169 | 调用 `url_decode(rawpath, r->path, sizeof(r->path))`；解码后再确认 `r->path[0] == '/'` | 【新】 |
| 175–178 | `http_parse()` 先用 `memset(r, 0, sizeof(*r))` 清零整个结构体（防脏数据），检查 `len == 0 || len > HTTP_MAX_RAW` | 【已学】 |
| 180–183 | 因为 `raw` 是 `const` 只读的，用 `malloc(len + 1)` 申请可写副本并手动补 `buf[len] = '\0'` | 【已学】 |
| 185–201 | `for (;;)` 循环按 `strstr(cur, "\r\n")` 逐行切分：第 1 行走 `parse_request_line`；遇到空行 `*cur == '\0'` 置 `found_end = 1` 跳出；其余行走 `parse_header_line`。**注意**：任意失败分支返回前都必须先 `free(buf)` 防内存泄漏 | 【新】 |
| 202–205 | 释放 `buf`；必须既解析了请求行（`!first`）又看到了结束空行（`found_end`），最后调用 `split_target_query(r)` | 【新】 |

---

### 3. MIME 查表（211～247 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 211–228 | 定义 `MimeEnt` 结构体和 14 项只读表 `g_mime[]`，覆盖 `html/htm/css/js/txt/log/jpg/jpeg/png/gif/ico/svg/json/pdf`。表驱动写法比长串 `if-else` 更简洁好扩展 | 【已学】 |
| 232–239 | `mime_of()` 先用 `strrchr` 找最后一个 `'/'` 和 `'\\'`，定位到纯文件名 `base`（防止父目录名如 `/v1.0/README` 里的点号干扰扩展名判断） | 【新】 |
| 241–246 | 在 `base` 里找最后一个 `'.'`，遍历 `g_mime` 用 `str_caseeq` 忽略大小写匹配（`.PNG` 和 `.png` 都认）；未命中返回 `"application/octet-stream"` | 【已学】 |

---

### 4. HTTP 响应发送（252～324 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 252–275 | `http_send_head()`：调用 `time_http` 生成 GMT 时间，用 `snprintf` 拼出状态行 + `Server` + `Date` + `Content-Type` + `Content-Length` + `Connection: close` + 可选 `extra` + **末尾空行 `\r\n`**；检查 `n < 0 \|\| (size_t)n >= sizeof(hdr)` 防截断，最后 `net_send_all` 完整发出 | 【新】 |
| 277–281 | `http_send_body()`：`head_only` 为 1 时直接返回 `0`（不发正文）；否则 `net_send_all` 发内存正文 | 【已学】 |
| 283–297 | `http_send_file()`：声明 8 KB 栈缓冲 `buf[8192]`，当 `left > 0` 时循环 `fread(buf, 1, want, fp)` 读一块、`net_send_all` 发一块，避免把几十 MB 大文件一次性读爆内存；`fread` 提前返回 0 或发送失败返回 `-1` | 【新】 |
| 299–324 | `http_send_error()`：先用 `html_escape` 转义 `detail`（因为 `detail` 里含用户请求的路径，防 XSS），拼出美观的 HTML 错误页，`http_send_head` + `http_send_body` 发出，成功返回正文字节数 `n`（供 `main.c` 记入访问日志） | 【新】 |

---

## 三、组长抽查 / 答辩自测题（5 题，含参考答案）

1. **Q：为什么 `HttpRequest` 里同时保存 `target` 和 `path` 两个字段？**
   - **A**：`target` 保存客户端原始字符串（含 `%20` 和 `?query`），用于写访问日志和错误页提示；`path` 是去掉 `?query` 并做完 `url_decode` 的路径，专门交给文件系统安全校验和找文件，二者用途不同不能混用。
2. **Q：`url_decode` 里第 32 行 `if (val == 0) return -1;` 是防什么攻击的？**
   - **A**：防 `%00` 空字节截断攻击。如果放行 `%00`，`/safe.txt%00.jpg` 解码后字符串里会提前出现 `'\0'`，导致 `fopen` 只打开 `safe.txt` 却绕过后缀校验。
3. **Q：`http_parse` 第 180 行为什么要 `malloc` 一份副本 `buf`，不能直接在 `raw` 上改吗？**
   - **A**：参数 `raw` 是 `const char *` 只读的，而 `parse_request_line` 和 `parse_header_line` 会把空格、冒号和 `\r` 原地改成 `'\0'`，必须先复制到可写缓冲区 `buf` 上操作，并且所有错误返回路径都要 `free(buf)` 防内存泄漏。
4. **Q：`http_send_head` 格式串最后为什么要多写一个 `"\r\n"`（第 267 行）？**
   - **A**：HTTP 协议规定响应头与正文之间必须有一个空行（`\r\n\r\n`）。少了它浏览器会一直以为响应头还没发完，表现为页面一直转圈加载不出来。
5. **Q：收到 `HEAD /index.html` 请求时，`http_send_head` 和 `http_send_file` 分别做了什么？**
   - **A**：`http_send_head` 照常发送包含文件真实字节数的 `Content-Length` 响应头；`http_send_file` 看到 `head_only == 1` 直接 `return 0` 跳过正文发送，严格符合 HTTP `HEAD` 语义。

---

**下一步**：继续阅读 **[TUTORIAL_C_FILES_LOG.md](TUTORIAL_C_FILES_LOG.md)**（成员 C：三层路径安全、目录浏览与访问日志）。
