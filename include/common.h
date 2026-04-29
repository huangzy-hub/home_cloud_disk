/**
 * 家庭云盘 - 公共头文件
 * 定义了项目使用的公共数据结构和函数声明
 */

#ifndef COMMON_H
#define COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/epoll.h>
#include <sys/stat.h>
#include <sys/sendfile.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <time.h>
#include <signal.h>
#include <semaphore.h>
#include <ctype.h>
#include <stdarg.h>

/** 服务器默认监听端口 */
#define PORT 8080
/** epoll最大事件数 */
#define MAX_EVENTS 64
/** 缓冲区大小 */
#define BUFFER_SIZE 8192
/** 路径最大长度 */
#define MAX_PATH 4096
/** 用户名最大长度 */
#define MAX_USERNAME 64
/** 密码最大长度 */
#define MAX_PASSWORD 64
/** Session超时时间（秒） */
#define SESSION_TIMEOUT 3600

/** 数据存储目录 */
#define STORAGE_DIR "./data"
/** 用户数据库文件 */
#define USERS_FILE STORAGE_DIR "/users.db"

/** HTTP 200 响应头 */
#define RESP_200 "HTTP/1.1 200 OK\r\n"
/** HTTP 400 响应头 */
#define RESP_400 "HTTP/1.1 400 Bad Request\r\n"
/** HTTP 401 响应头 */
#define RESP_401 "HTTP/1.1 401 Unauthorized\r\n"
/** HTTP 403 响应头 */
#define RESP_403 "HTTP/1.1 403 Forbidden\r\n"
/** HTTP 404 响应头 */
#define RESP_404 "HTTP/1.1 404 Not Found\r\n"
/** HTTP 500 响应头 */
#define RESP_500 "HTTP/1.1 500 Internal Server Error\r\n"

/**
 * 命令类型枚举
 */
typedef enum {
    CMD_LOGIN,    /* 登录 */
    CMD_REGISTER, /* 注册 */
    CMD_LIST,     /* 列表 */
    CMD_UPLOAD,   /* 上传 */
    CMD_DOWNLOAD, /* 下载 */
    CMD_DELETE,   /* 删除 */
    CMD_MOVE,     /* 移动 */
    CMD_VIEW,     /* 查看 */
    CMD_WGET,     /* 网络下载 */
    CMD_CANCEL,   /* 取消 */
    CMD_UNKNOWN   /* 未知命令 */
} CommandType;

/**
 * 用户信息结构体
 */
typedef struct {
    char username[MAX_USERNAME]; /* 用户名 */
    char password[MAX_PASSWORD]; /* 密码 */
    char home_dir[MAX_PATH];     /* 用户主目录 */
} User;

/**
 * 会话信息结构体
 */
typedef struct {
    char session_id[64];   /* Session ID */
    char username[MAX_USERNAME]; /* 用户名 */
    time_t last_active;    /* 最后活动时间 */
} Session;

/**
 * 客户端上下文结构体
 */
typedef struct {
    int client_fd;            /* 客户端socket文件描述符 */
    char username[MAX_USERNAME]; /* 当前登录用户名 */
    int is_busy;              /* 是否忙碌 */
    pthread_mutex_t mutex;    /* 互斥锁 */
    int cancel_flag;          /* 取消标志 */
} ClientContext;

/**
 * 传输上下文结构体
 * 用于多线程传输时的进度跟踪
 */
typedef struct {
    ClientContext *ctx;       /* 客户端上下文指针 */
    char filepath[MAX_PATH];  /* 文件路径 */
    long long total_size;     /* 总大小 */
    long long processed;      /* 已处理大小 */
    pthread_mutex_t progress_mutex; /* 进度互斥锁 */
} TransferContext;

/**
 * 文件分块传输任务结构体
 */
typedef struct {
    int part_id;            /* 分块ID */
    int src_fd;             /* 源文件描述符 */
    int dst_fd;             /* 目标文件描述符 */
    off_t start;            /* 起始位置 */
    off_t length;           /* 长度 */
    TransferContext *transfer; /* 传输上下文 */
} PartTask;

/**
 * 初始化服务器
 * 返回: 成功返回0，失败返回-1
 */
int init_server(void);

/**
 * 初始化存储目录
 * 返回: 成功返回0，失败返回-1
 */
int init_storage(void);

/**
 * 读取文件内容到内存
 * path: 文件路径
 * len: 输出文件大小
 * 返回: 成功返回文件内容指针（需free），失败返回NULL
 */
char* read_file(const char *path, size_t *len);

/**
 * 输出日志信息
 * level: 日志级别
 * fmt: 格式化字符串
 */
void log_msg(const char *level, const char *fmt, ...);

#endif
