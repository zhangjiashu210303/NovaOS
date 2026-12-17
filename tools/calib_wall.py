#!/usr/bin/env python3
"""Calibrate the hidden wallpaper under the Lume glass cards.

The official show-case frame is a composite of the wallpaper and the Liquid
Glass cards.  We keep the official pixels wherever nothing covers the desktop
and only *estimate* the wallpaper hidden behind each card.  This tool refines
that estimate so that the NovaOS software glass pipeline reproduces the
official card backdrop: it compares the low frequencies of the official frame
with our own real render and nudges the hidden backdrop by the residual over
the glass gain (1 - alpha).

Text / icon pixels are masked out before the comparison, so only the glass
backdrop drives the correction.
"""
import os
import sys
import numpy as np
import cv2
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OFF = os.path.join(ROOT, "build", "lume_official_1920.png")
MINE = os.path.join(ROOT, "build", "lume_render_cur.png")
CLEAN = os.path.join(ROOT, "assets", "wallpapers", "lume-official-clean.png")

# Must mirror kernel/lume_widgets.cpp (glass_card tint / alpha) and the dock in
# kernel/shell.cpp.
CARDS = [
    ("cal1",     2,   0, 298, 142, 14, (60, 106, 140),  120),
    ("weather",  2, 150, 298, 142, 14, (32, 71, 101),   145),
    ("perf",     2, 300, 298, 142, 14, (11, 47, 77),    145),
    ("cal2",     2, 450, 298, 142, 14, (8, 42, 75),     150),
    ("clock",    2, 600, 298, 142, 14, (1, 17, 51),     150),
    ("bigtitle", 310,   0, 299, 142, 14, (89, 135, 164),  115),
    ("almanac",  310, 150, 299, 142, 14, (41, 82, 111),   140),
    ("todo",     310, 300, 299, 292, 14, (23, 61, 87),    140),
    ("apps",     619,   0, 231, 586, 14, (25, 76, 108),    38),
    ("s_clock",  858,   7, 142, 121, 20, (245, 241, 234),  80),
    ("s_date",   858, 148, 142, 150, 20, (180, 198, 203),  89),
    ("s_cal",    858, 308, 142, 141, 14, (56, 100, 129),  115),
    ("s_perf",   858, 458, 142, 141, 18, (22, 65, 96),    128),
    ("dock",     411, 989, 1158, 84, 42, (5, 14, 25),     112),
]


def rrect_mask(w, h, r, inset=0.0):
    """1 inside the rounded rectangle shrunk by `inset` px."""
    m = np.zeros((h, w), np.float32)
    yy, xx = np.mgrid[0:h, 0:w]
    x0, y0, x1, y1 = inset + 0.5, inset + 0.5, w - 0.5 - inset, h - 0.5 - inset
    dx = np.maximum(np.maximum(x0 + r - xx, xx - (x1 - r)), 0)
    dy = np.maximum(np.maximum(y0 + r - yy, yy - (y1 - r)), 0)
    inside = (dx * dx + dy * dy) <= r * r
    box = (xx >= x0) & (xx <= x1) & (yy >= y0) & (yy <= y1)
    m[inside & box] = 1.0
    return m


def masked_smooth(field, w, sigma, floor=0.5):
    """Weighted blur of `field`.  `floor` keeps the normaliser sane where the
    mask is empty (card borders); those spots converge over iterations instead
    of blowing up into a dark halo."""
    num = cv2.GaussianBlur(field * w[:, :, None], (0, 0), sigma)
    den = cv2.GaussianBlur(w, (0, 0), sigma)
    return num / np.maximum(den, floor)[:, :, None]


def main():
    mine_path = sys.argv[1] if len(sys.argv) > 1 else MINE
    strength = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0
    off = np.asarray(Image.open(OFF).convert("RGB")).astype(np.float32)
    mine = np.asarray(Image.open(mine_path).convert("RGB")).astype(np.float32)
    clean = np.asarray(Image.open(CLEAN).convert("RGB")).astype(np.float32)

    def hf(img):  # local contrast -> text / glyph / ring detector
        g = cv2.GaussianBlur(img, (0, 0), 6)
        return np.abs(img - g).max(axis=2)

    hf_off = hf(off)
    hf_mine = hf(mine)

    for name, x, y, w, h, r, tint, alpha in CARDS:
        gain = 1.0 - alpha / 255.0
        T = off[y:y + h, x:x + w]
        R = mine[y:y + h, x:x + w]
        m = rrect_mask(w, h, r, inset=0)
        wgt = m * ((hf_off[y:y + h, x:x + w] < 14) &
                   (hf_mine[y:y + h, x:x + w] < 14)).astype(np.float32)
        diff = T - R
        corr = np.clip(masked_smooth(diff, wgt, 11.0) * strength, -40, 40)
        cur = clean[y:y + h, x:x + w]
        new = np.clip(cur + corr / gain, 0, 255)
        clean[y:y + h, x:x + w] = np.where(m[:, :, None] > 0, new, cur)
        print("%-8s |diff| %.2f  |corr| %.2f  bg %s -> %s" % (
            name, float(np.abs(diff[m > 0]).mean()), float(np.abs(corr[m > 0]).mean()),
            np.round(cur[m > 0].mean(axis=0)).tolist(),
            np.round(new[m > 0].mean(axis=0)).tolist()))

    # Dynamic island: the pill hides rows 0..6; its backdrop is the visible row
    # just below it (the island is drawn by the kernel, not the glass shader).
    clean[0:7, 898:1026] = off[7:8, 898:1026]

    Image.fromarray(np.clip(clean + 0.5, 0, 255).astype(np.uint8), "RGB").save(CLEAN)
    print("wrote", CLEAN)


if __name__ == "__main__":
    main()
