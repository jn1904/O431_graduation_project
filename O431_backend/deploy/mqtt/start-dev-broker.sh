#!/usr/bin/env bash
# 启动 O431 开发用 MQTT broker（普通用户即可，端口 1884 > 1024）
#
# 用法：
#   O431_backend/deploy/mqtt/start-dev-broker.sh          # 前台跑（Ctrl-C 退出）
#   O431_backend/deploy/mqtt/start-dev-broker.sh -v       # 附上 mosquitto 调试日志
#
# 配置文件：O431_backend/deploy/mqtt/mosquitto.conf
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && cd .. && pwd)"
CONF="$ROOT/O431_backend/deploy/mqtt/mosquitto.conf"
DATA="$ROOT/.cache/mosquitto"

command -v mosquitto >/dev/null 2>&1 || {
    echo "找不到 mosquitto，请先安装：sudo apt install mosquitto" >&2
    exit 1
}

mkdir -p "$DATA"

echo "broker: 0.0.0.0:1884  (conf: $CONF)"
echo "data:   $DATA"
exec mosquitto -c "$CONF" "$@"
