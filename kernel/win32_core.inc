// ---------------------------------------------------------------------------
// Loader hooks, per-run state and small helpers
// ---------------------------------------------------------------------------
static void (*g_writeN)(const char*, usize) = nullptr;
static void (*g_exitFn)(int) = nullptr;
static void* g_imageBase = nullptr;
static char  g_exeName[64] = "PROGRAM.EXE";
// LastErrorValue is per thread; this mirror is only used as a fallback when
// the TEB is not available (early boot, before SchedulerInit).
static u32   g_lastError = 0;
static Task* g_mainTask = nullptr;

// Mutable Win32 state shared across the inc chunks.  Setters previously
// discarded their argument and getters returned constants; these globals make
// the set/get pairs a real, observable round-trip for guest programs.
static u32   g_consoleOutputCP = 437;    // SetConsoleOutputCP / GetConsoleOutputCP
static u32   g_consoleCP = 437;          // SetConsoleCP / GetConsoleCP
static char  g_cwd[260] = "C:\\";        // Set/GetCurrentDirectory[A/W]
static u32   g_threadLocale = 0x0409;    // Set/GetThreadLocale
static u32   g_threadUILang = 0x0409;    // Set/GetThreadUILanguage
static u32   g_errorMode = 0;            // SetErrorMode / GetErrorMode
static u32   g_threadErrorMode = 0;      // Set/GetThreadErrorMode
static int   g_threadPriority = 0;       // Set/GetThreadPriority
static u32   g_priorityClass = 0x20;     // Set/GetPriorityClass (NORMAL_PRIORITY_CLASS)
static void* g_unhandledFilter = nullptr;// SetUnhandledExceptionFilter
static void* g_invalidParamHandler = nullptr;
static char  g_computerName[64] = "NOVAOS";// Set/GetComputerName[A/W]
static u32   g_textColor = 0;              // Set/GetTextColor (GDI DC state)
static u32   g_bkMode = 0;                 // SetBkMode / GetBkMode
static u32   g_bkColor = 0xFFFFFF;         // SetBkColor / GetBkColor
static u32   g_execState = 0;              // SetThreadExecutionState
static u64   g_affinityMask = 1;           // SetProcessAffinityMask

static void seterr(u32 e) { g_lastError = e; TebSetLastError(e); }

// Defined in win32_fs.inc (filesystem tracing).
static void fs_trace(const char* what, const char* path, int result);
static void outn(const char* s, usize n) { if (g_writeN && s && n) g_writeN(s, n); }
static void outs(const char* s) { if (s) outn(s, strlen(s)); }

static int outv(const char* fmt, va_list ap)
{
    char buf[2048];
    usize n = format_va(buf, sizeof(buf), fmt, ap);
    outn(buf, n < sizeof(buf) ? n : sizeof(buf) - 1);
    return (int)n;
}

static int outf(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = outv(fmt, ap);
    va_end(ap);
    return n;
}

// ---------------------------------------------------------------------------
// Wide/ASCII helpers
// ---------------------------------------------------------------------------
static void w2a(const u16* w, char* a, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    if (!w) { a[0] = 0; return; }
    for (; w[i] && i + 1 < cap; ++i)
        a[i] = (w[i] < 0x80) ? (char)w[i] : '?';
    a[i] = 0;
}

static int wlen(const u16* w)
{
    int n = 0;
    if (w) while (w[n]) ++n;
    return n;
}

static void a2w(const char* a, u16* w, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    if (!a) { w[0] = 0; return; }
    for (; a[i] && i + 1 < cap; ++i)
        w[i] = (u16)(u8)a[i];
    w[i] = 0;
}

static void wcopy(u16* dst, const u16* src, int cap)
{
    int i = 0;
    if (cap <= 0) return;
    if (!src) { dst[0] = 0; return; }
    for (; src[i] && i + 1 < cap; ++i)
        dst[i] = src[i];
    dst[i] = 0;
}

// ---------------------------------------------------------------------------
// Handles
// ---------------------------------------------------------------------------
static void* const H_IN   = (void*)(usize)0x10;
static void* const H_OUT  = (void*)(usize)0x11;
static void* const H_ERR  = (void*)(usize)0x12;
static void* const H_NUL  = (void*)(usize)0x30;
static void* const H_INVALID = (void*)(usize)-1;

static void* g_stdIn  = H_IN;
static void* g_stdOut = H_OUT;
static void* g_stdErr = H_ERR;

static bool is_console(void* h)
{
    return h == g_stdIn || h == g_stdOut || h == g_stdErr ||
           h == H_IN || h == H_OUT || h == H_ERR || h == H_NUL;
}

static const char* path_base(const char* p);

