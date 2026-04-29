/**
 * 家庭云盘 - 文件传输模块
 * 实现文件上传、下载、网络下载等功能
 * 支持多线程分块传输加速
 */

#include "transfer.h"
#include "auth.h"
#include <sys/wait.h>
#include <netdb.h>

/**
 * 创建传输会话
 * client_fd: 客户端socket
 * username: 用户名
 * filepath: 文件路径
 * is_upload: 是否为上传（1=上传，0=下载）
 * 返回: 会话指针，失败返回NULL
 */
TransferSession* create_transfer_session(int client_fd, const char *username, const char *filepath, int is_upload) {
    TransferSession *s = malloc(sizeof(TransferSession));
    if (!s) return NULL;

    /* 初始化字段 */
    memset(s, 0, sizeof(TransferSession));
    s->client_fd = client_fd;
    strncpy(s->username, username, MAX_USERNAME - 1);
    strncpy(s->filepath, filepath, MAX_PATH - 1);
    s->is_upload = is_upload;
    pthread_mutex_init(&s->cancel_mutex, NULL);
    pipe(s->progress_pipe);

    return s;
}

/**
 * 销毁传输会话，释放资源
 * session: 会话指针
 */
void destroy_transfer_session(TransferSession *session) {
    if (!session) return;

    /* 关闭管道 */
    close(session->progress_pipe[0]);
    close(session->progress_pipe[1]);
    /* 销毁锁 */
    pthread_mutex_destroy(&session->cancel_mutex);
    /* 释放内存 */
    free(session);
}

/**
 * 取消传输
 * 设置取消标志
 * session: 传输会话
 */
void cancel_transfer(TransferSession *session) {
    pthread_mutex_lock(&session->cancel_mutex);
    session->cancel_flag = 1;
    pthread_mutex_unlock(&session->cancel_mutex);
    log_msg("INFO", "传输已取消");
}

/**
 * 检查是否已取消（内部函数）
 * session: 传输会话
 * 返回: 已取消返回1，否则返回0
 */
static int is_cancelled(TransferSession *session) {
    int ret;
    pthread_mutex_lock(&session->cancel_mutex);
    ret = session->cancel_flag;
    pthread_mutex_unlock(&session->cancel_mutex);
    return ret;
}

/**
 * 传输单个文件块的线程函数
 * arg: PartTask指针
 * 返回: NULL
 */
static void* transfer_part(void *arg) {
    PartTask *task = (PartTask*)arg;
    char buf[BUFFER_SIZE];
    off_t remaining = task->length;
    off_t offset = task->start;

    /* 分块读写，直到完成 */
    while (remaining > 0) {
        ssize_t read_len = (remaining > BUFFER_SIZE) ? BUFFER_SIZE : remaining;

        /* 从指定位置读取 */
        if (pread(task->src_fd, buf, read_len, offset) != read_len) {
            log_msg("ERROR", "读取文件部分失败");
            break;
        }

        /* 写入指定位置 */
        if (pwrite(task->dst_fd, buf, read_len, offset) != read_len) {
            log_msg("ERROR", "写入文件部分失败");
            break;
        }

        remaining -= read_len;
        offset += read_len;

        /* 更新进度 */
        pthread_mutex_lock(&task->transfer->progress_mutex);
        task->transfer->processed += read_len;
        pthread_mutex_unlock(&task->transfer->progress_mutex);
    }

    return NULL;
}

/**
 * 多线程文件复制（当前未被使用，但保留）
 * 使用lseek定位，多线程并行读写，提高机械磁盘速度
 * src_path: 源文件
 * dst_path: 目标文件
 * transfer: 传输上下文
 * 返回: 成功返回0，失败返回-1
 */
