/**
 * 家庭云盘 - 用户认证模块头文件
 * 提供用户注册、登录、session管理等功能
 */

#ifndef AUTH_H
#define AUTH_H

#include "common.h"

/**
 * 初始化认证模块
 * 返回: 成功返回0
 */
int init_auth(void);

/**
 * 注册新用户
 * username: 用户名
 * password: 密码
 * 返回: 成功返回0，失败返回-1
 */
int register_user(const char *username, const char *password);

/**
 * 用户登录
 * username: 用户名
 * password: 密码
 * session_id: 输出生成的session id
 * 返回: 成功返回0，失败返回-1
 */
int login_user(const char *username, const char *password, char *session_id);

/**
 * 验证session是否有效
 * session_id: 要验证的session id
 * username: 输出对应的用户名
 * 返回: 有效返回0，无效返回-1
 */
int validate_session(const char *session_id, char *username);

/**
 * 清理过期的session
 */
void cleanup_sessions(void);

/**
 * 获取用户主目录路径
 * username: 用户名
 * 返回: 用户主目录路径
 */
char* get_user_home(const char *username);

/**
 * 验证用户路径是否合法（防止目录穿越攻击）
 * username: 用户名
 * path: 用户提供的相对路径
 * full_path: 输出的完整路径
 * full_path_size: full_path缓冲区大小
 * 返回: 合法返回0，非法返回-1
 */
int validate_path(const char *username, const char *path, char *full_path, size_t full_path_size);

#endif
