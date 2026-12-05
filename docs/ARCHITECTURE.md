# MiniHttpd 2.0 架构设计与课程报告素材

> 本文档面向课程报告撰写与深入理解原理：包含 **3 模块整体数据流**、**16 线程固定线程池原理**、**三层路径安全防御分析（可直接用于作业第 6 条报告说明）**、**扩展项 3/4 设计说明** 与 **核心 API 速查**。

---

## 一、3 模块整体架构与请求数据流

```text
浏览器 / 压测脚本
    │  ① TCP 三次握手
    ▼
main.c [成员 A]  accept() 接收连接，打包成 Conn{sock, ip}
    │  ② pool_push() 投入环形队列（满则回 503）
    ▼
┌─────────────────────────────────────────┐
│  环形队列 g_queue[256] + 信号量 g_q_sem  │  ← 临界区 g_q_lock 保护头尾下标
└────────────────────┬────────────────────┘
                     │  ③ 16 个常驻工作线程 WaitForSingleObject 领号
                     ▼
              pool_worker() -> handle_connection()
                     │  ④ 设 10 秒收发超时，循环 recv 直到 \r\n\r\n
                     ▼
        http.c [成员 B]  http_parse()：解析请求行/头 + URL 解码
                     │  ⑤ stats_record() 累加总请求数与路径计数（/stats 直接渲染返回）
                     ▼
       files.c [成员 C]  files_resolve()：L1 分段校验 → L2 根拼接 → L3 _fullpath 校验
                     │  返回：0=文件 | 1=目录 | 403=拒绝 | 404=不存在
                     ▼
        http.c [成员 B]  http_send_head() + http_send_file() / http_send_error()
                     │
                     ▼
       files.c [成员 C]  log_access()：CRITICAL_SECTION 加锁写一行 + fflush 落盘
                     │
                     ▼
              closesocket()，工作线程立刻回到信号量等待下一个连接
```

**模块依赖方向严格单向**：
- `net.h`：基础平台头与通用类型/宏（被所有模块包含）。
- `http.h / http.c`：依赖 `net.h`，不碰磁盘、不碰线程。
- `files.h / files.c`：依赖 `net.h` 和 `http.h`（复用 `mime_of`、`html_escape`、`url_encode`）。
- `main.c`：组合以上三者，实现 TCP 监听、线程池与请求调度。

---

## 二、固定线程池原理（叫号机 + 16 个固定窗口）

相比“每来一个连接就新建一个线程”，固定线程池在启动时一次性创建 **16 个常驻工作线程**，高并发压测时**零线程创建/销毁开销**：

| 组件 | 变量名 | 作用（白话比喻） |
|---|---|---|
| 任务数组 | `g_queue[256]` | 环形等待队列，存放刚 `accept` 进来的 `Conn` |
| 队列互斥锁 | `g_q_lock`（`CRITICAL_SECTION`） | 保证同一时刻只有一个线程修改队头 `g_q_head` / 队尾 `g_q_tail` / 计数 `g_q_count` |
| 计数信号量 | `g_q_sem`（`CreateSemaphoreA`） | 叫号机余票：`pool_push` 放进 1 个任务就 `ReleaseSemaphore(+1)`；空闲线程在 `WaitForSingleObject` 处休眠，有票立刻醒来取任务 |
| 过载保护 | `g_q_count >= 256` | 队列满时直接回 `503 Service Unavailable`，不丢连接、不爆内存 |
| 优雅退出 | `pool_shutdown()` | Ctrl+C 设 `g_running = 0` 并关监听 socket，再发 16 张唤醒票，用 `WaitForMultipleObjects` 等 16 个线程全部收尾退出后再关日志和 Winsock |

---

## 三、路径安全防御说明（可直接写入课程报告第 6 条）

目录穿越（Path Traversal, CWE-22）是静态文件服务器最典型的高危漏洞。本项目在 `src/files.c` 中实现**三层纵深防御 + Windows 保留设备名防护**：

### 1. 先解码、后校验（防编码绕过）
在 `http.c` 的 `url_decode()` 中先把 `%XX` 还原为原始字符，并在解码阶段直接拒绝残缺 `%` 和 `%00`（防止空字节截断攻击，如 `/safe.txt%00.jpg`）。保证进入安全模块的是真实路径字节。

