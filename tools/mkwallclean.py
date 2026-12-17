#!/usr/bin/env python3
"""Build the base 1920x1080 Lume wallpaper backing bitmap.

The wallpaper is the official showcase frame everywhere the Lume widgets do
NOT cover it (outer frame, gaps between panes, area under the widget grid).
Only the strictly rounded widget rectangles -- the pixels that the NovaOS
renderer paints itself with its real-time liquid glass -- are filled with an
estimated background, so the glass always sits on a plausible backdrop instead
of a hole in the picture.

Pipeline (all steps are plain Python, results are checked in):

  1. tools/mkwallclean.py    -> base hide-behind-UI wallpaper
  2. tools/calib_wall.py     -> refines the hidden backdrop against the real
                                NovaOS glass render (run it after a capture,
                                a few iterations converge)
  3. tools/genwallpaper.py   -> kernel/wallpaper.bin (RGB565) + wallpaper.asm
"""
import os
import numpy as np
import cv2
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "assets", "wallpapers", "lume-official-1920.png")
RECON = os.path.join(ROOT, "build", "wall_recon_full2.png")
OUT = os.path.join(ROOT, "assets", "wallpapers", "lume-official-clean.png")

# (x, y, w, h, radius) -- must match kernel/lume_widgets.cpp layout constants.
CARDS = [
    # column 1 (x=2, w=298)
    (2, 0, 298, 142, 14),
    (2, 150, 298, 142, 14),
    (2, 300, 298, 142, 14),
    (2, 450, 298, 142, 14),
    (2, 600, 298, 142, 14),
    # column 2 (x=310, w=299)
    (310, 0, 299, 142, 14),
    (310, 150, 299, 142, 14),
    (310, 300, 299, 292, 14),
    # app strip (x=619, w=231, h=586)
    (619, 0, 231, 586, 14),
    # status column (x=858, w=142)
    (858, 7, 142, 121, 20),
    (858, 148, 142, 150, 20),
    (858, 308, 142, 141, 14),
    (858, 458, 142, 141, 18),
    # dock capsule + dynamic island (drawn by kernel/shell.cpp, not wallpaper)
    (411, 989, 1158, 84, 42),
    (899, 0, 126, 8, 3),
]


def textured_backdrop(off):
    """Mirror the visible forest upward into the covered panes and blur it so
    the glass sits on a plausible (dark, textured) scene instead of a flat
    fill.  Only forest pixels below the panes are used as the source."""
    H, W, _ = off.shape
    fill = off.copy()

    def band(x0, x1, yb, srctop, srcbot):
        for y in range(0, yb):
            sy = yb + (yb - y) + 2
            while sy > srcbot:
                sy = srcbot - (sy - srcbot)
                if sy < srctop:
                    sy = srctop + (srctop - sy)
            sy = max(srctop, min(H - 1, int(round(sy))))
            fill[y, x0:x1] = off[sy, x0:x1]

    band(0, 616, 746, 752, 985)
    band(616, 853, 590, 596, 985)
    band(853, 1004, 606, 612, 985)
    return cv2.GaussianBlur(fill, (0, 0), 9)


def main():
    src = np.asarray(Image.open(SRC).convert("RGB")).astype(np.float32)
    H, W, _ = src.shape
    fill = textured_backdrop(src)
    mask = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(mask)
    for x, y, w, h, r in CARDS:
        d.rounded_rectangle([x, y, x + w - 1, y + h - 1], radius=r, fill=255)
    # Dark panes look best over the textured (mirrored+blurred) forest; the
    # bright frosted panes keep the smooth harmonic fill.
    SMOOTH = [(2, 0, 298, 142, 14), (2, 600, 298, 142, 14), (310, 0, 299, 142, 14),
              (619, 0, 231, 586, 14), (858, 7, 142, 121, 20), (858, 148, 142, 150, 20)]
    smask = Image.new("L", (W, H), 0)
    sd = ImageDraw.Draw(smask)
    for x, y, w, h, r in SMOOTH:
        sd.rounded_rectangle([x, y, x + w - 1, y + h - 1], radius=r, fill=255)
    sm = np.asarray(smask) > 0
    if os.path.exists(RECON):
        recon = np.asarray(Image.open(RECON).convert("RGB")).astype(np.float32)
        if recon.shape != src.shape:
            recon = cv2.resize(recon, (W, H), interpolation=cv2.INTER_LANCZOS4)
    else:
        # No cached harmonic fill: compute it now from the visible wallpaper.
        import sys
        sys.path.insert(0, ROOT + "/tools")
        from reconstruct_wallpaper import harmonic
        hm = np.zeros((H, W), dtype=bool)
        for x, y, w, h, r in CARDS:
            hm[y:y + h, x:x + w] = True
        recon = harmonic(src, hm)
    out = src.copy()
    fill_m = (np.asarray(mask) > 0) & ~sm
    out[fill_m] = fill[fill_m]
    out[sm] = recon[sm]
    Image.fromarray(np.clip(out + 0.5, 0, 255).astype(np.uint8)).save(OUT)
    print("wrote", OUT)


if __name__ == "__main__":
    main()
