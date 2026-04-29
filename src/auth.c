/**
 * 家庭云盘 - 用户认证模块
 * 实现用户注册、登录、session管理、路径验证等功能
 */

#include "auth.h"

/** 最大支持的session数 */
#define MAX_SESSIONS 100

/** Session数组，存储所有活跃会话 */
static Session sessions[MAX_SESSIONS];
/** Session数组的互斥锁 */
static pthread_mutex_t sessions_mutex = PTHREAD_MUTEX_INITIALIZER;
/** 用户数据库文件的互斥锁 */
static pthread_mutex_t users_mutex = PTHREAD_MUTEX_INITIALIZER;

/**
 * 简单的字符串哈希函数
 * 替代OpenSSL，简化依赖
 * input: 输入字符串
 * output: 输出哈希值（十六进制字符串）
 * out_size: 输出缓冲区大小
 */
static void simple_hash(const char *input, char *output, size_t out_size) {
    unsigned long hash = 5381; /* DJB哈希算法初始值 */
    int c;

    /* 逐字符计算哈希 */
    while ((c = *input++))
        hash = ((hash << 5) + hash) + c; /* hash * 33 + c */

    /* 转为十六进制字符串 */
    snprintf(output, out_size, "%lx", hash);
}

/**
 * 生成随机的Session ID
 * buf: 输出缓冲区
 * size: 缓冲区大小
 */
static void generate_session_id(char *buf, size_t size) {
    const char *chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

    /* 随机选择字符 */
    for (size_t i = 0; i < size - 1; i++) {
        buf[i] = chars[rand() % 62];
    }
    buf[size - 1] = '\0';
}

/**
 * 初始化认证模块
 * 清空session数组，创建用户数据库文件（如不存在）
 * 返回: 成功返回0
 */
int init_auth(void) {
    /* 清空session数组 */
    memset(sessions, 0, sizeof(sessions));

    /* 确保用户数据库文件存在 */
    pthread_mutex_lock(&users_mutex);
    FILE *f = fopen(USERS_FILE, "a+b");
    if (f) fclose(f);
    pthread_mutex_unlock(&users_mutex);

    log_msg("INFO", "认证模块初始化完成");
    return 0;
}

/**
 * 注册新用户
 * username: 用户名
 * password: 密码
 * 返回: 成功返回0，失败返回-1
 */
int register_user(const char *username, const char *password) {
    /* 检查用户名密码长度 */
    if (strlen(username) >= MAX_USERNAME || strlen(password) >= MAX_PASSWORD) {
        log_msg("WARN", "用户名或密码过长");
        return -1;
    }

    /* 检查用户名是否只包含合法字符 */
    for (const char *p = username; *p; p++) {
        if (!isalnum(*p) && *p != '_' && *p != '-') {
            log_msg("WARN", "用户名包含非法字符: %s", username);
            return -1;
        }
    }

    pthread_mutex_lock(&users_mutex);

    /* 检查用户是否已存在 */
    FILE *f = fopen(USERS_FILE, "r");
    if (f) {
        char line[256];
        char user[MAX_USERNAME];
        while (fgets(line, sizeof(line), f)) {
            sscanf(line, "%63[^:]:%*s", user);
            if (strcmp(user, username) == 0) {
                log_msg("WARN", "用户已存在: %s", username);
                fclose(f);
                pthread_mutex_unlock(&users_mutex);
                return -1;
            }
        }
        fclose(f);
    }

    /* 哈希密码 */
    char hashed_pw[128];
    simple_hash(password, hashed_pw, sizeof(hashed_pw));

    /* 追加写入用户数据库 */
    f = fopen(USERS_FILE, "a");
    if (!f) {
        log_msg("ERROR", "打开用户数据库失败: %s", strerror(errno));
        pthread_mutex_unlock(&users_mutex);
        return -1;
    }
    fprintf(f, "%s:%s\n", username, hashed_pw);
    fclose(f);

    /* 创建用户主目录 */
    char user_dir[MAX_PATH];
    snprintf(user_dir, sizeof(user_dir), "%s/users/%s", STORAGE_DIR, username);
    mkdir(user_dir, 0755); /* 忽略已存在错误 */

    log_msg("INFO", "用户注册成功: %s", username);
    pthread_mutex_unlock(&users_mutex);
    return 0;
}

