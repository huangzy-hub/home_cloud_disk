/**
 * 家庭云盘 - 文件传输模块头文件
 * 提供文件上传、下载、网络下载等功能
 */

#ifndef TRANSFER_H
#define TRANSFER_H

#include "common.h"

/** 分块传输的分块数 */
#define NUM_PARTS 4
/** 每个分块的大小 */
#define PART_SIZE (1024 * 1024 * 4)

/**
 * 传输会话结构体
 * 管理一次文件传输的所有状态
 */
typedef struct {
    int client_fd;               /* 客户端socket */
    char filepath[MAX_PATH];     /* 文件路径 */
    char username[MAX_USERNAME]; /* 用户名 */
    long long file_size;         /* 文件大小 */
    int is_upload;               /* 1=上传，0=下载 */
    int cancel_flag;             /* 取消标志 */
    pthread_mutex_t cancel_mutex;/* 取消标志的互斥锁 */
    pthread_t progress_thread;   /* 进度线程 */
    int progress_pipe[2];        /* 进度管道 */
} TransferSession;

/**
 * 创建传输会话
 * client_fd: 客户端socket
 * username: 用户名
 * filepath: 文件路径
 * is_upload: 是否为上传
 * 返回: 会话指针，失败返回NULL
 */
TransferSession* create_transfer_session(int client_fd, const char *username, const char *filepath, int is_upload);

/**
 * 销毁传输会话，释放资源
 * session: 会话指针
 */
void destroy_transfer_session(TransferSession *session);

/**
 * 处理文件上传
 * session: 传输会话
 * boundary: multipart边界
 * content_data: 请求体数据
 * content_len: 请求体长度
 * 返回: 成功返回0，失败返回-1
 */
int upload_file(TransferSession *session, const char *boundary, const char *content_data, size_t content_len);

/**
 * 处理文件下载
 * session: 传输会话
 * 返回: 成功返回0，失败返回-1
 */
int download_file(TransferSession *session);

/**
 * 从网络下载文件（类似wget）
 * username: 用户名
 * url: 要下载的URL
 * save_path: 保存路径
 * progress: 传输进度上下文
 * 返回: 成功返回0，失败返回-1
 */
int wget_file(const char *username, const char *url, const char *save_path, TransferContext *progress);

/**
 * 取消传输
 * session: 传输会话
 */
void cancel_transfer(TransferSession *session);

#endif
