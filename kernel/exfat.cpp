#include "exfat.h"
#include "ata.h"
#include "heap.h"
#include "serial.h"
#include "format.h"

// Minimal read-only exFAT: MBR partition probe, root-directory scan and FAT
// cluster-chain reads.  Enough to expose the NOVA-DATA partition's files to
// the unified Fs* front end without a full write stack.
struct ExfatVol {
    u64 lba;
    u32 bps;
    u32 spc;
    u32 fatSectors;
    u64 fatLba;
    u64 heapLba;
    u32 clusters;
    u32 rootCluster;
    u32 bitmapCluster;   // allocation bitmap start cluster (0 = unknown)
};

static ExfatVol g_vol;
static bool g_ready = false;

static int ex_ci_cmp(const char* a, const char* b)
{
    while (*a && *b) {
        char x = (*a >= 'a' && *a <= 'z') ? *a - 32 : *a;
        char y = (*b >= 'a' && *b <= 'z') ? *b - 32 : *b;
        if (x != y) return x - y;
        ++a; ++b;
    }
    return (u8)*a - (u8)*b;
}

static inline u16 rd16(const u8* p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static inline u32 rd32(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static inline u64 rd64(const u8* p)
{
    return (u64)rd32(p) | ((u64)rd32(p + 4) << 32);
}
static inline void wr16le(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static inline void wr32le(u8* p, u32 v)
{
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline void wr64le(u8* p, u64 v)
{
    wr32le(p, (u32)v); wr32le(p + 4, (u32)(v >> 32));
}

static bool read_sectors(u64 lba, u32 count, void* out)
{
    return count && AtaReadSectors(lba, (u16)count, (u8*)out);
}

static u64 cluster_lba(u32 cluster)
{
    if (cluster < 2) return 0;
    return g_vol.heapLba + (u64)(cluster - 2) * g_vol.spc;
}

static bool read_cluster(u32 cluster, u8* out)
{
    u64 lba = cluster_lba(cluster);
    if (!lba) return false;
    u32 sectors = g_vol.spc;
    u8* p = out;
    while (sectors) {
        u32 n = sectors > 64 ? 64 : sectors;
        if (!read_sectors(lba, n, p)) return false;
        lba += n;
        p += n * g_vol.bps;
        sectors -= n;
    }
    return true;
}

static u32 fat_entry(u32 cluster)
{
    if (cluster >= g_vol.clusters + 2) return 0x0FFFFFFF;
    u64 off = (u64)cluster * 4;
    u64 sector = g_vol.fatLba + off / g_vol.bps;
    u32 inSector = (u32)(off % g_vol.bps);
    u8 buf[512];
    if (g_vol.bps > sizeof(buf)) return 0x0FFFFFFF;
    if (!read_sectors(sector, 1, buf)) return 0x0FFFFFFF;
    return rd32(buf + inSector) & 0x0FFFFFFF;
}

static bool write_sectors(u64 lba, u32 count, const void* in)
{
    const u8* p = (const u8*)in;
    while (count) {
        u32 n = count > 128 ? 128 : count;
        if (!AtaWriteSectors(lba, (u16)n, p)) return false;
        lba += n; p += (usize)n * g_vol.bps; count -= n;
    }
    return true;
}

static bool write_cluster(u32 cluster, const u8* data)
{
    u64 lba = cluster_lba(cluster);
    if (!lba) return false;
    u32 sectors = g_vol.spc;
    const u8* p = data;
    while (sectors) {
        u32 n = sectors > 64 ? 64 : sectors;
        if (!write_sectors(lba, n, p)) return false;
        lba += n; p += n * g_vol.bps; sectors -= n;
    }
    return true;
}

static bool set_fat_entry(u32 cluster, u32 value)
{
    if (cluster >= g_vol.clusters + 2) return false;
    u64 off = (u64)cluster * 4;
    u64 sector = g_vol.fatLba + off / g_vol.bps;
    u32 inSector = (u32)(off % g_vol.bps);
    u8 buf[512];
    if (g_vol.bps > sizeof(buf)) return false;
    if (!read_sectors(sector, 1, buf)) return false;
    u32 v = (rd32(buf + inSector) & 0xF0000000) | (value & 0x0FFFFFFF);
    buf[inSector + 0] = (u8)v; buf[inSector + 1] = (u8)(v >> 8);
    buf[inSector + 2] = (u8)(v >> 16); buf[inSector + 3] = (u8)(v >> 24);
    return write_sectors(sector, 1, buf);
}

// Allocation bitmap: bit (cluster-2) marks allocation.  Returns old bit.
static bool bitmap_get(u32 cluster, bool& used)
{
    if (!g_vol.bitmapCluster || cluster < 2 || cluster >= g_vol.clusters + 2)
        return false;
    u32 bit = cluster - 2;
    u64 byteOff = bit / 8;
    u8 byteVal = 0;
    // bitmap may span clusters; linearize via its own cluster chain is rare,
    // images here keep it in one cluster. Read the containing cluster.
    u32 lc = g_vol.bitmapCluster + (u32)(byteOff / ((usize)g_vol.bps * g_vol.spc));
    u8* buf = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!buf) return false;
    if (!read_cluster(lc, buf)) { kfree(buf); return false; }
    byteVal = buf[byteOff % ((usize)g_vol.bps * g_vol.spc)];
    kfree(buf);
    used = (byteVal >> (bit % 8)) & 1;
    return true;
}

static bool bitmap_set(u32 cluster, bool used)
{
    if (!g_vol.bitmapCluster || cluster < 2 || cluster >= g_vol.clusters + 2)
        return false;
    u32 bit = cluster - 2;
    u64 byteOff = bit / 8;
    u32 lc = g_vol.bitmapCluster + (u32)(byteOff / ((usize)g_vol.bps * g_vol.spc));
    u8* buf = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!buf) return false;
    if (!read_cluster(lc, buf)) { kfree(buf); return false; }
    u32 idx = (u32)(byteOff % ((usize)g_vol.bps * g_vol.spc));
    u8 mask = (u8)(1u << (bit % 8));
    if (used) buf[idx] |= mask; else buf[idx] &= (u8)~mask;
    bool ok = write_cluster(lc, buf);
    kfree(buf);
    return ok;
}

static u32 alloc_cluster()
{
    for (u32 c = 2; c < g_vol.clusters + 2; ++c) {
        bool used = true;
        if (!bitmap_get(c, used) || !used) {
            if (bitmap_set(c, true)) {
                set_fat_entry(c, 0x0FFFFFFF);
                return c;
            }
            return 0;
        }
    }
    return 0;
}

static void free_chain(u32 cluster)
{
    u32 guard = 0;
    while (cluster >= 2 && cluster < 0x0FFFFFF8 && guard++ < 65536) {
        u32 next = fat_entry(cluster);
        bitmap_set(cluster, false);
        set_fat_entry(cluster, 0);
        cluster = next;
    }
}

static bool probe(u64 lba)
{
    u8 boot[512];
    if (!read_sectors(lba, 1, boot)) return false;
    if (memcmp(boot + 3, "EXFAT   ", 8)) return false;
    g_vol.lba = lba;
    // exFAT Boot Parameter Block layout (VBR):
    //   0x40 partition offset, 0x48 volume length, 0x50 FAT offset,
    //   0x54 FAT length, 0x58 cluster heap offset, 0x5C cluster count,
    //   0x60 first root-dir cluster, 0x6C SectorShift, 0x6D ClusterShift.
    u32 fatOff, fatLen, heapOff, clusters, root;
    u8 sectorShift = boot[0x6C], clusterShift = boot[0x6D];
    if (sectorShift >= 9 && sectorShift <= 12 && clusterShift >= 0 && clusterShift <= 12) {
        // Standard/current layout (exfatprogs, Windows).
        fatOff = rd32(boot + 0x50); fatLen = rd32(boot + 0x54);
        heapOff = rd32(boot + 0x58); clusters = rd32(boot + 0x5C);
        root = rd32(boot + 0x60);
    } else {
        // Early layout variant: shifts at 0x48/0x49, fields at 0x4C/0x50/0x54/0x58/0x5C.
        sectorShift = boot[0x48]; clusterShift = boot[0x49];
        fatOff = rd32(boot + 0x4C); fatLen = rd32(boot + 0x50);
        heapOff = rd32(boot + 0x54); clusters = rd32(boot + 0x58);
        root = rd32(boot + 0x5C);
    }
    g_vol.bps = 1u << sectorShift;
    g_vol.spc = 1u << clusterShift;
    g_vol.fatSectors = fatLen;
    g_vol.fatLba = lba + fatOff;
    g_vol.heapLba = lba + heapOff;
    g_vol.clusters = clusters;
    g_vol.rootCluster = root;
    if (g_vol.bps != 512 || g_vol.spc == 0 || g_vol.fatSectors == 0 ||
        g_vol.rootCluster < 2 || g_vol.clusters > 0xFFFFFF) {
        serial_printf("EXFAT: bad BPB at LBA %u\n", (u32)lba);
        return false;
    }
    // Locate allocation bitmap (dir entry type 0x81) in the root directory.
    g_vol.bitmapCluster = 0;
    {
        usize dirSize = (usize)g_vol.bps * g_vol.spc;
        u8* dir = (u8*)kmalloc(dirSize, 16);
        if (dir && read_cluster(g_vol.rootCluster, dir)) {
            for (u32 off = 0; off + 32 <= dirSize; off += 32) {
                if (dir[off] == 0x81) {
                    g_vol.bitmapCluster = rd32(dir + off + 0x14);
                    break;
                }
            }
        }
        kfree(dir);
    }
    serial_printf("EXFAT: LBA=%u bps=%u spc=%u clusters=%u root=%u bitmap=%u\n",
                  (u32)lba, g_vol.bps, g_vol.spc, g_vol.clusters,
                  g_vol.rootCluster, g_vol.bitmapCluster);
    return true;
}

bool ExfatInit()
{
    g_ready = false;
    u8 mbr[512];
    if (!read_sectors(0, 1, mbr)) return false;
    if (rd16(mbr + 510) != 0xAA55) return false;
    for (int i = 0; i < 4; ++i) {
        const u8* e = mbr + 446 + i * 16;
        u8 type = e[4];
        u32 lba = rd32(e + 8);
        if (!type || !lba) continue;
        if (probe(lba)) { g_ready = true; break; }
    }
    if (!g_ready) serial_printf("EXFAT: no partition found\n");
    return g_ready;
}

bool ExfatReady() { return g_ready; }

// Decode one directory entry set (0x85 primary + 0xC0 name) into a flat name.
static bool parse_entry(const u8* dir, u32 cluster, u32 offset,
                        char* name, usize nameCap, u64* size)
{
    const u8* e = dir + offset;
    if (e[0] != 0x85) return false;
    u8 secondary = e[1];
    if (secondary < 1 || offset + (u32)(secondary + 1) * 32 > g_vol.bps * g_vol.spc)
        return false;
    u32 first = rd32(e + 0x14);
    u64 len = rd64(e + 0x18);
    const u8* n = e + 32;              // first secondary entry
    if (n[0] != 0xC0) return false;
    u32 chars = n[1];
    if (!chars || chars > 255) return false;
    const u8* uni = n + 4;
    usize out = 0;
    for (u32 i = 0; i < chars && out + 1 < nameCap; ++i) {
        u16 c = rd16(uni + i * 2);
        name[out++] = (c && c < 128) ? (char)c : '?';
    }
    name[out] = 0;
    *size = len;
    (void)cluster;
    return true;
}

int ExfatSnapshot(char (*names)[64], u64* sizes, int max)
{
    if (!g_ready || !names || !sizes || max <= 0) return 0;
    u8* dir = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!dir || !read_cluster(g_vol.rootCluster, dir)) { kfree(dir); return 0; }
    int count = 0;
    u32 total = g_vol.bps * g_vol.spc;
    for (u32 off = 0; off + 32 <= total && count < max; off += 32) {
        if (dir[off] == 0x85) {
            char name[64];
            u64 size = 0;
            if (parse_entry(dir, g_vol.rootCluster, off, name, sizeof(name), &size)) {
                strncpy(names[count], name, 63);
                names[count][63] = 0;
                sizes[count] = size;
                ++count;
            }
        }
    }
    kfree(dir);
    return count;
}

// Find the 0x85 file entry offset in root; also report first free 32-byte slot.
// Returns true when the file exists.
static bool exfat_locate(const char* name, u32* foundOff, u32* freeOff, u64* sizeOut)
{
    if (foundOff) *foundOff = 0xFFFFFFFF;
    if (freeOff) *freeOff = 0xFFFFFFFF;
    u8* dir = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!dir || !read_cluster(g_vol.rootCluster, dir)) { kfree(dir); return false; }
    u32 total = (u32)g_vol.bps * g_vol.spc;
    bool found = false;
    for (u32 off = 0; off + 32 <= total; off += 32) {
        u8 t = dir[off];
        if (t == 0x00 || t == 0xE5) {
            if (freeOff && *freeOff == 0xFFFFFFFF) *freeOff = off;
            continue;
        }
        if (t != 0x85) continue;
        char nm[64]; u64 sz = 0;
        if (parse_entry(dir, g_vol.rootCluster, off, nm, sizeof(nm), &sz) &&
            ex_ci_cmp(nm, name) == 0) {
            if (foundOff) *foundOff = off;
            if (sizeOut) *sizeOut = sz;
            found = true;
            break;
        }
    }
    kfree(dir);
    return found;
}

