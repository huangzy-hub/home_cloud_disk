/**
 * 家庭云盘 - 线程池实现
 * 主线程只处理网络（除了下载的sendfile也在线程池）
 * 线程池处理所有磁盘IO
 * 任务完成后通过pipe通知主线程（除了下载任务）
 */

#include "threadpool.h"
#include "http.h"
#include "auth.h"
#include "file_ops.h"
#include "transfer.h"
#include <sys/sendfile.h>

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
 * 工作线程函数 - 从队列取任务，执行，通知主线程
 */
static void* worker_thread(void *arg) {
    ThreadPool *pool = (ThreadPool*)arg;

    while (1) {
        pthread_mutex_lock(&pool->queue_lock);

        /* 等待任务或关闭 */
        while (!pool->shutdown && !pool->task_queue) {
            pthread_cond_wait(&pool->queue_cond, &pool->queue_lock);
        }

        if (pool->shutdown) {
            pthread_mutex_unlock(&pool->queue_lock);
            break;
        }

        /* 取任务 */
        Task *task = pool->task_queue;
        pool->task_queue = task->next;

        pthread_mutex_unlock(&pool->queue_lock);

        /* ==========================================
         * 执行任务（磁盘IO在这里！）
         * ==========================================
         */
        TaskResult *result = &task->result;
        result->success = 0;
        result->data_len = 0;
        result->is_download = 0;

        log_msg("INFO", "[线程%ld] 开始处理任务", pthread_self() % 1000);

        switch (task->type) {
            case TASK_LIST_FILES: {
                char username[MAX_USERNAME];
                char path[MAX_PATH];
                log_msg("INFO", "[DEBUG] TASK_LIST_FILES task->data=%s", task->data);
                sscanf(task->data, "%s %s", username, path);
                log_msg("INFO", "[DEBUG] TASK_LIST_FILES parsed username=%s, path=%s", username, path);

                /* 磁盘IO：列出目录 */
                int ret = list_files(username, path, result->data, sizeof(result->data));
                result->data_len = strlen(result->data);
                result->success = (ret == 0) ? 1 : 0;
                strcpy(result->content_type, "application/json");
                snprintf(result->message, sizeof(result->message), "列出文件成功");
                break;
            }
            case TASK_DELETE_FILE: {
                char username[MAX_USERNAME];
                char path[MAX_PATH];
                sscanf(task->data, "%s %s", username, path);

                /* 磁盘IO：删除文件 */
                if (delete_file(username, path) == 0) {
                    result->success = 1;
                    snprintf(result->message, sizeof(result->message), "删除成功");
                } else {
                    snprintf(result->message, sizeof(result->message), "删除失败");
                }
                strcpy(result->content_type, "application/json");
                break;
            }
            case TASK_MOVE_FILE: {
                char username[MAX_USERNAME];
                char src[MAX_PATH], dst[MAX_PATH];
                sscanf(task->data, "%s %s %s", username, src, dst);

                /* 磁盘IO：移动文件 */
                if (move_file(username, src, dst) == 0) {
                    result->success = 1;
                    snprintf(result->message, sizeof(result->message), "移动成功");
                } else {
                    snprintf(result->message, sizeof(result->message), "移动失败");
                }
                strcpy(result->content_type, "application/json");
                break;
            }
            case TASK_MKDIR: {
                char username[MAX_USERNAME];
                char path[MAX_PATH];
                log_msg("INFO", "[DEBUG] TASK_MKDIR task->data=%s", task->data);
                sscanf(task->data, "%s %s", username, path);
                log_msg("INFO", "[DEBUG] TASK_MKDIR parsed username=%s, path=%s", username, path);

                /* 磁盘IO：创建目录 */
                int ret = create_directory(username, path);
                log_msg("INFO", "[DEBUG] TASK_MKDIR create_directory returned %d", ret);
                if (ret == 0) {
                    result->success = 1;
                    snprintf(result->message, sizeof(result->message), "创建目录成功");
                } else {
                    snprintf(result->message, sizeof(result->message), "创建目录失败");
                }
                strcpy(result->content_type, "application/json");
                break;
            }
            case TASK_VIEW_FILE: {
                char username[MAX_USERNAME];
                char path[MAX_PATH];
                sscanf(task->data, "%s %s", username, path);

                /* 磁盘IO：读取文件 */
                view_file(username, path, result->data, sizeof(result->data), 65536);
                result->data_len = strlen(result->data);
                result->success = 1;
                strcpy(result->content_type, "application/json");
                snprintf(result->message, sizeof(result->message), "查看文件成功");
                break;
            }
            case TASK_UPLOAD_FILE: {
                char username[MAX_USERNAME];
                char filepath[MAX_PATH];
                sscanf(task->data, "%s %s", username, filepath);

                /* 磁盘IO：上传文件 */
                TransferSession *session = create_transfer_session(task->ctx->client_fd, username, filepath, 1);
                if (upload_file(session, task->http_boundary, task->http_body, task->http_body_len) == 0) {
                    result->success = 1;
                    snprintf(result->message, sizeof(result->message), "上传成功");
                } else {
                    snprintf(result->message, sizeof(result->message), "上传失败");
                }
                destroy_transfer_session(session);
                strcpy(result->content_type, "application/json");
                break;
            }
            case TASK_DOWNLOAD_FILE: {
                char username[MAX_USERNAME];
                char path[MAX_PATH];
                sscanf(task->data, "%s %s", username, path);

                /* 下载：完全在线程池处理，包括 open/fstat/sendfile */
                char full_path[MAX_PATH];
                if (validate_path(username, path, full_path, sizeof(full_path)) != 0) {
                    send_json_response(task->ctx->client_fd, 0, "路径无效", NULL);
                    break;
                }

                int file_fd = open(full_path, O_RDONLY);
                if (file_fd < 0) {
                    send_json_response(task->ctx->client_fd, 0, "文件不存在", NULL);
                    break;
                }

                struct stat st;
                fstat(file_fd, &st);

                /* 构造HTTP响应头 */
                char headers[512];
                const char *filename = strrchr(path, '/');
                if (filename) filename++;
                else filename = path;

                snprintf(headers, sizeof(headers),
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: application/octet-stream\r\n"
                    "Content-Disposition: attachment; filename=\"%s\"\r\n"
                    "Content-Length: %lld\r\n"
                    "\r\n",
                    filename, (long long)st.st_size);

                send_all(task->ctx->client_fd, headers, strlen(headers));

                /* 零拷贝发送文件 */
                off_t offset = 0;
                while (offset < st.st_size) {
                    ssize_t n = sendfile(task->ctx->client_fd, file_fd, &offset, st.st_size - offset);
                    if (n <= 0) break;
                }

                close(file_fd);
                result->success = 1;
                /* 标记不需要主线程再发送响应 */
                result->data_len = 0;
                break;
            }
            case TASK_WGET: {
                char username[MAX_USERNAME];
                char url[1024], save_path[MAX_PATH];
                log_msg("INFO", "[DEBUG] TASK_WGET task->data=%s", task->data);
                sscanf(task->data, "%s %s %s", username, save_path, url);
                log_msg("INFO", "[DEBUG] TASK_WGET parsed username=%s, save_path=%s, url=%s", username, save_path, url);

                /* 磁盘IO：网络下载 */
                TransferContext ctx_trans = {0};
                if (wget_file(username, url, save_path, &ctx_trans) == 0) {
                    result->success = 1;
                    snprintf(result->message, sizeof(result->message), "下载成功");
                } else {
                    snprintf(result->message, sizeof(result->message), "下载失败");
                }
                strcpy(result->content_type, "application/json");
                break;
            }
            default:
                snprintf(result->message, sizeof(result->message), "未知任务");
                break;
        }

        log_msg("INFO", "[线程%ld] 任务完成", pthread_self() % 1000);

        /* ==========================================
         * 任务完成，通过pipe通知主线程
         * ==========================================
         */
        if (result->pipe_fd > 0) {
            char buf[1] = {'1'};
            /* write() - 写管道，通知主线程 */
            write(result->pipe_fd, buf, 1);
        }
    }

    return NULL;
}

