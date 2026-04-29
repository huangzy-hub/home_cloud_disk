
# 家庭云盘

一个轻量级的个人云存储服务器，支持在ARM开发板上运行。

## 功能特性

- 用户注册/登录，每个用户有独立的存储空间
- 文件上传/下载
- 删除/移动文件
- 在线查看文本文件
- 从互联网下载文件（wget功能）
- 多用户并发访问（epoll）
- 多线程文件传输加速
- Web管理界面

## 编译

### 本地编译
```bash
make
```

### ARM交叉编译
```bash
make arm
```
需要在`/opt/`下有ARM交叉编译器。

### ARM64交叉编译
```bash
make arm64
```

## 运行

```bash
# 本地运行
./cloud-disk

# 指定端口
./cloud-disk 8080
```

然后在浏览器访问：`http://localhost:8080`

## 部署到ARM板

```bash
# 生成发布包
make dist-arm

# 将cloud-disk-arm-dist.tar.gz传到ARM板
# 解压后运行
tar -xzf cloud-disk-arm-dist.tar.gz
cd cloud-disk-arm-dist
./cloud-disk-arm
```

## 目录结构

```
cloud-disk/
├── include/      # 头文件
├── src/          # 源代码
├── www/          # 前端页面
├── data/         # 数据存储目录（自动创建）
│   ├── users.db  # 用户数据库
│   └── users/    # 用户文件目录
└── Makefile
```

## 技术栈

- 后端：C语言 + epoll + pthread
- 加密：OpenSSL (SHA256)
- 前端：HTML + CSS + JavaScript

## 许可证

MIT License
