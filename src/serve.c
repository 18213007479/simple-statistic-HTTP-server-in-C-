/*
 * serve.c —— 文件服务与路径安全层实现（成员 C 负责）
 * ===========================================================================
 * 第 (6) 条「路径安全」采用三层防御（全部都在本文件）：
 *
 *   L1  URL 解码后逐段校验（check_segments）
 *       拒绝 ".." 段、反斜杠 '\'、冒号 ':'、Windows 通配符、控制字符、
 *       以及 Windows 下会被自动忽略的段尾 '.' 或空格。
 *       （顺序很关键：必须先 url_decode 再检查，否则 %2e%2e 会绕过。）
 *
 *   L2  从网站根目录 cfg->root 起逐段拼接（join_safe_path）
 *       绝不把用户传来的字符串直接丢给 fopen，保证起点永远在 root 下。
 *
 *   L3  _fullpath 规范化并校验前缀（is_inside_root）
 *       把路径转为规范绝对路径、折叠内部相对片段后，再用大小写无关比较
 *       确认结果前缀依然落在 root 目录内（防绕过兜底）。
 */
#include "serve.h"
#include "http.h"

#define MAX_ENTRIES 1024

typedef struct {
    char name[260];
    int  is_dir;
    long size;
    char mtime[32];
} DirEnt;

/* ---------------------------------------------------------------------------
 * 一、路径规范化与根目录初始化
 * --------------------------------------------------------------------------- */
static int canonicalize(const char *in, char *out, size_t outsz)
{
    size_t len;
    if (_fullpath(out, in, outsz) == NULL) return -1;

    /* 去掉末尾多余的反斜杠（但保留盘符根目录如 "C:\"） */
    len = strlen(out);
    while (len > 1 && out[len - 1] == PATH_SEP) {
        if (len == 3 && out[1] == ':') break;
        out[len - 1] = '\0';
        len--;
    }
    return 0;
}

static void fmt_time(time_t t, char *buf, size_t n)
{
    struct tm tmv;
    if (localtime_s(&tmv, &t) != 0) {
        snprintf(buf, n, "-");
        return;
    }
    strftime(buf, n, "%Y-%m-%d %H:%M", &tmv);
}

int serve_init_root(const char *root_in, ServerConfig *cfg)
{
    struct _stat st;
    if (canonicalize(root_in, cfg->root, sizeof(cfg->root)) != 0) return -1;
    if (_stat(cfg->root, &st) != 0 || !IS_DIR(st)) return -1;
    return 0;
}

/* ---------------------------------------------------------------------------
 * 二、路径穿越三层防御（L1 / L2 / L3）
 * --------------------------------------------------------------------------- */
/* L1：按 '/' 分段检查，返回 0 表示安全，-1 表示拒绝 */
static int check_segments(const char *p)
{
    size_t i = 0;

    if (p[0] != '/') return -1;
    if (strchr(p, '\\') != NULL) return -1;       /* 拦反斜杠 */
    if (strchr(p, ':')  != NULL) return -1;       /* 拦盘符 C: 与 NTFS 数据流 */
    if (strpbrk(p, "*?\"<>|") != NULL) return -1; /* 拦 Windows 非法文件名字符 */

    while (p[i] != '\0') {
        size_t start, seg_len, k;

        while (p[i] == '/') i++;
        if (p[i] == '\0') break;

        start = i;
        while (p[i] != '\0' && p[i] != '/') i++;
        seg_len = i - start;

        if (seg_len == 0 || seg_len > 255) return -1;
        /* "." 代表当前目录（跳过），".." 代表上级目录（立即拒绝） */
        if (seg_len == 1 && p[start] == '.') continue;
        if (seg_len == 2 && p[start] == '.' && p[start + 1] == '.') return -1;

        for (k = 0; k < seg_len; ++k) {
            if (iscntrl((unsigned char)p[start + k])) return -1;
        }
        /* Windows 会悄悄去掉文件名末尾的点或空格，直接拒绝此类畸形段 */
        if (p[i - 1] == '.' || p[i - 1] == ' ') return -1;
    }
    return 0;
}