enum PathBackend { PATH_BOOT = 0, PATH_NTFS = 1, PATH_RAMFS = 2 };

struct PathInfo {
    char name[64];
    u32  backend;
    bool writable;
};

// Strip DOS/Win32 prefixes and map the drive to a NovaOS file system.  C: is
// read-only (boot ESP + NTFS), N: is the writable RAM drive.
static PathInfo resolve_path(const char* path)
{
    PathInfo out;
    out.name[0] = 0;
    out.backend = PATH_BOOT;
    out.writable = false;
    if (!path) return out;
    const char* p = path;
    if (strncmp(p, "\\\\?\\", 4) == 0 || strncmp(p, "\\??\\", 4) == 0)
        p += 4;
    else if (strncmp(p, "\\DosDevices\\", 12) == 0)
        p += 12;
    if (p[0] && p[1] == ':') {
        char drive = (p[0] >= 'a' && p[0] <= 'z') ? p[0] - 32 : p[0];
        if (drive == 'N') out.backend = PATH_RAMFS;
        else if (drive == 'C') out.backend = PATH_BOOT;
        p += 2;
        while (*p == '\\' || *p == '/') ++p;
    }
    const char* base = path_base(p);
    usize i = 0;
    for (; base[i] && i + 1 < sizeof(out.name); ++i)
        out.name[i] = base[i];
    out.name[i] = 0;
    out.writable = out.backend == PATH_RAMFS;
    return out;
}

struct FileObj {
    bool used;
    u8*  data;
    usize size;
    usize pos;
    char name[64];
    u32  backend;
    bool writable;
    bool dirty;
    bool isdir;             // opened with FILE_FLAG_BACKUP_SEMANTICS
};

static const int MAX_FILES = 16;
static FileObj g_files[MAX_FILES];

static int file_index(void* h)
{
    u64 v = (u64)(usize)h;
    if (v >= 0x1000 && v < 0x1000 + (u64)MAX_FILES)
        return (int)(v - 0x1000);
    return -1;
}

static FileObj* file_at(void* h)
{
    int i = file_index(h);
    if (i >= 0 && g_files[i].used)
        return &g_files[i];
    return nullptr;
}

static void* file_handle(int i)
{
    return (void*)(usize)(0x1000 + i);
}

// Basename of a Windows path, used against the read-only NTFS root.
static const char* path_base(const char* p)
{
    const char* base = p;
    if (!p) return "";
    for (const char* q = p; *q; ++q)
        if (*q == '\\' || *q == '/' || *q == ':')
            base = q + 1;
    return base;
}

// Forward declarations for functions defined in later chunks.
static void* w_CreateFileA(const char*, u32, u32, void*, u32, u32, void*);
static int   w_ReadFile(void*, void*, u32, u32*, void*);
static int   w_WriteFile(void*, const void*, u32, u32*, void*);
static void* mem_realloc(void* p, usize size);
static void CrtSetCommandLine(int argc, char** argv);
static void CrtSetEnvironment(char** env);
static void* w_CloseHandle(void*);
static int   w_SetFilePointerEx(void*, i64, i64*, u32);
static int   w_GetFileSizeEx(void*, i64*);

// ---------------------------------------------------------------------------
// Console / standard handles
// ---------------------------------------------------------------------------
static void* w_GetStdHandle(u32 std)
{
    if (std == (u32)-10) return g_stdIn;
    if (std == (u32)-11) return g_stdOut;
    if (std == (u32)-12) return g_stdErr;
    return nullptr;
}

static int w_SetStdHandle(u32 std, void* h)
{
    if (std == (u32)-10) g_stdIn = h;
    else if (std == (u32)-11) g_stdOut = h;
    else if (std == (u32)-12) g_stdErr = h;
    else return 0;
    return 1;
}

static int w_WriteConsoleA(void* h, const void* buf, u32 chars, u32* written, void* r)
{
    (void)h; (void)r;
    if (buf && chars) outn((const char*)buf, chars);
    if (written) *written = chars;
    return 1;
}

static int w_WriteConsoleW(void* h, const u16* buf, u32 chars, u32* written, void* r)
{
    (void)h; (void)r;
    if (buf && chars) {
        char tmp[256];
        usize n = 0;
        for (u32 i = 0; i < chars; ++i) {
            u16 c = buf[i];
            if (c == '\r') continue;
            tmp[n++] = (c < 0x80) ? (char)c : '?';
            if (n == sizeof(tmp)) { outn(tmp, n); n = 0; }
        }
        if (n) outn(tmp, n);
    }
    if (written) *written = chars;
    return 1;
}

