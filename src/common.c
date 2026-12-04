/*
 * common.c —— 平台基础层实现（成员 A 负责）
 * ===========================================================================
 * 只包含两个基础能力：
 *   1) thread_spawn()：对 _beginthreadex 做一层极简包装
 *   2) time_now() / time_http()：线程安全的时间字符串格式化
 */
#include "common.h"

/* ---------------------------------------------------------------------------
 * 一、启动工作线程
 * ---------------------------------------------------------------------------
 * 为什么用 _beginthreadex 而不是 CreateThread？
 *   C 标准库里部分状态（例如 errno）在多线程下需要独立初始化，
 *   _beginthreadex 会帮我们自动做好这些初始化。
 *
 * 为什么要立刻 CloseHandle((HANDLE)h)？
 *   CloseHandle 不会杀死线程，只是告诉系统：主线程以后不去等待它，
 *   等这个线程自己 return 0 时直接回收资源（即 detached 分离线程）。
 */
int thread_spawn(ThreadFunc fn, void *arg)
{
    uintptr_t h = _beginthreadex(NULL, 0, fn, arg, 0, NULL);
    if (h == 0) return -1;
    CloseHandle((HANDLE)h);
    return 0;
}

/* ---------------------------------------------------------------------------
 * 二、线程安全的时间格式化
 * ---------------------------------------------------------------------------
 * 为什么不能用普通的 localtime() / gmtime()？
 *   普通版本返回一个全局静态指针，多个线程同时调用会互相覆盖。
 *   带 _s 后缀的 localtime_s / gmtime_s 把结果写到调用者自己的局部变量 tmv 里，
 *   每个线程栈上各有一份，互不干扰。
 */
void time_now(char *buf, size_t n)
{
    time_t    t = time(NULL);
    struct tm tmv;

    if (localtime_s(&tmv, &t) != 0) {
        snprintf(buf, n, "1970-01-01 00:00:00");
        return;
    }
    strftime(buf, n, "%Y-%m-%d %H:%M:%S", &tmv);
}

void time_http(char *buf, size_t n)
{
    time_t    t = time(NULL);
    struct tm tmv;

    if (gmtime_s(&tmv, &t) != 0) {
        snprintf(buf, n, "Thu, 01 Jan 1970 00:00:00 GMT");
        return;
    }
    strftime(buf, n, "%a, %d %b %Y %H:%M:%S GMT", &tmv);
}
