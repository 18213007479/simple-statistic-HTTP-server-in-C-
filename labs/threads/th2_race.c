/*
 * th2_race.c —— 竞态条件：8 个线程同时给一个变量 +1，结果对不上
 * ===========================================================================
 * 这个实验回答一个问题：**为什么多线程写同一个变量会出错？**
 *
 * 做法：8 个线程，每个把 g_counter 加 20 万次。
 *       数学上结果应该是 8 × 20 万 = 160 万。
 *       但你会看到一个明显偏小的数，而且每次跑都不一样。
 *
 * 原因：C 语言的 `g_counter++` 在机器层面是三步：
 *       ① 从内存读到寄存器    ② 寄存器加 1    ③ 写回内存
 *       两个线程可能在 ① 和 ③ 之间交错：
 *       线程A读(100) → 线程B读(100) → A写(101) → B写(101)
 *       两次 +1 只留下一次的结果，丢了一次。
 *
 * 这不是「偶发 bug」，是**必然发生、但发生多少不确定**。
 *
 * 编译：gcc -O2 -Wall -Wextra -std=c11 th2_race.c -o th2.exe
 */
#include <stdio.h>
#include <windows.h>
#include <process.h>

#define THREADS  8
#define LOOPS    200000L
#define ROUNDS   3

/* volatile 的作用：告诉编译器「这个变量随时可能被别人改」，
 * 每次都必须真的去内存读写，不能缓存到寄存器里优化掉。
 * 少了它，-O2 可能把整个循环优化成一条加法，实验就失效了。 */
static volatile long g_counter = 0;

static unsigned __stdcall add_fn(void *arg)
{
    (void)arg;
    for (long i = 0; i < LOOPS; ++i) {
        g_counter++;              /* ← 读-改-写，三步，不是原子操作 */
    }
    return 0;
}

int main(void)
{
    long expect = (long)THREADS * LOOPS;

    SetConsoleOutputCP(CP_UTF8);

    printf("每次实验：%d 个线程，每个线程做 %ld 次 g_counter++\n", THREADS, LOOPS);
    printf("理论结果：%d × %ld = %ld\n\n", THREADS, LOOPS, expect);

    for (int r = 1; r <= ROUNDS; ++r) {
        HANDLE hs[THREADS];

        g_counter = 0;            /* 每一轮从 0 开始 */

        for (int i = 0; i < THREADS; ++i)
            hs[i] = (HANDLE)_beginthreadex(NULL, 0, add_fn, NULL, 0, NULL);

        WaitForMultipleObjects(THREADS, hs, TRUE, INFINITE);
        for (int i = 0; i < THREADS; ++i) CloseHandle(hs[i]);

        printf("第 %d 轮：实际 %8ld ｜ 少了 %7ld（%.2f%%）\n",
               r, g_counter, expect - g_counter,
               100.0 * (double)(expect - g_counter) / (double)expect);
    }

    printf("\n观察三点：\n");
    printf("  1) 每轮都少，说明不是偶然，是必然；\n");
    printf("  2) 少的数量每轮不同，说明**结果不确定**——这类 bug 最难复现；\n");
    printf("  3) 程序没有任何报错，只是「数不对」。这就是并发 bug 的典型形态。\n");
    printf("\n修法见 th3_locked.c：加锁，或者换成原子操作。\n");

    return 0;
}
