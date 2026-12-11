#include "fat32.h"
#include "blockdev.h"
#include "serial.h"

// FAT32 driver.  All on-disk structures are little-endian; helper rd16/rd32
// and wr16/wr32 handle decoding/encoding explicitly.

static inline u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
static inline u32 rd32(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static inline void wr16(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
static inline void wr32(u8* p, u32 v) {
    p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24);
}

#define FAT_FREE        0x00000000u
#define FAT_BAD         0x0FFFFFF7u
#define FAT_EOC_MIN     0x0FFFFFF8u
#define FAT_MASK        0x0FFFFFFFu
#define DIR_ATTR_LFN    0x0F
#define DIR_ATTR_DIR    0x10
#define DIR_ATTR_VOL    0x08
#define DIR_ENTRY_FREE  0xE5
#define DIR_ENTRY_END   0x00

static u64 clus_lba(const Fat32Volume* v, u32 clus)
{
    return v->dataLba + (u64)(clus - 2) * v->sectorsPerCluster;
}

static bool read_sectors(const Fat32Volume* v, u64 lba, u32 n, void* buf)
{
    return BdRead(v->bd, v->partLba + lba, n, buf);
}
static bool write_sectors(const Fat32Volume* v, u64 lba, u32 n, const void* buf)
{
    return BdWrite(v->bd, v->partLba + lba, n, buf);
}

// ---- FAT entry access -------------------------------------------------------

static u32 fat_get(Fat32Volume* v, u32 clus)
{
    u64 off = (u64)clus * 4;
    u64 sec = v->fatLba[0] + off / v->bytesPerSector;
    u32 in = (u32)(off % v->bytesPerSector);
    u8 buf[512];
    if (!read_sectors(v, sec, 1, buf)) return FAT_BAD;
    return rd32(buf + in) & FAT_MASK;
}

static bool fat_set(Fat32Volume* v, u32 clus, u32 value)
{
    u64 off = (u64)clus * 4;
    u64 sec = off / v->bytesPerSector;
    u32 in = (u32)(off % v->bytesPerSector);
    u8 buf[512];
    // Write to both FAT copies.
    for (u8 f = 0; f < v->numFats; ++f) {
        if (!read_sectors(v, v->fatLba[f] + sec, 1, buf)) return false;
        wr32(buf + in, value & FAT_MASK);
        if (!write_sectors(v, v->fatLba[f] + sec, 1, buf)) return false;
    }
    return true;
}

static bool is_eoc(u32 c) { return c >= FAT_EOC_MIN; }

// Allocate one free cluster, updating FSInfo hint and free count.
static u32 fat_alloc(Fat32Volume* v)
{
    u32 start = v->nextFree < 2 ? 2 : v->nextFree;
    if (start >= v->clusterCount + 2) start = 2;
    for (u32 probe = 0; probe < 2; ++probe) {
        for (u32 c = start; c < v->clusterCount + 2; ++c) {
            u32 val = fat_get(v, c);
            if (val == FAT_FREE) {
                if (!fat_set(v, c, FAT_EOC_MIN)) return 0;
                v->nextFree = c + 1 < v->clusterCount + 2 ? c + 1 : 2;
                if (v->freeCount > 0) --v->freeCount;
                return c;
            }
        }
        start = 2; // wrap for second probe
    }
    return 0;
}

static bool fat_free_chain(Fat32Volume* v, u32 clus)
{
    u32 guard = 0;
    while (clus >= 2 && !is_eoc(clus) && clus != FAT_BAD && guard++ < v->clusterCount) {
        u32 next = fat_get(v, clus);
        if (!fat_set(v, clus, FAT_FREE)) return false;
        if (v->freeCount < v->clusterCount) ++v->freeCount;
        clus = next;
    }
    return true;
}

// ---- Mount / FSInfo ---------------------------------------------------------

bool Fat32Mount(Fat32Volume* v, int bd, u64 partLba, u64 totalSectors)
{
    memset(v, 0, sizeof(*v));
    v->bd = bd;
    v->partLba = partLba;
    v->totalSectors = totalSectors;

    u8 boot[512];
    if (!BdRead(bd, partLba, 1, boot)) return false;
    if (boot[510] != 0x55 || boot[511] != 0xAA) return false;

    u16 bps = rd16(boot + 11);
    u8 spc = boot[13];
    u16 reserved = rd16(boot + 14);
    u8 numFats = boot[16];
    u32 fatSize = rd32(boot + 36);
    u32 rootClus = rd32(boot + 44);
    u16 fsinfo = rd16(boot + 48);

    // Validate: FAT32 must have nonzero FAT size and root cluster >= 2.
    if (bps != 512 || spc == 0 || fatSize == 0 || rootClus < 2) return false;
    // Recognizable FS type string at offset 82: "FAT32   ".
    if (memcmp(boot + 82, "FAT32", 5) != 0) return false;

    v->bytesPerSector = bps;
    v->sectorsPerCluster = spc;
    v->reservedSectors = reserved;
    v->numFats = numFats;
    v->fatSize = fatSize;
    v->rootCluster = rootClus;
    v->fsinfoSector = fsinfo;

    for (u8 f = 0; f < numFats && f < 2; ++f)
        v->fatLba[f] = reserved + (u64)f * fatSize;
    v->dataLba = reserved + (u64)numFats * fatSize;

    u32 tot16 = rd16(boot + 19);
    u32 tot32 = rd32(boot + 32);
    u32 total = tot16 ? tot16 : tot32;
    if (totalSectors && (total == 0 || totalSectors < total)) total = (u32)totalSectors;
    u32 dataSectors = total - (u32)v->dataLba;
    v->clusterCount = dataSectors / spc;
    v->freeCount = 0;
    v->nextFree = 2;

    // FSInfo free/next-free hints.
    u8 fsi[512];
    if (read_sectors(v, fsinfo, 1, fsi) && rd32(fsi) == 0x41615252) {
        v->freeCount = rd32(fsi + 0x1E8);
        u32 nf = rd32(fsi + 0x1EC);
        v->nextFree = (nf >= 2 && nf < v->clusterCount + 2) ? nf : 2;
    }
    memcpy(v->label, boot + 43, 11);
    v->label[11] = 0;
    v->mounted = 1;

    serial_printf("FAT32: mounted bd=%d part=%u bps=%u spc=%u fats=%u fatSz=%u root=%u clusters=%u\n",
                  bd, (u32)partLba, bps, spc, numFats, fatSize, rootClus, v->clusterCount);
    return true;
}

bool Fat32IsMounted(const Fat32Volume* v) { return v && v->mounted; }

static bool fat_sync_fsinfo(Fat32Volume* v)
{
    u8 fsi[512];
    if (!read_sectors(v, v->fsinfoSector, 1, fsi)) return false;
    if (rd32(fsi) != 0x41615252) return false;
    wr32(fsi + 0x1E8, v->freeCount);
    wr32(fsi + 0x1EC, v->nextFree);
    return write_sectors(v, v->fsinfoSector, 1, fsi);
}

// ---- Directory parsing ------------------------------------------------------

// Directory entry in-memory form.
struct DirEnt {
    char name[256];
    u8  nameLen;
    u8  isDir;
    u8  attr;
    u32 cluster;
    u32 size;
    int  entryIndex;   // index of the short entry in its directory
};

static void lfn_append(u16* dst, int& dl, const u8* e, int slot)
{
    // Each LFN slot holds up to 13 UTF-16 code units at offsets
    // 1,3,5,7,9,14,16,18,20,22,24,28,30.
    static const u8 offs[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
    for (int i = 0; i < 13; ++i) {
        u16 ch = rd16(e + offs[i]);
        if (ch == 0x0000) break;
        if (ch == 0xFFFF) continue;
        if (dl < 255) dst[dl++] = ch;
    }
}

// Read one directory (given starting cluster) into an array of entries.
// LFN slots are accumulated and attached to the following short entry.
static int read_dir(Fat32Volume* v, u32 dirClus, DirEnt* out, int max)
{
    int count = 0;
    u32 clus = dirClus;
    u16 pending[256];
    int pendingLen = 0;
    u8 pendingChecksum = 0;
    bool havePending = false;
    u32 guard = 0;

    u8 sector[512];
    u32 perSector = v->bytesPerSector / 32;

    while (clus >= 2 && !is_eoc(clus) && clus != FAT_BAD && guard++ < v->clusterCount) {
        u64 base = clus_lba(v, clus);
        for (u32 sc = 0; sc < v->sectorsPerCluster; ++sc) {
            if (!read_sectors(v, base + sc, 1, sector)) return count;
            for (u32 e = 0; e < perSector; ++e) {
                u8* p = sector + e * 32;
                u8 first = p[0];
                if (first == DIR_ENTRY_END) return count;
                if (first == DIR_ENTRY_FREE) {
                    pendingLen = 0; havePending = false;
                    continue;
                }
                u8 attr = p[11];
                if ((attr & DIR_ATTR_LFN) == DIR_ATTR_LFN) {
                    u8 ord = p[0] & 0x3F;
                    if (ord >= 1 && ord <= 20) {
                        // Collect in reverse order: highest ord first.
                        if (ord == 1) { pendingLen = 0; havePending = true; pendingChecksum = p[13]; }
                        if (havePending && p[13] == pendingChecksum) {
                            // Slots arrive high->low; store by (ord-1)*13.
                            int baseIdx = (ord - 1) * 13;
                            static const u8 offs[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
                            for (int i = 0; i < 13; ++i) {
                                u16 ch = rd16(p + offs[i]);
                                if (ch == 0 || ch == 0xFFFF) break;
                                if (baseIdx + i < 255) pending[baseIdx + i] = ch;
                            }
                        }
                    }
                    continue;
                }
                if (attr & DIR_ATTR_VOL) { pendingLen = 0; havePending = false; continue; }

                if (count >= max) return count;
                DirEnt* d = &out[count++];
                memset(d, 0, sizeof(*d));
                d->attr = attr;
                d->isDir = (attr & DIR_ATTR_DIR) ? 1 : 0;
                d->cluster = ((u32)rd16(p + 20) << 16) | rd16(p + 26);
                d->size = rd32(p + 28);
                d->entryIndex = -1;

                // Prefer LFN name if valid.
                int used = 0;
                if (havePending) {
                    // Determine LFN length by scanning pending UTF-16 until 0.
                    int maxLen = 255;
                    while (maxLen > 0 && pending[maxLen - 1] == 0) --maxLen;
                    for (int i = 0; i < maxLen && i < 255; ++i) {
                        u16 ch = pending[i];
                        if (ch == 0) break;
                        // BMP -> UTF-8 (ASCII fast path).
                        if (ch < 0x80) d->name[used++] = (char)ch;
                        else if (ch < 0x800) {
                            d->name[used++] = (char)(0xC0 | (ch >> 6));
                            d->name[used++] = (char)(0x80 | (ch & 0x3F));
                        } else {
                            d->name[used++] = (char)(0xE0 | (ch >> 12));
                            d->name[used++] = (char)(0x80 | ((ch >> 6) & 0x3F));
                            d->name[used++] = (char)(0x80 | (ch & 0x3F));
                        }
                    }
                }
                if (used == 0) {
                    // 8.3 short name.
                    for (int i = 0; i < 8 && p[i] != ' '; ++i) d->name[used++] = p[i];
                    if (p[8] != ' ') {
                        d->name[used++] = '.';
                        for (int i = 8; i < 11 && p[i] != ' '; ++i) d->name[used++] = p[i];
                    }
                }
                d->name[used] = 0;
                d->nameLen = (u8)used;
                pendingLen = 0; havePending = false;
            }
        }
        clus = fat_get(v, clus);
    }
    return count;
}

// Case-insensitive ASCII compare for names.
static int name_cmp(const char* a, const char* b)
{
    while (*a && *b) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return x - y;
        ++a; ++b;
    }
    return (u8)*a - (u8)*b;
}

// Resolve a path to a directory entry. `path` uses / or \ separators,
// relative to the root directory.
static bool resolve_path(Fat32Volume* v, const char* path, DirEnt* out)
{
    u32 clus = v->rootCluster;
    char comp[256];
    int ci = 0;
    bool final = false;
    const char* p = path;
    while (*p && !final) {
        if (*p == '/' || *p == '\\') {
            comp[ci] = 0;
            if (ci == 0) { ++p; continue; }
            DirEnt ents[256];
            int n = read_dir(v, clus, ents, 256);
            bool found = false;
            for (int i = 0; i < n; ++i)
                if (name_cmp(ents[i].name, comp) == 0) { *out = ents[i]; found = true; break; }
            if (!found) return false;
            if (!out->isDir) return false;
            clus = out->cluster;
            ci = 0;
            ++p;
            continue;
        }
        comp[ci++] = *p++;
        if (ci >= 255) return false;
    }
    comp[ci] = 0;
    if (ci == 0) { // root
        memset(out, 0, sizeof(*out));
        out->cluster = v->rootCluster;
        out->isDir = 1;
        out->nameLen = 1;
        out->name[0] = '/';
        out->name[1] = 0;
        return true;
    }
    DirEnt ents[256];
    int n = read_dir(v, clus, ents, 256);
    for (int i = 0; i < n; ++i)
        if (name_cmp(ents[i].name, comp) == 0) { *out = ents[i]; return true; }
    return false;
}

// Split a path into parent directory path and final component.
static bool split_parent(const char* path, char* parent, u32 parentCap, char* leaf, u32 leafCap)
{
    const char* slash = 0;
    for (const char* p = path; *p; ++p)
        if (*p == '/' || *p == '\\') slash = p;
    if (!slash) {
        if (parentCap) parent[0] = 0;
        strncpy(leaf, path, leafCap - 1);
        leaf[leafCap - 1] = 0;
        return true;
    }
    u32 len = (u32)(slash - path);
    if (len >= parentCap) return false;
    memcpy(parent, path, len);
    parent[len] = 0;
    strncpy(leaf, slash + 1, leafCap - 1);
    leaf[leafCap - 1] = 0;
    return true;
}

// ---- Public read API --------------------------------------------------------

int Fat32List(Fat32Volume* v, const char* path, Fat32Entry* out, int max)
{
    if (!v->mounted) return 0;
    DirEnt d;
    if (!resolve_path(v, path, &d) || !d.isDir) return 0;
    DirEnt ents[256];
    int n = read_dir(v, d.cluster, ents, 256);
    int written = 0;
    for (int i = 0; i < n && written < max; ++i) {
        if (ents[i].nameLen == 1 && ents[i].name[0] == '.') continue;
        if (ents[i].nameLen == 2 && ents[i].name[0] == '.' && ents[i].name[1] == '.') continue;
        strncpy(out[written].name, ents[i].name, 255);
        out[written].name[255] = 0;
        out[written].size = ents[i].size;
        out[written].isDir = ents[i].isDir;
        out[written].cluster = ents[i].cluster;
        ++written;
    }
    return written;
}

usize Fat32ReadFile(Fat32Volume* v, const char* path, void* out, usize cap)
{
    if (!v->mounted) return 0;
    DirEnt d;
    if (!resolve_path(v, path, &d) || d.isDir) return 0;
    usize want = d.size < cap ? d.size : cap;
    usize done = 0;
    u32 clus = d.cluster;
    u8* dst = (u8*)out;
    u32 guard = 0;
    u8 sector[512];
    while (done < want && clus >= 2 && !is_eoc(clus) && clus != FAT_BAD && guard++ < v->clusterCount) {
        u64 base = clus_lba(v, clus);
        for (u32 sc = 0; sc < v->sectorsPerCluster && done < want; ++sc) {
            if (!read_sectors(v, base + sc, 1, sector)) return done;
            u32 chunk = v->bytesPerSector;
            if (chunk > want - done) chunk = (u32)(want - done);
            memcpy(dst + done, sector, chunk);
            done += chunk;
        }
        clus = fat_get(v, clus);
    }
    return done;
}

usize Fat32FileSize(Fat32Volume* v, const char* path)
{
    if (!v->mounted) return 0;
    DirEnt d;
    if (!resolve_path(v, path, &d) || d.isDir) return 0;
    return d.size;
}

bool Fat32Exists(Fat32Volume* v, const char* path)
{
    if (!v->mounted) return false;
    DirEnt d;
    return resolve_path(v, path, &d);
}

// ---- Write support ----------------------------------------------------------

// Set a byte range in a file's cluster chain, allocating clusters as needed.
// Returns false on allocation failure.
static bool write_chain(Fat32Volume* v, u32 firstClus, const u8* data, u32 size, u32* outFirst)
{
    u32 clus = firstClus;
    u32 prev = 0;
    u32 off = 0;
    u32 clusterBytes = v->bytesPerSector * v->sectorsPerCluster;
    u8* block = new u8[clusterBytes];
    u32 guard = 0;

    while (off < size) {
        if (clus < 2 || is_eoc(clus) || clus == FAT_BAD) {
            u32 nc = fat_alloc(v);
            if (!nc) { delete[] block; return false; }
            if (prev) fat_set(v, prev, nc);
            else *outFirst = nc;
            clus = nc;
        }
        memset(block, 0, clusterBytes);
        u32 chunk = clusterBytes;
        if (chunk > size - off) chunk = size - off;
        memcpy(block, data + off, chunk);
        // Write every sector of this cluster.
        u64 base = clus_lba(v, clus);
        for (u32 sc = 0; sc < v->sectorsPerCluster; ++sc) {
            if (!write_sectors(v, base + sc, 1, block + (u64)sc * v->bytesPerSector)) {
                delete[] block; return false;
            }
        }
        off += chunk;
        u32 next = fat_get(v, clus);
        if (off < size && (next < 2 || is_eoc(next) || next == FAT_BAD)) {
            // Need a fresh cluster after this one.
            u32 nc = fat_alloc(v);
            if (!nc) { delete[] block; return false; }
            if (!fat_set(v, clus, nc)) { delete[] block; return false; }
            next = nc;
        }
        prev = clus;
        clus = next;
        if (guard++ > v->clusterCount) break;
    }
    // Terminate chain after the last written cluster.
    if (prev >= 2 && prev != FAT_BAD) fat_set(v, prev, FAT_EOC_MIN);
    delete[] block;
    fat_sync_fsinfo(v);
    return true;
}

// Write a directory entry: update size/cluster/first cluster fields of a
// previously found short entry, located by scanning the parent directory.
static bool update_dir_entry(Fat32Volume* v, u32 dirClus, const char* leaf, u32 cluster, u32 size)
{
    u8 sector[512];
    u32 perSector = v->bytesPerSector / 32;
    u32 clus = dirClus;
    u32 guard = 0;
    while (clus >= 2 && !is_eoc(clus) && guard++ < v->clusterCount) {
        u64 base = clus_lba(v, clus);
        for (u32 sc = 0; sc < v->sectorsPerCluster; ++sc) {
            if (!read_sectors(v, base + sc, 1, sector)) return false;
            bool dirty = false;
            for (u32 e = 0; e < perSector; ++e) {
                u8* p = sector + e * 32;
                u8 first = p[0];
                if (first == DIR_ENTRY_END) break;
                if (first == DIR_ENTRY_FREE || (p[11] & DIR_ATTR_LFN) == DIR_ATTR_LFN) continue;
                // Match short name (8.3) against leaf, case-insensitive.
                char nm[13];
                int ni = 0;
                for (int i = 0; i < 8 && p[i] != ' '; ++i) nm[ni++] = p[i];
                if (p[8] != ' ') { nm[ni++] = '.'; for (int i = 8; i < 11 && p[i] != ' '; ++i) nm[ni++] = p[i]; }
                nm[ni] = 0;
                if (name_cmp(nm, leaf) == 0) {
                    wr16(p + 20, (u16)(cluster >> 16));
                    wr16(p + 26, (u16)(cluster & 0xFFFF));
                    wr32(p + 28, size);
                    dirty = true;
                }
            }
            if (dirty && !write_sectors(v, base + sc, 1, sector)) return false;
        }
        clus = fat_get(v, clus);
    }
    return false;
}

// Add a new short (8.3) directory entry. Leaves LFN creation to a later pass
// for names that fit 8.3; longer names are stored with a best-effort short alias.
static bool add_dir_entry(Fat32Volume* v, u32 dirClus, const char* leaf, u32 cluster, u32 size, bool isDir)
{
    u8 sector[512];
    u32 perSector = v->bytesPerSector / 32;
    u32 clus = dirClus;
    u32 guard = 0;

    // Build an 8.3 short name (uppercase): 8 chars base at [0..7],
    // 3 chars extension at [8..10], space-padded.
    u8 shortName[11];
    memset(shortName, ' ', 11);
    int bi = 0, ei = 0;
    bool inExt = false;
    for (int i = 0; leaf[i] && i < 255; ++i) {
        char c = leaf[i];
        if (c == '.') { inExt = true; continue; }
        if (c >= 'a' && c <= 'z') c -= 32;
        if (!inExt) {
            if (bi < 8) shortName[bi++] = (u8)c;
        } else {
            if (ei < 3) shortName[8 + ei++] = (u8)c;
        }
    }

    while (clus >= 2 && !is_eoc(clus) && guard++ < v->clusterCount) {
        u64 base = clus_lba(v, clus);
        for (u32 sc = 0; sc < v->sectorsPerCluster; ++sc) {
            if (!read_sectors(v, base + sc, 1, sector)) return false;
            for (u32 e = 0; e < perSector; ++e) {
                u8* p = sector + e * 32;
                u8 first = p[0];
                if (first == DIR_ENTRY_END || first == DIR_ENTRY_FREE) {
                    memset(p, 0, 32);
                    memcpy(p, shortName, 11);
                    p[11] = isDir ? (u8)(DIR_ATTR_DIR | 0x20) : 0x20;
                    wr16(p + 20, (u16)(cluster >> 16));
                    wr16(p + 26, (u16)(cluster & 0xFFFF));
                    wr32(p + 28, size);
                    return write_sectors(v, base + sc, 1, sector);
                }
            }
        }
        // Directory full: allocate another cluster.
        u32 nc = fat_alloc(v);
        if (!nc) return false;
        fat_set(v, clus, nc);
        clus = nc;
        // Zero the new cluster.
        u8* zero = new u8[v->bytesPerSector * v->sectorsPerCluster];
        memset(zero, 0, v->bytesPerSector * v->sectorsPerCluster);
        u64 newBase = clus_lba(v, clus);
        for (u32 sc = 0; sc < v->sectorsPerCluster; ++sc)
            write_sectors(v, newBase + sc, 1, zero + (u64)sc * v->bytesPerSector);
        delete[] zero;
    }
    return false;
}

bool Fat32CreateDir(Fat32Volume* v, const char* path)
{
    if (!v->mounted) return false;
    char parent[256], leaf[256];
    if (!split_parent(path, parent, sizeof(parent), leaf, sizeof(leaf))) return false;
    DirEnt pd;
    if (!resolve_path(v, parent, &pd) || !pd.isDir) return false;
    u32 clus = fat_alloc(v);
    if (!clus) return false;
    // Initialize directory cluster to empty.
    u8* zero = new u8[v->bytesPerSector * v->sectorsPerCluster];
    memset(zero, 0, v->bytesPerSector * v->sectorsPerCluster);
    u64 base = clus_lba(v, clus);
    for (u32 sc = 0; sc < v->sectorsPerCluster; ++sc)
        write_sectors(v, base + sc, 1, zero + (u64)sc * v->bytesPerSector);
    delete[] zero;
    // Add "." and ".." entries.
    u8 dot[32]; memset(dot, 0, 32);
    dot[0] = '.'; dot[11] = DIR_ATTR_DIR;
    wr16(dot + 20, (u16)(clus >> 16)); wr16(dot + 26, (u16)clus);
    u8 dotdot[32]; memset(dotdot, 0, 32);
    dotdot[0] = '.'; dotdot[1] = '.'; dotdot[11] = DIR_ATTR_DIR;
    wr16(dotdot + 20, (u16)(pd.cluster >> 16)); wr16(dotdot + 26, (u16)pd.cluster);
    u8 first[64]; memcpy(first, dot, 32); memcpy(first + 32, dotdot, 32);
    write_sectors(v, base, 1, first);
    return add_dir_entry(v, pd.cluster, leaf, clus, 0, true);
}

bool Fat32Delete(Fat32Volume* v, const char* path)
{
    if (!v->mounted) return false;
    DirEnt d;
    if (!resolve_path(v, path, &d)) return false;
    // Free data cluster chain.
    if (d.cluster >= 2 && !d.isDir) fat_free_chain(v, d.cluster);
    // Mark the short entry as deleted (0xE5) in the parent directory.
    char parent[256], leaf[256];
    split_parent(path, parent, sizeof(parent), leaf, sizeof(leaf));
    DirEnt pd;
    if (!resolve_path(v, parent, &pd)) return false;
    u8 sector[512];
    u32 perSector = v->bytesPerSector / 32;
    u32 clus = pd.cluster;
    u32 guard = 0;
    while (clus >= 2 && !is_eoc(clus)) {
        u64 base = clus_lba(v, clus);
        for (u32 sc = 0; sc < v->sectorsPerCluster; ++sc) {
            if (!read_sectors(v, base + sc, 1, sector)) return false;
            bool dirty = false;
            for (u32 e = 0; e < perSector; ++e) {
                u8* p = sector + e * 32;
                if (p[0] == DIR_ENTRY_END) break;
                if (p[0] == DIR_ENTRY_FREE || (p[11] & DIR_ATTR_LFN) == DIR_ATTR_LFN) continue;
                char nm[13]; int ni = 0;
                for (int i = 0; i < 8 && p[i] != ' '; ++i) nm[ni++] = p[i];
                if (p[8] != ' ') { nm[ni++] = '.'; for (int i = 8; i < 11 && p[i] != ' '; ++i) nm[ni++] = p[i]; }
                nm[ni] = 0;
                if (name_cmp(nm, leaf) == 0) { p[0] = DIR_ENTRY_FREE; dirty = true; }
            }
            if (dirty) { write_sectors(v, base + sc, 1, sector); fat_sync_fsinfo(v); return true; }
        }
        clus = fat_get(v, clus);
        if (guard++ > v->clusterCount) break;
    }
    return false;
}

bool Fat32WriteFile(Fat32Volume* v, const char* path, const void* data, u32 size)
{
    if (!v->mounted) return false;
    char parent[256], leaf[256];
    split_parent(path, parent, sizeof(parent), leaf, sizeof(leaf));

    DirEnt pd;
    if (!resolve_path(v, parent[0] ? parent : "/", &pd) || !pd.isDir) return false;

    DirEnt existing;
    bool have = resolve_path(v, path, &existing);
    u32 first = have && !existing.isDir ? existing.cluster : 0;

    // Truncate: free the old chain first (we rebuild from scratch).
    if (have && !existing.isDir && first >= 2) {
        fat_free_chain(v, first);
        first = 0;
    }
    if (size == 0) {
        if (have) return Fat32Delete(v, path);
        return true;
    }

    u32 outFirst = first;
    if (!write_chain(v, first, (const u8*)data, size, &outFirst)) return false;

    if (have) {
        return update_dir_entry(v, pd.cluster, leaf, outFirst, size);
    }
    return add_dir_entry(v, pd.cluster, leaf, outFirst, size, false);
}

// ---- Format -----------------------------------------------------------------

bool Fat32Format(int bd)
{
    const BlockDevice* dev = BdInfo(bd);
    if (!dev || dev->sectorSize != 512) return false;
    u64 total = dev->sectors;
    if (!total) return false;

    u32 reserved = 32;
    u32 dataSec = (u32)(total - reserved);
    u32 spc = 1;
    u32 tmp = dataSec / 2;
    while (tmp > 65525 && spc < 128) { spc <<= 1; tmp >>= 1; }
    u32 clusterCount = dataSec / spc;
    if (clusterCount < 65525) return false; // must be FAT32
    u32 fatSz = ((clusterCount * 4 + 511) / 512);

    u8 boot[512];
    memset(boot, 0, 512);
    boot[0] = 0xEB; boot[1] = 0x58; boot[2] = 0x90;
    memcpy(boot + 3, "MSWIN4.1", 8);
    wr16(boot + 11, 512);
    boot[13] = (u8)spc;
    wr16(boot + 14, (u16)reserved);
    boot[16] = 2;                 // two FATs
    wr16(boot + 17, 0);           // no root entries (FAT32)
    wr16(boot + 19, 0);           // total16 = 0
    boot[21] = 0xF8;              // media descriptor
    wr16(boot + 22, 0);           // fat16 = 0
    wr32(boot + 32, (u32)total);  // total32
    wr32(boot + 36, fatSz);       // fat32 size
    wr32(boot + 44, 2);           // root cluster
    wr16(boot + 48, 1);           // FSInfo sector
    wr16(boot + 50, 6);           // backup boot
    boot[64] = 0x80;              // drive number
    boot[66] = 0x29;              // extended boot signature
    wr32(boot + 67, 0x12345678);  // volume id
    memcpy(boot + 71, "NOVAOS     ", 11);
    memcpy(boot + 82, "FAT32   ", 8);
    boot[510] = 0x55; boot[511] = 0xAA;

    // FSInfo sector.
    u8 fsi[512];
    memset(fsi, 0, 512);
    wr32(fsi, 0x41615252);
    wr32(fsi + 0x1E4, 0x61417272);
    wr32(fsi + 0x1E8, clusterCount - 1);
    wr32(fsi + 0x1EC, 2);
    fsi[510] = 0x55; fsi[511] = 0xAA;

    if (!BdWrite(bd, 0, 1, boot)) return false;
    if (!BdWrite(bd, 1, 1, fsi)) return false;
    if (!BdWrite(bd, 6, 1, boot)) return false;

    // Initialize FAT[0], FAT[1] = media, FAT[2] = EOC (root dir).
    u8 fatsec[512];
    memset(fatsec, 0, 512);
    wr32(fatsec, 0x0FFFFFF8);
    wr32(fatsec + 4, 0x0FFFFFFF);
    wr32(fatsec + 8, 0x0FFFFFFF);
    for (u32 f = 0; f < 2; ++f) {
        for (u32 s = 0; s < fatSz; ++s)
            BdWrite(bd, reserved + f * fatSz + s, 1, fatsec);
    }
    // Zero the root directory cluster.
    u8 zero[512]; memset(zero, 0, 512);
    BdWrite(bd, reserved + 2 * fatSz, 1, zero);

    serial_printf("FAT32: formatted bd=%d total=%u spc=%u clusters=%u\n", bd, (u32)total, spc, clusterCount);
    return true;
}
