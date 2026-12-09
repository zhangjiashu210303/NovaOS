#!/usr/bin/env bash
# Build the bundled NovaOS Native Program examples (.NVP).
# Requires nasm and python3.  Output goes to build-nvp/ (not committed).
set -e
cd "$(dirname "$0")/.." || exit 1

mkdir -p build-nvp

for src in programs/*.asm; do
    [ -e "$src" ] || continue
    base=$(basename "$src" .asm)
    upper=$(echo "$base" | tr '[:lower:]' '[:upper:]')
    nasm -f bin -o "build-nvp/$base.bin" "$src"
    python3 tools/mknvp.py "build-nvp/$base.bin" "build-nvp/$upper.NVP" "$upper"
done

echo "Built NVP images in build-nvp/"
ls -l build-nvp/*.NVP
