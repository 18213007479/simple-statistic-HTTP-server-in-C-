/*
 * http.h —— HTTP/1.1 协议层接口（成员 B 负责，对应题库第 (2)(3)(5) 条）
 * ===========================================================================
 * 这一层只做协议翻译：
 *   收进来：原始 HTTP 请求字节 -> http_parse() -> HttpRequest 结构体
 *   发出去：状态码/响应头/正文 -> http_send_*() -> 写入套接字
 * 本文件不碰磁盘文件，也不创建线程。
 */
#ifndef HTTP_H
#define HTTP_H
#include "common.h"
#include "net.h"

/* 缓冲上限：防止超长请求撑爆栈空间 */
#define HTTP_MAX_TARGET  2048        /* 请求路径最长字节数 */
#define HTTP_MAX_QUERY   1024        /* ? 后面的查询串最长字节数 */
#define HTTP_MAX_RAW     (16 * 1024) /* 整个请求头上限 16 KB */

/* 解析完成后的 HTTP 请求结构体 */
typedef struct {
    char method[16];                 /* 请求方法：如 "GET"、"HEAD" */
    char target[HTTP_MAX_TARGET];    /* 原始请求目标（含 ?query），日志用原文 */
    char version[16];                /* 协议版本：如 "HTTP/1.1" */
    char path[HTTP_MAX_TARGET];      /* 已去掉 ?query 且已 URL 解码的路径 */
    char query[HTTP_MAX_QUERY];      /* ? 后面的参数部分 */
    char host[256];                  /* Host 请求头 */
    char connection[32];             /* Connection 请求头 */
    long content_length;             /* Content-Length 头（没有时为 0） */
    int  header_count;               /* 解析到的请求头数量 */
} HttpRequest;

/* 解析完整请求头（必须包含末尾空行 \r\n\r\n）。成功返回 0，畸形返回 -1。 */
int http_parse(const char *raw, size_t len, HttpRequest *r);

/* URL 解码：把 %20 还原为空格、%2e 还原为 '.'。
 * 若遇到残缺 % 转义或危险的 %00 空字节，返回 -1。 */
int url_decode(const char *src, char *dst, size_t dstsz);

/* 根据文件名后缀查 MIME 类型，未收录则返回 application/octet-stream */
const char *mime_of(const char *path);

/* 发送 HTTP 响应头（extra 可传额外头如 "Allow: GET, HEAD\r\n"，无则传 NULL）。
 * 成功返回 0，失败返回 -1。 */
int http_send_head(SOCKET s, int code, const char *reason,
                   const char *ctype, long length, const char *extra);

/* 发送带状态码的 HTML 错误页。head_only=1 时只发响应头不发正文。
 * 成功返回实际发送的正文字节数（用于写日志），失败返回 -1。 */
int http_send_error(SOCKET s, int code, const char *reason,
                    const char *detail, int head_only, const char *extra);

/* 发送内存正文；head_only=1 时跳过正文（HEAD 语义） */
int http_send_body(SOCKET s, const char *body, size_t len, int head_only);

/* 分块发送已打开的文件正文（每次最多 8192 字节）；head_only=1 时跳过 */
int http_send_file(SOCKET s, FILE *fp, long length, int head_only);

/* 目录浏览页用的编码/转义工具 */
void html_escape(const char *in, char *out, size_t outsz);
void url_encode(const char *in, char *out, size_t outsz);

#endif /* HTTP_H */