static int copy_file_multithreaded(const char *src_path, const char *dst_path, TransferContext *transfer) {
    /* 打开源文件 */
    int src_fd = open(src_path, O_RDONLY);
    if (src_fd < 0) return -1;

    /* 获取文件大小 */
    struct stat st;
    fstat(src_fd, &st);

    /* 打开目标文件 */
    int dst_fd = open(dst_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dst_fd < 0) {
        close(src_fd);
        return -1;
    }
    /* 预先分配文件大小 */
    ftruncate(dst_fd, st.st_size);

    pthread_t threads[NUM_PARTS];
    PartTask tasks[NUM_PARTS];
    off_t part_size = st.st_size / NUM_PARTS;
    off_t remainder = st.st_size % NUM_PARTS;

    /* 初始化传输进度 */
    transfer->total_size = st.st_size;
    transfer->processed = 0;

    /* 创建多个线程分别处理不同块 */
    for (int i = 0; i < NUM_PARTS; i++) {
        tasks[i].part_id = i;
        tasks[i].src_fd = src_fd;
        tasks[i].dst_fd = dst_fd;
        tasks[i].start = i * part_size;
        tasks[i].length = (i == NUM_PARTS - 1) ? part_size + remainder : part_size;
        tasks[i].transfer = transfer;

        pthread_create(&threads[i], NULL, transfer_part, &tasks[i]);
    }

    /* 等待所有线程完成 */
    for (int i = 0; i < NUM_PARTS; i++) {
        pthread_join(threads[i], NULL);
    }

    close(src_fd);
    close(dst_fd);
    return 0;
}

/**
 * 处理文件上传
 * 从multipart/form-data请求中提取文件内容并保存
 * session: 传输会话
 * boundary: multipart边界
 * content_data: 请求体数据
 * content_len: 请求体长度
 * 返回: 成功返回0，失败返回-1
 */
int upload_file(TransferSession *session, const char *boundary, const char *content_data, size_t content_len) {
    char full_path[MAX_PATH];

    /* 验证路径 */
    if (validate_path(session->username, session->filepath, full_path, sizeof(full_path)) != 0) {
        return -1;
    }

    /* 查找boundary位置 */
    const char *boundary_start = strstr(content_data, boundary);
    if (!boundary_start) return -1;

    /* 查找文件内容开始位置（在Content-Disposition等头之后） */
    const char *file_start = strstr(boundary_start, "\r\n\r\n");
    if (!file_start) return -1;
    file_start += 4;

    /* 查找文件内容结束位置（下一个boundary之前） */
    const char *file_end = strstr(file_start, boundary);
    if (!file_end) return -1;

    size_t file_len = file_end - file_start - 2; /* -2是去掉最后的\r\n */

    /* 写入临时文件 */
    char tmp_path[MAX_PATH];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", full_path);

    FILE *f = fopen(tmp_path, "wb");
    if (!f) return -1;

    /* 写入文件内容 */
    size_t written = 0;
    while (written < file_len && !is_cancelled(session)) {
        size_t chunk = (file_len - written > BUFFER_SIZE) ? BUFFER_SIZE : file_len - written;
        fwrite(file_start + written, 1, chunk, f);
        written += chunk;

        /* 每1MB输出一次进度 */
        if (written % (1024*1024) == 0) {
            log_msg("INFO", "上传进度: %zu/%zu", written, file_len);
        }
    }

    fclose(f);

    /* 如果被取消，删除临时文件 */
    if (is_cancelled(session)) {
        unlink(tmp_path);
        return -1;
    }

    /* 如果文件大于等于1MB，用多线程复制提速
     * 小文件直接重命名，避免多线程开销
     */
    if (file_len >= 1024 * 1024) {
        log_msg("INFO", "使用多线程复制文件...");
        TransferContext tctx = {0};
        pthread_mutex_init(&tctx.progress_mutex, NULL);
        /* copy_file_multithreaded() - 多线程并行复制
         * 使用pread/pwrite在不同位置读写
         */
        if (copy_file_multithreaded(tmp_path, full_path, &tctx) == 0) {
            unlink(tmp_path);  /* 删除临时文件 */
            log_msg("INFO", "文件上传完成: %s (%zu bytes)", full_path, file_len);
            pthread_mutex_destroy(&tctx.progress_mutex);
            return 0;
        } else {
            log_msg("WARN", "多线程复制失败，回退到重命名");
            pthread_mutex_destroy(&tctx.progress_mutex);
            /* 回退：直接重命名 */
            rename(tmp_path, full_path);
            log_msg("INFO", "文件上传完成: %s (%zu bytes)", full_path, file_len);
            return 0;
        }
    } else {
        /* 小文件直接重命名 */
        rename(tmp_path, full_path);
        log_msg("INFO", "文件上传完成: %s (%zu bytes)", full_path, file_len);
        return 0;
    }
}

