#!/usr/bin/env python3
"""Build a minimal, spec-valid ISO9660 image from a directory of files.

Layout (2048-byte logical blocks):
  sector 0..15  : system area (zero)
  sector 16     : Primary Volume Descriptor (PVD)
  sector 17     : Volume Descriptor Set Terminator
  sector 18     : root directory (".", ".." + one record per file)
  sector 19..   : file data

Only flat root-level files and upper-case 8.3-style names are supported;
this is intentionally just enough to exercise NovaOS's read-only ISO9660
driver (IsoMount / IsoList / IsoReadFile / IsoFileSize).
"""
import os
import struct
import sys

SECTOR = 2048


def both_endian(value, width):
    """ISO9660 'both-endian' field: LE in the first half, BE in the second."""
    half = width // 2
    return value.to_bytes(half, "little") + value.to_bytes(width - half, "big")


def iso_name(name):
    """Upper-case, truncate to 8.3, append ';1' version suffix."""
    name = name.upper().replace(" ", "_")
    if "." in name:
        base, ext = name.rsplit(".", 1)
        base = base[:8]
        ext = ext[:3]
        disc = base + ("." + ext if ext else "")
    else:
        disc = name[:8]
    return disc + ";1"


def dir_record(extent, size, flags, ident):
    ident = ident if isinstance(ident, bytes) else ident.encode("ascii")
    rec_len = 33 + len(ident)
    if rec_len % 2 == 1:
        rec_len += 1  # records are aligned to even byte boundaries
    b = bytearray(rec_len)
    b[0] = rec_len
    b[1] = 0
    b[2:6] = struct.pack("<I", extent)
    b[6:10] = struct.pack(">I", extent)
    b[10:14] = struct.pack("<I", size)
    b[14:18] = struct.pack(">I", size)
    b[18:25] = bytes([126, 1, 1, 0, 0, 0, 0])  # 2026-01-01 00:00:00
    b[25] = flags
    b[28:30] = struct.pack("<H", 1)
    b[30:32] = struct.pack(">H", 1)
    b[32] = len(ident)
    b[33:33 + len(ident)] = ident
    return bytes(b)


def build(files_out, volume_id="NOVA_CD"):
    """files_out: list of (name, bytes). Returns ISO image as bytes."""
    root_extent = 18
    data_lba = 19
    records = []
    blobs = []
    for name, data in files_out:
        ident = iso_name(name)
        size = len(data)
        sectors = (size + SECTOR - 1) // SECTOR
        records.append(dir_record(data_lba, size, 0x00, ident))
        blob = bytearray(data)
        blob += b"\x00" * (sectors * SECTOR - size)
        blobs.append(bytes(blob))
        data_lba += sectors

    # root directory: "." and ".." point at the root extent itself
    drecs = [dir_record(root_extent, SECTOR, 0x02, b"\x00"),
             dir_record(root_extent, SECTOR, 0x02, b"\x01")]
    drecs += records
    rootdir = bytearray(b"".join(drecs))
    rootdir += b"\x00" * (SECTOR - len(rootdir) % SECTOR)

    total_sectors = data_lba
    pvd = bytearray(SECTOR)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    pvd[8:40] = b"NOVAOS".ljust(32)
    pvd[40:72] = volume_id.encode("ascii")[:32].ljust(32, b" ")
    pvd[80:88] = both_endian(total_sectors, 8)
    pvd[120:124] = both_endian(1, 4)
    pvd[124:128] = both_endian(1, 4)
    pvd[128:136] = both_endian(SECTOR, 8)
    pvd[140:148] = both_endian(0, 8)  # L path table (unused)
    pvd[148:156] = both_endian(0, 8)  # M path table (unused)
    pvd[156:190] = dir_record(root_extent, SECTOR, 0x02, b"\x00")
    pvd[190:318] = b"NOVAOS ISO9660 TEST VOLUME".ljust(128)
    pvd[318:446] = b"NOVAOS".ljust(128)
    pvd[446:574] = b"NOVAOS".ljust(128)
    pvd[574:702] = b"NOVAOS".ljust(128)

    term = bytearray(SECTOR)
    term[0] = 255
    term[1:6] = b"CD001"
    term[6] = 1

    img = bytearray(SECTOR * 16)
    img += pvd
    img += term
    img += rootdir
    for b in blobs:
        img += b
    return bytes(img)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "build/testcd.iso"
    files = [
        ("README.TXT", b"Welcome to the NovaOS ISO9660 test volume.\n"
                       b"This file was read from a real ATAPI CD-ROM.\n"),
        ("HELLO.TXT", b"Hello from ISO9660!\n"),
        ("DATA.BIN", bytes(range(256)) * 4),
    ]
    img = build(files)
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    with open(out, "wb") as f:
        f.write(img)
    print("wrote %s (%d bytes, %d sectors)" % (out, len(img), len(img) // SECTOR))
    for name, data in files:
        print("  %-12s %d bytes" % (name, len(data)))


if __name__ == "__main__":
    main()
