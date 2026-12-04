/*
 * serve.h —— 文件服务与路径安全层接口（成员 C 负责，对应题库第 (4)(6) 条）
 * ===========================================================================
 * 负责两件事：
 *   1) 安全地把浏览器请求的 URL 路径映射为磁盘路径（防御 .. 路径穿越）
 *   2) 当目标是没有默认首页的目录时，生成可点击的目录浏览 HTML 页
 */
#ifndef SERVE_H
#define SERVE_H
#include "common.h"

typedef struct {
    char root[1024];        /* 网站根目录的绝对路径（由 _fullpath 规范化） */
    char index_file[128];   /* 目录默认首页文件名，默认为 "index.html" */
} ServerConfig;

/* 规范化网站根目录，并检查它确实存在且是一个目录。成功返回 0，失败返回 -1。 */
int serve_init_root(const char *root_in, ServerConfig *cfg);

/*
 * 把已解码的 URL 路径映射为磁盘路径（内含三层路径安全防御）。
 *
 * 返回值约定：
 *    0    普通文件：full 写入完整磁盘路径，mime 写入 Content-Type
 *    1    目录：无默认首页，需要生成目录浏览页（full 写入目录磁盘路径）
 *    403  禁止访问（路径穿越、非法字符、或文件无权限打开）
 *    404  文件或目录不存在
 *    500  服务器内部错误
 */
int serve_resolve(const ServerConfig *cfg, const char *url_path,
                  char *full, size_t fullsz, char *mime, size_t mimesz);

/* 生成目录浏览页 HTML（内部动态 malloc，调用方用完后需 free）。失败返回 NULL。 */
char *serve_dir_page(const char *url_path, const char *full);

#endif /* SERVE_H */
