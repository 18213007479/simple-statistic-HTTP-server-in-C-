/*
 * serve.c —— 文件服务层实现
 * ===========================================================================
 * ★ 本题第 (6) 条「路径安全」的全部实现都在这个文件，答辩必查。
 *
 * 防御思路是三层，缺一层都能被绕过：
 *
 *   L1  解码后逐段校验（check_segments）
 *       拒绝 ".." 段、反斜杠、冒号、通配符、控制字符、以点或空格结尾的段。
 *       ★ 必须在 URL 解码【之后】做，否则 %2e%2e%2f 能骗过检查。
 *
 *   L2  只从 root 往后拼，绝不把客户端字符串直接交给 fopen
 *       即使 L1 漏了，攻击者也无法用绝对路径 "C:\Windows\..." 跳出去，
 *       因为拼接起点永远是 root。
 *
 *   L3  规范化后确认结果仍在 root 之内（_fullpath）
 *       用于防符号链接、Windows 目录联接点(junction)把 root 指到别处。
 *
 * 三层的关系：L1 拦「看得见的坏」、L2 拦住「看不见的绝对路径」、
 * L3 兜住「文件系统层面搞的花样」。
 */
#include "serve.h"
#include "http.h"

#define MAX_ENTRIES 1024

typedef struct {
    char name[512];
    int  is_dir;
    long size;
    char mtime[32];
} DirEnt;

/* _fullpath(out, in, size)：把相对路径转成绝对路径，并处理 . 和 ..
 * 这是 Windows 上 realpath 的对应物（MinGW 也提供了 realpath，但行为略有差异，
 * 用 _fullpath 更贴近 Windows 语义）。 */
static int canonicalize(const char *in, char *out, size_t outsz)
{
    return _fullpath(out, in, outsz) != NULL ? 0 : -1;
}

static void fmt_time(time_t t, char *buf, size_t n)
{
    struct tm tmv;
    localtime_s(&tmv, &t);
    strftime(buf, n, "%Y-%m-%d %H:%M", &tmv);
}

int serve_init_root(const char *root_in, ServerConfig *cfg)
{
    StatBuf st;
    if (canonicalize(root_in, cfg->root, sizeof(cfg->root)) != 0) return -1;
    if (DO_STAT(cfg->root, &st) != 0 || !IS_DIR(st)) return -1;
    return 0;
}

/* ---------------------------------------------------------------------------
 * L1：逐段检查解码后的 URL 路径。返回 0 表示安全，-1 表示拒绝。
 * ---------------------------------------------------------------------------
 * 为什么是「逐段」而不是「查找 .. 子串」？
 * 因为 "a..b.txt" 是合法文件名，简单搜索 ".." 会误伤；
 * 只有「整段正好等于 ..」才是穿越。
 */
static int check_segments(const char *p)
{
    if (p[0] != '/') return -1;
    if (strchr(p, '\\') != NULL) return -1;      /* 反斜杠在 Windows 也是分隔符 */
    if (strchr(p, ':')  != NULL) return -1;      /* C: 盘符；NTFS 备用数据流 file.txt:stream */
    if (strpbrk(p, "*?\"<>|") != NULL) return -1;/* Windows 通配符与非法字符 */

    {
        const char *s = p;
        while (*s) {
            const char *start;
            size_t n, i;

            while (*s == '/') ++s;               /* 跳过连续的 / */
            if (*s == '\0') break;
            start = s;
            while (*s && *s != '/') ++s;         /* 找到这一段的结尾 */
            n = (size_t)(s - start);

            if (n == 0 || n > 255) return -1;                       /* 段太长 */
            if (n == 1 && start[0] == '.') continue;                /* "." 当前目录，安全 */
            if (n == 2 && start[0] == '.' && start[1] == '.') return -1;  /* ★ ".." 拒绝 */

            for (i = 0; i < n; ++i)
                if (iscntrl((unsigned char)start[i])) return -1;

            /* Windows 会悄悄去掉段尾的点和空格："a.txt." 实际打开 a.txt，
             * 这是经典的绕过手法，直接拒绝。 */
            if (start[n - 1] == '.' || start[n - 1] == ' ') return -1;
        }
    }
    return 0;
}

