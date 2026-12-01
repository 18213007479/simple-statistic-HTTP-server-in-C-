/*
 * logger.c —— 访问日志实现
 * ===========================================================================
 * 这个文件很短，但它是全项目唯一「多个线程同时写同一份资源」的地方，
 * 所以有三个必须讲清楚的点：
 *
 *   1) 为什么用 "a" 而不是 "w"
 *      "w" 每次打开都会把文件清空。日志必须追加。
 *
 *   2) 为什么写一行要加锁
 *      fprintf 内部虽然有自己的锁，但「一次请求 = 一行」的原子性靠它保证不了；
 *      两个线程交错写会出现半行数据。所以整行包在临界区里。
 *
 *   3) 为什么写完立刻 fflush
 *      数据先写进 FILE 的内存缓冲区，攒够才落盘。不 fflush 的话，
 *      你在另一个窗口 type access.log 看到的可能是几分钟前的内容，
 *      调试时会误判「日志没生效」。加上 fflush 保证这一行立刻可见。
 */
#include "logger.h"

static FILE            *g_log   = NULL;
static CRITICAL_SECTION g_mutex;
static int              g_ready = 0;      /* 初始化成功才允许写 */

int logger_init(const char *path)
{
    /* "a" = 追加写，不存在则创建；不会清空已有内容 */
    g_log = fopen(path, "a");
    if (!g_log) {
        fprintf(stderr, "[log] 无法打开日志文件 %s\n", path);
        return -1;
    }
    InitializeCriticalSection(&g_mutex);
    g_ready = 1;

    /* 打一行分隔，方便区分每次启动 */
    {
        char now[64];
        time_now(now, sizeof(now));
        fprintf(g_log, "# ---- MiniHttpd 启动 %s ----\n", now);
        fflush(g_log);
    }
    return 0;
}

void logger_close(void)
{
    if (!g_ready) return;
    EnterCriticalSection(&g_mutex);
    if (g_log) { fflush(g_log); fclose(g_log); g_log = NULL; }
    g_ready = 0;
    LeaveCriticalSection(&g_mutex);
    DeleteCriticalSection(&g_mutex);
}

void logger_access(const char *ip, const char *method, const char *path,
                   int status, long bytes)
{
    char now[64];

    if (!g_ready) return;

    /* 先算时间再进临界区：临界区越短，线程争用越少。
     * time_now 内部用 localtime_s（线程安全版本），本身不需要加锁。 */
    time_now(now, sizeof(now));

    EnterCriticalSection(&g_mutex);
    if (g_log) {
        fprintf(g_log, "%s | %s | %s %s | %d | %ld\n",
                now, ip, method, path, status, bytes);
        fflush(g_log);
    }
    LeaveCriticalSection(&g_mutex);
}
