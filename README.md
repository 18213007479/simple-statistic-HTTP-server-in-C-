# simple-statistic-HTTP-server-in-C-

C 语言程序设计大作业 · 第 8 题：**简易 HTTP 静态文件服务器**（Windows / MinGW-W64 版）

用 Winsock 从零实现的 HTTP/1.1 静态文件服务器，**不依赖任何第三方库**，只用 C 标准库和 Windows API。
浏览器直接访问即可看到网页与图片。

> 本项目定位是**把题库的「基本功能要求」8 条做到稳妥、好懂、好答辩**。
> 4 项扩展（Keep-Alive 长连接 / POST 留言板 / 配置文件 / `/stats` 统计页）**均未实现**，
> 代码采用新手友好的基础 C 写法（去掉了函数指针跳板、可变参数与 `qsort` 回调），读起来是一条直线。

---

## 功能实现情况

| # | 题库要求 | 实现位置 | 状态 |
|---|---|---|---|
| 1 | TCP 监听，支持命令行指定端口与根目录 | `net.c` `net_listen()` / `main.c` 参数解析 | 完成 |
| 2 | 解析请求行（方法/目标/版本）**与请求头**，支持 GET 与 HEAD | `http.c` `http_parse()` | 完成 |
| 3 | 按路径返回文件，正确设置 `Content-Type`（≥6 种）与 `Content-Length` | `http.c` `mime_of()` / `main.c` 文件分支 | 完成，14 种扩展名 |
| 4 | 请求路径为目录时返回文件与子目录的链接列表 | `serve.c` `serve_dir_page()` | 完成，带排序/大小/时间 |
| 5 | 404 / 403 / 400 错误页 | `http.c` `http_send_error()` | 完成，另加 405 |
| 6 | 拒绝 `..` 路径穿越，并在报告中说明防御方法 | `serve.c` `check_segments()` + `serve_resolve()` | 完成，三层防御 |
| 7 | 支持 ≥10 个浏览器并发（多线程） | `main.c` `client_worker()` + `common.c` `thread_spawn()` | 完成，带 256 并发上限保护 |
| 8 | 访问日志：时间、客户端 IP、请求路径、状态码、字节数 | `logger.c` `logger_access()` | 完成 |

---

## 快速开始

### 环境要求

- Windows 10/11
- MinGW-W64（gcc 11 以上即可，本项目用 16.1.0 验证）
- 可选：Python 3（跑自动验收脚本）

### 编译

双击 `build.bat`，或在命令行执行：

```bat
gcc -O2 -Wall -Wextra -std=c11 src\*.c -o httpserver.exe -lws2_32
```

> `-lws2_32` **必须写在最后**。GNU 链接器是单遍扫描的，库写在源文件前面会被跳过，
> 然后报一堆 `undefined reference to __imp_recv`。

### 运行

双击 `run.bat`，或：

```bat
httpserver.exe -p 8080 -r www -l access.log
```

然后浏览器打开 <http://127.0.0.1:8080/>。

命令行参数：

| 参数 | 含义 | 默认值 |
|---|---|---|
| `-p <端口>` | 监听端口 | 8080 |
| `-r <目录>` | 网站根目录 | `.\www` |
| `-l <文件>` | 访问日志文件（追加写） | `access.log` |
| `-h` | 显示帮助 | —— |

### 自动验收与答辩演示

```bat
python tests\test_server.py
```

脚本会自己启动服务器、跑完 27 项检查、再关掉它。全部通过时最后一行是：

```
结果：27 通过，0 失败
```

如果服务器已经用 `run.bat` 启动，还可以单独跑答辩现场演示脚本（100 并发 + 10 条路径穿越 + 最近日志）：

```bat
python tests\stress_demo.py
```

---

## 验收数据（设计与测试覆盖）

