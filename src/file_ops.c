/**
 * 家庭云盘 - 文件操作模块
 * 实现文件列表、删除、移动、查看等功能
 */

#include "file_ops.h"
#include "auth.h"

/**
 * 列出指定目录下的文件和文件夹
 * 返回JSON格式的响应
 * username: 用户名
 * path: 要列出的目录路径
 * response: 输出JSON响应
 * resp_size: response缓冲区大小
 * 返回: 成功返回0，失败返回-1
 */
int list_files(const char *username, const char *path, char *response, size_t resp_size) {
    char full_path[MAX_PATH];

    /* 验证路径合法性 */
    if (validate_path(username, path, full_path, sizeof(full_path)) != 0) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"无效路径\"}");
        return -1;
    }

    /* 检查路径是否存在 */
    struct stat st;
    if (stat(full_path, &st) == -1) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"路径不存在\"}");
        return -1;
    }

    /* 检查是否为目录 */
    if (!S_ISDIR(st.st_mode)) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"不是目录\"}");
        return -1;
    }

    /* 打开目录 */
    DIR *dir = opendir(full_path);
    if (!dir) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"打开目录失败\"}");
        return -1;
    }

    /* 开始构造JSON响应 */
    size_t pos = snprintf(response, resp_size, "{\"success\":true,\"files\":[");
    struct dirent *entry;
    int first = 1;

    /* 遍历目录条目 */
    while ((entry = readdir(dir)) != NULL && pos < resp_size - 256) {
        /* 跳过 . 和 .. */
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;

        /* 获取文件状态 */
        char entry_path[MAX_PATH];
        snprintf(entry_path, sizeof(entry_path), "%s/%s", full_path, entry->d_name);
        stat(entry_path, &st);

        /* 逗号分隔 */
        if (!first) pos += snprintf(response + pos, resp_size - pos, ",");
        first = 0;

        /* 判断类型 */
        const char *type = S_ISDIR(st.st_mode) ? "dir" : "file";

        /* 添加到JSON数组 */
        pos += snprintf(response + pos, resp_size - pos,
            "{\"name\":\"%s\",\"type\":\"%s\",\"size\":%lld,\"mtime\":%ld}",
            entry->d_name, type, (long long)st.st_size, st.st_mtime);
    }

    /* 结束JSON */
    snprintf(response + pos, resp_size - pos, "]}");
    closedir(dir);

    log_msg("INFO", "列出目录: %s", full_path);
    return 0;
}

/**
 * 删除文件或目录（递归删除目录）
 * username: 用户名
 * path: 要删除的路径
 * 返回: 成功返回0，失败返回-1
 */
int delete_file(const char *username, const char *path) {
    char full_path[MAX_PATH];

    /* 验证路径 */
    if (validate_path(username, path, full_path, sizeof(full_path)) != 0) {
        return -1;
    }

    /* 获取文件状态 */
    struct stat st;
    if (stat(full_path, &st) == -1) return -1;

    if (S_ISDIR(st.st_mode)) {
        /* 递归删除目录内容 */
        DIR *dir = opendir(full_path);
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
                char subpath[MAX_PATH];
                snprintf(subpath, sizeof(subpath), "%s/%s", path, entry->d_name);
                delete_file(username, subpath); /* 递归 */
            }
            closedir(dir);
        }
        /* 删除空目录 */
        if (rmdir(full_path) == -1) {
            log_msg("ERROR", "删除目录失败: %s", strerror(errno));
            return -1;
        }
    } else {
        /* 删除文件 */
        if (unlink(full_path) == -1) {
            log_msg("ERROR", "删除文件失败: %s", strerror(errno));
            return -1;
        }
    }

    log_msg("INFO", "删除: %s", full_path);
    return 0;
}

/**
 * 移动文件或目录
 * username: 用户名
 * src: 源路径
 * dst: 目标路径
 * 返回: 成功返回0，失败返回-1
 */
