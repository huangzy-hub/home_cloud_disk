/**
 * 家庭云盘 - HTTP处理模块
 * 实现HTTP请求解析、响应生成、API路由等功能
 */

#include "http.h"
#include "auth.h"
#include "file_ops.h"
#include "transfer.h"

/**
 * URL解码函数
 * 将%XX形式的编码转为字符
 * str: URL编码的字符串
 * 返回: 解码后的字符串（需free）
 */
char* url_decode(const char *str) {
    char *decoded = malloc(strlen(str) + 1);
    char *p = decoded;
    while (*str) {
        if (*str == '%' && isxdigit(str[1]) && isxdigit(str[2])) {
            /* %XX格式，转为字符 */
            char hex[3] = {str[1], str[2], '\0'};
            *p++ = (char)strtol(hex, NULL, 16);
            str += 3;
        } else if (*str == '+') {
            /* +号转为空格 */
            *p++ = ' ';
            str++;
        } else {
            /* 普通字符直接复制 */
            *p++ = *str++;
        }
    }
    *p = '\0';
    return decoded;
}

/**
 * 从POST请求体中获取参数
 * 解析application/x-www-form-urlencoded格式
 * body: POST请求体
 * key: 参数名
 * value: 输出参数值
 * value_size: value缓冲区大小
 */
void get_post_param(const char *body, const char *key, char *value, size_t value_size) {
    value[0] = '\0';
    if (!body) return;

    size_t key_len = strlen(key);
    const char *p = body;

    while (1) {
        /* 查找key */
        const char *found = strstr(p, key);
        if (!found) return;

        /* 检查前面是不是开头或 & */
        int valid_start = (found == body) || (*(found - 1) == '&');
        /* 检查后面是不是 = */
        int valid_end = (found[key_len] == '=');

        if (valid_start && valid_end) {
            /* 找到正确的参数 */
            found += key_len + 1; /* 跳过 key= */

            /* 找到参数结束位置 */
            const char *end = strchr(found, '&');
            if (!end) end = found + strlen(found);

            size_t len = end - found;
            if (len >= value_size) len = value_size - 1;

            /* URL解码参数值 */
            char *decoded = url_decode(found);
            strncpy(value, decoded, len);
            value[len] = '\0';
            free(decoded);
            return;
        }

        /* 继续往后找 */
        p = found + 1;
    }
}

/**
 * 解析HTTP请求
 * data: 原始请求数据
 * len: 数据长度
 * req: 输出解析结果
 * 返回: 成功返回0，失败返回-1
 */
int parse_http_request(const char *data, size_t len, HttpRequest *req) {
    memset(req, 0, sizeof(HttpRequest));

    /* 解析第一行：方法 路径 协议 */
    const char *line_end = strstr(data, "\r\n");
    if (!line_end) return -1;

    sscanf(data, "%15s %256s %*s", req->method, req->path);

    /* 解析HTTP头 */
    const char *p = line_end + 2;
    while (p < data + len) {
        line_end = strstr(p, "\r\n");
        if (!line_end || line_end == p) break; /* 遇到空行，头部结束 */

        char header[512];
        size_t header_len = line_end - p;
        if (header_len >= sizeof(header)) header_len = sizeof(header) - 1;
        strncpy(header, p, header_len);
        header[header_len] = '\0';

        /* 解析各个头 */
        if (strncasecmp(header, "Content-Length:", 15) == 0) {
            req->content_length = atoi(header + 15);
        } else if (strncasecmp(header, "Content-Type:", 13) == 0) {
            /* 提取boundary（用于multipart上传） */
            const char *b = strstr(header, "boundary=");
            if (b) {
                snprintf(req->boundary, sizeof(req->boundary), "--%s", b + 9);
            }
            strncpy(req->content_type, header + 14, sizeof(req->content_type) - 1);
        } else if (strncasecmp(header, "Cookie:", 7) == 0) {
            /* 从cookie中提取session id */
            const char *s = strstr(header, "session=");
            if (s) {
                sscanf(s + 8, "%127[^; \r\n]", req->session_id);
            }
        }

        p = line_end + 2;
    }

    /* 查找请求体 */
    const char *body_start = strstr(data, "\r\n\r\n");
    if (body_start) {
        req->body = (char*)(body_start + 4);
        req->body_len = data + len - req->body;
    }

    return 0;
}

