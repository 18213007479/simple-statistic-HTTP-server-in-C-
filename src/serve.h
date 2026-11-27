/*
 * serve.h —— 文件服务层接口（对应题库第 (4)(6) 条）
 * ===========================================================================
 * 这一层回答一个问题：**浏览器请求的 /a/b/c.html，到底该映射到磁盘的哪个文件？**
 *
 * 看起来只是「把 root 和路径拼起来」，但这里正是整个项目最危险的地方：
 * 拼错了 → 文件找不到；拼松了 → 攻击者能读到 C:\Windows\win.ini。
 * 所以 serve_resolve() 的返回值设计得很明确，调用方按返回值分流即可。
 */
#ifndef SERVE_H
#define SERVE_H
#include "common.h"

typedef struct {
    char root[1024];        /* 网站根目录的绝对路径，启动时由 _fullpath 规范化 */
    char index_file[128];   /* 目录下的默认首页，默认 index.html */
} ServerConfig;

/* 规范化根目录并检查它确实存在且是目录。
 * 返回 0 成功，-1 失败（路径不存在 / 不是目录）。 */
int serve_init_root(const char *root_in, ServerConfig *cfg);

/*
 * 把 URL 路径映射成磁盘文件，这是全项目最关键的接口。
 *
 * 返回值约定（main.c 按这个分流，不能私自改）：
 *    0    普通文件：full 是完整路径，mime 已填好
 *    1    目录：需要生成目录浏览页，full 是目录路径
 *    403  禁止访问：路径穿越、非法字符、存在但不可读
 *    404  不存在
 *    500  内部错误（内存不足等）
 */
int serve_resolve(const ServerConfig *cfg, const char *url_path,
                  char *full, size_t fullsz, char *mime, size_t mimesz);

/* 生成目录浏览页 HTML。返回 malloc 出来的缓冲区，调用方负责 free；
 * 失败返回 NULL。 */
char *serve_dir_page(const char *url_path, const char *full);

#endif /* SERVE_H */
