#include "fs.h"
#include "ntfs.h"
#include "bootfs.h"
#include "exfat.h"
#include "ramfs.h"
#include "volume.h"
#include "format.h"

// ---------------------------------------------------------------------------
// Unified path policy
//
//   N:\...  -> writable RAM drive
//   C:\...  -> boot ESP preload first, then the read-only NTFS volume
//   bare name -> same as C:\
//
// Kernel code (shell, PE loader) and the Win32 layer now agree on one meaning
// for every path.
// ---------------------------------------------------------------------------
static const char* fs_basename(const char* name)
{
    if (!name) return "";
    const char* p = name;
    if (strncmp(p, "\\\\?\\", 4) == 0 || strncmp(p, "\\??\\", 4) == 0)
        p += 4;
    if (p[0] && p[1] == ':') p += 2;
    const char* base = p;
    for (const char* q = p; *q; ++q)
        if (*q == '\\' || *q == '/' || *q == ':')
            base = q + 1;
    return base;
}

static char fs_drive_of(const char* name);   // forward declaration (defined below)

static bool fs_is_ram_path(const char* name)
{
    if (!name) return false;
    const char* p = name;
    if (strncmp(p, "\\\\?\\", 4) == 0 || strncmp(p, "\\??\\", 4) == 0)
        p += 4;
    return (p[0] == 'N' || p[0] == 'n') && p[1] == ':';
}

static int fs_ci_cmp(const char* a, const char* b)
{
    while (*a && *b) {
        char x = *a >= 'a' && *a <= 'z' ? *a - 32 : *a;
        char y = *b >= 'a' && *b <= 'z' ? *b - 32 : *b;
        if (x != y) return x - y;
        ++a; ++b;
    }
    return (u8)*a - (u8)*b;
}

bool FsReady()
{
    return NtfsReady() || BootFsReady() || RamFsCount() > 0;
}

const char* FsSource()
{
    if (NtfsReady() && BootFsReady())
        return "ESP preload + NTFS read-only + RAM drive";
    if (NtfsReady())
        return "NTFS read-only + RAM drive";
    if (BootFsReady())
        return "ESP preload + RAM drive";
    return "offline";
}

usize FsFileSize(const char* name)
{
    if (!name) return 0;
    const char* base = fs_basename(name);
    if (fs_is_ram_path(name))
        return RamFsFileSize(base);
    usize n = BootFsFileSize(base);
    if (n) return n;
    if (ExfatReady()) {
        n = ExfatFileSize(base);
        if (n) return n;
    }
    if (NtfsReady()) return NtfsFileSize(base);
    return 0;
}

usize FsReadFile(const char* name, void* out, usize cap)
{
    if (!name || !out) return 0;
    // Drive-qualified paths (X:\...) route through the volume manager, which
    // supports every detected filesystem: FAT32, NTFS, ISO9660, ReFS, RAM,
    // and FAT12 floppy.  This makes real disk I/O available to NVP programs
    // via the existing read_file ABI without any layout change.
    char d = fs_drive_of(name);
    if (d) {
        const Volume* v = VolByLetter(d);
        if (v) return VolRead(d, name, out, cap);
    }
    const char* base = fs_basename(name);
    if (fs_is_ram_path(name))
        return RamFsRead(base, out, cap > 0xFFFFFFFFu ? 0xFFFFFFFFu : (u32)cap);
    usize n = BootFsReadFile(base, out, cap);
    if (n) return n;
    if (ExfatReady()) {
        n = ExfatReadFile(base, out, cap);
        if (n) return n;
    }
    if (NtfsReady()) return NtfsReadFile(base, (char*)out, cap);
    return 0;
}

