#!/usr/bin/env python3
"""Verify that the two build scripts compile and link the same kernel sources.

build.bat (Windows / VsDevCmd) and tools/build.sh (MSYS2 / direct MSVC paths)
each carry a hand-maintained source list.  They drifted once already: build.bat
was missing exfat.cpp, usb.cpp and wifi_crypto.cpp, which produced LNK2019 for
ExfatReady, UsbInitDriver, WpaPsk and HexKey.

This script fails (exit 1) when the lists disagree, when the link line does not
cover the compile list, or when a kernel/*.cpp file is compiled by neither
script.  Run it from anywhere: paths are resolved relative to the repository.

Usage:
    python3 tools/check_sources.py [--strict]

--strict also turns "not referenced by any script" warnings into failures.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
KERNEL = ROOT / "kernel"


def read(path: pathlib.Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except FileNotFoundError:
        sys.exit(f"missing file: {path}")


def bat_sources(text: str) -> tuple[set[str], set[str]]:
    m = re.search(r'set\s+"?SRCS=([^"\r\n]+)"?', text)
    if not m:
        sys.exit("build.bat: SRCS= line not found")
    srcs = {tok.strip() for tok in m.group(1).split() if tok.strip()}

    m = re.search(r'^link\s+(.*)$', text, re.MULTILINE | re.IGNORECASE)
    if not m:
        sys.exit("build.bat: link line not found")
    objs = set()
    for tok in m.group(1).split():
        if "\\" in tok and tok.lower().endswith(".obj"):
            objs.add(tok.rsplit("\\", 1)[1][:-4])
    return srcs, objs


def sh_sources(text: str) -> tuple[set[str], set[str]]:
    m = re.search(r'^SRCS="([^"]*)"', text, re.MULTILINE)
    if not m:
        sys.exit("tools/build.sh: SRCS= line not found")
    srcs = {f"{tok.strip()}.cpp" for tok in m.group(1).split() if tok.strip()}

    m = re.search(r'^ASMS="([^"]*)"', text, re.MULTILINE)
    asms = {f"{tok.strip()}.asm" for tok in (m.group(1).split() if m else []) if tok.strip()}
    return srcs, asms


def bat_asms(text: str) -> set[str]:
    m = re.search(r'set\s+"?ASMS=([^"\r\n]+)"?', text)
    if not m:
        return set()
    return {tok.strip() for tok in m.group(1).split() if tok.strip()}


def link_objects_from_sh(text: str) -> set[str]:
    """build.sh links $BUILD/*.obj through a glob or an explicit list."""
    m = re.search(r'^LINKOBJ=.*$', text, re.MULTILINE)
    if m:
        return {p[:-4] for p in re.findall(r"([\w.-]+)\.obj", m.group(0))}
    # Fall back: every obj produced by the compile loop is linked.
    return set()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--strict", action="store_true")
    args = ap.parse_args()

    bat_text = read(ROOT / "build.bat")
    sh_text = read(ROOT / "tools" / "build.sh")

    bat_srcs, bat_objs = bat_sources(bat_text)
    sh_srcs, sh_asms = sh_sources(sh_text)

    kernel_cpp = {p.name for p in KERNEL.glob("*.cpp")}
    problems: list[str] = []
    warnings: list[str] = []

    only_bat = sorted(bat_srcs - sh_srcs)
    only_sh = sorted(sh_srcs - bat_srcs)
    if only_bat:
        problems.append("compiled by build.bat but not build.sh: " + ", ".join(only_bat))
    if only_sh:
        problems.append("compiled by build.sh but not build.bat: " + ", ".join(only_sh))

    # The MSVC link line must include every object the compile loop produces.
    missing_objs = sorted({s[:-4] for s in bat_srcs} - bat_objs)
    if missing_objs:
        problems.append("build.bat link line is missing: " + ", ".join(
            f"build\\{o}.obj" for o in missing_objs))

    unknown = sorted((bat_srcs | sh_srcs) - kernel_cpp)
    if unknown:
        problems.append("listed in a build script but not present in kernel/: " +
                        ", ".join(unknown))

    orphans = sorted(kernel_cpp - bat_srcs - sh_srcs)
    if orphans:
        warnings.append("kernel/*.cpp compiled by neither script: " + ", ".join(orphans))

    bat_a = bat_asms(bat_text)
    if bat_a != sh_asms:
        problems.append("assembly lists differ: build.bat=" + ",".join(sorted(bat_a)) +
                        " build.sh=" + ",".join(sorted(sh_asms)))

    print(f"kernel sources: {len(kernel_cpp)}")
    print(f"build.bat: {len(bat_srcs)} cpp  build.sh: {len(sh_srcs)} cpp")
    for w in warnings:
        print("warning:", w)
    for p in problems:
        print("error:", p)

    if problems:
        return 1
    if warnings and args.strict:
        return 1
    print("ok: build scripts agree")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
