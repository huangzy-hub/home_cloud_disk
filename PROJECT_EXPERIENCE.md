# 家庭云盘项目开发总结

## 项目概述

开发了一个基于 **epoll + 线程池** 架构的家庭云盘服务器，支持用户注册登录、文件上传下载、目录管理、网络下载等功能。

## 技术架构

### 核心技术栈
- **I/O 多路复用**: epoll (边缘触发模式)
- **并发模型**: 单主线程 + 线程池
- **网络协议**: HTTP/1.1
- **存储方式**: 本地文件系统
- **用户认证**: Session + Cookie

### 架构设计

```
┌─────────────────────────────────────────────────────────────┐
│                      主线程 (Main Thread)                    │
│  ┌───────────────────────────────────────────────────────┐ │
│  │  epoll I/O 多路复用 (Edge Triggered)                  │ │
│  │  - accept() 新连接                                    │ │
│  │  - recv() HTTP 请求                                  │ │
│  │  - send() HTTP 响应                                  │ │
│  │  - 监听 pipe 事件 (线程池任务完成通知)                │ │ │
│  └───────────────────────────────────────────────────────┘ │
└──────────────────────┬──────────────────────────────────────┘
                       │
                       │ pipe 通知
                       │
        ┌──────────────┴──────────────┐
        │                             │
        ▼                             ▼
┌──────────────────┐    ┌──────────────────────────────────┐
│   线程池         │    │       任务类型                    │
│  (Thread Pool)   │    │  ├──────────────────────────────┤ │
│  ├─────────────┤ │    │  │ TASK_LIST_FILES (列出文件)    │
│  │ Worker 1    │ │    │  │ TASK_DELETE_FILE (删除)       │
│  │ Worker 2    │ │    │  │ TASK_MOVE_FILE (移动)         │
│  │ Worker 3    │ │    │  │ TASK_MKDIR (创建目录)         │
│  │ Worker 4    │ │    │  │ TASK_VIEW_FILE (查看)         │
│  │ ...         │ │    │  │ TASK_UPLOAD_FILE (上传)       │
│  └─────────────┘ │    │  │ TASK_DOWNLOAD_FILE (下载)     │
└──────────────────┘    │  │ TASK_WGET (网络下载)          │
        │               │  └───────────────────────────────┘
        ▼               └──────────────────────────────────┘
    磁盘 I/O
```

## 功能特性

### 1. 用户认证
- 用户注册
- 用户登录
- Session 管理
- 超时自动登出

### 2. 文件管理
- 目录浏览 (list)
- 创建目录 (mkdir)
- 移动文件/目录 (move)
- 删除文件/目录 (delete)
- 查看文件内容 (view)

### 3. 文件传输
- 文件上传 (multipart/form-data)
- 文件下载 (零拷贝 sendfile)
- 网络下载 (wget)
- 多线程分块传输 (机械磁盘优化)

### 4. 安全特性
- 路径验证 (防止目录穿越攻击)
- Session 认证
- 输入验证

## 核心实现

### 1. epoll 事件循环
```c
int epoll_fd = epoll_create1(0);
struct epoll_event event;
event.events = EPOLLIN | EPOLLET;  // 边缘触发
event.data.fd = fd;
epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &event);

while (running) {
    int nfds = epoll_wait(epoll_fd, events, MAX_EVENTS, 1000);
    for (int i = 0; i < nfds; i++) {
        // 处理事件
    }
}
```

### 2. 线程池设计
- 任务队列 + 互斥锁 + 条件变量
- 工作线程从队列取任务执行
- 任务完成通过 pipe 通知主线程发送响应

### 3. 零拷贝文件传输
```c
// 使用 sendfile() 直接从文件描述符传输到 socket
off_t offset = 0;
while (offset < st.st_size) {
    ssize_t n = sendfile(client_fd, file_fd, &offset, st.st_size - offset);
    if (n <= 0) break;
}
```

### 4. 路径验证
```c
// 防止目录穿越攻击
int validate_path(const char *username, const char *path, 
                  char *full_path, size_t full_path_size) {
    // 1. 获取用户主目录绝对路径
    // 2. 解析并清理路径 (处理 .. 和 .)
    // 3. 验证路径是否在用户主目录下
    // 4. 返回完整的绝对路径
}
```

