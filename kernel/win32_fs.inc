// Filesystem trace -----------------------------------------------------
// Import failures were invisible: importlib just reports "No module named X"
// while the real cause (a listing or attribute probe returning 0) is hidden in
// the shim.  When enabled, the first N answers are printed to the screen.
static int g_fsTraceLeft = 0;
void Win32FsTraceEnable(int lines) { g_fsTraceLeft = lines; serial_printf("FS: trace=%d\n", lines); }

static u32 getattr_impl(const char* path);   // defined with the attribute calls

static void fs_trace(const char* what, const char* path, int result)
{
    if (g_fsTraceLeft <= 0) return;
    --g_fsTraceLeft;
    char line[220];
    format(line, sizeof(line), "fs %-5s %-56s -> %d",
           what, path ? path : "(null)", result);
    ShellPrint("%s\n", line);
}

// ---------------------------------------------------------------------------
// File system: read-only access to the NTFS root, plus enumeration.
// ---------------------------------------------------------------------------// Python standard library archive -------------------------------------------
// PYTHON.LIB packs Lib/*.py into one flat file.  Paths containing "Lib\" are
// served from it so the interpreter stays a pure EXE.  The archive is parsed
// once into an entry index: importlib lists a directory for every path entry,
// so re-parsing the whole archive per lookup would be far too slow.
struct PyEntry {
    const char* name;               // archive-relative, backslash separated
    u32 nameLen;                    // names are NOT NUL-terminated in the file
    const u8* data;
    u32 size;
};

static const int MAX_PY_ENTRIES = 4096;
static u8* g_pyLibData = nullptr;
static u32 g_pyLibSize = 0;
static PyEntry g_pyEntries[MAX_PY_ENTRIES];
static u32 g_pyEntryCount = 0;

