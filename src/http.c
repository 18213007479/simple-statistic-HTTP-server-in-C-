/*
 * http.c —— HTTP/1.1 协议层实现（成员 B 负责）
 * ===========================================================================
 * 负责：
 *   1) URL 编解码、HTML 转义
 *   2) 请求行与请求头解析（http_parse）
 *   3) 静态文件扩展名 -> Content-Type 映射表（mime_of）
 *   4) 构造并发送 HTTP 响应头、错误页与文件正文
 */
#include "http.h"

/* ---------------------------------------------------------------------------
 * 一、URL 解码
 * ---------------------------------------------------------------------------
 * 浏览器会把空格、中文或特殊符号转成 %XX 十六进制形式发来。
 * 必须在做路径安全检查【之前】先解码，否则 %2e%2e 会绕过 ".." 检查。
 */
static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int url_decode(const char *src, char *dst, size_t dstsz)
{
    size_t i = 0;
    size_t o = 0;

    while (src[i] != '\0') {
        if (src[i] == '%') {
            int hi, lo, val;
            if (src[i + 1] == '\0' || src[i + 2] == '\0') return -1;
            hi = hexval(src[i + 1]);
            lo = hexval(src[i + 2]);
            if (hi < 0 || lo < 0) return -1;

            /* 两个十六进制字符拼成 1 个字节，例如 %20 -> 2*16 + 0 = 32（空格） */
            val = hi * 16 + lo;
            /* 拦截 %00 空字符截断攻击（如 /safe.txt%00.jpg） */
            if (val == 0) return -1;
            if (o + 1 >= dstsz) return -1;
            dst[o++] = (char)val;
            i += 3;
        } else {
            if (o + 1 >= dstsz) return -1;
            dst[o++] = src[i];
            i++;
        }
    }
    dst[o] = '\0';
    return 0;
}

/* ---------------------------------------------------------------------------
 * 二、请求解析：请求行 + 请求头 + 拆分 ?query
 * --------------------------------------------------------------------------- */
static int parse_request_line(char *line, HttpRequest *r)
{
    char  *sp1, *sp2, *method, *target, *ver;
    size_t i, n;

    /* 请求行固定由两个空格分成三段：方法 路径 版本 */
    sp1 = strchr(line, ' ');
    if (!sp1) return -1;
    *sp1 = '\0';

    sp2 = strchr(sp1 + 1, ' ');
    if (!sp2) return -1;
    *sp2 = '\0';

    method = line;
    target = sp1 + 1;
    ver    = sp2 + 1;

    /* 1. 方法名：非空且全为英文字母 */
    n = strlen(method);
    if (n == 0 || n >= sizeof(r->method)) return -1;
    for (i = 0; i < n; ++i) {
        if (!isalpha((unsigned char)method[i])) return -1;
    }
    memcpy(r->method, method, n + 1);

    /* 2. 请求目标：必须以 '/' 开头，不能含控制字符或多余空格 */
    n = strlen(target);
    if (n == 0 || n >= sizeof(r->target) || target[0] != '/') return -1;
    for (i = 0; i < n; ++i) {
        if (iscntrl((unsigned char)target[i]) || target[i] == ' ') return -1;
    }
    memcpy(r->target, target, n + 1);

    /* 3. 协议版本：只接受 HTTP/1.0 或 HTTP/1.1 */
    n = strlen(ver);
    if (n == 0 || n >= sizeof(r->version)) return -1;
    if (strcmp(ver, "HTTP/1.1") != 0 && strcmp(ver, "HTTP/1.0") != 0) return -1;
    memcpy(r->version, ver, n + 1);
    return 0;
}

