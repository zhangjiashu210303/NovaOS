#!/usr/bin/env python3
"""Build the ESP-root system font `float.ttf` from a Noto Sans SC variable font.

Why: the NovaOS TTF rasteriser reads TrueType `glyf` outlines and does *not*
apply `gvar` deltas.  A variable font's baked-in default instance is often
`wght=100` (Thin): stems are ~35/1000 em wide, which collapse to sub-pixel and
vanish at UI sizes (12px).  Baking a `wght=400` (Regular) instance into `glyf`
gives normal stem weights and crisp text at any size.

Usage:
    python3 make_float_regular.py /path/to/NotoSansSC-Variable.ttf
    python3 make_float_regular.py                 # auto-detect common locations

Output (both copies used by QEMU/ESP layouts):
    esp/float.ttf
    esp/NOVAOS/float.ttf

Requirements: fonttools>=4.40  (pip install fonttools)
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
NOVA = os.path.abspath(os.path.join(HERE, "..", ".."))


def find_source(explicit):
    if explicit:
        return explicit
    candidates = [
        os.environ.get("FLOAT_TTF_SRC", ""),
        "/tmp/fontsrc/float.ttf",
        os.path.join(NOVA, "esp", "float.ttf"),
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    ]
    for c in candidates:
        if c and os.path.isfile(c) and os.path.getsize(c) > 100_000:
            return c
    return None


def main():
    src = find_source(sys.argv[1] if len(sys.argv) > 1 else None)
    if not src:
        sys.exit("no source variable font found; pass a Noto Sans SC TTF path")

    # Avoid the /tmp `inspect.py` that shadows the stdlib when cwd is /tmp.
    sys.path = [p for p in sys.path if p not in ("", "/tmp")]
    from fontTools.ttLib import TTFont
    from fontTools.varLib.instancer import instantiateVariableFont

    font = TTFont(src)
    has_fvar = "fvar" in font
    if has_fvar:
        wght = next((a for a in font["fvar"].axes if a.axisTag == "wght"), None)
        if wght:
            # Pin to Regular, clamped to the font's own axis range.
            target = min(max(400.0, wght.minValue), wght.maxValue)
            print(f"instancing wght={target:g} (was default={wght.defaultValue:g})")
            font = instantiateVariableFont(font, {"wght": target}, inplace=True, optimize=True)
        else:
            print("no wght axis; using font as-is")
    else:
        print("static font; copying glyf outlines as-is")

    for out in (os.path.join(NOVA, "esp", "float.ttf"),
                os.path.join(NOVA, "esp", "NOVAOS", "float.ttf")):
        os.makedirs(os.path.dirname(out), exist_ok=True)
        font.save(out)
        print(f"wrote {out} ({os.path.getsize(out)} bytes)")


if __name__ == "__main__":
    main()
