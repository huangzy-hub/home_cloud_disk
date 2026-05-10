/**
 * 家庭云盘 - 主服务器
 * ==========================================
 * 架构：epoll主线程 + 线程池
 * ==========================================
 *
 * 分工明确：
 *
 * 1. 主线程（只干网络！）
 *    ├─ epoll 监听 socket 事件
 *    ├─ accept() 接收新连接
 *    ├─ recv() 接收网络数据
 *    ├─ send() 发送网络数据
 *    └─ 绝不碰磁盘 I/O！！！
 *
 * 2. 线程池（干脏活累活！）
 *    ├─ 磁盘文件读取
 *    ├─ 磁盘文件写入
 *    ├─ pwrite/pread 分段读写
 *    ├─ 用户数据库读写
 *    └─ 所有阻塞操作全丢线程池
 *
 * 3. 通知机制：pipe
 *    ├─ 线程池完成任务 -> write pipe
 *    ├─ 主线程 epoll 监听到 pipe -> send() 响应
 *
 * ==========================================
 */

#include "common.h"
#include "auth.h"
#include "http.h"
#include "threadpool.h"

/** 最大支持的客户端数量 */
#define MAX_CLIENTS 1024
/** 线程池线程数量 */
#define THREAD_POOL_SIZE 4

/** 线程池全局指针 */
static ThreadPool *g_threadpool = NULL;

/**
 * 客户端结构体 - 增加pipe用于线程池通知
 */
typedef struct {
    int fd;               /* socket文件描述符 */
    int notify_pipe[2];  /* 线程池完成通知管道 */
    char buffer[BUFFER_SIZE];  /* 接收缓冲区 */
    size_t buffer_len;        /* 缓冲区已用长度 */
    ClientContext ctx;      /* 客户端上下文 */
    /* 保存当前任务，等线程池完成 */
    Task *pending_task;
} Client;

/** 服务器运行标志 */
static volatile int running = 1;

/**
 * 信号处理函数
 */
static void sig_handler(int sig) {
    (void)sig;
    running = 0;
    log_msg("INFO", "正在关闭服务器...");
}

/**
 * 设置socket为非阻塞模式
 */
static int set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

/**
 * 创建并监听服务器socket
 */
static int create_server_socket(int port) {
    int sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fd < 0) {
        log_msg("ERROR", "创建socket失败: %s", strerror(errno));
        return -1;
    }

    int opt = 1;
    setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(port);

    if (bind(sock_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        log_msg("ERROR", "绑定端口失败: %s", strerror(errno));
        close(sock_fd);
        return -1;
    }

    if (listen(sock_fd, SOMAXCONN) < 0) {
        log_msg("ERROR", "监听失败: %s", strerror(errno));
        close(sock_fd);
        return -1;
    }

    /* 服务器socket保持阻塞模式，更稳定 */
    log_msg("INFO", "服务器启动在端口 %d", port);
    log_msg("INFO", "架构: epoll主线程 + %d线程池", THREAD_POOL_SIZE);
    return sock_fd;
}

/**
 * 初始化客户端结构体 - 同时创建pipe
 */
static void init_client(Client *client, int fd) {
    memset(client, 0, sizeof(Client));
    client->fd = fd;
    client->ctx.client_fd = fd;
    pthread_mutex_init(&client->ctx.mutex, NULL);

    /* 创建pipe，用于线程池通知主线程任务完成 */
    pipe(client->notify_pipe);
    set_nonblocking(client->notify_pipe[0]);
    set_nonblocking(client->notify_pipe[1]);

    log_msg("INFO", "客户端初始化，pipe fd=%d", client->notify_pipe[0]);
}

/**
 * 清理客户端资源
 */
static void cleanup_client(Client *client) {
    if (client->fd >= 0) {
        close(client->fd);
    }
    if (client->notify_pipe[0] > 0) close(client->notify_pipe[0]);
    if (client->notify_pipe[1] > 0) close(client->notify_pipe[1]);
    pthread_mutex_destroy(&client->ctx.mutex);
    if (client->pending_task) free(client->pending_task);
    memset(client, 0, sizeof(Client));
    client->fd = -1;
}


