#!/usr/bin/env bash
# One-shot: link the ORIGINAL WordCraft UI runner to a bare-metal NVP image
# and install it into the NovaOS boot ESP, ready to `run WCRAFTV4.NVP`.
#
# Pipeline:
#   1. nvp-sys bridge (real build-std std -> NVP ABI v4)  [already a crate]
#   2. runner-nvp links wordcraft-ui-egui (438k lines, unmodified) to hermit ELF
#   3. mknvp_elf.py wraps ELF -> NVP v4 (magic NVOSPRG\x01, no PE)
#   4. install into esp/NOVAOS + PROGRAMS.LST
set -euo pipefail
WC=/workspace/wordcraft-src
NOVA=/workspace/NovaOS
ELF="$WC/target/x86_64-unknown-hermit/release/runner-nvp"
NVP="$NOVA/build-nvp/WCRAFTV4.NVP"

echo "== [1/3] link runner =="
cd "$WC"
export RUSTFLAGS="-C link-arg=-T$WC/runner-nvp/link.ld -C link-arg=--build-id=none -C link-arg=-znostart-stop-gc -C relocation-model=pic -C code-model=small -C no-redzone=yes"
cargo +nightly build -p runner-nvp --bin runner-nvp --release

echo "== [2/3] wrap ELF -> NVP v4 =="
file "$ELF"
python3 "$NOVA/tools/mknvp_elf.py" "$ELF" "$NVP" wordcraft-v4 4

echo "== [3/3] install into ESP =="
cp -f "$NVP" "$NOVA/esp/NOVAOS/WCRAFTV4.NVP"
grep -q "WCRAFTV4.NVP" "$NOVA/esp/NOVAOS/PROGRAMS.LST" || printf "WCRAFTV4.NVP\n" >> "$NOVA/esp/NOVAOS/PROGRAMS.LST"
ls -la "$NOVA/esp/NOVAOS/WCRAFTV4.NVP"
echo "== done: run WCRAFTV4.NVP =="
