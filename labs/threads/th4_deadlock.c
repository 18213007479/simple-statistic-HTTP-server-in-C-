/*
 * th4_deadlock.c —— 死锁：两个人各拿一把钥匙，都在等对方那把
 * ===========================================================================
 * 场景（真实项目里非常常见）：
 *   线程 1 要同时改「用户表」和「订单表」：先锁用户，再锁订单
 *   线程 2 要同时改这两张表：先锁订单，再锁用户
 *   两人几乎同时开始 → 各拿到一把 → 都在等对方手里的 → 永远等下去
 *
 * 本程序把这个场景缩成两把锁，并做两件事：
 *   1) 演示死锁：主线程等 3 秒发现没结束，判定死锁并打印分析
 *   2) 演示解法：把加锁顺序统一成「永远先 A 后 B」，同样两个线程正常跑完
 *
 * 注意：程序自己会结束（主线程检测到超时就 exit），不会卡住你的终端。
 *
 * 编译：gcc -O2 -Wall -Wextra -std=c11 th4_deadlock.c -o th4.exe
 */
#include <stdio.h>
#include <windows.h>
#include <process.h>

static CRITICAL_SECTION g_a1;          /* 第一幕用的锁（会被死锁永久占住） */
static CRITICAL_SECTION g_b1;
static CRITICAL_SECTION g_a2;          /* 第二幕另起一套，不受第一幕影响 */
static CRITICAL_SECTION g_b2;
static volatile LONG    g_done = 0;

/* ---------------------------------------------------------------------------
 * 死锁版：线程 1 先 A 后 B，线程 2 先 B 后 A
 * ------------------------------------------------------------------------- */
static unsigned __stdcall t_first_ab(void *arg)
{
    (void)arg;
    EnterCriticalSection(&g_a1);
    printf("  线程1：拿到 A\n");
    Sleep(100);                       /* 给对方时间拿到 B */
    printf("  线程1：想要 B ...\n");
    EnterCriticalSection(&g_b1);      /* ← 如果 B 被线程2占着，就卡在这里 */
    printf("  线程1：拿到 B，完成任务\n");
    LeaveCriticalSection(&g_b1);
    LeaveCriticalSection(&g_a1);
    InterlockedIncrement(&g_done);
    return 0;
}

static unsigned __stdcall t_first_ba(void *arg)
{
    (void)arg;
    EnterCriticalSection(&g_b1);
    printf("  线程2：拿到 B\n");
    Sleep(100);
    printf("  线程2：想要 A ...\n");
    EnterCriticalSection(&g_a1);      /* ← 如果 A 被线程1占着，就卡在这里 */
    printf("  线程2：拿到 A，完成任务\n");
    LeaveCriticalSection(&g_a1);
    LeaveCriticalSection(&g_b1);
    InterlockedIncrement(&g_done);
    return 0;
}

/* ---------------------------------------------------------------------------
 * 正确版：两个线程都用「先 A 后 B」的固定顺序
 * ------------------------------------------------------------------------- */
static unsigned __stdcall t_ordered(void *arg)
{
    long id = (long)(intptr_t)arg;

    EnterCriticalSection(&g_a2);      /* ← 所有人第一步都抢 A */
    Sleep(50);
    EnterCriticalSection(&g_b2);      /* ← 第二步才抢 B */
    printf("  线程%ld：拿到 A 和 B，完成任务\n", id);
    LeaveCriticalSection(&g_b2);
    LeaveCriticalSection(&g_a2);

    InterlockedIncrement(&g_done);
    return 0;
}

int main(void)
{
    HANDLE hs[2];
    DWORD  r;

    SetConsoleOutputCP(CP_UTF8);
    InitializeCriticalSection(&g_a1);
    InitializeCriticalSection(&g_b1);
    InitializeCriticalSection(&g_a2);
    InitializeCriticalSection(&g_b2);

    /* ---------------- 第一幕：制造死锁 ---------------- */
    printf("=== 第一幕：加锁顺序相反（线程1: A→B，线程2: B→A）===\n");
    g_done = 0;

    hs[0] = (HANDLE)_beginthreadex(NULL, 0, t_first_ab, NULL, 0, NULL);
    hs[1] = (HANDLE)_beginthreadex(NULL, 0, t_first_ba, NULL, 0, NULL);

    r = WaitForMultipleObjects(2, hs, TRUE, 3000);   /* 最多等 3 秒 */

    if (r == WAIT_TIMEOUT) {
        printf("\n  >>> 3 秒过去了，两个线程一个都没结束 —— 死锁。\n\n");
        printf("  为什么：\n");
        printf("    线程1 持有 A，等 B；线程2 持有 B，等 A。\n");
        printf("    这是一个环：A → 线程1 → B → 线程2 → A。\n");
        printf("    环上的每个人都在等下一个，没有一个人会主动放手，\n");
        printf("    所以它们会永远等下去（除非进程被杀）。\n\n");
        printf("  三个必要条件（缺一个就不会死锁）：\n");
        printf("    ① 互斥：一把锁同时只能一个人持有\n");
        printf("    ② 持有并等待：拿着自己的，还要别人的\n");
        printf("    ③ 循环等待：等待关系连成一个环\n");
        printf("\n  还有一个现实后果：这两个线程**永远收不回来**。\n");
        printf("    它们的栈、句柄一直占着，没有任何办法让它们退出——\n");
        printf("    所以下面第二幕只能另起一对新锁，不能复用这一对。\n");
        printf("    真实服务器里出现死锁，唯一的处理方式是重启进程。\n");
    } else {
        printf("\n  意外：没有死锁（这次调度恰好错开了）。重跑几次试试。\n");
    }

    /* ---------------- 第二幕：统一顺序，问题消失 ---------------- */
    printf("\n=== 第二幕：统一加锁顺序（两个线程都是 A→B，用另一对锁）===\n");
    g_done = 0;

    hs[0] = (HANDLE)_beginthreadex(NULL, 0, t_ordered, (void *)(intptr_t)1, 0, NULL);
    hs[1] = (HANDLE)_beginthreadex(NULL, 0, t_ordered, (void *)(intptr_t)2, 0, NULL);

    r = WaitForMultipleObjects(2, hs, TRUE, 3000);

    if (r == WAIT_OBJECT_0) {
        printf("\n  两个线程都正常完成 —— 破坏了「循环等待」这个条件。\n");
        printf("  代价：线程2 可能要白白等一会儿（即使它只想用 B）。\n");
        printf("  这就是用「性能」换「确定性」，绝大多数项目都这么换。\n");
    } else {
        printf("\n  第二幕也超时了 —— 说明代码写错了，检查加锁顺序。\n");
    }

    printf("\n--- 实用规则 ---\n");
    printf("  1) 一个线程里需要多把锁时，**全项目统一一个加锁顺序**，写进注释；\n");
    printf("  2) 临界区里不要调用「可能阻塞很久」的函数（读文件、发网络、Sleep）；\n");
    printf("  3) 临界区里不要再去抢另一把锁——除非你确定顺序和别人一致。\n");

    return 0;
}
