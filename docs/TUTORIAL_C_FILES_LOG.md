# 逐行精读教程 · C 模块：文件服务、路径安全与访问日志（`files.h` + `files.c`）

> **对应分工**：成员 C（对应题库第 (4)(6)(8) 条 + 扩展项 4：目录浏览、路径穿越防御、访问日志、`/stats` 访问统计）
> **源码文件**：`src/files.h`（47 行）+ `src/files.c`（557 行），共 **604 行**。
> **答辩权重**：**极高！** 第 (6) 条路径穿越拦截与第 (8) 条日志格式均为答辩现场必查项。

---

## 一、`src/files.h` 逐行精读（1～47 行）

| 真实行号 | 代码内容 / 作用详解 | 标记 |
|---|---|---|
| 1–8 | 文件头注释：声明本模块负责路径安全、目录浏览与访问日志三大功能 | 【已学】 |
| 9–11 | 头文件保护 `FILES_H` + `#include "net.h"` | 【已学】 |
| 13–16 | `FileServerConfig` 结构体：`root[1024]` 存规范化后的网站根目录绝对路径；`index_file[128]` 存默认首页名（`"index.html"`） | 【已学】 |
| 19 | `int files_init_root(const char *root_in, FileServerConfig *cfg);`：把命令行传入的相对路径（如 `./www`）规范为绝对路径并检查它存在且是目录。返回 `0` 成功，`-1` 失败 | 【新】 |
| 29–30 | `int files_resolve(const FileServerConfig *cfg, const char *url_path, char *full, size_t fullsz, char *mime, size_t mimesz);`：**核心接口！** 返回值直接复用 HTTP 状态码语义：`0` 普通文件、`1` 目录（无首页需渲染目录页）、`403` 禁止（穿越/设备名/无权限）、`404` 不存在 | 【新】 |
| 33 | `char *files_render_dir(const char *url_path, const char *full);`：扫描目录并生成 HTML 列表页，返回 `malloc` 出来的堆字符串（调用方 `main.c` 发完必须 `free`），失败返回 `NULL` | 【新】 |
| 36–39 | 日志三件套：`log_init(path)` 以追加模式打开并初始化锁；`log_close()` 刷盘关闭并销毁锁；`log_access(ip, method, path, status, bytes)` 线程安全写一行五字段日志 | 【新】 |
| 41–45 | 扩展项 4 访问统计四件套：`stats_init()` 初始化统计锁；`stats_close()` 销毁锁；`stats_record(path)` 累加总请求数与单路径计数；`stats_render_html()` 生成 Top10 HTML（调用方负责 `free`） | 【新】 |
| 47 | `#endif /* FILES_H */`：头文件保护结束 | 【已学】 |

---

## 二、`src/files.c` 逐行精读（1～557 行）

### 1. 常量、`DirEnt`、路径规范化与根目录初始化（10～44 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 10–11 | 包含 `files.h` 和 `http.h`（需要复用 `http.c` 的 `mime_of`、`html_escape`、`url_encode`） | 【已学】 |
| 13 | `#define MAX_DIR_ENTRIES 1024`：目录浏览最多列 1024 项，防超大目录耗尽内存 | 【已学】 |
| 15–20 | `DirEnt` 结构体：存单个目录项的名称 `name[260]`（与 Windows `_finddata_t.name` 长度 260 严格对齐）、是否目录 `is_dir`、文件大小 `size`、格式化修改时间 `mtime[32]` | 【已学】 |
| 25–36 | `canonicalize()`：调用 Windows CRT `_fullpath(out, in, outsz)` 把相对路径（如 `./www`）转为绝对路径并折叠内部的 `.`/`..`；失败返回 `-1`；第 30–34 行剥掉末尾多余的 `\`，但第 32 行特意保留盘符根目录如 `"C:\"`（长度 3 且第 2 个字符是 `':'`） | 【新】 |
| 38–44 | `files_init_root()`：先把 `root_in` 规范化写进 `cfg->root`，再用 `_stat(cfg->root, &st)` 和 `IS_DIR(st)` 验证它确实存在且是目录；任一失败返回 `-1` | 【新】 |

---

### 2. 三层路径安全防御与文件定位（50～192 行）

