// ---------------------------------------------------------------------------
// File system: read-only access to the NTFS root, plus enumeration.
// ---------------------------------------------------------------------------
static void* w_CreateFileA(const char* path, u32 access, u32 share, void* sa,
                           u32 disp, u32 flags, void* tmpl)
{
    (void)share; (void)sa; (void)flags; (void)tmpl;
    if (!path) { seterr(87); return H_INVALID; }
    if (w_stricmp(path, "CONOUT$") == 0 || w_stricmp(path, "CON") == 0)
        return g_stdOut;
    if (w_stricmp(path, "CONIN$") == 0)
        return g_stdIn;
    if (w_stricmp(path, "NUL") == 0)
        return H_NUL;

    if (access & 0x40000000u) {         // GENERIC_WRITE
        seterr(5);                      // read-only volume
        return H_INVALID;
    }
    if (disp == 1 || disp == 2) {       // CREATE_NEW / CREATE_ALWAYS
        seterr(5);
        return H_INVALID;
    }

    const char* base = path_base(path);
    int slot = -1;
    for (int i = 0; i < MAX_FILES; ++i)
        if (!g_files[i].used) { slot = i; break; }
    if (slot < 0) { seterr(8); return H_INVALID; }

    usize sz = NtfsFileSize(base);
    if (sz == 0) { seterr(2); return H_INVALID; }   // empty/absent

    u8* data = (u8*)mem_alloc(sz);
    if (!data) { seterr(8); return H_INVALID; }
    if (NtfsReadFile(base, (char*)data, sz) == 0) {
        seterr(2);
        return H_INVALID;
    }

    FileObj* f = &g_files[slot];
    f->used = true;
    f->data = data;
    f->size = sz;
    f->pos = 0;
    strncpy(f->name, base, sizeof(f->name) - 1);
    f->name[sizeof(f->name) - 1] = 0;
    return file_handle(slot);
}

static void* w_CreateFileW(const u16* path, u32 access, u32 share, void* sa,
                           u32 disp, u32 flags, void* tmpl)
{
    char a[260];
    w2a(path, a, sizeof(a));
    return w_CreateFileA(a, access, share, sa, disp, flags, tmpl);
}

static void* w_CloseHandle(void* h)
{
    int i = file_index(h);
    if (i >= 0 && g_files[i].used) {
        g_files[i].used = false;
        g_files[i].data = nullptr;
    }
    return (void*)1;
}

static usize file_size_of(void* h)
{
    FileObj* f = file_at(h);
    return f ? f->size : 0;
}

static u32 w_GetFileSize(void* h, u32* high)
{
    usize sz = file_size_of(h);
    if (high) *high = (u32)(sz >> 32);
    return (u32)sz;
}
static int w_GetFileSizeEx(void* h, i64* size)
{
    if (!file_at(h)) { seterr(6); if (size) *size = 0; return 0; }
    if (size) *size = (i64)file_size_of(h);
    return 1;
}

static int w_SetFilePointerEx(void* h, i64 dist, i64* newPos, u32 method)
{
    FileObj* f = file_at(h);
    if (!f) { seterr(6); return 0; }
    i64 base = 0;
    if (method == 1) base = (i64)f->pos;
    else if (method == 2) base = (i64)f->size;
    i64 np = base + dist;
    if (np < 0) np = 0;
    if (np > (i64)f->size) np = (i64)f->size;
    f->pos = (usize)np;
    if (newPos) *newPos = np;
    return 1;
}
static u32 w_SetFilePointer(void* h, i32 dist, i32* high, u32 method)
{
    FileObj* f = file_at(h);
    if (!f) { seterr(6); return 0xFFFFFFFF; }
    i64 d = (i64)dist;
    if (high && (method == 0)) d = ((i64)(u32)*high << 32) | (u32)dist;
    i64 np = 0;
    w_SetFilePointerEx(h, d, &np, method);
    if (high) *high = (u32)(np >> 32);
    return (u32)np;
}

static int w_FlushFileBuffers(void* h) { (void)h; return 1; }
static int w_FlushViewOfFile(void* addr, usize n) { (void)addr; (void)n; return 1; }

static int w_GetFileTime(void* h, u64* create, u64* access, u64* write)
{
    (void)h;
    if (create) *create = 0;
    if (access) *access = 0;
    if (write) *write = 0;
    return 1;
}
static int w_SetFileTime(void* h, const u64* c, const u64* a, const u64* w)
{
    (void)h; (void)c; (void)a; (void)w;
    return 1;
}
static int w_GetFileInformationByHandle(void* h, void* info)
{
    FileObj* f = file_at(h);
    if (!f || !info) { seterr(6); return 0; }
    u8* p = (u8*)info;
    memset(p, 0, 52);
    *(u32*)(p + 0) = 0x20;              // attributes
    *(u32*)(p + 28) = (u32)(f->size >> 32);
    *(u32*)(p + 32) = (u32)f->size;
    *(u32*)(p + 36) = 1;                // number of links
    return 1;
}

