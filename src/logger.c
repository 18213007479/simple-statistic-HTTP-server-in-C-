/*
 * logger.c —— 访问日志实现（成员 C 负责）
 * ===========================================================================
 * 关键设计点：
 *   1) fopen(..., "a")：追加模式打开，重启服务器不会覆盖历史记录
 *   2) CRITICAL_SECTION 互斥锁：确保多个线程同时写日志时整行原子写入、不串行
 *   3) fflush(g_log)：每次写完立刻刷盘，查看 access.log 立即可见
 */
#include "logger.h"

static FILE            *g_log   = NULL;
static CRITICAL_SECTION g_mutex;
static int              g_ready = 0;

int logger_init(const char *path)
{
    g_log = fopen(path, "a");
    if (!g_log) {
        fprintf(stderr, "[log] 无法打开日志文件 %s\n", path);
        return -1;
    }
    InitializeCriticalSection(&g_mutex);
    g_ready = 1;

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
    if (g_log) {
        fflush(g_log);
        fclose(g_log);
        g_log = NULL;
    }
    g_ready = 0;
    LeaveCriticalSection(&g_mutex);
    DeleteCriticalSection(&g_mutex);
}

void logger_access(const char *ip, const char *method, const char *path,
                   int status, long bytes)
{
    char now[64];

    if (!g_ready) return;

    /* 先在锁外格式化当前时间，缩短持锁时间 */
    time_now(now, sizeof(now));

    EnterCriticalSection(&g_mutex);
    if (g_log) {
        fprintf(g_log, "%s | %s | %s %s | %d | %ld\n",
                now, ip, method, path, status, bytes);
        fflush(g_log);
    }
    LeaveCriticalSection(&g_mutex);
}
