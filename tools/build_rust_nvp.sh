#!/usr/bin/env bash
# Build the Rust NVP programs.
#
# Rust compiles to a linked ELF64 for x86_64-unknown-none; mknvp_elf.py strips
# it to a flat image and prepends the NVP header.  The result is a .NVP file:
# no PE, no imports, no Win32.
set -euo pipefail

cd "$(dirname "$0")/.."
root="$PWD"
out="$root/build-nvp"
mkdir -p "$out"

export PATH="$HOME/.cargo/bin:$PATH"

if ! rustup target list --installed 2>/dev/null | grep -q x86_64-unknown-none; then
    echo "installing rust target x86_64-unknown-none"
    rustup target add x86_64-unknown-none
fi

build_one() {
    local dir="$1" name="$2" outname="$3" features="${4:-}"
    echo "=== rust: $dir -> $outname ==="
    if [ -n "$features" ]; then
        ( cd "$root/programs/$dir" && cargo build --release --quiet --features "$features" )
    else
        ( cd "$root/programs/$dir" && cargo build --release --quiet )
    fi
    local elf="$root/programs/$dir/target/x86_64-unknown-none/release/$name"
    if [ ! -f "$elf" ]; then
        echo "missing ELF: $elf" >&2
        exit 1
    fi
    python3 "$root/tools/mknvp_elf.py" "$elf" "$out/$outname" "$name"
}

build_one rust-browser nova-browser BROWSER.NVP
build_one rust-office  nova-wordcraft WCRAFT.NVP
build_one rust-hello   nova-hello   RHELLO.NVP
build_one std-demo     nova-stddemo  STDDemo.NVP

# Fault-injection images: one crash mode each, with 8.3 file names so the
# FAT boot volume can address them directly.
build_one rust-crash rust-crash CNULL.NVP null
build_one rust-crash rust-crash CDIV0.NVP div0
build_one rust-crash rust-crash CUD2.NVP  ud2
build_one rust-crash rust-crash CSTK.NVP  stack
build_one rust-crash rust-crash CGDT.NVP  gp

echo
echo "NVP images in $out:"
ls -l "$out"/*.NVP