// Find* ----------------------------------------------------------------
struct FindObj {
    bool used;
    int count;
    int cursor;
    char pattern[128];
    char names[32][64];
    u64 sizes[32];
};
static const int MAX_FINDS = 4;
static FindObj g_finds[MAX_FINDS];

static bool wildcard(const char* pat, const char* name)
{
    while (*pat) {
        if (*pat == '*') {
            ++pat;
            if (!*pat) return true;
            for (const char* t = name;; ++t) {
                if (wildcard(pat, t)) return true;
                if (!*t) return false;
            }
        } else if (*pat == '?') {
            if (!*name) return false;
            ++pat; ++name;
        } else {
            int a = (*pat >= 'A' && *pat <= 'Z') ? *pat + 32 : *pat;
            int b = (*name >= 'A' && *name <= 'Z') ? *name + 32 : *name;
            if (a != b) return false;
            ++pat; ++name;
        }
    }
    return *name == 0;
}

static void fill_find_a(void* data, const char* name, u64 size)
{
    if (!data) return;
    u8* p = (u8*)data;
    memset(p, 0, 320);
    *(u32*)(p + 0) = 0x20;
    *(u32*)(p + 28) = (u32)(size >> 32);
    *(u32*)(p + 32) = (u32)size;
    strncpy((char*)(p + 44), name, 259);
}
static void fill_find_w(void* data, const char* name, u64 size)
{
    if (!data) return;
    u8* p = (u8*)data;
    memset(p, 0, 592);
    *(u32*)(p + 0) = 0x20;
    *(u32*)(p + 28) = (u32)(size >> 32);
    *(u32*)(p + 32) = (u32)size;
    a2w(name, (u16*)(p + 44), 260);
}

static int find_index(void* h)
{
    u64 v = (u64)(usize)h;
    if (v >= 0x3000 && v < 0x3000 + (u64)MAX_FINDS)
        return (int)(v - 0x3000);
    return -1;
}
static FindObj* find_at(void* h)
{
    int i = find_index(h);
    return (i >= 0 && g_finds[i].used) ? &g_finds[i] : nullptr;
}

static bool find_next_match(FindObj* f, int* out)
{
    while (f->cursor < f->count) {
        int i = f->cursor++;
        if (wildcard(f->pattern, f->names[i])) { *out = i; return true; }
    }
    return false;
}

static void* find_first(const char* pattern)
{
    int slot = -1;
    for (int i = 0; i < MAX_FINDS; ++i)
        if (!g_finds[i].used) { slot = i; break; }
    if (slot < 0) { seterr(8); return H_INVALID; }
    FindObj* f = &g_finds[slot];
    memset(f, 0, sizeof(*f));
    f->used = true;
    const char* pat = path_base(pattern ? pattern : "*");
    strncpy(f->pattern, pat[0] ? pat : "*", sizeof(f->pattern) - 1);
    f->count = NtfsRootSnapshot(f->names, f->sizes, 32);
    f->cursor = 0;
    int idx;
    if (!find_next_match(f, &idx)) {
        f->used = false;
        seterr(2);
        return H_INVALID;
    }
    return (void*)(usize)(0x3000 + slot);
}

static void* w_FindFirstFileA(const char* pattern, void* data)
{
    void* h = find_first(pattern);
    if (h == H_INVALID) return h;
    FindObj* f = find_at(h);
    int idx = f->cursor - 1;
    fill_find_a(data, f->names[idx], f->sizes[idx]);
    return h;
}
static void* w_FindFirstFileW(const u16* pattern, void* data)
{
    char a[260];
    w2a(pattern, a, sizeof(a));
    void* h = find_first(a);
    if (h == H_INVALID) return h;
    FindObj* f = find_at(h);
    int idx = f->cursor - 1;
    fill_find_w(data, f->names[idx], f->sizes[idx]);
    return h;
}
static void* w_FindFirstFileExW(const u16* pattern, u32 infoLevel, void* data,
                                u32 searchOp, void* filter, u32 flags)
{
    (void)infoLevel; (void)searchOp; (void)filter; (void)flags;
    return w_FindFirstFileW(pattern, data);
}
static int w_FindNextFileA(void* h, void* data)
{
    FindObj* f = find_at(h);
    if (!f) { seterr(6); return 0; }
    int idx;
    if (!find_next_match(f, &idx)) { seterr(18); return 0; }
    fill_find_a(data, f->names[idx], f->sizes[idx]);
    return 1;
}
static int w_FindNextFileW(void* h, void* data)
{
    FindObj* f = find_at(h);
    if (!f) { seterr(6); return 0; }
    int idx;
    if (!find_next_match(f, &idx)) { seterr(18); return 0; }
    fill_find_w(data, f->names[idx], f->sizes[idx]);
    return 1;
}
static int w_FindClose(void* h)
{
    FindObj* f = find_at(h);
    if (f) f->used = false;
    return 1;
}

