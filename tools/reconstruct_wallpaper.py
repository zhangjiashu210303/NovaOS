#!/usr/bin/env python3
"""Reconstruct the clean 1920x1080 Lume wallpaper behind the UI panels.

Visible pixels outside the widget rectangles are kept exactly as in the
official showcase frame; the covered rectangles are filled with a harmonic
(Laplace) interpolation from the surrounding visible wallpaper, which
preserves the vertical mist/forest luminance gradient.
"""
import os
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "assets", "wallpapers", "lume-official-1920.png")
OUT = os.path.join(ROOT, "assets", "wallpapers", "lume-official-clean.png")

# Panel rectangles (x0, y0, x1, y1), exclusive right/bottom, slight padding.
RECTS = [
    (0, 0, 305, 746), (305, 0, 614, 596),
    (615, 0, 850, 590), (856, 0, 1001, 604),
    (405, 982, 1578, 1080), (892, 0, 1032, 16),
]


def harmonic(img, mask):
    """Return `img` with `mask` filled by a harmonic (Laplace) interpolation."""
    H, W, _ = img.shape
    out = img.copy()
    for y in range(H):
        row_mask = mask[y]
        if not row_mask.any():
            continue
        xs = np.arange(W)
        good = ~row_mask
        if not good.any():
            continue
        for ch in range(3):
            out[y, row_mask, ch] = np.interp(xs[row_mask], xs[good], img[y, good, ch])

    # Jacobi relaxation of the masked interior toward a harmonic fill.
    for _ in range(600):
        up = np.vstack((out[0:1], out[:-1]))
        dn = np.vstack((out[1:], out[-1:]))
        lf = np.hstack((out[:, 0:1], out[:, :-1]))
        rt = np.hstack((out[:, 1:], out[:, -1:]))
        avg = (up + dn + lf + rt) * 0.25
        out[mask] = avg[mask]

    return out


def main():
    img = np.asarray(Image.open(SRC).convert("RGB")).astype(np.float32)
    H, W, _ = img.shape
    mask = np.zeros((H, W), dtype=bool)
    for x0, y0, x1, y1 in RECTS:
        mask[y0:y1, x0:x1] = True
    out = harmonic(img, mask)
    res = np.clip(out + 0.5, 0, 255).astype(np.uint8)
    Image.fromarray(res).save(OUT)
    print("wrote", OUT)


if __name__ == "__main__":
    main()
