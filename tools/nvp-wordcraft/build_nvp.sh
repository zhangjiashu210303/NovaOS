#!/usr/bin/env bash
# One-shot: link the ORIGINAL WordCraft UI runner to a bare-metal NVP image
# and install it into the NovaOS boot ESP, ready to `run WCRAFTV5.NVP`.
#
# Pipeline:
#   1. nvp-sys bridge (real build-std std -> NVP ABI v4)  [already a crate]
#   2. runner-nvp links wordcraft-ui-egui (438k lines, unmodified) to hermit ELF
#   3. mknvp_elf.py wraps ELF -> NVP v5 (magic NVOSPRG\x01, TLS + no PE)
#   4. install into esp/NOVAOS + PROGRAMS.LST
set -euo pipefail
WC=/workspace/wordcraft-src
NOVA=/workspace/NovaOS
ELF="$WC/target/x86_64-unknown-hermit/release/runner-nvp"
NVP="$NOVA/build-nvp/WCRAFTV5.NVP"

echo "== [1/3] link runner =="
cd "$WC"
export RUSTFLAGS="-C link-arg=-T$WC/runner-nvp/link.ld -C link-arg=--build-id=none -C link-arg=-znostart-stop-gc -C relocation-model=pic -C code-model=small -C no-redzone=yes"
# Embed the original WordCraft's Simplified-Chinese catalogs via its native
# i18n build hook (storytold/craft-i18n at the SHA in craft-i18n.rev).
export CRAFT_I18N_DIR="$WC/vendor/craft-i18n"
# A release build MUST embed the catalogs; fail loudly instead of silently
# shipping an English-only runner when the hook is missed.
export CRAFT_I18N_REQUIRED=1
# Force ui-egui's build script to regenerate craft_i18n.rs: cargo caches the
# OUT_DIR by feature set, and a stale empty catalog (no CRAFT_I18N_DIR from an
# earlier build) otherwise survives and links an English-only interface.
find "$WC/target/x86_64-unknown-hermit/release/build" -maxdepth 1 \
     -type d -name 'wordcraft-ui-egui-*' -exec rm -rf {} + 2>/dev/null || true
touch "$WC/crates/ui-egui/build.rs" "$WC/crates/ui-egui/src/i18n.rs"
cargo +nightly build -p runner-nvp --bin runner-nvp --release

echo "== [2/3] wrap ELF -> NVP v4 =="
file "$ELF"
python3 "$NOVA/tools/mknvp_elf.py" "$ELF" "$NVP" wordcraft-v6 6

echo "== [3/3] install into ESP =="
cp -f "$NVP" "$NOVA/esp/NOVAOS/WCRAFTV5.NVP"
grep -q "WCRAFTV5.NVP" "$NOVA/esp/NOVAOS/PROGRAMS.LST" || printf "WCRAFTV5.NVP\n" >> "$NOVA/esp/NOVAOS/PROGRAMS.LST"
ls -la "$NOVA/esp/NOVAOS/WCRAFTV5.NVP"
echo "== done: run WCRAFTV5.NVP =="
