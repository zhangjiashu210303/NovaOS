#!/usr/bin/env python3
"""Static unslop audit for NovaOS chrome code.

The original unslop skill (Damir Sokolovsky, CC BY 4.0) audits rendered web
screens.  NovaOS cannot be screenshotted in this Linux sandbox, so this script
applies the same signs.md checks to the code that paints the desktop:

  * raw colour literals instead of a design token
  * uppercase labels / greeting copy / exclamation marks
  * emoji as icons
  * excessive specular highlights and coloured glows
  * off-grid spacing values

Usage:
  python3 tools/unslop_check.py            # working tree
  python3 tools/unslop_check.py --ref HEAD # committed version
"""

import argparse
import re
import subprocess
from pathlib import Path

UI_FILES = [
    "kernel/shell.cpp", "kernel/ui.cpp", "kernel/wm.cpp",
    "kernel/startmenu.cpp", "kernel/settings.cpp", "kernel/files.cpp",
    "kernel/glass.h", "kernel/gpu.cpp",
]
# Theme files own the palette; design.h is the token source.
PALETTE_FILES = {"kernel/ui.cpp", "kernel/glass.h", "kernel/settings.cpp"}
# Icon artwork and wallpaper thumbnails are content colours, not slop chrome.
CONTENT_FILES = {"kernel/files.cpp"}
# The bitmap cursor is drawn in black/white on purpose.
CURSOR_LINES = {"kernel/shell.cpp"}

CHECKS = {
    "raw_colour": re.compile(r"GpuColor\(\s*\d+\s*,\s*\d+\s*,\s*\d+\s*\)"),
    "upper_label": re.compile(r'"[A-Z][A-Z0-9 ]{3,}"'),
    "greeting": re.compile(r'"(Welcome|Hello|Hey)[^"\n]*!'),
    "exclaim": re.compile(r'"[^"\n]*![^"\n]*"'),
    "emoji": re.compile(r"[\U0001F300-\U0001FAFF\u2600-\u27BF]"),
    "glow": re.compile(r"glow|Glow|neon|Neon|gradient text", re.I),
    "hot_highlight": re.compile(r"GpuTopHighlight\([^;]*?,\s*(\d{2,3})\s*\)"),
    "offgrid": re.compile(
        r"\b(?:pad|gap|sep|margin|spacing|x|y|w|h|tile|rowH|labelW)\w*\s*=\s*"
        r"(?:g_compact\s*\?\s*)?(?:1[13579]|2[13579]|3[13579])\b"
    ),
}

ALLOWED_UPPER = {
    "CPU", "MEMORY", "DISPLAY", "AUDIO", "STORAGE", "FILESYSTEM",
    "SCHEDULER", "OPEN", "HTTP", "HTML", "CSS", "ACPI", "PCI", "UEFI", "NTFS",
    "EXFAT", "RAM", "WPA", "GOP", "VGA", "SVGA", "DPI", "RGB", "UTF",
    "ASCII", "BIOS", "EFI", "DLL", "EXE", "PE", "CFG", "TXT", "WLAN",
    "LAN", "MAC", "DHCP", "DNS", "TCP", "UDP", "3D",
}


def load(ref: str | None):
    root = Path(__file__).resolve().parent.parent
    out = {}
    for rel in UI_FILES:
        if ref:
            r = subprocess.run(
                ["git", "show", f"{ref}:{rel}"], cwd=root,
                text=True, capture_output=True,
            )
            if r.returncode == 0:
                out[rel] = r.stdout
        else:
            p = root / rel
            if p.exists():
                out[rel] = p.read_text()
    return out


def audit(sources: dict):
    counts = {k: 0 for k in CHECKS}
    details = []
    for rel, text in sources.items():
        lines = text.splitlines()
        for n, line in enumerate(lines, 1):
            stripped = line.strip()
            if stripped.startswith("//") or stripped.startswith("*"):
                continue
            for name, rx in CHECKS.items():
                if name == "raw_colour" and (rel in PALETTE_FILES or rel in CONTENT_FILES):
                    continue
                if name == "raw_colour" and rel in CURSOR_LINES and \
                        ("GpuColor(255, 255, 255)" in line or
                         "GpuColor(0, 0, 0)" in line):
                    continue
                if name == "offgrid" and rel == "kernel/gpu.cpp":
                    continue
                m = rx.search(line)
                if not m:
                    continue
                if name == "upper_label" and m.group(0).strip('"') in ALLOWED_UPPER:
                    continue
                if name == "hot_highlight" and int(m.group(1)) <= 40:
                    continue
                if name == "exclaim" and "!" in m.group(0) and \
                        re.search(r"!=|!/|!\\\\", m.group(0)):
                    continue
                counts[name] += 1
                details.append(f"{rel}:{n} [{name}] {stripped[:100]}")
    return counts, details


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ref", help="git ref to audit instead of the working tree")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    counts, details = audit(load(args.ref))
    total = sum(counts.values())
    label = args.ref or "working tree"
    print(f"unslop audit ({label}): {total} sign(s)")
    for k, v in sorted(counts.items()):
        print(f"  {k:14s} {v}")
    if not args.quiet:
        for line in details[:40]:
            print("   ", line)
        if len(details) > 40:
            print(f"    ... {len(details) - 40} more")
    return 0 if total == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
