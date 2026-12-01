/*
 * main.c —— 简易 HTTP 静态文件服务器（C 语言课程大作业 · 第 8 题）
 * ===========================================================================
 * 本项目只实现题库的「基本功能要求」8 条，4 项扩展（Keep-Alive / POST /
 * 配置文件 / 统计页）均未实现，因此代码里没有相关分支，读起来是一条直线。
 *
 * 命令行：
 *   httpserver [-p 端口] [-r 网站根目录] [-l 日志文件] [-h]
 *     例：httpserver -p 8080 -r .\www -l access.log
 *
 * 三人分工与文件对应关系（答辩时按此说明）：
 *   成员 A：common.* / net.*        —— 平台封装、TCP 监听、多线程并发、连接管理
 *   成员 B：http.*                  —— 请求解析、响应构造、MIME、HEAD 语义
 *   成员 C：serve.* / logger.*      —— 路径安全、目录浏览、访问日志
 *
 * 主线程只做一件事：accept。每来一个连接就 spawn 一个线程，线程负责
 * 读请求 → 处理 → 回响应 → 关闭。这样 10 个以上浏览器同时访问不会互相排队。
 */
#include "common.h"
#include "net.h"
#include "http.h"
#include "serve.h"
#include "logger.h"

#define CONN_TIMEOUT_SEC  10      /* 单个连接读超时：防止客户端连上不发数据 */

static ServerConfig g_cfg;
static volatile int g_running      = 1;
static SOCKET       g_listen_sock  = INVALID_SOCKET;

/* ---------------------------------------------------------------------------
 * Ctrl+C 处理
 * ---------------------------------------------------------------------------
 * 主线程阻塞在 accept() 上，只把 g_running 置 0 是叫不醒它的。
 * 必须同时 close 监听套接字，accept 会立刻返回错误，主循环才能退出。
 */
static BOOL WINAPI console_handler(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        g_running = 0;
        if (g_listen_sock != INVALID_SOCKET) net_close(g_listen_sock);
        return TRUE;
    }
    return FALSE;
}

static void usage(const char *prog)
{
    printf("用法: %s [选项]\n"
           "  -p <端口>   监听端口（默认 8080）\n"
           "  -r <目录>   网站根目录（默认 .\\www）\n"
           "  -l <文件>   访问日志（默认 access.log，追加写）\n"
           "  -h          显示本帮助\n", prog);
}

/* ---------------------------------------------------------------------------
 * 处理一个已解析好的请求
 * ---------------------------------------------------------------------------
 * 返回状态码（写日志用），*bytes 填实际发出的响应正文字节数。
 *
 * 分流顺序按「先便宜后昂贵」排：
 *   方法检查（纯字符串比较） → 路径映射（需要 stat 磁盘）
 *   → 目录页（需要遍历） → 打开文件（需要 IO）
 */
