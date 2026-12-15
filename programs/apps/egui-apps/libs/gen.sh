#!/usr/bin/env bash
# Generate import libraries (*.lib) from the checked-in *.def files.
# .lib files are build artifacts and are intentionally not committed.
set -euo pipefail
cd "$(dirname "$0")"
for d in *.def; do
    name="${d%.def}"
    llvm-dlltool -m i386:x86-64 -d "$d" -l "$name.lib"
done
echo "generated *.lib from $(ls *.def | wc -l) def files"