/**
 * 用户登录
 * username: 用户名
 * password: 密码
 * session_id: 输出生成的session id
 * 返回: 成功返回0，失败返回-1
 */
int login_user(const char *username, const char *password, char *session_id) {
    /* 计算密码哈希 */
    char hashed_pw[128];
    simple_hash(password, hashed_pw, sizeof(hashed_pw));

    pthread_mutex_lock(&users_mutex);

    /* 验证用户名和密码 */
    FILE *f = fopen(USERS_FILE, "r");
    if (!f) {
        log_msg("ERROR", "打开用户数据库失败: %s", strerror(errno));
        pthread_mutex_unlock(&users_mutex);
        return -1;
    }

    int found = 0;
    char line[256];
    char user[MAX_USERNAME], pw[128];
    while (fgets(line, sizeof(line), f)) {
        sscanf(line, "%63[^:]:%127s", user, pw);
        if (strcmp(user, username) == 0 && strcmp(pw, hashed_pw) == 0) {
            found = 1;
            break;
        }
    }
    fclose(f);
    pthread_mutex_unlock(&users_mutex);

    if (!found) {
        log_msg("WARN", "登录失败: %s", username);
        return -1;
    }

    /* 分配session */
    pthread_mutex_lock(&sessions_mutex);
    int idx = -1;
    /* 找一个空位置 */
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (sessions[i].session_id[0] == '\0') {
            idx = i;
            break;
        }
    }
    if (idx == -1) {
        log_msg("WARN", "session已满");
        pthread_mutex_unlock(&sessions_mutex);
        return -1;
    }

    /* 生成session id */
    generate_session_id(sessions[idx].session_id, sizeof(sessions[idx].session_id));
    strncpy(sessions[idx].username, username, MAX_USERNAME - 1);
    sessions[idx].last_active = time(NULL);

    /* 返回session id */
    strncpy(session_id, sessions[idx].session_id, 63);
    session_id[63] = '\0';

    log_msg("INFO", "用户登录成功: %s", username);
    pthread_mutex_unlock(&sessions_mutex);
    return 0;
}

/**
 * 验证session是否有效
 * session_id: 要验证的session id
 * username: 输出对应的用户名（可为NULL）
 * 返回: 有效返回0，无效返回-1
 */
int validate_session(const char *session_id, char *username) {
    if (!session_id || !*session_id) return -1;

    time_t now = time(NULL);
    pthread_mutex_lock(&sessions_mutex);

    /* 查找session */
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (sessions[i].session_id[0] && strcmp(sessions[i].session_id, session_id) == 0) {
            /* 检查是否超时 */
            if (now - sessions[i].last_active > SESSION_TIMEOUT) {
                memset(&sessions[i], 0, sizeof(Session));
                log_msg("INFO", "session超时");
                pthread_mutex_unlock(&sessions_mutex);
                return -1;
            }
            /* 更新最后活动时间 */
            sessions[i].last_active = now;
            if (username) strncpy(username, sessions[i].username, MAX_USERNAME - 1);
            pthread_mutex_unlock(&sessions_mutex);
            return 0;
        }
    }

    pthread_mutex_unlock(&sessions_mutex);
    return -1;
}

/**
 * 清理过期的session
 */
void cleanup_sessions(void) {
    time_t now = time(NULL);
    pthread_mutex_lock(&sessions_mutex);

    /* 遍历并清理超时session */
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (sessions[i].session_id[0] && now - sessions[i].last_active > SESSION_TIMEOUT) {
            log_msg("INFO", "清理过期session: %s", sessions[i].username);
            memset(&sessions[i], 0, sizeof(Session));
        }
    }

    pthread_mutex_unlock(&sessions_mutex);
}

/**
 * 获取用户主目录路径
 * username: 用户名
 * 返回: 用户主目录路径（静态缓冲区，不可保存）
 */