| 项目 | 结果 |
|---|---|
| 编译 | `-Wall -Wextra -std=c11` 零警告要求 |
| 自动验收 | **27 项检查覆盖全部基本要求** |
| 并发 | 100 并发压测通过，内置 `MAX_WORKERS = 256` 过载保护 |
| 路径穿越 | 12 条样本（明文 `..`、`%2e%2e`、`%5c`、`%00`、编码斜杠、段尾点/空格等）全部拦截 |
| MIME | html / css / js / txt / jpg(3698 B) / png(56917 B) 等 14 种扩展名映射 |
| HEAD | 正文 0 字节，`Content-Length` 与 GET 一致 |
| 目录浏览 | `/sub/`、`/img/`、无尾斜杠 `/sub` 均返回可点击链接列表 |
| 日志 | 五字段格式，403/404 均有记录，退出前等待活跃线程安全刷盘 |

---

## 目录结构

```
.
├── src/                     源码（6 个 .c + 5 个 .h，共 1510 行）
│   ├── common.h / common.c  平台封装：_beginthreadex 线程启动、安全时间格式化
│   ├── net.h    / net.c     网络层：WSAStartup、listen、accept、收发、超时
│   ├── http.h   / http.c    HTTP 层：请求解析、URL 解码、MIME、响应构造
│   ├── serve.h  / serve.c   文件服务层：路径安全、URL→文件映射、目录浏览
│   ├── logger.h / logger.c  访问日志：五字段、多线程加锁、立即刷盘
│   └── main.c               入口：参数解析、监听循环、每连接一线程（上限256）、请求分发
├── www/                     示例站点（html/css/js/png/jpg/txt + 子目录）
├── docs/
│   ├── DEFENSE_GUIDE.md     答辩速成指南（1分钟全局图、3人台词、高频12问）
│   ├── TUTORIAL.md          逐行讲解教程
│   ├── API_REFERENCE.md     外部 API 清单：归属库、作用、用法、易错点
│   └── THREADS.md           线程与并发入门：从本项目的 accept 循环讲起
├── labs/
│   └── threads/             4 个线程实验（串行/并发、竞态、加锁、死锁）
├── tests/
│   ├── test_server.py       27 项自动验收脚本
│   └── stress_demo.py       答辩现场一键并发压测 + 穿越攻击 + 日志演示脚本
├── build.bat                一键编译
├── run.bat                  一键运行（可带端口参数）
└── access.log               运行时生成
```

---

## 架构与数据流

```
浏览器
  │  ① TCP 三次握手
  ▼
net_listen()  监听套接字
  │  ② accept() 返回新套接字
  ▼
main() 主循环 ──CreateThread──► client_worker()     每连接一线程
                                  │ ③ recv 直到 \r\n\r\n
                                  ▼
                               http_parse()          字节 → HttpRequest
                                  ▼
                               serve_resolve()       URL → 磁盘文件
                                  │ 0=文件 1=目录 403 404 500
                                  ▼
                               http_send_head()      状态行 + 头 + 空行
                               http_send_file()      正文（8 KB 分块）
                                  ▼
                               logger_access()       记一行日志
                                  ▼
                               net_close()
```

**主线程只做 `accept`**，任何阻塞操作都在工作线程里，所以 100 个浏览器同时访问不会互相排队。

---

## 三人分工对应关系

| 成员 | 负责模块 | 说明 |
|---|---|---|
| **A** | `common.*` + `net.*` + `main.c` | 平台封装、TCP 监听、多线程并发、连接生命周期、请求分发 |
| **B** | `http.*` | 请求行与请求头解析、URL 解码、MIME、响应构造、HEAD 语义 |
| **C** | `serve.*` + `logger.*` | 路径穿越防御、URL→文件映射、目录浏览、访问日志 |

**答辩四项验收的分工建议**：

| 验收项 | 谁演示 |
|---|---|
| 浏览器访问网页与图片正常 | B（F12 看响应头） |
| 100 并发无崩溃无挂死 | A（现场跑压测） |
| 路径穿越样本被拦截 | C（逐条打 9 个样本） |
| 日志格式规范、内容正确 | B 或 C（`type access.log`） |