static int parse_header_line(char *line, HttpRequest *r)
{
    char *colon = strchr(line, ':');
    char *name, *val;
    size_t i;

    if (!colon || colon == line) return -1;
    *colon = '\0';
    name = line;
    val  = colon + 1;

    /* 请求头名称里不能包含空格或控制字符 */
    for (i = 0; name[i] != '\0'; ++i) {
        if (name[i] == ' ' || name[i] == '\t' || iscntrl((unsigned char)name[i]))
            return -1;
    }

    /* 跳过冒号后面的空白 */
    while (*val == ' ' || *val == '\t') ++val;

    r->header_count++;
    if (r->header_count > 64) return -1;

    if (str_caseeq(name, "Host")) {
        snprintf(r->host, sizeof(r->host), "%s", val);
    } else if (str_caseeq(name, "Connection")) {
        snprintf(r->connection, sizeof(r->connection), "%s", val);
    } else if (str_caseeq(name, "Content-Length")) {
        char *endp = NULL;
        long  v;
        errno = 0;
        v = strtol(val, &endp, 10);
        if (errno == ERANGE || v < 0 || endp == val) return -1;
        while (*endp == ' ' || *endp == '\t') ++endp;
        if (*endp != '\0') return -1;
        r->content_length = v;
    }
    return 0;
}

static int split_target_query(HttpRequest *r)
{
    char *q = strchr(r->target, '?');
    char  rawpath[HTTP_MAX_TARGET];

    if (q) {
        size_t plen = (size_t)(q - r->target);
        if (plen >= sizeof(rawpath)) return -1;
        memcpy(rawpath, r->target, plen);
        rawpath[plen] = '\0';
        snprintf(r->query, sizeof(r->query), "%s", q + 1);
    } else {
        snprintf(rawpath, sizeof(rawpath), "%s", r->target);
        r->query[0] = '\0';
    }

    if (url_decode(rawpath, r->path, sizeof(r->path)) != 0) return -1;
    if (r->path[0] != '/') return -1;
    return 0;
}

int http_parse(const char *raw, size_t len, HttpRequest *r)
{
    char *buf, *cur;
    int   first     = 1;
    int   found_end = 0;

    memset(r, 0, sizeof(*r));
    if (len == 0 || len > HTTP_MAX_RAW) return -1;

    buf = (char *)malloc(len + 1);
    if (!buf) return -1;
    memcpy(buf, raw, len);
    buf[len] = '\0';

    cur = buf;
    for (;;) {
        char *nl = strstr(cur, "\r\n");
        if (!nl) break;
        *nl = '\0';

        if (first) {
            if (parse_request_line(cur, r) != 0) { free(buf); return -1; }
            first = 0;
        } else if (*cur == '\0') {
            found_end = 1;     /* 遇到空行，表示请求头完整结束 */
            break;
        } else {
            if (parse_header_line(cur, r) != 0) { free(buf); return -1; }
        }
        cur = nl + 2;
    }
    free(buf);

    if (first || !found_end) return -1;
    return split_target_query(r);
}

/* ---------------------------------------------------------------------------
 * 三、MIME 类型查表
 * --------------------------------------------------------------------------- */
typedef struct {
    const char *ext;
    const char *mime;
} MimeEnt;

static const MimeEnt g_mime[] = {
    { ".html", "text/html; charset=utf-8"               },
    { ".htm",  "text/html; charset=utf-8"               },
    { ".css",  "text/css; charset=utf-8"                },
    { ".js",   "application/javascript; charset=utf-8"  },
    { ".txt",  "text/plain; charset=utf-8"              },
    { ".log",  "text/plain; charset=utf-8"              },
    { ".jpg",  "image/jpeg"                             },
    { ".jpeg", "image/jpeg"                             },
    { ".png",  "image/png"                              },
    { ".gif",  "image/gif"                              },
    { ".ico",  "image/x-icon"                           },
    { ".svg",  "image/svg+xml"                          },
    { ".json", "application/json; charset=utf-8"        },
    { ".pdf",  "application/pdf"                        }
};

const char *mime_of(const char *path)
{
    const char *slash1 = strrchr(path, '/');
    const char *slash2 = strrchr(path, '\\');
    const char *base   = path;
    const char *dot;
    size_t i;

    /* 只在最后一段文件名里找 '.'，防止父目录名里的点（如 v1.0）误匹配 */
    if (slash1 && slash1 + 1 > base) base = slash1 + 1;
    if (slash2 && slash2 + 1 > base) base = slash2 + 1;

    dot = strrchr(base, '.');
    if (!dot) return "application/octet-stream";

    for (i = 0; i < sizeof(g_mime) / sizeof(g_mime[0]); ++i) {
        if (str_caseeq(dot, g_mime[i].ext)) return g_mime[i].mime;
    }
    return "application/octet-stream";
}