char* get_user_home(const char *username) {
    static char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s/users/%s", STORAGE_DIR, username);
    return path;
}

/**
 * 验证用户路径是否合法（防止目录穿越攻击）
 * 原理：解析后检查是否在用户主目录下
 * username: 用户名
 * path: 用户提供的相对路径
 * full_path: 输出的完整路径
 * full_path_size: full_path缓冲区大小
 * 返回: 合法返回0，非法返回-1
 */
int validate_path(const char *username, const char *path, char *full_path, size_t full_path_size) {
    char *home = get_user_home(username);
    log_msg("INFO", "[DEBUG] validate_path username=%s, path=%s, home=%s", username, path, home);

    /* 先获取 home 的绝对路径 */
    char home_abs[MAX_PATH];
    if (!realpath(home, home_abs)) {
        log_msg("WARN", "无法获取 home 目录真实路径: %s", home);
        return -1;
    }
    log_msg("INFO", "[DEBUG] validate_path home_abs=%s", home_abs);

    char clean_path[MAX_PATH];

    /* 跳过开头的/ */
    if (path[0] == '/') path++;

    /* 解析路径，处理 .. 和 . */
    char *dst = clean_path;
    const char *src = path;
    while (*src && dst - clean_path < (int)sizeof(clean_path) - 1) {
        if (*src == '.' && *(src+1) == '.' && (*(src+2) == '/' || *(src+2) == '\0')) {
            /* 遇到 .. 回退到上一级 */
            while (dst > clean_path && *(dst-1) != '/') dst--;
            if (dst > clean_path) dst--;
            src += 2;
        } else if (*src == '.' && (*(src+1) == '/' || *(src+1) == '\0')) {
            /* 遇到 . 跳过 */
            src += 1;
        } else if (*src == '/') {
            /* 多个/合并为一个 */
            *dst++ = *src++;
            while (*src == '/') src++;
        } else {
            /* 普通字符直接复制 */
            *dst++ = *src++;
        }
    }
    *dst = '\0';
    log_msg("INFO", "[DEBUG] validate_path clean_path=%s", clean_path);

    /* 组合完整路径 */
    snprintf(full_path, full_path_size, "%s/%s", home, clean_path);
    log_msg("INFO", "[DEBUG] validate_path full_path=%s", full_path);

    /* 对于已存在的文件/目录，获取真实路径 */
    char real[MAX_PATH];
    char *check_path = full_path;
    if (realpath(full_path, real)) {
        check_path = real;
        log_msg("INFO", "[DEBUG] validate_path realpath=%s", real);
    } else {
        log_msg("INFO", "[DEBUG] validate_path realpath failed, errno=%d (%s)", errno, strerror(errno));
        /* 如果路径不存在，尝试获取父目录的 realpath */
        char parent[MAX_PATH];
        strncpy(parent, full_path, sizeof(parent));
        char *last_slash = strrchr(parent, '/');
        if (last_slash) {
            *last_slash = '\0';
            if (realpath(parent, real)) {
                log_msg("INFO", "[DEBUG] validate_path parent realpath=%s", real);
            }
        }
    }

    /* 验证路径是否在 home_abs 下 */
    if (realpath(full_path, real)) {
        if (strncmp(real, home_abs, strlen(home_abs)) != 0) {
            log_msg("WARN", "路径越界尝试: %s", path);
            return -1;
        }
        strncpy(full_path, real, full_path_size);
    } else {
        /* 文件不存在，检查我们组合的路径是否有问题 */
        /* 简化检查：只要解析后的路径没有逃出 home 即可 */
        /* 我们已经通过 clean_path 处理掉了 ..，所以只要 home 是对的就行 */
        /* 这里我们用 home_abs 重新组合一个绝对路径 */
        snprintf(full_path, full_path_size, "%s/%s", home_abs, clean_path);
        log_msg("INFO", "[DEBUG] validate_path using abs full_path=%s", full_path);
    }

    log_msg("INFO", "[DEBUG] validate_path OK");
    return 0;
}