static int w_WriteFile(void* h, const void* buf, u32 bytes, u32* written, void* ov)
{
    (void)ov;
    if (h == g_stdOut || h == g_stdErr || h == H_OUT || h == H_ERR) {
        if (buf && bytes) outn((const char*)buf, bytes);
        if (written) *written = bytes;
        return 1;
    }
    if (h == H_NUL) {
        if (written) *written = bytes;
        return 1;
    }
    FileObj* f = file_at(h);
    if (f && f->writable) {
        usize need = f->pos + bytes;
        if (need > f->size) {
            u8* grown = (u8*)mem_realloc(f->data, need);
            if (!grown) { seterr(8); if (written) *written = 0; return 0; }
            f->data = grown;
            f->size = need;
        }
        if (buf && bytes) memcpy(f->data + f->pos, buf, bytes);
        f->pos += bytes;
        f->dirty = true;
        if (written) *written = bytes;
        return 1;
    }
    if (written) *written = 0;
    seterr(6);                          // ERROR_INVALID_HANDLE
    return 0;
}

static int w_ReadFile(void* h, void* buf, u32 bytes, u32* read, void* ov)
{
    (void)ov;
    if (read) *read = 0;
    if (is_console(h))
        return 1;                       // EOF: no console input yet
    FileObj* f = file_at(h);
    if (!f) { seterr(6); return 0; }
    usize left = f->size - f->pos;
    usize n = bytes < left ? bytes : left;
    if (n && buf) memcpy(buf, f->data + f->pos, n);
    f->pos += n;
    if (read) *read = (u32)n;
    fs_trace("read", f->name, (int)n);
    return 1;
}

static int w_ReadConsoleA(void* h, void* buf, u32 chars, u32* read, void* r)
{
    (void)h; (void)buf; (void)chars; (void)r;
    if (read) *read = 0;
    return 1;
}

static int w_ReadConsoleW(void* h, u16* buf, u32 chars, u32* read, void* r)
{
    (void)h; (void)buf; (void)chars; (void)r;
    if (read) *read = 0;
    return 1;
}

static u32 w_GetFileType(void* h)
{
    if (is_console(h)) return 2;        // FILE_TYPE_CHAR
    if (file_at(h)) return 1;           // FILE_TYPE_DISK
    seterr(6);                          // never leave last-error at 0: Rust
    return 0;                           // turns that into OSError(0)
}

static int w_GetConsoleMode(void* h, u32* mode)
{
    (void)h;
    if (mode) *mode = 0;
    return 0;                           // let the CRT fall back to WriteFile
}

static int w_SetConsoleMode(void* h, u32 mode) { (void)h; (void)mode; return 1; }
// NOTE: w_GetConsoleMode deliberately reports 0 so the CRT falls back to
// WriteFile; changing that would break console output.  The code-page pair,
// however, is a real observable round-trip.
static u32 w_GetConsoleOutputCP() { return g_consoleOutputCP; }
static int w_SetConsoleOutputCP(u32 cp) { g_consoleOutputCP = cp; return 1; }
static u32 w_GetConsoleCP() { return g_consoleCP; }
static int w_SetConsoleCP(u32 cp) { g_consoleCP = cp; return 1; }

static int w_GetConsoleScreenBufferInfo(void* h, void* info)
{
    (void)h;
    if (!info) return 0;
    u8* p = (u8*)info;
    memset(p, 0, 22);
    u16 w = (u16)GpuWidth(), hh = (u16)GpuHeight();
    *(u16*)(p + 0) = w;                 // dwSize.X
    *(u16*)(p + 2) = hh;
    *(u16*)(p + 4) = 0;                 // cursor
    *(u16*)(p + 6) = 0;
    *(u16*)(p + 8) = 0x07;              // attributes
    *(u16*)(p + 10) = 0;                // srWindow left
    *(u16*)(p + 12) = 0;
    *(u16*)(p + 14) = (u16)(w ? w - 1 : 0);
    *(u16*)(p + 16) = (u16)(hh ? hh - 1 : 0);
    *(u16*)(p + 18) = w;
    *(u16*)(p + 20) = hh;
    return 1;
}

static int w_SetConsoleTextAttribute(void* h, u16 attr) { (void)h; (void)attr; return 1; }
static int w_SetConsoleCursorPosition(void* h, void* pos) { (void)h; (void)pos; return 1; }
static int w_SetConsoleTitleA(const char* t) { (void)t; return 1; }
static int w_SetConsoleTitleW(const u16* t) { (void)t; return 1; }
static void* w_GetConsoleWindow() { return (void*)(usize)0x8100; }
static int w_AllocConsole() { return 1; }
static int w_FreeConsole() { return 1; }
static int w_GetNumberOfConsoleInputEvents(void* h, u32* n) { (void)h; if (n) *n = 0; return 1; }
static int w_PeekConsoleInputA(void* h, void* buf, u32 len, u32* read)
{
    (void)h; (void)buf; (void)len;
    if (read) *read = 0;
    return 1;
}
static int w_PeekConsoleInputW(void* h, void* buf, u32 len, u32* read)
{
    (void)h; (void)buf; (void)len;
    if (read) *read = 0;
    return 1;
}
static int w_FlushConsoleInputBuffer(void* h) { (void)h; return 1; }

