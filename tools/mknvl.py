#!/usr/bin/env python3
"""Pack a linked ELF64 image as an NVL (NovaOS Library) shared object.

NVL is the DLL half of NovaOS's EXE+DLL model.  It is a flat, position
independent image in the same relocation model as NVP, but:

  * magic is 'NVOSLIB\\x01' (never MZ / PE), so it can't be run directly;
  * its header entryOff points at an export table instead of code;
  * every `wc_*` global function in the ELF symbol table becomes one export.

The kernel's api->load_lib() maps the image, applies RELATIVE relocations and
returns a handle; api->get_export(handle,name) resolves a name to the relocated
absolute function address.  The EXE calls it with the shared NvpApi* in RCX.

Export table layout (must match kernel/nvp.h NvlExportTable):
    u32 magic = 'NVLX' (0x584C564E), u32 version=1, u32 count, u32 nameBlobOff
    then count * { u32 nameOff, u32 funcOff }  (offsets from image base)
    then a NUL-separated blob of export names.
"""
import struct
import subprocess
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mknvp_elf as m

NVL_MAGIC = b"NVOSLIB\x01"
NVL_EXPORT_MAGIC = 0x584C_564E
HEADER_SIZE = 64
ABI = 5


def exports_from_symbols(d, secs, start, prefix=b"wc_"):
    """Return sorted [(name_bytes, func_off)] for defined `prefix` functions."""
    out = {}
    for s in secs:
        if s["type"] != m.SHT_SYMTAB:
            continue
        strsec = secs[s["link"]]
        n = s["size"] // 24
        for i in range(n):
            off = s["offset"] + i * 24
            name, info, other, shndx = struct.unpack_from("<IBBH", d, off)
            (value, size) = struct.unpack_from("<QQ", d, off + 8)
            if shndx == 0 or value == 0:
                continue
            nm = m.cstr(d, strsec["offset"] + name)
            if nm.startswith(prefix):
                out[nm] = value - start
    return sorted(out.items())


def main():
    if len(sys.argv) < 3:
        print("usage: mknvl.py <input.elf> <output.nvl> [name]", file=sys.stderr)
        return 2
    elf, out = sys.argv[1], sys.argv[2]
    name = sys.argv[3] if len(sys.argv) > 3 else os.path.basename(out)

    d, entry, secs, phdrs = m.elf_info(elf)

    start = m.symbol_value(d, secs, b"_nvp_image_start")
    if start is None:
        start = min((s["addr"] for s in secs
                     if s["type"] == m.SHT_PROGBITS and s["size"]), default=0)
    if start:
        start = 0   # ABI>=5 anchors image at 0, same as mknvp_elf

    mem_end = 0
    for s in secs:
        if s["type"] in (m.SHT_PROGBITS, m.SHT_NOBITS) and s["size"]:
            mem_end = max(mem_end, s["addr"] + s["size"])
    end_sym = m.symbol_value(d, secs, b"_nvp_end")
    if end_sym is not None:
        mem_end = max(mem_end, end_sym)
    mem_end = max(mem_end, m.symbol_span(d, secs))
    mem_size = max(mem_end - start, 0)

    # RELATIVE relocations, addend baked into the image like mknvp_elf.
    relocs = []
    for s in secs:
        if s["type"] != m.SHT_RELA:
            continue
        n = s["size"] // 24
        for i in range(n):
            off = s["offset"] + i * 24
            (r_offset, r_info, r_addend) = struct.unpack_from("<QQq", d, off)
            rtype = r_info & 0xFFFFFFFF
            if r_offset < start:
                continue
            if rtype != m.R_X86_64_RELATIVE:
                raise SystemExit("unsupported relocation type %d" % rtype)
            relocs.append((r_offset - start, r_addend))
    relocs.sort(key=lambda t: t[0])

    tmp = out + ".bin"
    subprocess.check_call(["llvm-objcopy", "-O", "binary", elf, tmp])
    raw = open(tmp, "rb").read()
    os.unlink(tmp)
    image = bytearray(raw if start >= 0x10000 else (raw[start:] if start < len(raw) else b""))
    for off, add in relocs:
        if off + 8 <= len(image):
            struct.pack_into("<Q", image, off, add & 0xFFFFFFFFFFFFFFFF)
    image_size = len(image)
    if mem_size < image_size:
        mem_size = image_size + (1 << 20)

    # Build the export table from wc_* symbols, appended after the image.
    exps = exports_from_symbols(d, secs, start)
    if not exps:
        raise SystemExit("no wc_* exports found in %s" % elf)
    export_off = len(image)
    name_blob_base = export_off + 16 + len(exps) * 8
    name_blob = bytearray()
    entries = bytearray()
    for nm, func_off in exps:
        entries += struct.pack("<II", len(name_blob), func_off)
        name_blob += nm + b"\0"
    table = struct.pack("<IIII", NVL_EXPORT_MAGIC, 1, len(exps), name_blob_base)
    image += table + entries + name_blob
    image_size = len(image)
    if mem_size < image_size:
        mem_size = image_size + (1 << 20)

    reloc_off = HEADER_SIZE + image_size
    reserved = (len(relocs) << 32) | reloc_off
    hdr = bytearray(HEADER_SIZE)
    hdr[0:8] = NVL_MAGIC
    struct.pack_into("<IIIIIIQ", hdr, 8, HEADER_SIZE, ABI, export_off,
                     image_size, mem_size, 0, reserved)
    nm = name.encode("ascii", "replace")[:23]
    hdr[40:40 + len(nm)] = nm

    with open(out, "wb") as f:
        f.write(hdr)
        f.write(image)
        for r, _addend in relocs:
            f.write(struct.pack("<I", r))

    print("%-20s NVL exports=%d image=%d mem=%d relocs=%d" %
          (os.path.basename(out), len(exps), image_size, mem_size, len(relocs)))
    for nm2, fo in exps:
        print("   +%#x  %s" % (fo, nm2.decode()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