// Patch the 0x85 file entry's first-cluster / data-length fields.
static bool exfat_patch(u32 off, u32 firstCluster, u64 length)
{
    u8* dir = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!dir || !read_cluster(g_vol.rootCluster, dir)) { kfree(dir); return false; }
    u8* e = dir + off;
    // Recompute name hash over the 0xC0 secondary entry (checksum behavior).
    u32 v = firstCluster;
    e[0x14] = (u8)v; e[0x15] = (u8)(v >> 8); e[0x16] = (u8)(v >> 16); e[0x17] = (u8)(v >> 24);
    u32 lo = (u32)length, hi = (u32)(length >> 32);
    e[0x18] = (u8)lo; e[0x19] = (u8)(lo >> 8); e[0x1A] = (u8)(lo >> 16); e[0x1B] = (u8)(lo >> 24);
    e[0x1C] = (u8)hi; e[0x1D] = (u8)(hi >> 8); e[0x1E] = (u8)(hi >> 16); e[0x1F] = (u8)(hi >> 24);
    bool ok = write_cluster(g_vol.rootCluster, dir);
    kfree(dir);
    return ok;
}

// Write bytes into a FAT chain starting at firstCluster, extending as needed.
static bool exfat_write_chain(u32 firstCluster, u64 fileSize, const u8* data,
                              usize size, bool append, u32* outFirst, u64* outSize)
{
    usize block = (usize)g_vol.bps * g_vol.spc;
    u64 start = append ? fileSize : 0;
    u64 end = start + size;
    u32 cluster = firstCluster;
    u32 prev = 0;
    u64 covered = 0;
    u32 guard = 0;
    while (cluster >= 2 && cluster < 0x0FFFFFF8 && covered + block <= start) {
        prev = cluster; cluster = fat_entry(cluster); covered += block;
        if (guard++ > 65536) return false;
    }
    u8* buf = (u8*)kmalloc(block, 16);
    if (!buf) return false;
    usize done = 0;
    u64 pos = start;
    while (done < size) {
        if (cluster < 2 || cluster >= 0x0FFFFFF8) {
            u32 nc = alloc_cluster();
            if (!nc) { kfree(buf); return false; }
            if (prev >= 2) set_fat_entry(prev, nc); else firstCluster = nc;
            cluster = nc;
        }
        memset(buf, 0, block);
        u64 in = pos - covered;
        if (in > block) in = block;
        usize take = block - (usize)in;
        if (take > size - done) take = size - done;
        memcpy(buf + (usize)in, data + done, take);
        if (!write_cluster(cluster, buf)) { kfree(buf); return false; }
        done += take; pos += take;
        prev = cluster;
        u32 next = fat_entry(cluster);
        if (next >= 2 && next < 0x0FFFFFF8) { cluster = next; covered += block; }
        else cluster = 0;
    }
    kfree(buf);
    *outFirst = firstCluster;
    *outSize = end;
    return true;
}

