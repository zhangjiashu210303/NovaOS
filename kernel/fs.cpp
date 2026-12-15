#include "fs.h"
#include "ntfs.h"
#include "bootfs.h"
#include "exfat.h"
#include "fat32.h"
#include "ramfs.h"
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
    return NtfsReady() || ExfatReady() || Fat32Ready() || BootFsReady() || RamFsCount() > 0;
}

const char* FsSource()
{
    if (NtfsReady() && Fat32Ready() && BootFsReady())
        return "ESP preload + NTFS + FAT32 + exFAT read-only + RAM drive";
    if (NtfsReady() && BootFsReady())
        return "ESP preload + NTFS/FAT32/exFAT read-only + RAM drive";
    if (Fat32Ready())
        return "FAT32 + exFAT read-only + RAM drive";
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
    if (Fat32Ready()) {
        n = Fat32FileSize(base);
        if (n) return n;
    }
    if (NtfsReady()) return NtfsFileSize(base);
    return 0;
}

usize FsReadFile(const char* name, void* out, usize cap)
{
    if (!name || !out) return 0;
    const char* base = fs_basename(name);
    if (fs_is_ram_path(name))
        return RamFsRead(base, out, cap > 0xFFFFFFFFu ? 0xFFFFFFFFu : (u32)cap);
    usize n = BootFsReadFile(base, out, cap);
    if (n) return n;
    if (ExfatReady()) {
        n = ExfatReadFile(base, out, cap);
        if (n) return n;
    }
    if (Fat32Ready()) {
        n = Fat32ReadFile(base, out, cap);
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

    char (*names)[64] = new char[128][64];
    u64* sizes = new u64[128];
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

    if (Fat32Ready() && total < 128) {
        char fnames[64][64];
        u64 fsizes[64];
        int f = Fat32Snapshot(fnames, fsizes, 64);
        for (int i = 0; i < f && total < 128; ++i) {
            bool dup = false;
            for (int j = 0; j < total; ++j)
                if (fs_ci_cmp(fnames[i], names[j]) == 0) dup = true;
            if (dup) continue;
            strncpy(names[total], fnames[i], 63);
            names[total][63] = 0;
            sizes[total] = fsizes[i];
            ++total;
            add(names[total - 1], sizes[total - 1], "FAT32");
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
// Writable front end
//   N:\...  -> RAM drive
//   other   -> FAT32 volume first, then exFAT volume
// ---------------------------------------------------------------------------
bool FsWriteFile(const char* name, const void* data, usize size, bool append)
{
    if (!name || !data) return false;
    const char* base = fs_basename(name);
    if (fs_is_ram_path(name))
        return RamFsWrite(base, data, (u32)size, append);
    // Prefer a volume that already contains the file (avoid creating a
    // duplicate on the wrong partition).  Otherwise create on FAT32 first.
    if (Fat32Ready() && Fat32FileSize(base) > 0)
        return Fat32WriteFile(base, data, size, append);
    if (ExfatReady() && ExfatFileSize(base) > 0)
        return ExfatWriteFile(base, data, size, append);
    if (Fat32Ready()) {
        Fat32Create(base);
        if (Fat32WriteFile(base, data, size, append)) return true;
    }
    if (ExfatReady()) {
        ExfatCreate(base);
        if (ExfatWriteFile(base, data, size, append)) return true;
    }
    return false;
}

bool FsCreateFile(const char* name)
{
    if (!name || !*name) return false;
    const char* base = fs_basename(name);
    if (fs_is_ram_path(name))
        return RamFsCreate(base, false) || RamFsExists(base);
    if (Fat32Ready() && Fat32Create(base)) return true;
    if (ExfatReady() && ExfatCreate(base)) return true;
    return false;
}

bool FsDeleteFile(const char* name)
{
    if (!name || !*name) return false;
    const char* base = fs_basename(name);
    if (fs_is_ram_path(name))
        return RamFsDelete(base);
    if (Fat32Ready() && Fat32Delete(base)) return true;
    if (ExfatReady() && ExfatDelete(base)) return true;
    return false;
}
