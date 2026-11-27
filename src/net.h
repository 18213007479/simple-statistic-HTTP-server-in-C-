/*
 * net.h —— 网络层接口（对应题库第 (1)(7) 条）
 * ===========================================================================
 * 这一层只做一件事：把 Winsock 的字节收发包装成「不会出错的名字」。
 * 上层（main.c / http.c）拿到 socket_t 之后，不需要直接面对 send/recv
 * 的返回值语义差异。
 */
#ifndef NET_H
#define NET_H
#include "common.h"

/* 一个已建立的连接 = 套接字 + 对端 IP（日志要用） */
typedef struct {
    socket_t sock;
    char     ip[64];
} Conn;

/* 进程级初始化：WSAStartup 必须在使用任何 socket 函数之前调用一次。
 * 返回 0 成功，-1 失败。 */
int  net_init(void);
/* 进程退出前调用，与 net_init 配对 */
void net_cleanup(void);

/* 监听：创建 → 设 SO_REUSEADDR → bind → listen。
 * 成功返回监听套接字；失败返回 BAD_SOCKET 并已打印原因。 */
socket_t net_listen(unsigned short port, int backlog);

/* 接受一个连接：阻塞等待，成功后把套接字和客户端 IP 填进 out。
 * 返回 0 成功，-1 失败。 */
int net_accept(socket_t srv, Conn *out);

/* 设置收超时（秒）。防止客户端连上后一个字节都不发，把线程永久占住。 */
int net_set_timeout(socket_t s, int seconds);

/* 收一次，返回实际收到的字节数；<=0 表示对端关闭或出错。
 * 注意：TCP 是字节流，一次 recv 不保证收完整个请求，必须配合循环。 */
int net_recv(socket_t s, void *buf, size_t n);

/* 把 n 个字节「全部」发出去。send 可能只发出去一部分，所以内部循环。
 * 返回 0 全部发出，-1 对端已断开。 */
int net_send_all(socket_t s, const void *buf, size_t n);

void net_close(socket_t s);

#endif /* NET_H */