/**
 * 创建线程池
 */
ThreadPool* threadpool_create(int thread_count) {
    ThreadPool *pool = (ThreadPool*)malloc(sizeof(ThreadPool));
    if (!pool) return NULL;

    memset(pool, 0, sizeof(ThreadPool));
    pool->thread_count = thread_count;

    pool->threads = (pthread_t*)malloc(sizeof(pthread_t) * thread_count);
    if (!pool->threads) {
        free(pool);
        return NULL;
    }

    pthread_mutex_init(&pool->queue_lock, NULL);
    pthread_cond_init(&pool->queue_cond, NULL);

    for (int i = 0; i < thread_count; i++) {
        pthread_create(&pool->threads[i], NULL, worker_thread, pool);
    }

    log_msg("INFO", "线程池已创建，%d个工作线程", thread_count);
    return pool;
}

/**
 * 添加任务到线程池
 * 注意：任务必须是动态分配的，线程池处理完后会自动 free
 */
int threadpool_add_task(ThreadPool *pool, Task *task) {
    if (!pool || !task) return -1;

    task->next = NULL;

    pthread_mutex_lock(&pool->queue_lock);

    if (!pool->task_queue) {
        pool->task_queue = task;
    } else {
        Task *p = pool->task_queue;
        while (p->next) p = p->next;
        p->next = task;
    }

    pthread_cond_signal(&pool->queue_cond);
    pthread_mutex_unlock(&pool->queue_lock);

    log_msg("INFO", "任务已加入队列，类型=%d", task->type);
    return 0;
}

/**
 * 销毁线程池
 */
void threadpool_destroy(ThreadPool *pool) {
    if (!pool) return;

    pthread_mutex_lock(&pool->queue_lock);
    pool->shutdown = 1;
    pthread_cond_broadcast(&pool->queue_cond);
    pthread_mutex_unlock(&pool->queue_lock);

    for (int i = 0; i < pool->thread_count; i++) {
        pthread_join(pool->threads[i], NULL);
    }

    Task *task = pool->task_queue;
    while (task) {
        Task *next = task->next;
        free(task);
        task = next;
    }

    pthread_mutex_destroy(&pool->queue_lock);
    pthread_cond_destroy(&pool->queue_cond);
    free(pool->threads);
    free(pool);

    log_msg("INFO", "线程池已销毁");
}
