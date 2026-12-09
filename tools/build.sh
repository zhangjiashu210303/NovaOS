#!/usr/bin/env bash
# Build NovaOS without VsDevCmd.bat (reg.exe is blocked in some sandboxes).
# Sets the MSVC + Windows SDK environment directly, assembles, compiles, links.
set -o pipefail
export MSYS_NO_PATHCONV=1
export MSYS2_ARG_CONV_EXCL="*"
cd "$(dirname "$0")/.." || exit 1

MSVC="/c/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/14.51.36231"
SDK="/c/Program Files (x86)/Windows Kits/10"
VER="10.0.26100.0"
NASM="/c/Program Files/NASM/nasm.exe"

export PATH="$MSVC/bin/Hostx64/x64:$PATH"
export INCLUDE="$(cygpath -w "$MSVC/include");$(cygpath -w "$SDK/Include/$VER/ucrt");$(cygpath -w "$SDK/Include/$VER/um");$(cygpath -w "$SDK/Include/$VER/shared")"
export LIB="$(cygpath -w "$MSVC/lib/x64");$(cygpath -w "$SDK/Lib/$VER/ucrt/x64");$(cygpath -w "$SDK/Lib/$VER/um/x64")"

mkdir -p build
ASMS="entry lowlevel isr wallpaper"
SRCS="main serial format gdt idt paging heap gpu gpu_drv bootfs fs ata ntfs exfat usb audio keyboard mouse power gfx3d tasking teb shell wm wifi wifi_crypto wifi_80211 virtio_net icons files settings startmenu d2d1 drv html net pe dll win32 ramfs virtio ui ring nvp web cpu smp"
CFLAGS="/nologo /c /std:c++20 /O2 /GS- /GR- /EHs-c- /Zl /W3 /wd4391 /wd4100 /wd4189 /utf-8 /D_CRT_SECURE_NO_WARNINGS"

echo "[1/3] assembling"
for f in $ASMS; do
  "$NASM" -f win64 -o "build/$f.obj" "kernel/$f.asm" || { echo "assemble failed: $f"; exit 1; }
done

echo "[2/3] compiling"
for f in $SRCS; do
  cl $CFLAGS "/Fobuild/$f.obj" "kernel/$f.cpp" > build/cc_$f.log 2>&1
  if [ $? -ne 0 ]; then echo "compile failed: $f"; sed -n '1,40p' build/cc_$f.log; exit 1; fi
  grep -E "warning C[0-9]+" build/cc_$f.log | grep -v "C4018" | head -3
done

echo "[3/3] linking"
OBJS=""
for f in $ASMS $SRCS; do OBJS="$OBJS build/$f.obj"; done
link /nologo /SUBSYSTEM:EFI_APPLICATION /ENTRY:EfiEntry /MACHINE:X64 /NODEFAULTLIB \
     /OUT:build/BOOTX64.EFI /BASE:0x10000000 /INCREMENTAL:NO /MAP:build/NovaOS.map $OBJS > build/link.log 2>&1
if [ $? -ne 0 ]; then echo "link failed"; cat build/link.log; exit 1; fi
cp -f build/BOOTX64.EFI esp/EFI/BOOT/BOOTX64.EFI
ls -la esp/EFI/BOOT/BOOTX64.EFI