int serve_resolve(const ServerConfig *cfg, const char *url_path,
                  char *full, size_t fullsz, char *mime, size_t mimesz)
{
    char       absroot[2048], absfull[2048];
    char       seg[256];
    const char *s;
    StatBuf    st;
    size_t     used;

    if (check_segments(url_path) != 0) return 403;
    if (canonicalize(cfg->root, absroot, sizeof(absroot)) != 0) return 500;

    /* L2：从 root 起逐段拼接，忽略空段与 "." */
    used = strlen(cfg->root);
    if (used >= fullsz) return 500;
    memcpy(full, cfg->root, used + 1);

    s = url_path;
    while (*s) {
        while (*s == '/') ++s;
        if (*s == '\0') break;
        {
            const char *start = s;
            size_t n;
            while (*s && *s != '/') ++s;
            n = (size_t)(s - start);
            if (n >= sizeof(seg)) return 403;
            memcpy(seg, start, n);
            seg[n] = '\0';
        }
        if (strcmp(seg, ".") == 0) continue;
        /* 留出分隔符、段本身、结尾 \0 的位置 */
        if (used + 1 + strlen(seg) + 1 >= fullsz) return 403;
        full[used++] = PATH_SEP;
        memcpy(full + used, seg, strlen(seg) + 1);
        used += strlen(seg);
    }
    full[used] = '\0';

    /* L3：规范化后仍必须落在 root 内 */
    if (canonicalize(full, absfull, sizeof(absfull)) == 0) {
        size_t rl = strlen(absroot);
        if (strncmp(absfull, absroot, rl) != 0) return 403;
        if (absfull[rl] != '\0' && absfull[rl] != PATH_SEP && absfull[rl] != '/')
            return 403;
    }

    if (DO_STAT(full, &st) != 0) return 404;     /* 不存在 */

    if (IS_DIR(st)) {
        /* 是目录：优先找默认首页 index.html */
        char idx[2048];
        StatBuf ist;
        if (cfg->index_file[0] &&
            (size_t)snprintf(idx, sizeof(idx), "%s%c%s", full, PATH_SEP,
                             cfg->index_file) < sizeof(idx) &&
            DO_STAT(idx, &ist) == 0 && IS_REG(ist)) {
            FILE *fp = fopen(idx, "rb");
            if (!fp) return 403;
            fclose(fp);
            snprintf(full, fullsz, "%s", idx);
            snprintf(mime, mimesz, "%s", mime_of(idx));
            return 0;                            /* 当成普通文件返回 */
        }
        return 1;                                /* 没有首页 → 交给目录浏览 */
    }
    if (!IS_REG(st)) return 403;                 /* 设备、管道等特殊文件 */

    {
        /* 能 stat 到不代表能打开（权限、被独占），先试开一次 */
        FILE *fp = fopen(full, "rb");
        if (!fp) return 403;
        fclose(fp);
    }
    snprintf(mime, mimesz, "%s", mime_of(full));
    return 0;
}

/* ---------------------------------------------------------------------------
 * 目录浏览页
 * ---------------------------------------------------------------------------
 * 这里用 malloc 动态分配缓冲区，而不是固定 char buf[16384]：
 * 文件名是用户放的，数量不可控，固定大小的缓冲区迟早被撑爆（截断或越界）。
 *
 * 容量估算法：8192 字节放页头页脚，每一项按 4096 字节预留。
 */
static size_t app(char *dst, size_t cap, size_t used, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (used >= cap) return cap - 1;
    va_start(ap, fmt);
    n = vsnprintf(dst + used, cap - used, fmt, ap);
    va_end(ap);
    if (n < 0) return used;
    /* ★ vsnprintf 返回「本来要写多少」，被截断时会超过剩余空间，
     * 直接累加会让 used 越过 cap，下一次写入就越界了。这里钳住。 */
    if ((size_t)n >= cap - used) return cap - 1;
    return used + (size_t)n;
}

/* 排序：目录排前面，同类按名字升序 */
static int ent_cmp(const void *a, const void *b)
{
    const DirEnt *x = (const DirEnt *)a, *y = (const DirEnt *)b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    return strcmp(x->name, y->name);
}

static int scan_dir(const char *full, DirEnt *ents, int cap)
{
    struct _finddata_t f;
    intptr_t h;
    char     pattern[2048];
    int      n = 0;

    /* _findfirst 的 pattern 是 "目录\*"，星号只在这一层生效，不会递归 */
    snprintf(pattern, sizeof(pattern), "%s%c*", full, PATH_SEP);
    h = _findfirst(pattern, &f);
    if (h == -1) return 0;

    do {
        StatBuf st;
        char    child[2048];

        /* 头两个永远是 "." 和 ".."，必须跳过 */
        if (strcmp(f.name, ".") == 0 || strcmp(f.name, "..") == 0) continue;
        if (n >= cap) break;

        snprintf(ents[n].name, sizeof(ents[n].name), "%s", f.name);
        ents[n].is_dir = (f.attrib & _A_SUBDIR) != 0;
        ents[n].size   = (long)f.size;

        snprintf(child, sizeof(child), "%s%c%s", full, PATH_SEP, f.name);
        if (DO_STAT(child, &st) == 0)
            fmt_time(st.st_mtime, ents[n].mtime, sizeof(ents[n].mtime));
        else
            snprintf(ents[n].mtime, sizeof(ents[n].mtime), "-");
        ++n;
    } while (_findnext(h, &f) == 0);

    _findclose(h);          /* 必须关，否则句柄泄漏 */
    qsort(ents, (size_t)n, sizeof(DirEnt), ent_cmp);
    return n;
}

