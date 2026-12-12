#!/usr/bin/env bash
# Minimal cross toolchain for NovaOS: Linux host -> x86-64 UEFI PE image.
# No MSVC and no Windows SDK are required.
#
#   clang++  (MSVC codegen/ABI)  -> COFF objects
#   nasm -f win64                -> COFF objects
#   lld-link /subsystem:efi_application -> BOOTX64.EFI
#
# Usage:  tools/cross_build.sh [output.efi]
# Outputs stay in build-cross/ so the source-only `pre` branch stays clean.
set -o pipefail
cd "$(dirname "$0")/.." || exit 1

CXX=${CXX:-clang++}
NASM=${NASM:-nasm}
LINK=${LINK:-lld-link}
OUT=${1:-build-cross/BOOTX64.EFI}
BUILD=build-cross
mkdir -p "$BUILD"

ASMS="entry lowlevel isr wallpaper"
SRCS="main serial format gdt idt paging heap gpu gpu_drv bootfs fs ramfs ui virtio ata ntfs exfat usb audio keyboard mouse power gfx3d tasking wm wifi wifi_crypto wifi_80211 virtio_net icons files settings startmenu d2d1 drv html net shell pe dll teb win32 ring nvp web cpu smp floppy blockdev fat32 iso9660 refs volume taskmgr argus_data argus_render argus ttf"

CFLAGS=(--target=x86_64-pc-windows-msvc -fms-extensions -fms-compatibility
        -std=c++20 -O2 -fno-exceptions -fno-rtti -fno-stack-protector
        -Wno-deprecated-volatile -Wno-unused-value -Ikernel)
LFLAGS=(/nologo /subsystem:efi_application /entry:EfiEntry /machine:x64
        /nodefaultlib /base:0x10000000 /incremental:no /opt:noref)

echo "[1/3] NASM -> COFF"
for f in $ASMS; do
    "$NASM" -f win64 -o "$BUILD/$f.obj" "kernel/$f.asm" || exit 1
done

echo "[2/3] clang++ -> COFF"
for f in $SRCS; do
    "$CXX" "${CFLAGS[@]}" -c -o "$BUILD/$f.obj" "kernel/$f.cpp" \
        > "$BUILD/cc_$f.log" 2>&1 || {
            echo "compile failed: $f"
            sed -n '1,40p' "$BUILD/cc_$f.log"
            exit 1
        }
done

echo "[3/3] lld-link -> EFI application"
OBJS=()
for f in $ASMS $SRCS; do OBJS+=("$BUILD/$f.obj"); done
"$LINK" "${LFLAGS[@]}" "/out:$OUT" "${OBJS[@]}" > "$BUILD/link.log" 2>&1 || {
    echo "link failed:"
    sed -n '1,60p' "$BUILD/link.log"
    exit 1
}
ls -lh "$OUT"