/* ---------------------------------------------------------------------------
 * 四、编码工具与响应发送
 * --------------------------------------------------------------------------- */
void html_escape(const char *in, char *out, size_t outsz)
{
    size_t o = 0;
    for (; *in != '\0' && o + 8 < outsz; ++in) {
        switch (*in) {
        case '&':  memcpy(out + o, "&amp;",  5); o += 5; break;
        case '<':  memcpy(out + o, "&lt;",   4); o += 4; break;
        case '>':  memcpy(out + o, "&gt;",   4); o += 4; break;
        case '"':  memcpy(out + o, "&quot;", 6); o += 6; break;
        case '\'': memcpy(out + o, "&#39;",  5); o += 5; break;
        default:   out[o++] = *in; break;
        }
    }
    out[o] = '\0';
}

void url_encode(const char *in, char *out, size_t outsz)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;

    for (; *in != '\0' && o + 4 < outsz; ++in) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[c / 16];   /* 高 4 位 */
            out[o++] = hex[c % 16];   /* 低 4 位 */
        }
    }
    out[o] = '\0';
}

int http_send_head(SOCKET s, int code, const char *reason,
                   const char *ctype, long length, const char *extra)
{
    char date[64];
    char hdr[2048];
    int  n;

    time_http(date, sizeof(date));

    /* 基本要求版固定返回 Connection: close（每连接只处理一次请求） */
    n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Server: MiniHttpd/1.0\r\n"
        "Date: %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %ld\r\n"
        "Connection: close\r\n"
        "%s"
        "\r\n",
        code, reason, date,
        ctype ? ctype : "text/html; charset=utf-8",
        length,
        extra ? extra : "");

    if (n < 0 || (size_t)n >= sizeof(hdr)) return -1;
    return net_send_all(s, hdr, (size_t)n);
}

int http_send_error(SOCKET s, int code, const char *reason,
                    const char *detail, int head_only, const char *extra)
{
    char esc[1024];
    char body[2048];
    int  n;

    html_escape(detail ? detail : "", esc, sizeof(esc));
    n = snprintf(body, sizeof(body),
        "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        "<title>%d %s</title><style>"
        "body{font-family:Consolas,'Microsoft YaHei',monospace;background:#f7f8fa;"
        "color:#24292f;margin:0;padding:60px;text-align:center}"
        "h1{font-size:64px;margin:0;color:#d1242f}"
        "p{font-size:16px;color:#57606a}"
        "hr{border:0;border-top:1px solid #d0d7de;margin:28px auto;width:420px}"
        "small{color:#8c959f}</style></head><body>"
        "<h1>%d</h1><h2>%s</h2><p>%s</p><hr>"
        "<small>MiniHttpd/1.0 · C 语言课程大作业 第8题</small>"
        "</body></html>\n", code, reason, code, reason, esc);

    if (n < 0 || (size_t)n >= sizeof(body)) return -1;
    if (http_send_head(s, code, reason, "text/html; charset=utf-8",
                       (long)n, extra) != 0) return -1;
    if (http_send_body(s, body, (size_t)n, head_only) != 0) return -1;
    return n;
}

int http_send_body(SOCKET s, const char *body, size_t len, int head_only)
{
    if (head_only) return 0;
    return net_send_all(s, body, len);
}

int http_send_file(SOCKET s, FILE *fp, long length, int head_only)
{
    char buf[8192];
    long left = length;

    if (head_only) return 0;
    while (left > 0) {
        size_t want = (size_t)(left > (long)sizeof(buf) ? (long)sizeof(buf) : left);
        size_t got  = fread(buf, 1, want, fp);
        if (got == 0) return -1;
        if (net_send_all(s, buf, got) != 0) return -1;
        left -= (long)got;
    }
    return 0;
}