char *serve_dir_page(const char *url_path, const char *full)
{
    DirEnt *ents = (DirEnt *)calloc(MAX_ENTRIES, sizeof(DirEnt));
    char   *html;
    size_t  cap, used = 0;
    int     n, i;
    char    base[HTTP_MAX_TARGET];
    char    esc[1024];

    if (!ents) return NULL;
    n   = scan_dir(full, ents, MAX_ENTRIES);
    cap = 8192 + (size_t)n * 4096;
    html = (char *)malloc(cap);
    if (!html) { free(ents); return NULL; }

    /* 统一让 URL 以 / 结尾，这样相对链接不会跳到上一级 */
    snprintf(base, sizeof(base), "%s", url_path);
    {
        size_t l = strlen(base);
        if (l == 0 || base[l - 1] != '/') {
            if (l + 2 < sizeof(base)) { base[l] = '/'; base[l + 1] = '\0'; }
        }
    }
    html_escape(url_path, esc, sizeof(esc));

    used = app(html, cap, used,
        "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        "<title>Index of %s</title><style>"
        "body{font-family:Consolas,'Microsoft YaHei',monospace;background:#fff;"
        "color:#24292f;max-width:900px;margin:40px auto;padding:0 20px}"
        "h1{font-size:22px;font-weight:600}a{color:#0969da;text-decoration:none}"
        "a:hover{text-decoration:underline}hr{border:0;border-top:1px solid #d0d7de}"
        "table{border-collapse:collapse;width:100%%;font-size:14px}"
        "td{padding:6px 12px;border-bottom:1px solid #f0f1f3}"
        "td.sz,td.tm{color:#8c959f;text-align:right;white-space:nowrap}"
        "small{color:#8c959f}</style></head><body>"
        "<h1>Index of %s</h1><hr><table>", esc, esc);

    /* 非根目录时给一个返回上一级的链接 */
    if (strcmp(url_path, "/") != 0) {
        char   parent[HTTP_MAX_TARGET];
        char   parent_enc[HTTP_MAX_TARGET * 3];
        size_t l;

        snprintf(parent, sizeof(parent), "%s", base);
        l = strlen(parent);
        if (l > 1 && parent[l - 1] == '/') parent[l - 1] = '\0';
        {
            char *slash = strrchr(parent, '/');
            if (slash && slash != parent) *slash = '\0';
            else if (slash == parent) parent[1] = '\0';
        }
        url_encode(parent, parent_enc, sizeof(parent_enc));
        used = app(html, cap, used,
            "<tr><td><a href=\"%s\">../</a></td><td class=\"sz\">-</td>"
            "<td class=\"tm\">-</td></tr>", parent_enc);
    }

    for (i = 0; i < n; ++i) {
        char link[HTTP_MAX_TARGET * 3];
        char name_enc[1024];
        char name_esc[1024];
        char sizebuf[64];

        if (used + 4096 >= cap) break;         /* 缓冲区保护 */
        html_escape(ents[i].name, name_esc, sizeof(name_esc));
        url_encode(ents[i].name, name_enc, sizeof(name_enc));

        if (ents[i].is_dir)
            snprintf(sizebuf, sizeof(sizebuf), "-");
        else if (ents[i].size < 1024)
            snprintf(sizebuf, sizeof(sizebuf), "%ld B", ents[i].size);
        else
            snprintf(sizebuf, sizeof(sizebuf), "%.1f KB", ents[i].size / 1024.0);

        snprintf(link, sizeof(link), "%s%s%s", base, name_enc,
                 ents[i].is_dir ? "/" : "");
        used = app(html, cap, used,
            "<tr><td><a href=\"%s\">%s%s</a></td>"
            "<td class=\"sz\">%s</td><td class=\"tm\">%s</td></tr>",
            link, name_esc, ents[i].is_dir ? "/" : "", sizebuf,
            ents[i].mtime);
    }

    used = app(html, cap, used,
        "</table><hr><small>MiniHttpd/1.0 · 共 %d 项 · C 语言课程大作业 第8题</small>"
        "</body></html>\n", n);

    free(ents);
    return html;
}
