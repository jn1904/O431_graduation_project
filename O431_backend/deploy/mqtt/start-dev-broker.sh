#!/usr/bin/env bash
# 启动 O431 开发用 MQTT broker（端口 1884）；用法：start-dev-broker.sh [-v] 附调试日志
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && cd .. && pwd)"
CONF="$ROOT/O431_backend/deploy/mqtt/mosquitto.conf"
DATA="$ROOT/.cache/mosquitto"
MOSQUITTO_BIN="${MOSQUITTO_BIN:-mosquitto}"

command -v "$MOSQUITTO_BIN" >/dev/null 2>&1 || {
    echo "找不到 mosquitto（或 MOSQUITTO_BIN=$MOSQUITTO_BIN 不可执行），请先安装：sudo apt install mosquitto" >&2
    exit 1
}

mkdir -p "$DATA"

echo "broker: 0.0.0.0:1884  (conf: $CONF)"
echo "data:   $DATA"
echo "bin:    $MOSQUITTO_BIN"
exec "$MOSQUITTO_BIN" -c "$CONF" "$@"