### 2. 三层防御体系
| 层级 | 实现函数 | 防御目标 |
|---|---|---|
| **L1 分段白名单校验** | `check_path_segments()` | 必须以 `/` 开头；拒绝 `\`（Windows 分隔符）、`:`（盘符与 NTFS 数据流）、`*?"<>\|` 通配符与控制字符；按 `/` 逐段切分，拒绝整段为 `..`（不误伤 `a..b.txt`）、拒绝段尾 `.` 或空格（防 Windows 自动剥离绕过），并调用 `is_win_reserved_name()` 拦截 `CON`/`PRN`/`AUX`/`NUL`/`COM1~9`/`LPT1~9` 防止 `fopen` 挂死设备句柄 |
| **L2 根目录受控拼接** | `join_under_root()` | 始终以启动时规范化好的 `cfg->root` 为起点逐段拼接，忽略 `.`，绝不把客户端路径直接传给 `fopen` |
| **L3 规范化前缀与边界校验** | `is_inside_root()` | 用 `_fullpath()` 规范化后做大小写无关前缀匹配（`str_ncaseeq`），且规范化失败一律返回 403（Fail-Closed）；同时校验根目录后下一字符必须是 `\0` 或 `\`，防止 `C:\www` 误放行 `C:\www2` |

### 3. 拦截测试覆盖（14 条攻击样本）
明文 `..`、双层 `../../`、`%2e%2e`、`%2e%2e%2f`、`%5c` 反斜杠、明文 `\`、子目录逃逸 `/sub/../../etc/passwd`、编码斜杠 `%2f`、双点混淆 `....//`、`%00` 空字节截断、段尾点 `/note.txt.`、段尾空格 `/note.txt%20`、Windows 保留设备名 `/CON` 与 `/NUL.txt` 均被拦截（返回 403 或 400）。

---

## 四、扩展功能设计（扩展项 3 配置文件 + 扩展项 4 `/stats` 统计页）

### 1. 扩展项 3：配置文件 `server.conf`（`main.c`）
- **文件格式**：支持 `#` 注释与 `key = value`（自动忽略空行与首尾空白），支持 4 个配置项：`port`（端口）、`root`（网站根目录）、`index`（目录默认首页）、`log`（访问日志路径）。
- **两遍 `argv` 扫描与优先级**：启动时采用 `默认值 < 配置文件 < 命令行参数` 三级优先级。第 1 遍先扫描 `-h` 和 `-c <file>` 确定配置文件路径并加载；第 2 遍再用 `-p / -r / -l` 覆盖配置文件中的对应项。未显式传 `-c` 且默认 `server.conf` 不存在时自动回退到内置默认值；显式传 `-c` 但文件打不开时立刻报错退出。

### 2. 扩展项 4：访问统计页 `/stats`（`files.c`）
- **数据结构与线程安全**：使用静态数组 `g_stats[512]`（每项含 `path[256]` 和 `count`）与总计数器 `g_total_requests`，通过独立临界区 `g_stat_lock` 保护，避免与日志锁 `g_log_lock` 争抢。
- **锁外快照排序（高并发设计）**：渲染 `/stats` 时，只在临界区内用 `memcpy` 瞬间拷贝一份快照 `snap` 并立刻解锁；随后的选择排序 `sort_stats()`（按次数降序、次数相同按路径升序）与 HTML 拼接全部在锁外完成，不阻塞其他 15 个工作线程的请求计数。
- **安全与协议兼容**：输出路径同样经过 `html_escape`（防 XSS）和 `url_encode`（可点击链接），且同时支持 `GET /stats` 与 `HEAD /stats`。

---

## 五、核心外部 API 速查

| 归属 | 函数 | 所在文件 | 用途 |
|---|---|---|---|
| **WS2_32** (`-lws2_32`) | `WSAStartup` / `WSACleanup` | `main.c` | 初始化与清理 Winsock 2.2 |
| **WS2_32** | `socket` / `setsockopt` / `bind` / `listen` / `accept` | `main.c` | 建立 TCP 监听与接收连接 |
| **WS2_32** | `recv` / `send` / `closesocket` / `inet_ntop` | `main.c` | 字节流收发、关闭连接、线程安全 IP 转换 |
| **KERNEL32** | `CreateSemaphoreA` / `ReleaseSemaphore` / `WaitForSingleObject` / `WaitForMultipleObjects` | `main.c` | 固定线程池任务调度与优雅停机 |
| **KERNEL32** | `Initialize/Enter/Leave/DeleteCriticalSection` | `main.c`, `files.c` | 保护任务队列与访问日志写入 |
| **UCRT** | `_beginthreadex` / `localtime_s` / `gmtime_s` | `main.c`, `files.c` | 创建 CRT 安全线程与线程安全时间格式化 |
| **UCRT** | `_fullpath` / `_stat` / `_findfirst` / `_findnext` / `_findclose` | `files.c` | 路径规范化、文件属性检查与目录遍历 |
