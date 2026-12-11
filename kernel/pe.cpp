#include "pe.h"
#include "fs.h"
#include "bootfs.h"
#include "heap.h"
#include "shell.h"
#include "gpu.h"
#include "audio.h"
#include "idt.h"
#include "serial.h"
#include "format.h"
#include "tasking.h"
#include "win32.h"
#include "wm.h"
#include "ramfs.h"
#include "dll.h"
#include "teb.h"

// Minimal PE32+ loader.  It maps sections into a heap block, applies base
// relocations, resolves imports against the native API plus the Win32 shim,
// initialises the image TLS directory, and calls the entry point.  It is not
// a full Windows subsystem: no exception unwinding and no window manager.

static u64 g_jmp[10];
static int g_exitCode = 0;
static u64 w_ordinalStub() { return 0; }

// Fault containment.  While a program runs, g_peRunning is set and g_peTask
// remembers the task that launched it.  A CPU exception then unwinds back to
// the launcher instead of halting the whole machine.
static volatile int g_peRunning = 0;
static Task* g_peTask = nullptr;
static char g_faultInfo[160];

// Programs call nova_print in small pieces ("ticks: ", the number, "\n").
// The shell works line-at-a-time, so buffer until a newline arrives.
static char g_outLine[512];
static usize g_outLen = 0;

// Python output can be captured for the GUI editor's output panel.
static char g_pyOutput[8192];
static u32  g_pyOutLen = 0;
static bool g_pyCapture = false;

static void api_flush_line()
{
    g_outLine[g_outLen] = 0;
    if (g_pyCapture) {
        usize n = strlen(g_outLine);
        if (g_pyOutLen + n + 2 < sizeof(g_pyOutput)) {
            memcpy(g_pyOutput + g_pyOutLen, g_outLine, n);
            g_pyOutLen += (u32)n;
            g_pyOutput[g_pyOutLen++] = '\n';
            g_pyOutput[g_pyOutLen] = 0;
        }
    } else {
        ShellPrint("%s\n", g_outLine);
    }
    g_outLen = 0;
}

static void api_write_n(const char* s, usize n)
{
    for (usize i = 0; i < n; ++i) {
        char c = s[i];
        if (c == '\r')
            continue;
        if (c == '\n') {
            api_flush_line();
            continue;
        }
        if (g_outLen + 1 >= sizeof(g_outLine))
            api_flush_line();
        g_outLine[g_outLen++] = c;
    }
}

static void api_write(const char* s)
{
    if (s)
        api_write_n(s, strlen(s));
}

