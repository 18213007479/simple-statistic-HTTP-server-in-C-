/*
 * net.c —— 网络层实现（Windows / Winsock 版）
 * ===========================================================================
 * 建一个能用的 TCP 服务器只有四步固定套路：
 *     WSAStartup → socket → bind → listen → 循环 accept
 * 这四步在任何 Windows 网络程序里都长一样，属于「照抄」级别的内容。
 * 真正需要理解的是每个函数的返回值语义和三个坑：
 *     坑1  SO_REUSEADDR     —— 不加它，服务器重启会 bind 失败
 *     坑2  recv 一次读不完  —— TCP 是字节流，必须循环读到 \r\n\r\n
 *     坑3  send 一次发不完  —— 内部缓冲区满时只发一部分，必须循环
 */
#include "net.h"

/* WSAStartup 填出来的 Winsock 版本信息，留着便于排查问题 */
static WSADATA g_wsa;
static int     g_wsa_ok = 0;

int net_init(void)
{
    /* MAKEWORD(2,2) = 请求 Winsock 2.2 版本。
     * 返回 0 表示成功，非 0 是具体的 WSA 错误码（如 10091 版本不支持）。 */
    if (WSAStartup(MAKEWORD(2, 2), &g_wsa) != 0) {
        fprintf(stderr, "[net] WSAStartup 失败（错误码 %d）\n", WSAGetLastError());
        return -1;
    }
    g_wsa_ok = 1;
    return 0;
}

void net_cleanup(void)
{
    if (g_wsa_ok) { WSACleanup(); g_wsa_ok = 0; }
}

SOCKET net_listen(unsigned short port, int backlog)
{
    SOCKET srv;
    struct sockaddr_in addr;
    int on = 1;

    /* AF_INET=IPv4，SOCK_STREAM=TCP，IPPROTO_TCP=协议号。
     * 失败返回 INVALID_SOCKET（在 Windows 上等于 (SOCKET)(~0)，不是 -1）。 */
    srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) {
        fprintf(stderr, "[net] socket() 失败（错误码 %d）\n", WSAGetLastError());
        return INVALID_SOCKET;
    }

    /* ★ 坑 1：服务器被 Ctrl+C 停掉后，端口会进入 TIME_WAIT（约 2 分钟）。
     * 这段时间内再 bind 同一端口会失败（WSAEADDRINUSE）。
     * 设了 SO_REUSEADDR 就允许复用，调试时不用每次等两分钟。
     * setsockopt 的第 4 个参数在 Windows 上是 const char*，不是 void*。 */
    (void)setsockopt(srv, SOL_SOCKET, SO_REUSEADDR,
                     (const char *)&on, sizeof(on));

    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);   /* 所有网卡都能连；只想本机访问改成 inet_addr("127.0.0.1") */
    addr.sin_port        = htons(port);         /* ★ 端口必须转网络字节序（大端） */

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[net] bind(%u) 失败（错误码 %d）：端口可能已被占用\n",
                (unsigned)port, WSAGetLastError());
        closesocket(srv);
        return INVALID_SOCKET;
    }

    /* backlog 是「已完成三次握手、等待 accept 的连接队列」上限。
     * 100 并发压测时如果 backlog 太小（如 5），多出来的连接会被拒绝或被系统丢掉。
     * 这里由调用方传 128。 */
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
    int len = (int)sizeof(peer);
    SOCKET cli = accept(srv, (struct sockaddr *)&peer, &len);

    if (cli == INVALID_SOCKET) return -1;

    out->sock  = cli;
    out->ip[0] = '\0';
    /* inet_ntop 把 4 字节网络序地址转成 "127.0.0.1" 这样的字符串。
     * 老教程里用 inet_ntoa，它返回静态缓冲区、不可重入，多线程下会互相覆盖。 */
    if (inet_ntop(AF_INET, &peer.sin_addr, out->ip, sizeof(out->ip)) == NULL)
        snprintf(out->ip, sizeof(out->ip), "0.0.0.0");
    return 0;
}

int net_set_timeout(SOCKET s, int seconds)
{
    /* ★ Windows 的 SO_RCVTIMEO 要的是 DWORD 毫秒数，
     * 而 Linux 要的是 struct timeval。这是两个平台差异最大的一处。
     * 超时后 recv 返回 SOCKET_ERROR，WSAGetLastError() 为 WSAETIMEDOUT。 */
    DWORD ms = (DWORD)seconds * 1000;
    return setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
}

int net_recv(SOCKET s, void *buf, size_t n)
{
    /* 第三个参数是 int，所以不能直接传 size_t（64 位下会截断） */
    return (int)recv(s, (char *)buf, (int)n, 0);
}

int net_send_all(SOCKET s, const void *buf, size_t n)
{
    const char *p    = (const char *)buf;
    size_t      left = n;

    /* ★ 坑 3：send 返回「这次发出去多少字节」，可能小于请求的字节数。
     * 只调用一次就把大文件发出去，客户端会一直等剩余数据，表现为图片显示一半。
     * 正确做法：循环直到 left == 0。
     * 为什么每次最多发 8192？TCP 发送缓冲区一般就这个量级，
     * 一次请求太大反而会被拆开并增加出错概率；分块发更容易控制进度。 */
    while (left > 0) {
        int chunk = (int)(left > 8192 ? 8192 : left);
        int sent  = (int)send(s, p, chunk, 0);
        if (sent <= 0) return -1;        /* 对端已断开（浏览器按了停止/关了标签页） */
        p    += sent;
        left -= (size_t)sent;
    }
    return 0;
}

void net_close(SOCKET s)
{
    if (s != INVALID_SOCKET) closesocket(s);
}
