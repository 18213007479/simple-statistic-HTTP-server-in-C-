/*
 * http.h —— HTTP 协议层接口（对应题库第 (2)(3)(5) 条）
 * ===========================================================================
 * 这一层负责「把字节翻译成请求」和「把数据包装成响应」，不碰磁盘、不碰线程。
 *
 * 分界很清晰：
 *   进来：一段原始字节（char* + 长度）  →  http_parse()  →  HttpRequest 结构体
 *   出去：HttpRequest 决定状态码和内容  →  http_send_*()  →  字节流
 *
 * 这样做的好处是 http.c 可以脱离网络单独测试（喂一段字符串就行）。
 */
#ifndef HTTP_H
#define HTTP_H
#include "common.h"
#include "net.h"

/* 三个上限，防止恶意超长请求把栈撑爆。
 * 缓冲区大小一律用「宏 + sizeof」的方式引用，改一处即可。 */
#define HTTP_MAX_TARGET  2048        /* 请求目标(路径)最长 */
#define HTTP_MAX_QUERY   1024        /* ? 后面的查询串最长 */
#define HTTP_MAX_RAW     (16 * 1024) /* 整个请求头的上限 */

/* 解析结果：一个请求解析完就长这样 */
typedef struct {
    char method[16];                 /* "GET" / "HEAD" */
    char target[HTTP_MAX_TARGET];    /* 原始请求目标，含 ?query，日志要用原文 */
    char version[16];                /* "HTTP/1.1" */
    char path[HTTP_MAX_TARGET];      /* ★ 已 URL 解码、已去掉 ?query 的路径 */
    char query[HTTP_MAX_QUERY];      /* ? 后面的部分 */
    char host[256];                  /* Host 头 */
    char connection[32];             /* Connection 头 */
    long content_length;             /* Content-Length 头（GET 通常没有） */
    int  header_count;               /* 解析到几个头，用于限制上限 */
} HttpRequest;

/* 解析一段原始请求。返回 0 成功，-1 表示畸形请求（调用方应回 400）。 */
int http_parse(const char *raw, size_t len, HttpRequest *r);

/* URL 解码：把 %2e%2e 还原成 ..，把 %20 还原成空格。
 * 返回 0 成功；-1 表示非法转义（如单独一个 %）或出现 %00。 */
int url_decode(const char *src, char *dst, size_t dstsz);

/* 按扩展名查 Content-Type，查不到返回 application/octet-stream */
const char *mime_of(const char *path);

/* ---- 响应构造 ---- */
/* 发响应头。length 是正文的字节数（HEAD 请求也要填真实长度）。
 * extra 可以塞额外头（如 "Allow: GET, HEAD\r\n"），没有就传 NULL。 */
int http_send_head(socket_t s, int code, const char *reason,
                   const char *ctype, long length, const char *extra);

/* 发一个完整的错误页（头 + HTML 正文）。返回正文长度，失败返回 -1。
 * 返回值用来填日志里的「字节数」字段。 */
int http_send_error(socket_t s, int code, const char *reason,
                    const char *detail, int head_only, const char *extra);

/* 发正文；head_only=1 时什么都不发（HEAD 语义） */
int http_send_body(socket_t s, const char *body, size_t len, int head_only);

/* 从已打开的文件发正文，按 8192 字节分块 */
int http_send_file(socket_t s, FILE *fp, long length, int head_only);

/* ---- 目录页要用的小工具 ---- */
/* HTML 转义：文件名里如果有 < > & " 必须转义，否则会破坏页面甚至造成 XSS */
void html_escape(const char *in, char *out, size_t outsz);
/* URL 编码：中文文件名、空格、# 等字符放进 href 前必须编码 */
void url_encode(const char *in, char *out, size_t outsz);

#endif /* HTTP_H */
