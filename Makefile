# 家庭云盘 Makefile
# epoll主线程 + 线程池架构

# 编译器设置
CC = gcc
CFLAGS = -Wall -Wextra -O2 -I./include
LDFLAGS = -lpthread

# ARM交叉编译器（根据实际情况修改）
ARM_CC = /opt/gcc-linaro-7.2.1-2017.11-x86_64_arm-linux-gnueabi/bin/arm-linux-gnueabi-gcc

# 源文件和目标文件
# 新增 threadpool.c
SRCS = src/server.c src/common.c src/auth.c src/http.c src/file_ops.c src/transfer.c src/threadpool.c
OBJS = $(SRCS:src/%.c=build/%.o)
TARGET = build/cloud-disk

# 默认目标：本地编译
all: $(TARGET)

# 链接生成可执行文件
$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)
	@echo "编译完成: $@"

# 编译源文件到build目录
build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -c -o $@ $<

# 创建build目录
build:
	mkdir -p build

# 清理编译产物
clean:
	rm -rf build
	@echo "清理完成"

# ARM交叉编译
arm: CC = $(ARM_CC)
arm: TARGET = build/cloud-disk-arm
arm: $(TARGET)

# 运行服务器
run: $(TARGET)
	./$(TARGET) 8080

.PHONY: all clean arm run
