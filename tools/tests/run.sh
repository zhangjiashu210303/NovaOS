#!/usr/bin/env bash
# Host-side tests that do not need MSVC or QEMU.
#
#   tools/tests/run.sh
#
# The heap test compiles the real kernel/heap.cpp with libc's memset, so it
# exercises the allocator that the image will use.  The clock test mirrors
# SystemClockNow's date arithmetic from kernel/main.cpp.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
CXX="${CXX:-g++}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

echo "[1/2] heap allocator"
"$CXX" -std=c++20 -O1 -fno-exceptions -fsanitize=address \
       -o "$OUT/heap_test" "$ROOT/tools/tests/heap_test.cpp"
"$OUT/heap_test"

echo "[2/2] clock arithmetic"
"$CXX" -std=c++20 -O1 -o "$OUT/clock_test" "$ROOT/tools/tests/clock_test.cpp"
"$OUT/clock_test"

echo "all tests passed"