## 开发过程与问题解决

### 问题 1: HTTP 响应不发送，直到服务器关闭
**现象**: API 请求的响应一直等待，直到服务器关闭才一次性发送。

**原因**: HTTP 响应缺少 `Content-Length` 头部，浏览器不知道响应何时结束。

**解决**:
```c
// 添加 Content-Length 头部
snprintf(resp, sizeof(resp),
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: application/json\r\n"
    "Content-Length: %zu\r\n"
    "\r\n"
    "%s", body_len, body);
```

### 问题 2: 线程池任务结果不更新
**现象**: 任务的 `success` 标志一直为 0，即使任务成功完成。

**原因**: `threadpool_add_task()` 重新 malloc 了一个任务副本，线程池修改的是副本，主线程看不到更新。

**解决**: 直接使用传入的任务对象，不复制：
```c
int threadpool_add_task(ThreadPool *pool, Task *task) {
    // 直接使用 task，不 malloc 新副本
    task->next = NULL;
    // ... 加入队列
}
```

### 问题 3: 路径验证失败 (根目录和新文件)
**现象**: 
- 根目录 `/` 验证失败
- 新文件/目录的路径验证失败

**原因**:
- `realpath()` 对不存在的文件失败
- 用户主目录使用相对路径比较

**解决**:
```c
// 先获取用户主目录的绝对路径
char home_abs[MAX_PATH];
realpath(home, home_abs);

// 对于不存在的文件，单独处理
// 先检查父目录，再构造完整路径
```

### 问题 4: 上传请求路径解析错误
**现象**: 上传请求的 `path` 参数获取不到，文件总是上传到根目录。

**原因**: `parse_http_request()` 只解析 URL 到 `?` 为止，`req.path` 不包含 query string。

**解决**: 从原始请求 buffer 中提取完整路径：
```c
// 从原始请求中提取完整路径（包含query string）
char full_req_path[256] = {0};
const char* path_start = strstr(client->buffer, " ");
if (path_start) {
    path_start++;
    const char* path_end = strstr(path_start, " ");
    if (path_end) {
        strncpy(full_req_path, path_start, path_end - path_start);
    }
}

// 使用 full_req_path 检测 /api/upload 和 /api/download
```

### 问题 5: 自定义 wget 实现失败
**现象**: 跨编译后 DNS 解析失败，无法连接网络。

**原因**: 交叉编译器的 DNS 解析器配置问题。

**解决**: 改为调用系统 `wget` 命令：
```c
snprintf(cmd, sizeof(cmd), "wget -q -O '%s' '%s'", full_path, url);
system(cmd);
```

## 项目文件结构

```
Home_cloud_disk/
├── src/
│   ├── server.c        # 主服务器，epoll 事件循环
│   ├── http.c          # HTTP 协议处理
│   ├── auth.c          # 用户认证，session 管理
│   ├── file_ops.c      # 文件操作
│   ├── transfer.c      # 文件传输
│   ├── threadpool.c    # 线程池实现
│   └── common.c        # 通用工具
├── include/
│   └── *.h             # 头文件
├── www/
│   └── index.html      # 前端界面
├── storage/            # 数据存储目录
├── build/              # 编译输出
├── Makefile            # 编译配置
└── PROJECT_EXPERIENCE.md  # 本文档
```

## 编译与部署

### 本地编译
```bash
make
./build/cloud-disk [port]
```

### 交叉编译 (ARM)
```bash
make arm
# 传输到 ARM 设备运行
```

## 技术亮点

1. **epoll 边缘触发**: 高效 I/O 多路复用
2. **线程池隔离**: 主线程只处理网络，线程池处理磁盘 I/O
3. **pipe 通知机制**: 线程池任务完成后通知主线程
4. **零拷贝传输**: sendfile 加速文件下载
5. **路径安全验证**: 防止目录穿越攻击
6. **多线程文件传输**: 机械磁盘优化
7. **Session 管理**: 自动超时清理

## 总结

这个项目深入实践了 Linux 网络编程、并发编程、I/O 多路复用等核心技术，解决了实际开发中的多种技术问题，实现了一个功能完善、架构清晰的家庭云盘系统。
