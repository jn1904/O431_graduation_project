#!/usr/bin/env bash
# 当前工作区的 Zephyr / west 环境脚本。
#
# 用法：
#   source ./zephyr-env.sh          # 之后可直接执行 west ...
#   ./zephyr-env.sh --version       # 也可以直接运行
#
# 如果 Zephyr 工作区不在默认位置，可以覆盖 ZEPHYR_BASE：
#   ZEPHYR_BASE=/path/to/zephyr source ./zephyr-env.sh

# 判断脚本是被 source 还是被直接执行。
if [[ "${BASH_SOURCE[0]}" != "$0" ]]; then
    _zephyr_env_sourced=1
else
    _zephyr_env_sourced=0
fi

_script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"

# ---------------------------------------------------------------------------
# 1. 查找 Zephyr 源码目录（即 ZEPHYR_BASE）
# ---------------------------------------------------------------------------
_zephyr_base="${ZEPHYR_BASE:-}"
if [[ -z "$_zephyr_base" || ! -d "$_zephyr_base" ]]; then
    for _candidate in \
        "$HOME/sources/zephyrproject/zephyr" \
        "$HOME/sources/zephyr/zephyr" \
        "$_script_dir/../zephyr"; do
        if [[ -d "$_candidate" ]]; then
            _zephyr_base="$_candidate"
            break
        fi
    done
fi

if [[ -z "$_zephyr_base" || ! -d "$_zephyr_base" ]]; then
    echo "错误：找不到 Zephyr 源码目录，请设置 ZEPHYR_BASE=/path/to/zephyr" >&2
    if [[ "$_zephyr_env_sourced" -eq 1 ]]; then
        unset _script_dir _zephyr_base _candidate _zephyr_env_sourced
        return 1
    fi
    exit 1
fi
_zephyr_base="$(cd -- "$_zephyr_base" >/dev/null 2>&1 && pwd)"
_zephyr_topdir="$(dirname -- "$_zephyr_base")"

# ---------------------------------------------------------------------------
# 2. 查找 west 可执行文件
# ---------------------------------------------------------------------------
_west_bin="${WEST:-}"
if [[ -n "$_west_bin" && ! -x "$_west_bin" ]]; then
    _west_bin=""
fi

if [[ -z "$_west_bin" ]]; then
    for _candidate in \
        "$_zephyr_topdir/.zephyr/bin/west" \
        "$HOME/sources/zephyrproject/.zephyr/bin/west"; do
        if [[ -x "$_candidate" ]]; then
            _west_bin="$_candidate"
            break
        fi
    done
fi

if [[ -z "$_west_bin" ]] && command -v west >/dev/null 2>&1; then
    _west_bin="$(command -v west)"
fi

if [[ -z "$_west_bin" ]]; then
    echo "错误：找不到 west。请先安装 west，或设置 WEST=/path/to/west" >&2
    if [[ "$_zephyr_env_sourced" -eq 1 ]]; then
        unset _script_dir _zephyr_base _zephyr_topdir _west_bin _candidate _zephyr_env_sourced
        return 1
    fi
    exit 1
fi

# 把 west 所在虚拟环境的 bin 目录放到 PATH 前面，
# 这样 west 子命令也能使用对应的 Python/工具。
_west_dir="$(dirname -- "$_west_bin")"
case ":$PATH:" in
    *":$_west_dir:"*) ;;
    *) PATH="$_west_dir:$PATH" ;;
esac

# 工作区本地 Node.js / npm（如果已安装）。
if [[ -f "$_script_dir/node-env.sh" ]]; then
    source "$_script_dir/node-env.sh"
fi

# ---------------------------------------------------------------------------
# 3. 导出 Zephyr 构建环境
# ---------------------------------------------------------------------------
export ZEPHYR_BASE="$_zephyr_base"
export PATH