static int handle_request(Conn *c, HttpRequest *req, long *bytes)
{
    char  full[2048], mime[128];
    int   head_only = strcmp(req->method, "HEAD") == 0;
    int   rc, n;
    long  len;
    FILE *fp;

    *bytes = 0;

    /* ---- 1. 方法检查：本题只要求 GET 与 HEAD ---- */
    if (strcmp(req->method, "GET") != 0 && !head_only) {
        n = http_send_error(c->sock, 405, "Method Not Allowed",
                            "本服务器仅支持 GET 与 HEAD 方法", head_only,
                            "Allow: GET, HEAD\r\n");
        if (n > 0) *bytes = (long)n;
        return 405;
    }

    /* ---- 2. 路径映射（含路径安全检查） ---- */
    rc = serve_resolve(&g_cfg, req->path, full, sizeof(full), mime, sizeof(mime));

    /* ---- 3. 是目录：生成浏览页 ---- */
    if (rc == 1) {
        char *html = serve_dir_page(req->path, full);
        if (!html) {
            n = http_send_error(c->sock, 500, "Internal Server Error",
                                "目录列表生成失败", head_only, NULL);
            if (n > 0) *bytes = (long)n;
            return 500;
        }
        len = (long)strlen(html);
        if (http_send_head(c->sock, 200, "OK", "text/html; charset=utf-8",
                           len, NULL) == 0)
            http_send_body(c->sock, html, (size_t)len, head_only);
        free(html);
        *bytes = head_only ? 0 : len;
        return 200;
    }

    /* ---- 4. 403 / 404 / 500 ---- */
    if (rc != 0) {
        int   code   = (rc == 403) ? 403 : (rc == 404) ? 404 : 500;
        const char *reason = (rc == 403) ? "Forbidden" :
                             (rc == 404) ? "Not Found" : "Internal Server Error";
        char detail[HTTP_MAX_TARGET + 256];
        const char *hint = (rc == 403) ?
            "路径被拒绝或文件不可读（路径穿越请求已被安全模块拦截）" :
            (rc == 404 ? "请求的文件在网站根目录下不存在" : "服务器内部错误");

        snprintf(detail, sizeof(detail), "%s。请求路径：%s", hint, req->target);
        n = http_send_error(c->sock, code, reason, detail, head_only, NULL);
        if (n > 0) *bytes = (long)n;
        return code;
    }

    /* ---- 5. 普通文件：求长度 → 发头 → 发正文 ---- */
    fp = fopen(full, "rb");                  /* ★ "rb"：二进制模式，见教程第 13 章 */
    if (!fp) {
        n = http_send_error(c->sock, 403, "Forbidden",
                            "文件存在但无读取权限", head_only, NULL);
        if (n > 0) *bytes = (long)n;
        return 403;
    }
    /* fseek 到末尾再 ftell = 文件字节数。这个数必须精确，
     * 否则浏览器会一直等剩余数据（Content-Length 不符）。 */
    if (fseek(fp, 0, SEEK_END) != 0 || (len = ftell(fp)) < 0) {
        fclose(fp);
        n = http_send_error(c->sock, 500, "Internal Server Error",
                            "无法获取文件长度", head_only, NULL);
        if (n > 0) *bytes = (long)n;
        return 500;
    }
    rewind(fp);                              /* ★ 回到开头，否则一个字节都读不到 */

    if (http_send_head(c->sock, 200, "OK", mime, len, NULL) == 0)
        http_send_file(c->sock, fp, len, head_only);
    fclose(fp);

    /* HEAD 请求只发了头，日志里的字节数记 0（没有正文） */
    *bytes = head_only ? 0 : len;
    return 200;
}

/* 在缓冲区里找 \r\n\r\n，返回它后面的偏移；找不到返回 0。
 * 为什么要找它？因为 TCP 是字节流，一次 recv 可能只收到半个请求头，
 * 必须等收到空行才能确定「请求头完整了」。 */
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

/* ---------------------------------------------------------------------------
 * 每个连接一个线程，跑完就结束（本项目没有 Keep-Alive）
 * ---------------------------------------------------------------------------
 * 流程：读满请求头 → 解析 → 处理 → 记日志 → 关闭
 */
static void client_worker(void *arg)
{
    Conn  *c = (Conn *)arg;
    char   buf[HTTP_MAX_RAW + 4096];
    size_t used = 0, eoh = 0;
    int    n;

    net_set_timeout(c->sock, CONN_TIMEOUT_SEC);

    /* ---- 1. 反复 recv，直到看到 \r\n\r\n ---- */
    while (used < sizeof(buf) - 1) {
        eoh = find_eoh(buf, used);
        if (eoh != 0) break;                                  /* 头收全了 */
        n = net_recv(c->sock, buf + used, sizeof(buf) - 1 - used);
        if (n <= 0) break;                                    /* 对端关闭 / 超时 */
        used += (size_t)n;
        buf[used] = '\0';                                     /* 保证可当字符串用 */
    }

    if (eoh == 0) {
        /* 一个字节都没收到：客户端连上就断，不算一次请求，不记日志 */
        if (used > 0) {
            http_send_error(c->sock, 400, "Bad Request",
                            "请求头不完整或超过服务器上限", 0, NULL);
            logger_access(c->ip, "-", "-", 400, 0);
        }
    } else if (eoh > HTTP_MAX_RAW) {
        http_send_error(c->sock, 400, "Bad Request",
                        "请求头超过服务器上限", 0, NULL);
        logger_access(c->ip, "-", "-", 400, 0);
    } else {
        char        raw[HTTP_MAX_RAW + 1];
        HttpRequest req;
        long        bytes = 0;
        int         status;

        memcpy(raw, buf, eoh);
        raw[eoh] = '\0';

        if (http_parse(raw, eoh, &req) != 0) {
            http_send_error(c->sock, 400, "Bad Request",
                            "请求行或请求头格式非法", 0, NULL);
            logger_access(c->ip, "-", "-", 400, 0);
        } else {
            status = handle_request(c, &req, &bytes);
            logger_access(c->ip, req.method, req.target, status, bytes);
        }
    }

    net_close(c->sock);
    free(c);
}