// Attributes / directory / paths --------------------------------------
static u32 w_GetFileAttributesA(const char* path)
{
    if (!path || !path[0]) { seterr(87); return 0xFFFFFFFF; }
    const char* base = path_base(path);
    if (!base[0] || w_stricmp(base, ".") == 0)
        return 0x10;                    // FILE_ATTRIBUTE_DIRECTORY
    if (NtfsFileSize(base) > 0)
        return 0x20;                    // FILE_ATTRIBUTE_ARCHIVE
    seterr(2);
    return 0xFFFFFFFF;
}
static u32 w_GetFileAttributesW(const u16* path)
{
    char a[260];
    w2a(path, a, sizeof(a));
    return w_GetFileAttributesA(a);
}
static int w_SetFileAttributesA(const char* path, u32 attr)
{
    (void)path; (void)attr;
    seterr(5);
    return 0;
}
static int w_SetFileAttributesW(const u16* path, u32 attr)
{
    (void)path; (void)attr;
    seterr(5);
    return 0;
}

static int w_DeleteFileA(const char* path) { (void)path; seterr(5); return 0; }
static int w_DeleteFileW(const u16* path) { (void)path; seterr(5); return 0; }
static int w_CopyFileA(const char* a, const char* b, int failIfExists)
{
    (void)a; (void)b; (void)failIfExists;
    seterr(5);
    return 0;
}
static int w_CopyFileW(const u16* a, const u16* b, int failIfExists)
{
    (void)a; (void)b; (void)failIfExists;
    seterr(5);
    return 0;
}
static int w_MoveFileA(const char* a, const char* b) { (void)a; (void)b; seterr(5); return 0; }
static int w_MoveFileW(const u16* a, const u16* b) { (void)a; (void)b; seterr(5); return 0; }
static int w_MoveFileExA(const char* a, const char* b, u32 flags)
{
    (void)a; (void)b; (void)flags;
    seterr(5);
    return 0;
}
static int w_MoveFileExW(const u16* a, const u16* b, u32 flags)
{
    (void)a; (void)b; (void)flags;
    seterr(5);
    return 0;
}
static int w_CreateDirectoryA(const char* path, void* sa)
{
    (void)path; (void)sa;
    seterr(5);
    return 0;
}
static int w_CreateDirectoryW(const u16* path, void* sa)
{
    (void)path; (void)sa;
    seterr(5);
    return 0;
}
static int w_RemoveDirectoryA(const char* path) { (void)path; seterr(5); return 0; }
static int w_RemoveDirectoryW(const u16* path) { (void)path; seterr(5); return 0; }

static u32 w_GetCurrentDirectoryA(u32 cap, char* buf)
{
    const char* cwd = "C:\\";
    u32 n = 3;
    if (buf && cap) {
        u32 c = n < cap - 1 ? n : cap - 1;
        memcpy(buf, cwd, c);
        buf[c] = 0;
    }
    return n;
}
static u32 w_GetCurrentDirectoryW(u32 cap, u16* buf)
{
    if (buf && cap) a2w("C:\\", buf, (int)cap);
    return 3;
}
static int w_SetCurrentDirectoryA(const char* path) { (void)path; return 1; }
static int w_SetCurrentDirectoryW(const u16* path) { (void)path; return 1; }

static u32 w_GetFullPathNameA(const char* name, u32 cap, char* buf, char** filePart)
{
    if (!name) return 0;
    u32 n = (u32)strlen(name);
    if (buf && cap) {
        u32 c = n < cap - 1 ? n : cap - 1;
        memcpy(buf, name, c);
        buf[c] = 0;
        if (filePart) *filePart = buf;
    }
    return n;
}
static u32 w_GetFullPathNameW(const u16* name, u32 cap, u16* buf, u16** filePart)
{
    char a[260];
    w2a(name, a, sizeof(a));
    u32 n = (u32)strlen(a);
    if (buf && cap) {
        a2w(a, buf, (int)cap);
        if (filePart) *filePart = buf;
    }
    return n;
}

