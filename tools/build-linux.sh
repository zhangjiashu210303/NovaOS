#!/usr/bin/env bash
# Cross-build NovaOS BOOTX64.EFI on Linux with clang + nasm + lld-link.
# Mirrors kernel/build.bat (MSVC) closely enough for QEMU validation.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OUT="${OUT:-build-linux}"
mkdir -p "$OUT" esp/EFI/BOOT

SRCS="main serial format gdt idt paging heap gpu gpu_drv gl vk bootfs fs ramfs ui virtio ata ntfs exfat fat32 audio keyboard mouse power gfx3d tasking wm wifi icons files settings startmenu d2d1 drv html net media shell pe nvp dll mod boot panic subsys lume_widgets launchpad lume_pixel teb win32 wifi_crypto usb"
ASMS="entry lowlevel isr wallpaper wallpaper888 lume_ui lume_ui_mask lume_materials"

CFLAGS=(--target=x86_64-pc-windows-msvc -fms-extensions -fms-compatibility
  -std=c++20 -O3 -fvectorize -fslp-vectorize -ffreestanding -fno-exceptions -fno-rtti
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables
  -D_CRT_SECURE_NO_WARNINGS -Wno-everything -c)

ASFLAGS=(-f win64)

echo "[1/3] assembling"
for f in $ASMS; do
  nasm "${ASFLAGS[@]}" -o "$OUT/$f.obj" "kernel/$f.asm"
done

echo "[2/3] compiling"
for f in $SRCS; do
  clang "${CFLAGS[@]}" "kernel/$f.cpp" -o "$OUT/$f.obj" &
done
wait

echo "[3/3] linking"
OBJS=()
for f in $ASMS $SRCS; do OBJS+=("$OUT/$f.obj"); done
lld-link /nologo /SUBSYSTEM:EFI_APPLICATION /ENTRY:EfiEntry /MACHINE:X64 \
  /NODEFAULTLIB /BASE:0x10000000 /INCREMENTAL:NO /FIXED:NO \
  /OUT:"$OUT/BOOTX64.EFI" /MAP:"$OUT/NovaOS.map" "${OBJS[@]}"

cp -f "$OUT/BOOTX64.EFI" esp/EFI/BOOT/BOOTX64.EFI
ls -la "$OUT/BOOTX64.EFI"
