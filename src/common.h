/*
 * common.h —— Windows 平台基础层
 * ===========================================================================
 * 本题要求「Linux socket 或 Windows Winsock 二选一」，本项目选 Windows/Winsock，
 * 因此这里只有一套 API，没有任何 #ifdef 跨平台分支 —— 读代码时不用在两套实现
 * 之间来回跳。
 *
 * 本文件集中了四类"平台相关的名字"，把它们统一成短名字，让上层代码只写一次：
 *   1) 套接字类型与关闭函数      SOCKET / closesocket
 *   2) 路径分隔符与文件状态      '\\' / _stat
 *   3) 互斥锁                    CRITICAL_SECTION
 *   4) 大小写无关的字符串比较    _stricmp
 */
#ifndef COMMON_H
#define COMMON_H

/* WIN32_LEAN_AND_MEAN 必须定义在 <windows.h> 之前，
 * 否则 windows.h 会把 winsock.h（1.x 老版本）也拉进来，
 * 和我们要用的 winsock2.h 里的同名结构体冲突，报几百条重定义错误。 */
#ifndef WIN32_LEAN_AND_MEAN
# define WIN32_LEAN_AND_MEAN
#endif

/* 顺序很重要：winsock2.h 必须在 windows.h 之前 */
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
#include <stdarg.h>
#include <stdint.h>
#include <time.h>
#include <ctype.h>

/* ---- 套接字：统一成短名字 ---- */
typedef SOCKET socket_t;
#define BAD_SOCKET      INVALID_SOCKET      /* 失败值，注意不是 -1 也不是 NULL */
#define sock_close(s)   closesocket(s)      /* Windows 上关闭套接字不叫 close */

/* ---- 路径：Windows 用反斜杠；拼接路径时统一用这个宏，避免写死 ---- */
#define PATH_SEP        '\\'

/* ---- 文件状态：_stat 能同时回答"存在吗""是目录吗""多大" ---- */
typedef struct _stat StatBuf;
#define DO_STAT(p, st)  _stat((p), (st))
#define IS_DIR(st)      (((st).st_mode & _S_IFDIR) != 0)
#define IS_REG(st)      (((st).st_mode & _S_IFREG) != 0)

/* ---- 互斥锁：四个函数配成一对，必须 init 与 destroy 成对出现 ---- */
typedef CRITICAL_SECTION mutex_t;
#define mutex_init(m)     InitializeCriticalSection(m)
#define mutex_lock(m)     EnterCriticalSection(m)
#define mutex_unlock(m)   LeaveCriticalSection(m)
#define mutex_destroy(m)  DeleteCriticalSection(m)

/* ---- 线程：Windows 线程函数必须是 unsigned __stdcall 返回值 ---- */
#define THREAD_CALL     unsigned __stdcall

/* ---- 字符串：HTTP 头名不区分大小写，所以比较时不能用 strcmp ---- */
#define str_caseeq(a, b)      (_stricmp((a), (b)) == 0)
#define str_ncaseeq(a, b, n)  (_strnicmp((a), (b), (n)) == 0)

/* 启动一个「分离(detached)」的后台线程：线程跑完自己结束，主线程不等待它。
 * 成功返回 0，失败返回 -1。 */
typedef void (*thread_fn)(void *arg);
int thread_spawn(thread_fn fn, void *arg);

/* 时间格式化：日志用本地时间，HTTP Date 头必须用 GMT 时间 */
void time_now(char *buf, size_t n);    /* 2026-11-27 15:30:00 */
void time_http(char *buf, size_t n);   /* Fri, 27 Nov 2026 07:30:00 GMT */

#endif /* COMMON_H */
