#!/usr/bin/env python3
"""把 MLX90642 热成像帧叠加到 doc/test.png 上（OpenCV 实现）。

叠加规则（按要求）：
  - 温度低的像素：几乎完全透明（只留极淡的一点红）
  - 温度升高：红色越来越强、不透明度越来越高（热的地方"发红/发光"）

热成像帧与 doc/MLX90642帧示意.png 用的是同一份合成数据（复用 render_mlx_frame.py），
所以两张图能对得上（房间 22~24°C、人形热斑 36.4°C、热水 47°C、冷窗 17°C、3 个无效像素）。

跑法（仓库根目录）：
    .o431obj/bin/python doc/tools/overlay_thermal.py

依赖：opencv-python(-headless)、numpy
"""
import numpy as np
import cv2

import render_mlx_frame as gen   # 复用同一份合成帧（脚本同目录）

SRC = "doc/test.png"
OUT = "doc/test_thermal_overlay.png"
OUT_CMP = "doc/test_thermal_compare.png"
# 导出的 32x24 温度场（无效像素写 nan）：C++ 版读取同一个文件，保证两版输入一致
DUMP = "doc/tools/frame_sample.txt"

# ---- 可调参数（想改效果就动这里）----
ALPHA_MIN = 0.02     # 最冷处的透光率（几乎看不见）
ALPHA_MAX = 0.95     # 最热处的透光率
ALPHA_GAMMA = 1.6    # 越大 -> "只有很热的地方才明显"
BLUR_SIGMA = 1.2     # 热像仪光学模糊感（像素单位，相对图像宽度自动缩放）


def build_temp_field():
    """32x24 温度场（°C）+ 无效像素掩码。"""
    raw, invalid = gen.synth_frame()
    temp = np.array([[raw[r][c] / gen.RAW_PER_C for c in range(gen.COLS)]
                     for r in range(gen.ROWS)], dtype=np.float32)
    mask = np.array([[(c, r) in invalid for c in range(gen.COLS)]
                     for r in range(gen.ROWS)], dtype=bool)
    return temp, mask


def dump_field(temp, mask, path=DUMP):
    """把温度场写成文本：24 行 × 32 个 float，无效像素写 nan。"""
    with open(path, "w", encoding="utf-8") as fh:
        for r in range(gen.ROWS):
            cells = ["nan" if mask[r, c] else f"{temp[r, c]:.3f}" for c in range(gen.COLS)]
            fh.write(" ".join(cells) + "\n")
    print(f"写出 {path}（供 C++ 版读取）")


