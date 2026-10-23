#!/usr/bin/env python3
"""
O431 设备模拟器 —— 不用接 ESP32/STM32 就能调后端和前端。

按 models/TelemetryFrame.h 里定义的统一帧格式发数据：

    偏移  长度  字段
    0     1     魔数 'O' (0x4F)
    1     1     版本 0x01
    2     1     类型   0x01=视频JPEG  0x02=热成像  0x03=环境
    3     1     标志
    4     2     会话ID u16 小端
    6     4     时间戳 ms u32 小端
    10    2     负载长度 u16 小端
    12    N     负载
    12+N  1     校验和（0..11+N 的 XOR）

用法：
    # 只发热成像 + 环境数据
    python3 tools/sim_device.py

    # 指定地址 / 频率
    python3 tools/sim_device.py --host 127.0.0.1:5555 --thermal-hz 15

    # 顺带也推视频（用 PIL 生成 JPEG，需要 pillow）
    python3 tools/sim_device.py --video

    # 只发一次，用来快速验证
    python3 tools/sim_device.py --once
"""

import argparse
import base64
import math
import os
import random
import socket
import struct
import sys
import time

MAGIC = 0x4F
VERSION = 0x01
TYPE_VIDEO = 0x01
TYPE_THERMAL = 0x02
TYPE_ENV = 0x03

THERMAL_COLS = 32
THERMAL_ROWS = 24
THERMAL_BYTES = THERMAL_COLS * THERMAL_ROWS * 2

ENV_FORMAT = "<hHHB5s"          # tempCenti, humidityCenti, gasRaw, buzzer, reserved
ENV_BYTES = struct.calcsize(ENV_FORMAT)
assert ENV_BYTES == 12, ENV_BYTES


def build_frame(ftype, session, ts_ms, payload, flags=0):
    """组一帧统一格式（与后端 TelemetryFrame.h 完全一致）"""
    if len(payload) > 0xFFFF:
        raise ValueError("payload 太大")
    head = struct.pack("<BBBBHIH", MAGIC, VERSION, ftype, flags,
                       session, ts_ms, len(payload))
    assert len(head) == 12, len(head)
    body = head + payload
    chk = 0
    for b in body:
        chk ^= b
    return body + bytes([chk])


def make_thermal(ts_ms):
    """造一帧 32x24 热成像：约 25°C 背景 + 一个绕圈移动的热点"""
    t = ts_ms / 1000.0
    cx = 16 + 9 * math.cos(t * 0.9)
    cy = 12 + 6 * math.sin(t * 1.3)
    out = bytearray()
    for y in range(THERMAL_ROWS):
        for x in range(THERMAL_COLS):
            d2 = (x - cx) ** 2 + (y - cy) ** 2
            hot = 35.0 * math.exp(-d2 / 18.0)
            base = 25.0 + 1.5 * math.sin((x + y) * 0.35 + t)
            noise = random.uniform(-0.15, 0.15)
            centi = int(round((base + hot + noise) * 100))
            out += struct.pack("<h", max(-32768, min(32767, centi)))
    assert len(out) == THERMAL_BYTES, len(out)
    return bytes(out)


def make_env(ts_ms):
    t = ts_ms / 1000.0
    temp = 24.5 + 1.2 * math.sin(t * 0.05)
    humid = 55.0 + 8.0 * math.sin(t * 0.03)
    gas = int(1200 + 300 * math.sin(t * 0.2) + random.uniform(-40, 40))
    buzzer = 1 if gas > 1450 else 0
    return struct.pack(ENV_FORMAT, int(temp * 100), int(humid * 100),
                       max(0, gas), buzzer, b"\0" * 5)


def make_jpeg(ts_ms, w=320, h=240):
    """造一帧假 JPEG。有 pillow 就画个渐变图，没有就发个最小合法 JPEG 头。"""
    try:
        from PIL import Image, ImageDraw
        import io
        img = Image.new("RGB", (w, h))
        d = ImageDraw.Draw(img)
        d.rectangle([0, 0, w, h], fill=(20, 20, 30))
        x = int((math.sin(ts_ms / 700.0) * 0.5 + 0.5) * (w - 60))
        d.ellipse([x, 90, x + 60, 150], fill=(230, 200, 60))
        buf = io.BytesIO()
        img.save(buf, format="JPEG", quality=70)
        return buf.getvalue()
    except ImportError:
        return b"\xff\xd8\xff\xe0" + b"\0" * 200 + b"\xff\xd9"