> **代入举例（为什么三层缺一不可？）**：
> - 攻击样本 1：`GET /%2e%2e/windows/win.ini` → 先在 `http.c` 解码成 `/../windows/win.ini` → 在 `check_path_segments` 第 92 行命中 `..` 直接返回 `403`！
> - 攻击样本 2：`GET /note.txt.` → Windows 会偷偷删掉段尾点号打开 `note.txt`，在第 97 行 `p[i - 1] == '.'` 被拦返回 `403`！
> - 攻击样本 3：`GET /CON` 或 `GET /NUL.txt` → Windows 保留设备名会导致 `fopen` 卡死线程，在第 98 行 `is_win_reserved_name()` 被拦返回 `403`！

#### `is_win_reserved_name()`（50～68 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 50–56 | 列出 Windows 全部 22 个保留设备名：`CON / PRN / AUX / NUL / COM1~9 / LPT1~9` | 【新】 |
| 60–61 | 提取文件名中第一个 `'.'` 之前的主干长度 `base_len`（因为 `NUL.txt` 在 Windows 上同样等价于设备 `NUL`）；主干太长肯定不是保留名，直接返回 `0` | 【新】 |
| 63–67 | 拷入 `stem` 并补 `'\0'`，循环用 `str_caseeq` 忽略大小写比对（`con`、`Con`、`CON` 全拦），命中返回 `1` | 【已学】 |

#### L1：`check_path_segments()`（71～101 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 75 | 必须以 `'/'` 开头，否则拒绝 | 【已学】 |
| 76 | `strchr(p, '\\') != NULL`：**Windows 必查！** Windows 把 `\` 也当路径分隔符，不拦会被 `/..\windows\win.ini` 绕过 | 【新】 |
| 77–78 | 拦截 `':'`（防盘符 `C:` 和 NTFS 备用数据流 `a.txt:stream`）和 `*?"<>\|`（Windows 通配符与非法字符） | 【新】 |
| 80–88 | 用下标 `i` 按 `'/'` 切出每一段：先跳过连续 `'/'`，记录起点 `start`，走到下一个 `'/'`，算出本段长度 `seg_len = i - start` | 【已学】 |
| 90–92 | 段长超 255 拒绝；整段是 `"."` 跳过；**整段正好等于 `".."` 立刻返回 `-1`**（注意：不误伤合法文件名 `a..b.txt`！） | 【新】 |
| 94–95 | 检查段内不能含不可见控制字符 `iscntrl` | 【已学】 |
| 97–98 | 拒绝段尾为 `'.'` 或空格 `' '`（防 Windows 静默剥离绕过），并调用 `is_win_reserved_name` 拦截保留设备名 | 【新】 |
| 100 | 全部段通过检查，返回 `0` 安全 | 【已学】 |