void FsList(char* out, usize cap)
{
    if (!out || !cap) return;
    int used = 0;
    out[0] = 0;

    auto add = [&](const char* name, u64 size, const char* tag) {
        char line[128];
        format(line, sizeof(line), "  %-28s %8u  %s\n", name, (u32)size, tag);
        usize n = strlen(line);
        if (used + n + 1 >= cap) return;
        memcpy(out + used, line, n);
        used += (int)n;
        out[used] = 0;
    };

    char (*names)[64] = new char[NtfsReady() ? 128 : 64][64];
    u64* sizes = new u64[NtfsReady() ? 128 : 64];
    int total = 0;

    for (int i = 0; i < BootFsCount(); ++i) {
        const char* nm = BootFsName(i);
        usize sz = BootFsSize(i);
        strncpy(names[total], nm, 63);
        names[total][63] = 0;
        sizes[total] = sz;
        ++total;
        add(names[total - 1], sz, "ESP");
    }

    if (ExfatReady() && total < 128) {
        char enames[64][64];
        u64 esizes[64];
        int e = ExfatSnapshot(enames, esizes, 64);
        for (int i = 0; i < e && total < 128; ++i) {
            bool dup = false;
            for (int j = 0; j < total; ++j)
                if (fs_ci_cmp(enames[i], names[j]) == 0) dup = true;
            if (dup) continue;
            strncpy(names[total], enames[i], 63);
            names[total][63] = 0;
            sizes[total] = esizes[i];
            ++total;
            add(names[total - 1], sizes[total - 1], "exFAT");
        }
    }

    if (NtfsReady() && total < 128) {
        int n = NtfsRootSnapshot(names + total, sizes + total, 128 - total);
        for (int i = 0; i < n; ++i) {
            bool dup = false;
            for (int j = 0; j < total; ++j)
                if (fs_ci_cmp(names[total + i], names[j]) == 0) dup = true;
            if (!dup) {
                add(names[total + i], sizes[total + i], "NTFS");
                ++total;
            }
        }
    }

    for (int i = 0; i < RamFsCount(); ++i)
        add(RamFsName(i), RamFsSize(i), "RAM");

    delete[] sizes;
    delete[] names;
}

// ---------------------------------------------------------------------------
// Real write support + drive enumeration (volume manager)
// ---------------------------------------------------------------------------
static char fs_drive_of(const char* name)
{
    if (!name || !*name) return 0;
    const char* p = name;
    if (strncmp(p, "\\\\?\\", 4) == 0 || strncmp(p, "\\??\\", 4) == 0) p += 4;
    // A drive letter is only valid when followed by ':'; a bare filename like
    // "DISKIO.NVP" must NOT be mistaken for drive D:.
    if (p[0] && p[1] == ':') return p[0];
    return 0;
}

bool FsWriteFile(const char* name, const void* data, u32 size)
{
    char d = fs_drive_of(name);
    if (d) {
        const Volume* v = VolByLetter(d);
        if (v && v->writable) return VolWrite(d, name, data, size);
    }
    // Bare name defaults to the writable RAM drive.
    return RamFsWrite(name, data, size, false);
}

bool FsDelete(const char* name)
{
    char d = fs_drive_of(name);
    if (d) {
        const Volume* v = VolByLetter(d);
        if (v && v->writable) return VolDelete(d, name);
    }
    return RamFsDelete(name);
}

bool FsCreateDir(const char* name)
{
    char d = fs_drive_of(name);
    if (d) {
        const Volume* v = VolByLetter(d);
        if (v && v->writable) return VolCreateDir(d, name);
    }
    return RamFsCreateDir(name);
}

usize FsFileSizeV(const char* name)
{
    char d = fs_drive_of(name);
    if (d) {
        const Volume* v = VolByLetter(d);
        if (v) return VolFileSize(d, name);
    }
    return FsFileSize(name);
}

int FsListDrives(char* letters, u8* types, char (*models)[48], int max)
{
    int n = VolCount();
    if (n > max) n = max;
    for (int i = 0; i < n; ++i) {
        const Volume* v = VolInfo(i);
        letters[i] = v->driveLetter;
        types[i] = v->fsType;
        strncpy(models[i], v->model, 47);
        models[i][47] = 0;
    }
    return n;
}
