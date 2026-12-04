/*
 * common.h —— Windows 平台基础层（成员 A 负责）
 * ===========================================================================
 * 集中放置全项目共用的头文件、基础宏、线程启动函数和时间格式化函数：
 *   1) IS_DIR / IS_REG：判断文件状态是目录还是普通文件
 *   2) str_caseeq / str_ncaseeq：大小写无关比较（HTTP 头、扩展名、Windows 路径要用）
 *   3) thread_spawn：启动一个分离(detached)的工作线程
 *   4) time_now / time_http：格式化日志时间与 HTTP Date 头时间
 */
#ifndef COMMON_H
#define COMMON_H

/* 必须在 <windows.h> 之前定义 WIN32_LEAN_AND_MEAN，
 * 避免它自动引入旧版 winsock.h 与 winsock2.h 冲突。 */
#ifndef WIN32_LEAN_AND_MEAN
# define WIN32_LEAN_AND_MEAN
#endif

/* 头文件顺序不能乱：winsock2.h 必须放在 windows.h 前面 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>
#include <io.h>
#include <direct.h>
#include <sys/stat.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <ctype.h>

/* Windows 路径分隔符 */
#define PATH_SEP        '\\'

/* 判断 _stat 结果是目录还是普通文件 */
#define IS_DIR(st)      (((st).st_mode & _S_IFDIR) != 0)
#define IS_REG(st)      (((st).st_mode & _S_IFREG) != 0)

/* 大小写无关比较：返回 1 表示相等，0 表示不等（比直接写 _stricmp(...) == 0 更不易写反） */
#define str_caseeq(a, b)      (_stricmp((a), (b)) == 0)
#define str_ncaseeq(a, b, n)  (_strnicmp((a), (b), (n)) == 0)

/* 线程函数统一签名（Windows _beginthreadex 固定要求这种格式） */
typedef unsigned (__stdcall *ThreadFunc)(void *arg);

/* 启动一个后台工作线程；线程结束后系统自动回收，主线程不需要等待。
 * 成功返回 0，失败返回 -1。 */
int thread_spawn(ThreadFunc fn, void *arg);

/* 时间格式化：日志用本地时间，HTTP Date 响应头按协议规定用 GMT 时间 */
void time_now(char *buf, size_t n);    /* 例：2026-12-05 15:30:00 */
void time_http(char *buf, size_t n);   /* 例：Sat, 05 Dec 2026 07:30:00 GMT */

#endif /* COMMON_H */
