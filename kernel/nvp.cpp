#include "nvp.h"
#include "paging.h"
#include "heap.h"
#include "fs.h"
#include "heap.h"
#include "shell.h"
#include "serial.h"
#include "format.h"
#include "gpu.h"
#include "idt.h"
#include "keyboard.h"
#include "net.h"
#include "ttf.h"
#include "ramfs.h"
#include "sysmem.h"

// The single source of truth for the on-disk signature.  Note it does not
// begin with 'M','Z' and contains no 'PE\0\0' — an NVP image can never be
// mistaken for, or routed into, the PE loader.
static const u8 kNvpMagic[8] = { NVP_MAGIC_BYTES };

// Largest image we are willing to map (guards against a corrupt header).
static const u32 kNvpMaxMem = 256u * 1024u * 1024u;

static volatile bool g_nvpRunning = false;
static NvpEntry g_nvpEntry = nullptr;
static const NvpApi* g_nvpApiPtr = nullptr;

// --- ABI v5: TLS + resident libraries --------------------------------------
static const u32 FS_BASE_MSR = 0xC0000100u;
// Blocks allocated for TLS/FS.base; restored (FS.base=0) on program exit.
struct NvpTlsBlock { void* base; u64 fsBase; };
static NvpTlsBlock g_nvpTls = {nullptr, 0};
// The thread pointer for the *current* program is what FS.base points at.
static u64 g_nvpThreadPtr = 0;

// Resident library slots.  Libraries outlive a single NvpRunFile call only in
// the sense that they stay mapped for the lifetime of the calling program;
// they are released when that program exits (see NvpReleaseLibraries).
struct NvpLibSlot {
    bool   used;
    u8*    image;    // relocated, position-independent library image
    u32    memSize;
    NvlExportTable* exports;  // points inside image
};
static NvpLibSlot g_nvpLibs[NVL_MAX_LIBS];

// Entered on the program's private stack; `stack_call` cannot pass arguments.
static void nvp_entry_thunk()
{
    if (g_nvpEntry && g_nvpApiPtr)
        g_nvpEntry(g_nvpApiPtr);
}
static volatile u32  g_nvpFaultVec = 0;
static char  g_nvpFault[96] = "";
static char  g_nvpName[32]  = "PROGRAM.NVP";
static int   g_nvpExit = 0;
alignas(16) static u8 g_nvpJmp[80];      // pe_setjmp buffer (10 x u64)

int         NvpLastExit()  { return g_nvpExit; }
const char* NvpLastFault() { return g_nvpFault; }

bool NvpIsImage(const void* data, usize size)
{
    if (!data || size < sizeof(kNvpMagic))
        return false;
    return memcmp(data, kNvpMagic, sizeof(kNvpMagic)) == 0;
}

// ---------------------------------------------------------------------------
// Native API implementation.  These are the only entry points a program can
// reach: no Win32, no CRT, no DLL resolution happens anywhere on this path.
// ---------------------------------------------------------------------------
static void nvp_print(const char* s)
{
    if (s)
        ShellPrint("%s", s);
}

static void nvp_print_int(i64 v)
{
    char buf[32];
    format(buf, sizeof(buf), "%lld", v);
    ShellPrint("%s", buf);
}

static void nvp_exit(int code)
{
    g_nvpExit = code;
    g_nvpRunning = false;
    pe_longjmp(g_nvpJmp, 1);       // back to NvpRunFile's setjmp
}

static u64 nvp_ticks()
{
    return TimerTicks();
}

static void* nvp_alloc(u64 size)
{
    if (!size || size > kNvpMaxMem)
        return nullptr;
    return kmalloc((usize)size, 16);
}

static void nvp_free(void* p)
{
    if (p)
        kfree(p);
}

static int nvp_width()  { return (int)GpuWidth(); }
static int nvp_height() { return (int)GpuHeight(); }
static u32 nvp_color(u8 r, u8 g, u8 b) { return GpuColor(r, g, b); }

static void nvp_fill(i32 x, i32 y, i32 w, i32 h, u32 c)
{
    if (w > 0 && h > 0)
        GpuFillRect((int)x, (int)y, (int)w, (int)h, c);
}

// --- ABI v2 -----------------------------------------------------------------
static void nvp_text(const char* s, i32 x, i32 y, u32 fg, int scale)
{
    if (!s || !*s)
        return;
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    GpuDrawText(s, (int)x, (int)y, fg, scale);
}

static int nvp_text_width(const char* s, int scale)
{
    if (!s) return 0;
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    return GpuTextWidth(s, scale);
}

static int nvp_text_height(int scale)
{
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;
    return GpuTextHeight(scale);
}

