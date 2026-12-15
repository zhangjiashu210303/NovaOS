#!/usr/bin/env bash
# Build NOVAOS-class kernel module DLLs with the same clang/lld toolchain as
# the EFI kernel.  Produces esp/NOVAOS/NOVASYS.DLL, which startsystem.nvp
# lists in its boot manifest.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

mkdir -p programs/build esp/NOVAOS

CFLAGS=(--target=x86_64-pc-windows-msvc -fms-extensions -fms-compatibility
  -std=c++20 -O2 -ffreestanding -fno-exceptions -fno-rtti
  -fno-stack-protector -fno-asynchronous-unwind-tables -D_CRT_SECURE_NO_WARNINGS
  -Wno-everything -c)

echo "[1/2] compiling NOVASYS module"
clang "${CFLAGS[@]}" programs/startsys/novasys.cpp -o programs/build/novasys.obj

echo "[2/2] linking NOVASYS.DLL"
lld-link /nologo /DLL /MACHINE:X64 /ENTRY:DllMain /NODEFAULTLIB \
  /FIXED:NO /DYNAMICBASE /BASE:0x10000000 \
  /DEF:programs/startsys/novasys.def \
  /OUT:programs/build/NOVASYS.DLL programs/build/novasys.obj

cp -f programs/build/NOVASYS.DLL esp/NOVAOS/NOVASYS.DLL
ls -la programs/build/NOVASYS.DLL esp/NOVAOS/NOVASYS.DLL
