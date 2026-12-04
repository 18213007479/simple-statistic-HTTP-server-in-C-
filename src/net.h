/*
 * net.h —— 网络层接口（成员 A 负责，对应题库第 (1)(7) 条）
 * ===========================================================================
 * 把 Winsock2 的原始接口包装成 8 个清晰的函数，上层不需要直接操作
 * WSAStartup、sockaddr_in 或循环 send。
 */
#ifndef NET_H
#define NET_H
#include "common.h"

/* 表示一个客户端连接：套接字 + 客户端 IP 字符串（记日志用） */
typedef struct {
    SOCKET sock;
    char   ip[64];
} Conn;

/* 初始化与清理 Winsock2（程序启动/退出各调用一次） */
int  net_init(void);
void net_cleanup(void);

/* 在指定端口开始监听 TCP 连接（socket -> setsockopt -> bind -> listen）。
 * 成功返回监听套接字，失败返回 INVALID_SOCKET。 */
SOCKET net_listen(unsigned short port, int backlog);

/* 等待并接收一个客户端连接，把套接字和 IP 写入 out。成功返回 0，失败返回 -1。 */
int net_accept(SOCKET srv, Conn *out);

/* 设置收发超时（秒），避免慢速或断网连接长期占住工作线程。 */
int net_set_timeout(SOCKET s, int seconds);

/* 读取一次数据，返回实际收到的字节数；<= 0 表示连接关闭、超时或出错。 */
int net_recv(SOCKET s, void *buf, size_t n);

/* 把 buf 中的 n 个字节完整发出（内部自动循环处理部分发送）。
 * 成功返回 0，对端断开或出错返回 -1。 */
int net_send_all(SOCKET s, const void *buf, size_t n);

/* 关闭套接字 */
void net_close(SOCKET s);

#endif /* NET_H */
