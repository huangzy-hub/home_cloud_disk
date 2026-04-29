/**
 * 家庭云盘 - 公共函数模块
 * 提供初始化、日志、文件读取等通用功能
 */

#include "common.h"

/** 日志输出的互斥锁，防止多线程输出混乱 */
static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;

/**
 * 初始化服务器
 * 主要设置随机种子
 * 返回: 成功返回0
 */
int init_server(void) {
    /* 用当前时间作为随机种子，用于生成session id */
    srand(time(NULL));
    log_msg("INFO", "服务器初始化完成");
    return 0;
}

/**
 * 初始化存储目录
 * 创建data目录、users目录、users.db文件（如不存在）
 * 返回: 成功返回0，失败返回-1
 */
int init_storage(void) {
    struct stat st = {0};

    /* 检查并创建主存储目录 */
    if (stat(STORAGE_DIR, &st) == -1) {
        if (mkdir(STORAGE_DIR, 0755) == -1) {
            log_msg("ERROR", "创建存储目录失败: %s", strerror(errno));
            return -1;
        }
        log_msg("INFO", "创建存储目录: %s", STORAGE_DIR);
    }

    /* 检查并创建用户文件存储目录 */
    char users_dir[MAX_PATH];
    snprintf(users_dir, sizeof(users_dir), "%s/users", STORAGE_DIR);
    if (stat(users_dir, &st) == -1) {
        if (mkdir(users_dir, 0755) == -1) {
            log_msg("ERROR", "创建用户目录失败: %s", strerror(errno));
            return -1;
        }
    }

    return 0;
}

/**
 * 读取文件内容到内存
 * path: 文件路径
 * len: 输出文件大小
 * 返回: 成功返回文件内容指针（需free），失败返回NULL
 */
char* read_file(const char *path, size_t *len) {
    /* 以二进制只读方式打开文件 */
    FILE *f = fopen(path, "rb");
    if (!f) {
        log_msg("ERROR", "打开文件失败 %s: %s", path, strerror(errno));
        return NULL;
    }

    /* 获取文件大小 */
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    /* 分配内存 */
    char *buf = malloc(size + 1);
    if (!buf) {
        log_msg("ERROR", "内存分配失败");
        fclose(f);
        return NULL;
    }

    /* 读取文件内容 */
    if (fread(buf, 1, size, f) != (size_t)size) {
        log_msg("ERROR", "读取文件失败: %s", strerror(errno));
        free(buf);
        fclose(f);
        return NULL;
    }

    /* 末尾加0，方便作为字符串使用 */
    buf[size] = '\0';
    if (len) *len = size;
    fclose(f);
    return buf;
}

/**
 * 输出日志信息
 * 带时间戳和日志级别，线程安全
 * level: 日志级别（INFO/WARN/ERROR）
 * fmt: 格式化字符串
 */
void log_msg(const char *level, const char *fmt, ...) {
    /* 加锁，防止多线程日志交错 */
    pthread_mutex_lock(&log_mutex);

    /* 获取当前时间并格式化 */
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);

    char time_buf[64];
    strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", tm);

    /* 输出日志头部 */
    fprintf(stderr, "[%s] [%s] ", time_buf, level);

    /* 输出日志内容 */
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);

    /* 换行 */
    fprintf(stderr, "\n");

    /* 解锁 */
    pthread_mutex_unlock(&log_mutex);
}
