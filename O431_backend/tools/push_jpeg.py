#!/usr/bin/env python3
"""把一张 JPEG 当作 ESP32-CAM 帧，通过 WebSocket 推到后端相机接口。"""

from __future__ import annotations

import argparse
import io
import os
import sys
import time
from urllib.parse import quote

# 复用 sim_device.py 里已经写好的极简 WebSocket 客户端
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from sim_device import WsClient  # noqa: E402

try:
    from PIL import Image  # type: ignore
    HAVE_PIL = True
except ImportError:
    HAVE_PIL = False

# 后端 Drogon 的 client_max_websocket_message_size 默认 128K，留一点余量
DEFAULT_MAX_BYTES = 120 * 1024


def fit_jpeg(data: bytes, max_bytes: int) -> bytes:
    """超过后端消息上限时，用 Pillow 降质/缩放，返回不超过 max_bytes 的 JPEG。"""
    if len(data) <= max_bytes:
        return data
    if not HAVE_PIL:
        raise RuntimeError(
            f"图片 {len(data)} B 超过 {max_bytes} B，且没有安装 Pillow，无法压缩"
        )

    img = Image.open(io.BytesIO(data)).convert("RGB")
    orig_w, orig_h = img.size
    best = data

    for scale in (1.0, 0.85, 0.7, 0.6, 0.5, 0.4, 0.3, 0.25):
        w = max(1, int(orig_w * scale))
        h = max(1, int(orig_h * scale))
        im = img if scale == 1.0 else img.resize((w, h), Image.LANCZOS)
        for quality in (85, 75, 65, 55, 45, 35):
            buf = io.BytesIO()
            im.save(buf, format="JPEG", quality=quality, optimize=True)
            out = buf.getvalue()
            if len(out) < len(best):
                best = out
            if len(out) <= max_bytes:
                print(f"压缩: {orig_w}x{orig_h} {len(data)} B -> "
                      f"{w}x{h} q{quality} {len(out)} B")
                return out

    raise RuntimeError(f"无法压到 {max_bytes} B 以内（最小 {len(best)} B）")


def main() -> int:
    """解析参数、读取并压缩图片后循环推流。"""
    ap = argparse.ArgumentParser(description="把一张 JPEG 推流到 O431 后端相机 WebSocket")
    ap.add_argument("image", nargs="?", default="/home/o431/图片/test.jpeg",
                    help="JPEG 文件路径")
    ap.add_argument("--host", default="127.0.0.1:5555", help="后端 host:port")
    ap.add_argument("--token", default="o431-cam-token", help="O431_CAM_TOKEN")
    ap.add_argument("--device", default="", help="设备 ID（例如 aaa111）；留空 = default")
    ap.add_argument("--fps", type=float, default=2.0, help="推流帧率（默认 2）")
    ap.add_argument("--once", action="store_true", help="只发一帧")
    ap.add_argument("--count", type=int, default=0, help="发送指定帧数后退出（0 = 一直发）")
    ap.add_argument("--max-kb", type=int, default=DEFAULT_MAX_BYTES // 1024,
                    help="单帧上限（KB），超过会自动压缩；0 = 不压缩")
    args = ap.parse_args()

    if args.fps <= 0:
        print("--fps 必须大于 0", file=sys.stderr)
        return 2

    try:
        with open(args.image, "rb") as f:
            jpeg = f.read()
    except OSError as e:
        print(f"读取图片失败: {e}", file=sys.stderr)
        return 1

    if len(jpeg) < 4 or not jpeg.startswith(b"\xff\xd8"):
        print(f"{args.image} 不是 JPEG（缺少 SOI 标记）", file=sys.stderr)
        return 1
    if len(jpeg) > 4 * 1024 * 1024:
        print(f"图片太大（{len(jpeg)} 字节），后端单帧上限 4 MB", file=sys.stderr)
        return 1

    if args.max_kb > 0:
        try:
            jpeg = fit_jpeg(jpeg, args.max_kb * 1024)
        except Exception as e:  # noqa: BLE001
            print(f"压缩失败: {e}", file=sys.stderr)
            return 1

    host, _, port = args.host.partition(":")
    port_num = int(port or 5555)
    path = f"/api/camera/upload?token={quote(args.token)}"
    if args.device:
        path += f"&device={quote(args.device)}"

    print(f"图片: {args.image} ({len(jpeg)} B)")
    print(f"目标: ws://{host}:{port_num}{path}")

    try:
        ws = WsClient(host, port_num, path)
    except Exception as e:  # noqa: BLE001
        print(f"WebSocket 连接失败: {e}", file=sys.stderr)
        return 1

    total = 0
    interval = 1.0 / args.fps
    next_at = time.monotonic()

    try:
        while True:
            ws.send_bin(jpeg)
            total += 1
            print(f"  已发送 {total} 帧", flush=True)

            if args.once or (args.count > 0 and total >= args.count):
                break

            next_at += interval
            delay = next_at - time.monotonic()
            if delay > 0:
                time.sleep(delay)
            else:
                next_at = time.monotonic()  # 落后了就重新对齐，不追帧
    except KeyboardInterrupt:
        print("\n停止。")
    except Exception as e:  # noqa: BLE001
        print(f"\n发送失败: {e}", file=sys.stderr)
        return 1
    finally:
        ws.close()

    print(f"合计发送 {total} 帧")
    return 0


if __name__ == "__main__":
    sys.exit(main())
