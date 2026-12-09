#!/usr/bin/env python3
"""Rasterise the REAL storytold/wordcraft SVG icons into Rust RGBA8888 arrays
for the NovaOS NVP word processor's `draw_icon` primitive."""
import os, sys, re
import cairosvg

SRC = "/workspace/wordcraft-src/crates/ui-egui/icons"
OUT = "/workspace/NovaOS/programs/rust-office/src/icons_data.rs"

# (rust_name, svg_file, accent_hex or None)
ICONS = [
    ("save", "save", None), ("undo", "undo", None), ("redo", "redo", None),
    ("paste", "paste", "1E6FD9"), ("cut", "cut", None), ("copy", "copy", None),
    ("painter", "painter", None), ("eraser", "eraser", None),
    ("bold", "bold", None), ("italic", "italic", None), ("underline", "underline", None),
    ("strike", "strike", None), ("fontcolor", "fontcolor", "1E6FD9"),
    ("highlight", "highlight", None), ("alignLeft", "alignLeft", None),
    ("alignCenter", "alignCenter", None), ("alignRight", "alignRight", None),
    ("align", "align", None), ("bullets", "bullets", "1E6FD9"),
    ("numbering", "numbering", None), ("outdent", "outdent", None), ("indent", "indent", None),
    ("lineSpacing", "lineSpacing", None), ("table", "table", None),
    ("picture", "picture", "1E6FD9"), ("shapes", "shapes", None), ("bookmark", "bookmark", None),
    ("header", "header", None), ("footer", "footer", None), ("margins", "margins", None),
    ("orientation", "orientation", None), ("fitOnePage", "fitOnePage", None),
    ("toc", "toc", None), ("footnote", "footnote", None), ("citation", "citation", None),
    ("sources", "sources", None), ("spelling", "spelling", None), ("wordCount", "wordCount", None),
    ("newComment", "newComment", None), ("readMode", "readMode", None),
    ("printLayout", "printLayout", None), ("webLayout", "webLayout", None),
    ("draft", "draft", None), ("ruler", "ruler", None), ("zoom", "zoom", None),
    ("themes", "themes", None), ("colors", "colors", None), ("fonts", "fonts", None),
    ("pageColor", "pageColor", None), ("pen", "pen", None), ("replay", "replay", None),
    ("coverPage", "coverPage", None), ("pageBreak", "pageBreak", None),
    ("researcher", "researcher", None), ("translate", "translate", None),
    ("accessibility", "accessibility", None), ("focus", "focus", None),
]

S = 16  # raster side

def raster(path, accent):
    svg = open(path, "rb").read()
    # wordcraft icons use fill="currentColor" / stroke="currentColor":
    # resolve to the light-theme icon colour (quantize enforces it anyway).
    txt = svg.decode("utf-8", "replace")
    txt = txt.replace("currentColor", "#424242")
    # keep the real accent blue where present; normalise it to our accent.
    if accent:
        txt = re.sub(r"#[0-9A-Fa-f]{6}", lambda m: m.group(0).upper(), txt)
    png = cairosvg.svg2png(bytestring=txt.encode(), output_width=S, output_height=S)
    # PIL -> RGBA
    from PIL import Image
    import io
    im = Image.open(io.BytesIO(png)).convert("RGBA")
    return list(im.getdata())

def quantize(rgba):
    # WordCraft LIGHT theme (theme/legacy.rs Tokens::light):
    #   icon   = 0x424242 (dark grey) on light ribbon
    #   accent = APP_COLOR = 0x3B5BDB
    # Emit 0xAARRGGBB; NVP GpuDrawIcon reads c>>24 alpha, c&0xFFFFFF rgb.
    out = []
    for r, g, b, a in rgba:
        if a < 8:
            out.append(0)
            continue
        # accent-blue detection (r low, g mid, b high)
        if b > 140 and g > 70 and r < 120 and b > r + 30:
            out.append((a << 24) | 0x3B5BDB)   # real WordCraft APP_COLOR
        else:
            out.append((a << 24) | 0x424242)   # real WordCraft icon colour
    return out

lines = []
lines.append("//! Auto-generated from the REAL storytold/wordcraft SVG icon set")
lines.append("//! (`crates/ui-egui/icons/*.svg`), rasterised to 16x16 RGBA8888.")
lines.append("//! NVP `draw_icon(x, y, size, px, w, h)` samples these directly.\n")

for rust_name, svg_name, accent in ICONS:
    p = os.path.join(SRC, svg_name + ".svg")
    if not os.path.exists(p):
        print("skip missing", svg_name, file=sys.stderr)
        continue
    px = quantize(raster(p, accent))
    lines.append(f"pub static {rust_name}: [u32; {S*S}] = [")
    for row in range(S):
        chunk = px[row*S:(row+1)*S]
        lines.append("    " + ",".join(f"0x{v:08X}" for v in chunk) + ",")
    lines.append("];\n")

open(OUT, "w").write("\n".join(lines))
print("wrote", OUT, "icons:", len([l for l in lines if l.startswith("pub static")]))
