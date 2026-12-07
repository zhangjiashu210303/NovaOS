#!/usr/bin/env python3
"""Copy a freshly built RustPython into esp/NOVAOS/PYTHON.EXE.

The import table is checked against the Win32 shim so a missing entry shows up
here instead of as a load failure on the target.

Optional `--patch-sse` rewrites unaligned `movdqa` loads to `movdqu` **inside
the .text section only**.  A whole-file rewrite (the old approach) also hit the
embedded xz documentation blob and corrupted it, which made the interpreter
abort with `panic!("doc blob")`.

Usage: python tools/deploy_python.py [--exe path] [--patch-sse]
"""
import argparse
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_EXE = os.path.join(
    ROOT, 'programs', 'rustpython', 'target', 'x86_64-pc-windows-msvc',
    'release', 'rustpython.exe')
OUT = os.path.join(ROOT, 'esp', 'NOVAOS', 'PYTHON.EXE')

PATCHES = [
    (bytes.fromhex('660f6f'), bytes.fromhex('f30f6f')),
    (bytes.fromhex('66410f6f'), bytes.fromhex('f3410f6f')),
]


def text_range(data):
    """Return (file_offset, size) of the first executable section."""
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    nsec = struct.unpack_from('<H', data, pe + 6)[0]
    optsz = struct.unpack_from('<H', data, pe + 20)[0]
    sec = pe + 24 + optsz
    for i in range(nsec):
        off = sec + i * 40
        name = data[off:off + 8].rstrip(b'\0')
        raw_size, raw_ptr = struct.unpack_from('<II', data, off + 16)
        chars = struct.unpack_from('<I', data, off + 36)[0]
        if (chars & 0x20000000) or name == b'.text':
            return raw_ptr, raw_size
    raise SystemExit('no executable section found')


def patch_text(data):
    start, size = text_range(data)
    body = data[start:start + size]
    total = 0
    for old, new in PATCHES:
        n = body.count(old)
        if n:
            body = body.replace(old, new)
            total += n
    return data[:start] + body + data[start + size:], total


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', default=DEFAULT_EXE)
    ap.add_argument('--patch-sse', action='store_true')
    args = ap.parse_args()

    if not os.path.exists(args.exe):
        print('missing build output:', args.exe)
        return 1
    data = open(args.exe, 'rb').read()
    n = 0
    if args.patch_sse:
        data, n = patch_text(data)
    open(OUT, 'wb').write(data)
    print('%s: %u bytes, %u SSE patches' % (OUT, len(data), n))

    check = os.path.join(ROOT, 'tools', 'check_pe_imports.py')
    if os.path.exists(check):
        rc = subprocess.call([sys.executable, check, OUT])
        if rc != 0:
            print('import table check failed')
            return rc
    return 0


if __name__ == '__main__':
    sys.exit(main())