int main(int argc, char **argv)
{
    int port = 8080;
    char root_in[1024];
    char log_path[1024];
    int  i;
    SOCKET srv;

    snprintf(root_in,  sizeof(root_in),  "./www");
    snprintf(log_path, sizeof(log_path), "access.log");
    snprintf(g_cfg.index_file, sizeof(g_cfg.index_file), "index.html");

    /* ---- 1. 解析命令行 ---- */
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc)
            port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc)
            snprintf(root_in, sizeof(root_in), "%s", argv[++i]);
        else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc)
            snprintf(log_path, sizeof(log_path), "%s", argv[++i]);
        else if (strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "未知参数: %s\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
    }
    if (port < 1 || port > 65535) {
        fprintf(stderr, "端口必须在 1~65535 之间\n");
        return 1;
    }

    /* ---- 2. 依次初始化五层，任何一层失败都要回滚已初始化的部分 ---- */
    SetConsoleOutputCP(CP_UTF8);          /* 让 cmd 正确显示中文提示 */
    SetConsoleCtrlHandler(console_handler, TRUE);

    if (net_init() != 0) return 1;

    if (serve_init_root(root_in, &g_cfg) != 0) {
        fprintf(stderr, "网站根目录无效或不存在: %s\n", root_in);
        net_cleanup();
        return 1;
    }
    if (logger_init(log_path) != 0) { net_cleanup(); return 1; }

    srv = net_listen((unsigned short)port, 128);   /* backlog 128，够 100 并发 */
    if (srv == INVALID_SOCKET) { logger_close(); net_cleanup(); return 1; }
    g_listen_sock = srv;

    printf("==========================================================\n");
    printf("  MiniHttpd/1.0  简易 HTTP 静态文件服务器（第8题 基本要求版）\n");
    printf("----------------------------------------------------------\n");
    printf("  监听端口   : %d\n", port);
    printf("  网站根目录 : %s\n", g_cfg.root);
    printf("  默认首页   : %s\n", g_cfg.index_file);
    printf("  访问日志   : %s\n", log_path);
    printf("  并发模型   : 每连接一线程\n");
    printf("  浏览器访问 : http://127.0.0.1:%d/\n", port);
    printf("  按 Ctrl+C 停止\n");
    printf("==========================================================\n");
    fflush(stdout);

    /* ---- 3. 主循环：只做 accept，处理交给线程 ---- */
    while (g_running) {
        Conn *c = (Conn *)malloc(sizeof(Conn));
        if (!c) continue;
        if (net_accept(srv, c) != 0) {
            free(c);
            if (!g_running) break;        /* 被 Ctrl+C 唤醒的正常退出 */
            continue;
        }
        if (thread_spawn(client_worker, c) != 0) {
            net_close(c->sock);           /* 线程创建失败：关掉连接，别泄漏 */
            free(c);
        }
    }

    printf("\n正在关闭服务器...\n");
    if (g_listen_sock != INVALID_SOCKET) net_close(g_listen_sock);
    logger_close();
    net_cleanup();
    return 0;
}