static bool pylib_parse()
{
    if (!g_pyLibData) return false;
    u8* base = g_pyLibData;
    u32 end = g_pyLibSize;
    if (end < 12 || memcmp(base, "PYLIB001", 8) != 0) return false;
    u32 count = (u32)base[8] | ((u32)base[9] << 8) | ((u32)base[10] << 16) |
                ((u32)base[11] << 24);
    u8* p = base + 12;
    u32 n = 0;
    for (u32 i = 0; i < count && n < (u32)MAX_PY_ENTRIES; ++i) {
        if (p + 2 > base + end) break;
        u16 nl = (u16)(p[0] | (p[1] << 8));
        p += 2;
        if (p + nl + 4 > base + end) break;
        g_pyEntries[n].name = (const char*)p;
        g_pyEntries[n].nameLen = nl;
        p += nl;
        u32 sz = (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
        p += 4;
        if (p + sz > base + end) break;
        g_pyEntries[n].data = p;
        g_pyEntries[n].size = sz;
        ++n;
        p += sz;
    }
    g_pyEntryCount = n;
    return n > 0;
}

static int g_pyLibState = 0;            // 0 untried, 1 ready, -1 failed
static bool g_pyLibWarned = false;

static bool pylib_load()
{
    if (g_pyLibData) return true;
    if (g_pyLibState < 0) return false;

    // The archive is ~40 MiB and already resident in the boot set.  Copying it
    // into the kernel heap (a bump allocator that never reclaims) used to fail
    // silently once the Python image was mapped, which left the interpreter
    // with no stdlib at all ("No module named 'encodings'").  Use the boot
    // buffer in place instead.
    usize sz = 0;
    const void* raw = BootFsDataName("PYTHON.LIB", &sz);
    if (raw && sz) {
        g_pyLibData = (u8*)raw;
        g_pyLibSize = (u32)sz;
    } else {
        // Not in the boot set: read it through the heap if it is small enough
        // to have any chance of fitting.
        u32 size = (u32)BootFsFileSize("PYTHON.LIB");
        if (size) {
            u8* data = (u8*)mem_alloc(size);
            if (data && BootFsReadFile("PYTHON.LIB", (char*)data, size) == size) {
                g_pyLibData = data;
                g_pyLibSize = size;
            } else if (data) {
                mem_free(data);
            }
        }
    }

    if (!g_pyLibData) {
        g_pyLibState = -1;
        if (!g_pyLibWarned) {
            g_pyLibWarned = true;
            ShellPrint("pylib: PYTHON.LIB missing from boot set (bootfs=%u bytes, %d files)\n",
                       (u32)BootFsFileSize("PYTHON.LIB"), BootFsCount());
        }
        return false;
    }
    if (!pylib_parse()) {
        g_pyLibState = -1;
        if (!g_pyLibWarned) {
            g_pyLibWarned = true;
            ShellPrint("pylib: bad archive header (%c%c%c%c%c%c%c%c, %u bytes)\n",
                       g_pyLibSize > 7 ? (char)g_pyLibData[0] : '?',
                       g_pyLibSize > 7 ? (char)g_pyLibData[1] : '?',
                       g_pyLibSize > 7 ? (char)g_pyLibData[2] : '?',
                       g_pyLibSize > 7 ? (char)g_pyLibData[3] : '?',
                       g_pyLibSize > 7 ? (char)g_pyLibData[4] : '?',
                       g_pyLibSize > 7 ? (char)g_pyLibData[5] : '?',
                       g_pyLibSize > 7 ? (char)g_pyLibData[6] : '?',
                       g_pyLibSize > 7 ? (char)g_pyLibData[7] : '?',
                       g_pyLibSize);
        }
        g_pyLibData = nullptr;
        g_pyLibSize = 0;
        g_pyEntryCount = 0;
        return false;
    }
    g_pyLibState = 1;
    return true;
}

static const char* pylib_tail(const char* path)
{
    if (!path) return nullptr;
    // Match the *first* complete "lib" path component.  Matching the last
    // occurrence would split "C:\lib\importlib\..." at the "lib" inside
    // "importlib" and send lookups to the archive root.
    for (const char* p = path; *p; ++p) {
        if ((p[0] == 'L' || p[0] == 'l') &&
            (p[1] == 'i' || p[1] == 'I') &&
            (p[2] == 'b' || p[2] == 'B')) {
            const char* after = p + 3;
            // "C:\lib" is the usual spelling: the component starts right after
            // the drive colon, which is just as much a boundary as a separator.
            bool atComponentStart = (p == path) || p[-1] == '\\' ||
                                    p[-1] == '/' || p[-1] == ':';
            if (!atComponentStart) continue;
            if (*after == '\\' || *after == '/') return after + 1;
            if (*after == 0) return after;      // "C:\lib" itself
        }
    }
    return nullptr;
}

static bool pylib_name_eq(const PyEntry& e, const char* s)
{
    for (u32 i = 0; i < e.nameLen; ++i) {
        char a = e.name[i];
        char b = s[i];
        if (!b) return false;
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return false;
    }
    return s[e.nameLen] == 0;
}

static bool pylib_find(const char* path, u8** out, u32* size)
{
    const char* tail = pylib_tail(path);
    if (!tail) return false;
    while (*tail == '\\' || *tail == '/') ++tail;
    if (!*tail) return false;
    if (!pylib_load()) return false;
    // Normalise separators: callers mix "/" and "\" and sometimes double them.
    char norm[192];
    usize n = 0;
    for (; *tail && n + 1 < sizeof(norm); ++tail) {
        char c = (*tail == '/') ? '\\' : *tail;
        if (c == '\\' && n && norm[n - 1] == '\\')
            continue;
        norm[n++] = c;
    }
    if (!n) return false;
    norm[n] = 0;
    for (u32 i = 0; i < g_pyEntryCount; ++i) {
        if (pylib_name_eq(g_pyEntries[i], norm)) {
            *out = (u8*)g_pyEntries[i].data;
            *size = g_pyEntries[i].size;
            return true;
        }
    }
    return false;
}

// Case-insensitive prefix test against a length-delimited entry name.
static bool pylib_entry_prefix(const PyEntry& e, const char* prefix, u32 plen)
{
    if (plen > e.nameLen) return false;
    for (u32 i = 0; i < plen; ++i) {
        char a = e.name[i];
        char b = prefix[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return false;
    }
    return true;
}

// Normalised archive-relative directory prefix ending in '\' (empty = root).
static void pylib_prefix_for(const char* tail, char* out, usize cap)
{
    // Ignore a leading separator so "C:\\lib\\\\encodings" and "C:\\lib\\encodings"
    // both resolve to the same archive prefix.
    while (*tail == '\\' || *tail == '/') ++tail;
    usize n = 0;
    while (tail[n] && n + 2 < cap) {
        out[n] = (tail[n] == '/') ? '\\' : tail[n];
        ++n;
    }
    out[n] = 0;

    // A trailing wildcard component ("*", "*.*", "*.py") selects children of a
    // directory, it is not part of the directory name: drop the whole last
    // component instead of leaving "*.*" glued to the prefix.
    usize compStart = 0;
    for (usize i = 0; i < n; ++i)
        if (out[i] == '\\') compStart = i + 1;
    for (usize i = compStart; i < n; ++i) {
        if (out[i] == '*' || out[i] == '?') { n = compStart; break; }
    }
    while (n && (out[n - 1] == '\\' || out[n - 1] == '/')) --n;
    out[n] = 0;
    if (n && n + 1 < cap) { out[n] = '\\'; out[n + 1] = 0; }
}

static bool pylib_is_dir(const char* path)
{
    const char* tail = pylib_tail(path);
    if (!tail) return false;
    if (!pylib_load()) return false;
    char prefix[192];
    pylib_prefix_for(tail, prefix, sizeof(prefix));
    u32 plen = (u32)strlen(prefix);
    if (!plen) return true;                     // archive root
    for (u32 i = 0; i < g_pyEntryCount; ++i)
        if (pylib_entry_prefix(g_pyEntries[i], prefix, plen))
            return true;
    return false;
}

// Enumerate one child of an archive directory.  `*cursor` is an entry index;
// sibling files repeat the same child name, so the caller de-duplicates.
static bool pylib_next_child(u32* cursor, const char* dirTail, char* name,
                             usize cap, u64* size, bool* isDir)
{
    if (!pylib_load()) return false;
    char prefix[192];
    pylib_prefix_for(dirTail, prefix, sizeof(prefix));
    u32 plen = (u32)strlen(prefix);
    for (u32 i = *cursor; i < g_pyEntryCount; ++i) {
        const PyEntry& e = g_pyEntries[i];
        if (!pylib_entry_prefix(e, prefix, plen)) continue;
        *cursor = i + 1;
        const char* rest = e.name + plen;
        u32 left = e.nameLen - plen;
        if (!left) continue;
        usize cl = 0;
        bool dir = false;
        for (u32 k = 0; k < left; ++k) {
            char c = rest[k];
            if (c == '\\' || c == '/') { dir = true; break; }
            if (cl + 1 < cap) name[cl++] = c;
        }
        name[cl] = 0;
        if (!cl) continue;
        if (size) *size = dir ? 0 : (u64)e.size;
        if (isDir) *isDir = dir;
        return true;
    }
    *cursor = g_pyEntryCount;
    return false;
}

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
    fs_trace("cf", path, (int)access);

    u8* libData = nullptr;
    u32 libSize = 0;
    if (pylib_find(path, &libData, &libSize)) {
        fs_trace("open", path, (int)libSize);
        if (access & (0x40000000u | 0x10000000u | 0x02u | 0x04u)) {
            seterr(5);
            return H_INVALID;
        }
        int slot = -1;
        for (int i = 0; i < MAX_FILES; ++i)
            if (!g_files[i].used) { slot = i; break; }
        if (slot < 0) { seterr(8); return H_INVALID; }
        u8* data = (u8*)mem_alloc(libSize ? libSize : 1);
        if (!data) { seterr(8); return H_INVALID; }
        if (libSize) memcpy(data, libData, libSize);
        FileObj* f = &g_files[slot];
        f->used = true;
        f->data = data;
        f->size = libSize;
        f->pos = 0;
        f->backend = PATH_BOOT;
        f->writable = false;
        f->dirty = false;
        f->isdir = false;
        const char* base = path_base(path);
        strncpy(f->name, base, sizeof(f->name) - 1);
        f->name[sizeof(f->name) - 1] = 0;
        return file_handle(slot);
    }

    PathInfo pi = resolve_path(path);
    bool writable = (access & (0x40000000u | 0x10000000u | 0x02u | 0x04u)) != 0;
    if (writable && !pi.writable) {
        seterr(5);                      // read-only volume
        return H_INVALID;
    }
    if (writable) {
        bool exists = RamFsExists(pi.name) && !RamFsIsDir(pi.name);
        if (disp == 1 && exists) { seterr(80); return H_INVALID; }
        if ((disp == 3 || disp == 5) && !exists) { seterr(2); return H_INVALID; }
        if (disp == 1 || disp == 2 || disp == 4 || disp == 5)
            RamFsWrite(pi.name, "", 0, false);   // create / truncate
    }

    int slot = -1;
    for (int i = 0; i < MAX_FILES; ++i)
        if (!g_files[i].used) { slot = i; break; }
    if (slot < 0) { seterr(8); return H_INVALID; }

    usize sz = 0;
    if (pi.backend == PATH_RAMFS)
        sz = RamFsFileSize(pi.name);
    else {
        sz = BootFsFileSize(pi.name);
        if (!sz) sz = NtfsFileSize(pi.name);
    }
    if (!writable && sz == 0) {
        // A directory has no contents to read but must still open: Rust's
        // std::fs opens one to enumerate or stat it, and refusing made every
        // sys.path entry invisible to importlib.
        u32 attrs = getattr_impl(path);
        if (attrs != 0xFFFFFFFF && (attrs & 0x10)) {
            FileObj* d = &g_files[slot];
            d->used = true;
            d->data = nullptr;
            d->size = 0;
            d->pos = 0;
            d->backend = PATH_BOOT;
            d->writable = false;
            d->dirty = false;
            d->isdir = true;
            strncpy(d->name, pi.name, sizeof(d->name) - 1);
            d->name[sizeof(d->name) - 1] = 0;
            fs_trace("dir", path, 0);
            return file_handle(slot);
        }
        seterr(2);
        return H_INVALID;
    }

    u8* data = (u8*)mem_alloc(sz ? sz : 1);
    if (!data) { seterr(8); return H_INVALID; }
    if (sz) {
        u32 got = pi.backend == PATH_RAMFS ? RamFsRead(pi.name, data, (u32)sz)
                : BootFsFileSize(pi.name) ? (u32)BootFsReadFile(pi.name, data, sz)
                : (u32)NtfsReadFile(pi.name, (char*)data, sz);
        if (got != sz) {
            mem_free(data);
            seterr(2);
            return H_INVALID;
        }
    }

    FileObj* f = &g_files[slot];
    f->used = true;
    f->data = data;
    f->size = sz;
    f->pos = (writable && (access & 0x04u)) ? sz : 0;  // FILE_APPEND_DATA
    f->backend = pi.backend;
    f->writable = writable;
    f->dirty = false;
    f->isdir = false;
    strncpy(f->name, pi.name, sizeof(f->name) - 1);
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
    // The sync object table uses a different handle tag; handle its objects
    // here because CloseHandle is shared by files and kernel objects.
    int si = sync_index(h);
    if (si >= 0 && g_sync[si]) {
        g_sync[si] = nullptr;
        return (void*)1;
    }
    int i = file_index(h);
    if (i >= 0 && g_files[i].used) {
        FileObj* f = &g_files[i];
        if (f->writable && f->dirty && f->data)
            RamFsWrite(f->name, f->data, f->size, false);
        mem_free(f->data);
        f->used = false;
        f->data = nullptr;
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

static int w_FlushFileBuffers(void* h)
{
    FileObj* f = file_at(h);
    if (!f) { seterr(6); return 0; }
    if (f->writable && f->dirty && f->data) {
        if (!RamFsWrite(f->name, f->data, f->size, false)) { seterr(5); return 0; }
        f->dirty = false;
    }
    return 1;
}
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
    *(u32*)(p + 0) = f->isdir ? 0x10u : 0x20u;   // attributes
    // BY_HANDLE_FILE_INFORMATION: volume serial @28, size high @32,
    // size low @36, links @40.
    *(u32*)(p + 32) = (u32)(f->size >> 32);
    *(u32*)(p + 36) = (u32)f->size;
    *(u32*)(p + 40) = 1;                // number of links
    return 1;
}

// Find* ----------------------------------------------------------------
struct FindObj {
    bool used;
    int count;
    int cursor;
    char pattern[128];
    char names[512][64];
    u64 sizes[512];
    bool dirs[512];
};
// A RustPath interpreter holds several enumerations open at once (importlib
// lists a directory while stat-ing entries inside it), so keep more than the
// two a C runtime ever needs.
static const int MAX_FINDS = 6;
static FindObj g_finds[MAX_FINDS];

static bool wildcard(const char* pat, const char* name)
{
    // Win32 quirk: "*.*" means "everything", not "names containing a dot".
    // CPython's scandir opens every directory with exactly this mask.
    if (pat[0] == '*' && pat[1] == '.' && pat[2] == '*' && pat[3] == 0)
        return true;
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

static void fill_find_a(void* data, const char* name, u64 size, bool isdir)
{
    if (!data) return;
    u8* p = (u8*)data;
    memset(p, 0, 320);
    *(u32*)(p + 0) = isdir ? 0x10 : 0x20;
    *(u32*)(p + 28) = (u32)(size >> 32);
    *(u32*)(p + 32) = (u32)size;
    strncpy((char*)(p + 44), name, 259);
}
static void fill_find_w(void* data, const char* name, u64 size, bool isdir)
{
    if (!data) return;
    u8* p = (u8*)data;
    memset(p, 0, 592);
    *(u32*)(p + 0) = isdir ? 0x10 : 0x20;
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
    if (slot < 0) { seterr(8); fs_trace("list", pattern, -1); return H_INVALID; }
    FindObj* f = &g_finds[slot];
    memset(f, 0, sizeof(*f));
    f->used = true;
    const char* pat = path_base(pattern ? pattern : "*");
    strncpy(f->pattern, pat[0] ? pat : "*", sizeof(f->pattern) - 1);

    // Standard-library archive: answer directory listings from the packed
    // entry names so importlib can discover packages under C:\lib.
    const char* libTail = pylib_tail(pattern);
    if (libTail && pylib_is_dir(pattern)) {
        char dirTail[160];
        pylib_prefix_for(libTail, dirTail, sizeof(dirTail));
        u32 cursor = 0;
        char cname[64];
        u64 csize = 0;
        bool cdir = false;
        while (f->count < 512 &&
               pylib_next_child(&cursor, dirTail, cname, sizeof(cname), &csize, &cdir)) {
            bool dup = false;
            for (int j = 0; j < f->count; ++j)
                if (w_stricmp(f->names[j], cname) == 0) { dup = true; break; }
            if (dup) continue;
            strncpy(f->names[f->count], cname, 63);
            f->names[f->count][63] = 0;
            f->sizes[f->count] = csize;
            f->dirs[f->count] = cdir;
            ++f->count;
        }
        f->cursor = 0;
        int aidx;
        if (!find_next_match(f, &aidx)) {
            f->used = false;
            seterr(2);
            fs_trace("list", pattern, 0);
            return H_INVALID;
        }
        fs_trace("list", pattern, f->count);
        return (void*)(usize)(0x3000 + slot);
    }

    PathInfo pi = resolve_path(pattern ? pattern : "*");
    if (pi.backend == PATH_RAMFS) {
        f->count = RamFsSnapshot(f->names, f->sizes, 512);
    } else {
        f->count = NtfsRootSnapshot(f->names, f->sizes, 512);
        for (int i = 0; i < BootFsCount() && f->count < 512; ++i) {
            bool found = false;
            for (int j = 0; j < f->count; ++j)
                if (w_stricmp(f->names[j], BootFsName(i)) == 0) { found = true; break; }
            if (found || !BootFsName(i)[0]) continue;
            strncpy(f->names[f->count], BootFsName(i), 63);
            f->names[f->count][63] = 0;
            f->sizes[f->count] = BootFsSize(i);
            ++f->count;
        }
    }
    f->cursor = 0;
    int idx;
    if (!find_next_match(f, &idx)) {
        f->used = false;
        seterr(2);
        fs_trace("list", pattern, 0);
        return H_INVALID;
    }
    fs_trace("list", pattern, f->count);
    return (void*)(usize)(0x3000 + slot);
}

static void* w_FindFirstFileA(const char* pattern, void* data)
{
    void* h = find_first(pattern);
    if (h == H_INVALID) return h;
    FindObj* f = find_at(h);
    int idx = f->cursor - 1;
    fill_find_a(data, f->names[idx], f->sizes[idx], f->dirs[idx]);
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
    fill_find_w(data, f->names[idx], f->sizes[idx], f->dirs[idx]);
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
    fill_find_a(data, f->names[idx], f->sizes[idx], f->dirs[idx]);
    return 1;
}
static int w_FindNextFileW(void* h, void* data)
{
    FindObj* f = find_at(h);
    if (!f) { seterr(6); return 0; }
    int idx;
    if (!find_next_match(f, &idx)) { seterr(18); return 0; }
    fill_find_w(data, f->names[idx], f->sizes[idx], f->dirs[idx]);
    return 1;
}
static int w_FindClose(void* h)
{
    FindObj* f = find_at(h);
    if (f) f->used = false;
    return 1;
}

// Attributes / directory / paths --------------------------------------
static u32 getattr_impl(const char* path)
{
    if (!path || !path[0]) { seterr(87); return 0xFFFFFFFF; }
    const char* base = path_base(path);
    if (!base[0] || w_stricmp(base, ".") == 0)
        return 0x10;                    // FILE_ATTRIBUTE_DIRECTORY
    u8* libData = nullptr;
    u32 libSize = 0;
    if (pylib_find(path, &libData, &libSize)) return 0x20;
    if (pylib_is_dir(path)) return 0x10;
    PathInfo pi = resolve_path(path);
    if (pi.backend == PATH_RAMFS) {
        if (!RamFsExists(pi.name)) { seterr(2); return 0xFFFFFFFF; }
        return RamFsIsDir(pi.name) ? 0x10 : 0x20;
    }
    if (BootFsFileSize(pi.name) || NtfsFileSize(pi.name))
        return 0x20;                    // FILE_ATTRIBUTE_ARCHIVE
    seterr(2);
    return 0xFFFFFFFF;
}

static u32 w_GetFileAttributesA(const char* path)
{
    u32 a = getattr_impl(path);
    if (g_fsTraceLeft > 0)
        fs_trace("attr", path, a == 0xFFFFFFFF ? -1 : (int)a);
    return a;
}
static u32 w_GetFileAttributesW(const u16* path)
{
    char a[260];
    w2a(path, a, sizeof(a));
    return w_GetFileAttributesA(a);
}
static int w_SetFileAttributesA(const char* path, u32 attr)
{
    (void)attr;
    PathInfo pi = resolve_path(path);
    if (pi.backend == PATH_RAMFS && RamFsExists(pi.name)) return 1;
    seterr(5);
    return 0;
}
static int w_SetFileAttributesW(const u16* path, u32 attr)
{
    char a[260]; w2a(path, a, sizeof(a));
    return w_SetFileAttributesA(a, attr);
}

static int w_DeleteFileA(const char* path)
{
    PathInfo pi = resolve_path(path);
    if (pi.backend == PATH_RAMFS && RamFsDelete(pi.name)) return 1;
    seterr(5);
    return 0;
}
static int w_DeleteFileW(const u16* path)
{
    char a[260]; w2a(path, a, sizeof(a));
    return w_DeleteFileA(a);
}
static int w_CopyFileA(const char* a, const char* b, int failIfExists)
{
    PathInfo src = resolve_path(a), dst = resolve_path(b);
    if (src.backend == PATH_RAMFS && dst.backend == PATH_RAMFS) {
        if (failIfExists && RamFsExists(dst.name)) { seterr(80); return 0; }
        return RamFsCopy(src.name, dst.name) ? 1 : 0;
    }
    seterr(5);
    return 0;
}
static int w_CopyFileW(const u16* a, const u16* b, int failIfExists)
{
    char x[260], y[260];
    w2a(a, x, sizeof(x)); w2a(b, y, sizeof(y));
    return w_CopyFileA(x, y, failIfExists);
}
static int w_MoveFileA(const char* a, const char* b)
{
    PathInfo src = resolve_path(a), dst = resolve_path(b);
    if (src.backend == PATH_RAMFS && dst.backend == PATH_RAMFS)
        return RamFsRename(src.name, dst.name) ? 1 : 0;
    seterr(5);
    return 0;
}
static int w_MoveFileW(const u16* a, const u16* b)
{
    char x[260], y[260];
    w2a(a, x, sizeof(x)); w2a(b, y, sizeof(y));
    return w_MoveFileA(x, y);
}
static int w_MoveFileExA(const char* a, const char* b, u32 flags)
{
    (void)flags;
    return w_MoveFileA(a, b);
}
static int w_MoveFileExW(const u16* a, const u16* b, u32 flags)
{
    (void)flags;
    return w_MoveFileW(a, b);
}
static int w_CreateDirectoryA(const char* path, void* sa)
{
    (void)sa;
    PathInfo pi = resolve_path(path);
    if (pi.backend == PATH_RAMFS && RamFsCreateDir(pi.name)) return 1;
    seterr(5);
    return 0;
}
static int w_CreateDirectoryW(const u16* path, void* sa)
{
    char a[260]; w2a(path, a, sizeof(a));
    return w_CreateDirectoryA(a, sa);
}
static int w_RemoveDirectoryA(const char* path)
{
    PathInfo pi = resolve_path(path);
    if (pi.backend == PATH_RAMFS && RamFsIsDir(pi.name) && RamFsDelete(pi.name))
        return 1;
    seterr(5);
    return 0;
}
static int w_RemoveDirectoryW(const u16* path)
{
    char a[260]; w2a(path, a, sizeof(a));
    return w_RemoveDirectoryA(a);
}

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