static u32 w_GetTempPathA(u32 cap, char* buf)
{
    const char* t = "C:\\TEMP\\";
    u32 n = 7;
    if (buf && cap) {
        u32 c = n < cap - 1 ? n : cap - 1;
        memcpy(buf, t, c);
        buf[c] = 0;
    }
    return n;
}
static u32 w_GetTempPathW(u32 cap, u16* buf)
{
    if (buf && cap) a2w("C:\\TEMP\\", buf, (int)cap);
    return 7;
}
static u32 w_GetTempFileNameA(const char* path, const char* prefix, u32 unique, char* buf)
{
    const char* p = (prefix && prefix[0]) ? prefix : "tmp";
    char line[300];
    format(line, sizeof(line), "%s%s%04u.tmp", path ? path : "C:\\",
           p, (unsigned)(unique & 0xFFFF));
    strcpy(buf, line);
    return unique ? unique : 1;
}
static u32 w_GetTempFileNameW(const u16* path, const u16* prefix, u32 unique, u16* buf)
{
    char pth[260], pre[64], out[300];
    w2a(path, pth, sizeof(pth));
    w2a(prefix, pre, sizeof(pre));
    u32 n = w_GetTempFileNameA(pth, pre, unique, out);
    if (buf) a2w(out, buf, 300);
    return n;
}

static int w_GetDiskFreeSpaceExA(const char* path, u64* avail, u64* total, u64* freeBytes)
{
    (void)path;
    if (avail) *avail = 1024ull * 1024 * 1024;
    if (total) *total = 1024ull * 1024 * 1024;
    if (freeBytes) *freeBytes = 1024ull * 1024 * 1024;
    return 1;
}
static int w_GetDiskFreeSpaceExW(const u16* path, u64* avail, u64* total, u64* freeBytes)
{
    (void)path;
    return w_GetDiskFreeSpaceExA(nullptr, avail, total, freeBytes);
}
static int w_GetDiskFreeSpaceA(const char* path, u32* spc, u32* bps,
                               u32* freeClusters, u32* totalClusters)
{
    (void)path;
    if (spc) *spc = 8;
    if (bps) *bps = 512;
    if (freeClusters) *freeClusters = 1024;
    if (totalClusters) *totalClusters = 8192;
    return 1;
}
static int w_GetDiskFreeSpaceW(const u16* path, u32* spc, u32* bps,
                               u32* freeClusters, u32* totalClusters)
{
    (void)path;
    return w_GetDiskFreeSpaceA(nullptr, spc, bps, freeClusters, totalClusters);
}
static u32 w_GetDriveTypeA(const char* path) { (void)path; return 3; }  // DRIVE_FIXED
static u32 w_GetDriveTypeW(const u16* path) { (void)path; return 3; }
static u32 w_GetLogicalDrives() { return 1u << 2; }                    // C:

static u32 w_GetLogicalDriveStringsA(u32 cap, char* buf)
{
    const char* s = "C:\\";
    u32 n = 4;
    if (buf && cap >= 4) memcpy(buf, s, 4);
    return n;
}
static u32 w_GetLogicalDriveStringsW(u32 cap, u16* buf)
{
    if (buf && cap >= 4) a2w("C:\\", buf, (int)cap);
    return 4;
}

static int w_GetVolumeInformationA(const char* root, char* name, u32 nameCap,
                                   u32* serial, u32* maxLen, u32* flags,
                                   char* fsName, u32 fsCap)
{
    (void)root;
    if (name && nameCap) strncpy(name, "NOVAOS", nameCap - 1);
    if (name && nameCap) name[nameCap - 1] = 0;
    if (serial) *serial = 0x4E4F5641;
    if (maxLen) *maxLen = 255;
    if (flags) *flags = 0;
    if (fsName && fsCap) strncpy(fsName, "NTFS", fsCap - 1);
    if (fsName && fsCap) fsName[fsCap - 1] = 0;
    return 1;
}
static int w_GetVolumeInformationW(const u16* root, u16* name, u32 nameCap,
                                   u32* serial, u32* maxLen, u32* flags,
                                   u16* fsName, u32 fsCap)
{
    (void)root;
    if (name && nameCap) a2w("NOVAOS", name, (int)nameCap);
    if (serial) *serial = 0x4E4F5641;
    if (maxLen) *maxLen = 255;
    if (flags) *flags = 0;
    if (fsName && fsCap) a2w("NTFS", fsName, (int)fsCap);
    return 1;
}

static void* w_CreateFileMappingA(void* h, void* sa, u32 prot, u32 hi, u32 lo, const char* name)
{
    (void)h; (void)sa; (void)prot; (void)hi; (void)lo; (void)name;
    seterr(6);
    return nullptr;
}
static void* w_CreateFileMappingW(void* h, void* sa, u32 prot, u32 hi, u32 lo, const u16* name)
{
    (void)h; (void)sa; (void)prot; (void)hi; (void)lo; (void)name;
    seterr(6);
    return nullptr;
}
static void* w_MapViewOfFile(void* map, u32 access, u32 hi, u32 lo, usize n)
{
    (void)map; (void)access; (void)hi; (void)lo; (void)n;
    seterr(6);
    return nullptr;
}
static int w_UnmapViewOfFile(const void* addr) { (void)addr; return 1; }