def main():
    base = cv2.imread(SRC, cv2.IMREAD_COLOR)
    if base is None:
        raise SystemExit(f"读不到 {SRC}")
    h, w = base.shape[:2]
    print(f"原图 {w}x{h}")

    temp, mask = build_temp_field()
    dump_field(temp, mask)
    valid = ~mask
    t_lo = float(temp[valid].min())
    t_hi = float(temp[valid].max())
    print(f"温度范围 {t_lo:.1f} ~ {t_hi:.1f} °C（无效像素 {int(mask.sum())} 个）")

    # 归一化到 0..1，无效像素按最冷处理（= 不叠加）
    t = np.clip((temp - t_lo) / max(1e-6, t_hi - t_lo), 0.0, 1.0).astype(np.float32)
    t[mask] = 0.0

    # 放大到原图尺寸（双线性，模拟低分辨率热像仪插值）+ 轻微模糊
    t_big = cv2.resize(t, (w, h), interpolation=cv2.INTER_LINEAR)
    sigma = max(0.8, BLUR_SIGMA * w / 320.0)
    t_big = cv2.GaussianBlur(t_big, (0, 0), sigmaX=sigma, sigmaY=sigma)
    t_big = np.clip(t_big, 0.0, 1.0)

    # 透射率：低温几乎透明，高温不透明
    alpha = ALPHA_MIN + (ALPHA_MAX - ALPHA_MIN) * np.power(t_big, ALPHA_GAMMA)

    # 叠加颜色（BGR）：低=暗红，高=亮橙红（越热越红越亮）
    b = 30.0 + 10.0 * t_big
    g = 8.0 + 110.0 * np.power(t_big, 1.8)
    r = 90.0 + 165.0 * t_big
    color = np.dstack([b, g, r]).astype(np.float32)

    a3 = alpha[..., None]
    out = base.astype(np.float32) * (1.0 - a3) + color * a3
    out = np.clip(out, 0, 255).astype(np.uint8)
    cv2.imwrite(OUT, out)
    print(f"写出 {OUT}")

    # ---------------- 对比图（2x 放大，便于看效果） ----------------
    gap = 8
    canvas = np.full((h, w * 2 + gap, 3), 255, np.uint8)
    canvas[:, :w] = base
    canvas[:, w + gap:] = out
    canvas = cv2.resize(canvas, None, fx=2.0, fy=2.0, interpolation=cv2.INTER_CUBIC)
    cv2.putText(canvas, "original", (16, 34), cv2.FONT_HERSHEY_SIMPLEX, 0.9, (40, 40, 40), 2,
                cv2.LINE_AA)
    cv2.putText(canvas, "thermal overlay (low=transparent, hot=red)",
                (w * 2 + gap * 2 + 16, 34), cv2.FONT_HERSHEY_SIMPLEX, 0.62, (40, 40, 40), 2,
                cv2.LINE_AA)

    # 底部加一条从"透明"到"红"的示意色标
    ch = 46
    ramp = np.full((canvas.shape[0] + ch + 10, canvas.shape[1], 3), 255, np.uint8)
    ramp[:canvas.shape[0]] = canvas
    y0 = canvas.shape[0] + 6
    for i in range(canvas.shape[1]):
        tt = i / (canvas.shape[1] - 1)
        a = ALPHA_MIN + (ALPHA_MAX - ALPHA_MIN) * tt ** ALPHA_GAMMA
        col = np.array([30.0 + 10.0 * tt, 8.0 + 110.0 * tt ** 1.8, 90.0 + 165.0 * tt])
        white = np.array([255.0, 255.0, 255.0])
        ramp[y0:y0 + 14, i] = np.clip(white * (1 - a) + col * a, 0, 255).astype(np.uint8)
    cv2.putText(ramp, f"{t_lo:.1f}C  transparent", (16, y0 + 32),
                cv2.FONT_HERSHEY_SIMPLEX, 0.5, (60, 60, 60), 1, cv2.LINE_AA)
    cv2.putText(ramp, f"{t_hi:.1f}C  red / opaque", (canvas.shape[1] - 250, y0 + 32),
                cv2.FONT_HERSHEY_SIMPLEX, 0.5, (60, 60, 60), 1, cv2.LINE_AA)
    cv2.imwrite(OUT_CMP, ramp)
    print(f"写出 {OUT_CMP}")

    # ---------------- 自检：按温度四分位看平均改动量，应单调递增 ----------------
    diff = np.abs(out.astype(np.float32) - base.astype(np.float32)).mean(axis=2)
    print("温度分位 -> 平均 |变化|：")
    last = -1.0
    ordered = True
    for i in range(4):
        lo, hi = i / 4, (i + 1) / 4
        sel = (t_big >= lo) & (t_big < hi)
        if i == 3:
            sel = (t_big >= lo)
        m = float(diff[sel].mean())
        print(f"  Q{i+1} [{lo:.2f},{hi:.2f}) temp={t_lo + (t_hi-t_lo)*lo:5.1f}~"
              f"{t_lo + (t_hi-t_lo)*hi:5.1f}C  alpha~{float(alpha[sel].mean()):.3f}  "
              f"|diff|={m:5.1f}")
        if m < last:
            ordered = False
        last = m
    print("单调递增（低温柔和 -> 高温强烈）:", "OK" if ordered else "!! 不单调")

    # 最热 5% 像素必须变红：R 通道显著增加、B 通道不增
    thr = np.quantile(t_big, 0.95)
    hot = t_big >= thr
    dr = float((out[..., 2].astype(np.float32) - base[..., 2].astype(np.float32))[hot].mean())
    db = float((out[..., 0].astype(np.float32) - base[..., 0].astype(np.float32))[hot].mean())
    print(f"最热 5% 像素：R 平均 +{dr:.1f}，B 平均 {db:+.1f}")
    assert dr > 20 and db < 5, "高温区域没有明显变红"
    print("效果自检通过")


if __name__ == "__main__":
    main()