---

## 路径安全设计（第 6 条，答辩重点）

三层防御，缺一层都能被绕过：

| 层 | 做什么 | 位置 |
|---|---|---|
| **L1** | 解码后逐段校验：拒绝 `..` 段、反斜杠、盘符、控制字符、段尾点/空格 | `serve.c` `check_segments()` |
| **L2** | 只从 root 往后逐段拼接，绝不把客户端字符串直接交给 `fopen` | `serve.c` `join_safe_path()` |
| **L3** | `_fullpath` 规范化后做大小写无关前缀校验，确认结果仍在 root 内 | `serve.c` `is_inside_root()` |

两个关键点：

1. **顺序不能反**：必须先 URL 解码再校验，否则 `%2e%2e%2f` 能绕过。
2. **必须拦反斜杠**：Windows 上 `\` 和 `/` 都是路径分隔符，只查 `/` 的代码在 Windows 上就是漏洞。

---

## 文档

- **[docs/DEFENSE_GUIDE.md](docs/DEFENSE_GUIDE.md)** —— **答辩通关指南（建议优先阅读）**
  专为 C 基础偏弱、没学过线程/算法的同学准备：1 分钟看懂数据流、三人答辩台词、8 个核心 API 速记、12 条老师高频追问标准回答。

- **[docs/TUTORIAL.md](docs/TUTORIAL.md)** —— 逐行讲解教程
  **按「实现的顺序」组织**：先讲 5 个自己写的头文件（声明、include guard、`nm` 实测），
  再按 `common → net → http → serve → logger → main` 逐层逐行讲。
  每个英文名（函数 / 结构体 / 字段 / 宏）都给中文对照，每个文件有「名字对照表」；
  含真实实测输出（预处理 81→75837 行、`U`/`T` 符号、9 条穿越样本状态码、100 并发）、
  附录 A 英文名总表、附录 B 结构体字段速查、附录 D 真实报错对照表。

- **[docs/API_REFERENCE.md](docs/API_REFERENCE.md)** —— 外部 API 参考
  回答「调用了哪些函数、它们属于哪个库、怎么用」。按 **WS2_32 / KERNEL32 / UCRT**
  三层归类（附 `objdump -p` 导入表实证），共 29 个平台函数逐个给原型、参数、返回值、
  易错点与项目内调用位置；另含「为什么只有 `-lws2_32`」「为什么库要写最后」两个答辩问答。

- **[docs/THREADS.md](docs/THREADS.md)** —— 线程与并发入门
  从本项目 `main.c` 的 accept 循环讲起，不要求操作系统课基础。
  含进程/线程内存模型、并发与并行的区别、竞态条件、锁与原子操作、死锁，
  全部配 `labs/threads/` 里四个实验的真实测量数据（如 IO 型 32 线程加速 31.8 倍、
  竞态导致计数丢失 57%–77%、临界区开销 16 倍）。

---

## 已知限制

本项目定位是「只做基本要求」，以下能力**故意没有实现**：

| 未实现 | 属于 | 说明 |
|---|---|---|
| Keep-Alive 长连接 | 扩展项 ① | 每个连接只处理一个请求，响应头固定 `Connection: close` |
| POST 表单 / 留言板 | 扩展项 ② | 非 GET/HEAD 一律返回 405 |
| 配置文件 | 扩展项 ③ | 只支持命令行参数 |
| `/stats` 统计页 | 扩展项 ④ | 日志只写文件，不做内存聚合 |

其他限制：

- 仅支持 Windows（Linux 版需要把 `winsock2.h` 换成 `sys/socket.h`，`_findfirst` 换成 `opendir`）
- 只支持 IPv4
- 不支持目录索引以外的动态内容
- 单个连接 10 秒无数据会被关闭（防止慢速攻击占满线程）
