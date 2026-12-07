#!/usr/bin/env bash
# O431 开发环境一键启停（服务用 setsid 脱离终端，日志/PID 在 .cache/run/）
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RUN_DIR="$ROOT/.cache/run"

BROKER_SCRIPT="$ROOT/O431_backend/deploy/mqtt/start-dev-broker.sh"
BACKEND_BIN="$ROOT/O431_backend/build-sqlite/O431_backend"
BACKEND_ALT="$ROOT/O431_backend/build/O431_backend"
FRONTEND_DIR="$ROOT/O431_frontend"
FRONTEND_BIN="$FRONTEND_DIR/node_modules/.bin/vite"
YOLO_BIN="$ROOT/yolo/.yolo/bin/python"
YOLO_SCRIPT="$ROOT/yolo/detector_service.py"

BROKER_PORT=1884
BACKEND_PORT="${O431_PORT:-5555}"
FRONTEND_PORT=5173
YOLO_PORT=8765

MOSQ_BIN="${MOSQUITTO_BIN:-/tmp/mosquitto-o431}"
WITH_YOLO=0
ACTION=""

# 基础工具

usage() {
    cat <<'EOF'
O431 开发环境一键启停

用法：
  ./o431.sh start              # 启动 MQTT + 后端 + 前端
  ./o431.sh start --with-yolo  # 额外启动 YOLO 检测服务
  ./o431.sh stop               # 停止全部
  ./o431.sh restart            # 重启
  ./o431.sh status             # 查看状态
  ./o431.sh logs [服务名]      # 查看日志（broker/backend/frontend/yolo）
EOF
}

pidfile() { echo "$RUN_DIR/$1.pid"; }
logfile() { echo "$RUN_DIR/$1.log"; }

# 读取服务 PID（无文件或非数字则失败）
read_pid() {
    local f
    f="$(pidfile "$1")"
    [ -f "$f" ] || return 1
    local pid
    pid="$(cat "$f" 2>/dev/null || true)"
    [[ "$pid" =~ ^[0-9]+$ ]] || return 1
    echo "$pid"
}

# 判断服务是否仍在运行
is_running() {
    local pid
    pid="$(read_pid "$1")" || return 1
    kill -0 "$pid" 2>/dev/null
}

# 判断端口是否已被监听
port_open() {
    local port="$1"
    ss -ltnH 2>/dev/null | awk '{print $4}' | grep -qE "[:.]${port}$"
}

# 等待端口开放
wait_port() {
    local port="$1" tries="$2" i
    for ((i = 0; i < tries * 2; i++)); do
        port_open "$port" && return 0
        sleep 0.5
    done
    return 1
}

# 等服务端口就绪并打印结果
wait_ready() {
    local name="$1" port="$2"
    if wait_port "$port" 15; then
        local pid
        pid="$(read_pid "$name" || echo '?')"
        echo "  [ok] $name  pid=$pid  port=$port"
        return 0
    fi
    echo "  [失败] $name 未监听 $port，日志：$(logfile "$name")" >&2
    tail -n 20 "$(logfile "$name")" 2>/dev/null >&2 || true
    return 1
}

# 后台启动一个服务并等待其端口就绪
start_daemon() {
    local name="$1" port="$2" workdir="$3"
    shift 3

    if is_running "$name"; then
        echo "  [skip] $name 已在运行 pid=$(read_pid "$name")"
        return 0
    fi
    rm -f "$(pidfile "$name")"

    if port_open "$port"; then
        echo "  [skip] $name 端口 $port 已被占用（非本脚本启动）"
        return 0
    fi

    mkdir -p "$RUN_DIR"
    local log pf
    log="$(logfile "$name")"
    pf="$(pidfile "$name")"
    {
        echo
        echo "===== $(date '+%F %T') start $name ====="
    } >>"$log"

    # 用 setsid 脱离会话；wrapper 先写 PID 再 exec，PID 文件里是真正的服务 PID
    setsid bash -c '
        pidfile="$1"; shift
        workdir="$1"; shift
        echo $$ >"$pidfile"
        cd "$workdir" || exit 1
        exec "$@"
    ' _ "$pf" "$workdir" "$@" >>"$log" 2>&1 &

    # 等 PID 文件落地
    local i
    for ((i = 0; i < 20; i++)); do
        [ -s "$pf" ] && break
        sleep 0.1
    done
    wait_ready "$name" "$port"
}

# 停止服务（先 SIGTERM，超时再 SIGKILL）
stop_daemon() {
    local name="$1"
    local pf pid
    pf="$(pidfile "$name")"

    if [ ! -f "$pf" ]; then
        if port_open "${2:-0}" 2>/dev/null; then
            echo "  [warn] $name 端口 ${2:-?} 有监听，但没有 PID 文件，跳过"
        else
            echo "  [skip] $name 未运行"
        fi
        return 0
    fi

    pid="$(cat "$pf" 2>/dev/null || true)"
    if [[ ! "$pid" =~ ^[0-9]+$ ]] || ! kill -0 "$pid" 2>/dev/null; then
        rm -f "$pf"
        echo "  [skip] $name 未运行（清理旧 PID）"
        return 0
    fi

    echo "  [stop] $name pid=$pid"
    kill "$pid" 2>/dev/null || true
    local i
    for ((i = 0; i < 50; i++)); do
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.1
    done
    if kill -0 "$pid" 2>/dev/null; then
        echo "  [kill -9] $name pid=$pid"
        kill -9 "$pid" 2>/dev/null || true
    fi
    rm -f "$pf"
}

