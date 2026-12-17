#!/usr/bin/env python3
"""Rasterise the Lume widget content (text + small vector art) into RGBA
layers that the kernel composites over its real-time liquid-glass panes.

All glyphs are rendered from system fonts (Noto Sans CJK / Quicksand ...).
Coordinates and ink boxes are measured from the official 1920x1080 frame.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lumelayers import NOTO_B, NOTO_R, QUICK, GEO, ANUR, PLAY, JOST, QLIGHT, font, vfont, stamp, ink_mask

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "kernel", "lume_cards_data.h")
OFF = os.path.join(ROOT, "build", "lume_official_1920.png")

WHITE = (255, 255, 255)
RED = (255, 67, 53)


def layer(w, h):
    return Image.new("RGBA", (w, h), (0, 0, 0, 0))


def draw_cal():
    """Calendar card 298x142 (used by both column-1 calendar panes)."""
    W, H = 298, 142
    im = layer(W, H)
    d = ImageDraw.Draw(im)

    # Header
    stamp(im, "今天 · 星期一", font(NOTO_B, 12), RED, 9, 14, size=(62, 9))
    stamp(im, "十一月", font(NOTO_B, 16), WHITE, 111, 14, size=(35, 12))
    stamp(im, "2026", font(NOTO_R, 13), (225, 232, 236), 154, 17, size=(23, 8))
    a = (231, 236, 239, 255)
    d.line((266, 16, 260, 19, 266, 22), fill=a, width=2, joint="curve")
    d.line((276, 16, 281, 19, 276, 22), fill=a, width=2, joint="curve")

    # Big day numeral
    stamp(im, "30", font(NOTO_B, 36), WHITE, 10, 33, size=(37, 25))
    stamp(im, "十月廿二 · 第49周", font(NOTO_R, 12), (212, 218, 223), 9, 67, size=(75, 9))

    # Weather strip
    d.ellipse((10, 85, 22, 97), fill=(255, 223, 4, 255))
    stamp(im, "16°", font(NOTO_B, 14), WHITE, 30, 89)
    stamp(im, "10° / 22°", font(NOTO_R, 9), (178, 190, 199), 56, 91)

    # Pill
    d.rounded_rectangle((6, 112, 96, 134), radius=11, fill=(255, 255, 255, 14),
                        outline=(255, 255, 255, 30), width=1)
    stamp(im, "大雪 7 天后", font(NOTO_R, 11), (201, 209, 215), 15, 118, size=(49, 9))

    # Weekday header (natural glyphs: thin strokes must not be rescaled)
    wd = "一二三四五六日"
    cols = [123, 148, 174, 199, 224, 249, 274]
    for i, ch in enumerate(wd):
        stamp(im, ch, font(NOTO_B, 11), (186, 200, 208), cols[i], 33, anchor="ct")

    # Date grid: Nov 1 2026 is a Sunday -> single "1" on the last column.
    fnum = font(NOTO_R, 11)
    row_y = [48, 62, 77, 91, 105]
    positions = {1: (6, 0)}
    day = 2
    for r in range(1, 5):
        for c in range(7):
            positions[day] = (c, r)
            day += 1
    for dnum, (c, r) in positions.items():
        if dnum == 30:
            continue
        stamp(im, str(dnum), fnum, (205, 217, 223), cols[c], row_y[r],
              anchor="ct")

    # event dots
    d.rectangle((272, 57, 274, 60), fill=(255, 67, 53, 255))
    d.rectangle((197, 115, 200, 118), fill=(255, 67, 53, 255))
    d.rectangle((197, 58, 199, 60), fill=(215, 225, 232, 190))
    d.rectangle((272, 100, 274, 102), fill=(215, 225, 232, 190))

    # 30 badge
    d.ellipse((116, 118, 131, 133), fill=(255, 56, 42, 255))
    stamp(im, "30", font(NOTO_B, 10), WHITE, 123, 121, anchor="ct")
    return im


def add_ss(im, fn, S=4):
    ss = Image.new("RGBA", (im.width * S, im.height * S), (0, 0, 0, 0))
    fn(ImageDraw.Draw(ss), S)
    im.alpha_composite(ss.resize(im.size, Image.LANCZOS))


def sun_icon(d, cx, cy, r_core, r_ray_in, r_ray_out, S, col=(255, 216, 57, 255), w=2):
    import math
    d.ellipse(((cx - r_core) * S, (cy - r_core) * S, (cx + r_core) * S, (cy + r_core) * S), fill=col)
    for k in range(8):
        a = math.radians(k * 45)
        x1 = (cx + r_ray_in * math.sin(a)) * S
        y1 = (cy - r_ray_in * math.cos(a)) * S
        x2 = (cx + r_ray_out * math.sin(a)) * S
        y2 = (cy - r_ray_out * math.cos(a)) * S
        d.line((x1, y1, x2, y2), fill=col, width=int(w * S))


def draw_weather():
    W, H = 298, 142
    im = layer(W, H)
    d = ImageDraw.Draw(im)
    add_ss(im, lambda dd, S: sun_icon(dd, 32.5, 33, 10, 12.5, 16, S, (255, 216, 57, 255), 2.6))
    stamp(im, "16°", font(NOTO_B, 34), WHITE, 56, 19, size=(47, 27))
    stamp(im, "最高 22°", font(NOTO_R, 11), (208, 215, 219), 111, 18, size=(41, 11))
    stamp(im, "最低 10°", font(NOTO_R, 11), (208, 215, 219), 111, 33, size=(41, 11))
    stamp(im, "苏州 · 昆山市", font(NOTO_B, 13), WHITE, 196, 16, size=(75, 15))
    d.line((274, 26, 281, 19), fill=(255, 255, 255, 255), width=2)
    d.line((275, 19, 281, 19, 281, 25), fill=(255, 255, 255, 255), width=2)
    stamp(im, "晴", font(NOTO_R, 11), (187, 195, 201), 273, 34, size=(11, 10))

    cols = [35, 80, 126, 171, 216, 261]
    lbl = ["现在", "12时", "13时", "14时", "15时", "16时"]
    tmp = ["16°", "17°", "18°", "19°", "20°", "22°"]
    for i in range(6):
        stamp(im, lbl[i], font(NOTO_R, 11), (190, 199, 207), cols[i], 78, anchor="ct", size=(21, 11))
        add_ss(im, lambda dd, S, c=cols[i]: sun_icon(dd, c, 102, 5, 6.8, 9.5, S, (255, 216, 57, 255), 1.6))
        stamp(im, tmp[i], font(NOTO_R, 11), WHITE, cols[i], 118, anchor="ct", size=(17, 10))
    return im


def draw_perf():
    W, H = 298, 142
    im = layer(W, H)

    def rings(dd, S):
        specs = [(51.5, 48.5, 31.5, 222, 291), (147, 48.5, 31.5, 219, 271), (243.5, 48.5, 32.5, 219, 236)]
        tr = (120, 150, 172, 95)
        wh = (245, 250, 255, 255)
        import math
        for cx, cy, r, a0, a1 in specs:
            box = [(cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S]
            dd.arc(box, start=200 - 90, end=155 - 90 + 360, fill=tr, width=int(2.6 * S))
            dd.arc(box, start=a0 - 90, end=a1 - 90, fill=wh, width=int(3.6 * S))
            for ang in (a0, a1):
                ax = (cx + r * math.sin(math.radians(ang))) * S
                ay = (cy - r * math.cos(math.radians(ang))) * S
                rr = 1.8 * S
                dd.ellipse((ax - rr, ay - rr, ax + rr, ay + rr), fill=wh)

    add_ss(im, rings)
    stamp(im, "27%", font(NOTO_B, 17), WHITE, 37, 46, size=(31, 13))
    stamp(im, "19%", font(NOTO_B, 17), WHITE, 133, 46, size=(29, 13))
    stamp(im, "3%", font(NOTO_B, 17), WHITE, 233, 46, size=(22, 13))
    stamp(im, "CPU", font(NOTO_R, 10), (216, 221, 226), 43, 64, size=(18, 8))
    stamp(im, "内存", font(NOTO_R, 10), (216, 221, 226), 138, 63, size=(20, 10))
    stamp(im, "GPU", font(NOTO_R, 10), (216, 221, 226), 235, 64, size=(18, 8))
    stamp(im, "24.0 / 127.2 GB", font(NOTO_R, 9), (160, 170, 182), 119, 93, size=(58, 8))
    stamp(im, "↓ 1.9 KB/s", font(NOTO_R, 10), (202, 209, 214), 100, 121, size=(43, 9))
    stamp(im, "↑ 1.7 KB/s", font(NOTO_R, 10), (202, 209, 214), 153, 121, size=(43, 9))
    return im


def draw_clock():
    W, H = 298, 142
    im = layer(W, H)
    col = (175, 0, 255)
    # Exact official glyph-group boxes: "1"+"0" 31..93, "4"+"5" 113..178,
    # "0"+"8" 201..267, all y=34..77.
    for txt, x, y, w, h in (("10", 31, 34, 63, 44), ("45", 113, 34, 66, 44),
                            ("08", 201, 34, 67, 44)):
        stamp(im, txt, font(PLAY, 70), col, x, y, size=(w, h))
    d = ImageDraw.Draw(im)
    for cx0 in (98, 186):
        for cy0 in (46, 68):
            d.ellipse((cx0, cy0, cx0 + 11, cy0 + 9), fill=col + (255,))
    stamp(im, "2026.11.30", font(PLAY, 20), (183, 0, 255), 105, 97, size=(85, 12))
    return im


def _disc(cx, cy, r, col):
    S = 4
    ss = Image.new("RGBA", ((2 * r + 2) * S, (2 * r + 2) * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(ss)
    d.ellipse((S, S, (2 * r + 1) * S, (2 * r + 1) * S), fill=col + (255,))
    return ss.resize((2 * r + 2, 2 * r + 2), Image.LANCZOS)


def draw_almanac():
    W, H = 299, 142
    im = layer(W, H)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((14, 17, 35, 37), radius=5, fill=(198, 160, 42, 255))
    stamp(im, "历", font(NOTO_B, 13), (241, 237, 221), 25, 27, anchor="ct", size=(12, 13))
    stamp(im, "黄历", font(NOTO_R, 12), (218, 224, 228), 43, 22, size=(23, 12))
    stamp(im, "十月廿二", font(NOTO_B, 36), WHITE, 15, 55, size=(120, 30))
    stamp(im, "丙午年(马)", font(NOTO_R, 11), (190, 199, 206), 14, 101, size=(49, 11))
    stamp(im, "己亥月 戊申日 周一", font(NOTO_R, 11), (199, 206, 211), 15, 118, size=(90, 10))
    d.rounded_rectangle((151, 41, 280, 75), radius=8, fill=(255, 255, 255, 24),
                        outline=(182, 216, 230, 110), width=1)
    d.ellipse((164, 56, 177, 69), fill=(148, 152, 96, 255))
    stamp(im, "宜", font(NOTO_B, 10), WHITE, 171, 63, anchor="ct", size=(9, 9))
    stamp(im, "祭祀、沐浴、捕捉", font(NOTO_R, 11), WHITE, 188, 57, size=(87, 12))
    d.rounded_rectangle((151, 89, 280, 124), radius=8, fill=(255, 255, 255, 24),
                        outline=(182, 216, 230, 110), width=1)
    d.ellipse((164, 103, 177, 116), fill=(198, 74, 60, 255))
    stamp(im, "忌", font(NOTO_B, 10), WHITE, 171, 110, anchor="ct", size=(9, 9))
    stamp(im, "嫁娶、纳采、订盟", font(NOTO_R, 11), WHITE, 188, 104, size=(87, 12))
    return im


def draw_todo():
    W, H = 299, 292
    im = layer(W, H)
    d = ImageDraw.Draw(im)
    stamp(im, "今日待办", font(NOTO_B, 16), WHITE, 16, 16, size=(62, 14))
    stamp(im, "0/2", font(NOTO_R, 12), (182, 193, 199), 257, 18, size=(20, 10))
    for cy in (53, 79):
        d.ellipse((21, cy - 7, 35, cy + 7), outline=(217, 219, 223, 230), width=2)
    stamp(im, "优化bug", font(NOTO_R, 14), WHITE, 43, 47, size=(52, 14))
    stamp(im, "更新版本", font(NOTO_R, 14), WHITE, 43, 73, size=(53, 14))
    return im


def draw_sclock():
    W, H = 142, 121
    im = layer(W, H)
    stamp(im, "10:45", vfont(QLIGHT, 44, "Light"), (16, 96, 38), 20, 47, size=(85, 31))
    stamp(im, "北京", font(NOTO_B, 15), (8, 86, 26), 18, 93, size=(25, 14))
    stamp(im, "11月30日 周一", font(NOTO_R, 11), (54, 118, 64), 19, 112, size=(64, 9))
    return im


def draw_sdate():
    W, H = 142, 150
    im = layer(W, H)
    stamp(im, "2026年11月", font(NOTO_B, 12), WHITE, 43, 27, size=(56, 10))
    stamp(im, "30", font(NOTO_B, 64), (255, 55, 43), 38, 54, size=(68, 46))
    stamp(im, "农历十月廿二", font(NOTO_R, 11), WHITE, 44, 111, size=(54, 10))
    stamp(im, "距离过年还有 68天", font(NOTO_R, 11), WHITE, 33, 126, size=(77, 10))
    return im


def draw_scal():
    W, H = 142, 141
    im = layer(W, H)
    d = ImageDraw.Draw(im)
    stamp(im, "2026年", font(NOTO_B, 13), (236, 66, 62), 11, 11, size=(41, 12))
    stamp(im, "农历十月廿二", font(NOTO_R, 11), (184, 202, 216), 83, 14, size=(49, 9))
    cols = [16, 34, 52, 71, 89, 107, 125]
    wd = "日一二三四五六"
    for i, ch in enumerate(wd):
        stamp(im, ch, font(NOTO_R, 13), (216, 228, 238), cols[i], 30, anchor="ct")
    row_y = [45, 61, 77, 93, 108, 124]
    n = 1
    for r in range(6):
        for c in range(7):
            if r == 4 and c == 1:
                stamp(im, "30", font(NOTO_B, 11), WHITE, cols[c], row_y[r] + 1, anchor="ct")
                n += 1
                continue
            if n <= 30:
                stamp(im, str(n), font(NOTO_R, 11), (214, 226, 236), cols[c], row_y[r] + 1, anchor="ct")
            else:
                stamp(im, str(n - 30), font(NOTO_R, 11), (122, 148, 168), cols[c], row_y[r] + 1, anchor="ct")
            n += 1
    d.ellipse((26, 104, 41, 119), fill=(240, 60, 58, 255))
    stamp(im, "30", font(NOTO_B, 11), WHITE, 33, 110, anchor="ct")
    return im


def draw_sperf():
    W, H = 142, 141
    im = layer(W, H)

    def rings(dd, S):
        # Fitted against the official 1920 frame (see tools/fit_sperf.py):
        # outer r=31.45 / mid 22.45 / inner 13.25, 4.5-5.3 px strokes.
        cx, cy = 71.75, 43.05
        specs = [(31.45, -6, 102, 5.25), (22.45, -10, 80, 5.25),
                 (13.25, -18, 24, 4.45)]
        tr = (100, 130, 150, 91)
        wh = (245, 251, 253, 255)
        for r, a0, a1, th in specs:
            box = [(cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S]
            dd.ellipse(box, outline=tr, width=int(round(3.55 * S)))
        for r, a0, a1, th in specs:
            box = [(cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S]
            dd.arc(box, start=a0 - 90, end=a1 - 90, fill=wh,
                   width=int(round(th * S)))

    add_ss(im, rings)
    # Official status perf rows: 8px-tall glyphs, percentages right-aligned
    # on x=53 (card coords) and labels starting at x=63.
    rows = [("27%", 33, "CPU", 63, 95, 21, 8), ("19%", 35, "内存", 64, 109, 19, 8),
            ("3%", 39, "GPU", 63, 124, 15, 7)]
    for pct, px, lbl, lx, y, pw, ph in rows:
        stamp(im, pct, font(NOTO_B, 12), (240, 246, 251), px, y, size=(pw, ph))
        stamp(im, lbl, font(NOTO_B, 12), (240, 246, 251), lx, y, size=(17, ph))
    return im


LAYERS = {
    "cal": (draw_cal, (2, 0)),
    "weather": (draw_weather, (2, 150)),
    "perf": (draw_perf, (2, 300)),
    "clock": (draw_clock, (2, 600)),
    "almanac": (draw_almanac, (310, 150)),
    "todo": (draw_todo, (310, 300)),
    "sclock": (draw_sclock, (858, 7)),
    "sdate": (draw_sdate, (858, 148)),
    "scal": (draw_scal, (858, 308)),
    "sperf": (draw_sperf, (858, 458)),
}


def preview():
    off = Image.open(OFF).convert("RGB")
    for name, (fn, (X, Y)) in LAYERS.items():
        im = fn()
        w, h = im.size
        crop = off.crop((X, Y, X + w, Y + h)).convert("RGBA")
        prev = crop.copy()
        prev.alpha_composite(im)
        a = np.asarray(prev.convert("RGB")).astype(np.float32)
        b = np.asarray(crop.convert("RGB")).astype(np.float32)
        print("%-8s layer diff %.3f" % (name, float(np.abs(a - b).mean())))
        cv = Image.new("RGB", (w * 2 + 6, h), (255, 0, 255))
        cv.paste(crop.convert("RGB"), (0, 0))
        cv.paste(prev.convert("RGB"), (w + 6, 0))
        sc = 2 if w < 200 else 1
        if sc > 1:
            cv = cv.resize((cv.width * sc, cv.height * sc), Image.NEAREST)
        cv.save(os.path.join(ROOT, "build", "layer_%s_cmp.png" % name))


NAMES = {
    "cal": "g_lumeCalData", "weather": "g_lumeWeatherData", "perf": "g_lumePerfData",
    "clock": "g_lumeClockData", "almanac": "g_lumeAlmanacData", "todo": "g_lumeTodoData",
    "sclock": "g_lumeSClockData", "sdate": "g_lumeSDateData",
    "scal": "g_lumeSCalData", "sperf": "g_lumeSPerfData",
}


def emit_header():
    with open(OUT, "w", encoding="ascii", newline="\n") as f:
        f.write("// Generated by tools/genlumecards.py -- do not edit.\n")
        f.write("#pragma once\n#include \"types.h\"\n\n")
        for name, (fn, _) in LAYERS.items():
            im = fn()
            w, h = im.size
            vals = ["0x%08X" % ((a << 24) | (r << 16) | (g << 8) | b)
                    for r, g, b, a in im.get_flattened_data()]
            f.write("static const u32 %s[%d] = {\n" % (NAMES[name], w * h))
            for i in range(0, len(vals), 12):
                f.write("    " + ",".join(vals[i:i + 12]) + ",\n")
            f.write("};\n\n")
    print("wrote", OUT)


def main():
    if "--preview" in sys.argv:
        preview()
    else:
        emit_header()


if __name__ == "__main__":
    main()
