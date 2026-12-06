#include "ramfs.h"
#include "heap.h"

// Writable in-memory file system.  See ramfs.h for the design notes.
struct RamFile {
    bool  used;
    bool  dir;
    char  name[64];
    u8*   data;
    u32   size;
    u32   cap;
};

static RamFile g_files[RAMFS_MAX_FILES];
static bool    g_ready = false;

static char lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool name_eq(const char* a, const char* b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        if (lower_ascii(*a) != lower_ascii(*b))
            return false;
        ++a; ++b;
    }
    return *a == 0 && *b == 0;
}

static const char* base_name(const char* path)
{
    if (!path) return "";
    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    return base;
}

static void copy_name(char* dst, const char* src)
{
    const char* base = base_name(src);
    usize n = 0;
    while (base[n] && n + 1 < 64) { dst[n] = base[n]; ++n; }
    dst[n] = 0;
}

bool RamFsInit()
{
    memset(g_files, 0, sizeof(g_files));
    g_ready = true;
    return true;
}

bool RamFsReady() { return g_ready; }

int find_slot(const char* name)
{
    if (!name || !*name) return -1;
    const char* base = base_name(name);
    for (int i = 0; i < RAMFS_MAX_FILES; ++i)
        if (g_files[i].used && name_eq(g_files[i].name, base))
            return i;
    return -1;
}

static int free_slot()
{
    for (int i = 0; i < RAMFS_MAX_FILES; ++i)
        if (!g_files[i].used)
            return i;
    return -1;
}

bool RamFsCreate(const char* name, bool dir)
{
    if (!g_ready || !name || !*name) return false;
    if (find_slot(name) >= 0) return false;      // already exists
    int slot = free_slot();
    if (slot < 0) return false;

    RamFile& f = g_files[slot];
    memset(&f, 0, sizeof(f));
    copy_name(f.name, name);
    f.used = true;
    f.dir = dir;
    if (!dir) {
        f.data = (u8*)kmalloc(64, 16);
        if (!f.data) { memset(&f, 0, sizeof(f)); return false; }
        f.cap = 64;
    }
    return true;
}

bool RamFsCreateDir(const char* name) { return RamFsCreate(name, true); }

bool RamFsDelete(const char* name)
{
    int i = find_slot(name);
    if (i < 0) return false;
    RamFile& f = g_files[i];
    // Refuse to delete a non-empty directory implicitly.
    if (f.dir) {
        const char* base = f.name;
        usize n = strlen(base);
        for (int k = 0; k < RAMFS_MAX_FILES; ++k) {
            if (!g_files[k].used || k == i) continue;
            const char* other = base_name(g_files[k].name);
            if (strncmp(other, base, n) == 0 && other[n] == '/')
                return false;
        }
    }
    memset(&f, 0, sizeof(f));                    // heap is bump allocated
    return true;
}

static bool ensure_capacity(RamFile& f, u32 need)
{
    if (need <= f.cap) return true;
    u32 cap = f.cap ? f.cap : 64;
    while (cap < need && cap < RAMFS_FILE_MAX) {
        cap = cap < RAMFS_FILE_MAX / 2 ? cap * 2 : RAMFS_FILE_MAX;
    }
    if (cap < need) return false;
    u8* next = (u8*)kmalloc(cap, 16);
    if (!next) return false;
    if (f.data && f.size) memcpy(next, f.data, f.size);
    f.data = next;
    f.cap = cap;
    return true;
}

bool RamFsWrite(const char* name, const void* data, u32 size, bool append)
{
    if (!g_ready || !name || !*name) return false;
    int i = find_slot(name);
    if (i < 0) {
        if (!RamFsCreate(name, false)) return false;
        i = find_slot(name);
        if (i < 0) return false;
    }
    RamFile& f = g_files[i];
    if (f.dir) return false;

    u32 start = append ? f.size : 0;
    u64 end = (u64)start + size;
    if (end > RAMFS_FILE_MAX) return false;
    if (!ensure_capacity(f, (u32)end)) return false;
    if (size && data)
        memcpy(f.data + start, data, size);
    f.size = (u32)end;
    return true;
}

bool RamFsWriteText(const char* name, const char* text)
{
    if (!text) text = "";
    return RamFsWrite(name, text, (u32)strlen(text), false);
}

u32 RamFsRead(const char* name, void* out, u32 cap)
{
    int i = find_slot(name);
    if (i < 0 || !out || !cap) return 0;
    RamFile& f = g_files[i];
    if (f.dir || !f.data) return 0;
    u32 n = f.size < cap ? f.size : cap;
    memcpy(out, f.data, n);
    return n;
}

u32 RamFsFileSize(const char* name)
{
    int i = find_slot(name);
    return i < 0 ? 0 : g_files[i].size;
}

bool RamFsExists(const char* name) { return find_slot(name) >= 0; }

bool RamFsIsDir(const char* name)
{
    int i = find_slot(name);
    return i >= 0 && g_files[i].dir;
}

bool RamFsRename(const char* from, const char* to)
{
    int i = find_slot(from);
    if (i < 0 || !to || !*to) return false;
    if (find_slot(to) >= 0) return false;
    copy_name(g_files[i].name, to);
    return true;
}

bool RamFsCopy(const char* from, const char* to)
{
    int i = find_slot(from);
    if (i < 0 || !to || !*to || find_slot(to) >= 0) return false;
    RamFile& src = g_files[i];
    if (src.dir) return RamFsCreate(to, true);
    if (!RamFsCreate(to, false)) return false;
    return RamFsWrite(to, src.data, src.size, false);
}

int RamFsCount()
{
    int n = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; ++i)
        if (g_files[i].used && !g_files[i].dir) ++n;
    return n;
}

const char* RamFsName(int index)
{
    if (index < 0) return "";
    int n = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; ++i) {
        if (!g_files[i].used || g_files[i].dir) continue;
        if (n++ == index) return g_files[i].name;
    }
    return "";
}

u32 RamFsSize(int index)
{
    if (index < 0) return 0;
    int n = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; ++i) {
        if (!g_files[i].used || g_files[i].dir) continue;
        if (n++ == index) return g_files[i].size;
    }
    return 0;
}

bool RamFsDir(int index)
{
    if (index < 0) return false;
    int n = 0;
    for (int i = 0; i < RAMFS_MAX_FILES; ++i) {
        if (!g_files[i].used) continue;
        if (n++ == index) return g_files[i].dir;
    }
    return false;
}

int RamFsSnapshot(char (*names)[64], u64* sizes, int max)
{
    if (!names || !sizes || max <= 0) return 0;
    int n = 0;
    for (int i = 0; i < RAMFS_MAX_FILES && n < max; ++i) {
        if (!g_files[i].used) continue;
        usize k = 0;
        while (g_files[i].name[k] && k + 1 < 64) {
            names[n][k] = g_files[i].name[k];
            ++k;
        }
        names[n][k] = 0;
        sizes[n] = g_files[i].size;
        ++n;
    }
    return n;
}
