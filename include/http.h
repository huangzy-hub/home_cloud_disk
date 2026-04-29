/**
 * 家庭云盘 - HTTP处理模块头文件
 * 提供HTTP请求解析、响应生成等功能
 */

#ifndef HTTP_H
#define HTTP_H

#include "common.h"

/**
 * HTTP请求结构体
 * 保存解析后的HTTP请求信息
 */
typedef struct {
    char method[16];       /* 请求方法：GET/POST等 */
    char path[256];        /* 请求路径 */
    char content_type[128];   /* Content-Type头 */
    char boundary[128];       /* multipart边界 */
    char session_id[128];       /* session id */
    size_t content_length;       /* Content-Length */
    char *body;               /* 请求体 */
    size_t body_len;           /* 请求体长度 */
} HttpRequest;

/**
 * 解析HTTP请求
 * data: 原始请求数据
 * len: 数据长度
 * req: 输出解析结果
 * 返回: 成功返回0，失败返回-1
 */
int parse_http_request(const char *data, size_t len, HttpRequest *req);

/**
 * 释放HTTP请求相关资源
 * req: 请求结构体
 */
void free_http_request(HttpRequest *req);

/**
 * 发送HTTP响应
 * fd: socket文件描述符
 * headers: HTTP头
 * body: 响应体
 * body_len: 响应体长度
 * 返回: 成功返回0
 */
int send_http_response(int fd, const char *headers, const char *body, size_t body_len);

/**
 * 发送JSON格式的响应
 * fd: socket文件描述符
 * status: 是否成功
 * message: 消息内容
 * data: 附加数据
 * 返回: 成功返回0
 */
int send_json_response(int fd, int status, const char *message, const char *data);

/**
 * 发送文件响应
 * fd: socket文件描述符
 * filepath: 文件路径
 * content_type: Content-Type
 * 返回: 成功返回0
 */
int send_file_response(int fd, const char *filepath, const char *content_type);

/**
 * 处理HTTP请求的主入口
 * ctx: 客户端上下文
 * data: 请求数据
 * len: 数据长度
 * 返回: 成功返回0
 */
int handle_http_request(ClientContext *ctx, const char *data, size_t len);

/**
 * URL解码函数
 * str: URL编码的字符串
 * 返回: 解码后的字符串（需free）
 */
char* url_decode(const char *str);

/**
 * 从POST请求体中获取参数
 * body: POST请求体
 * key: 参数名
 * value: 输出参数值
 * value_size: value缓冲区大小
 */
void get_post_param(const char *body, const char *key, char *value, size_t value_size);

#endif