// ---------------------------------------------------------------------------
// printf / stdio over the console and read-only files
// ---------------------------------------------------------------------------
static int w_vprintf(const char* fmt, va_list ap) { return outv(fmt, ap); }

static int w_printf(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = outv(fmt, ap);
    va_end(ap);
    return n;
}

static int w_vfprintf(void* stream, const char* fmt, va_list ap)
{
    (void)stream;
    return outv(fmt, ap);
}

static int w_fprintf(void* stream, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = outv(fmt, ap);
    va_end(ap);
    return n;
}

static int w_vsprintf(char* dst, const char* fmt, va_list ap)
{
    if (!dst) return 0;
    return (int)format_va(dst, 4096, fmt, ap);
}

static int w_sprintf(char* dst, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = w_vsprintf(dst, fmt, ap);
    va_end(ap);
    return n;
}

static int w_vsnprintf(char* dst, usize cap, const char* fmt, va_list ap)
{
    if (!dst) return 0;
    return (int)format_va(dst, cap, fmt, ap);
}

static int w_snprintf(char* dst, usize cap, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = (int)format_va(dst, cap, fmt, ap);
    va_end(ap);
    return n;
}

static int w_puts(const char* s)
{
    outs(s ? s : "(null)");
    outn("\n", 1);
    return 0;
}

static int w_fputs(const char* s, void* stream)
{
    (void)stream;
    outs(s ? s : "");
    return 0;
}

static int w_fputc(int c, void* stream)
{
    (void)stream;
    char ch = (char)c;
    outn(&ch, 1);
    return (u8)c;
}

static int w_putchar(int c) { return w_fputc(c, g_stdOut); }

static usize w_fwrite(const void* p, usize size, usize count, void* stream)
{
    (void)stream;
    usize n = size * count;
    outn((const char*)p, n);
    return count;
}

static int w_fflush(void* stream) { (void)stream; return 0; }

// FILE* is just our file handle.  Only read modes are supported.
static void* w_fopen(const char* path, const char* mode)
{
    if (!path || !mode) { seterr(22); return nullptr; }
    if (mode[0] == 'w' || mode[0] == 'a' || (mode[0] == 'r' && mode[1] == '+')) {
        seterr(5);                      // read-only file system
        return nullptr;
    }
    void* h = w_CreateFileA(path, 0x80000000u, 1, nullptr, 3, 0, nullptr);
    if (h == H_INVALID) return nullptr;
    return h;
}

static int w_fclose(void* fp)
{
    if (!fp) return -1;
    w_CloseHandle(fp);
    return 0;
}

static usize w_fread(void* p, usize size, usize count, void* fp)
{
    u32 got = 0;
    usize want = size * count;
    if (!fp || !want) return 0;
    if (!w_ReadFile(fp, p, (u32)want, &got, nullptr)) return 0;
    return got / (size ? size : 1);
}

static char* w_fgets(char* s, int n, void* fp)
{
    if (!s || n <= 0 || !fp) return nullptr;
    int i = 0;
    while (i + 1 < n) {
        u8 c;
        u32 got = 0;
        if (!w_ReadFile(fp, &c, 1, &got, nullptr) || got != 1)
            break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (!i) return nullptr;
    s[i] = 0;
    return s;
}

static int w_fgetc(void* fp)
{
    u8 c;
    u32 got = 0;
    if (!fp || !w_ReadFile(fp, &c, 1, &got, nullptr) || got != 1)
        return -1;
    return c;
}

static int w_fseek(void* fp, i64 off, int origin)
{
    i64 np = 0;
    return w_SetFilePointerEx(fp, off, &np, (u32)origin);
}

static i64 w_ftell(void* fp)
{
    FileObj* f = file_at(fp);
    return f ? (i64)f->pos : -1;
}

static void w_rewind(void* fp)
{
    i64 np = 0;
    w_SetFilePointerEx(fp, 0, &np, 0);
}

static int w_feof(void* fp)
{
    FileObj* f = file_at(fp);
    return (!f || f->pos >= f->size) ? 1 : 0;
}

static int w_ferror(void* fp) { (void)fp; return 0; }

static void w_perror(const char* msg)
{
    if (msg) { outs(msg); outs(": "); }
    outs("error\n");
}