// --- ABI v6: system TrueType face ------------------------------------------
static int  nvp_ttf_ready() { return TtfReady() ? 1 : 0; }
static int  nvp_ttf_draw(u32 cp, i32 x, i32 baseline, i32 px, u32 color)
{ return TtfDraw(cp, x, baseline, px, color); }
static int  nvp_ttf_advance(u32 cp, i32 px) { return TtfAdvance(cp, px); }
static int  nvp_ttf_line_height(i32 px) { return TtfLineHeight(px); }
static int  nvp_ttf_text(const char* s, i32 x, i32 baseline, i32 px, u32 color, i32 spacing)
{ return TtfText(s, x, baseline, px, color, spacing); }
static const char* nvp_ttf_face_name() { return TtfFaceName(); }

static void nvp_clear(u32 c) { GpuClear(c); }
static void nvp_present()    { GpuPresent(); }
static int  nvp_key()
{
    int c = KeyboardGetChar();
    if (c >= 0)
        return c;
    // Special keys are reported as 0x100 + the semantic code used by the shell
    // (1=Left 2=Right 3=Up 4=Down 5=Home 6=End 7=Del 8=PgUp 9=PgDn).
    int sp = KeyboardGetSpecial();
    if (sp > 0)
        return 0x100 + sp;
    return -1;
}

static void nvp_sleep(u32 ms)
{
    // The PIT runs at 100 Hz, so one tick is 10 ms.
    u64 ticks = (u64)ms / 10u;
    if (!ticks) ticks = 1;
    u64 deadline = TimerTicks() + ticks;
    while (TimerTicks() < deadline)
        ;
}

static int nvp_http_get(const char* host, const char* path, char* out, u64 cap)
{
    if (!host || !*host || !out || cap < 2)
        return -1;
    if (!NetHttpGet(host, path && *path ? path : "/", out, (usize)cap))
        return -1;
    usize n = 0;
    while (n + 1 < (usize)cap && out[n])
        ++n;
    return (int)n;
}

static int nvp_read_file(const char* path, char* out, u64 cap)
{
    if (!path || !*path || !out || cap < 2 || !FsReady())
        return -1;
    usize got = FsReadFile(path, out, (usize)cap - 1);
    out[got] = 0;
    return (int)got;
}

// --- ABI v4: std substrate --------------------------------------------------
// NVP paths are POSIX-like ("docs/note.txt"); the kernel RamFs stores flat
// base names, so strip any directory/prefix down to the final component.
static const char* nvp_base(const char* path)
{
    if (!path) return "";
    const char* p = path;
    if (strncmp(p, "\\\\?\\", 4) == 0 || strncmp(p, "\\??\\", 4) == 0)
        p += 4;
    if (p[0] && p[1] == ':') p += 2;
    const char* base = p;
    for (const char* q = p; *q; ++q)
        if (*q == '\\' || *q == '/' || *q == ':') base = q + 1;
    return base;
}

static int nvp_write_file(const char* path, const char* data, u64 len, bool append)
{
    if (!path || !*path || !data || len > 0xFFFFFFFFu)
        return -1;
    if (!RamFsReady() && !RamFsInit())
        return -1;
    return RamFsWrite(nvp_base(path), data, (u32)len, append) ? 0 : -1;
}

static int nvp_create_file(const char* path)
{
    if (!path || !*path) return -1;
    if (!RamFsReady() && !RamFsInit()) return -1;
    return RamFsCreate(nvp_base(path), false) ? 0 : -1;
}

static int nvp_delete_file(const char* path)
{
    if (!path || !*path) return -1;
    if (!RamFsReady()) return -1;
    return RamFsDelete(nvp_base(path)) ? 0 : -1;
}

static int nvp_create_dir(const char* path)
{
    if (!path || !*path) return -1;
    if (!RamFsReady() && !RamFsInit()) return -1;
    return RamFsCreateDir(nvp_base(path)) ? 0 : -1;
}

static i64 nvp_file_size(const char* path)
{
    if (!path || !*path) return -1;
    const char* b = nvp_base(path);
    if (RamFsReady() && RamFsExists(b))
        return (i64)RamFsFileSize(b);
    if (!FsReady()) return -1;
    usize n = FsFileSize(path);
    return n ? (i64)n : -1;
}

static int nvp_file_exists(const char* path)
{
    if (!path || !*path) return 0;
    const char* b = nvp_base(path);
    if (RamFsReady() && RamFsExists(b)) return 1;
    if (!FsReady()) return 0;
    return FsFileSize(path) ? 1 : 0;
}

static int nvp_read_dir(const char* path, char* out, u64 cap)
{
    (void)path;
    if (!out || cap < 2) return -1;
    char buf[8192];
    FsList(buf, sizeof(buf));
    usize n = 0;
    while (n + 1 < (usize)cap && buf[n]) { out[n] = buf[n]; ++n; }
    out[n] = 0;
    return (int)n;
}

