#!/usr/bin/env python3
# ABI_OVERRIDE: optional 4th arg selects NVP ABI version (default 2)
"""Wrap a linked ELF64 image in an NVP header.

NVP is NovaOS's own executable container: no MZ stub, no PE signature, no
imports, no COFF section table.  It does have its own relocation list, because
a position-independent image built with a GOT still needs its absolute slots
fixed up at load time.  The list is a plain array of u32 offsets; every entry
marks eight bytes that must have the load base added to them.

The image itself starts at `_nvp_image_start`, i.e. at the first byte of code,
so none of the ELF bookkeeping (symbol table, hash, dynamic section) leaks into
the .NVP file.
"""
import struct
import subprocess
import sys
import os

MAGIC = b"NVOSPRG\x01"
HEADER_SIZE = 64
HEADER_SIZE_V5 = 96
ABI = 2

SHT_SYMTAB = 2
SHT_RELA = 4
SHT_NOBITS = 8
SHT_PROGBITS = 1
PT_TLS = 7
R_X86_64_RELATIVE = 8


def cstr(d, off):
    end = off
    while end < len(d) and d[end]:
        end += 1
    return d[off:end]


def elf_info(path):
    d = open(path, "rb").read()
    if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 1:
        raise SystemExit("not a little-endian ELF64 file: %s" % path)
    (e_entry,) = struct.unpack_from("<Q", d, 0x18)
    (e_phoff,) = struct.unpack_from("<Q", d, 0x20)
    (e_shoff,) = struct.unpack_from("<Q", d, 0x28)
    (e_phentsize, e_phnum) = struct.unpack_from("<HH", d, 0x36)
    (e_shentsize, e_shnum) = struct.unpack_from("<HH", d, 0x3A)
    phdrs = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        ptype, pflags, poff, pvaddr, ppaddr, pfilesz, pmemsz, palign = \
            struct.unpack_from("<IIQQQQQQ", d, off)
        phdrs.append({"type": ptype, "offset": poff, "vaddr": pvaddr,
                      "filesz": pfilesz, "memsz": pmemsz, "align": palign})
    secs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        name, stype, flags, addr, offset, size, link, info, align, entsize = \
            struct.unpack_from("<IIQQQQIIQQ", d, off)
        secs.append({"type": stype, "addr": addr, "offset": offset,
                     "size": size, "link": link})
    return d, e_entry, secs, phdrs


def symbol_value(d, secs, want):
    for s in secs:
        if s["type"] != SHT_SYMTAB:
            continue
        strsec = secs[s["link"]]
        n = s["size"] // 24
        for i in range(n):
            off = s["offset"] + i * 24
            name, info, other, shndx = struct.unpack_from("<IBBH", d, off)
            (value, size) = struct.unpack_from("<QQ", d, off + 8)
            if cstr(d, strsec["offset"] + name) == want:
                return value
    return None


def symbol_span(d, secs):
    """Highest address covered by any defined symbol.

    Section headers alone are not reliable enough here: the linked image ends
    wherever the last .bss object ends, and that can sit past the section
    boundary the linker recorded.  Scanning the symbol table guarantees the
    reserved size really covers every static buffer the program owns.
    """
    end = 0
    for s in secs:
        if s["type"] != SHT_SYMTAB:
            continue
        n = s["size"] // 24
        for i in range(n):
            off = s["offset"] + i * 24
            name, info, other, shndx = struct.unpack_from("<IBBH", d, off)
            (value, size) = struct.unpack_from("<QQ", d, off + 8)
            if shndx == 0 or value == 0:
                continue
            end = max(end, value + size)
    return end