# 启停

# 检查依赖并准备运行环境
prepare() {
    mkdir -p "$RUN_DIR"

    if [ ! -x "$BACKEND_BIN" ]; then
        if [ -x "$BACKEND_ALT" ]; then
            echo "  [warn] 未找到 $BACKEND_BIN，退回 $BACKEND_ALT" >&2
            echo "         旧构建可能没有 SQLite，启动会 FATAL" >&2
            BACKEND_BIN="$BACKEND_ALT"
        else
            echo "错误：找不到后端二进制：$BACKEND_BIN" >&2
            echo "先编译：cmake --build O431_backend/build-sqlite -j" >&2
            exit 1
        fi
    fi

    if [ ! -x "$FRONTEND_BIN" ]; then
        echo "错误：找不到前端 vite：$FRONTEND_BIN" >&2
        echo "先安装依赖：cd O431_frontend && npm install" >&2
        exit 1
    fi

    if [ ! -x "$BROKER_SCRIPT" ]; then
        echo "错误：找不到 MQTT 启动脚本：$BROKER_SCRIPT" >&2
        exit 1
    fi

    # Ubuntu 的 mosquitto 受 AppArmor 限制，复制到 /tmp 再运行
    if [ ! -x "$MOSQ_BIN" ]; then
        echo "  [setup] 复制 mosquitto 到 $MOSQ_BIN（绕开 AppArmor）"
        cp /usr/sbin/mosquitto "$MOSQ_BIN"
        chmod 755 "$MOSQ_BIN"
    fi

    if [ "$WITH_YOLO" = "1" ]; then
        if [ ! -x "$YOLO_BIN" ] || [ ! -f "$YOLO_SCRIPT" ]; then
            echo "错误：YOLO 服务不存在：$YOLO_BIN $YOLO_SCRIPT" >&2
            exit 1
        fi
    fi
}

start_all() {
    prepare
    echo "启动 O431 开发服务："

    start_daemon broker "$BROKER_PORT" "$ROOT" \
        env MOSQUITTO_BIN="$MOSQ_BIN" "$BROKER_SCRIPT"

    start_daemon backend "$BACKEND_PORT" "$ROOT/O431_backend" \
        "$BACKEND_BIN"

    start_daemon frontend "$FRONTEND_PORT" "$FRONTEND_DIR" \
        "$FRONTEND_BIN"

    if [ "$WITH_YOLO" = "1" ]; then
        start_daemon yolo "$YOLO_PORT" "$ROOT" \
            "$YOLO_BIN" "$YOLO_SCRIPT" --device "${O431_YOLO_DEVICE:-cpu}"
    fi

    echo
    echo "前端：      http://localhost:$FRONTEND_PORT/"
    echo "后端：      http://127.0.0.1:$BACKEND_PORT/"
    echo "MQTT：      0.0.0.0:$BROKER_PORT"
    if [ "$WITH_YOLO" = "1" ]; then
        echo "YOLO：      http://127.0.0.1:$YOLO_PORT/"
    fi
    echo "日志：      $RUN_DIR/"
}

stop_all() {
    echo "停止 O431 开发服务："
    stop_daemon frontend "$FRONTEND_PORT"
    stop_daemon yolo "$YOLO_PORT"
    stop_daemon backend "$BACKEND_PORT"
    stop_daemon broker "$BROKER_PORT"
    echo "完成。"
}

# 打印单个服务状态
status_one() {
    local name="$1" port="$2" pid state listen
    pid="$(read_pid "$name" 2>/dev/null || true)"
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
        state="运行中"
    else
        state="未运行"
    fi
    if port_open "$port"; then
        listen="监听"
    else
        listen="-"
    fi
    printf '  %-9s %-4s pid=%-7s port=%-5s %s\n' \
        "$name" "$state" "${pid:--}" "$port" "$listen"
}

status_all() {
    echo "O431 服务状态："
    status_one broker "$BROKER_PORT"
    status_one backend "$BACKEND_PORT"
    status_one frontend "$FRONTEND_PORT"
    if is_running yolo; then
        status_one yolo "$YOLO_PORT"
    fi
    echo
    echo "日志目录：$RUN_DIR/"
}

# 输出服务日志
show_logs() {
    local name="${1:-}"
    if [ -n "$name" ]; then
        local f
        f="$(logfile "$name")"
        [ -f "$f" ] || { echo "没有日志：$f" >&2; exit 1; }
        tail -n 100 "$f"
        return
    fi
    local f
    for f in "$RUN_DIR"/broker.log "$RUN_DIR"/backend.log \
             "$RUN_DIR"/frontend.log "$RUN_DIR"/yolo.log; do
        [ -f "$f" ] || continue
        echo "===== $f ====="
        tail -n 20 "$f"
        echo
    done
}

# 参数解析

for arg in "$@"; do
    case "$arg" in
        start|stop|restart|status|logs)
            ACTION="$arg"
            ;;
        --with-yolo)
            WITH_YOLO=1
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            # logs 的服务名参数
            if [ "$ACTION" = "logs" ]; then
                LOG_NAME="$arg"
            else
                echo "未知参数：$arg" >&2
                usage >&2
                exit 2
            fi
            ;;
    esac
done

case "$ACTION" in
    start)
        start_all
        ;;
    stop)
        stop_all
        ;;
    restart)
        stop_all
        echo
        start_all
        ;;
    status)
        status_all
        ;;
    logs)
        show_logs "${LOG_NAME:-}"
        ;;
    *)
        usage
        exit 2
        ;;
esac
