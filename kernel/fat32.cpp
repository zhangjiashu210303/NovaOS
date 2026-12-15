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
