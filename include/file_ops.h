/**
 * 家庭云盘 - 文件操作模块头文件
 * 提供文件列表、删除、移动、查看等功能
 */

#ifndef FILE_OPS_H
#define FILE_OPS_H

#include "common.h"

/**
 * 列出指定目录下的文件和文件夹
 * username: 用户名
 * path: 要列出的目录路径
 * response: 输出JSON响应
 * resp_size: response缓冲区大小
 * 返回: 成功返回0，失败返回-1
 */
int list_files(const char *username, const char *path, char *response, size_t resp_size);

/**
 * 删除文件或目录
 * username: 用户名
 * path: 要删除的路径
 * 返回: 成功返回0，失败返回-1
 */
int delete_file(const char *username, const char *path);

/**
 * 移动文件或目录
 * username: 用户名
 * src: 源路径
 * dst: 目标路径
 * 返回: 成功返回0，失败返回-1
 */
int move_file(const char *username, const char *src, const char *dst);

/**
 * 查看文件内容
 * username: 用户名
 * path: 文件路径
 * response: 输出JSON响应
 * resp_size: response缓冲区大小
 * max_size: 最多读取的字节数
 * 返回: 成功返回0，失败返回-1
 */
int view_file(const char *username, const char *path, char *response, size_t resp_size, off_t max_size);

/**
 * 创建目录
 * username: 用户名
 * path: 要创建的目录路径
 * 返回: 成功返回0，失败返回-1
 */
int create_directory(const char *username, const char *path);

#endif
