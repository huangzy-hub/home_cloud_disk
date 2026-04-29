
#!/bin/bash

# 家庭云盘启动脚本

cd "$(dirname "$0")"

# 默认端口
PORT=8080

if [ $# -gt 0 ]; then
    PORT=$1
fi

echo "========================================"
echo "       家庭云盘服务器"
echo "========================================"
echo "端口: $PORT"
echo "访问: http://localhost:$PORT"
echo "按 Ctrl+C 停止服务器"
echo "========================================"

if [ ! -f "cloud-disk" ] &amp;&amp; ! -f "cloud-disk-arm" ]; then
    echo "未找到可执行文件，正在编译..."
    make
fi

if [ -f "cloud-disk-arm" ]; then
    exec ./cloud-disk-arm "$PORT"
elif [ -f "cloud-disk" ]; then
    exec ./cloud-disk "$PORT"
else
    echo "错误: 未找到可执行文件"
    exit 1
fi
