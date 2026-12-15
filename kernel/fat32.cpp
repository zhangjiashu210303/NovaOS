#include "fat32.h"
#include "ata.h"
#include "heap.h"
#include "serial.h"
#include "format.h"

// Minimal read-only FAT32: MBR partition probe, FAT cluster chains, root
// directory scan with short (8.3) and long (LFN) names, and file reads.
// Same shape as the exFAT driver so the unified Fs* front end can use it.
struct Fat32Vol {
    u64 lba;
    u32 bps;
    u32 spc;
    u32 reserved;
    u32 numFats;
    u32 fatSectors;
    u64 fatLba;       // first FAT (additional FATs follow)
    u64 dataLba;      // start of cluster data area
    u32 clusters;
    u32 rootCluster;
};

static Fat32Vol g_vol;
static bool g_ready = false;

static int ft_ci_cmp(const char* a, const char* b)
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
static inline void wr16(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static inline void wr32(u8* p, u32 v)
{
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}
static inline void struct_pack32(u8* p, u32 v) { wr32(p, v); }

static bool read_sectors(u64 lba, u32 count, void* out)
{
    // ATA driver handles at most 128 sectors per call; chunk larger reads.
    u8* p = (u8*)out;
    while (count) {
        u32 n = count > 128 ? 128 : count;
        if (!AtaReadSectors(lba, (u16)n, p)) return false;
        lba += n; p += (usize)n * g_vol.bps; count -= n;
    }
    return true;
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

static u64 cluster_lba(u32 cluster)
{
    if (cluster < 2) return 0;
    return g_vol.dataLba + (u64)(cluster - 2) * g_vol.spc;
}

static bool read_cluster(u32 cluster, u8* out)
{
    u64 lba = cluster_lba(cluster);
    if (!lba) return false;
    return read_sectors(lba, g_vol.spc, out);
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

// Write one FAT entry into every FAT copy.
static bool set_fat_entry(u32 cluster, u32 value)
{
    if (cluster < 2 || cluster >= g_vol.clusters + 2) return false;
    u64 off = (u64)cluster * 4;
    u64 sectorOff = off / g_vol.bps;
    u32 inSector = (u32)(off % g_vol.bps);
    u8 buf[512];
    if (g_vol.bps > sizeof(buf)) return false;
    value &= 0x0FFFFFFF;
    for (u32 f = 0; f < g_vol.numFats; ++f) {
        u64 sector = g_vol.fatLba + (u64)f * g_vol.fatSectors + sectorOff;
        if (!read_sectors(sector, 1, buf)) return false;
        struct_pack32(buf + inSector, value);
        if (!write_sectors(sector, 1, buf)) return false;
    }
    return true;
}

// Find a free cluster and mark it end-of-chain.  Returns 0 on failure.
static u32 alloc_cluster()
{
    // 2..clusters+1 are data clusters.  Scan FAT for first 0 (free).
    // Start from 2 each time for determinism; images here are small.
    for (u32 c = 2; c < g_vol.clusters + 2; ++c) {
        if (fat_entry(c) == 0) {
            if (set_fat_entry(c, 0x0FFFFFFF)) return c;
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
        set_fat_entry(cluster, 0);
        cluster = next;
    }
}

static bool write_cluster(u32 cluster, const u8* data)
{
    u64 lba = cluster_lba(cluster);
    if (!lba) return false;
    return write_sectors(lba, g_vol.spc, data);
}

static bool probe(u64 lba)
{
    u8 boot[512];
    if (!read_sectors(lba, 1, boot)) return false;
    // FAT32 boot sector: jump instr, "FAT32   " at 0x52, 0x55AA at 510.
    if (memcmp(boot + 0x52, "FAT32   ", 8)) return false;
    u32 bps = rd16(boot + 0x0B);
    u8  spc = boot[0x0D];
    u16 reserved = rd16(boot + 0x0E);
    u8  numFats = boot[0x10];
    u32 fatSz16 = rd16(boot + 0x16);
    u32 fatSz32 = rd32(boot + 0x24);
    u32 rootCluster = rd32(boot + 0x2C);
    if (bps != 512 || spc == 0 || spc > 128 || !reserved || !numFats ||
        fatSz16 != 0 || fatSz32 == 0 || rootCluster < 2) {
        serial_printf("FAT32: bad BPB at LBA %u (bps=%u spc=%u res=%u nf=%u f16=%u f32=%u root=%u)\n",
                      (u32)lba, bps, (u32)spc, (u32)reserved, (u32)numFats,
                      fatSz16, fatSz32, rootCluster);
        return false;
    }
    g_vol.lba = lba;
    g_vol.bps = bps;
    g_vol.spc = spc;
    g_vol.reserved = reserved;
    g_vol.numFats = numFats;
    g_vol.fatSectors = fatSz32;
    g_vol.fatLba = lba + reserved;
    g_vol.dataLba = g_vol.fatLba + (u64)numFats * fatSz32;
    u32 totalSec = rd32(boot + 0x20);
    if (!totalSec) totalSec = rd16(boot + 0x13);
    u64 dataSec = totalSec > (u64)reserved + (u64)numFats * fatSz32
                ? totalSec - reserved - (u64)numFats * fatSz32 : 0;
    g_vol.clusters = (u32)(dataSec / spc) + 2;
    g_vol.rootCluster = rootCluster;
    serial_printf("FAT32: LBA=%u bps=%u spc=%u fats=%u fatsec=%u clusters=%u root=%u\n",
                  (u32)lba, g_vol.bps, g_vol.spc, g_vol.numFats,
                  g_vol.fatSectors, g_vol.clusters, g_vol.rootCluster);
    return true;
}

bool Fat32Init()
{
    g_ready = false;
    u8 mbr[512];
    if (!AtaReadSectors(0, 1, mbr)) return false;
    if (rd16(mbr + 510) != 0xAA55) return false;
    for (int i = 0; i < 4; ++i) {
        const u8* e = mbr + 446 + i * 16;
        u8 type = e[4];
        u32 lba = rd32(e + 8);
        if (!type || !lba) continue;
        // FAT32 partition types: 0x0B, 0x0C, 0x1B, 0x1C.
        if (type != 0x0B && type != 0x0C && type != 0x1B && type != 0x1C) continue;
        if (probe(lba)) { g_ready = true; break; }
    }
    if (!g_ready) serial_printf("FAT32: no partition found\n");
    return g_ready;
}

bool Fat32Ready() { return g_ready; }

// Build one directory listing from a starting cluster chain.  LFN entries
// (attr 0x0F) are accumulated in reverse order before the 8.3 short entry.
struct DirEntry {
    char name[64];
    u64 size;
    u32 cluster;
    bool isDir;
};

static void short_name_to_ascii(const u8* e, char* out, usize cap)
{
    usize o = 0;
    for (int i = 0; i < 8 && o + 1 < cap; ++i) {
        u8 c = e[i];
        if (c == ' ') break;
        out[o++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    if (e[8] != ' ' && o + 1 < cap) {
        out[o++] = '.';
        for (int i = 0; i < 3 && o + 1 < cap; ++i) {
            u8 c = e[8 + i];
            if (c == ' ') break;
            out[o++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
        }
    }
    out[o] = 0;
}

static void decode_lfn(const u8* e, char* out, usize cap, usize& pos)
{
    // LFN entry: order at 0, 13 UTF-16 chars at 1,14,28.
    static const u16 offs[3] = {1, 14, 28};
    for (int k = 0; k < 3; ++k) {
        u16 o = offs[k];
        for (int j = 0; j < 5; ++j) {
            u16 c = rd16(e + o + j * 2);
            if (c == 0 || c == 0xFFFF) return;
            if (pos + 1 < cap)
                out[pos++] = (c < 128) ? (char)c : '?';
        }
    }
}

static int read_dir(u32 start, DirEntry* out, int max)
{
    if (!out || max <= 0) return 0;
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u8* dir = (u8*)kmalloc(clusterSize, 16);
    if (!dir) return 0;
    int count = 0;
    u32 cluster = start;
    u32 guard = 0;
    char pending[64]; usize pendingLen = 0;
    while (cluster >= 2 && cluster < 0x0FFFFFF8 && count < max && guard++ < 65536) {
        if (!read_cluster(cluster, dir)) break;
        for (u32 off = 0; off + 32 <= clusterSize; off += 32) {
            const u8* e = dir + off;
            if (e[0] == 0x00) { pendingLen = 0; goto done; }
            if (e[0] == 0xE5) { pendingLen = 0; continue; }
            u8 attr = e[0x0B];
            if (attr == 0x0F) {
                // LFN entry; order byte high bit marks last in physical order.
                u8 ord = e[0] & 0x1F;
                if ((e[0] & 0x40) || pendingLen == 0) { pendingLen = 0; }
                // LFN entries appear in reverse; rebuild by prepending is hard,
                // so collect in order and reverse at the short entry.
                if (pendingLen + 39 < sizeof(pending)) {
                    char tmp[64]; usize tlen = 0;
                    decode_lfn(e, tmp, sizeof(tmp), tlen);
                    // insert tmp before pending (reverse physical order)
                    usize p = 0;
                    for (usize i = 0; i < tlen && p + 1 < sizeof(pending); ++i) {
                        // shift pending right
                        for (usize k = pendingLen; k > p; --k) pending[k] = pending[k-1];
                        pending[p++] = tmp[i]; ++pendingLen;
                    }
                }
                (void)ord;
                continue;
            }
            // short (8.3) entry
            DirEntry& d = out[count];
            if (pendingLen) {
                usize n = pendingLen < 63 ? pendingLen : 63;
                memcpy(d.name, pending, n); d.name[n] = 0; pendingLen = 0;
            } else {
                short_name_to_ascii(e, d.name, sizeof(d.name));
            }
            // "." and ".." entries: skip
            if (d.name[0] == '.' ) { continue; }
            d.cluster = (u32)rd16(e + 0x1A) | ((u32)rd16(e + 0x14) << 16);
            d.size = rd32(e + 0x1C);
            d.isDir = (attr & 0x10) != 0;
            ++count;
        }
        cluster = fat_entry(cluster);
    }
done:
    kfree(dir);
    return count;
}

int Fat32Snapshot(char (*names)[64], u64* sizes, int max)
{
    if (!g_ready || !names || !sizes || max <= 0) return 0;
    // Need up to 2x entries because LFN uses multiple slots; cap read_dir at max.
    DirEntry* entries = new DirEntry[max > 256 ? 256 : max];
    int cap = max > 256 ? 256 : max;
    int n = read_dir(g_vol.rootCluster, entries, cap);
    int written = 0;
    for (int i = 0; i < n && written < max; ++i) {
        if (entries[i].isDir) continue;
        strncpy(names[written], entries[i].name, 63);
        names[written][63] = 0;
        sizes[written] = entries[i].size;
        ++written;
    }
    delete[] entries;
    return written;
}

// Locate a short-name directory entry's physical slot in the root chain.
// Also reports the first free/deleted slot for creation.  Returns true when
// the named entry was found (outCluster/outOffset valid).
struct Slot { u32 cluster; u32 offset; };
static bool dir_locate(const char* name, Slot* found, Slot* freeSlot)
{
    if (found) { found->cluster = 0; found->offset = 0; }
    if (freeSlot) { freeSlot->cluster = 0; freeSlot->offset = 0; }
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u8* dir = (u8*)kmalloc(clusterSize, 16);
    if (!dir) return false;
    bool ok = false;
    u32 cluster = g_vol.rootCluster;
    u32 guard = 0;
    while (cluster >= 2 && cluster < 0x0FFFFFF8 && guard++ < 65536) {
        if (!read_cluster(cluster, dir)) break;
        for (u32 off = 0; off + 32 <= clusterSize; off += 32) {
            u8* e = dir + off;
            u8 first = e[0];
            if (first == 0x00) {
                if (freeSlot && !freeSlot->cluster) {
                    freeSlot->cluster = cluster; freeSlot->offset = off;
                }
                break;                 // end of directory
            }
            if (first == 0xE5) {
                if (freeSlot && !freeSlot->cluster) {
                    freeSlot->cluster = cluster; freeSlot->offset = off;
                }
                continue;
            }
            u8 attr = e[0x0B];
            if (attr == 0x0F || (attr & 0x08)) continue;   // LFN / volume label
            char nm[64];
            short_name_to_ascii(e, nm, sizeof(nm));
            if (ft_ci_cmp(nm, name) == 0) {
                if (found) { found->cluster = cluster; found->offset = off; }
                ok = true;
                break;
            }
        }
        if (ok) break;
        if (freeSlot && freeSlot->cluster) {
            // keep scanning for a possible name match before falling back
        }
        cluster = fat_entry(cluster);
    }
    kfree(dir);
    return ok;
}

// Read one 32-byte directory slot, patch, and write its cluster back.
static bool dir_patch(const Slot& s, u32 firstCluster, u32 size)
{
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u8* dir = (u8*)kmalloc(clusterSize, 16);
    if (!dir) return false;
    if (!read_cluster(s.cluster, dir)) { kfree(dir); return false; }
    u8* e = dir + s.offset;
    // FAT32 dir entry: 0x14 = high 16 bits, 0x1A = low 16 bits of cluster.
    wr16(e + 0x14, (u16)(firstCluster >> 16));
    wr16(e + 0x1A, (u16)(firstCluster & 0xFFFF));
    wr32(e + 0x1C, size);
    bool ok = write_cluster(s.cluster, dir);
    kfree(dir);
    return ok;
}

static bool write_to_chain(u32 firstCluster, u64 fileSize, const u8* data,
                           usize size, bool append, u32* outFirst, u64* outSize)
{
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u64 start = append ? fileSize : 0;
    u64 end = start + size;
    u32 cluster = firstCluster;
    u32 prev = 0;

    // Walk to the cluster containing 'start', extending the chain as needed.
    u64 covered = 0;
    u32 guard = 0;
    while (cluster >= 2 && cluster < 0x0FFFFFF8 && covered + clusterSize <= start) {
        prev = cluster;
        cluster = fat_entry(cluster);
        covered += clusterSize;
        if (guard++ > 65536) return false;
    }
    // If starting beyond current chain end, allocate missing clusters.
    if (start > fileSize && (cluster < 2 || cluster >= 0x0FFFFFF8)) {
        u32 need = (u32)((start - fileSize + clusterSize - 1) / clusterSize);
        for (u32 i = 0; i < need; ++i) {
            u32 nc = alloc_cluster();
            if (!nc) return false;
            if (prev >= 2) set_fat_entry(prev, nc);
            else firstCluster = nc;
            prev = nc; cluster = nc;
        }
        covered = start - (start % clusterSize);
    }

    u8* buf = (u8*)kmalloc(clusterSize, 16);
    if (!buf) return false;
    u64 pos = start;
    usize done = 0;
    while (done < size) {
        if (cluster < 2 || cluster >= 0x0FFFFFF8) {
            u32 nc = alloc_cluster();
            if (!nc) { kfree(buf); return false; }
            if (prev >= 2) set_fat_entry(prev, nc);
            else firstCluster = nc;
            cluster = nc;
        }
        // Zero the cluster so partial writes leave clean padding.
        memset(buf, 0, clusterSize);
        u64 inCluster = pos - covered;
        if (inCluster > clusterSize) inCluster = clusterSize;
        usize take = clusterSize - (usize)inCluster;
        if (take > size - done) take = size - done;
        memcpy(buf + (usize)inCluster, data + done, take);
        if (!write_cluster(cluster, buf)) { kfree(buf); return false; }
        done += take; pos += take;
        prev = cluster;
        u32 next = fat_entry(cluster);
        if (next >= 2 && next < 0x0FFFFFF8) { cluster = next; covered += clusterSize; }
        else { cluster = 0; covered += clusterSize; }
    }
    kfree(buf);
    *outFirst = firstCluster;
    *outSize = end;
    return true;
}

static u32 find_cluster(const char* name, u64* outSize)
{
    DirEntry* entries = new DirEntry[256];
    int n = read_dir(g_vol.rootCluster, entries, 256);
    u32 cluster = 0;
    if (outSize) *outSize = 0;
    for (int i = 0; i < n; ++i) {
        if (ft_ci_cmp(entries[i].name, name) == 0 && !entries[i].isDir) {
            cluster = entries[i].cluster;
            if (outSize) *outSize = entries[i].size;
            break;
        }
    }
    delete[] entries;
    return cluster;
}

usize Fat32FileSize(const char* name)
{
    if (!g_ready || !name) return 0;
    u64 size = 0;
    find_cluster(name, &size);
    return (usize)size;
}

usize Fat32ReadFile(const char* name, void* out, usize cap)
{
    if (!g_ready || !name || !out) return 0;
    u64 size = 0;
    u32 cluster = find_cluster(name, &size);
    if (cluster < 2) return 0;
    u64 want = size > cap ? cap : size;
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u8* buf = (u8*)kmalloc(clusterSize, 16);
    if (!buf) return 0;
    u8* p = (u8*)out;
    u64 done = 0;
    u32 guard = 0;
    while (cluster >= 2 && cluster < 0x0FFFFFF8 && done < want && guard++ < 65536) {
        if (!read_cluster(cluster, buf)) break;
        u64 take = want - done;
        if (take > clusterSize) take = clusterSize;
        memcpy(p + done, buf, (usize)take);
        done += take;
        cluster = fat_entry(cluster);
    }
    kfree(buf);
    return (usize)done;
}

// Build an 8.3 short name from a user name (best effort ASCII).
static void make_short_name(const char* name, u8 out[11])
{
    memset(out, ' ', 11);
    const char* dot = nullptr;
    for (const char* p = name; *p; ++p) if (*p == '.') { dot = p; break; }
    usize baseLen = dot ? (usize)(dot - name) : strlen(name);
    usize extLen = dot ? strlen(dot + 1) : 0;
    if (baseLen > 8) baseLen = 8;
    if (extLen > 3) extLen = 3;
    for (usize i = 0; i < 8; ++i) {
        char c = i < baseLen ? name[i] : ' ';
        if (c >= 'a' && c <= 'z') c -= 32;
        out[i] = (c >= 0x20 && c < 0x7F) ? (u8)c : (u8)'?';
    }
    for (usize i = 0; i < 3; ++i) {
        char c = i < extLen ? dot[1 + i] : ' ';
        if (c >= 'a' && c <= 'z') c -= 32;
        out[8 + i] = (c >= 0x20 && c < 0x7F) ? (u8)c : (u8)'?';
    }
}

bool Fat32Create(const char* name)
{
    if (!g_ready || !name || !*name) return false;
    Slot found, freeSlot;
    if (dir_locate(name, &found, &freeSlot)) return false;   // exists
    if (!freeSlot.cluster) return false;                    // directory full
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u8* dir = (u8*)kmalloc(clusterSize, 16);
    if (!dir) return false;
    if (!read_cluster(freeSlot.cluster, dir)) { kfree(dir); return false; }
    u8* e = dir + freeSlot.offset;
    memset(e, 0, 32);
    make_short_name(name, e);
    e[0x0B] = 0x20;                                         // archive
    wr16(e + 0x14, 0); wr16(e + 0x1A, 0); wr32(e + 0x1C, 0); // empty
    bool ok = write_cluster(freeSlot.cluster, dir);
    kfree(dir);
    serial_printf("FAT32: created '%s' at cluster=%u off=%u ok=%u\n",
                  name, freeSlot.cluster, freeSlot.offset, (u32)ok);
    return ok;
}

bool Fat32WriteFile(const char* name, const void* data, usize size, bool append)
{
    if (!g_ready || !name || !data) return false;
    Slot found;
    if (!dir_locate(name, &found, nullptr)) return false;    // must exist
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u8* dir = (u8*)kmalloc(clusterSize, 16);
    if (!dir) return false;
    if (!read_cluster(found.cluster, dir)) { kfree(dir); return false; }
    u8* e = dir + found.offset;
    u32 first = (u32)rd16(e + 0x1A) | ((u32)rd16(e + 0x14) << 16);
    u32 curSize = rd32(e + 0x1C);
    kfree(dir);

    u32 newFirst;
    u64 newSize;
    // Fresh overwrite: drop old chain and start from a new cluster.
    if (!append && size) {
        if (first >= 2) free_chain(first);
        first = 0; curSize = 0;
    }
    if (size == 0 && !append) {
        if (first >= 2) free_chain(first);
        return dir_patch(found, 0, 0);
    }
    if (!write_to_chain(first, curSize, (const u8*)data, size, append,
                        &newFirst, &newSize))
        return false;
    bool ok = dir_patch(found, newFirst, (u32)newSize);
    serial_printf("FAT32: wrote '%s' size=%u append=%u ok=%u\n",
                  name, (u32)size, (u32)append, (u32)ok);
    return ok;
}

bool Fat32Delete(const char* name)
{
    if (!g_ready || !name) return false;
    Slot found;
    if (!dir_locate(name, &found, nullptr)) return false;
    usize clusterSize = (usize)g_vol.bps * g_vol.spc;
    u8* dir = (u8*)kmalloc(clusterSize, 16);
    if (!dir) return false;
    if (!read_cluster(found.cluster, dir)) { kfree(dir); return false; }
    u8* e = dir + found.offset;
    u32 first = (u32)rd16(e + 0x1A) | ((u32)rd16(e + 0x14) << 16);
    e[0] = 0xE5;                                            // deleted marker
    bool ok = write_cluster(found.cluster, dir);
    kfree(dir);
    if (ok && first >= 2) free_chain(first);
    serial_printf("FAT32: deleted '%s' ok=%u\n", name, (u32)ok);
    return ok;
}