/**
 * 处理文件下载
 * 读取文件并通过HTTP发送给客户端
 * session: 传输会话
 * 返回: 成功返回0，失败返回-1
 */
int download_file(TransferSession *session) {
    char full_path[MAX_PATH];

    /* 验证路径 */
    if (validate_path(session->username, session->filepath, full_path, sizeof(full_path)) != 0) {
        return -1;
    }

    /* 打开文件 */
    int fd = open(full_path, O_RDONLY);
    if (fd < 0) {
        log_msg("ERROR", "打开文件失败: %s", strerror(errno));
        return -1;
    }

    /* 获取文件大小 */
    struct stat st;
    fstat(fd, &st);

    /* 构造HTTP响应头 */
    char headers[512];
    snprintf(headers, sizeof(headers),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment; filename=\"%s\"\r\n"
        "Content-Length: %lld\r\n"
        "\r\n",
        strrchr(session->filepath, '/') ? strrchr(session->filepath, '/') + 1 : session->filepath,
        (long long)st.st_size);

    /* send() - 发送HTTP响应头 */
    send(session->client_fd, headers, strlen(headers), 0);

    /* sendfile() - 零拷贝传输文件（直接从文件到socket）
     * 参数: out_fd = 输出socket
     *       in_fd = 输入文件
     *       offset = 偏移指针（会更新）
     *       count = 要传输的字节数
     * 返回: 实际传输的字节数
     * 优势: 不经过用户空间，效率高
     */
    off_t sent = 0;
    while (sent < st.st_size && !is_cancelled(session)) {
        ssize_t n = sendfile(session->client_fd, fd, &sent, st.st_size - sent);
        if (n <= 0) break;

        /* 每1MB输出一次进度 */
        if (sent % (1024*1024) == 0) {
            log_msg("INFO", "下载进度: %lld/%lld", (long long)sent, (long long)st.st_size);
        }
    }

    close(fd);

    /* 如果被取消，返回失败 */
    if (is_cancelled(session)) {
        log_msg("INFO", "下载已取消");
        return -1;
    }

    log_msg("INFO", "文件下载完成: %s", full_path);
    return 0;
}

/**
 * 从网络下载文件（类似wget）
 * 使用系统 wget 命令
 * username: 用户名
 * url: 要下载的URL
 * save_path: 保存路径
 * progress: 传输进度上下文
 * 返回: 成功返回0，失败返回-1
 */
int wget_file(const char *username, const char *url, const char *save_path, TransferContext *progress) {
    char full_path[MAX_PATH];

    log_msg("INFO", "[DEBUG] wget_file username=%s, url=%s, save_path=%s", username, url, save_path);

    /* 验证保存路径 */
    if (validate_path(username, save_path, full_path, sizeof(full_path)) != 0) {
        log_msg("ERROR", "[DEBUG] wget_file validate_path failed");
        return -1;
    }
    log_msg("INFO", "[DEBUG] wget_file full_path=%s", full_path);

    /* 使用系统 wget 命令下载 */
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "wget -q -O '%s' '%s'", full_path, url);
    log_msg("INFO", "[DEBUG] wget_file executing: %s", cmd);

    int ret = system(cmd);
    log_msg("INFO", "[DEBUG] wget_file system returned %d", ret);

    if (ret == 0) {
        log_msg("INFO", "wget完成: %s", full_path);
        return 0;
    } else {
        log_msg("ERROR", "wget失败: %s", url);
        return -1;
    }
}