def main():
    if len(sys.argv) < 3:
        print("usage: mknvp_elf.py <input.elf> <output.nvp> [name]", file=sys.stderr)
        return 2
    elf, out = sys.argv[1], sys.argv[2]
    name = sys.argv[3] if len(sys.argv) > 3 else os.path.basename(out)
    abi = int(sys.argv[4]) if len(sys.argv) > 4 else ABI

    d, entry, secs, phdrs = elf_info(elf)

    start = symbol_value(d, secs, b"_nvp_image_start")
    if start is None:
        # No marker: fall back to the lowest loaded byte.
        start = min((s["addr"] for s in secs
                     if s["type"] == SHT_PROGBITS and s["size"]), default=0)
    # build-std static-PIE images put ELF metadata (.rela.dyn, ~5 MiB) before
    # .text, so `_nvp_image_start` is nonzero (e.g. 0x53d940).  Keeping that as
    # the image base would shift every rip-relative slot by `start` while the
    # loader patches relocations relative to the load base, causing a mismatch
    # (GOT slots end up as small garbage like 0x901).  Anchor the image at 0 so
    # link addresses, rip-relative offsets and relocation offsets all agree.
    if abi >= 4 and start:
        start = 0

    end_sym = symbol_value(d, secs, b"_nvp_end")
    mem_end = 0
    for s in secs:
        if s["type"] in (SHT_PROGBITS, SHT_NOBITS) and s["size"]:
            mem_end = max(mem_end, s["addr"] + s["size"])
    if end_sym is not None:
        mem_end = max(mem_end, end_sym)
    mem_end = max(mem_end, symbol_span(d, secs))
    mem_size = max(mem_end - start, 0)

    # Collect RELATIVE relocations, dropping any that point into ELF metadata
    # which is not part of the image (for example .dynamic's self-references).
    relocs = []
    for s in secs:
        if s["type"] != SHT_RELA:
            continue
        n = s["size"] // 24
        for i in range(n):
            off = s["offset"] + i * 24
            (r_offset, r_info, r_addend) = struct.unpack_from("<QQq", d, off)
            rtype = r_info & 0xFFFFFFFF
            if r_offset < start:
                continue
            if rtype != R_X86_64_RELATIVE:
                raise SystemExit("unsupported relocation type %d at 0x%x" % (rtype, r_offset))
            relocs.append((r_offset - start, r_addend))
    relocs.sort(key=lambda t: t[0])

    tmp = out + ".bin"
    subprocess.check_call(["llvm-objcopy", "-O", "binary", elf, tmp])
    raw = open(tmp, "rb").read()
    os.unlink(tmp)

    # `raw` comes from llvm-objcopy -O binary, which already starts at the
    # lowest PT_LOAD file offset (0x1000 for build-std PIE) and therefore has
    # the ELF/program headers stripped.  With start=0 (ABI>=4) image offset 0
    # is exactly nvp_start's vaddr 0 -- do NOT slice raw[start+0x1000:], that
    # would drop the real entry point.
    image = bytearray(raw if start >= 0x10000 else (raw[start:] if start < len(raw) else b""))
    image_size = len(image)

    # Bake the addend into the image: an ELF RELATIVE slot holds the link-time
    # value, but lld leaves the stored word at zero and keeps the addend in
    # .rela.dyn.  Writing it back here means the loader only has to add the
    # load base, exactly like a PE image with a preferred base of zero.
    for off, add in relocs:
        if off + 8 <= len(image):
            struct.pack_into("<Q", image, off, add & 0xFFFFFFFFFFFFFFFF)
    if image_size < mem_size:
        image += b"\x00" * (mem_size - image_size)
        image_size = len(image)
    # The raw binary spans from the lowest file offset to the highest, which
    # can exceed the symbol-derived mem_end (e.g. build-std images with large
    # .rela/.gnu.hash regions).  The loader requires memSize >= imageSize, so
    # let the image size win and reserve a little extra for .bss growth.
    if mem_size < image_size:
        mem_size = image_size + (1 << 20)

    entry_off = entry - start
    if not (0 <= entry_off < max(mem_size, 1)):
        raise SystemExit("entry offset 0x%x outside image (mem=%d)" % (entry_off, mem_size))

    nm = name.encode("ascii", "replace")[:23]
    header_size = HEADER_SIZE_V5 if abi >= 5 else HEADER_SIZE
    reloc_off = header_size + image_size
    flags = 0
    reserved = (len(relocs) << 32) | reloc_off
    if start >= 0x10000 and not relocs:
        # Fixed-address image with no relocation table: the loader can safely
        # place it at its link address.  If we have RELATIVE relocations (the
        # normal build-std PIE case) we MUST stay position-independent so the
        # loader can patch them at the real load base.
        flags = 1
        reserved = start

    # ABI v5: describe the PT_TLS initialization image in the 96-byte header.
    # tlsOff is the *image-internal* offset of the TLS segment (its link vaddr,
    # since ABI>=4 anchors the image at 0).  The loader copies these bytes from
    # the already-relocated in-memory image, so any absolute pointers stored in
    # .tdata carry the correct load base -- copying raw ELF bytes instead would
    # leave link-time addresses and make thread_local vtable calls jump to garbage.
    tls_file_size = tls_mem_size = tls_align = 0
    tls_off = 0
    if abi >= 5:
        for ph in phdrs:
            if ph["type"] == PT_TLS:
                tls_file_size = ph["filesz"]
                tls_mem_size = ph["memsz"]
                tls_align = ph["align"]
                tls_off = ph["vaddr"] - start
                break

    hdr = bytearray(header_size)
    hdr[0:8] = MAGIC
    struct.pack_into("<IIIIIIQ", hdr, 8, header_size, abi, entry_off,
                     image_size, mem_size, flags, reserved)
    hdr[40:40 + len(nm)] = nm
    if abi >= 5:
        struct.pack_into("<IIIIQ", hdr, 64, tls_off, tls_file_size,
                         tls_mem_size, tls_align, 0)

    with open(out, "wb") as f:
        f.write(hdr)
        f.write(image)
        for r, _addend in relocs:
            f.write(struct.pack("<I", r))

    print("%-24s entry=+0x%-6x image=%-7d mem=%-7d relocs=%d hdr=%d tls=%d/%d" %
          (os.path.basename(out), entry_off, image_size, mem_size, len(relocs),
           header_size, tls_file_size, tls_mem_size))
    print("  magic %s  (PE would be 4D 5A 'MZ')" % " ".join("%02X" % b for b in MAGIC))
    return 0


if __name__ == "__main__":
    sys.exit(main())
