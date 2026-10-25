#!/usr/bin/env python3
"""生成 doc/MLX90642帧示意.png（数据帧结构示意图 + 合成热成像渲染）。

跑法（仓库根目录）：
    .o431obj/bin/python doc/tools/render_mlx_frame.py

脚本同时打印示例换算数值与校验和，文档里的数字与这张图一一对应。
"""
import math
import random
from PIL import Image, ImageDraw, ImageFont

CJK = "/home/o431/zephyrproject/modules/lib/gui/lvgl/tests/src/test_files/fonts/noto/NotoSansSC-Regular.ttf"
MONO = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"

OUT = "doc/MLX90642帧示意.png"

# 与固件/后端一致的常量
COLS, ROWS = 32, 24
RAW_PER_C = 50            # 传感器原始值 1/50 °C
INVALID_RAW = 0xCAA6
MAGIC, VER, TYPE_THERMAL, TYPE_ENV = 0x4F, 0x01, 0x02, 0x03
HEADER_LEN = 12

# ---------------------------------------------------------------- 配色
BG = (255, 255, 255)
PANEL = (247, 250, 252)
BORDER = (226, 234, 240)
TEXT = (23, 35, 45)
MUTED = (95, 116, 136)
MINT = (15, 169, 140)
CYAN = (27, 135, 214)
AMBER = (201, 130, 26)
RED = (214, 58, 67)
WHITE = (255, 255, 255)

_font_cache = {}


def F(size):
    key = ("cjk", size)
    if key not in _font_cache:
        _font_cache[key] = ImageFont.truetype(CJK, size)
    return _font_cache[key]


def M(size):
    key = ("mono", size)
    if key not in _font_cache:
        _font_cache[key] = ImageFont.truetype(MONO, size)
    return _font_cache[key]


# ---------------------------------------------------------------- 合成一帧
def synth_frame():
    """房间背景 + 人形热斑 + 一杯热水 + 一扇冷窗 + 3 个无效像素。"""
    rnd = random.Random(42)
    vals = [[0.0] * COLS for _ in range(ROWS)]

    for r in range(ROWS):
        for c in range(COLS):
            base = 22.6 + 1.6 * (c / (COLS - 1)) + 0.35 * math.sin(r / 3.0)
            vals[r][c] = base + rnd.uniform(-0.18, 0.18)

    for r in range(ROWS):
        for c in range(COLS):
            d = math.hypot((c - 15.5) / 7.0, (r - 12.5) / 9.5)
            if d < 1.0:
                vals[r][c] = max(vals[r][c], 36.4 - 4.5 * d * d)

    for r in range(ROWS):
        for c in range(COLS):
            d = math.hypot(c - 25.0, r - 5.0)
            if d < 2.4:
                vals[r][c] = max(vals[r][c], 47.0 - 3.0 * d)

    for r in range(1, 6):
        for c in range(1, 8):
            vals[r][c] = 17.2 + 0.4 * (c / 7.0)

    invalid = {(0, 23), (31, 0), (31, 1)}
    raw = [[0] * COLS for _ in range(ROWS)]
    for r in range(ROWS):
        for c in range(COLS):
            raw[r][c] = INVALID_RAW if (c, r) in invalid else int(round(vals[r][c] * RAW_PER_C))
    return raw, invalid


def stats(raw, invalid):
    good = [raw[r][c] / RAW_PER_C for r in range(ROWS) for c in range(COLS)
            if (c, r) not in invalid]
    return min(good), max(good), sum(good) / len(good)


def build_lut():
    stops = [(0.00, (0, 0, 0)), (0.15, (30, 0, 80)), (0.35, (110, 0, 140)),
             (0.55, (220, 20, 60)), (0.75, (255, 120, 0)), (0.90, (255, 220, 60)),
             (1.00, (255, 255, 255))]
    lut = []
    for i in range(256):
        t = i / 255.0
        for k in range(len(stops) - 1):
            a, ca = stops[k]
            b, cb = stops[k + 1]
            if t <= b:
                u = (t - a) / (b - a)
                lut.append(tuple(int(ca[j] + (cb[j] - ca[j]) * u) for j in range(3)))
                break
        else:
            lut.append(stops[-1][1])
    return lut


