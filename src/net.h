/*
 * net.h —— 公共平台头、基础宏与网络收发接口（成员 A 负责）
 * ===========================================================================
 * 全项目只包含 3 个模块，严格对应 3 人分工：
 *   成员 A：net.h   + main.c   （网络监听、16 线程固定线程池、主控分发）
 *   成员 B：http.h  + http.c   （HTTP/1.1 请求解析、MIME 查表、响应发送）
 *   成员 C：files.h + files.c  （三层路径安全、目录浏览 HTML、访问日志）
 */
#ifndef NET_H
#define NET_H

#ifndef WIN32_LEAN_AND_MEAN
# define WIN32_LEAN_AND_MEAN
#endif

/* 顺序要求：winsock2.h 必须在 windows.h 之前 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>
#include <io.h>
#include <sys/stat.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <ctype.h>

#define PATH_SEP             '\\'
#define IS_DIR(st)           (((st).st_mode & _S_IFDIR) != 0)
#define IS_REG(st)           (((st).st_mode & _S_IFREG) != 0)
#define str_caseeq(a, b)     (_stricmp((a), (b)) == 0)
#define str_ncaseeq(a, b, n) (_strnicmp((a), (b), (n)) == 0)

/* 客户端连接：套接字 + 客户端 IP 字符串（记日志用） */
typedef struct {
    SOCKET sock;
    char   ip[64];
} Conn;

/* 网络收发基础工具（实现在 main.c） */
int  net_recv(SOCKET s, void *buf, size_t n);
int  net_send_all(SOCKET s, const void *buf, size_t n);

/* 线程安全的时间格式化（实现在 main.c） */
void time_now(char *buf, size_t n);   /* 本地时间：2026-12-05 15:30:00 */
void time_http(char *buf, size_t n);  /* GMT 时间：Sat, 05 Dec 2026 07:30:00 GMT */

#endif /* NET_H */
