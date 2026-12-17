/*
 * files.h —— 文件服务、路径安全与访问日志接口（成员 C 负责，对应第 (4)(6)(8) 条）
 * ===========================================================================
 * 职责边界：
 *   1) 三层路径安全防御（防 .. 穿越、编码绕过、Windows 非法字符与保留设备名）
 *   2) URL 路径 -> 磁盘文件映射与目录浏览页生成
 *   3) 多线程互斥加锁的五字段访问日志
 */
#ifndef FILES_H
#define FILES_H
#include "net.h"

typedef struct {
    char root[1024];        /* 规范化后的网站根目录绝对路径 */
    char index_file[128];   /* 目录默认首页（默认 "index.html"） */
} FileServerConfig;

/* 初始化并校验网站根目录；成功返回 0，失败返回 -1 */
int   files_init_root(const char *root_in, FileServerConfig *cfg);

/*
 * 把已解码的 URL 路径映射为磁盘路径（内含三层路径安全防御）。
 * 返回值：
 *   0   普通文件（full 填路径，mime 填 Content-Type）
 *   1   目录（无默认首页，full 填目录路径，需调用 files_render_dir）
 *   403 拒绝访问（路径穿越、保留设备名或无读取权限）
 *   404 文件或目录不存在
 */
int   files_resolve(const FileServerConfig *cfg, const char *url_path,
                    char *full, size_t fullsz, char *mime, size_t mimesz);

/* 生成目录浏览页 HTML（内部 malloc，调用方负责 free）；失败返回 NULL */
char *files_render_dir(const char *url_path, const char *full);

/* 访问日志：时间 | 客户端IP | 方法 路径 | 状态码 | 响应字节数 */
int   log_init(const char *path);
void  log_close(void);
void  log_access(const char *ip, const char *method, const char *path,
                 int status, long bytes);

/* 访问统计（扩展项 4：/stats 总请求数与热门页面 Top10） */
void  stats_init(void);
void  stats_close(void);
void  stats_record(const char *path);
char *stats_render_html(void);

/* 在线留言板（扩展项 2：POST /guestbook 表单提交与展示） */
int   guestbook_init(const char *path);
void  guestbook_close(void);
int   guestbook_add(const char *name, const char *msg);
char *guestbook_render_html(void);

#endif /* FILES_H */
