"""Rasterise assets/icons.svg into kernel/icons_data.h.

The NovaOS kernel has no SVG runtime; icons are converted at build time into
RGBA8888 bitmaps. Only the small SVG subset used by assets/icons.svg is
implemented: rect, circle, ellipse, line, polygon, polyline and a path subset
(M/L/H/V/C/Q/A/Z).
"""
import math
import os
import re
import xml.etree.ElementTree as ET

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "assets", "icons.svg")
OUT = os.path.join(ROOT, "kernel", "icons_data.h")
SIZE = 32


def color(value, opacity=1.0):
    """Return (r,g,b,a) from an SVG colour, or None when 'none'."""
    if not value or value == "none":
        return None
    value = value.strip()
    if value.startswith("#"):
        h = value[1:]
        if len(h) == 3:
            h = "".join(c * 2 for c in h)
        if len(h) == 6:
            h += "FF"
        r, g, b, a = (int(h[i:i + 2], 16) for i in (0, 2, 4, 6))
        return (r, g, b, min(255, max(0, int(a * float(opacity)))))
    named = {"white": (255, 255, 255), "black": (0, 0, 0)}
    if value in named:
        return named[value] + (int(255 * float(opacity)),)
    return None


def f(node, name, default=0.0):
    return float(node.get(name, default))


def arc_points(x0, y0, rx, ry, rot, large, sweep, x1, y1, steps=14):
    """SVG endpoint-arc -> sampled polyline (rotation fixed at 0 in our icons)."""
    if rx <= 0 or ry <= 0 or (x0 == x1 and y0 == y1):
        return []
    dx2, dy2 = (x0 - x1) / 2.0, (y0 - y1) / 2.0
    lam = dx2 * dx2 / (rx * rx) + dy2 * dy2 / (ry * ry)
    if lam > 1:
        s = math.sqrt(lam)
        rx, ry = rx * s, ry * s
    num = rx * rx * ry * ry - rx * rx * dy2 * dy2 - ry * ry * dx2 * dx2
    den = rx * rx * dy2 * dy2 + ry * ry * dx2 * dx2
    co = math.sqrt(max(0.0, num / den)) if den else 0.0
    if large == sweep:
        co = -co
    cx = co * rx * dy2 / ry + (x0 + x1) / 2.0
    cy = -co * ry * dx2 / rx + (y0 + y1) / 2.0
    a0 = math.atan2((y0 - cy) / ry, (x0 - cx) / rx)
    a1 = math.atan2((y1 - cy) / ry, (x1 - cx) / rx)
    if not sweep and a1 > a0:
        a1 -= 2 * math.pi
    elif sweep and a1 < a0:
        a1 += 2 * math.pi
    return [(cx + rx * math.cos(a0 + (a1 - a0) * i / steps),
             cy + ry * math.sin(a0 + (a1 - a0) * i / steps))
            for i in range(steps + 1)]


TOKENS = re.compile(r"[MmLlHhVvCcQqAaZz]|-?\d*\.?\d+(?:[eE][-+]?\d+)?")


def parse_path(d):
    """Return a list of (points, closed) subpaths."""
    nums = TOKENS.findall(d)
    i, cmd = 0, None
    sub, subs = [], []
    cur = (0.0, 0.0)
    start = (0.0, 0.0)
    prev = None

    def take(n):
        nonlocal i
        vals = [float(x) for x in nums[i:i + n]]
        i += n
        return vals

    while i < len(nums):
        if nums[i].isalpha():
            cmd = nums[i]
            i += 1
            if cmd in "Zz":
                if sub:
                    sub.append(start)
                    subs.append((sub, True))
                    sub = []
                cur = start
                continue
        rel = cmd.islower()
        c = cmd.upper()
        ox, oy = cur
        if c == "M":
            x, y = take(2)
            if rel:
                x, y = ox + x, oy + y
            if sub:
                subs.append((sub, False))
            sub = [(x, y)]
            cur = start = (x, y)
            cmd = "l" if rel else "L"
        elif c == "L":
            x, y = take(2)
            if rel:
                x, y = ox + x, oy + y
            sub.append((x, y))
            cur = (x, y)
        elif c == "H":
            x = take(1)[0]
            x = ox + x if rel else x
            sub.append((x, oy))
            cur = (x, oy)
        elif c == "V":
            y = take(1)[0]
            y = oy + y if rel else y
            sub.append((ox, y))
            cur = (ox, y)
        elif c == "C":
            x1, y1, x2, y2, x, y = take(6)
            if rel:
                x1, y1, x2, y2, x, y = ox + x1, oy + y1, ox + x2, oy + y2, ox + x, oy + y
            p0 = cur
            for k in range(1, 9):
                t = k / 8.0
                u = 1 - t
                sub.append((u**3 * p0[0] + 3 * u*u * t * x1 + 3 * u * t*t * x2 + t**3 * x,
                            u**3 * p0[1] + 3 * u*u * t * y1 + 3 * u * t*t * y2 + t**3 * y))
            cur = (x, y)
        elif c == "Q":
            x1, y1, x, y = take(4)
            if rel:
                x1, y1, x, y = ox + x1, oy + y1, ox + x, oy + y
            p0 = cur
            for k in range(1, 9):
                t = k / 8.0
                u = 1 - t
                sub.append((u*u * p0[0] + 2 * u * t * x1 + t*t * x,
                            u*u * p0[1] + 2 * u * t * y1 + t*t * y))
            cur = (x, y)
        elif c == "A":
            rx, ry, rot, large, sweep, x, y = take(7)
            if rel:
                x, y = ox + x, oy + y
            sub.extend(arc_points(cur[0], cur[1], rx, ry, rot,
                                  int(large), int(sweep), x, y))
            cur = (x, y)
        else:
            i += 1
        prev = cmd
    if sub:
        subs.append((sub, False))
    return subs


