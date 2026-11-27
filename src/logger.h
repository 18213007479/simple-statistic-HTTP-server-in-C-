/*
 * logger.h —— 访问日志接口（对应题库第 (8) 条）
 * ===========================================================================
 * 日志格式（答辩要求「格式规范、内容正确」）：
 *
 *   时间 | 客户端IP | 方法 请求路径 | 状态码 | 响应字节数
 *   2026-11-27 15:30:01 | 127.0.0.1 | GET /index.html | 200 | 2020
 *
 * 五个字段分别对应题库原文的五个要求，一个不多一个不少。
 */
#ifndef LOGGER_H
#define LOGGER_H
#include "common.h"

/* 以追加方式打开日志文件（不存在则创建）。返回 0 成功，-1 失败。 */
int  logger_init(const char *path);

/* 刷盘并关闭。进程退出前必须调用，否则最后几行可能还在缓冲区里。 */
void logger_close(void);

/* 记一行。注意这个函数是多线程共享的，内部已经加了锁。
 * bytes 是响应正文的字节数，HEAD 请求填 0。 */
void logger_access(const char *ip, const char *method, const char *path,
                   int status, long bytes);

#endif /* LOGGER_H */
