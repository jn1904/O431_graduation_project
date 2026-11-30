#!/usr/bin/env python3
"""O431 YOLO 检测服务（独立进程，供 Drogon 后端调用）。

- 输入：POST /infer，body = 一张 JPEG（相机原始帧）
- 输出：JSON 检测结果，坐标归一化到 0~1，前端按视频内容区缩放即可

模型（yolo/ 目录下）：
  fall/best.pt  检测：0=fall 1=no fall
  pose/best.pt  姿态：0=laying 1=standing（17 关键点）

用法：
  yolo/.yolo/bin/python yolo/detector_service.py            # 默认 127.0.0.1:8765
  ... --port 8765 --imgsz 320 --conf 0.35 --device 0
"""

from __future__ import annotations

import argparse
import io
import json
import os
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

os.environ.setdefault("YOLO_VERBOSE", "False")

from PIL import Image  # noqa: E402  (ultralytics 依赖里自带)
from ultralytics import YOLO  # noqa: E402

MAX_BODY = 4 * 1024 * 1024  # 单帧上限 4MB

_lock = threading.Lock()
_state = {
    "fall": None,
    "pose": None,
    "args": None,
    "requests": 0,
    "errors": 0,
    "last_ms": 0.0,
    "last_at": 0.0,
}


def detect(jpeg: bytes) -> list[dict]:
    """跑两个模型，返回归一化检测框列表。"""
    args = _state["args"]
    img = Image.open(io.BytesIO(jpeg)).convert("RGB")
    w, h = img.size
    out: list[dict] = []

    with _lock:
        for key, model in (("fall", _state["fall"]), ("pose", _state["pose"])):
            if model is None:
                continue
            res = model.predict(
                img,
                imgsz=args.imgsz,
                conf=args.conf,
                device=args.device,
                verbose=False,
            )[0]

            boxes = res.boxes
            if boxes is None:
                continue
            for xyxy, conf, cls in zip(
                boxes.xyxy.tolist(), boxes.conf.tolist(), boxes.cls.tolist()
            ):
                x1, y1, x2, y2 = xyxy
                out.append(
                    {
                        "model": key,
                        "cls": int(cls),
                        "label": res.names[int(cls)],
                        "conf": round(float(conf), 3),
                        "box": [
                            round(max(0.0, x1 / w), 4),
                            round(max(0.0, y1 / h), 4),
                            round(min(1.0, x2 / w), 4),
                            round(min(1.0, y2 / h), 4),
                        ],
                    }
                )
    return out


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *a):  # 安静一点，只留错误
        if str(fmt).startswith(("4", "5")):
            sys.stderr.write("[yolo] " + (fmt % a) + "\n")

    def _json(self, code: int, obj: dict):
        body = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/health":
            self._json(
                200,
                {
                    "ok": True,
                    "models": [
                        k for k, v in (("fall", _state["fall"]), ("pose", _state["pose"])) if v
                    ],
                    "requests": _state["requests"],
                    "errors": _state["errors"],
                    "lastMs": round(_state["last_ms"], 1),
                },
            )
        else:
            self._json(404, {"error": "not found"})

    def do_POST(self):
        if self.path != "/infer":
            self._json(404, {"error": "not found"})
            return

        n = int(self.headers.get("Content-Length") or 0)
        if n <= 0 or n > MAX_BODY:
            self._json(400, {"error": "bad length"})
            return

        data = self.rfile.read(n)
        t0 = time.perf_counter()
        try:
            dets = detect(data)
            ms = (time.perf_counter() - t0) * 1000.0
        except Exception as exc:  # noqa: BLE001
            _state["errors"] += 1
            self._json(500, {"error": str(exc)})
            return

        _state["requests"] += 1
        _state["last_ms"] = ms
        _state["last_at"] = time.time()

        alarm = any(d["model"] == "fall" and d["label"] == "fall" for d in dets)
        self._json(200, {"ok": True, "ms": round(ms, 1), "alarm": alarm, "detections": dets})


def main() -> int:
    ap = argparse.ArgumentParser(description="O431 YOLO 检测服务")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--imgsz", type=int, default=320)
    ap.add_argument("--conf", type=float, default=0.35)
    ap.add_argument("--device", default="0", help="0 = 第一块 GPU，cpu = 不使用 GPU")
    ap.add_argument("--fall", default=os.path.join(os.path.dirname(__file__), "fall/best.pt"))
    ap.add_argument("--pose", default=os.path.join(os.path.dirname(__file__), "pose/best.pt"))
    ap.add_argument("--no-pose", action="store_true")
    args = ap.parse_args()
    _state["args"] = args

    print(f"[yolo] loading fall model: {args.fall}")
    _state["fall"] = YOLO(args.fall)
    if args.no_pose or not os.path.exists(args.pose):
        print("[yolo] pose model disabled")
    else:
        print(f"[yolo] loading pose model: {args.pose}")
        _state["pose"] = YOLO(args.pose)

    srv = ThreadingHTTPServer((args.host, args.port), Handler)
    print(f"[yolo] listening on http://{args.host}:{args.port}  imgsz={args.imgsz} conf={args.conf}")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