/* 确保发送所有数据 */
static ssize_t send_all(int fd, const void *buf, size_t len) {
    const char *p = buf;
    size_t remaining = len;
    while (remaining > 0) {
        ssize_t n = send(fd, p, remaining, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        } else if (n == 0) {
            return -1;
        }
        p += n;
        remaining -= n;
    }
    return len;
}

/**
 * 发送HTTP响应
 * fd: socket文件描述符
 * headers: HTTP头
 * body: 响应体
 * body_len: 响应体长度
 * 返回: 成功返回0
 */
int send_http_response(int fd, const char *headers, const char *body, size_t body_len) {
    send_all(fd, headers, strlen(headers));
    if (body && body_len > 0) {
        send_all(fd, body, body_len);
    }
    return 0;
}

/**
 * 发送JSON格式的响应
 * fd: socket文件描述符
 * status: 是否成功（1=成功，0=失败）
 * message: 消息内容
 * data: 附加数据（可为NULL）
 * 返回: 成功返回0
 */
int send_json_response(int fd, int status, const char *message, const char *data) {
    char headers[512], body[1024];

    /* 构造JSON响应体 */
    if (data) {
        snprintf(body, sizeof(body), "{\"success\":%s,\"message\":\"%s\",\"data\":%s}",
                 status ? "true" : "false", message, data);
    } else {
        snprintf(body, sizeof(body), "{\"success\":%s,\"message\":\"%s\"}",
                 status ? "true" : "false", message);
    }

    /* 构造HTTP头 */
    snprintf(headers, sizeof(headers),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: %zu\r\n"
             "Access-Control-Allow-Origin: *\r\n"
             "\r\n",
             strlen(body));

    return send_http_response(fd, headers, body, strlen(body));
}

/**
 * 处理API请求（内部函数）
 * ctx: 客户端上下文
 * req: HTTP请求
 * 返回: 已处理返回1，未处理返回0
 */