/* L2：从 root 起安全拼接每一段，跳过 "."。成功返回 0，越界返回 -1。 */
static int join_safe_path(const char *root, const char *url_path,
                          char *full, size_t fullsz)
{
    size_t used = strlen(root);
    size_t i = 0;

    if (used >= fullsz) return -1;
    memcpy(full, root, used + 1);

    while (url_path[i] != '\0') {
        size_t start, seg_len;

        while (url_path[i] == '/') i++;
        if (url_path[i] == '\0') break;

        start = i;
        while (url_path[i] != '\0' && url_path[i] != '/') i++;
        seg_len = i - start;

        if (seg_len == 1 && url_path[start] == '.') continue;
        if (seg_len >= 256) return -1;

        /* 需要补充一个分隔符时才补（兼容盘符根目录 "C:\"） */
        if (used > 0 && full[used - 1] != PATH_SEP) {
            if (used + 1 + seg_len + 1 > fullsz) return -1;
            full[used++] = PATH_SEP;
        } else {
            if (used + seg_len + 1 > fullsz) return -1;
        }
        memcpy(full + used, url_path + start, seg_len);
        used += seg_len;
        full[used] = '\0';
    }
    return 0;
}

/* L3：规范化后用大小写无关前缀判断 candidate 是否仍处于 root 内 */
static int is_inside_root(const char *root, const char *candidate)
{
    char   absroot[2048], absfull[2048];
    size_t rl;

    if (canonicalize(root, absroot, sizeof(absroot)) != 0) return 0;
    if (canonicalize(candidate, absfull, sizeof(absfull)) != 0) return 0;

    rl = strlen(absroot);
    if (!str_ncaseeq(absfull, absroot, rl)) return 0;

    /* 若 root 末尾本身就是 '\'（如 "C:\"），前缀匹配即可；
     * 否则要求下一字符必须是 '\0' 或路径分隔符，防止 www 误匹配 www2 */
    if (rl > 0 && absroot[rl - 1] == PATH_SEP) return 1;
    return (absfull[rl] == '\0' || absfull[rl] == PATH_SEP || absfull[rl] == '/');
}

int serve_resolve(const ServerConfig *cfg, const char *url_path,
                  char *full, size_t fullsz, char *mime, size_t mimesz)
{
    struct _stat st;
    FILE        *fp;

    if (check_segments(url_path) != 0) return 403;
    if (join_safe_path(cfg->root, url_path, full, fullsz) != 0) return 403;
    if (!is_inside_root(cfg->root, full)) return 403;

    if (_stat(full, &st) != 0) return 404;

    if (IS_DIR(st)) {
        char         idx[2048];
        struct _stat ist;
        size_t       flen = strlen(full);
        const char  *sep  = (flen > 0 && full[flen - 1] == PATH_SEP) ? "" : "\\";

        if (cfg->index_file[0] != '\0' &&
            (size_t)snprintf(idx, sizeof(idx), "%s%s%s", full, sep, cfg->index_file) < sizeof(idx) &&
            _stat(idx, &ist) == 0 && IS_REG(ist)) {
            fp = fopen(idx, "rb");
            if (!fp) return 403;
            fclose(fp);
            snprintf(full, fullsz, "%s", idx);
            snprintf(mime, mimesz, "%s", mime_of(idx));
            return 0;
        }
        return 1;
    }

    if (!IS_REG(st)) return 403;

    fp = fopen(full, "rb");
    if (!fp) return 403;
    fclose(fp);

    snprintf(mime, mimesz, "%s", mime_of(full));
    return 0;
}

/* ---------------------------------------------------------------------------
 * 三、目录浏览页生成
 * --------------------------------------------------------------------------- */
/* 简单选择排序：目录排在文件前面，同类按名字字典序升序 */
static void sort_entries(DirEnt *ents, int n)
{
    int i, j;
    for (i = 0; i < n - 1; ++i) {
        int best = i;
        for (j = i + 1; j < n; ++j) {
            if (ents[j].is_dir != ents[best].is_dir) {
                if (ents[j].is_dir > ents[best].is_dir) best = j;
            } else if (strcmp(ents[j].name, ents[best].name) < 0) {
                best = j;
            }
        }
        if (best != i) {
            DirEnt tmp = ents[i];
            ents[i]    = ents[best];
            ents[best] = tmp;
        }
    }
}

static int scan_dir(const char *full, DirEnt *ents, int cap)
{
    struct _finddata_t f;
    intptr_t           h;
    char               pattern[2048];
    size_t             flen = strlen(full);
    const char        *sep  = (flen > 0 && full[flen - 1] == PATH_SEP) ? "" : "\\";
    int                n = 0;

    snprintf(pattern, sizeof(pattern), "%s%s*", full, sep);
    h = _findfirst(pattern, &f);
    if (h == -1) return 0;

    do {
        struct _stat st;
        char         child[2048];

        if (strcmp(f.name, ".") == 0 || strcmp(f.name, "..") == 0) continue;
        if (n >= cap) break;

        snprintf(ents[n].name, sizeof(ents[n].name), "%s", f.name);
        ents[n].is_dir = (f.attrib & _A_SUBDIR) != 0;
        ents[n].size   = (long)f.size;

        snprintf(child, sizeof(child), "%s%s%s", full, sep, f.name);
        if (_stat(child, &st) == 0)
            fmt_time(st.st_mtime, ents[n].mtime, sizeof(ents[n].mtime));
        else
            snprintf(ents[n].mtime, sizeof(ents[n].mtime), "-");
        ++n;
    } while (_findnext(h, &f) == 0);

    _findclose(h);
    sort_entries(ents, n);
    return n;
}

