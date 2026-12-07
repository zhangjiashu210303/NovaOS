#!/usr/bin/env bash
# Build the dynamically linked Rust std hello-world PE for NovaOS.
# Uses the MSVC/SDK environment directly (no VsDevCmd, which calls reg.exe).
set -o pipefail
export MSYS_NO_PATHCONV=1
export MSYS2_ARG_CONV_EXCL="*"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

MSVC="/c/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/14.51.36231"
SDK="/c/Program Files (x86)/Windows Kits/10"
VER="10.0.26100.0"
if [ ! -d "$MSVC" ]; then
  MSVC=$(ls -d "/c/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/MSVC/"* 2>/dev/null | tail -1)
fi
if [ ! -d "$SDK/Include/$VER" ]; then
  VER=$(ls "$SDK/Include" 2>/dev/null | grep '^10\.' | tail -1)
fi
export PATH="$MSVC/bin/Hostx64/x64:$PATH"
export INCLUDE="$(cygpath -w "$MSVC/include");$(cygpath -w "$SDK/Include/$VER/ucrt");$(cygpath -w "$SDK/Include/$VER/um");$(cygpath -w "$SDK/Include/$VER/shared")"
export LIB="$(cygpath -w "$MSVC/lib/x64");$(cygpath -w "$SDK/Lib/$VER/ucrt/x64");$(cygpath -w "$SDK/Lib/$VER/um/x64")"

mkdir -p programs/build
(cd programs/ruststd && cargo build --release --target x86_64-pc-windows-msvc) || exit 1
EXE=programs/ruststd/target/x86_64-pc-windows-msvc/release/RUSTSTD.exe
[ -f "$EXE" ] || { echo "RUSTSTD.exe was not produced"; exit 1; }
cp -f "$EXE" programs/build/RUSTSTD.EXE
cp -f "$EXE" esp/NOVAOS/RUSTSTD.EXE
python tools/check_pe_imports.py esp/NOVAOS/RUSTSTD.EXE
ls -la esp/NOVAOS/RUSTSTD.EXE