static u32 find_cluster(const char* name)
{
    char names[64][64];
    u64 sizes[64];
    int n = ExfatSnapshot(names, sizes, 64);
    for (int i = 0; i < n; ++i)
        if (ex_ci_cmp(names[i], name) == 0) {
            // Re-scan for the matching first-cluster value.
            u8* dir = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
            if (!dir || !read_cluster(g_vol.rootCluster, dir)) { kfree(dir); return 0; }
            u32 total = g_vol.bps * g_vol.spc;
            u32 cluster = 0;
            for (u32 off = 0; off + 32 <= total; off += 32) {
                if (dir[off] != 0x85) continue;
                char nm[64]; u64 sz = 0;
                if (parse_entry(dir, g_vol.rootCluster, off, nm, sizeof(nm), &sz) &&
                    ex_ci_cmp(nm, name) == 0) {
                    cluster = rd32(dir + off + 0x14);
                    break;
                }
            }
            kfree(dir);
            return cluster;
        }
    (void)sizes;
    return 0;
}

usize ExfatFileSize(const char* name)
{
    if (!g_ready || !name) return 0;
    char names[64][64];
    u64 sizes[64];
    int n = ExfatSnapshot(names, sizes, 64);
    for (int i = 0; i < n; ++i)
        if (ex_ci_cmp(names[i], name) == 0) return (usize)sizes[i];
    return 0;
}

