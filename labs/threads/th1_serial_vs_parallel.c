/*
 * th1_serial_vs_parallel.c —— 同一个任务，串行跑 vs 开线程并发跑
 * ===========================================================================
 * 这个实验回答一个问题：**开线程到底能快多少，为什么能快？**
 *
 * 跑两组对照：
 *   A. IO 型任务 —— 每个任务 90% 时间在「等」（Sleep 模拟读磁盘/等网络）
 *   B. CPU 型任务 —— 每个任务 100% 时间在算（纯循环加法）
 *
 * 结论预告（你自己跑一遍会看到）：
 *   A 组：32 个线程比 32 次串行快几十倍，**哪怕线程数远超 CPU 核数**
 *   B 组：线程数超过逻辑核数（16）之后，再开线程**不会更快**
 *
 * 这就是「并发」和「并行」的区别，也是你的 HTTP 服务器
 * 每连接开一个线程还能撑住 100 并发的原因。
 *
 * 编译：gcc -O2 -Wall -Wextra -std=c11 th1_serial_vs_parallel.c -o th1.exe
 * 说明：不需要 -lws2_32（这里不用网络），只需要 C 运行时的 _beginthreadex。
 */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <process.h>

#define IO_TASKS      32     /* 32 个任务：故意多于 16 个逻辑核 */
#define IO_WORK_MS   200     /* 每个任务「等」200 毫秒 */
#define CPU_TASKS     32
#define CPU_LOOPS  20000000L /* 每个任务 2000 万次加法，约几十毫秒 */

/* ---------------------------------------------------------------------------
 * 计时：用 QueryPerformanceCounter（高精度计数器），比 clock() 准
 * ------------------------------------------------------------------------- */
static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* ---------------------------------------------------------------------------
 * A 组任务：模拟「等」
 * ---------------------------------------------------------------------------
 * 真实服务器里，一个请求的大部分时间花在：
 *   等客户端把请求发完、等磁盘把文件读出来、等网卡把响应发出去
 * 这些时间里线程**不占 CPU**，只是被操作系统挂起。
 * Sleep(200) 就是「挂起 200 毫秒」的等价物。
 */
static unsigned __stdcall io_task(void *arg)
{
    (void)arg;
    Sleep(IO_WORK_MS);
    return 0;
}

/* ---------------------------------------------------------------------------
 * B 组任务：模拟「算」
 * ---------------------------------------------------------------------------
 * 纯计算，不让出 CPU。这种任务才是真正吃核的。
 * volatile 防止编译器把整个循环优化掉（结果没人用就可能被删）。
 */
static volatile long g_sink = 0;

static unsigned __stdcall cpu_task(void *arg)
{
    long id = (long)(intptr_t)arg;
    long s  = 0;
    for (long i = 0; i < CPU_LOOPS; ++i)
        s += i;
    g_sink += s + id;
    return 0;
}

/* ---------------------------------------------------------------------------
 * 跑 n 个任务：串行（主线程一个一个做）
 * ------------------------------------------------------------------------- */
static double run_serial_io(int n)
{
    double t0 = now_ms();
    for (int i = 0; i < n; ++i)
        Sleep(IO_WORK_MS);
    return now_ms() - t0;
}

static double run_serial_cpu(int n)
{
    double t0 = now_ms();
    for (int i = 0; i < n; ++i)
        cpu_task((void *)(intptr_t)i);
    return now_ms() - t0;
}

/* ---------------------------------------------------------------------------
 * 跑 n 个任务：并发（n 个线程同时跑，主线程用 WaitForMultipleObjects 等）
 * ------------------------------------------------------------------------- */
static double run_parallel_io(int n)
{
    HANDLE hs[64];
    double t0 = now_ms();

    for (int i = 0; i < n; ++i)
        hs[i] = (HANDLE)_beginthreadex(NULL, 0, io_task, NULL, 0, NULL);

    WaitForMultipleObjects((DWORD)n, hs, TRUE, INFINITE);

    for (int i = 0; i < n; ++i) CloseHandle(hs[i]);
    return now_ms() - t0;
}

static double run_parallel_cpu(int n)
{
    HANDLE hs[64];
    double t0 = now_ms();

    for (int i = 0; i < n; ++i)
        hs[i] = (HANDLE)_beginthreadex(NULL, 0, cpu_task,
                                       (void *)(intptr_t)i, 0, NULL);

    WaitForMultipleObjects((DWORD)n, hs, TRUE, INFINITE);

    for (int i = 0; i < n; ++i) CloseHandle(hs[i]);
    return now_ms() - t0;
}

int main(void)
{
    double serial, par;

    SetConsoleOutputCP(CP_UTF8);   /* 让 cmd 正确显示中文 */

    printf("本机逻辑处理器数: %lu\n\n", (unsigned long)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));

    /* ---- A 组：IO 型（大部分时间在等） ---- */
    printf("=== A. IO 型任务：每个任务只「等」%d ms，不占 CPU ===\n", IO_WORK_MS);

    serial = run_serial_io(IO_TASKS);
    par    = run_parallel_io(IO_TASKS);
    printf("  串行 %2d 个: %8.1f ms\n", IO_TASKS, serial);
    printf("  并发 %2d 个: %8.1f ms   加速 %.1f 倍\n", IO_TASKS, par, serial / par);
    printf("  ↑ 线程数（%d）超过逻辑核（16），照样快，因为它们都在「睡」\n\n", IO_TASKS);

    /* ---- B 组：CPU 型（一刻不停在算） ---- */
    printf("=== B. CPU 型任务：每个任务 %ld 万次加法，全程占满一个核 ===\n", CPU_LOOPS / 10000);

    serial = run_serial_cpu(CPU_TASKS / 4);       /* 串行只跑 8 个，否则太慢 */
    printf("  串行 %2d 个: %8.1f ms\n", CPU_TASKS / 4, serial);

    {
        const int ns[] = {8, 16, 32};
        for (int k = 0; k < 3; ++k) {
            int n = ns[k];
            double t = run_parallel_cpu(n);
            printf("  并发 %2d 个: %8.1f ms", n, t);
            if (k == 0) printf("   （8 <= 8 物理核，接近线性加速）");
            if (k == 1) printf("   （16 = 16 逻辑核，仍然接近线性）");
            if (k == 2) printf("   （32 > 16 核：线程要轮流上 CPU，不再加速）");
            printf("\n");
        }
    }

    printf("\n结论：\n");
    printf("  1) 任务是「等」的时候，线程越多越好，不受核数限制；\n");
    printf("  2) 任务是「算」的时候，超过核数就是白开，只会增加切换开销。\n");
    printf("  你的 HTTP 服务器属于第 1 种，所以 100 个线程不是浪费。\n");

    return 0;
}
