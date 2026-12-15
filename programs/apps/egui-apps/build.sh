#!/usr/bin/env bash
# Build ARGUSUI.EXE (Argus task manager, egui port) as a NovaOS PE32+ and
# deploy it to ../../../esp/NOVAOS/ARGUSUI.EXE.
#
# Requires: rustup toolchain 1.100.0 with x86_64-pc-windows-msvc target,
#           lld-link, llvm-dlltool.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
cd "$HERE"

echo "[1/3] generating import libs from .def"
bash libs/gen.sh

echo "[2/3] cross-compiling PE32+ (x86_64-pc-windows-msvc)"
cargo +1.100.0 build --release --target x86_64-pc-windows-msvc \
    --bin ARGUSUI --features novaos_pe

echo "[3/3] deploying to esp/NOVAOS"
DEST="$HERE/../../../esp/NOVAOS/ARGUSUI.EXE"
cp target/x86_64-pc-windows-msvc/release/ARGUSUI.exe "$DEST"
grep -q '^ARGUSUI.EXE$' "$HERE/../../../esp/NOVAOS/PROGRAMS.LST" \
    || echo 'ARGUSUI.EXE' >> "$HERE/../../../esp/NOVAOS/PROGRAMS.LST"
echo "done -> $DEST ($(stat -c%s "$DEST") bytes)"