/**
 * 主函数
 */
int main(int argc, char *argv[]) {
    int port = PORT;
    if (argc > 1) port = atoi(argv[1]);

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);

    init_server();
    init_storage();
    init_auth();

    /* ==========================================
     * 1. 创建线程池
     * ==========================================
     */
    g_threadpool = threadpool_create(THREAD_POOL_SIZE);
    if (!g_threadpool) {
        log_msg("ERROR", "创建线程池失败");
        return 1;
    }

    /* ==========================================
     * 2. 创建服务器socket
     * ==========================================
     */
    int server_fd = create_server_socket(port);
    if (server_fd < 0) {
        threadpool_destroy(g_threadpool);
        return 1;
    }

    int epoll_fd = epoll_create1(0);
    if (epoll_fd < 0) {
        log_msg("ERROR", "创建epoll失败: %s", strerror(errno));
        threadpool_destroy(g_threadpool);
        close(server_fd);
        return 1;
    }

    struct epoll_event server_event;
    server_event.events = EPOLLIN;
    server_event.data.fd = server_fd;
    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, server_fd, &server_event);

    Client *clients = calloc(MAX_CLIENTS, sizeof(Client));
    for (int i = 0; i < MAX_CLIENTS; i++) clients[i].fd = -1;

    struct epoll_event *events = calloc(MAX_EVENTS, sizeof(struct epoll_event));

    log_msg("INFO", "家庭云盘服务器已启动");
    log_msg("INFO", "主线程负责: epoll + 网络IO");
    log_msg("INFO", "线程池负责: 磁盘IO");

    time_t last_cleanup = time(NULL);

    /* ==========================================
     * 3. 主事件循环（epoll + 网络IO处理）
     *
     * 架构分工：
     * - 主线程：负责所有网络IO (accept/recv/send) + epoll事件循环
     * - 线程池：负责所有磁盘IO操作 (list/delete/mkdir/upload/download/wget等)
     * - 通知机制：线程池完成任务后通过 pipe 通知主线程发送响应
     *
     * ==========================================
     */
    while (running) {
        /* epoll_wait: 等待事件，超时1秒，方便检查running标志 */
        int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, 1000);

        /* 定期清理过期的登录session，每分钟一次 */
        time_t now = time(NULL);
        if (now - last_cleanup > 60) {
            cleanup_sessions();
            last_cleanup = now;
        }

        /* 遍历所有就绪的事件 */
        for (int i = 0; i < nfds; i++) {
            int fd = events[i].data.fd;

            /* 判断事件类型：是客户端socket还是线程池通知pipe */
            int is_pipe = 0;

            /* 查找这个fd对应的客户端：是客户端socket还是pipe读端 */
            Client *client = NULL;
            for (int c = 0; c < MAX_CLIENTS; c++) {
                if (clients[c].fd == fd) {
                    /* 这个fd是客户端的socket */
                    client = &clients[c];
                    break;
                }
                if (clients[c].notify_pipe[0] == fd) {
                    /* 这个fd是该客户端的pipe读端（线程池用来通知任务完成） */
                    client = &clients[c];
                    is_pipe = 1;
                    break;
                }
            }

            if (fd == server_fd) {
                /* ==========================================
                 * 事件1：服务器socket有新连接
                 * ==========================================
                 */
                struct sockaddr_in client_addr;
                socklen_t client_len = sizeof(client_addr);
                int client_fd = accept(server_fd, (struct sockaddr*)&client_addr, &client_len);

                if (client_fd >= 0) {
                    /* 检查是否超过最大连接数 */
                    if (client_fd >= MAX_CLIENTS) {
                        log_msg("WARN", "客户端太多，拒绝连接");
                        close(client_fd);
                        continue;
                    }

                    /* 初始化客户端结构体，创建pipe */
                    init_client(&clients[client_fd], client_fd);

                    /* 把客户端socket加入epoll，监听读事件 */
                    struct epoll_event client_event;
                    client_event.events = EPOLLIN;
                    client_event.data.fd = client_fd;
                    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, client_fd, &client_event);

                    /* 把该客户端的pipe读端也加入epoll，监听线程池通知，用边缘触发 */
                    struct epoll_event pipe_event;
                    pipe_event.events = EPOLLIN | EPOLLET;
                    pipe_event.data.fd = clients[client_fd].notify_pipe[0];
                    epoll_ctl(epoll_fd, EPOLL_CTL_ADD, clients[client_fd].notify_pipe[0], &pipe_event);

                    log_msg("INFO", "新连接: %s:%d", inet_ntoa(client_addr.sin_addr), ntohs(client_addr.sin_port));
                }
            } else if (is_pipe && client) {
                /* ==========================================
                 * 事件2：pipe可读 - 线程池任务完成！
                 *
                 * 线程池处理完磁盘IO任务后，会往pipe写一个字节，
                 * 主线程收到后根据任务类型发送对应的HTTP响应
                 * ==========================================
                 */
                char buf[16];
                /* 读取pipe，清空事件 */
                ssize_t n = read(client->notify_pipe[0], buf, sizeof(buf));
                log_msg("INFO", "[DEBUG] 收到pipe通知，fd=%d, read=%zd bytes", client->fd, n);

                if (client->pending_task) {
                    TaskResult *result = &client->pending_task->result;
                    log_msg("INFO", "[DEBUG] pending_task存在，type=%d, success=%d, data_len=%d",
                        client->pending_task->type, result->success, result->data_len);

                    /* 下载任务特殊：已经在线程池里完整发送了响应（open/fstat/sendfile）
                       不需要主线程再做任何事 */
                    if (client->pending_task->type != TASK_DOWNLOAD_FILE) {
                        log_msg("INFO", "[DEBUG] 开始发送响应");
                        if (result->data_len > 0) {
                            /* 有数据的响应：比如 list files, view file 等 */
                            char headers[512];
                            snprintf(headers, sizeof(headers),
                                "HTTP/1.1 200 OK\r\n"
                                "Content-Type: %s\r\n"
                                "Content-Length: %d\r\n"
                                "\r\n",
                                result->content_type, result->data_len);
                            log_msg("INFO", "[DEBUG] 发送数据响应, data_len=%d", result->data_len);
                            send_http_response(client->fd, headers, result->data, result->data_len);
                        } else {
                            /* 简单JSON响应：比如 delete, mkdir, move 等 */
                            log_msg("INFO", "[DEBUG] 发送JSON响应, success=%d, message=%s",
                                result->success, result->message);
                            send_json_response(client->fd, result->success, result->message, NULL);
                        }
                        log_msg("INFO", "[DEBUG] 响应发送完成");
                    } else {
                        log_msg("INFO", "[DEBUG] 下载任务，跳过响应发送（已在线程池处理）");
                    }

                    /* 清理pending_task */
                    free(client->pending_task);
                    client->pending_task = NULL;
                } else {
                    log_msg("WARN", "[DEBUG] 收到pipe通知但pending_task是NULL!");
                }
            } else if (client) {
                /* ==========================================
                 * 事件3：客户端socket可读 - 接收HTTP请求
                 * ==========================================
                 */
                if (events[i].events & EPOLLIN) {
                    /* 如果已经有 pending_task，就不处理新请求了 */
                    if (client->pending_task) {
                        log_msg("INFO", "[DEBUG] 已有 pending_task，跳过本次读事件");
                        continue;
                    }

                    /* recv() - 从socket读取数据到客户端buffer */
                    ssize_t n = recv(fd, client->buffer + client->buffer_len,
                                     BUFFER_SIZE - client->buffer_len - 1, 0);
                    if (n <= 0) {
                        /* 连接关闭或出错 */
                        if (n == 0) log_msg("INFO", "连接关闭: %d", fd);
                        else log_msg("ERROR", "读取错误: %s", strerror(errno));

                        /* 从epoll移除socket和pipe，清理资源 */
                        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL);
                        epoll_ctl(epoll_fd, EPOLL_CTL_DEL, client->notify_pipe[0], NULL);
                        cleanup_client(client);
                        continue;
                    }

                    /* 更新buffer长度，确保字符串结束 */
                    client->buffer_len += n;
                    client->buffer[client->buffer_len] = '\0';

                    log_msg("INFO", "[DEBUG] 收到 %zd bytes, buffer_len=%zu", n, client->buffer_len);
                    log_msg("INFO", "[DEBUG] 当前 buffer 内容:\n%.*s", (int)client->buffer_len, client->buffer);

                    /* 检查是否收到完整HTTP请求头（以\r\n\r\n结尾） */
                    const char *header_end = strstr(client->buffer, "\r\n\r\n");
                    if (header_end != NULL) {
                        /* 先尝试解析请求，看是否有 Content-Length */
                        HttpRequest req_temp;
                        if (parse_http_request(client->buffer, client->buffer_len, &req_temp) == 0) {
                            size_t header_size = header_end + 4 - client->buffer;
                            size_t total_required = header_size + req_temp.content_length;

                            log_msg("INFO", "[DEBUG] Content-Length: %zu, 当前已收到 body: %zu",
                                req_temp.content_length, client->buffer_len - header_size);

                            /* 如果有 Content-Length 并且还没收完，继续等 */
                            if (req_temp.content_length > 0 && client->buffer_len < total_required) {
                                log_msg("INFO", "[DEBUG] 等待更多数据... (需要 %zu 字节)", total_required);
                                continue;
                            }
                        }
                    }

                    /* 检查是否收到完整请求或 buffer 满 */
                    if (header_end != NULL || client->buffer_len >= BUFFER_SIZE - 1) {
                        /* ==========================================
                         * HTTP请求解析完成，开始分发处理
                         * ==========================================
                         */
                        HttpRequest req;
                        if (parse_http_request(client->buffer, client->buffer_len, &req) == 0) {
                            log_msg("INFO", "主线程处理请求: %s %s", req.method, req.path);

                            /* 从原始请求中提取完整路径（包含query string） */
                            char full_req_path[256] = {0};
                            const char* path_start = strstr(client->buffer, " ");
                            if (path_start) {
                                path_start++;
                                const char* path_end = strstr(path_start, " ");
                                if (path_end && (path_end - path_start) < 255) {
                                    strncpy(full_req_path, path_start, path_end - path_start);
                                    full_req_path[path_end - path_start] = '\0';
                                }
                            }
                            log_msg("INFO", "[DEBUG] Full request path: %s", full_req_path);

                            /* 根据请求类型分发：
                               - 登录/注册：直接在主线程处理（只有简单数据库操作）
                               - API请求（需要磁盘IO）：丢给线程池
                               - 静态文件：直接在主线程处理（读小文件）
                             */
                            int request_handled = 0;

                            /* 登录/注册直接在主线程处理：简单的文件数据库操作 */
                            if (strcmp(req.path, "/api/login") == 0 || strcmp(req.path, "/api/register") == 0) {
                                handle_http_request(&client->ctx, client->buffer, client->buffer_len);
                                request_handled = 1;
                            } else if (strncmp(req.path, "/api/", 5) == 0) {
                                /* ==========================================
                                 * API请求（需要磁盘IO）：丢给线程池！
                                 * ==========================================
                                 */
                                char username[MAX_USERNAME];
                                int authorized = validate_session(req.session_id, username) == 0;

                                if (!authorized) {
                                    send_json_response(client->fd, 0, "未登录", NULL);
                                    request_handled = 1;
                                } else {
                                    strncpy(client->ctx.username, username, MAX_USERNAME - 1);

                                    /* 构造任务对象 */
                                    Task task;
                                    memset(&task, 0, sizeof(task));
                                    task.ctx = &client->ctx;
                                    /* 设置任务完成后的通知pipe写端 */
                                    task.result.pipe_fd = client->notify_pipe[1];

                                    int task_valid = 1;

                                    /* 根据API路径设置不同的任务类型和参数 */
                                    if (strcmp(req.path, "/api/list") == 0) {
                                        task.type = TASK_LIST_FILES;
                                        char path[MAX_PATH];
                                        get_post_param(req.body, "path", path, sizeof(path));
                                        if (path[0] == '\0') strcpy(path, "/");
                                        log_msg("INFO", "[DEBUG] /api/list got path=%s", path);
                                        snprintf(task.data, sizeof(task.data), "%s %s", username, path);
                                    } else if (strcmp(req.path, "/api/delete") == 0) {
                                        task.type = TASK_DELETE_FILE;
                                        char path[MAX_PATH];
                                        get_post_param(req.body, "path", path, sizeof(path));
                                        snprintf(task.data, sizeof(task.data), "%s %s", username, path);
                                    } else if (strcmp(req.path, "/api/move") == 0) {
                                        task.type = TASK_MOVE_FILE;
                                        char src[MAX_PATH], dst[MAX_PATH];
                                        get_post_param(req.body, "src", src, sizeof(src));
                                        get_post_param(req.body, "dst", dst, sizeof(dst));
                                        snprintf(task.data, sizeof(task.data), "%s %s %s", username, src, dst);
                                    } else if (strcmp(req.path, "/api/mkdir") == 0) {
                                        task.type = TASK_MKDIR;
                                        char path[MAX_PATH];
                                        get_post_param(req.body, "path", path, sizeof(path));
                                        log_msg("INFO", "[DEBUG] /api/mkdir got path=%s", path);
                                        snprintf(task.data, sizeof(task.data), "%s %s", username, path);
                                    } else if (strcmp(req.path, "/api/view") == 0) {
                                        task.type = TASK_VIEW_FILE;
                                        char path[MAX_PATH];
                                        get_post_param(req.body, "path", path, sizeof(path));
                                        snprintf(task.data, sizeof(task.data), "%s %s", username, path);
                                    } else if (strcmp(req.path, "/api/upload") == 0 && req.body) {
                                        task.type = TASK_UPLOAD_FILE;
                                        /* 从multipart请求中提取文件名 */
                                        char filename[MAX_PATH] = {0};
                                        log_msg("INFO", "[DEBUG] req.body 前200字节: %.*s", (int)(req.body_len > 200 ? 200 : req.body_len), req.body);
                                        char *cd = strstr(req.body, "filename=\"");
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
                                        log_msg("INFO", "[DEBUG] 提取到的 filename=%s", filename);
                                        /* 从 form data 中读取 path 字段 */
                                        log_msg("INFO", "[DEBUG] 上传 full_req_path=%s", full_req_path);
                                        char filepath[MAX_PATH] = {0};

                                        /* 在 req.body 中查找 "name=\"path\"" */
                                        const char* path_part = strstr(req.body, "name=\"path\"");
                                        if (path_part) {
                                            /* 找后面的空行 */
                                            const char* data_start = strstr(path_part, "\r\n\r\n");
                                            if (data_start) {
                                                data_start += 4;
                                                /* 找后面的 boundary */
                                                const char* data_end = strstr(data_start, req.boundary);
                                                if (data_end && data_end > data_start) {
                                                    /* 去掉结尾的 \r\n */
                                                    size_t len = data_end - data_start;
                                                    if (len >= 2 && data_start[len - 2] == '\r' && data_start[len - 1] == '\n') {
                                                        len -= 2;
                                                    }
                                                    if (len < sizeof(filepath)) {
                                                        strncpy(filepath, data_start, len);
                                                        filepath[len] = '\0';
                                                    }
                                                }
                                            }
                                        }
                                        log_msg("INFO", "[DEBUG] 上传 filename=%s, filepath=%s", filename, filepath);
                                        /* 确定文件保存路径 */
                                        if (filepath[0] == '\0') {
                                            snprintf(filepath, sizeof(filepath), "/%s", filename);
                                        } else {
                                            size_t len = strlen(filepath);
                                            if (len > 0 && filepath[len - 1] == '/') {
                                                snprintf(filepath + len, sizeof(filepath) - len, "%s", filename);
                                            } else {
                                                snprintf(filepath + len, sizeof(filepath) - len, "/%s", filename);
                                            }
                                        }
                                        log_msg("INFO", "[DEBUG] 上传最终 filepath=%s", filepath);
                                        snprintf(task.data, sizeof(task.data), "%s %s", username, filepath);
                                        /* 保存整个HTTP body和boundary，线程池需要用它们解析multipart */
                                        if (req.body_len < sizeof(task.http_body)) {
                                            memcpy(task.http_body, req.body, req.body_len);
                                            task.http_body_len = req.body_len;
                                        }
                                        strncpy(task.http_boundary, req.boundary, sizeof(task.http_boundary) - 1);
                                    } else if (strncmp(full_req_path, "/api/download?path=", 19) == 0) {
                                        task.type = TASK_DOWNLOAD_FILE;
                                        char *path_enc = full_req_path + 19;
                                        char *path = url_decode(path_enc);
                                        snprintf(task.data, sizeof(task.data), "%s %s", username, path);
                                        free(path);
                                    } else if (strcmp(req.path, "/api/wget") == 0) {
                                        task.type = TASK_WGET;
                                        char url[1024], save_path[MAX_PATH];
                                        get_post_param(req.body, "url", url, sizeof(url));
                                        get_post_param(req.body, "path", save_path, sizeof(save_path));
                                        snprintf(task.data, sizeof(task.data), "%s %s %s", username, save_path, url);
                                    } else {
                                        /* 其他未识别的API，直接处理 */
                                        task_valid = 0;
                                        handle_http_request(&client->ctx, client->buffer, client->buffer_len);
                                        request_handled = 1;
                                    }

                                    if (task_valid) {
                                        log_msg("INFO", "[DEBUG] 准备加入线程池，type=%d", task.type);
                                        /* 保存pending_task，等线程池通知时用 */
                                        client->pending_task = (Task*)malloc(sizeof(Task));
                                        memcpy(client->pending_task, &task, sizeof(task));

                                        /* 加入线程池任务队列，唤醒工作线程 */
                                        threadpool_add_task(g_threadpool, client->pending_task);
                                        log_msg("INFO", "[DEBUG] 已加入线程池");
                                        request_handled = 1;
                                    }
                                }
                            } else {
                                /* 静态文件（HTML/CSS/JS）直接在主线程处理 */
                                handle_http_request(&client->ctx, client->buffer, client->buffer_len);
                                request_handled = 1;
                            }

                            /* 只有请求真正被处理了，才清空 buffer */
                            if (request_handled) {
                                log_msg("INFO", "[DEBUG] 请求已处理，清空 buffer");
                                memset(client->buffer, 0, sizeof(client->buffer));
                                client->buffer_len = 0;
                            }
                        } else {
                            /* 解析失败，清空 buffer */
                            log_msg("ERROR", "解析 HTTP 请求失败，清空 buffer");
                            memset(client->buffer, 0, sizeof(client->buffer));
                            client->buffer_len = 0;
                        }
                    }
                }

                /* 处理socket错误或挂断事件 */
                if (events[i].events & (EPOLLERR | EPOLLHUP)) {
                    log_msg("INFO", "连接错误或挂起: %d", fd);
                    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, NULL);
                    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, client->notify_pipe[0], NULL);
                    cleanup_client(client);
                }
            }
        }
    }

    /* ==========================================
     * 服务器退出，清理资源
     * ==========================================
     */
    log_msg("INFO", "正在清理资源...");

    /* 销毁线程池：先通知关闭，再等待所有工作线程退出 */
    if (g_threadpool) {
        threadpool_destroy(g_threadpool);
    }

    /* 清理所有客户端资源 */
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].fd >= 0) cleanup_client(&clients[i]);
    }

    /* 释放内存 */
    free(clients);
    free(events);
    close(epoll_fd);
    close(server_fd);
    log_msg("INFO", "服务器已关闭");
    return 0;
}
