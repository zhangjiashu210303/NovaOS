#!/usr/bin/env python3
"""Build UI.DLL, GL.DLL and VK.DLL as independent PE32+ NOVAOS-class modules.

Each subsystem is compiled from its ORIGINAL kernel source with NovaApi
forwarding stubs injected (programs/dllcommon/nova_api.h), so the source stays
byte-identical.  Export names are recovered from the COFF symbol table: C++
symbols (?name@@...) are aliased to clean names in the .def file, C symbols
(gl*/vk*) are exported directly.  The kernel loads these DLLs at boot and
calls nova_mod_init(NovaApi*) to inject real kernel function pointers.
"""
import os, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
BUILD = os.path.join(ROOT, 'programs', 'build')
ESP = os.path.join(ROOT, 'esp', 'NOVAOS')
os.makedirs(BUILD, exist_ok=True)
os.makedirs(ESP, exist_ok=True)

CFLAGS = [
    '--target=x86_64-pc-windows-msvc', '-fms-extensions', '-fms-compatibility',
    '-std=c++20', '-O2', '-ffreestanding', '-fno-exceptions', '-fno-rtti',
    '-fno-stack-protector', '-D_CRT_SECURE_NO_WARNINGS', '-Wno-everything', '-c',
    '-I', ROOT, '-I', os.path.join(ROOT, 'kernel'),
    '-I', os.path.join(ROOT, 'programs', 'dllcommon'),
]
DLLCOMMON = os.path.join(ROOT, 'programs', 'dllcommon')
# module -> (source, stub define, clean export prefixes)
MODULES = {
    'UI': ('ui',  'NO_UI_DLL', ('ui', 'Ui')),
    'GL': ('gl',  'NO_GL_DLL', ('gl', 'Gl')),
    'VK': ('vk',  'NO_VK_DLL', ('vk', 'Vk')),
}
SKIP = re.compile(r'^(\?Gpu|\?WmAppSurface|\?serial_printf|\?kmalloc|'
                  r'\?IconDraw|NovaGpuAlloc|\?_|__real@|__xmm@|'
                  r'nova_mod_|DllMain|g_api|_fltused|\?nm|format|'
                  r'\?NovaGpuAlloc)')


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode != 0:
        print('FAIL:', ' '.join(cmd))
        print(r.stdout[-3000:], r.stderr[-3000:])
        sys.exit(1)
    return r


def clean_name(sym):
    """Return (clean_export_name, is_cpp) for a COFF symbol worth exporting."""
    if SKIP.match(sym):
        return None
    if sym.startswith('?'):
        m = re.match(r'\?([A-Za-z_][A-Za-z0-9_]*)@@', sym)
        return (m.group(1), True) if m else None
    if sym.startswith('gl') or sym.startswith('vk') or sym.startswith('Nova'):
        return (sym, False)
    return None


def build_module(tag, src, define, prefixes):
    print('[%s] compiling %s.cpp' % (tag, src))
    obj = os.path.join(BUILD, tag.lower() + '_sub.obj')
    cmd = ['clang'] + CFLAGS + ['-D' + define,
           '-include', os.path.join(DLLCOMMON, 'nova_api.h'),
           os.path.join(ROOT, 'kernel', src + '.cpp'), '-o', obj]
    run(cmd)

    # Collect defined external symbols and map to clean export names.
    nm = subprocess.run(['llvm-nm', '--defined-only', '--extern-only', obj],
                        capture_output=True, text=True).stdout
    exports = []
    seen = set()
    for line in nm.splitlines():
        parts = line.split()
        if not parts:
            continue
        sym = parts[-1]
        c = clean_name(sym)
        if not c or c[0] in seen:
            continue
        name, is_cpp = c
        if not any(name.startswith(p) for p in prefixes):
            continue
        seen.add(name)
        exports.append((name, sym if is_cpp else None))

    # Mandatory module ABI + cross-DLL bridge exports.  nova_mod_init lives in
    # dllmain.cpp (not in the subsystem obj), so add it explicitly; it must be
    # exported for the kernel to inject NovaApi.  NovaGpuAlloc is GL.DLL's
    # shared GPU arena allocator used by VK.DLL.
    if 'nova_mod_init' not in seen:
        exports.append(('nova_mod_init', None))
        seen.add('nova_mod_init')
    if 'nova_mod_info' not in seen:
        exports.append(('nova_mod_info', None))
        seen.add('nova_mod_info')
    if tag == 'GL' and 'NovaGpuAlloc' not in seen:
        exports.append(('NovaGpuAlloc', None))
        seen.add('NovaGpuAlloc')

    def_path = os.path.join(BUILD, tag.lower() + '_exports.def')
    with open(def_path, 'w') as f:
        f.write('LIBRARY %s\nEXPORTS\n' % tag)
        for name, mangled in sorted(exports):
            if mangled:
                f.write('    %s = %s\n' % (name, mangled))
            else:
                f.write('    %s\n' % name)

    print('[%s] linking %s.DLL (%d exports)' % (tag, tag, len(exports)))
    dll = os.path.join(BUILD, tag + '.DLL')
    cmd = ['lld-link', '/nologo', '/DLL', '/MACHINE:X64', '/ENTRY:DllMain',
           '/NODEFAULTLIB', '/FIXED:NO', '/DYNAMICBASE', '/BASE:0x10000000',
           '/DEF:' + def_path, '/OUT:' + dll, obj,
           os.path.join(BUILD, 'dllmain.obj'),
           os.path.join(BUILD, 'format_sub.obj')]
    run(cmd)
    dst = os.path.join(ESP, tag + '.DLL')
    with open(dll, 'rb') as s, open(dst, 'wb') as d:
        d.write(s.read())
    print('    -> %s (%d bytes)' % (dst, os.path.getsize(dst)))


def main():
    # Shared objects: DllMain/ABI + format (used by gl to avoid CRT imports).
    run(['clang'] + CFLAGS + [os.path.join(DLLCOMMON, 'dllmain.cpp'),
        '-o', os.path.join(BUILD, 'dllmain.obj')])
    run(['clang'] + CFLAGS + [os.path.join(ROOT, 'kernel', 'format.cpp'),
        '-o', os.path.join(BUILD, 'format_sub.obj')])
    for tag, (src, define, prefixes) in MODULES.items():
        build_module(tag, src, define, prefixes)
    print('Built UI.DLL, GL.DLL, VK.DLL -> esp/NOVAOS/')


if __name__ == '__main__':
    main()