#### L2：`join_under_root()`（104～136 行）与 L3：`is_inside_root()`（139～151 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 107–110 | L2 起点：先把 `cfg->root` 拷入 `full`，保证路径起点永远在网站根目录之下 | 【新】 |
| 112–134 | 按 `'/'` 逐段切出非 `"."` 段，按需补一个 `PATH_SEP`（兼容 `"C:\"` 不多拼反斜杠），严格校验 `used + 1 + seg_len + 1 > fullsz` 防溢出，拷入并更新 `used` 和 `'\0'` | 【已学】 |
| 139–145 | L3 入口：分别对 `root` 和拼出来的 `candidate` 调 `canonicalize()`；**只要规范化失败一律返回 `0`（Fail-Closed 拒绝，绝不静默跳过！）** | 【新】 |
| 147–150 | 用 `str_ncaseeq(absfull, absroot, rl)` 做 Windows 大小写无关前缀匹配；若 `absroot` 末尾不是 `\`，还要求 `absfull[rl]` 必须是 `'\0'` 或分隔符（**防前缀碰撞**：避免 `C:\www` 误放行 `C:\www2\secret.txt`！） | 【新】 |

#### `files_resolve()`（153～192 行）
| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 159–161 | 依次执行 L1 → L2 → L3，任一层不通过直接返回 `403` | 【新】 |
| 163 | `_stat(full, &st) != 0`：磁盘上找不到该路径，返回 `404` | 【已学】 |
| 165–182 | 如果是目录 `IS_DIR(st)`：先拼出 `full\index.html` 检查是否存在且是普通文件且可读；若是则把 `full` 改成首页路径、填好 `mime` 并返回 `0`（当成普通文件发）；否则返回 `1`（交给目录浏览） | 【新】 |
| 184 | `!IS_REG(st)`：既不是目录也不是普通文件（例如特殊设备/管道），返回 `403` | 【新】 |
| 186–191 | 试开一次 `fopen(full, "rb")`（能 `_stat` 不代表有读权限，无权限返回 `403`），关闭后用 `mime_of(full)` 填入 `mime`，返回 `0` | 【已学】 |

---

### 3. 目录浏览 HTML 生成（197～361 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 197–202 | `fmt_mtime()`：用线程安全的 `localtime_s(&tmv, &t)`（注意 Windows 下**输出在前、输入在后**）把修改时间戳格式化为 `"2026-12-05 15:30"` | 【照抄】 |
| 205–223 | `sort_entries()`：基础双层 `for` 选择排序——先比 `is_dir`（目录 `1` 排在文件 `0` 前面），同类用 `strcmp` 按字典序升序，用 `DirEnt tmp` 直接交换，零回调指针 | 【已学】 |
| 225–260 | `scan_dir()`：拼出 `目录\*` 通配符，调用 Windows 遍历三件套 `_findfirst` → `do { ... } while (_findnext == 0)` → `_findclose`（**必须调 `_findclose` 防句柄泄漏！**）；第 242 行跳过 `.` 和 `..`；第 246 行用 `(f.attrib & _A_SUBDIR) != 0` 判子目录；最后调 `sort_entries` 排序返回项数 | 【照抄】/【新】 |
| 262–270 | `append_text()`：8 行极简字符串追加函数（替代晦涩的 `va_list`），把拷贝长度钳在剩余容量 `cap - 1 - *used` 内，拷贝后更新 `*used` 并补 `'\0'` | 【已学】 |
| 274–285 | `files_render_dir()`：在堆上 `calloc` 分配 `DirEnt` 数组（约 300 KB，放堆上避免撑爆线程栈），扫描后按 `8192 + n * 4096` 动态 `malloc` 分配 `html` 缓冲区 | 【新】 |
| 288–298 | 把 `url_path` 规范成单斜杠开头和结尾的 `base`（如 `///sub` → `/sub/`），分别生成显示用的 `esc`（`html_escape`）和链接前缀 `base_enc`（`url_encode`，支持含空格/中文的子目录） | 【新】 |
| 300–312 | 用 `snprintf(row, ...)` 拼好 HTML 页头与内嵌 CSS（注意 `width:100%%` 两个百分号才输出一个 `%`），调 `append_text` 追加 | 【已学】 |
| 314–330 | 如果不是根目录 `"/"`，去掉末尾斜杠再找最后一个 `'/'` 算出上级目录 `parent`，生成可点击的 `../` 返回链接 | 【新】 |
| 332–352 | 遍历每一项：同时做 `html_escape`（页面显示文字）与 `url_encode`（`href` 链接），格式化大小（目录写 `-`，`<1024` 写 `B`，否则写 `KB`），拼成 `<tr>...</tr>` 追加 | 【已学】 |
| 354–360 | 追加页脚，`free(ents)` 释放临时数组，**不释放 `html`**——返回给 `main.c` 发送完再由 `main.c` 释放 | 【新】 |

---

### 4. 访问日志（366～411 行）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 366–368 | 文件内静态全局：`g_log` 日志文件指针、`g_log_lock` Windows 临界区互斥锁、`g_log_ready` 就绪标志 | 【新】 |
| 370–385 | `log_init()`：用 `"a"`（append 追加模式，重启不清空旧日志）打开文件，调 `InitializeCriticalSection(&g_log_lock)` 初始化锁，写入 `# ---- MiniHttpd/2.0 启动 ... ----` 并 `fflush` 落盘 | 【新】 |
| 387–395 | `log_close()`：先加锁 `EnterCriticalSection`，刷盘并关闭文件、置 `g_log_ready = 0`，解锁后再 `DeleteCriticalSection` 销毁锁 | 【新】 |
| 397–411 | `log_access()`：**先在锁外调 `time_now()`**（缩短持锁时间、提高并发），再加锁 `fprintf` 写入五字段 `时间 \| IP \| 方法 路径 \| 状态码 \| 字节数` 并立刻 `fflush(g_log)`（确保现场 `type access.log` 马上能看到最新记录），最后解锁 | 【新】 |

---

### 5. 访问统计页 `/stats`（413～557 行，扩展项 4 加分项！）

