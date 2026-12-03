/*
 * th3_locked.c —— 同一个计数，三种写法对比：正确性和代价
 * ===========================================================================
 * 三种做法：
 *   ① 不加锁              —— 快，但结果错（见 th2）
 *   ② 临界区保护          —— 正确，但每次进出都要付代价
 *   ③ InterlockedIncrement —— 正确，且快；只能做「加一」这类单步操作
 *
 * 你会看到：② 比 ① 慢一个数量级，③ 几乎和 ① 一样快。
 * 这个对比决定了真实项目里该怎么选：
 *   - 简单计数            → 原子操作（③）
 *   - 保护一段代码        → 锁（②）
 *   - 什么都不做          → 一定错（①）
 *
 * 编译：gcc -O2 -Wall -Wextra -std=c11 th3_locked.c -o th3.exe
 */
#include <stdio.h>
#include <windows.h>
#include <process.h>

#define THREADS  8
#define LOOPS    200000L

static volatile LONG  g_raw    = 0;   /* ① 裸加 */
static volatile LONG  g_lock   = 0;   /* ② 加锁 */
static volatile LONG  g_atomic = 0;   /* ③ 原子操作 */
static CRITICAL_SECTION g_cs;

static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* ① 裸加：读-改-写，会丢 */
static unsigned __stdcall add_raw(void *arg)
{
    (void)arg;
    for (long i = 0; i < LOOPS; ++i) g_raw++;
    return 0;
}

/* ② 临界区：进锁 → 改 → 出锁。正确，但每次都要进出内核对象 */
static unsigned __stdcall add_lock(void *arg)
{
    (void)arg;
    for (long i = 0; i < LOOPS; ++i) {
        EnterCriticalSection(&g_cs);
        g_lock++;
        LeaveCriticalSection(&g_cs);
    }
    return 0;
}

/* ③ 原子加：由 CPU 的一条指令保证「读-改-写」不被打断，不需要锁 */
static unsigned __stdcall add_atomic(void *arg)
{
    (void)arg;
    for (long i = 0; i < LOOPS; ++i) InterlockedIncrement(&g_atomic);
    return 0;
}

typedef unsigned (__stdcall *worker_fn)(void *);

static double run(worker_fn fn, volatile LONG *target, long *out)
{
    HANDLE hs[THREADS];
    double t0;

    *target = 0;
    t0 = now_ms();

    for (int i = 0; i < THREADS; ++i)
        hs[i] = (HANDLE)_beginthreadex(NULL, 0, fn, NULL, 0, NULL);
    WaitForMultipleObjects(THREADS, hs, TRUE, INFINITE);
    for (int i = 0; i < THREADS; ++i) CloseHandle(hs[i]);

    *out = *target;
    return now_ms() - t0;
}

int main(void)
{
    long expect = (long)THREADS * LOOPS;
    long v1, v2, v3;
    double t1, t2, t3;

    SetConsoleOutputCP(CP_UTF8);
    InitializeCriticalSection(&g_cs);

    printf("目标：%d 个线程 × %ld 次 = %ld\n\n", THREADS, LOOPS, expect);
    printf("%-14s %12s %12s %10s\n", "做法", "结果", "耗时(ms)", "相对①");
    printf("--------------------------------------------------------------\n");

    t1 = run(add_raw,    &g_raw,    &v1);
    t2 = run(add_lock,   &g_lock,   &v2);
    t3 = run(add_atomic, &g_atomic, &v3);

    printf("%-14s %12ld %12.1f %10s\n", "① 不加锁", v1, t1, "1.0x");
    printf("%-14s %12ld %12.1f %9.1fx\n", "② 临界区", v2, t2, t2 / t1);
    printf("%-14s %12ld %12.1f %9.1fx\n", "③ 原子操作", v3, t3, t3 / t1);

    printf("--------------------------------------------------------------\n");
    printf("结果是否正确：① %s   ② %s   ③ %s\n",
           v1 == expect ? "对" : "错",
           v2 == expect ? "对" : "错",
           v3 == expect ? "对" : "错");

    printf("\n为什么②比③慢：\n");
    printf("  ② 每次都「进锁 + 出锁」，即使没人和你抢，也要改锁的内部状态；\n");
    printf("     有人抢的时候，还要进操作系统内核挂起等待。\n");
    printf("  ③ 是 CPU 的一条指令（lock xadd），硬件保证不被打断，不进内核。\n");
    printf("\n但③只能用在做「一步就能完成」的操作上（加一、交换、比较后交换）。\n");
    printf("如果要保证「先读文件、再算、再写日志」这一整段不被打断，只能用②。\n");

    DeleteCriticalSection(&g_cs);
    return 0;
}
