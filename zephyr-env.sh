#!/usr/bin/env bash
# Zephyr/west 环境脚本：source 后可用 west，可覆盖 ZEPHYR_BASE。

# 判断脚本是被 source 还是被直接执行。
if [[ "${BASH_SOURCE[0]}" != "$0" ]]; then
    _zephyr_env_sourced=1
else
    _zephyr_env_sourced=0
fi

_script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"

# 1. 查找 Zephyr 源码目录（即 ZEPHYR_BASE）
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
_zephyr_venv="${_zephyr_topdir}/.zephyr"

# 2. 查找 west / Python 虚拟环境（优先 venv 的 python -m west，绕开旧 shebang）
_west_python=""
for _candidate in "$_zephyr_venv/bin/python3" "$_zephyr_venv/bin/python"; do
    if [[ -x "$_candidate" ]]; then
        _west_python="$_candidate"
        break
    fi
done

_west_cmd=()          # 实际要执行的命令（数组，兼容 "python -m west"）
_west_use_python=0    # 1 = 用 venv python 模块方式运行

# 显式指定 WEST 时优先。
if [[ -n "${WEST:-}" ]]; then
    if [[ -x "$WEST" ]]; then
        _west_cmd=("$WEST")
    else
        echo "警告：WEST=$WEST 不可执行，改用自动检测" >&2
    fi
fi