| 真实行号 | 代码作用与细节 | 标记 |
|---|---|---|
| 416–427 | 定义统计上限 `MAX_STAT_PATHS = 512`、`StatEntry{path[256], count}` 结构体，以及独立临界区 `g_stat_lock`（不和日志锁 `g_log_lock` 抢同一把锁，降低并发争用） | 【新】 |
| 429–442 | `stats_init()` 初始化统计临界区并清零计数器；`stats_close()` 在停机时销毁临界区（必须在 `pool_shutdown()` 之后调用） | 【新】 |
| 444–465 | `stats_record(path)`：加锁后先把 `g_total_requests++`，再遍历 `g_stats[0..g_stat_count-1]` 用 `strcmp` 找已有路径，找到就 `count++` 并解锁返回；没找到且未满 512 条则追加新项（初始 `count = 1`），最后解锁 | 【已学】/【新】 |
| 468–486 | `sort_stats(arr, n)`：与目录排序同款的基础双层 `for` 选择排序——按 `count` **降序**排，次数相同时按 `path` 字典序升序，清晰好懂且零回调函数指针 | 【已学】 |
| 488–510 | `stats_render_html()` **锁外快照排序技巧**：498–506 行只在临界区内拷贝 `total`、`n` 和一份 `snap` 快照就立刻 `LeaveCriticalSection`；509–510 行在锁外完成 `sort_stats()` 并截取 `top = (n < 10) ? n : 10`，避免排序和拼 HTML 阻塞其他 15 个工作线程 | 【新】 |
| 512–533 | `malloc(16384)` 分配 HTML 缓冲区，用 `snprintf` + `append_text` 拼出带内嵌 CSS 的统计卡片、总请求数与表头 | 【已学】 |
| 534–548 | 若 `top == 0` 显示“暂无访问记录”；否则循环输出前 `top` 名，每条路径同样做 `html_escape`（防 XSS）与 `url_encode`（安全链接） | 【已学】/【新】 |
| 550–557 | 追加“返回首页”链接与页脚，`free(snap)` 释放临时快照数组，返回 `html` 交给 `main.c:142` 发送完毕后释放 | 【已学】 |

---

## 三、组长抽查 / 答辩自测题（6 题，含参考答案）

1. **Q：为什么不用 `strstr(url_path, "..")` 一行代码搞定路径穿越检查？**
   - **A**：`strstr` 会误伤合法文件名（比如 `v1..2.txt`）。我们用 `check_path_segments` 按 `/` 逐段切分，只拦截“整段正好等于 `..`”的穿越段，同时配合拦截反斜杠 `\`、段尾 `.` / 空格和 Windows 保留设备名，既准确又严密。
2. **Q：`is_inside_root()` 第 150 行为什么要检查 `absfull[rl] == '\0' || absfull[rl] == '\\'`？**
   - **A**：防止目录名前缀碰撞。假设根目录是 `C:\www`，如果只比前 6 个字符，同级目录 `C:\www2\secret.txt` 也会通过前缀匹配；加上下一字符必须是结束符或分隔符的边界检查，就能彻底堵死这个漏洞。
3. **Q：`scan_dir()` 第 257 行如果漏写 `_findclose(h)` 会有什么后果？**
   - **A**：每次访问目录页都会泄漏一个系统查找句柄；服务器运行一段时间或经过压测后，句柄耗尽会导致 `_findfirst` 全部失败，目录页变成空白。
4. **Q：为什么 `files_render_dir()` 末尾只 `free(ents)` 却不 `free(html)`？**
   - **A**：`ents` 是函数内部扫描排序用的临时数组，拼完 HTML 就没用了，立刻释放；而 `html` 是要返回给调用方 `main.c` 发送给浏览器的，必须等 `main.c:162` 发完响应后再 `free(html)`。
5. **Q：`log_access()` 写日志为什么要加 `CRITICAL_SECTION` 锁，写完还要 `fflush`？**
   - **A**：16 个工作线程并发写同一个 `access.log`，不加锁会导致多行字符交错粘在一起；`fflush` 强制把内存缓冲区立刻刷到磁盘，否则现场查看日志文件会看不到刚刚发生的请求。
6. **Q：`stats_render_html()` 第 498–506 行为什么要先 `memcpy` 出一份 `snap` 快照再解锁排序，而不是直接在锁里对 `g_stats` 排序？**
   - **A**：① 在锁里做排序和 HTML 拼接会拉长持锁时间，卡住其他 15 个正在调 `stats_record()` 的工作线程；② 直接原地重排 `g_stats` 虽能工作，但拷贝快照后完全在锁外排序，并发性能更好、代码也更安全。

---

**下一步**：阅读最后一篇 **[TUTORIAL_A_NET_POOL.md](TUTORIAL_A_NET_POOL.md)**（成员 A：网络层 + 16 线程固定线程池 + 主控分发）。