static int handle_api(ClientContext *ctx, HttpRequest *req) {
    char username[MAX_USERNAME];
    int authorized = validate_session(req->session_id, username) == 0;

    /* 登录接口 */
    if (strcmp(req->path, "/api/login") == 0) {
        char user[MAX_USERNAME], pass[MAX_PASSWORD];
        get_post_param(req->body, "username", user, sizeof(user));
        get_post_param(req->body, "password", pass, sizeof(pass));

        char session_id[128];
        if (login_user(user, pass, session_id) == 0) {
            /* 登录成功，设置session cookie */
            char resp[512];
            char json_body[256];
            snprintf(json_body, sizeof(json_body), "{\"success\":true,\"message\":\"登录成功\"}");
            int len = snprintf(resp, sizeof(resp),
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: application/json\r\n"
                "Content-Length: %zu\r\n"
                "Set-Cookie: session=%s; Path=/\r\n"
                "\r\n"
                "%s", strlen(json_body), session_id, json_body);
            log_msg("INFO", "[DEBUG] 发送登录响应, %d bytes", len);
            send_all(ctx->client_fd, resp, len);
            log_msg("INFO", "[DEBUG] 登录响应发送完毕");
        } else {
            send_json_response(ctx->client_fd, 0, "用户名或密码错误", NULL);
        }
        return 1;
    }

    /* 注册接口 */
    if (strcmp(req->path, "/api/register") == 0) {
        char user[MAX_USERNAME], pass[MAX_PASSWORD];
        get_post_param(req->body, "username", user, sizeof(user));
        get_post_param(req->body, "password", pass, sizeof(pass));

        if (register_user(user, pass) == 0) {
            send_json_response(ctx->client_fd, 1, "注册成功", NULL);
        } else {
            send_json_response(ctx->client_fd, 0, "注册失败，用户可能已存在", NULL);
        }
        return 1;
    }

    /* 以下接口需要登录 */
    if (!authorized) {
        send_json_response(ctx->client_fd, 0, "未登录", NULL);
        return 1;
    }

    strncpy(ctx->username, username, MAX_USERNAME - 1);

    /* 列出文件接口 */
    if (strcmp(req->path, "/api/list") == 0) {
        char path[MAX_PATH];
        get_post_param(req->body, "path", path, sizeof(path));
        if (path[0] == '\0') strcpy(path, "/");

        char resp[8192];
        list_files(username, path, resp, sizeof(resp));
        send_http_response(ctx->client_fd, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n", resp, strlen(resp));
        return 1;
    }

    /* 删除文件接口 */
    if (strcmp(req->path, "/api/delete") == 0) {
        char path[MAX_PATH];
        get_post_param(req->body, "path", path, sizeof(path));

        if (delete_file(username, path) == 0) {
            send_json_response(ctx->client_fd, 1, "删除成功", NULL);
        } else {
            send_json_response(ctx->client_fd, 0, "删除失败", NULL);
        }
        return 1;
    }

    /* 移动文件接口 */
    if (strcmp(req->path, "/api/move") == 0) {
        char src[MAX_PATH], dst[MAX_PATH];
        get_post_param(req->body, "src", src, sizeof(src));
        get_post_param(req->body, "dst", dst, sizeof(dst));

        if (move_file(username, src, dst) == 0) {
            send_json_response(ctx->client_fd, 1, "移动成功", NULL);
        } else {
            send_json_response(ctx->client_fd, 0, "移动失败", NULL);
        }
        return 1;
    }

    /* 查看文件接口 */
    if (strcmp(req->path, "/api/view") == 0) {
        char path[MAX_PATH];
        get_post_param(req->body, "path", path, sizeof(path));

        char resp[16384];
        view_file(username, path, resp, sizeof(resp), 65536);
        send_http_response(ctx->client_fd, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n", resp, strlen(resp));
        return 1;
    }

    /* 创建目录接口 */
    if (strcmp(req->path, "/api/mkdir") == 0) {
        char path[MAX_PATH];
        get_post_param(req->body, "path", path, sizeof(path));

        if (create_directory(username, path) == 0) {
            send_json_response(ctx->client_fd, 1, "创建目录成功", NULL);
        } else {
            send_json_response(ctx->client_fd, 0, "创建目录失败", NULL);
        }
        return 1;
    }

    /* wget网络下载接口 */
    if (strcmp(req->path, "/api/wget") == 0) {
        char url[1024], save_path[MAX_PATH];
        get_post_param(req->body, "url", url, sizeof(url));
        get_post_param(req->body, "path", save_path, sizeof(save_path));

        TransferContext ctx_trans = {0};
        if (wget_file(username, url, save_path, &ctx_trans) == 0) {
            send_json_response(ctx->client_fd, 1, "下载成功", NULL);
        } else {
            send_json_response(ctx->client_fd, 0, "下载失败", NULL);
        }
        return 1;
    }

    /* 上传文件接口 */
    if (strcmp(req->path, "/api/upload") == 0 && req->body) {
        /* 从multipart中提取文件名 */
        char filename[MAX_PATH];
        char *cd = strstr(req->body, "filename=\"");
        if (cd) {
            cd += 10;
            char *end = strchr(cd, '"');
            if (end) {
                size_t len = end - cd;
                if (len >= sizeof(filename)) len = sizeof(filename) - 1;
                strncpy(filename, cd, len);
                filename[len] = '\0';
            }
        }

        /* 确定保存路径 */
        char filepath[MAX_PATH];
        get_post_param(req->body, "path", filepath, sizeof(filepath));
        if (filepath[0] == '\0') {
            snprintf(filepath, sizeof(filepath), "/%s", filename);
        } else {
            size_t len = strlen(filepath);
            if (len > 0 && filepath[len - 1] == '/') {
                snprintf(filepath + len, sizeof(filepath) - len, "%s", filename);
            }
        }

        /* 处理上传 */
        TransferSession *session = create_transfer_session(ctx->client_fd, username, filepath, 1);
        upload_file(session, req->boundary, req->body, req->body_len);
        destroy_transfer_session(session);

        send_json_response(ctx->client_fd, 1, "上传成功", NULL);
        return 1;
    }

    /* 下载文件接口 */
    if (strncmp(req->path, "/api/download?path=", 19) == 0) {
        char *path_enc = req->path + 19;
        char *path = url_decode(path_enc);

        TransferSession *session = create_transfer_session(ctx->client_fd, username, path, 0);
        download_file(session);
        destroy_transfer_session(session);

        free(path);
        return 1;
    }

    return 0;
}

/**
 * 提供静态文件服务（内部函数）
 * ctx: 客户端上下文
 * req: HTTP请求
 * 返回: 已处理返回1
 */
static int serve_static(ClientContext *ctx, HttpRequest *req) {
    char filepath[512];
    char cwd[1024];
    getcwd(cwd, sizeof(cwd));
    log_msg("INFO", "当前工作目录: %s", cwd);

    /* 默认访问index.html */
    if (strcmp(req->path, "/") == 0) {
        strcpy(filepath, "./www/index.html");
    } else {
        snprintf(filepath, sizeof(filepath), "./www%s", req->path);
        /* 去掉查询字符串 */
        for (char *p = filepath; *p; p++) if (*p == '?') { *p = '\0'; break; }
    }

    log_msg("INFO", "尝试打开文件: %s", filepath);

    /* 打开文件 */
    FILE *f = fopen(filepath, "rb");
    if (!f) {
        log_msg("ERROR", "文件打开失败: %s", strerror(errno));
        const char *resp_404 = "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain\r\n\r\nNot Found";
        send(ctx->client_fd, resp_404, strlen(resp_404), 0);
        return 1;
    }

    /* 根据扩展名设置Content-Type */
    const char *content_type = "text/html; charset=utf-8";
    if (strstr(filepath, ".css")) content_type = "text/css; charset=utf-8";
    else if (strstr(filepath, ".js")) content_type = "application/javascript; charset=utf-8";

    /* 获取文件大小 */
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    /* 读取文件内容 */
    char *body = malloc(size);
    fread(body, 1, size, f);
    fclose(f);

    /* 发送HTTP响应 */
    char headers[512];
    snprintf(headers, sizeof(headers),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %ld\r\n"
        "\r\n",
        content_type, size);

    ssize_t sent = send(ctx->client_fd, headers, strlen(headers), 0);
    log_msg("INFO", "发送头部: %zd bytes", sent);
    sent = send(ctx->client_fd, body, size, 0);
    log_msg("INFO", "发送内容: %zd bytes", sent);
    free(body);

    return 1;
}

/**
 * 处理HTTP请求的主入口
 * ctx: 客户端上下文
 * data: 请求数据
 * len: 数据长度
 * 返回: 成功返回0
 */
int handle_http_request(ClientContext *ctx, const char *data, size_t len) {
    HttpRequest req;

    /* 解析请求 */
    if (parse_http_request(data, len, &req) != 0) {
        const char *resp_400 = "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\n\r\nBad Request";
        send(ctx->client_fd, resp_400, strlen(resp_400), 0);
        return -1;
    }

    log_msg("INFO", "%s %s", req.method, req.path);

    /* 路由：API请求或静态文件 */
    if (strncmp(req.path, "/api/", 5) == 0) {
        handle_api(ctx, &req);
    } else {
        serve_static(ctx, &req);
    }

    return 0;
}