/* 把一段字符串安全追加到 html 缓冲区末尾 */
static void append_text(char *dst, size_t cap, size_t *used, const char *src)
{
    size_t len = strlen(src);
    if (*used + 1 >= cap) return;
    if (len > cap - 1 - *used) len = cap - 1 - *used;
    memcpy(dst + *used, src, len);
    *used += len;
    dst[*used] = '\0';
}

char *serve_dir_page(const char *url_path, const char *full)
{
    DirEnt *ents = (DirEnt *)calloc(MAX_ENTRIES, sizeof(DirEnt));
    char   *html;
    size_t  cap, used = 0;
    int     n, i;
    char    base[HTTP_MAX_TARGET];
    char    base_enc[4096];
    char    esc[1024];
    char    row[8192];

    if (!ents) return NULL;
    n    = scan_dir(full, ents, MAX_ENTRIES);
    cap  = 8192 + (size_t)n * 4096;
    html = (char *)malloc(cap);
    if (!html) { free(ents); return NULL; }
    html[0] = '\0';

    /* 把 url_path 规范成单斜杠开头且以单斜杠结尾的 base，例如 "/sub/" */
    {
        size_t j = 0, k = 0;
        while (url_path[j] != '\0' && k + 2 < sizeof(base)) {
            if (url_path[j] == '/' && k > 0 && base[k - 1] == '/') {
                j++;
                continue;
            }
            base[k++] = url_path[j++];
        }
        if (k == 0 || base[k - 1] != '/') base[k++] = '/';
        base[k] = '\0';
    }
    html_escape(base, esc, sizeof(esc));
    url_encode(base, base_enc, sizeof(base_enc));

    snprintf(row, sizeof(row),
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
    append_text(html, cap, &used, row);

    /* 非根目录时提供返回上一级的 ../ 链接 */
    if (strcmp(base, "/") != 0) {
        char   parent[HTTP_MAX_TARGET];
        char   parent_enc[HTTP_MAX_TARGET * 3];
        size_t l;

        snprintf(parent, sizeof(parent), "%s", base);
        l = strlen(parent);
        if (l > 1 && parent[l - 1] == '/') parent[l - 1] = '\0';
        {
            char *slash = strrchr(parent, '/');
            if (slash && slash != parent) *slash = '\0';
            else parent[1] = '\0';
        }
        url_encode(parent, parent_enc, sizeof(parent_enc));
        snprintf(row, sizeof(row),
            "<tr><td><a href=\"%s\">../</a></td><td class=\"sz\">-</td>"
            "<td class=\"tm\">-</td></tr>", parent_enc);
        append_text(html, cap, &used, row);
    }

    for (i = 0; i < n; ++i) {
        char name_enc[1024];
        char name_esc[1600];
        char link[5120];
        char sizebuf[64];

        html_escape(ents[i].name, name_esc, sizeof(name_esc));
        url_encode(ents[i].name, name_enc, sizeof(name_enc));

        if (ents[i].is_dir)
            snprintf(sizebuf, sizeof(sizebuf), "-");
        else if (ents[i].size < 1024)
            snprintf(sizebuf, sizeof(sizebuf), "%ld B", ents[i].size);
        else
            snprintf(sizebuf, sizeof(sizebuf), "%.1f KB", ents[i].size / 1024.0);

        snprintf(link, sizeof(link), "%s%s%s", base_enc, name_enc,
                 ents[i].is_dir ? "/" : "");
        snprintf(row, sizeof(row),
            "<tr><td><a href=\"%s\">%s%s</a></td>"
            "<td class=\"sz\">%s</td><td class=\"tm\">%s</td></tr>",
            link, name_esc, ents[i].is_dir ? "/" : "", sizebuf,
            ents[i].mtime);
        append_text(html, cap, &used, row);
    }

    snprintf(row, sizeof(row),
        "</table><hr><small>MiniHttpd/1.0 · 共 %d 项 · C 语言课程大作业 第8题</small>"
        "</body></html>\n", n);
    append_text(html, cap, &used, row);

    free(ents);
    return html;
}
