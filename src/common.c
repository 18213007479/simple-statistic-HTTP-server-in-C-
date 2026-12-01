/*
 * common.c —— 平台基础层实现
 * ===========================================================================
 * 只有两个函数，但都是上层绕不开的：
 *   thread_spawn() —— 把「Windows 线程创建」的四个参数收成一个 (函数, 参数)
 *   time_now() / time_http() —— 时间格式化，注意 localtime_s / gmtime_s 的区别
 */
#include "common.h"

/* ---------------------------------------------------------------------------
 * 一、线程启动
 * ---------------------------------------------------------------------------
 * Windows 的 _beginthreadex 要求线程函数是：
 *     unsigned __stdcall f(void *arg)
 * 我们对外提供的接口是 void (*)(void *)，返回值类型对不上，
 * 所以要用一个「跳板函数」thread_thunk 做转接，把参数打包在 ThreadCtx 里。
 *
 * 为什么不直接用 CreateThread？因为 _beginthreadex 会为线程初始化 C 运行库
 * 的每线程数据（errno、strtok 状态等），用裸 CreateThread 调 CRT 函数在
 * 多线程下是不安全的。这是 MSVC/MinGW 都推荐的做法。
 */
typedef struct {
    thread_fn fn;
    void     *arg;
} ThreadCtx;

static unsigned __stdcall thread_thunk(void *p)
{
    ThreadCtx *ctx = (ThreadCtx *)p;
    thread_fn  fn  = ctx->fn;
    void      *arg = ctx->arg;

    free(ctx);          /* ctx 只用来传参，进线程第一件事就释放 */
    fn(arg);            /* 真正的业务函数 */
    return 0;
}

int thread_spawn(thread_fn fn, void *arg)
{
    ThreadCtx *ctx = (ThreadCtx *)malloc(sizeof(ThreadCtx));
    uintptr_t  h;

    if (!ctx) return -1;
    ctx->fn  = fn;
    ctx->arg = arg;

    h = _beginthreadex(NULL, 0, thread_thunk, ctx, 0, NULL);
    if (h == 0) { free(ctx); return -1; }

    /* 关掉句柄 = 让线程「分离」：它跑完自动回收，主线程不用等也不会泄漏。
     * 注意 CloseHandle 不会终止线程，只是放弃对它的控制权。 */
    CloseHandle((HANDLE)h);
    return 0;
}

/* ---------------------------------------------------------------------------
 * 二、时间格式化
 * ---------------------------------------------------------------------------
 * 两个函数的区别只有一处：localtime_s 给本地时间，gmtime_s 给 UTC 时间。
 * 日志给人看 → 本地时间；HTTP Date 头给程序解析 → 必须是 GMT。
 *
 * 这两个 _s 结尾的函数是 VS/MinGW 的安全版本，参数顺序是 (输出, 输入)，
 * 和 POSIX 的 localtime_r(输入, 输出) 正好相反，别记混。
 */
void time_now(char *buf, size_t n)
{
    time_t   t = time(NULL);
    struct tm tmv;
    localtime_s(&tmv, &t);
    strftime(buf, n, "%Y-%m-%d %H:%M:%S", &tmv);
}

void time_http(char *buf, size_t n)
{
    time_t   t = time(NULL);
    struct tm tmv;
    gmtime_s(&tmv, &t);
    /* RFC 7231 规定的格式：Fri, 27 Nov 2026 07:30:00 GMT
     * %a=星期缩写 %b=月份缩写，程序没有调用 setlocale，所以固定英文。 */
    strftime(buf, n, "%a, %d %b %Y %H:%M:%S GMT", &tmv);
}
