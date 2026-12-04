/*
 * logger.h —— 访问日志接口（成员 C 负责，对应题库第 (8) 条）
 * ===========================================================================
 * 日志格式（五个字段严格对应作业要求）：
 *   时间 | 客户端IP | 方法 请求路径 | 状态码 | 响应字节数
 *   2026-12-05 15:30:01 | 127.0.0.1 | GET /index.html | 200 | 2020
 */
#ifndef LOGGER_H
#define LOGGER_H
#include "common.h"

/* 以追加方式打开日志文件（不存在则创建）。成功返回 0，失败返回 -1。 */
int  logger_init(const char *path);

/* 刷新缓冲区并关闭日志文件 */
void logger_close(void);

/* 写入一条访问日志（内部已加互斥锁，多线程并发安全）。
 * bytes 为响应正文字节数，HEAD 请求记 0。 */
void logger_access(const char *ip, const char *method, const char *path,
                   int status, long bytes);

#endif /* LOGGER_H */
