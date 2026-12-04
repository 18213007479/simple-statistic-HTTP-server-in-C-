/*
 * main.c —— 服务器主控与请求分发（成员 A 负责，对应题库第 (1)(7) 条）
 * ===========================================================================
 * 只实现题库「基本功能要求」8 条，流程是一条直线：
 *   解析参数 -> 初始化网络/根目录/日志 -> 监听端口 -> 主循环 accept
 *   -> 每个连接开一个工作线程（带并发上限保护）
 *   -> 工作线程：收请求头 -> http_parse -> serve_resolve -> 发响应 -> 写日志 -> 关闭
 */
#include "common.h"
#include "net.h"
#include "http.h"
#include "serve.h"
#include "logger.h"

#define CONN_TIMEOUT_SEC  10      /* 单连接收发超时（秒） */
#define MAX_WORKERS       256     /* 并发工作线程数上限，防止极端压测把内存耗尽 */

static ServerConfig   g_cfg;
static volatile int   g_running        = 1;
static volatile LONG  g_active_workers = 0;
static SOCKET         g_listen_sock    = INVALID_SOCKET;

/* Ctrl+C 退出处理：关闭监听套接字唤醒阻塞在 accept() 的主线程 */
static BOOL WINAPI console_handler(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        g_running = 0;
        if (g_listen_sock != INVALID_SOCKET) {
            net_close(g_listen_sock);
            g_listen_sock = INVALID_SOCKET;
        }
        return TRUE;
    }
    return FALSE;
}

static void usage(const char *prog)
{
    printf("用法: %s [选项]\n"
           "  -p <端口>   监听端口（默认 8080）\n"
           "  -r <目录>   网站根目录（默认 ./www）\n"
           "  -l <文件>   访问日志（默认 access.log，追加写）\n"
           "  -h          显示本帮助\n", prog);
}

/* ---------------------------------------------------------------------------
 * 处理一个已经解析好的请求，返回 HTTP 状态码并通过 *bytes 传出正文字节数
 * --------------------------------------------------------------------------- */
static int handle_request(Conn *c, const HttpRequest *req, long *bytes)
{
    char  full[2048], mime[128];
    int   head_only = strcmp(req->method, "HEAD") == 0;
    int   rc, n;
    long  len;
    FILE *fp;

    *bytes = 0;

    /* 1. 方法检查：只支持 GET 和 HEAD，其他方法回 405 */
    if (strcmp(req->method, "GET") != 0 && !head_only) {
        n = http_send_error(c->sock, 405, "Method Not Allowed",
                            "本服务器仅支持 GET 与 HEAD 方法", head_only,
                            "Allow: GET, HEAD\r\n");
        if (n > 0) *bytes = (long)n;
        return 405;
    }

    /* 2. 路径映射与安全拦截 */
    rc = serve_resolve(&g_cfg, req->path, full, sizeof(full), mime, sizeof(mime));

    /* 3. 目录浏览 */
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
                           len, NULL) == 0 &&
            http_send_body(c->sock, html, (size_t)len, head_only) == 0) {
            *bytes = head_only ? 0 : len;
        }
        free(html);
        return 200;
    }

    /* 4. 错误状态码（403 / 404 / 500） */
    if (rc != 0) {
        int         code   = (rc == 403) ? 403 : (rc == 404) ? 404 : 500;
        const char *reason = (rc == 403) ? "Forbidden" :
                             (rc == 404) ? "Not Found" : "Internal Server Error";
        const char *hint   = (rc == 403) ?
            "路径被拒绝或文件不可读（路径穿越请求已被安全模块拦截）" :
            (rc == 404 ? "请求的文件在网站根目录下不存在" : "服务器内部错误");
        char detail[HTTP_MAX_TARGET + 256];

        snprintf(detail, sizeof(detail), "%s。请求路径：%s", hint, req->target);
        n = http_send_error(c->sock, code, reason, detail, head_only, NULL);
        if (n > 0) *bytes = (long)n;
        return code;
    }

    /* 5. 返回静态文件 */
    fp = fopen(full, "rb");
    if (!fp) {
        n = http_send_error(c->sock, 403, "Forbidden",
                            "文件存在但无读取权限", head_only, NULL);
        if (n > 0) *bytes = (long)n;
        return 403;
    }
    if (fseek(fp, 0, SEEK_END) != 0 || (len = ftell(fp)) < 0) {
        fclose(fp);
        n = http_send_error(c->sock, 500, "Internal Server Error",
                            "无法获取文件长度", head_only, NULL);
        if (n > 0) *bytes = (long)n;
        return 500;
    }
    rewind(fp);

    if (http_send_head(c->sock, 200, "OK", mime, len, NULL) == 0 &&
        http_send_file(c->sock, fp, len, head_only) == 0) {
        *bytes = head_only ? 0 : len;
    }
    fclose(fp);
    return 200;
}

/* 在已读数据里查找 "\r\n\r\n"，返回请求头总长度；还没收全则返回 0 */
static size_t find_eoh(const char *buf, size_t used)
{
    size_t i;
    if (used < 4) return 0;
    for (i = 0; i + 3 < used; ++i) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            return i + 4;
        }
    }
    return 0;
}

