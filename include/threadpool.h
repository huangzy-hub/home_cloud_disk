/**
 * 家庭云盘 - 线程池模块
 * 主线程处理网络，线程池处理磁盘IO
 */

#ifndef THREADPOOL_H
#define THREADPOOL_H

#include "common.h"

/** 任务类型 */
typedef enum {
    TASK_LOGIN,
    TASK_REGISTER,
    TASK_LIST_FILES,
    TASK_DELETE_FILE,
    TASK_MOVE_FILE,
    TASK_VIEW_FILE,
    TASK_UPLOAD_FILE,
    TASK_DOWNLOAD_FILE,
    TASK_WGET,
    TASK_MKDIR,
} TaskType;

/** 任务结果结构体 */
typedef struct {
    int success;                 /* 是否成功 */
    char message[256];           /* 消息 */
    char data[8192];            /* 返回数据 */
    int data_len;               /* 数据长度 */
    int pipe_fd;                /* 通知主线程用的pipe */
    int is_download;            /* 是否是下载请求（需要特殊处理） */
    char download_path[MAX_PATH]; /* 下载文件路径 */
    char content_type[128];     /* 响应Content-Type */
} TaskResult;

/** 任务结构体 */
typedef struct Task {
    TaskType type;
    ClientContext *ctx;
    char data[4096];
    int data_len;
    struct Task *next;
    /* 保存原始HTTP请求内容 */
    char http_body[8192];
    char http_boundary[256];
    size_t http_body_len;
    /* 任务完成后，结果放这里 */
    TaskResult result;
} Task;

/** 线程池结构体 */
typedef struct {
    pthread_t *threads;
    int thread_count;
    Task *task_queue;
    pthread_mutex_t queue_lock;
    pthread_cond_t queue_cond;
    int shutdown;
} ThreadPool;

ThreadPool* threadpool_create(int thread_count);
int threadpool_add_task(ThreadPool *pool, Task *task);
void threadpool_destroy(ThreadPool *pool);

#endif