# ---------------------------------------------------------------------------
# 只读安装的兼容补丁
#
# 本机的 / 与 /home/o431/zephyrproject 是只读挂载，而
# modules/hal/st/zephyr/module.yml 是空的（0 字节），会让 west boards /
# 全新 west build 报 "Malformed module YAML file" 并退出。
# 工作区里的 .tools/zephyr_patch/ 保存了该文件的正确内容，并通过一个
# sitecustomize shim 在读取该路径时透明替换，详见其中注释。
# 如果以后上游文件被修好，这个 shim 也只是返回同样内容，无副作用。
# ---------------------------------------------------------------------------
_o431_patch_dir="$_script_dir/.tools/zephyr_patch"
if [[ -f "$_o431_patch_dir/sitecustomize.py" && -f "$_o431_patch_dir/hal_st_module.yml" ]]; then
    case ":${PYTHONPATH:-}:" in
        *":$_o431_patch_dir:"*) ;;
        *) export PYTHONPATH="${PYTHONPATH:+$PYTHONPATH:}$_o431_patch_dir" ;;
    esac
    export O431_FIX_HAL_ST=1
fi
unset _o431_patch_dir

if [[ -z "${ZEPHYR_SDK_INSTALL_DIR:-}" ]]; then
    for _candidate in "$HOME"/zephyr-sdk-*; do
        if [[ -x "$_candidate/setup.sh" || -d "$_candidate/gnu" ]]; then
            ZEPHYR_SDK_INSTALL_DIR="$(cd -- "$_candidate" >/dev/null 2>&1 && pwd)"
            export ZEPHYR_SDK_INSTALL_DIR
            break
        fi
    done
fi

if [[ -n "${ZEPHYR_SDK_INSTALL_DIR:-}" && -z "${ZEPHYR_TOOLCHAIN_VARIANT:-}" ]]; then
    export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
fi

# 本机 / 文件系统是只读的，而 Zephyr 默认可能把编译缓存写到
# $HOME/.cache/zephyr 或 $ZEPHYR_BASE/.cache，导致 west build 失败。
# 如果当前缓存目录不可写，就把缓存重定向到工作区内。
if [[ ! -d "${XDG_CACHE_HOME:-}" || ! -w "${XDG_CACHE_HOME:-}" ]]; then
    _zephyr_cache_home="$_script_dir/.cache"
    if mkdir -p "$_zephyr_cache_home" 2>/dev/null; then
        export XDG_CACHE_HOME="$_zephyr_cache_home"
    fi
fi

# O431_zephyr_skystar_stm32f407 现在是一个标准 Zephyr module，
# 同时在 boards/ 下包含两个 board：
#   - skystar_stm32f407      : 天空星核心板 + 筑基学习板底座
#   - skystar_stm32f407vet6  : 只有核心板
_repo_module_dir="$_script_dir/O431_zephyr_skystar_stm32f407"

if [[ -f "$_repo_module_dir/zephyr/module.yml" && \
      -f "$_repo_module_dir/boards/skystar_stm32f407/board.yml" && \
      -f "$_repo_module_dir/boards/skystar_stm32f407vet6/board.yml" ]]; then
    # 兼容旧环境：从 ZEPHYR_EXTRA_MODULES 中移除旧的自动生成路径。
    _new_extra_modules=""
    if [[ -n "${ZEPHYR_EXTRA_MODULES:-}" ]]; then
        _old_ifs="$IFS"
        IFS=';'
        for _m in $ZEPHYR_EXTRA_MODULES; do
            [[ -z "$_m" ]] && continue
            case "$_m" in
                "$_script_dir/.o431_module"|"$_script_dir/skystar_stm32f407vet6")
                    continue
                    ;;
            esac
            _new_extra_modules="${_new_extra_modules:+$_new_extra_modules;}$_m"
        done
        IFS="$_old_ifs"
    fi

    case ";$_new_extra_modules;" in
        *";$_repo_module_dir;"*) ;;
        *) _new_extra_modules="${_new_extra_modules:+$_new_extra_modules;}$_repo_module_dir" ;;
    esac
    export ZEPHYR_EXTRA_MODULES="$_new_extra_modules"
fi

# ---------------------------------------------------------------------------
# 4. 直接执行时，把参数转发给 west
# ---------------------------------------------------------------------------
if [[ "$_zephyr_env_sourced" -eq 0 ]]; then
    exec "$_west_bin" "$@"
fi

# source 时清理临时变量，避免污染当前 shell。
unset _script_dir _zephyr_base _zephyr_topdir _west_bin _west_dir _candidate _zephyr_cache_home _repo_module_dir _new_extra_modules _old_ifs _m _f _base _zephyr_env_sourced


# ---------------------------------------------------------------------------
# 5. source zephyr的虚拟环境
# ---------------------------------------------------------------------------

source ~/sources/zephyrproject/.zephyr/bin/activate