int move_file(const char *username, const char *src, const char *dst) {
    char src_path[MAX_PATH], dst_path[MAX_PATH];

    /* 验证源路径和目标路径 */
    if (validate_path(username, src, src_path, sizeof(src_path)) != 0 ||
        validate_path(username, dst, dst_path, sizeof(dst_path)) != 0) {
        return -1;
    }

    /* 确保目标目录存在 */
    char dst_dir[MAX_PATH];
    strncpy(dst_dir, dst_path, sizeof(dst_dir));
    char *p = strrchr(dst_dir, '/');
    if (p) {
        *p = '\0';
        mkdir(dst_dir, 0755); /* 忽略已存在错误 */
    }

    /* 执行重命名（移动） */
    if (rename(src_path, dst_path) == -1) {
        log_msg("ERROR", "移动失败: %s", strerror(errno));
        return -1;
    }

    log_msg("INFO", "移动: %s -> %s", src_path, dst_path);
    return 0;
}

/**
 * 查看文本文件内容
 * 返回JSON格式，内容会进行转义
 * username: 用户名
 * path: 文件路径
 * response: 输出JSON响应
 * resp_size: response缓冲区大小
 * max_size: 最多读取的字节数
 * 返回: 成功返回0，失败返回-1
 */
int view_file(const char *username, const char *path, char *response, size_t resp_size, off_t max_size) {
    char full_path[MAX_PATH];

    /* 验证路径 */
    if (validate_path(username, path, full_path, sizeof(full_path)) != 0) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"无效路径\"}");
        return -1;
    }

    /* 检查文件状态 */
    struct stat st;
    if (stat(full_path, &st) == -1) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"文件不存在\"}");
        return -1;
    }

    /* 检查是否为普通文件 */
    if (!S_ISREG(st.st_mode)) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"不是普通文件\"}");
        return -1;
    }

    /* 打开文件 */
    FILE *f = fopen(full_path, "r");
    if (!f) {
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"打开文件失败\"}");
        return -1;
    }

    /* 读取文件内容，最多max_size字节 */
    size_t content_size = (st.st_size < max_size) ? st.st_size : max_size;
    char *content = malloc(content_size + 1);
    if (!content) {
        fclose(f);
        snprintf(response, resp_size, "{\"success\":false,\"message\":\"内存不足\"}");
        return -1;
    }

    fread(content, 1, content_size, f);
    content[content_size] = '\0';
    fclose(f);

    /* 构造JSON响应，转义特殊字符 */
    size_t pos = 0;
    pos += snprintf(response + pos, resp_size - pos, "{\"success\":true,\"content\":\"");

    for (size_t i = 0; i < content_size && pos < resp_size - 10; i++) {
        unsigned char c = content[i];
        if (c == '\\') { response[pos++] = '\\'; response[pos++] = '\\'; }
        else if (c == '"') { response[pos++] = '\\'; response[pos++] = '"'; }
        else if (c == '\n') { response[pos++] = '\\'; response[pos++] = 'n'; }
        else if (c == '\r') { response[pos++] = '\\'; response[pos++] = 'r'; }
        else if (c == '\t') { response[pos++] = '\\'; response[pos++] = 't'; }
        else if (c >= 32 && c < 127) response[pos++] = c;
        else {
            /* 其他字符转义为Unicode */
            if (pos + 6 < resp_size) {
                pos += snprintf(response + pos, 6, "\\u%04x", (unsigned int)c);
            }
        }
    }

    snprintf(response + pos, resp_size - pos, "\"}");
    free(content);

    log_msg("INFO", "查看文件: %s", full_path);
    return 0;
}

/**
 * 创建目录
 * username: 用户名
 * path: 要创建的目录路径
 * 返回: 成功返回0，失败返回-1
 */
int create_directory(const char *username, const char *path) {
    char full_path[MAX_PATH];

    /* 验证路径 */
    if (validate_path(username, path, full_path, sizeof(full_path)) != 0) return -1;

    /* 创建目录 */
    if (mkdir(full_path, 0755) == -1 && errno != EEXIST) {
        log_msg("ERROR", "创建目录失败: %s", strerror(errno));
        return -1;
    }

    log_msg("INFO", "创建目录: %s", full_path);
    return 0;
}