def build_frame(ftype, session, ts_ms, payload):
    hdr = bytearray([MAGIC, VER, ftype, 0])
    hdr += session.to_bytes(2, "little")
    hdr += ts_ms.to_bytes(4, "little")
    hdr += len(payload).to_bytes(2, "little")
    body = bytes(hdr) + payload
    chk = 0
    for b in body:
        chk ^= b
    return body + bytes([chk])


def hexstr(bs):
    return " ".join(f"{b:02X}" for b in bs)


# ---------------------------------------------------------------- 主绘制
class Canvas:
    def __init__(self, w, h):
        self.img = Image.new("RGB", (w, h), BG)
        self.d = ImageDraw.Draw(self.img)
        self.problems = []

    def text(self, xy, s, font, color=TEXT, max_w=None):
        """画文字；给了 max_w 就自动缩字号直到放得下（最小 8）。"""
        size = font.size
        while True:
            f = font if size == font.size else (M(size) if font is M(font.size) else F(size))
            if max_w is None or self.d.textlength(s, font=f) <= max_w or size <= 8:
                break
            size -= 1
        if max_w is not None and self.d.textlength(s, font=f) > max_w + 0.5:
            self.problems.append((s, round(self.d.textlength(s, font=f)), max_w))
        self.d.text(xy, s, font=f, fill=color)

    def panel(self, box, title):
        self.d.rounded_rectangle(box, radius=12, fill=PANEL, outline=BORDER, width=1)
        self.text((box[0] + 16, box[1] + 10), title, F(17), TEXT, max_w=box[2] - box[0] - 32)


