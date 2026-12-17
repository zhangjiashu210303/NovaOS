#!/usr/bin/env python3
"""Score a NovaOS Lume screen capture against the official 1920x1080 frame."""
import sys
import numpy as np
from PIL import Image

ROOT = "/workspace/NovaOS"
OFF = ROOT + "/build/lume_official_1920.png"
REGIONS = [
    ("cal1", 2, 0, 298, 142), ("weather", 2, 300, 298, 142),
    ("perf", 2, 450, 298, 142), ("clock", 2, 600, 298, 142),
    ("cal2", 2, 150, 298, 142), ("bigtitle", 310, 0, 299, 142),
    ("almanac", 310, 150, 299, 142), ("todo", 310, 300, 299, 292),
    ("apps", 619, 0, 231, 586), ("s_clock", 858, 7, 142, 121),
    ("s_date", 858, 148, 142, 150), ("s_cal", 858, 308, 142, 141),
    ("s_perf", 858, 458, 142, 141), ("dock", 411, 989, 1158, 84),
    ("island", 899, 0, 126, 8),
]


def main():
    src = sys.argv[1]
    dst = src.rsplit(".", 1)[0] + "_clean.png" if src.endswith(".ppm") else src
    if src.endswith(".ppm"):
        Image.open(src).convert("RGB").save(dst)
    a = np.asarray(Image.open(OFF).convert("RGB")).astype(np.float32)
    b = np.asarray(Image.open(dst).convert("RGB")).astype(np.float32)
    d = np.abs(a - b)
    print("capture: %s  size=%s" % (dst, b.shape[1::-1]))
    print("OVERALL mean abs diff %.3f" % float(d.mean()))
    for n, x, y, w, h in REGIONS:
        aa = a[y:y + h, x:x + w]
        bb = b[y:y + h, x:x + w]
        bias = (bb.mean(axis=(0, 1)) - aa.mean(axis=(0, 1)))
        print("  %-8s %6.2f  bias %s" % (
            n, float(np.abs(aa - bb).mean()), np.round(bias, 1).tolist()))


if __name__ == "__main__":
    main()