# ---------------------------------------------------------------- WebSocket

class WsClient:
    """极简 WebSocket 客户端（只用到二进制发送）"""

    def __init__(self, host, port, path, timeout=10):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        key = base64.b64encode(os.urandom(16)).decode()
        req = (f"GET {path} HTTP/1.1\r\nHost: {host}:{port}\r\n"
               "Upgrade: websocket\r\nConnection: Upgrade\r\n"
               f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n")
        self.sock.sendall(req.encode())

        resp = b""
        while b"\r\n\r\n" not in resp:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("握手时连接被关闭")
            resp += chunk
        status = resp.decode(errors="replace").split("\r\n")[0]
        if "101" not in status:
            raise RuntimeError(f"握手失败: {status}")
        self.status = status

    def send_bin(self, payload):
        mask = os.urandom(4)
        n = len(payload)
        if n < 126:
            hdr = bytes([0x82, 0x80 | n])
        elif n < 65536:
            hdr = bytes([0x82, 0x80 | 126]) + struct.pack(">H", n)
        else:
            hdr = bytes([0x82, 0x80 | 127]) + struct.pack(">Q", n)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        self.sock.sendall(hdr + mask + masked)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def main():
    ap = argparse.ArgumentParser(description="O431 设备模拟器")
    ap.add_argument("--host", default="127.0.0.1:5555", help="后端地址 host:port")
    ap.add_argument("--token", default="o431-cam-token")
    ap.add_argument("--thermal-hz", type=float, default=15.0)
    ap.add_argument("--env-hz", type=float, default=1.0)
    ap.add_argument("--video", action="store_true", help="同时推视频（另开一条连接）")
    ap.add_argument("--video-hz", type=float, default=30.0)
    ap.add_argument("--once", action="store_true", help="各发一帧就退出")
    args = ap.parse_args()

    host, _, port = args.host.partition(":")
    port = int(port or 5555)

    session = random.randint(1, 65535)
    print(f"会话ID = {session}")

    tel = WsClient(host, port, f"/api/telemetry/upload?token={args.token}")
    print(f"遥测通道: {tel.status}")

    vid = None
    if args.video:
        vid = WsClient(host, port, f"/api/camera/upload?token={args.token}")
        print(f"视频通道: {vid.status}")

    t0 = time.time()
    next_thermal = next_env = next_video = t0
    n_thermal = n_env = n_video = 0

    def ts_ms():
        return int((time.time() - t0) * 1000) & 0xFFFFFFFF

    try:
        while True:
            now = time.time()

            if now >= next_thermal:
                tel.send_bin(build_frame(TYPE_THERMAL, session, ts_ms(), make_thermal(ts_ms())))
                n_thermal += 1
                next_thermal += 1.0 / args.thermal_hz
                if next_thermal < now:          # 落后了就重新对齐，不追帧
                    next_thermal = now + 1.0 / args.thermal_hz

            if now >= next_env:
                tel.send_bin(build_frame(TYPE_ENV, session, ts_ms(), make_env(ts_ms())))
                n_env += 1
                next_env += 1.0 / args.env_hz
                if next_env < now:
                    next_env = now + 1.0 / args.env_hz

            if vid is not None and now >= next_video:
                vid.send_bin(build_frame(TYPE_VIDEO, session, ts_ms(), make_jpeg(ts_ms())))
                n_video += 1
                next_video += 1.0 / args.video_hz
                if next_video < now:
                    next_video = now + 1.0 / args.video_hz

            if args.once:
                break

            time.sleep(0.002)

            if int(now - t0) % 5 == 0 and abs(now - next_thermal) < 0.01:
                print(f"  [{now - t0:5.1f}s] 热成像 {n_thermal} 帧, 环境 {n_env} 条"
                      + (f", 视频 {n_video} 帧" if vid else ""))
    except KeyboardInterrupt:
        print("\n停止。")
    finally:
        tel.close()
        if vid:
            vid.close()
        print(f"合计: 热成像 {n_thermal}, 环境 {n_env}, 视频 {n_video}")


if __name__ == "__main__":
    sys.exit(main() or 0)
