#include "volume.h"
#include "ntfs.h"

// NTFS driver uses a single active volume context.  Switch it to `v` when the
// requested volume differs from the currently mounted one.
static int  g_ntfsBd = -1;
static u64  g_ntfsLba = ~0ULL;
static void ensure_ntfs_mounted(const Volume* v)
{
    if (g_ntfsBd != v->bd || g_ntfsLba != v->partLba) {
        if (NtfsMount(v->bd, v->partLba)) {
            g_ntfsBd = v->bd; g_ntfsLba = v->partLba;
        }
    }
}
#include "exfat.h"
#include "ramfs.h"
#include "bootfs.h"
#include "iso9660.h"
#include "serial.h"
#include "format.h"

// Volume table.  Real devices get drive letters first; virtual RAM/ESP volumes
// are appended with fixed conventional letters (N: RAM, S: ESP source).

static Volume g_vol[32];
static int g_volCount = 0;
static char next_letter = 'C';

static u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 rd32(const u8* p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

// MBR partition types.
static u8 fs_from_mbr_type(u8 t)
{
    switch (t) {
        case 0x01: return FS_FAT32;   // FAT12 actually, but floppy handled separately
        case 0x04:
        case 0x06:
        case 0x0B:
        case 0x0C:
        case 0x1B:
        case 0x1C: return FS_FAT32;
        case 0x07: return FS_NTFS;    // NTFS or exFAT, refined by signature
        case 0x83: return FS_UNKNOWN; // Linux
        case 0xEE: return FS_UNKNOWN; // GPT
        default: return FS_UNKNOWN;
    }
}

// Probe the filesystem at an absolute device LBA. Returns FsType.
static u8 probe_fs(int bd, u64 lba, u64* sectorsOut)
{
    u8 boot[512];
    if (!BdRead(bd, lba, 1, boot)) return FS_UNKNOWN;
    if (boot[510] != 0x55 || boot[511] != 0xAA) return FS_UNKNOWN;
    u8 type = FS_UNKNOWN;

    // ReFS: VBR signature u64 at offset 3 has low dword 0x53466552 ("ReFS"),
    // or a legacy NTFS-style OEM id "NTFS" with a ReFS superblock at LBA+16.
    if (memcmp(boot + 3, "ReFS", 4) == 0) {
        if (sectorsOut) {
            u64 total = 0;
            for (int i = 0; i < 8; ++i) total |= (u64)boot[0x18 + i] << (8 * i);
            if (total) *sectorsOut = total;
        }
        return FS_REFS;
    }
    if (memcmp(boot + 3, "NTFS", 4) == 0) {
        u8 sb[512];
        if (BdRead(bd, lba + 16, 1, sb) && memcmp(sb, "ReFS", 4) == 0)
            type = FS_REFS;
        // exFAT: "EXFAT   " at offset 82.
        else if (memcmp(boot + 82, "EXFAT", 5) == 0) type = FS_EXFAT;
        else type = FS_NTFS;
        if (type == FS_NTFS && sectorsOut) {
            u64 total = 0;
            for (int i = 7; i >= 0; --i) total = (total << 8) | boot[0x28 + i];
            if (total) *sectorsOut = total;   // total sectors @ 0x28 (little endian)
        }
        return type;
    }
    if (memcmp(boot + 82, "FAT32", 5) == 0) return FS_FAT32;
    if (memcmp(boot + 54, "FAT16", 5) == 0 ||
        memcmp(boot + 82, "FAT16", 5) == 0) return FS_FAT32;
    if (memcmp(boot + 3, "MSWIN", 5) == 0 && memcmp(boot + 82, "FAT32", 5) == 0)
        return FS_FAT32;
    return FS_UNKNOWN;
}

static Volume* add_volume()
{
    if (g_volCount >= 32) return 0;
    Volume* v = &g_vol[g_volCount++];
    memset(v, 0, sizeof(*v));
    return v;
}

static void probe_partitions(int bd)
{
    const BlockDevice* dev = BdInfo(bd);
    if (!dev) return;

    // Floppy: whole device is FAT12/FAT16.
    if (dev->type == BD_TYPE_FLOPPY) {
        Volume* v = add_volume();
        if (!v) return;
        v->mounted = 1;
        v->fsType = FS_FLOPPY;
        v->driveLetter = 'A';
        v->writable = 1;
        v->bd = bd;
        v->partLba = 0;
        v->totalSectors = dev->sectors;
        strncpy(v->model, dev->name, sizeof(v->model) - 1);
        strcpy(v->label, "FLOPPY");
        next_letter = 'B';
        return;
    }

    // ATAPI CD/DVD: ISO9660 (limited read-only recognition).
    if (dev->type == BD_TYPE_ATAPI) {
        Volume* v = add_volume();
        if (!v) return;
        v->mounted = 1;
        v->fsType = FS_ISO9660;
        v->driveLetter = 'Z';
        v->writable = 0;
        v->bd = bd;
        strncpy(v->model, dev->name, sizeof(v->model) - 1);
        strcpy(v->label, "CDROM");
        IsoMount(&v->iso, bd);
        IsoVolumeId(&v->iso, v->label, sizeof(v->label));
        return;
    }

    // Read sector 0: MBR partition table, or a superfloppy boot sector.
    u8 mbr[512];
    if (!BdRead(bd, 0, 1, mbr)) return;

    u64 devSectors = dev->sectors;

    // Detect a real partition table (any non-zero type/size entry).
    bool hasPartTable = false;
    for (int p = 0; p < 4; ++p) {
        const u8* pe = mbr + 446 + p * 16;
        if (pe[4] && rd32(pe + 12)) { hasPartTable = true; break; }
    }

    // Superfloppy: filesystem boot sector lives directly at LBA 0 (common for
    // NTFS/exFAT data images and floppies).  No MBR, so probe LBA0 directly.
    if (!hasPartTable) {
        u8 fst = probe_fs(bd, 0, &devSectors);
        if (fst != FS_UNKNOWN) {
            Volume* v = add_volume();
            if (v) {
                v->mounted = 1;
                v->fsType = fst;
                v->driveLetter = next_letter++;
                if (next_letter > 'Z') next_letter = 'C';
                v->bd = bd; v->partLba = 0; v->totalSectors = devSectors;
                v->writable = (fst == FS_FAT32 || fst == FS_NTFS) ? 1 : 0;
                strncpy(v->model, dev->name, sizeof(v->model) - 1);
                format(v->label, sizeof(v->label), "SF-%s",
                       fst == FS_NTFS ? "NTFS" : fst == FS_EXFAT ? "exFAT" :
                       fst == FS_REFS ? "ReFS" : "FS");
                if (fst == FS_FAT32) Fat32Mount(&v->fat, bd, 0, devSectors);
                else if (fst == FS_REFS) RefsMount(&v->refs, bd, 0);
                serial_printf("Volume: superfloppy %c: type=%d on bd=%d\n",
                              v->driveLetter, fst, bd);
            }
        }
        return;
    }

    for (int p = 0; p < 4; ++p) {
        const u8* pe = mbr + 446 + p * 16;
        u8 type = pe[4];
        u32 lba = rd32(pe + 8);
        u32 count = rd32(pe + 12);
        if (!type || !count || !lba) continue;
        u8 fst = fs_from_mbr_type(type);
        // Refine type 0x07 by signature (NTFS / ReFS / exFAT).
        if (type == 0x07 || fst == FS_UNKNOWN) {
            u8 refined = probe_fs(bd, lba, 0);
            if (refined != FS_UNKNOWN) fst = refined;
        }
        if (fst == FS_UNKNOWN) continue;

        Volume* v = add_volume();
        if (!v) return;
        v->mounted = 1;
        v->fsType = fst;
        v->driveLetter = next_letter++;
        if (next_letter > 'Z') next_letter = 'C';
        v->bd = bd;
        v->partLba = lba;
        v->totalSectors = count;
        v->writable = (fst == FS_FAT32 || fst == FS_NTFS) ? 1 : 0;
        strncpy(v->model, dev->name, sizeof(v->model) - 1);
        format(v->label, sizeof(v->label), "P%d-%s", p,
               fst == FS_FAT32 ? "FAT32" : fst == FS_NTFS ? "NTFS" :
               fst == FS_REFS ? "ReFS" : fst == FS_EXFAT ? "exFAT" : "FS");

        if (fst == FS_FAT32)
            Fat32Mount(&v->fat, bd, lba, count);
        else if (fst == FS_REFS) {
            v->writable = 0; // ReFS recognized, limited read-only
            RefsMount(&v->refs, bd, lba);
        }
    }
}

int VolEnumerate()
{
    g_volCount = 0;
    next_letter = 'C';
    BdEnumerate();
    int n = BdCount();
    for (int i = 0; i < n; ++i) probe_partitions(i);

    // Virtual RAM drive N:
    if (g_volCount < 32) {
        Volume* v = add_volume();
        v->mounted = 1; v->fsType = FS_RAM; v->driveLetter = 'N';
        v->writable = 1; v->bd = -1;
        strncpy(v->label, "RAMDISK", sizeof(v->label));
        strncpy(v->model, "NovaOS RAM drive", sizeof(v->model) - 1);
    }
    // Virtual ESP source S:
    if (g_volCount < 32) {
        Volume* v = add_volume();
        v->mounted = 1; v->fsType = FS_BOOTFS; v->driveLetter = 'S';
        v->writable = 0; v->bd = -1;
        strncpy(v->label, "ESP-SOURCE", sizeof(v->label));
        strncpy(v->model, "Boot ESP preload", sizeof(v->model) - 1);
    }

    serial_printf("Volume: %d volume(s):", g_volCount);
    for (int i = 0; i < g_volCount; ++i)
        serial_printf(" %c:%s", g_vol[i].driveLetter,
                      g_vol[i].fsType == FS_FAT32 ? "(FAT32)" :
                      g_vol[i].fsType == FS_NTFS ? "(NTFS)" :
                      g_vol[i].fsType == FS_REFS ? "(ReFS)" :
                      g_vol[i].fsType == FS_EXFAT ? "(exFAT)" :
                      g_vol[i].fsType == FS_ISO9660 ? "(ISO)" :
                      g_vol[i].fsType == FS_FLOPPY ? "(FAT12)" :
                      g_vol[i].fsType == FS_RAM ? "(RAM)" :
                      g_vol[i].fsType == FS_BOOTFS ? "(ESP)" : "");
    serial_printf("\n");
    return g_volCount;
}

int VolCount() { return g_volCount; }

const Volume* VolInfo(int index)
{
    if (index < 0 || index >= g_volCount) return 0;
    return &g_vol[index];
}

static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

const Volume* VolByLetter(char letter)
{
    letter = upper(letter);
    for (int i = 0; i < g_volCount; ++i)
        if (upper(g_vol[i].driveLetter) == letter) return &g_vol[i];
    return 0;
}

const Volume* VolByName(const char* name)
{
    if (!name || !*name) return 0;
    // Skip extended prefix.
    if (strncmp(name, "\\\\?\\", 4) == 0) name += 4;
    return VolByLetter(name[0]);
}

// Extract the path portion after "X:\" (or bare name -> whole path).
static const char* path_after_drive(const char* path)
{
    if (!path) return "";
    const char* p = path;
    if (p[0] && p[1] == ':') {
        p += 2;
        if (*p == '\\' || *p == '/') ++p;
    }
    return p;
}

usize VolRead(char letter, const char* path, void* out, usize cap)
{
    const Volume* cv = VolByLetter(letter);
    if (!cv) return 0;
    Volume* v = (Volume*)cv;
    const char* rel = path_after_drive(path);
    switch (v->fsType) {
        case FS_FAT32:
            return Fat32ReadFile(&v->fat, rel, out, cap);
        case FS_RAM:
            return RamFsRead(rel, out, cap > 0xFFFFFFFFu ? 0xFFFFFFFFu : (u32)cap);
        case FS_BOOTFS:
            return BootFsReadFile(rel, out, cap);
        case FS_NTFS:
            ensure_ntfs_mounted(v);
            return NtfsVReadFile(rel, out, cap);
        case FS_EXFAT:
            return ExfatReady() ? ExfatReadFile(rel, out, cap) : 0;
        case FS_ISO9660:
            return IsoReadFile((IsoVolume*)&v->iso, rel, out, cap);
        default:
            return 0;
    }
}

usize VolFileSize(char letter, const char* path)
{
    const Volume* v = VolByLetter(letter);
    if (!v) return 0;
    const char* rel = path_after_drive(path);
    switch (v->fsType) {
        case FS_FAT32: return Fat32FileSize((Fat32Volume*)&v->fat, rel);
        case FS_RAM:   return RamFsFileSize(rel);
        case FS_BOOTFS:return BootFsFileSize(rel);
        case FS_NTFS:  ensure_ntfs_mounted(v); return NtfsVFileSize(rel);
        case FS_EXFAT: return ExfatReady() ? ExfatFileSize(rel) : 0;
        case FS_ISO9660: return IsoFileSize((IsoVolume*)&v->iso, rel);
        default: return 0;
    }
}

bool VolExists(char letter, const char* path)
{
    const Volume* v = VolByLetter(letter);
    if (!v) return false;
    const char* rel = path_after_drive(path);
    switch (v->fsType) {
        case FS_FAT32: return Fat32Exists((Fat32Volume*)&v->fat, rel);
        case FS_RAM:   return RamFsExists(rel);
        case FS_BOOTFS:return BootFsFileSize(rel) != 0;
        case FS_NTFS:  ensure_ntfs_mounted(v); return NtfsVFileSize(rel) != 0;
        default: return false;
    }
}

bool VolWrite(char letter, const char* path, const void* data, u32 size)
{
    const Volume* cv = VolByLetter(letter);
    if (!cv || !cv->writable) return false;
    Volume* v = (Volume*)cv;
    const char* rel = path_after_drive(path);
    switch (v->fsType) {
        case FS_FAT32: return Fat32WriteFile(&v->fat, rel, data, size);
        case FS_RAM:   return RamFsWrite(rel, data, size, false);
        case FS_NTFS:  ensure_ntfs_mounted(v); return NtfsVWriteFile(rel, data, size);
        default: return false;
    }
}

bool VolDelete(char letter, const char* path)
{
    const Volume* cv = VolByLetter(letter);
    if (!cv || !cv->writable) return false;
    Volume* v = (Volume*)cv;
    const char* rel = path_after_drive(path);
    switch (v->fsType) {
        case FS_FAT32: return Fat32Delete(&v->fat, rel);
        case FS_RAM:   return RamFsDelete(rel);
        default: return false;
    }
}

bool VolCreateDir(char letter, const char* path)
{
    const Volume* cv = VolByLetter(letter);
    if (!cv || !cv->writable) return false;
    Volume* v = (Volume*)cv;
    const char* rel = path_after_drive(path);
    switch (v->fsType) {
        case FS_FAT32: return Fat32CreateDir(&v->fat, rel);
        case FS_RAM:   return RamFsCreateDir(rel);
        default: return false;
    }
}

int VolList(char letter, char (*names)[64], u64* sizes, u8* isDir, int max)
{
    const Volume* v = VolByLetter(letter);
    if (!v) return 0;
    switch (v->fsType) {
        case FS_FAT32: {
            Fat32Entry ents[128];
            int n = Fat32List((Fat32Volume*)&v->fat, "/", ents, max < 128 ? max : 128);
            for (int i = 0; i < n; ++i) {
                strncpy(names[i], ents[i].name, 63); names[i][63] = 0;
                sizes[i] = ents[i].size;
                isDir[i] = ents[i].isDir;
            }
            return n;
        }
        case FS_RAM: {
            int n = RamFsCount();
            if (n > max) n = max;
            for (int i = 0; i < n; ++i) {
                strncpy(names[i], RamFsName(i), 63); names[i][63] = 0;
                sizes[i] = RamFsSize(i);
                isDir[i] = RamFsDir(i) ? 1 : 0;
            }
            return n;
        }
        case FS_NTFS: {
            ensure_ntfs_mounted(v);
            char nbuf[64][64]; u64 sz[64];
            int n = NtfsVList(nbuf, sz, max < 64 ? max : 64);
            for (int i = 0; i < n; ++i) {
                strncpy(names[i], nbuf[i], 63); names[i][63] = 0;
                sizes[i] = sz[i];
                isDir[i] = 0;
            }
            return n;
        }
        case FS_ISO9660: {
            IsoEntry ents[64];
            int n = IsoList((IsoVolume*)&v->iso, ents, max < 64 ? max : 64);
            for (int i = 0; i < n; ++i) {
                strncpy(names[i], ents[i].name, 63); names[i][63] = 0;
                sizes[i] = ents[i].size;
                isDir[i] = ents[i].isDir;
            }
            return n;
        }
        default:
            return 0;
    }
}
