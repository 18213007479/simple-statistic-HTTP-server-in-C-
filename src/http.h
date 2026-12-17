/*
 * http.h —— HTTP/1.1 协议层接口（成员 B 负责，对应题库第 (2)(3)(5) 条）
 * ===========================================================================
 * 职责边界：不碰磁盘、不碰线程，只做「请求字节 -> HttpRequest」和「响应发送」。
 */
#ifndef HTTP_H
#define HTTP_H
#include "net.h"

#define HTTP_MAX_TARGET  2048
#define HTTP_MAX_QUERY   1024
#define HTTP_MAX_RAW     (16 * 1024)
#define HTTP_MAX_BODY    4096

typedef struct {
    char method[16];                 /* "GET" / "HEAD" / "POST" */
    char target[HTTP_MAX_TARGET];    /* 原始请求目标（含 ?query），日志用原文 */
    char version[16];                /* "HTTP/1.1" / "HTTP/1.0" */
    char path[HTTP_MAX_TARGET];      /* 去 ?query 且已 URL 解码的路径 */
    char query[HTTP_MAX_QUERY];      /* ? 后面的查询串 */
    char host[256];                  /* Host 请求头 */
    char connection[32];             /* Connection 请求头 */
    long content_length;             /* Content-Length 头 */
    int  header_count;               /* 请求头个数（上限 64） */
} HttpRequest;

/* 解析完整请求头（必须以 \r\n\r\n 结尾）。成功返回 0，畸形返回 -1。 */
int         http_parse(const char *raw, size_t len, HttpRequest *r);

/* URL 编解码、表单字段解析、HTML 转义与 MIME 查表 */
int         url_decode(const char *src, char *dst, size_t dstsz);
void        url_encode(const char *in, char *out, size_t outsz);
int         form_get_field(const char *body, const char *key, char *out, size_t outsz);
void        html_escape(const char *in, char *out, size_t outsz);
const char *mime_of(const char *path);

/* 响应发送（head_only=1 时仅发响应头、不发正文，实现 HEAD 语义） */
int http_send_head(SOCKET s, int code, const char *reason,
                   const char *ctype, long length, const char *extra);
int http_send_body(SOCKET s, const char *body, size_t len, int head_only);
int http_send_file(SOCKET s, FILE *fp, long length, int head_only);
int http_send_error(SOCKET s, int code, const char *reason,
                    const char *detail, int head_only, const char *extra);

#endif /* HTTP_H */
