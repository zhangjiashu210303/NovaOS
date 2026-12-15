#!/usr/bin/env python3
"""Build MBR + FAT32 primary + exFAT primary test image with readable files.

  LBA 2048   FAT32 16 MiB (0x0C) -> FAT32.TXT, README.TXT  (via mtools)
  LBA 34816  exFAT 16 MiB (0x07) -> EXFAT.TXT, DATA.BIN     (injected by hand)
"""
import os, struct, subprocess, sys

IMG = sys.argv[1] if len(sys.argv) > 1 else "/workspace/NovaOS/disk/fs_test.img"
PART1_LBA = 2048
PART1_SEC = 16 * 1024 * 1024 // 512
PART2_LBA = PART1_LBA + PART1_SEC
PART2_SEC = 16 * 1024 * 1024 // 512
TOTAL_SEC = PART2_LBA + PART2_SEC

def rd16(b, o=0): return struct.unpack_from("<H", b, o)[0]
def rd32(b, o=0): return struct.unpack_from("<I", b, o)[0]

# blank image + MBR
with open(IMG, "wb") as f: f.truncate(TOTAL_SEC * 512)
def chs(lba): return b"\xfe\xff\xff"
with open(IMG, "r+b") as f:
    f.seek(446)
    f.write(b"\x80" + chs(PART1_LBA) + b"\x0c" + chs(PART1_LBA+PART1_SEC-1)
            + struct.pack("<II", PART1_LBA, PART1_SEC))
    f.write(b"\x00" + chs(PART2_LBA) + b"\x07" + chs(PART2_LBA+PART2_SEC-1)
            + struct.pack("<II", PART2_LBA, PART2_SEC))
    f.seek(510); f.write(b"\x55\xaa")

# format both partitions
loop = subprocess.check_output(["losetup", "--show", "-fP", IMG], text=True).strip()
base = os.path.basename(loop)
p1, p2 = "/dev/" + base + "p1", "/dev/" + base + "p2"
try:
    subprocess.check_call(["mkfs.fat", "-F32", "-n", "NOVAFAT32", p1],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.check_call(["mkfs.exfat", "-n", "NOVAEXFAT", p2],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
finally:
    subprocess.check_call(["losetup", "-d", loop])

# write FAT32 files via mtools (needs loop only for mkfs; mtools can use offset)
# mtools -i with an image file + partition offset: use @@offset notation
FAT_IMG = IMG + "@@" + str(PART1_LBA * 512)
env = dict(os.environ, MTOOLS_SKIP_CHECK="1", MTOOLSRC="/dev/null")
for name, data in [
    ("FAT32.TXT", b"HELLO FROM FAT32 PARTITION\n"),
    ("README.TXT", b"NOVAOS FAT32 READ TEST OK\n"),
]:
    tmp = "/tmp/" + name
    with open(tmp, "wb") as out: out.write(data)
    subprocess.check_call(["mcopy", "-i", FAT_IMG, "-o", tmp, "::/" + name], env=env,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    os.remove(tmp)

# inject exFAT files by absolute image offsets
PART2_BASE = PART2_LBA * 512
with open(IMG, "rb") as f:
    f.seek(PART2_BASE); boot = f.read(512)
assert boot[3:11] == b"EXFAT   ", "exFAT boot signature missing: %r" % boot[3:11]
bps = 1 << boot[0x6C]
spc = 1 << boot[0x6D]
fat_off = PART2_BASE + rd32(boot, 0x50) * bps
heap_off = PART2_BASE + rd32(boot, 0x58) * bps
root_cluster = rd32(boot, 0x60)
cluster_bytes = bps * spc
clus_off = lambda c: heap_off + (c - 2) * cluster_bytes
fat_ent_off = lambda c: fat_off + c * 4

def name_hash(name):
    h = 0
    for ch in name.encode("utf-16-le"):
        h = ((h << 15) | (h >> 1)) + ch
        h &= 0xFFFF
    return h

def inject(name, data):
    with open(IMG, "r+b") as f:
        c = 2
        while True:
            f.seek(fat_ent_off(c)); e = rd32(f.read(4)) & 0x0FFFFFFF
            if e == 0: break
            c += 1
        f.seek(clus_off(c)); f.write(data)
        f.seek(fat_ent_off(c)); f.write(struct.pack("<I", 0x0FFFFFF8))
        f.seek(clus_off(root_cluster)); rootdir = bytearray(f.read(cluster_bytes))
        # find first fully-zero 64-byte slot (skip mkfs system entries)
        slot = 0
        while slot + 64 <= len(rootdir):
            if all(x == 0 for x in rootdir[slot:slot+64]): break
            slot += 32
        if slot + 64 > len(rootdir): raise RuntimeError("root dir full")
        prim = bytearray(32)
        prim[0], prim[1] = 0x85, 1
        struct.pack_into("<H", prim, 0x0A, 0x20)
        struct.pack_into("<I", prim, 0x14, c)
        struct.pack_into("<I", prim, 0x18, len(data) & 0xFFFFFFFF)
        sec = bytearray(32)
        sec[0], sec[1] = 0xC0, len(name)
        h = name_hash(name)
        sec[2], sec[3] = h & 0xFF, h >> 8
        uni = name.encode("utf-16-le")
        sec[4:4+min(len(uni), 30)] = uni[:30]
        rootdir[slot:slot+32] = prim
        rootdir[slot+32:slot+64] = sec
        f.seek(clus_off(root_cluster)); f.write(rootdir)

inject("EXFAT.TXT", b"HELLO FROM EXFAT PARTITION\n")
inject("DATA.BIN", bytes(range(256)) * 4)
print("OK:", IMG, os.path.getsize(IMG), "bytes; bps=%d spc=%d root=%d" % (bps,spc,root_cluster))
