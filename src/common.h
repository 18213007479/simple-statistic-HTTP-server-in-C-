/*
 * common.h —— Windows 平台基础层
 * ===========================================================================
 * 本题要求「Linux socket 或 Windows Winsock 二选一」，本项目选 Windows/Winsock。
 *
 * 本文件集中了三类基础功能：
 *   1) 位掩码简化宏：IS_DIR / IS_REG（把 (st.st_mode & _S_IFDIR) != 0 缩短）
 *   2) 大小写无关比较：str_caseeq（避免 _stricmp(...)==0 的 ==0 反转错误）
 *   3) 线程启动函数：thread_spawn（封装 _beginthreadex 的跳板函数）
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

/* ---- 路径分隔符：Windows 用反斜杠 ---- */
#define PATH_SEP        '\\'

/* ---- 文件状态：_stat 能同时回答"存在吗""是目录吗""多大" ---- */
#define IS_DIR(st)      (((st).st_mode & _S_IFDIR) != 0)
#define IS_REG(st)      (((st).st_mode & _S_IFREG) != 0)

/* ---- 字符串：HTTP 头名不区分大小写，所以比较时不能用 strcmp ---- */
#define str_caseeq(a, b)      (_stricmp((a), (b)) == 0)

/* 启动一个「分离(detached)」的后台线程：线程跑完自己结束，主线程不等待它。
 * 成功返回 0，失败返回 -1。 */
typedef void (*thread_fn)(void *arg);
int thread_spawn(thread_fn fn, void *arg);

/* 时间格式化：日志用本地时间，HTTP Date 头必须用 GMT 时间 */
void time_now(char *buf, size_t n);    /* 2026-11-27 15:30:00 */
void time_http(char *buf, size_t n);   /* Fri, 27 Nov 2026 07:30:00 GMT */

#endif /* COMMON_H */