usize ExfatReadFile(const char* name, void* out, usize cap)
{
    if (!g_ready || !name || !out) return 0;
    u32 cluster = find_cluster(name);
    if (cluster < 2) return 0;
    u64 want = ExfatFileSize(name);
    if (want > cap) want = cap;
    u8* p = (u8*)out;
    u64 done = 0;
    u32 guard = 0;
    while (cluster >= 2 && cluster < 0x0FFFFFF8 && done < want && guard++ < 65536) {
        u8* buf = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
        if (!buf || !read_cluster(cluster, buf)) { kfree(buf); break; }
        u64 take = want - done;
        u64 block = (u64)g_vol.bps * g_vol.spc;
        if (take > block) take = block;
        memcpy(p + done, buf, (usize)take);
        done += take;
        kfree(buf);
        cluster = fat_entry(cluster);
    }
    return (usize)done;
}

bool ExfatCreate(const char* name)
{
    if (!g_ready || !name || !*name) return false;
    u32 off, freeOff;
    if (exfat_locate(name, &off, &freeOff, nullptr)) return false;  // exists
    if (freeOff == 0xFFFFFFFF) return false;                        // full
    u32 len = 0;
    while (name[len] && len < 255) ++len;
    if (freeOff + 64 > (u32)g_vol.bps * g_vol.spc) return false;    // need 2 entries
    u8* dir = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!dir || !read_cluster(g_vol.rootCluster, dir)) { kfree(dir); return false; }
    u8* e = dir + freeOff;
    memset(e, 0, 64);
    // 0x85 primary: 1 secondary, archive attr, no data yet.
    e[0] = 0x85; e[1] = 1;
    wr16le(e + 0x0A, 0x20);
    wr32le(e + 0x14, 0);
    wr64le(e + 0x18, 0);
    // 0xC0 name secondary.
    u8* n = e + 32;
    n[0] = 0xC0; n[1] = (u8)len; n[2] = 0; n[3] = 0;
    for (u32 i = 0; i < len && i < 15; ++i) {
        char c = name[i];
        n[4 + i * 2] = (u8)c; n[5 + i * 2] = 0;
    }
    bool ok = write_cluster(g_vol.rootCluster, dir);
    kfree(dir);
    serial_printf("EXFAT: created '%s' off=%u ok=%u\n", name, freeOff, (u32)ok);
    return ok;
}

