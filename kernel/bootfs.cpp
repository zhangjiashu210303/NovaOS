#include "bootfs.h"
#include "format.h"

struct BootFile {
    char name[64];
    const void* data;
    usize size;
};

static BootFile g_files[BOOTFS_MAX_FILES];
static int g_count = 0;

static char lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool name_eq(const char* a, const char* b)
{
    while (*a && *b) {
        if (lower_ascii(*a) != lower_ascii(*b))
            return false;
        ++a;
        ++b;
    }
    return *a == 0 && *b == 0;
}

static const char* base_name(const char* path)
{
    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    return base;
}

static int find_file(const char* name)
{
    if (!name)
        return -1;
    const char* base = base_name(name);
    for (int i = 0; i < g_count; ++i) {
        if (name_eq(g_files[i].name, name) ||
            name_eq(g_files[i].name, base))
            return i;
    }
    return -1;
}

bool BootFsAdd(const char* name, const void* data, usize size)
{
    if (!name || !*name || !data || !size)
        return false;
    if (g_count >= BOOTFS_MAX_FILES)
        return false;
    const char* base = base_name(name);
    if (find_file(base) >= 0)
        return true;                    // first copy wins
    BootFile* f = &g_files[g_count++];
    usize n = 0;
    while (base[n] && n + 1 < sizeof(f->name)) {
        f->name[n] = base[n];
        ++n;
    }
    f->name[n] = 0;
    f->data = data;
    f->size = size;
    return true;
}

bool BootFsReady()
{
    return g_count > 0;
}

int BootFsCount()
{
    return g_count;
}

const char* BootFsName(int index)
{
    if (index < 0 || index >= g_count)
        return "";
    return g_files[index].name;
}

const void* BootFsData(int index)
{
    if (index < 0 || index >= g_count)
        return nullptr;
    return g_files[index].data;
}

usize BootFsSize(int index)
{
    if (index < 0 || index >= g_count)
        return 0;
    return g_files[index].size;
}

usize BootFsFileSize(const char* name)
{
    int i = find_file(name);
    return i < 0 ? 0 : g_files[i].size;
}

int BootFsIndex(const char* name)
{
    return find_file(name);
}

const void* BootFsDataName(const char* name, usize* size)
{
    int i = find_file(name);
    if (i < 0) {
        if (size) *size = 0;
        return nullptr;
    }
    if (size) *size = g_files[i].size;
    return g_files[i].data;
}

usize BootFsReadFile(const char* name, void* out, usize cap)
{
    int i = find_file(name);
    if (i < 0 || !out || !cap)
        return 0;
    usize n = g_files[i].size;
    if (n > cap)
        n = cap;
    const u8* src = (const u8*)g_files[i].data;
    u8* dst = (u8*)out;
    for (usize k = 0; k < n; ++k)
        dst[k] = src[k];
    return n;
}

void BootFsList(char* out, usize cap)
{
    if (!out || !cap)
        return;
    usize o = 0;
    for (int i = 0; i < g_count && o + 96 < cap; ++i) {
        char line[96];
        format(line, sizeof(line), "%-24s %8u bytes  [boot]\n",
               g_files[i].name, (u32)g_files[i].size);
        for (usize k = 0; line[k] && o + 1 < cap; ++k)
            out[o++] = line[k];
    }
    out[o] = 0;
}
