#!/usr/bin/env python3
"""Shared helpers for rasterising the Lume widget content layers with fonts."""
from PIL import Image, ImageDraw, ImageFont

import os as _os

_HERE = _os.path.dirname(_os.path.abspath(__file__))
_ASSETS = _os.path.join(_os.path.dirname(_HERE), "assets", "fonts")


def _pick(name):
    """Prefer the font shipped in assets/fonts, fall back to /tmp."""
    a = _os.path.join(_ASSETS, name)
    if _os.path.exists(a):
        return a
    return _os.path.join("/tmp", name)


NOTO_B = "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc"
NOTO_R = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
QUICK = _pick("Quicksand.otf")
GEO = _pick("GeosansLight.ttf")
ANUR = _pick("Anurati.otf")
PLAY = _pick("Play-Bold.ttf")
JOST = _pick("Jost.ttf")
QLIGHT = _pick("QuicksandVar.ttf")

_cache = {}


def font(path, size):
    k = (path, size)
    if k not in _cache:
        _cache[k] = ImageFont.truetype(path, size)
    return _cache[k]


def vfont(path, size, var):
    k = (path, size, var)
    if k not in _cache:
        f = ImageFont.truetype(path, size)
        try:
            f.set_variation_by_name(var)
        except Exception:
            pass
        _cache[k] = f
    return _cache[k]


def ink_mask(text, f):
    """Rasterise text and return its tight alpha mask (L image)."""
    tmp = Image.new("L", (1400, 240), 0)
    d = ImageDraw.Draw(tmp)
    d.text((40, 40), text, font=f, fill=255)
    bb = tmp.getbbox()
    if not bb:
        return Image.new("L", (1, 1), 0)
    return tmp.crop(bb)


def stamp(img, text, f, color, x, y, anchor="lt", size=None):
    """Paste rasterised text with tight-bbox alignment. anchor: lt ct rt."""
    m = ink_mask(text, f)
    if size:
        m = m.resize(size, Image.LANCZOS)
    w, h = m.size
    if anchor == "ct":
        x = int(round(x - w / 2))
    elif anchor == "rt":
        x = int(round(x - w))
    col = Image.new("RGBA", (w, h), (color[0], color[1], color[2], 0))
    col.putalpha(m)
    img.alpha_composite(col, (int(x), int(y)))
    return w, h


def rounded(draw, box, radius, fill=None, outline=None, width=1):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def circle(draw, cx, cy, r, fill=None, outline=None, width=1):
    draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=fill, outline=outline, width=width)