# 首选：<venv>/bin/python -m west（不依赖 west 脚本的 shebang）。
if [[ ${#_west_cmd[@]} -eq 0 && -n "$_west_python" ]] && \
      "$_west_python" -c "import west" >/dev/null 2>&1; then
    _west_cmd=("$_west_python" -m west)
    _west_use_python=1
fi

# 回退：直接可执行的 west 脚本（顺便验证 shebang 是否还能用）。
if [[ ${#_west_cmd[@]} -eq 0 ]]; then
    for _candidate in \
        "$_zephyr_venv/bin/west" \
        "$HOME/sources/zephyrproject/.zephyr/bin/west"; do
        if [[ -x "$_candidate" ]] && "$_candidate" --version >/dev/null 2>&1; then
            _west_cmd=("$_candidate")
            break
        fi
    done
fi

if [[ ${#_west_cmd[@]} -eq 0 ]] && command -v west >/dev/null 2>&1; then
    _west_cmd=("$(command -v west)")
fi

if [[ ${#_west_cmd[@]} -eq 0 ]]; then
    echo "错误：找不到可用的 west。请安装 west，或设置 WEST=/path/to/west" >&2
    if [[ "$_zephyr_env_sourced" -eq 1 ]]; then
        unset _script_dir _zephyr_base _zephyr_topdir _zephyr_venv _west_python \
              _west_cmd _west_use_python _candidate _zephyr_env_sourced
        return 1
    fi
    exit 1
fi

# 把 venv 的 bin 目录放到 PATH 前面（不依赖 activate 里记录的旧路径）
if [[ -n "$_west_python" ]]; then
    _venv_bin="$(dirname -- "$_west_python")"
    case ":$PATH:" in
        *":$_venv_bin:"*) ;;
        *) PATH="$_venv_bin:$PATH" ;;
    esac
fi

# 显式 WEST 指向其它环境时，也把它的目录加到 PATH。
if [[ -n "${WEST:-}" && -x "$WEST" ]]; then
    _west_dir="$(dirname -- "$WEST")"
    case ":$PATH:" in
        *":$_west_dir:"*) ;;
        *) PATH="$_west_dir:$PATH" ;;
    esac
fi

# 工作区本地 Node.js / npm（如果已安装）。
if [[ -f "$_script_dir/node-env.sh" ]]; then
    source "$_script_dir/node-env.sh"
fi

# 3. 导出 Zephyr 构建环境
export ZEPHYR_BASE="$_zephyr_base"
export PATH

# 用当前真实的 venv 路径覆盖 activate 里可能残留的旧 VIRTUAL_ENV。
if [[ -n "$_west_python" && -d "$_zephyr_venv" ]]; then
    export VIRTUAL_ENV="$_zephyr_venv"
fi

# 可选兼容补丁：hal_st module.yml 为空时用 sitecustomize 修复（详见 shared-scripts.md）
_hal_st_yaml="$_zephyr_topdir/modules/hal/st/zephyr/module.yml"
_o431_patch_dir="$_script_dir/.tools/zephyr_patch"
if [[ -f "$_o431_patch_dir/sitecustomize.py" && \
      -f "$_o431_patch_dir/hal_st_module.yml" && \
      ! -s "$_hal_st_yaml" ]]; then
    case ":${PYTHONPATH:-}:" in
        *":$_o431_patch_dir:"*) ;;
        *) export PYTHONPATH="${PYTHONPATH:+$PYTHONPATH:}$_o431_patch_dir" ;;
    esac
    export O431_FIX_HAL_ST=1
    export O431_HAL_ST_MODULE_YAML="$_hal_st_yaml"
fi
unset _o431_patch_dir _hal_st_yaml

# 4. Zephyr SDK
if [[ -z "${ZEPHYR_SDK_INSTALL_DIR:-}" ]]; then
    for _candidate in \
        "$HOME"/sources/zephyr-sdk-* \
        "$HOME"/zephyr-sdk-* \
        "$_script_dir"/../zephyr-sdk-* \
        "$_script_dir"/../sources/zephyr-sdk-*; do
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

# SDK 移动后 hosttools 的 ELF 解释器路径可能失效，只检测并提示修复命令
if [[ -n "${ZEPHYR_SDK_INSTALL_DIR:-}" ]]; then
    _sdk_dtc="$ZEPHYR_SDK_INSTALL_DIR/hosttools/sysroots/x86_64-pokysdk-linux/usr/bin/dtc"
    if [[ -x "$_sdk_dtc" ]] && ! "$_sdk_dtc" --version >/dev/null 2>&1; then
        echo "警告：$ZEPHYR_SDK_INSTALL_DIR 的 hosttools 无法运行（ELF 解释器指向旧路径）。" >&2
        if command -v readelf >/dev/null 2>&1; then
            _sdk_old_root="$(readelf -l "$_sdk_dtc" 2>/dev/null |
                sed -n 's/.*interpreter: \(.*\)\/hosttools\/.*/\1/p' | head -n1)"
        fi
        if [[ -n "${_sdk_old_root:-}" ]]; then
            echo "      修复：ln -s \"$ZEPHYR_SDK_INSTALL_DIR\" \"$_sdk_old_root\"" >&2
        else
            echo "      修复：在原安装路径建一个指向当前 SDK 的软链接。" >&2
        fi
    fi
    unset _sdk_dtc _sdk_old_root
fi

# 缓存目录不可写时，把 XDG_CACHE_HOME 重定向到工作区内
if [[ ! -d "${XDG_CACHE_HOME:-}" || ! -w "${XDG_CACHE_HOME:-}" ]]; then
    _zephyr_cache_home="$_script_dir/.cache"
    if mkdir -p "$_zephyr_cache_home" 2>/dev/null; then
        export XDG_CACHE_HOME="$_zephyr_cache_home"
    fi
fi

# 5. O431 板级 module（两个 board：skystar_stm32f407 / skystar_stm32f407vet6）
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

# 6. 直接执行时，把参数转发给 west
if [[ "$_zephyr_env_sourced" -eq 0 ]]; then
    exec "${_west_cmd[@]}" "$@"
fi

# source 且用 python -m west 时，提供 west() 函数绕开可能失效的 shebang
if [[ "$_west_use_python" -eq 1 ]]; then
    _O431_WEST_PYTHON="$_west_python"
    west() {
        "$_O431_WEST_PYTHON" -m west "$@"
    }
    export -f west 2>/dev/null || true
fi

# 清理临时变量（保留 _O431_WEST_PYTHON 供 west() 调用）
unset _script_dir _zephyr_base _zephyr_topdir _zephyr_venv _west_python \
      _west_cmd _west_use_python _venv_bin _west_dir _candidate \
      _zephyr_cache_home _repo_module_dir _new_extra_modules _old_ifs _m _f _base \
      _zephyr_env_sourced