def render(symbol):
    img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img, "RGBA")
    scale = SIZE / 24.0

    def pt(x, y):
        return (x * scale, y * scale)

    def shapes(node):
        tag = node.tag.split("}")[-1]
        fill = color(node.get("fill"), f(node, "fill-opacity", 1.0))
        stroke = color(node.get("stroke"), f(node, "stroke-opacity", 1.0))
        sw = f(node, "stroke-width", 1.0) * scale
        if tag == "rect":
            x, y, w, h = (f(node, k) for k in ("x", "y", "width", "height"))
            r = f(node, "rx")
            box = [pt(x, y), pt(x + w, y + h)]
            if fill:
                draw.rectangle(box, fill=fill) if r <= 0 else draw.rounded_rectangle(
                    box, radius=r * scale, fill=fill)
            if stroke:
                draw.rectangle(box, outline=stroke, width=max(1, int(sw)))
        elif tag == "circle":
            cx, cy, r = (f(node, k) for k in ("cx", "cy", "r"))
            box = [pt(cx - r, cy - r), pt(cx + r, cy + r)]
            if fill:
                draw.ellipse(box, fill=fill)
            if stroke:
                draw.ellipse(box, outline=stroke, width=max(1, int(sw)))
        elif tag == "ellipse":
            cx, cy, rx, ry = (f(node, k) for k in ("cx", "cy", "rx", "ry"))
            box = [pt(cx - rx, cy - ry), pt(cx + rx, cy + ry)]
            if fill:
                draw.ellipse(box, fill=fill)
            if stroke:
                draw.ellipse(box, outline=stroke, width=max(1, int(sw)))
        elif tag in ("line", "polyline", "polygon"):
            if tag == "line":
                pts = [(f(node, "x1"), f(node, "y1")), (f(node, "x2"), f(node, "y2"))]
            else:
                vals = [float(v) for v in re.findall(r"-?\d*\.?\d+", node.get("points", ""))]
                pts = list(zip(vals[0::2], vals[1::2]))
            pts = [pt(x, y) for x, y in pts]
            if fill and tag == "polygon":
                draw.polygon(pts, fill=fill)
            if stroke:
                draw.line(pts + ([pts[0]] if tag == "polygon" and pts else []),
                          fill=stroke, width=max(1, int(sw)), joint="curve")
        elif tag == "path":
            for points, closed in parse_path(node.get("d", "")):
                pts = [pt(x, y) for x, y in points]
                if len(pts) < 2:
                    continue
                if fill:
                    draw.polygon(pts, fill=fill)
                if stroke:
                    draw.line(pts, fill=stroke, width=max(1, int(sw)), joint="curve")
        for child in node:
            shapes(child)

    for child in symbol:
        shapes(child)
    return img


def main():
    tree = ET.parse(SRC)
    icons = []
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("// Generated by tools/genicons.py from assets/icons.svg -- do not edit.\n")
        f.write("#pragma once\n#include \"types.h\"\n\n")
        for symbol in tree.iter():
            if not symbol.tag.endswith("}symbol") and symbol.tag != "symbol":
                continue
            ident = symbol.get("id")
            if not ident:
                continue
            img = render(symbol)
            name = "k_icon_" + ident
            f.write("static const u32 %s[%d] = {\n" % (name, SIZE * SIZE))
            px = img.load()
            for y in range(SIZE):
                f.write("    ")
                for x in range(SIZE):
                    r, g, b, a = px[x, y]
                    f.write("0x%08X," % ((a << 24) | (r << 16) | (g << 8) | b))
                f.write("\n")
            f.write("};\n\n")
            icons.append((ident, name))
        f.write("struct IconBitmap { u16 w, h; const u32* px; };\n")
        f.write("static const IconBitmap k_icons[] = {\n")
        for ident, name in icons:
            f.write("    { %d, %d, %s },  // %s\n" % (SIZE, SIZE, name, ident))
        f.write("};\n")
    print("wrote %s (%d icons)" % (OUT, len(icons)))


if __name__ == "__main__":
    main()