// Milliseconds since the Unix epoch, from the boot RTC snapshot + uptime.
static u64 nvp_now_ms()
{
    SystemTime t;
    SystemClockNow(&t);
    if (t.year < 1970) return 0;
    // days-from-civil (Howard Hinnant), valid for Gregorian dates.
    i64 y = t.year - (t.month <= 2 ? 1 : 0);
    i64 era = (y >= 0 ? y : y - 399) / 400;
    u32 yoe = (u32)(y - era * 400);
    u32 doy = (u32)((153 * (t.month + (t.month > 2 ? -3 : 9)) + 2) / 5 + t.day - 1);
    u32 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = era * 146097 + (i64)doe - 719468;
    return (u64)((days * 86400 + t.hour * 3600 + t.minute * 60 + t.second) * 1000ULL);
}

// Monotonic nanoseconds: the PIT runs at 100 Hz (TimerTicks()/100 == seconds).
static u64 nvp_now_ns()
{
    return TimerTicks() * 10u * 1000u * 1000u;
}

static u64 g_nvp_rng_state = 0;
static u64 nvp_random_u64()
{
    if (!g_nvp_rng_state) {
        g_nvp_rng_state = read_tsc() ^ (TimerTicks() * 0x9E3779B97F4A7C15ULL);
        if (!g_nvp_rng_state) g_nvp_rng_state = 0xD1B54A32D192ED03ULL;
    }
    // xorshift64*
    u64 x = g_nvp_rng_state;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    g_nvp_rng_state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

static int nvp_argc() { return 1; }

// Returns the one shared NvpApi table (used by libraries via api->lib_api).
// g_nvpApiPtr is set to &api in NvpRunFile before any program/library code runs.
static const void* nvp_lib_api() { return (const void*)g_nvpApiPtr; }

static int nvp_argv(int index, char* out, u64 cap)
{
    if (index != 0 || !out || cap < 2) return -1;
    usize n = 0;
    while (n + 1 < (usize)cap && g_nvpName[n]) { out[n] = g_nvpName[n]; ++n; }
    out[n] = 0;
    return (int)n;
}

static int nvp_env_get(const char* key, char* out, u64 cap)
{
    if (!key || !out || cap < 2) return -1;
    const char* value = nullptr;
    if (strncmp(key, "NOVAOS", 7) == 0) value = "1";
    else if (strncmp(key, "PATH", 5) == 0) value = "\\NOVAOS";
    else if (strncmp(key, "OS", 3) == 0) value = "NovaOS";
    else if (strncmp(key, "HOME", 5) == 0) value = "N:\\";
    else if (strncmp(key, "TEMP", 5) == 0) value = "N:\\TEMP";
    if (!value) return -1;
    usize n = 0;
    while (n + 1 < (usize)cap && value[n]) { out[n] = value[n]; ++n; }
    out[n] = 0;
    return (int)n;
}

// --- ABI v3 -----------------------------------------------------------------
static void nvp_pixel(i32 x, i32 y, u32 c) { GpuPixel((int)x, (int)y, c); }

static void nvp_line(i32 x0, i32 y0, i32 x1, i32 y1, u32 c)
{
    GpuDrawLine((int)x0, (int)y0, (int)x1, (int)y1, c);
}

static void nvp_line_width(i32 x0, i32 y0, i32 x1, i32 y1, u32 c, i32 w)
{
    if (w < 1) w = 1;
    GpuDrawLineWidth((int)x0, (int)y0, (int)x1, (int)y1, c, (int)w);
}

static void nvp_draw_rect(i32 x, i32 y, i32 w, i32 h, u32 c, i32 t)
{
    if (w <= 0 || h <= 0) return;
    if (t < 1) t = 1;
    GpuDrawRect((int)x, (int)y, (int)w, (int)h, c, (int)t);
}

static void nvp_round_rect(i32 x, i32 y, i32 w, i32 h, i32 r, u32 c)
{
    if (w <= 0 || h <= 0) return;
    GpuFillRoundRect((int)x, (int)y, (int)w, (int)h, (int)r, c);
}

static void nvp_round_rect_outline(i32 x, i32 y, i32 w, i32 h, i32 r, u32 c, i32 t)
{
    if (w <= 0 || h <= 0) return;
    if (t < 1) t = 1;
    GpuDrawRoundRect((int)x, (int)y, (int)w, (int)h, (int)r, c, (int)t);
}

static void nvp_round_rect_alpha(i32 x, i32 y, i32 w, i32 h, i32 r, u32 c, u8 a)
{
    if (w <= 0 || h <= 0) return;
    GpuFillRoundRectAlpha((int)x, (int)y, (int)w, (int)h, (int)r, c, a);
}

static void nvp_gradient_v(i32 x, i32 y, i32 w, i32 h, u32 top, u32 bottom)
{
    if (w <= 0 || h <= 0) return;
    GpuGradientV((int)x, (int)y, (int)w, (int)h, top, bottom);
}

static void nvp_fill_alpha(i32 x, i32 y, i32 w, i32 h, u32 c, u8 a)
{
    if (w <= 0 || h <= 0) return;
    GpuFillRectAlpha((int)x, (int)y, (int)w, (int)h, c, a);
}

static void nvp_text_shadow(const char* s, i32 x, i32 y, u32 fg, u32 shadow, int scale)
{
    if (!s || !*s) return;
    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    GpuDrawTextShadow(s, (int)x, (int)y, fg, shadow, scale);
}

static int nvp_cjk_text(const u16* s, int len, i32 x, i32 y, u32 fg, int scale)
{
    if (!s || len <= 0) return 0;
    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    return GpuDrawCjkText(s, (int)len, (int)x, (int)y, fg, scale);
}

static int nvp_cjk_text_width(const u16* s, int len, int scale)
{
    if (!s || len <= 0) return 0;
    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    return GpuCjkTextWidth(s, (int)len, scale);
}

static void nvp_draw_icon(i32 x, i32 y, i32 size, const u32* px, int sw, int sh)
{
    if (size <= 0 || !px || sw <= 0 || sh <= 0) return;
    GpuDrawIcon((int)x, (int)y, (int)size, px, sw, sh);
}

static void nvp_set_clip(i32 x, i32 y, i32 w, i32 h)
{
    GpuSetClip((int)x, (int)y, (int)w, (int)h);
}

static void nvp_reset_clip() { GpuResetClip(); }

static void nvp_blur_rect(i32 x, i32 y, i32 w, i32 h, i32 radius)
{
    if (w <= 0 || h <= 0) return;
    GpuBlurRect((int)x, (int)y, (int)w, (int)h, (int)radius);
}

static void nvp_present_rect(i32 x, i32 y, i32 w, i32 h)
{
    if (w <= 0 || h <= 0) return;
    GpuPresentRect((int)x, (int)y, (int)w, (int)h);
}

static void nvp_set_small_font(bool on) { GpuSetSmallFont(on); }

static int nvp_utf8_text_width(const char* s, int scale)
{
    if (!s) return 0;
    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    return GpuUtf8TextWidth(s, scale);
}

// --- ABI v5 implementation --------------------------------------------------

// x86-64 TLS variant II (matches Rust/hermit, see hermit-os/kernel tls.rs):
//   layout  = align_up(tlsMemSize, align) padded to align
//   block   = [ TLS image (tdata+bss), layout bytes ][ TCB: 3 pointers, 24 B ]
//   FS.base = block + layout   (the thread pointer)
//   [FS.base+0] = FS.base  (thread_ptr = self), [+8]=dtv=0, [+16]=tcb_data=0
// A TLS variable at ELF TLS offset X lives at FS.base - layout + X, i.e. at a
// negative offset from FS.base -- exactly the `mov %fs:0 -> reg; reg-0x78`
// access pattern emitted by rustc for `thread_local!`.
int NvpSetTls(const void* tlsImage, u32 fileSize, u32 memSize, u32 align)
{
    if (!memSize || memSize > (16u << 20)) return -1;
    if (!align) align = 8;
    if ((align & (align - 1)) != 0) return -2;   // power of two
    // layout = round_up(memSize, align)
    u64 layout = ((u64)memSize + align - 1) & ~((u64)align - 1);
    const u64 tcbSize = 24;                        // 3 u64 pointers
    u64 total = layout + tcbSize;
    void* block = kmalloc((usize)total, 16);
    if (!block) return -3;
    u8* b = (u8*)block;
    // .tdata initialization image, then .tbss zeroed.
    if (fileSize)
        memcpy(b, tlsImage, fileSize);
    if (memSize > fileSize)
        memset(b + fileSize, 0, memSize - fileSize);
    if (layout > memSize)
        memset(b + memSize, 0, (usize)(layout - memSize));
    // TCB at b + layout.
    u64 tp = (u64)(usize)(b + layout);
    u64* tcb = (u64*)tp;
    // unaligned-safe writes (layout is a multiple of align>=8, so tp is aligned
    // when align>=8; keep it simple with byte stores anyway).
    memcpy(tcb + 0, &tp, 8);
    u64 zero = 0;
    memcpy(tcb + 1, &zero, 8);
    memcpy(tcb + 2, &zero, 8);
    // Free any previous block, then publish and program FS.base.
    if (g_nvpTls.base)
        kfree(g_nvpTls.base);
    g_nvpTls.base = block;
    g_nvpTls.fsBase = tp;
    g_nvpThreadPtr = tp;
    write_msr(FS_BASE_MSR, tp);
    return 0;
}

bool NvlIsImage(const void* data, usize size)
{
    if (!data || size < 8) return false;
    const u8* p = (const u8*)data;
    return p[0]=='N' && p[1]=='V' && p[2]=='O' && p[3]=='S' &&
           p[4]=='L' && p[5]=='I' && p[6]=='B' && p[7]==0x01;
}

// Load an NVL library: same flat-image + RELATIVE relocation model as NVP,
// but the image stays resident and exposes an export table.
static int nvp_load_lib(const char* path)
{
    if (!path || !*path || !FsReady()) return -1;
    usize fsize = FsFileSize(path);
    if (fsize < sizeof(NvpHeader)) return -2;
    u8* file = (u8*)kmalloc(fsize, 16);
    if (!file) return -3;
    if (FsReadFile(path, file, fsize) < sizeof(NvpHeader)) { kfree(file); return -4; }
    NvpHeader h;
    memcpy(&h, file, sizeof(h));
    if (!NvlIsImage(h.magic, sizeof(h.magic)) || h.headerSize != NVP_HEADER_SIZE ||
        h.abiVersion < 1 || h.abiVersion > NVP_ABI_VERSION ||
        h.imageSize > fsize - NVP_HEADER_SIZE || !h.memSize ||
        h.memSize < h.imageSize || h.memSize > kNvpMaxMem) {
        kfree(file); return -5;
    }
    int slot = -1;
    for (int i = 0; i < (int)NVL_MAX_LIBS; ++i)
        if (!g_nvpLibs[i].used) { slot = i; break; }
    if (slot < 0) { kfree(file); return -6; }

    u8* img = (u8*)kmalloc(h.memSize, 16);
    if (!img) { kfree(file); return -7; }
    memset(img, 0, h.memSize);
    memcpy(img, file + NVP_HEADER_SIZE, h.imageSize);
    // RELATIVE relocations: count/offset packed in reserved, exactly like NVP.
    u32 relocCount = (u32)(h.reserved >> 32);
    u32 relocOff = (u32)(h.reserved & 0xFFFFFFFFu);
    u64 base = (u64)(usize)img;
    if (relocCount) {
        u64 need = (u64)relocOff + (u64)relocCount * 4u;
        if (relocOff < (u64)NVP_HEADER_SIZE + h.imageSize || need > (u64)fsize) {
            kfree(img); kfree(file); return -8;
        }
        for (u32 i = 0; i < relocCount; ++i) {
            u32 off = 0; memcpy(&off, file + relocOff + (usize)i * 4u, 4);
            if ((u64)off + 8u > h.memSize) { kfree(img); kfree(file); return -9; }
            u64 v = 0; memcpy(&v, img + off, 8); v += base; memcpy(img + off, &v, 8);
        }
    }
    // Locate the export table at entryOff (mknvl writes it there).
    NvlExportTable* ex = (NvlExportTable*)(void*)(img + h.entryOff);
    if (ex->magic != NVL_EXPORT_MAGIC || ex->count > 4096) {
        kfree(img); kfree(file); return -10;
    }
    kfree(file);
    g_nvpLibs[slot].used = true;
    g_nvpLibs[slot].image = img;
    g_nvpLibs[slot].memSize = h.memSize;
    g_nvpLibs[slot].exports = ex;
    return slot + 1;   // handle (>0)
}

static void* nvp_get_export(int handle, const char* name)
{
    if (handle <= 0 || handle > (int)NVL_MAX_LIBS || !name) return nullptr;
    NvpLibSlot& s = g_nvpLibs[handle - 1];
    if (!s.used || !s.exports) return nullptr;
    NvlExportTable* ex = s.exports;
    const char* names = (const char*)(s.image + ex->nameBlobOff);
    for (u32 i = 0; i < ex->count; ++i) {
        const char* n = names + ex->entries[i].nameOff;
        if (strcmp(n, name) == 0)
            return (void*)(s.image + ex->entries[i].funcOff);
    }
    return nullptr;
}

static void NvpReleaseLibraries()
{
    for (int i = 0; i < (int)NVL_MAX_LIBS; ++i) {
        if (g_nvpLibs[i].used) {
            if (g_nvpLibs[i].image) kfree(g_nvpLibs[i].image);
            g_nvpLibs[i].used = false;
            g_nvpLibs[i].image = nullptr;
            g_nvpLibs[i].exports = nullptr;
        }
    }
}

bool NvpHandleFault(InterruptRegs* regs)
{
    if (!g_nvpRunning || !regs)
        return false;
    g_nvpRunning = false;
    g_nvpFaultVec = (u32)regs->vector;

    if (regs->vector == 14)
        format(g_nvpFault, sizeof(g_nvpFault),
               "page fault rip=%p cr2=%p",
               (void*)(usize)regs->rip, (void*)(usize)read_cr2());
    else
        format(g_nvpFault, sizeof(g_nvpFault),
               "exception %u rip=%p err=%p",
               (u32)regs->vector, (void*)(usize)regs->rip,
               (void*)(usize)regs->error);

    g_nvpExit = -(int)(0x100 + (g_nvpFaultVec & 0xFF));
    serial_printf("NVP: fault '%s' %s\n", g_nvpName, g_nvpFault);

    // Diagnostic: dump the user stack top so a symbolizer can map the return
    // addresses and show the call chain that led to the fault.  Only active for
    // program faults; harmless otherwise.
    if (regs->rsp) {
        u64* sp = (u64*)(usize)regs->rsp;
        serial_printf("NVP: fault stack (rsp=%p):", (void*)(usize)regs->rsp);
        for (int i = 0; i < 24; ++i)
            serial_printf(" %p", (void*)sp[i]);
        serial_printf("\n");
        // Also print the image-relative offsets assuming the current base.
        serial_printf("NVP: fault regs rdi=%p rsi=%p r10=%p r15=%p rbp=%p\n",
                      (void*)(usize)regs->rdi, (void*)(usize)regs->rsi,
                      (void*)(usize)regs->r10, (void*)(usize)regs->r15,
                      (void*)(usize)regs->rbp);
    }

    // Exception gates clear IF; pe_longjmp only restores GP registers.
    cpu_sti();
    pe_longjmp(g_nvpJmp, 2);
    return true;   // not reached
}

int NvpRunFile(const char* path)
{
    if (!FsReady()) {
        ShellPrint("nvp: no file system available\n");
        return -1;
    }
    if (!path || !path[0]) {
        ShellPrint("nvp: no file name\n");
        return -1;
    }

    usize fsize = FsFileSize(path);
    if (fsize < NVP_HEADER_SIZE) {
        ShellPrint("nvp: '%s' is too small to be an NVP image\n", path);
        return -2;
    }

    u8* file = (u8*)kmalloc(fsize, 16);
    if (!file) {
        ShellPrint("nvp: out of memory reading '%s'\n", path);
        return -3;
    }
    usize got = FsReadFile(path, file, fsize);
    if (got < NVP_HEADER_SIZE) {
        kfree(file);
        ShellPrint("nvp: short read on '%s'\n", path);
        return -4;
    }

    NvpHeader h;
    memcpy(&h, file, sizeof(h));

    if (!NvpIsImage(h.magic, sizeof(h.magic))) {
        kfree(file);
        // Explicitly call out a PE image so the user understands the format
        // split instead of seeing a generic "bad magic".
        if (h.magic[0] == 'M' && h.magic[1] == 'Z')
            ShellPrint("nvp: '%s' is a PE/EXE image; this loader runs .NVP only\n", path);
        else
            ShellPrint("nvp: '%s' has a bad NVP signature\n", path);
        return -5;
    }
    if ((h.headerSize != NVP_HEADER_SIZE && h.headerSize != NVP_HEADER_SIZE_V5) ||
        h.abiVersion < 1 || h.abiVersion > NVP_ABI_VERSION) {
        kfree(file);
        ShellPrint("nvp: unsupported header (hdr=%u abi=%u)\n",
                   h.headerSize, h.abiVersion);
        return -6;
    }
    // ABI v5 with the extended header may describe a PT_TLS image.  We read
    // the descriptor now and set up FS.base after the image is mapped+relocated.
    u32 tlsOff = 0, tlsFileSize = 0, tlsMemSize = 0, tlsAlign = 0;
    if (h.headerSize == NVP_HEADER_SIZE_V5 && h.abiVersion >= 5 && got >= NVP_HEADER_SIZE_V5) {
        NvpHeaderV5 h5;
        memcpy(&h5, file, sizeof(h5));
        tlsOff = h5.tlsOff; tlsFileSize = h5.tlsFileSize;
        tlsMemSize = h5.tlsMemSize; tlsAlign = h5.tlsAlign;
    }
    if (h.imageSize > got - h.headerSize) {
        kfree(file);
        ShellPrint("nvp: truncated image (%u > %u available)\n",
                   h.imageSize, (u32)(got - h.headerSize));
        return -7;
    }
    if (h.memSize < h.imageSize || h.memSize > kNvpMaxMem || !h.memSize) {
        kfree(file);
        ShellPrint("nvp: invalid memSize (%u, image=%u)\n", h.memSize, h.imageSize);
        return -8;
    }
    if (h.entryOff >= h.memSize) {
        kfree(file);
        ShellPrint("nvp: entry point outside image\n");
        return -9;
    }

    // A fixed-base image was linked for one exact address and carries no
    // relocation list; everything else is position independent and gets its
    // absolute slots patched below.
    u64 fixedBase = 0;
    if (h.flags & ~(u32)NVP_FLAG_FIXED_BASE) {
        kfree(file);
        ShellPrint("nvp: unsupported image flags %x\n", h.flags);
        return -10;
    }
    if (h.flags & NVP_FLAG_FIXED_BASE) {
        fixedBase = h.reserved;
        if (fixedBase < 0x100000ULL ||
            fixedBase + (u64)h.memSize > 0x100000000ULL) {
            kfree(file);
            ShellPrint("nvp: bad fixed load address %p\n", (void*)(usize)fixedBase);
            return -11;
        }
    }

    u8* img;
    if (fixedBase) {
        img = (u8*)(usize)fixedBase;
        memset(img, 0, h.memSize);
        memcpy(img, file + h.headerSize, h.imageSize);
    } else {
        img = (u8*)kmalloc(h.memSize, 16);
        if (!img) {
            kfree(file);
            ShellPrint("nvp: out of memory mapping %u bytes\n", h.memSize);
            return -10;
        }
        memset(img, 0, h.memSize);
        memcpy(img, file + h.headerSize, h.imageSize);
    }

    // NVP relocations: a u32 image offset per entry, with the load base added
    // to the eight bytes at that offset.
    u32 relocCount = 0;
    if (!fixedBase) {
        relocCount = (u32)(h.reserved >> 32);
        u32 relocOff = (u32)(h.reserved & 0xFFFFFFFFu);
        if (relocCount) {
            u64 need = (u64)relocOff + (u64)relocCount * 4u;
            if (relocOff < (u64)h.headerSize + h.imageSize || need > (u64)got) {
                kfree(file);
                ShellPrint("nvp: bad relocation table (off=%u count=%u)\n",
                           relocOff, relocCount);
                return -12;
            }
            u64 base = (u64)(usize)img;
            for (u32 i = 0; i < relocCount; ++i) {
                u32 off = 0;
                memcpy(&off, file + relocOff + (usize)i * 4u, 4);
                if ((u64)off + 8u > h.memSize) {
                    kfree(file);
                    ShellPrint("nvp: relocation %u outside image\n", i);
                    return -13;
                }
                u64 v = 0;
                memcpy(&v, img + off, 8);
                v += base;
                memcpy(img + off, &v, 8);
            }
        }
    }

    // ABI v5: initialize the thread-local storage block and FS.base before any
    // program code runs, so Rust `thread_local!` accesses don't fault.  tlsOff
    // is an offset into the *relocated in-memory image* (link vaddr with base
    // anchoring at 0), so absolute pointers baked into .tdata are already fixed
    // up.  Copying from the raw file instead would leave link-time addresses.
    if (tlsMemSize && tlsAlign && (u64)tlsOff + tlsFileSize <= (u64)h.memSize) {
        int trc = NvpSetTls(img + tlsOff, tlsFileSize, tlsMemSize, tlsAlign);
        if (trc < 0)
            ShellPrint("nvp: warning: TLS setup failed (%d); thread_local! may fault\n", trc);
    }
    kfree(file);

    // Program name: prefer the header field, fall back to the file basename.
    int ni = 0;
    for (; ni < 23 && h.name[ni]; ++ni)
        g_nvpName[ni] = h.name[ni];
    g_nvpName[ni] = 0;
    if (!g_nvpName[0]) {
        const char* base = path;
        for (const char* p = path; *p; ++p)
            if (*p == '\\' || *p == '/')
                base = p + 1;
        int k = 0;
        for (; k < 31 && base[k]; ++k)
            g_nvpName[k] = base[k];
        g_nvpName[k] = 0;
    }

    static NvpApi api;
    api.size      = (u32)sizeof(NvpApi);
    api.version   = NVP_ABI_VERSION;
    api.print     = nvp_print;
    api.print_int = nvp_print_int;
    api.exit      = nvp_exit;
    api.ticks     = nvp_ticks;
    api.alloc     = nvp_alloc;
    api.free      = nvp_free;
    api.width     = nvp_width;
    api.height    = nvp_height;
    api.color     = nvp_color;
    api.fill      = nvp_fill;
    api.text        = nvp_text;
    api.text_width  = nvp_text_width;
    api.text_height = nvp_text_height;
    api.clear       = nvp_clear;
    api.present     = nvp_present;
    api.key         = nvp_key;
    api.sleep       = nvp_sleep;
    api.http_get    = nvp_http_get;
    api.read_file   = nvp_read_file;

    // --- ABI v3 -------------------------------------------------------------
    api.pixel             = nvp_pixel;
    api.line              = nvp_line;
    api.line_width        = nvp_line_width;
    api.draw_rect         = nvp_draw_rect;
    api.round_rect        = nvp_round_rect;
    api.round_rect_outline= nvp_round_rect_outline;
    api.round_rect_alpha  = nvp_round_rect_alpha;
    api.gradient_v        = nvp_gradient_v;
    api.fill_alpha        = nvp_fill_alpha;
    api.text_shadow       = nvp_text_shadow;
    api.cjk_text          = nvp_cjk_text;
    api.cjk_text_width    = nvp_cjk_text_width;
    api.draw_icon         = nvp_draw_icon;
    api.set_clip          = nvp_set_clip;
    api.reset_clip        = nvp_reset_clip;
    api.blur_rect         = nvp_blur_rect;
    api.present_rect      = nvp_present_rect;
    api.set_small_font    = nvp_set_small_font;
    api.utf8_text_width   = nvp_utf8_text_width;

    // --- ABI v4 -------------------------------------------------------------
    api.write_file  = nvp_write_file;
    api.create_file = nvp_create_file;
    api.delete_file = nvp_delete_file;
    api.create_dir  = nvp_create_dir;
    api.file_size   = nvp_file_size;
    api.file_exists = nvp_file_exists;
    api.read_dir    = nvp_read_dir;
    api.now_ms      = nvp_now_ms;
    api.now_ns      = nvp_now_ns;
    api.random_u64  = nvp_random_u64;
    api.argc        = nvp_argc;
    api.argv        = nvp_argv;
    api.env_get     = nvp_env_get;

    // --- ABI v5 -------------------------------------------------------------
    api.set_tls     = NvpSetTls;
    api.load_lib    = nvp_load_lib;
    api.get_export  = nvp_get_export;
    api.lib_api     = nvp_lib_api;  // same service table for libraries

    // --- ABI v6 -------------------------------------------------------------
    api.ttf_ready       = nvp_ttf_ready;
    api.ttf_draw        = nvp_ttf_draw;
    api.ttf_advance     = nvp_ttf_advance;
    api.ttf_line_height = nvp_ttf_line_height;
    api.ttf_text        = nvp_ttf_text;
    api.ttf_face_name   = nvp_ttf_face_name;

    NvpEntry entry = (NvpEntry)(void*)(img + h.entryOff);
    ShellPrint("nvp: '%s' image=%u B mem=%u B entry=+0x%x relocs=%u base=%p\n",
               g_nvpName, h.imageSize, h.memSize, h.entryOff, relocCount,
               (void*)(usize)(fixedBase ? fixedBase : (u64)(usize)img));

    g_nvpExit = 0;
    g_nvpFault[0] = 0;
    g_nvpFaultVec = 0;
    g_nvpRunning = true;

    // Two guard regions make the isolation real rather than nominal:
    //   * the first 2 MiB is unmapped, so a null pointer write faults instead
    //     of silently scribbling over low memory;
    //   * the program gets its own stack with a 2 MiB unmapped page below it,
    //     so unbounded recursion lands in the guard and is caught by the
    //     recovery point instead of overwriting the shell's stack.
    PagingSetPresent(0, 2ULL << 20, false);
    void* stackBase = kmalloc(4ULL << 20, 2ULL << 20);
    u64 stackTop = 0;
    if (stackBase) {
        u64 guard = (u64)(usize)stackBase;
        PagingSetPresent(guard, 2ULL << 20, false);
        stackTop = guard + (4ULL << 20) - 64;
    }

    g_nvpEntry = entry;
    g_nvpApiPtr = &api;

    int how = pe_setjmp(g_nvpJmp);
    if (how == 0) {
        if (stackTop)
            stack_call(stackTop, &nvp_entry_thunk);  // hand over the ABI table
        else
            entry(&api);
    }
    g_nvpRunning = false;

    // ABI v5: restore FS.base and release the program's TLS block + libraries.
    write_msr(FS_BASE_MSR, 0);
    if (g_nvpTls.base) { kfree(g_nvpTls.base); g_nvpTls.base = nullptr; }
    g_nvpTls.fsBase = 0;
    g_nvpThreadPtr = 0;
    NvpReleaseLibraries();
    g_nvpApiPtr = nullptr;

    PagingSetPresent(0, 2ULL << 20, true);
    if (stackBase) {
        PagingSetPresent((u64)(usize)stackBase, 2ULL << 20, true);
        kfree(stackBase);
    }

    if (how == 2)
        ShellPrint("nvp: '%s' crashed (%s); terminated\n", g_nvpName, g_nvpFault);
    else
        ShellPrint("nvp: '%s' exited (code %d)\n", g_nvpName, g_nvpExit);

    // A fixed-base image is mapped at its link address, not taken from the
    // heap, so only dynamically placed images may be freed here.
    if (!fixedBase)
        kfree(img);
    return how == 2 ? -11 : 0;
}