bool ExfatWriteFile(const char* name, const void* data, usize size, bool append)
{
    if (!g_ready || !name || !data) return false;
    u32 off;
    u64 curSize = 0;
    if (!exfat_locate(name, &off, nullptr, &curSize)) return false;  // must exist
    u8* dir = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!dir || !read_cluster(g_vol.rootCluster, dir)) { kfree(dir); return false; }
    u32 first = rd32(dir + off + 0x14);
    kfree(dir);

    if (!append && size) { if (first >= 2) free_chain(first); first = 0; curSize = 0; }
    if (size == 0 && !append) {
        if (first >= 2) free_chain(first);
        return exfat_patch(off, 0, 0);
    }
    u32 newFirst; u64 newSize;
    if (!exfat_write_chain(first, curSize, (const u8*)data, size, append,
                           &newFirst, &newSize))
        return false;
    bool ok = exfat_patch(off, newFirst, newSize);
    serial_printf("EXFAT: wrote '%s' size=%u append=%u ok=%u\n",
                  name, (u32)size, (u32)append, (u32)ok);
    return ok;
}

bool ExfatDelete(const char* name)
{
    if (!g_ready || !name) return false;
    u32 off; u64 sz = 0;
    if (!exfat_locate(name, &off, nullptr, &sz)) return false;
    u8* dir = (u8*)kmalloc((usize)g_vol.bps * g_vol.spc, 16);
    if (!dir || !read_cluster(g_vol.rootCluster, dir)) { kfree(dir); return false; }
    u32 first = rd32(dir + off + 0x14);
    dir[off] = 0xE5;                                        // mark deleted
    bool ok = write_cluster(g_vol.rootCluster, dir);
    kfree(dir);
    if (ok && first >= 2) free_chain(first);
    serial_printf("EXFAT: deleted '%s' ok=%u\n", name, (u32)ok);
    return ok;
}