def main():
    raw, invalid = synth_frame()
    tmin, tmax, tavg = stats(raw, invalid)
    lut = build_lut()

    W, H = 1240, 900
    cv = Canvas(W, H)
    d = cv.d

    cv.text((40, 22), "MLX90642 热成像数据帧", F(30))
    cv.text((40, 66), "32×24 = 768 像素 · 传感器原始值 1/50 °C → 线上统一帧（类型 0x02，1549 字节）",
            F(15), MUTED, max_w=1160)

    # ================= 左：渲染图 =================
    cv.panel((40, 108, 620, 700), "合成帧渲染（17~47 °C；深灰 = 无效像素 0xCAA6）")
    scale = 16
    ox, oy = 64, 146
    tw, th = COLS * scale, ROWS * scale
    for r in range(ROWS):
        for c in range(COLS):
            if (c, r) in invalid:
                col = (58, 58, 58)
            else:
                v = raw[r][c] / RAW_PER_C
                t = max(0.0, min(1.0, (v - 17.0) / 30.0))
                col = lut[int(t * 255)]
            d.rectangle([ox + c * scale, oy + r * scale,
                         ox + c * scale + scale - 1, oy + r * scale + scale - 1], fill=col)
    d.rectangle([ox, oy, ox + tw - 1, oy + th - 1], outline=(200, 210, 218), width=1)

    by = oy + th + 12
    for i in range(tw):
        d.rectangle([ox + i, by, ox + i, by + 12], fill=lut[int(i / (tw - 1) * 255)])
    d.rectangle([ox, by, ox + tw - 1, by + 12], outline=(200, 210, 218), width=1)
    cv.text((ox, by + 16), "17 °C", F(12), MUTED)
    cv.text((ox + tw - 44, by + 16), "47 °C", F(12), MUTED)
    cv.text((ox + tw // 2 - 26, by + 16), "24.2 °C", F(12), MUTED)

    cv.text((64, by + 44), f"有效像素  min {tmin:.1f} / max {tmax:.1f} / avg {tavg:.1f} °C",
            F(14), MUTED, max_w=520)
    cv.text((64, by + 68), "行优先：index = row × 32 + col（Pix(row+1, col+1)）", F(13), MUTED,
            max_w=520)
    cv.text((64, by + 94), "最热像素 (25,5) = 47.00 °C → 0.01 °C 定点 4700 → 大端 12 5C",
            F(13), MUTED, max_w=520)

    # ================= 右上：线上统一帧 =================
    cv.panel((640, 108, 1200, 470), "线上统一帧（F407 → ESP32 → 后端，示意不按比例）")
    x0, y0 = 660, 186
    hdr_w, pay_w, chk_w = 180, 240, 56
    d.rounded_rectangle([x0, y0, x0 + hdr_w, y0 + 44], radius=6, fill=(223, 244, 238), outline=MINT)
    d.rounded_rectangle([x0 + hdr_w, y0, x0 + hdr_w + pay_w, y0 + 44], radius=6,
                        fill=(226, 240, 252), outline=CYAN)
    d.rounded_rectangle([x0 + hdr_w + pay_w, y0, x0 + hdr_w + pay_w + chk_w, y0 + 44],
                        radius=6, fill=(252, 240, 222), outline=AMBER)
    cv.text((x0 + 10, y0 + 4), "12 B 头", F(14), TEXT)
    cv.text((x0 + 10, y0 + 24), "0x4F 0x01 0x02 …", M(11), MUTED)
    cv.text((x0 + hdr_w + 10, y0 + 4), "1536 B 负载", F(14), TEXT)
    cv.text((x0 + hdr_w + 10, y0 + 24), "768 × int16 大端", M(11), MUTED)
    cv.text((x0 + hdr_w + pay_w + 6, y0 + 4), "1 B", F(14), TEXT)
    cv.text((x0 + hdr_w + pay_w + 6, y0 + 24), "XOR", M(11), MUTED)

    rows = [
        ("0", "1", "魔数 'O'", "0x4F"),
        ("1", "1", "版本", "0x01"),
        ("2", "1", "类型（热成像）", "0x02"),
        ("3", "1", "标志（保留）", "0x00"),
        ("4", "2", "会话 ID（u16 小端，网关回填）", "0001 → 01 00"),
        ("6", "4", "时间戳 ms（u32 小端，开机单调）", "1000 → E8 03 00 00"),
        ("10", "2", "负载长度（u16 小端）", "1536 → 00 06"),
        ("12", "1536", "768 个 int16（大端，0.01 °C）", "像素 0 … 767"),
        ("1548", "1", "校验和（前 1548 字节 XOR）", "本例 0xE6"),
    ]
    ty = y0 + 58
    for x, s in ((x0, "偏移"), (x0 + 52, "长度"), (x0 + 112, "字段"), (x0 + 396, "示例值")):
        cv.text((x, ty), s, F(12), MUTED)
    ty += 18
    for off, ln, name, sample in rows:
        cv.text((x0, ty), off, M(13), TEXT)
        cv.text((x0 + 52, ty), ln, M(13), TEXT)
        cv.text((x0 + 112, ty), name, F(13), TEXT, max_w=272)
        cv.text((x0 + 396, ty), sample, M(12), MUTED, max_w=160)
        ty += 21

    # ================= 右下：换算链 =================
    cv.panel((640, 486, 1200, 700), "每像素换算链")
    cy = 540
    cv.text((660, cy), "传感器原始值", F(14), TEXT, max_w=130)
    cv.text((660, cy + 22), "1/50 °C 二补码", F(12), MUTED, max_w=130)
    cv.text((790, cy + 2), "× 2", F(19), AMBER)
    cv.text((840, cy), "0.01 °C 定点", F(14), TEXT, max_w=150)
    cv.text((840, cy + 22), "hundredths", M(12), MUTED, max_w=150)
    cv.text((980, cy + 2), "→", F(19), AMBER)
    cv.text((1010, cy), "int16 大端", F(14), TEXT, max_w=170)
    cv.text((1010, cy + 22), "高字节在前", F(12), MUTED, max_w=170)
    cv.text((660, cy + 54), "例：(0,0) raw 1133 → 2266 → 08 DA", M(12), TEXT, max_w=520)
    cv.text((660, cy + 80), "无效像素：raw 0xCAA6（-273.16 °C）原样保留，不乘 2", F(13), RED,
            max_w=520)
    cv.text((660, cy + 108), "帧率默认 8 Hz（EEPROM 0x11F0），8Hz 需 400 kHz I2C", F(12), MUTED,
            max_w=520)

    # ================= 底：传感器 RAM =================
    cv.panel((40, 716, 1200, 862), "传感器侧：一帧从 RAM 读（16 位字地址，块读，高字节在前）")
    segs = [
        ("0x2E2A", "768 字 IR 原始", 152),
        ("0x342C", "768 字 To（1/50 °C）", 218),
        ("0x3A2C", "Ts（1/100 °C）", 138),
        ("0x3C10", "进度 0~100 %", 138),
        ("0x3C14", "标志 BUSY/READY", 158),
    ]
    sx = 64
    for addr, name, w in segs:
        d.rounded_rectangle([sx, 766, sx + w, 814], radius=6, fill=WHITE, outline=CYAN)
        cv.text((sx + 8, 771), addr, M(12), CYAN)
        cv.text((sx + 8, 790), name, F(12), TEXT, max_w=w - 16)
        sx += w + 14
    cv.text((64, 826), "读 0x342C 起 768 字 = 整帧 To 1536 字节，同时清 READY；To 与 IR 原始是两套数组",
            F(12), MUTED, max_w=1120)

    # 页脚
    cv.text((40, 872), "O431 · MLX90642 帧格式示意 · 生成脚本 doc/tools/render_mlx_frame.py",
            F(11), MUTED)

    cv.img.save(OUT, optimize=True)
    print("wrote", OUT, cv.img.size)
    if cv.problems:
        print("!! 文字超出框（已自动缩字号仍放不下）：")
        for p in cv.problems:
            print("  ", p)
    else:
        print("layout ok: 所有文字都在框内")

    def px(c, r):
        v = raw[r][c]
        if v == INVALID_RAW:
            return f"pixel({c},{r}): raw=0xCAA6 无效（原样保留）"
        h = v * 2
        return (f"pixel({c},{r}): raw={v} (0x{v:04X}) = {v / RAW_PER_C:.2f} °C"
                f" -> hundredths={h} (0x{h:04X}) -> BE {hexstr(bytes([(h >> 8) & 0xFF, h & 0xFF]))}")

    for c, r in [(0, 0), (15, 11), (25, 5), (31, 0)]:
        print(" ", px(c, r))

    payload = bytearray()
    for r in range(ROWS):
        for c in range(COLS):
            h = INVALID_RAW if raw[r][c] == INVALID_RAW else raw[r][c] * 2
            payload += int(h & 0xFFFF).to_bytes(2, "big")
    tf = build_frame(TYPE_THERMAL, 1, 1000, bytes(payload))
    assert len(tf) == 1549
    print("  thermal: 1549 B, head:", hexstr(tf[:24]), "… checksum=0x%02X" % tf[-1])

    env_payload = ((2640).to_bytes(2, "little", signed=True) + (5800).to_bytes(2, "little") +
                   (123).to_bytes(2, "little") + bytes([1]) + bytes(5))
    ef = build_frame(TYPE_ENV, 1, 1000, env_payload)
    assert len(ef) == 25 and ef[-1] == 0x35
    print("  env(25 B):", hexstr(ef), "checksum=0x%02X" % ef[-1])


if __name__ == "__main__":
    main()
