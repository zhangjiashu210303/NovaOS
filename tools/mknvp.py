#!/usr/bin/env python3
"""Wrap a raw x86-64 image into a NovaOS Native Program (.NVP).

On-disk layout, little-endian (see kernel/nvp.h):

    0x00   8   magic        b'NVOSPRG\\x01'   (not MZ, not PE)
    0x08   4   headerSize   64
    0x0c   4   abiVersion   1
    0x10   4   entryOff     entry offset from image base
    0x14   4   imageSize    bytes after the header
    0x18   4   memSize      bytes to reserve (image + .bss), 16-byte aligned
    0x1c   4   flags        0
    0x20   8   reserved     0
    0x28  24   name         NUL padded
    0x40  ..   image

Usage:
    mknvp.py <input.bin> <output.nvp> [name] [--entry OFFSET] [--bss BYTES]
"""
import os
import struct
import sys

MAGIC = b"NVOSPRG\x01"
HDR = 64


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__.strip())
        return 1

    src, dst = sys.argv[1], sys.argv[2]
    name = os.path.basename(dst).upper()
    entry = 0
    bss = 0

    rest = sys.argv[3:]
    i = 0
    while i < len(rest):
        a = rest[i]
        if a == "--entry" and i + 1 < len(rest):
            entry = int(rest[i + 1], 0)
            i += 2
        elif a == "--bss" and i + 1 < len(rest):
            bss = int(rest[i + 1], 0)
            i += 2
        else:
            name = a
            i += 1

    raw = open(src, "rb").read()
    image = len(raw)
    mem = (image + bss + 15) & ~15
    if mem == 0:
        mem = 16
    if entry >= mem:
        print(f"mknvp: entry 0x{entry:x} outside mem 0x{mem:x}")
        return 1

    nm = name.encode("ascii", "replace")[:23].ljust(24, b"\x00")
    hdr = MAGIC + struct.pack("<IIIIIIQ", HDR, 1, entry, image, mem, 0, 0) + nm
    assert len(hdr) == HDR, len(hdr)

    with open(dst, "wb") as f:
        f.write(hdr + raw)

    print(f"mknvp: {dst}  image={image}B mem={mem}B "
          f"entry=+0x{entry:x} name={name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
