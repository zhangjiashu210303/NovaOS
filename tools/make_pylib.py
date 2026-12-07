#!/usr/bin/env python3
"""Pack RustPython's Lib/*.py tree into a flat PYTHON.LIB archive.

Format (all little-endian):
    "PYLIB001"           8 bytes
    u32 count
    repeat count times:
        u16 name_len
        u8  name[name_len]      (relative path, backslash separated)
        u32 size
        u8  data[size]

The kernel serves paths containing "Lib\\" from this archive, so PYTHON.EXE
can stay a pure interpreter with the standard library in a separate file.
"""
import os
import struct
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
lib_dir = os.path.join(root, 'programs', 'rustpython', 'Lib')
out_path = os.path.join(root, 'esp', 'NOVAOS', 'PYTHON.LIB')

entries = []
for base, dirs, files in os.walk(lib_dir):
    dirs.sort()
    for name in sorted(files):
        if not name.endswith('.py'):
            continue
        full = os.path.join(base, name)
        rel = os.path.relpath(full, lib_dir).replace('/', '\\')
        entries.append((rel, open(full, 'rb').read()))
entries.sort(key=lambda e: e[0].lower())

with open(out_path, 'wb') as out:
    out.write(b'PYLIB001')
    out.write(struct.pack('<I', len(entries)))
    for name, data in entries:
        nb = name.encode('ascii', 'replace')
        out.write(struct.pack('<H', len(nb)))
        out.write(nb)
        out.write(struct.pack('<I', len(data)))
        out.write(data)

print(f'{out_path}: {len(entries)} modules, {os.path.getsize(out_path)} bytes')
