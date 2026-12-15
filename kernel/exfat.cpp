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
    serial_printf("EXFAT: LBA=%u bps=%u spc=%u clusters=%u root=%u\n",
                  (u32)lba, g_vol.bps, g_vol.spc, g_vol.clusters, g_vol.rootCluster);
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