static u16 r16(const u8* p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 r32(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}
static u64 r64(const u8* p) { return (u64)r32(p) | ((u64)r32(p + 4) << 32); }

// ---------------------------------------------------------------------------
// NovaOS API exposed to PE programs
// ---------------------------------------------------------------------------
static void api_print(const char* s) { api_write(s); }
static void api_print_int(long long v)
{
    char buf[32];
    format(buf, sizeof(buf), "%lld", v);
    api_write(buf);
}
static unsigned api_ticks() { return (unsigned)TimerTicks(); }
static void* api_alloc(unsigned long long n) { return kmalloc((usize)n, 16); }
static unsigned api_width() { return (unsigned)GpuWidth(); }
static unsigned api_height() { return (unsigned)GpuHeight(); }
static void api_beep(unsigned hz) { AudioBeep(hz ? (u32)hz : 440u, 200); }
// Run the RustPython PE on a script kept in the RAM drive and collect its
// console output.  A GUI app calls this from its Run button.
static void api_python_run(const char* script)
{
    if (!script) return;
    u32 len = (u32)strlen(script);
    if (!RamFsWrite("__PYRUN__.PY", script, len, false)) return;
    g_pyOutput[0] = 0;
    g_pyOutLen = 0;
    g_outLen = 0;
    PeSetArg("N:\\__PYRUN__.PY");
    g_pyCapture = true;
    PeRunFile("PYTHON.EXE");
    g_pyCapture = false;
    PeSetArg("");
}
static u32 api_python_output(char* buf, u32 cap)
{
    u32 n = g_pyOutLen < cap ? g_pyOutLen : cap ? cap - 1 : 0;
    if (buf && cap) {
        memcpy(buf, g_pyOutput, n);
        buf[n] = 0;
    }
    return g_pyOutLen;
}

static void api_exit(int code)
{
    if (g_outLen)
        api_flush_line();
    g_exitCode = code;
    pe_longjmp(g_jmp, 1);
}

// ---------------------------------------------------------------------------
// Application SDK: windows and drawing primitives.
// Programs draw into their own surface; the shell composites it each frame.
// ---------------------------------------------------------------------------
static int api_win_create(const char* title, int x, int y, int w, int h)
{
    char buf[64];
    if (!title) buf[0] = 0;
    else {
        usize n = 0;
        while (n < sizeof(buf) - 1 && title[n]) { buf[n] = title[n]; ++n; }
        buf[n] = 0;
    }
    return WmAppCreate(buf, x, y, w, h);
}

static void api_win_close(int id) { WmAppClose(id); }
static void api_win_present(int id) { WmAppDirty(id); }

static u32* api_surface(int id, int* w, int* h)
{
    return WmAppSurface(id, w, h);
}

static void api_fill(int id, int x, int y, int w, int h, u32 color)
{
    int sw = 0, sh = 0;
    u32* surface = api_surface(id, &sw, &sh);
    if (!surface) return;
    GpuPushTarget(surface, sw, sh);
    GpuFillRect(x, y, w, h, color);
    GpuPopTarget();
}

static void api_rect(int id, int x, int y, int w, int h, u32 color, int thickness)
{
    int sw = 0, sh = 0;
    u32* surface = api_surface(id, &sw, &sh);
    if (!surface) return;
    GpuPushTarget(surface, sw, sh);
    GpuDrawRect(x, y, w, h, color, thickness);
    GpuPopTarget();
}

static void api_roundrect(int id, int x, int y, int w, int h, int radius, u32 color)
{
    int sw = 0, sh = 0;
    u32* surface = api_surface(id, &sw, &sh);
    if (!surface) return;
    GpuPushTarget(surface, sw, sh);
    GpuFillRoundRect(x, y, w, h, radius, color);
    GpuPopTarget();
}

static void api_line(int id, int x0, int y0, int x1, int y1, u32 color)
{
    int sw = 0, sh = 0;
    u32* surface = api_surface(id, &sw, &sh);
    if (!surface) return;
    GpuPushTarget(surface, sw, sh);
    GpuDrawLineWidth(x0, y0, x1, y1, color, 2);
    GpuPopTarget();
}

static void api_text(int id, const char* s, int x, int y, u32 color, int scale)
{
    int sw = 0, sh = 0;
    u32* surface = api_surface(id, &sw, &sh);
    if (!surface || !s) return;
    char buf[256];
    usize n = 0;
    while (n < sizeof(buf) - 1 && s[n]) { buf[n] = s[n]; ++n; }
    buf[n] = 0;
    GpuPushTarget(surface, sw, sh);
    GpuDrawText(buf, x, y, color, scale > 0 ? scale : 1);
    GpuPopTarget();
}

// Blit an RGBA8888 buffer into a window surface at (x,y).  Pixels outside the
// surface are clipped by GpuPixel.  Used by the Paint app for its canvas.
static void api_blit(int id, const u32* src, int x, int y, int w, int h)
{
    int sw = 0, sh = 0;
    u32* surface = api_surface(id, &sw, &sh);
    if (!surface || !src) return;
    GpuPushTarget(surface, sw, sh);
    for (int yy = 0; yy < h; ++yy) {
        if (y + yy < 0 || y + yy >= sh) continue;
        const u32* row = src + (usize)yy * (usize)w;
        for (int xx = 0; xx < w; ++xx) {
            if (x + xx < 0 || x + xx >= sw) continue;
            GpuPixel(x + xx, y + yy, row[xx]);
        }
    }
    GpuPopTarget();
}

static unsigned api_win_width(int id)
{
    int w = 0, h = 0;
    api_surface(id, &w, &h);
    return (unsigned)w;
}

static unsigned api_win_height(int id)
{
    int w = 0, h = 0;
    api_surface(id, &w, &h);
    return (unsigned)h;
}

// Interactive app callbacks.  The Rust program passes function pointers into
// its own (resident) PE image; the WM stores them and the shell dispatches
// input on later frames.
static bool api_app_callbacks(int id, AppDrawFn draw, AppKeyFn key, AppMouseFn mouse)
{
    return WmAppSetCallbacks(id, draw, key, mouse);
}

// Check whether a named app window already exists, and focus it if so.
// Returns its window id, or -1.  Lets launchers avoid duplicate windows.
static int api_app_find(const char* title)
{
    if (!title) return -1;
    char buf[64];
    usize n = 0;
    while (n < sizeof(buf) - 1 && title[n]) { buf[n] = title[n]; ++n; }
    buf[n] = 0;
    int id = WmAppFindByTitle(buf);
    if (id >= 0) WmFocus(id);
    return id;
}

// --- Writable RAM file system --------------------------------------------
static bool api_fs_create(const char* name) { return RamFsCreate(name, false); }
static bool api_fs_mkdir(const char* name) { return RamFsCreateDir(name); }
static bool api_fs_delete(const char* name) { return RamFsDelete(name); }
static bool api_fs_rename(const char* from, const char* to) { return RamFsRename(from, to); }
static bool api_fs_write(const char* name, const void* data, unsigned n, bool append)
{
    return RamFsWrite(name, data, n, append);
}
static unsigned api_fs_read(const char* name, void* out, unsigned cap)
{
    return RamFsRead(name, out, cap);
}
static unsigned api_fs_size(const char* name) { return RamFsFileSize(name); }
static bool api_fs_exists(const char* name) { return RamFsExists(name); }
static unsigned api_fs_count() { return (unsigned)RamFsCount(); }
static bool api_fs_name(unsigned index, char* out, unsigned cap)
{
    if (!out || !cap || index >= (unsigned)RamFsCount()) return false;
    const char* n = RamFsName((int)index);
    unsigned i = 0;
    for (; i + 1 < cap && n[i]; ++i) out[i] = n[i];
    out[i] = 0;
    return true;
}

// Launch argument: the shell sets this before running a PE so the file
// manager can open a document in the matching app.
static char g_launchArg[64] = "";
static void api_set_arg(const char* s)
{
    g_launchArg[0] = 0;
    if (!s) return;
    unsigned i = 0;
    for (; i + 1 < sizeof(g_launchArg) && s[i]; ++i) g_launchArg[i] = s[i];
    g_launchArg[i] = 0;
}
static void api_get_arg(char* out, unsigned cap)
{
    if (!out || !cap) return;
    unsigned i = 0;
    for (; i + 1 < cap && g_launchArg[i]; ++i) out[i] = g_launchArg[i];
    out[i] = 0;
}

void PeSetArg(const char* s) { api_set_arg(s); }
const char* PeGetArg() { return g_launchArg; }

static void* g_imageBase = nullptr;

struct DllProcessScope {
    DllProcessScope() { DllProcessBegin(); }
    ~DllProcessScope() { DllProcessEnd(); }
};

static char g_exeName[64] = "PROGRAM.EXE";

bool PeHandleFault(InterruptRegs* regs)
{
    if (!regs || !g_peRunning)
        return false;
    g_peRunning = 0;

    u32 vec = (u32)regs->vector;
    if (vec == 14)
        format(g_faultInfo, sizeof(g_faultInfo),
               "page fault rip=%p cr2=%p", (void*)(usize)regs->rip,
               (void*)(usize)read_cr2());
    else
        format(g_faultInfo, sizeof(g_faultInfo),
               "exception %u rip=%p err=%p", vec, (void*)(usize)regs->rip,
               (void*)(usize)regs->error);

    serial_printf("FAULT: '%s' %s\n", g_exeName, g_faultInfo);
    g_exitCode = -(int)(0x100 + (vec & 0xFF));

    // A fault on a worker thread: retire that task.  Re-scheduling it would
    // just re-execute the faulting instruction and fault again forever.
    Task* cur = CurrentTask();
    if (cur && cur != g_peTask)
        cur->alive = false;

    // Exception gates clear IF; pe_longjmp only restores GP registers.
    cpu_sti();
    pe_longjmp(g_jmp, 2);
    return true;   // not reached
}

// ---------------------------------------------------------------------------
// Native NovaOS API plus the Win32 compatibility layer in win32.cpp.
// ---------------------------------------------------------------------------
struct ApiEntry {
    const char* name;
    void (*fn)();
};

static const ApiEntry kApi[] = {
    { "nova_print",     reinterpret_cast<void (*)()>(api_print) },
    { "nova_print_int", reinterpret_cast<void (*)()>(api_print_int) },
    { "nova_ticks",     reinterpret_cast<void (*)()>(api_ticks) },
    { "nova_alloc",     reinterpret_cast<void (*)()>(api_alloc) },
    { "nova_width",     reinterpret_cast<void (*)()>(api_width) },
    { "nova_height",    reinterpret_cast<void (*)()>(api_height) },
    { "nova_beep",      reinterpret_cast<void (*)()>(api_beep) },
    { "nova_python_run", reinterpret_cast<void (*)()>(api_python_run) },
    { "nova_python_output", reinterpret_cast<void (*)()>(api_python_output) },
    { "nova_exit",      reinterpret_cast<void (*)()>(api_exit) },
    { "nova_color",     reinterpret_cast<void (*)()>(GpuColor) },
    { "nova_window_create",   reinterpret_cast<void (*)()>(api_win_create) },
    { "nova_window_close",    reinterpret_cast<void (*)()>(api_win_close) },
    { "nova_window_present",  reinterpret_cast<void (*)()>(api_win_present) },
    { "nova_window_width",    reinterpret_cast<void (*)()>(api_win_width) },
    { "nova_window_height",   reinterpret_cast<void (*)()>(api_win_height) },
    { "nova_window_fill",     reinterpret_cast<void (*)()>(api_fill) },
    { "nova_window_rect",     reinterpret_cast<void (*)()>(api_rect) },
    { "nova_window_roundrect",reinterpret_cast<void (*)()>(api_roundrect) },
    { "nova_window_line",     reinterpret_cast<void (*)()>(api_line) },
    { "nova_window_text",     reinterpret_cast<void (*)()>(api_text) },
    { "nova_window_blit",     reinterpret_cast<void (*)()>(api_blit) },
    { "nova_app_callbacks",   reinterpret_cast<void (*)()>(api_app_callbacks) },
    { "nova_app_find",        reinterpret_cast<void (*)()>(api_app_find) },
    { "nova_fs_create",       reinterpret_cast<void (*)()>(api_fs_create) },
    { "nova_fs_mkdir",        reinterpret_cast<void (*)()>(api_fs_mkdir) },
    { "nova_fs_delete",       reinterpret_cast<void (*)()>(api_fs_delete) },
    { "nova_fs_rename",       reinterpret_cast<void (*)()>(api_fs_rename) },
    { "nova_fs_write",        reinterpret_cast<void (*)()>(api_fs_write) },
    { "nova_fs_read",         reinterpret_cast<void (*)()>(api_fs_read) },
    { "nova_fs_size",         reinterpret_cast<void (*)()>(api_fs_size) },
    { "nova_fs_exists",       reinterpret_cast<void (*)()>(api_fs_exists) },
    { "nova_fs_count",        reinterpret_cast<void (*)()>(api_fs_count) },
    { "nova_fs_name",         reinterpret_cast<void (*)()>(api_fs_name) },
    { "nova_get_arg",         reinterpret_cast<void (*)()>(api_get_arg) },
};

u64 PeResolveNative(const char* name)
{
    for (usize i = 0; i < sizeof(kApi) / sizeof(kApi[0]); ++i)
        if (strcmp(kApi[i].name, name) == 0)
            return (u64)(usize)kApi[i].fn;
    return Win32Resolve(name);
}

static bool copy_cstr(char* dst, usize cap, const char* src)
{
    usize i = 0;
    for (; i + 1 < cap && src[i]; ++i)
        dst[i] = src[i];
    dst[i] = 0;
    return true;
}

int PeRunFile(const char* path)
{
    if (!FsReady()) {
        ShellPrint("run: no file system available (NTFS offline, no boot preload)\n");
        return -1;
    }
    if (!path || !path[0]) {
        ShellPrint("run: no file name\n");
        return -1;
    }

    DllProcessScope dllScope;

    // Expose the bare file name as the command line / image name.
    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    copy_cstr(g_exeName, sizeof(g_exeName), base);

    // Import failures inside a guest are otherwise opaque ("No module named
    // ..."), so the shell exposes `fstrace N` to log the shim's answers.

    usize fileSize = FsFileSize(path);
    if (!fileSize) {
        ShellPrint("run: '%s' not found or empty\n", path);
        return -1;
    }
    if (fileSize > 512 * 1024 * 1024) {
        ShellPrint("run: '%s' is too large (%u bytes)\n", path, (u32)fileSize);
        return -1;
    }

    // Preloaded images already sit in the boot set: map them in place instead
    // of copying another 40+ MiB into a bump heap that never reclaims.
    u8* file = nullptr;
    usize got = 0;
    usize bootSize = 0;
    const void* boot = BootFsDataName(base, &bootSize);
    if (boot && bootSize >= fileSize) {
        file = (u8*)boot;
        got = fileSize;
    } else {
        file = (u8*)kmalloc(fileSize + 16, 16);
        if (!file) {
            ShellPrint("run: out of memory for file buffer\n");
            return -1;
        }
        got = FsReadFile(path, file, fileSize + 1);
        if (!got) {
            ShellPrint("run: cannot read '%s'\n", path);
            return -1;
        }
        if (got > fileSize)
            got = fileSize;
    }

    if (got < 0x40 || file[0] != 'M' || file[1] != 'Z') {
        ShellPrint("run: '%s' is not a PE image (no MZ header)\n", path);
        return -2;
    }
    u32 ntOff = r32(file + 0x3C);
    if (ntOff > got || ntOff + 0x108 > got || r32(file + ntOff) != 0x00004550) {
        ShellPrint("run: '%s' has no PE\\0\\0 signature\n", path);
        return -2;
    }

    const u8* nt = file + ntOff;
    u16 machine = r16(nt + 4);
    u16 sectionCount = r16(nt + 6);
    u16 optSize = r16(nt + 20);
    if (machine != 0x8664) {
        ShellPrint("run: '%s' is not x86-64 (machine %04X)\n", path, (u32)machine);
        return -3;
    }
    if (optSize < 0x70 || ntOff + 24 + optSize > got) {
        ShellPrint("run: '%s' has a bad optional header\n", path);
        return -3;
    }

    const u8* opt = nt + 24;
    if (r16(opt) != 0x20B) {
        ShellPrint("run: '%s' is not a PE32+ image\n", path);
        return -3;
    }

    u32 entryRva    = r32(opt + 16);
    u64 imageBase   = r64(opt + 24);
    u32 sizeOfImage = r32(opt + 56);
    u32 sizeOfHdrs  = r32(opt + 60);
    u32 numDirs     = r32(opt + 108);
    if (sizeOfImage == 0 || sizeOfImage > 128 * 1024 * 1024) {
        ShellPrint("run: '%s' has a bad image size (%u)\n", path, sizeOfImage);
        return -3;
    }
    if (numDirs > 16)
        numDirs = 16;

    u32 relocRva = 0, relocSize = 0, importRva = 0, importSize = 0;
    u32 tlsRva = 0, tlsSize = 0;
    const u8* dirs = opt + 112;
    if (numDirs > 5) { relocRva = r32(dirs + 5 * 8); relocSize = r32(dirs + 5 * 8 + 4); }
    if (numDirs > 1) { importRva = r32(dirs + 1 * 8); importSize = r32(dirs + 1 * 8 + 4); }
    if (numDirs > 9) { tlsRva = r32(dirs + 9 * 8); tlsSize = r32(dirs + 9 * 8 + 4); }

    u8* img = (u8*)kmalloc_aligned(sizeOfImage, 4096);
    if (!img) {
        ShellPrint("run: out of memory for %u KB image\n", sizeOfImage / 1024);
        return -4;
    }
    memset(img, 0, sizeOfImage);
    g_imageBase = img;
    DllSetMain(g_exeName, img, sizeOfImage);

    // Copy headers (some images read them at runtime).
    u32 hdr = sizeOfHdrs < got ? sizeOfHdrs : (u32)got;
    if (hdr > sizeOfImage)
        hdr = sizeOfImage;
    memcpy(img, file, hdr);

    // Map sections.
    const u8* sec = nt + 24 + optSize;
    if ((usize)(sec - file) + (usize)sectionCount * 40 > got) {
        ShellPrint("run: '%s' section table is truncated\n", path);
        return -3;
    }
    for (u16 i = 0; i < sectionCount; ++i) {
        const u8* s = sec + (usize)i * 40;
        u32 vsize = r32(s + 8);
        u32 vaddr = r32(s + 12);
        u32 rsize = r32(s + 16);
        u32 roff  = r32(s + 20);
        if (vaddr >= sizeOfImage)
            continue;
        u32 copy = rsize < vsize ? rsize : vsize;
        if (copy > sizeOfImage - vaddr)
            copy = sizeOfImage - vaddr;
        if (roff >= got)
            copy = 0;
        else if (copy > got - roff)
            copy = (u32)(got - roff);
        if (copy)
            memcpy(img + vaddr, file + roff, copy);
    }

    // TLS directory, read before relocations so its fields are still preferred
    // VAs and can be converted to RVAs with the image's own ImageBase.
    u64 tlsStartRva = 0, tlsEndRva = 0, tlsIndexRva = 0, tlsCallbacksRva = 0;
    u32 tlsZero = 0;
    if (tlsRva && tlsSize >= 40 && tlsRva + 40 <= sizeOfImage) {
        const u8* td = img + tlsRva;
        u64 s = r64(td + 0), e = r64(td + 8);
        u64 idx = r64(td + 16), cb = r64(td + 24);
        tlsZero = r32(td + 32);
        if (s >= imageBase) tlsStartRva = s - imageBase;
        if (e >= imageBase) tlsEndRva = e - imageBase;
        if (idx >= imageBase) tlsIndexRva = idx - imageBase;
        if (cb >= imageBase) tlsCallbacksRva = cb - imageBase;
    }

    // Base relocations (we always load at a heap address, not ImageBase).
    i64 delta = (i64)((u64)(usize)img - imageBase);
    u16 characteristics = r16(nt + 22);
    bool relocsStripped = (characteristics & 0x0001) != 0;
    bool haveReloc = relocRva && relocSize >= 8 && relocRva + relocSize <= sizeOfImage;
    if (delta != 0) {
        if (!haveReloc && relocsStripped) {
            ShellPrint("run: '%s' is fixed to ImageBase %p and cannot be relocated\n",
                       path, (void*)(usize)imageBase);
            return -5;
        }
        if (!haveReloc)
            ShellPrint("run: note: image has no relocations; assuming position-independent\n");
        else {
        const u8* rel = img + relocRva;
        u32 p = 0;
        while (p + 8 <= relocSize) {
            u32 pageRva = r32(rel + p);
            u32 blockSize = r32(rel + p + 4);
            if (blockSize < 8 || blockSize > relocSize - p)
                break;
            u32 count = (blockSize - 8) / 2;
            for (u32 k = 0; k < count; ++k) {
                u16 e = r16(rel + p + 8 + k * 2);
                u32 type = e >> 12;
                u32 off = e & 0x0FFF;
                u64 at = (u64)pageRva + off;
                if (type == 0)
                    continue;
                if (type == 10) {          // IMAGE_REL_BASED_DIR64
                    if (at + 8 > sizeOfImage)
                        continue;
                    u64 v = r64(img + at);
                    v = (u64)((i64)v + delta);
                    memcpy(img + at, &v, 8);
                } else if (type == 3) {    // IMAGE_REL_BASED_HIGHLOW
                    if (at + 4 > sizeOfImage)
                        continue;
                    u32 v = r32(img + at);
                    v = (u32)((i64)v + delta);
                    memcpy(img + at, &v, 4);
                }
            }
            p += blockSize;
        }
        }
    }

    // Import table: resolve each by function name from the built-in API.
    if (importRva && importSize >= 20 && importRva + importSize <= sizeOfImage) {
        const u8* imp = img + importRva;
        for (u32 i = 0; i < importSize / 20; ++i) {
            const u8* d = imp + i * 20;
            u32 oft = r32(d + 0);
            u32 nameRva = r32(d + 12);
            u32 ft = r32(d + 16);
            if (!oft && !nameRva && !ft)
                break;
            u32 thunkRva = oft ? oft : ft;
            if (!thunkRva || !ft)
                continue;
            char dll[64];
            if (nameRva < sizeOfImage)
                copy_cstr(dll, sizeof(dll), (const char*)img + nameRva);
            else
                strcpy(dll, "?");
            // Load real dependencies (TESTDLL.dll, ...).  System DLLs resolve
            // to the built-in shim and need no file.
            void* dep = DllLoad(dll);
            if (!dep)
                ShellPrint("run: warning: cannot load '%s'; trying built-in imports\n", dll);
            for (u32 j = 0;; ++j) {
                u64 at = (u64)thunkRva + (u64)j * 8;
                u64 iat = (u64)ft + (u64)j * 8;
                if (at + 8 > sizeOfImage || iat + 8 > sizeOfImage)
                    break;
                u64 thunk = r64(img + at);
                if (!thunk)
                    break;
                if (thunk & 0x8000000000000000ULL) {
                    // Ordinal imports (e.g. EAUT32.dll #9 pulled in by the SSL
                    // crates) have no name table.  Map them to a harmless stub
                    // instead of refusing to load the whole image.
                    char key[96];
                    format(key, sizeof(key), "%s#%u", dll, (u32)(thunk & 0xFFFF));
                    u64 target = (u64)(usize)Win32Resolve(key);
                    if (!target) target = (u64)(usize)&w_ordinalStub;
                    memcpy(img + iat, &target, 8);
                    continue;
                }
                u64 nrva = thunk & 0x7FFFFFFFULL;
                if (nrva + 2 >= sizeOfImage)
                    break;
                const char* fname = (const char*)img + nrva + 2;   // skip Hint
                char fnName[96];
                copy_cstr(fnName, sizeof(fnName), fname);
                u64 target = DllResolveExport(dll, fnName);
                if (!target) {
                    ShellPrint("run: unresolved import '%s' (from %s)\n", fnName, dll);
                    return -6;
                }
                memcpy(img + iat, &target, 8);
            }
        }
    }

    if (tlsIndexRva || tlsStartRva) {
        TlsRegisterImage(img, sizeOfImage, tlsStartRva, tlsEndRva,
                         tlsIndexRva, tlsCallbacksRva, tlsZero);
    }

    if (entryRva >= sizeOfImage) {
        ShellPrint("run: entry point outside image\n");
        return -3;
    }

    typedef void (*PeEntry)();
    PeEntry entry = reinterpret_cast<PeEntry>(img + entryRva);
    ShellPrint("run: '%s' PE32+ image=%u KB base=%p entry=%p\n",
               path, sizeOfImage / 1024, (void*)(usize)img, (void*)(usize)entry);

    ShellPrint("run: image %u KB, heap %u/%u KB used\n",
               (u32)(sizeOfImage / 1024), (u32)(HeapUsed() / 1024),
               (u32)(HeapCapacity() / 1024));
    g_exitCode = 0;
    g_outLen = 0;
    g_faultInfo[0] = 0;
    g_peTask = CurrentTask();
    Win32SetHooks(api_write_n, api_exit);
    Win32BeginRun(g_exeName, img);
    g_peRunning = 1;
    int how = pe_setjmp(g_jmp);
    if (how == 0)
        entry();
    g_peRunning = 0;
    if (g_outLen)
        api_flush_line();
    if (how == 2) {
        // A CPU exception unwound the program; the machine is still alive.
        ShellPrint("run: '%s' crashed (%s); terminated\r\n", g_exeName, g_faultInfo);
    } else {
        ShellPrint("run: '%s' returned (code %d)\n", g_exeName, g_exitCode);
    }
    return how == 2 ? -4 : 0;
}