/* 循环接收直到看全请求头（\r\n\r\n），返回头长度；出错/超时/超限返回 0 */
static size_t recv_http_header(SOCKET s, char *buf, size_t cap, size_t *out_used)
{
    size_t used = 0;

    while (used < cap - 1) {
        int    n = net_recv(s, buf + used, cap - 1 - used);
        size_t eoh;
        if (n <= 0) break;
        used += (size_t)n;
        buf[used] = '\0';
        eoh = find_eoh(buf, used);
        if (eoh != 0) {
            *out_used = used;
            return eoh;
        }
    }
    *out_used = used;
    return 0;
}

/* ---------------------------------------------------------------------------
 * 工作线程函数（Windows _beginthreadex 规定签名：unsigned __stdcall fn(void *)）
 * --------------------------------------------------------------------------- */
static unsigned __stdcall client_worker(void *arg)
{
    Conn  *c = (Conn *)arg;
    char   buf[HTTP_MAX_RAW + 1];
    size_t used = 0, eoh;

    net_set_timeout(c->sock, CONN_TIMEOUT_SEC);
    eoh = recv_http_header(c->sock, buf, sizeof(buf), &used);

    if (eoh == 0) {
        /* 仅当客户端确实发了数据却没发完/超长时才回 400 并记日志 */
        if (used > 0) {
            int n = http_send_error(c->sock, 400, "Bad Request",
                                    "请求头不完整或超过服务器上限", 0, NULL);
            logger_access(c->ip, "-", "-", 400, n > 0 ? (long)n : 0);
        }
    } else {
        HttpRequest req;
        long        bytes = 0;

        buf[eoh] = '\0';
        if (http_parse(buf, eoh, &req) != 0) {
            int n = http_send_error(c->sock, 400, "Bad Request",
                                    "请求行或请求头格式非法", 0, NULL);
            logger_access(c->ip, "-", "-", 400, n > 0 ? (long)n : 0);
        } else {
            int status = handle_request(c, &req, &bytes);
            logger_access(c->ip, req.method, req.target, status, bytes);
        }
    }

    net_close(c->sock);
    free(c);
    InterlockedDecrement(&g_active_workers);
    return 0;
}

int main(int argc, char **argv)
{
    int    port = 8080;
    char   root_in[1024];
    char   log_path[1024];
    int    i;
    SOCKET srv;

    snprintf(root_in,  sizeof(root_in),  "./www");
    snprintf(log_path, sizeof(log_path), "access.log");
    snprintf(g_cfg.index_file, sizeof(g_cfg.index_file), "index.html");

    /* 1. 解析命令行参数 */
    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
            snprintf(root_in, sizeof(root_in), "%s", argv[++i]);
        } else if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) {
            snprintf(log_path, sizeof(log_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "-h") == 0) {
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

    /* 2. 初始化网络、网站根目录与日志 */
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(console_handler, TRUE);

    if (net_init() != 0) return 1;
    if (serve_init_root(root_in, &g_cfg) != 0) {
        fprintf(stderr, "网站根目录无效或不存在: %s\n", root_in);
        net_cleanup();
        return 1;
    }
    if (logger_init(log_path) != 0) {
        net_cleanup();
        return 1;
    }

    srv = net_listen((unsigned short)port, 128);
    if (srv == INVALID_SOCKET) {
        logger_close();
        net_cleanup();
        return 1;
    }
    g_listen_sock = srv;

    printf("==========================================================\n");
    printf("  MiniHttpd/1.0  简易 HTTP 静态文件服务器（第8题 基本要求版）\n");
    printf("----------------------------------------------------------\n");
    printf("  监听端口   : %d\n", port);
    printf("  网站根目录 : %s\n", g_cfg.root);
    printf("  默认首页   : %s\n", g_cfg.index_file);
    printf("  访问日志   : %s\n", log_path);
    printf("  并发模型   : 每连接一线程（上限 %d）\n", MAX_WORKERS);
    printf("  浏览器访问 : http://127.0.0.1:%d/\n", port);
    printf("  按 Ctrl+C 停止\n");
    printf("==========================================================\n");
    fflush(stdout);

    /* 3. 主循环：只负责 accept，收发全部交给工作线程 */
    while (g_running) {
        Conn *c = (Conn *)malloc(sizeof(Conn));
        if (!c) { Sleep(10); continue; }

        if (net_accept(srv, c) != 0) {
            free(c);
            if (!g_running) break;
            continue;
        }

        if (InterlockedIncrement(&g_active_workers) > MAX_WORKERS) {
            InterlockedDecrement(&g_active_workers);
            http_send_error(c->sock, 503, "Service Unavailable",
                            "服务器当前并发连接数已达上限，请稍后重试", 0, NULL);
            logger_access(c->ip, "-", "-", 503, 0);
            net_close(c->sock);
            free(c);
            continue;
        }

        if (thread_spawn(client_worker, c) != 0) {
            InterlockedDecrement(&g_active_workers);
            net_close(c->sock);
            free(c);
        }
    }

    printf("\n正在等待活跃连接结束...\n");
    if (g_listen_sock != INVALID_SOCKET) {
        net_close(g_listen_sock);
        g_listen_sock = INVALID_SOCKET;
    }
    /* 等待正在执行的工作线程退出，避免 logger_close 释放锁时线程仍在写日志 */
    for (i = 0; i < 20 && g_active_workers > 0; ++i) Sleep(100);

    logger_close();
    net_cleanup();
    return 0;
}
