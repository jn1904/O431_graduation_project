#!/usr/bin/env bash
# ESP-IDF 环境脚本（与 zephyr-env.sh 对应）。
#
# 用法：
#   source ./espidf-env.sh      # 之后可直接执行 idf.py ...
#
# 如果 ESP-IDF 不在默认位置，可以覆盖 IDF_PATH：
#   IDF_PATH=/path/to/esp-idf source ./espidf-env.sh

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
    echo "请用 source 运行：source $0" >&2
    exit 1
fi

_script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"

# 1) 找 ESP-IDF 源码目录
_idf_path="${IDF_PATH:-}"
if [[ -z "$_idf_path" || ! -f "$_idf_path/export.sh" ]]; then
    _idf_path=""
    for _candidate in \
        "$HOME"/.espressif/v*/esp-idf \
        "$HOME/esp/esp-idf" \
        "$HOME/esp-idf" \
        /opt/esp-idf; do
        if [[ -f "$_candidate/export.sh" ]]; then
            _idf_path="$_candidate"
        fi
    done
fi

if [[ -z "$_idf_path" ]]; then
    echo "错误：找不到 ESP-IDF，请设置 IDF_PATH=/path/to/esp-idf" >&2
    unset _script_dir _idf_path _candidate
    return 1
fi

export IDF_PATH="$_idf_path"

# 2) 工具链默认装在 ~/.espressif（可用 IDF_TOOLS_PATH 覆盖）
if [[ -z "${IDF_TOOLS_PATH:-}" && -d "$HOME/.espressif" ]]; then
    export IDF_TOOLS_PATH="$HOME/.espressif"
fi

# 3) export.sh 会激活 python 虚拟环境、把 idf.py / 交叉工具链放进 PATH
# shellcheck disable=SC1091
source "$IDF_PATH/export.sh" > /dev/null

echo "ESP-IDF: $IDF_PATH"
echo "idf.py:  $(command -v idf.py)"

unset _script_dir _idf_path _candidate
