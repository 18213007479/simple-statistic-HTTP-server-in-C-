/*
 * net.c —— 网络层实现（成员 A 负责，Windows Winsock2 版）
 * ===========================================================================
 * TCP 服务器创建流程：
 *   WSAStartup -> socket -> setsockopt(SO_REUSEADDR) -> bind -> listen -> accept
 */
#include "net.h"

static WSADATA g_wsa;
static int     g_wsa_ok = 0;

int net_init(void)
{
    /* 请求 Winsock 2.2 版本；Windows 下必须先初始化 DLL 才能调 socket() */
    if (WSAStartup(MAKEWORD(2, 2), &g_wsa) != 0) {
        fprintf(stderr, "[net] WSAStartup 失败（错误码 %d）\n", WSAGetLastError());
        return -1;
    }
    g_wsa_ok = 1;
    return 0;
}

void net_cleanup(void)
{
    if (g_wsa_ok) {
        WSACleanup();
        g_wsa_ok = 0;
    }
}

SOCKET net_listen(unsigned short port, int backlog)
{
    SOCKET             srv;
    struct sockaddr_in addr;
    int                on = 1;

    srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) {
        fprintf(stderr, "[net] socket() 失败（错误码 %d）\n", WSAGetLastError());
        return INVALID_SOCKET;
    }

    /* 允许地址复用：重启服务器时不会因为旧连接的 TIME_WAIT 状态而 bind 失败 */
    (void)setsockopt(srv, SOL_SOCKET, SO_REUSEADDR,
                     (const char *)&on, sizeof(on));

    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);   /* 监听本机所有网卡 */
    addr.sin_port        = htons(port);         /* 端口号转为网络大端字节序 */

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[net] bind(%u) 失败（错误码 %d）：端口可能已被占用\n",
                (unsigned)port, WSAGetLastError());
        closesocket(srv);
        return INVALID_SOCKET;
    }

    /* backlog 是已完成握手、等待 accept 取走的连接队列长度 */
    if (listen(srv, backlog) < 0) {
        fprintf(stderr, "[net] listen() 失败（错误码 %d）\n", WSAGetLastError());
        closesocket(srv);
        return INVALID_SOCKET;
    }
    return srv;
}

int net_accept(SOCKET srv, Conn *out)
{
    struct sockaddr_in peer;
    int                len = (int)sizeof(peer);
    SOCKET             cli = accept(srv, (struct sockaddr *)&peer, &len);

    if (cli == INVALID_SOCKET) return -1;

    out->sock  = cli;
    out->ip[0] = '\0';
    /* 使用线程安全的 inet_ntop 把 4 字节 IPv4 地址转为字符串 */
    if (inet_ntop(AF_INET, &peer.sin_addr, out->ip, sizeof(out->ip)) == NULL)
        snprintf(out->ip, sizeof(out->ip), "0.0.0.0");
    return 0;
}

int net_set_timeout(SOCKET s, int seconds)
{
    /* Windows 下 SO_RCVTIMEO / SO_SNDTIMEO 传入毫秒数 DWORD */
    DWORD ms = (DWORD)seconds * 1000;
    if (setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms)) != 0)
        return -1;
    if (setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof(ms)) != 0)
        return -1;
    return 0;
}

int net_recv(SOCKET s, void *buf, size_t n)
{
    int want = (n > 65536) ? 65536 : (int)n;
    return (int)recv(s, (char *)buf, want, 0);
}

int net_send_all(SOCKET s, const void *buf, size_t n)
{
    const char *p    = (const char *)buf;
    size_t      left = n;

    /* TCP 是字节流，一次 send 不一定把全部数据发完，必须循环直到 left == 0 */
    while (left > 0) {
        int chunk = (int)(left > 8192 ? 8192 : left);
        int sent  = (int)send(s, p, chunk, 0);
        if (sent <= 0) return -1;
        p    += sent;
        left -= (size_t)sent;
    }
    return 0;
}

void net_close(SOCKET s)
{
    if (s != INVALID_SOCKET) closesocket(s);
}
