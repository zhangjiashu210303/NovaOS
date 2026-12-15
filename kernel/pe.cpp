// Kernel graphics entry points. Declared without parameters on purpose:
// the export table only needs addresses, and callers use their own prototypes.
void GlBindWindow(int);
void VkBindWindow(int);
void GlDirtyBegin();
void GlDirtyAll();
void GlDirtyRect(int, int, int, int);
extern "C" {
void glGenTextures();
void glDeleteTextures();
void glBindTexture();
void glTexParameteri();
void glTexImage2D();
void glTexCoord2f();
void glClearColor();
void glClear();
void glViewport();
void glMatrixMode();
void glLoadIdentity();
void glLoadMatrixf();
void glMultMatrixf();
void glPushMatrix();
void glPopMatrix();
void glTranslatef();
void glScalef();
void glRotatef();
void glFrustum();
void glOrtho();
void gluPerspective();
void glEnable();
void glDisable();
void glShadeModel();
void glLightfv();
void glColor3f();
void glColor3ub();
void glColor4f();
void glNormal3f();
void glBegin();
void glEnd();
void glVertex3f();
void glVertex2f();
void glVertex3fv();
void glNormal3fv();
void glColor3fv();
void glFinish();
void glFlush();
}

#include "pe.h"
#include "nvp.h"
#include "fs.h"
#include "bootfs.h"
#include "heap.h"
#include "sysmem.h"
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

// Real process / system telemetry for the built-in task manager.
// Layout is fixed and mirrors programs/novaos_rust.h + the egui NovaOS binding.
struct NovaProcInfo {
    u64 id;
    u64 slices;
    char name[32];
    u32 alive;
    u32 reserved;
};
struct NovaSysInfo {
    u32 ticks;          // TimerTicks (100 Hz-ish)
    u32 proc_count;     // TaskCount()
    u32 mem_total_mb;   // SystemMemoryMb()
    u32 heap_used_kb;   // HeapUsed()/1024
    u32 heap_cap_kb;    // HeapCapacity()/1024
    u32 reserved[3];
};
// Returns number of live tasks written (one snapshot entry per Task slot).
static unsigned api_proc_count() { return (unsigned)TaskCount(); }
static int api_proc_info(unsigned index, NovaProcInfo* out)
{
    if (!out || index >= (unsigned)TaskCount()) return -1;
    Task* t = TaskAt((int)index);
    if (!t) return -1;
    out->id = t->id;
    out->slices = t->slices;
    usize n = strlen(t->name);
    if (n >= sizeof(out->name)) n = sizeof(out->name) - 1;
    memcpy(out->name, t->name, n);
    out->name[n] = 0;
    out->alive = t->alive ? 1u : 0u;
    out->reserved = 0;
    return 0;
}
static void api_sys_info(NovaSysInfo* out)
{
    if (!out) return;
    out->ticks = (u32)TimerTicks();
    out->proc_count = (u32)TaskCount();
    out->mem_total_mb = SystemMemoryMb();
    out->heap_used_kb = (u32)(HeapUsed() / 1024);
    out->heap_cap_kb = (u32)(HeapCapacity() / 1024);
    out->reserved[0] = out->reserved[1] = out->reserved[2] = 0;
}
static void* api_alloc(unsigned long long n) { return kmalloc((usize)n, 16); }
static unsigned api_width() { return (unsigned)GpuWidth(); }
static unsigned api_height() { return (unsigned)GpuHeight(); }
static void api_beep(unsigned hz) { AudioBeep(hz ? (u32)hz : 440u, 200); }
static u32  api_audio_ready() { return AudioReady() ? 1u : 0u; }
static u32  api_audio_rate() { return AudioSampleRate(); }
static int  api_audio_play(const i16* frames, u32 count, u32 rate)
{
    return AudioPlayPcm(frames, count, rate) ? 0 : -1;
}
static void api_audio_stop() { AudioStop(); }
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
    // GpuPushTarget resets the clip to the whole target, so the copy can be a
    // row memcpy instead of a GpuPixel() call per pixel.  A full 1000x700
    // present goes from ~700k out-of-line calls to ~700 memcpys, which matters
    // a lot for QEMU (and for any app that repaints its whole surface).
    int sx0 = x < 0 ? 0 : x;
    int sx1 = x + w > sw ? sw : x + w;
    int sy0 = y < 0 ? 0 : y;
    int sy1 = y + h > sh ? sh : y + h;
    if (sx1 > sx0 && sy1 > sy0) {
        usize nbytes = (usize)(sx1 - sx0) * 4;
        for (int dy = sy0; dy < sy1; ++dy) {
            const u32* row = src + (usize)(dy - y) * (usize)w + (usize)(sx0 - x);
            memcpy(surface + (usize)dy * (usize)sw + (usize)sx0, row, nbytes);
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
    serial_printf("[pe] setarg '%s'\n", s ? s : "(null)");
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
// Last image loaded, for the exception handler's stack scan (crash triage).
u64 g_peImageBase = 0;
u64 g_peImageSize = 0;

struct DllProcessScope {
    DllProcessScope() { DllProcessBegin(); }
    ~DllProcessScope() { DllProcessEnd(); }
};

static char g_exeName[64] = "PROGRAM.EXE";

// ---------------------------------------------------------------------------
// Native NovaOS API plus the Win32 compatibility layer in win32.cpp.
// ---------------------------------------------------------------------------
struct ApiEntry {
    const char* name;
    void (*fn)();
};

// Software Vulkan subset (kernel/vk.cpp).
extern "C" {
void vkCreateInstance();
void vkDestroyInstance();
void vkEnumeratePhysicalDevices();
void vkGetPhysicalDeviceProperties();
void vkGetPhysicalDeviceMemoryProperties();
void vkGetPhysicalDeviceQueueFamilyProperties();
void vkCreateDevice();
void vkDestroyDevice();
void vkGetDeviceQueue();
void vkDeviceWaitIdle();
void vkQueueWaitIdle();
void vkCreateBuffer();
void vkDestroyBuffer();
void vkGetBufferMemoryRequirements();
void vkAllocateMemory();
void vkFreeMemory();
void vkBindBufferMemory();
void vkMapMemory();
void vkUnmapMemory();
void vkCreateImage();
void vkDestroyImage();
void vkCreateImageView();
void vkDestroyImageView();
void vkCreateRenderPass();
void vkDestroyRenderPass();
void vkCreateFramebuffer();
void vkDestroyFramebuffer();
void vkCreateShaderModule();
void vkDestroyShaderModule();
void vkCreatePipelineLayout();
void vkDestroyPipelineLayout();
void vkCreateGraphicsPipelines();
void vkDestroyPipeline();
void vkCreateCommandPool();
void vkDestroyCommandPool();
void vkAllocateCommandBuffers();
void vkBeginCommandBuffer();
void vkEndCommandBuffer();
void vkResetCommandBuffer();
void vkCmdBeginRenderPass();
void vkCmdEndRenderPass();
void vkCmdBindPipeline();
void vkCmdBindVertexBuffers();
void vkCmdPushConstants();
void vkCmdSetViewport();
void vkCmdSetScissor();
void vkCmdPipelineBarrier();
void vkCmdDraw();
void vkQueueSubmit();
void vkCreateSemaphore();
void vkCreateFence();
void vkWaitForFences();
void vkResetFences();
void vkDestroySemaphore();
void vkDestroyFence();
void vkUploadImageNova();
void vkCmdBindTextureNova();
}

static const ApiEntry kApi[] = {
    { "nova_print",     reinterpret_cast<void (*)()>(api_print) },
    { "nova_print_int", reinterpret_cast<void (*)()>(api_print_int) },
    { "nova_ticks",     reinterpret_cast<void (*)()>(api_ticks) },
    { "nova_proc_count", reinterpret_cast<void (*)()>(api_proc_count) },
    { "nova_proc_info",  reinterpret_cast<void (*)()>(api_proc_info) },
    { "nova_sys_info",   reinterpret_cast<void (*)()>(api_sys_info) },
    { "nova_alloc",     reinterpret_cast<void (*)()>(api_alloc) },
    { "nova_width",     reinterpret_cast<void (*)()>(api_width) },
    { "nova_height",    reinterpret_cast<void (*)()>(api_height) },
    { "nova_beep",      reinterpret_cast<void (*)()>(api_beep) },
    { "nova_audio_ready", reinterpret_cast<void (*)()>(api_audio_ready) },
    { "nova_audio_rate",  reinterpret_cast<void (*)()>(api_audio_rate) },
    { "nova_audio_play",  reinterpret_cast<void (*)()>(api_audio_play) },
    { "nova_audio_stop",  reinterpret_cast<void (*)()>(api_audio_stop) },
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
    { "nova_nvp_manifest",    reinterpret_cast<void (*)()>(NvpManifest) },
    { "nova_nvp_resource",    reinterpret_cast<void (*)()>(NvpResource) },
    { "nova_nvp_self",        reinterpret_cast<void (*)()>(NvpSelfName) },
    { "glClearColor", reinterpret_cast<void (*)()>(glClearColor) },
    { "glClear", reinterpret_cast<void (*)()>(glClear) },
    { "glViewport", reinterpret_cast<void (*)()>(glViewport) },
    { "glMatrixMode", reinterpret_cast<void (*)()>(glMatrixMode) },
    { "glLoadIdentity", reinterpret_cast<void (*)()>(glLoadIdentity) },
    { "glLoadMatrixf", reinterpret_cast<void (*)()>(glLoadMatrixf) },
    { "glMultMatrixf", reinterpret_cast<void (*)()>(glMultMatrixf) },
    { "glPushMatrix", reinterpret_cast<void (*)()>(glPushMatrix) },
    { "glPopMatrix", reinterpret_cast<void (*)()>(glPopMatrix) },
    { "glTranslatef", reinterpret_cast<void (*)()>(glTranslatef) },
    { "glScalef", reinterpret_cast<void (*)()>(glScalef) },
    { "glRotatef", reinterpret_cast<void (*)()>(glRotatef) },
    { "glFrustum", reinterpret_cast<void (*)()>(glFrustum) },
    { "glOrtho", reinterpret_cast<void (*)()>(glOrtho) },
    { "gluPerspective", reinterpret_cast<void (*)()>(gluPerspective) },
    { "glEnable", reinterpret_cast<void (*)()>(glEnable) },
    { "glDisable", reinterpret_cast<void (*)()>(glDisable) },
    { "glShadeModel", reinterpret_cast<void (*)()>(glShadeModel) },
    { "glLightfv", reinterpret_cast<void (*)()>(glLightfv) },
    { "glColor3f", reinterpret_cast<void (*)()>(glColor3f) },
    { "glColor3ub", reinterpret_cast<void (*)()>(glColor3ub) },
    { "glColor4f", reinterpret_cast<void (*)()>(glColor4f) },
    { "glNormal3f", reinterpret_cast<void (*)()>(glNormal3f) },
    { "glBegin", reinterpret_cast<void (*)()>(glBegin) },
    { "glEnd", reinterpret_cast<void (*)()>(glEnd) },
    { "glVertex3f", reinterpret_cast<void (*)()>(glVertex3f) },
    { "glVertex2f", reinterpret_cast<void (*)()>(glVertex2f) },
    { "glVertex3fv", reinterpret_cast<void (*)()>(glVertex3fv) },
    { "glNormal3fv", reinterpret_cast<void (*)()>(glNormal3fv) },
    { "glColor3fv", reinterpret_cast<void (*)()>(glColor3fv) },
    { "glFinish", reinterpret_cast<void (*)()>(glFinish) },
    { "glFlush", reinterpret_cast<void (*)()>(glFlush) },
    { "nova_gl_dirty_begin", reinterpret_cast<void (*)()>(GlDirtyBegin) },
    { "nova_gl_dirty_all",   reinterpret_cast<void (*)()>(GlDirtyAll) },
    { "nova_gl_dirty_rect",  reinterpret_cast<void (*)()>(GlDirtyRect) },
    { "nova_gl_bind_window",  reinterpret_cast<void (*)()>(GlBindWindow) },
    { "glGenTextures", reinterpret_cast<void (*)()>(glGenTextures) },
    { "glDeleteTextures", reinterpret_cast<void (*)()>(glDeleteTextures) },
    { "glBindTexture", reinterpret_cast<void (*)()>(glBindTexture) },
    { "glTexParameteri", reinterpret_cast<void (*)()>(glTexParameteri) },
    { "glTexImage2D", reinterpret_cast<void (*)()>(glTexImage2D) },
    { "glTexCoord2f", reinterpret_cast<void (*)()>(glTexCoord2f) },
    { "vkCreateInstance", reinterpret_cast<void (*)()>(vkCreateInstance) },
    { "vkDestroyInstance", reinterpret_cast<void (*)()>(vkDestroyInstance) },
    { "vkEnumeratePhysicalDevices", reinterpret_cast<void (*)()>(vkEnumeratePhysicalDevices) },
    { "vkGetPhysicalDeviceProperties", reinterpret_cast<void (*)()>(vkGetPhysicalDeviceProperties) },
    { "vkGetPhysicalDeviceMemoryProperties", reinterpret_cast<void (*)()>(vkGetPhysicalDeviceMemoryProperties) },
    { "vkGetPhysicalDeviceQueueFamilyProperties", reinterpret_cast<void (*)()>(vkGetPhysicalDeviceQueueFamilyProperties) },
    { "vkCreateDevice", reinterpret_cast<void (*)()>(vkCreateDevice) },
    { "vkDestroyDevice", reinterpret_cast<void (*)()>(vkDestroyDevice) },
    { "vkGetDeviceQueue", reinterpret_cast<void (*)()>(vkGetDeviceQueue) },
    { "vkDeviceWaitIdle", reinterpret_cast<void (*)()>(vkDeviceWaitIdle) },
    { "vkQueueWaitIdle", reinterpret_cast<void (*)()>(vkQueueWaitIdle) },
    { "vkCreateBuffer", reinterpret_cast<void (*)()>(vkCreateBuffer) },
    { "vkDestroyBuffer", reinterpret_cast<void (*)()>(vkDestroyBuffer) },
    { "vkGetBufferMemoryRequirements", reinterpret_cast<void (*)()>(vkGetBufferMemoryRequirements) },
    { "vkAllocateMemory", reinterpret_cast<void (*)()>(vkAllocateMemory) },
    { "vkFreeMemory", reinterpret_cast<void (*)()>(vkFreeMemory) },
    { "vkBindBufferMemory", reinterpret_cast<void (*)()>(vkBindBufferMemory) },
    { "vkMapMemory", reinterpret_cast<void (*)()>(vkMapMemory) },
    { "vkUnmapMemory", reinterpret_cast<void (*)()>(vkUnmapMemory) },
    { "vkCreateImage", reinterpret_cast<void (*)()>(vkCreateImage) },
    { "vkDestroyImage", reinterpret_cast<void (*)()>(vkDestroyImage) },
    { "vkCreateImageView", reinterpret_cast<void (*)()>(vkCreateImageView) },
    { "vkDestroyImageView", reinterpret_cast<void (*)()>(vkDestroyImageView) },
    { "vkCreateRenderPass", reinterpret_cast<void (*)()>(vkCreateRenderPass) },
    { "vkDestroyRenderPass", reinterpret_cast<void (*)()>(vkDestroyRenderPass) },
    { "vkCreateFramebuffer", reinterpret_cast<void (*)()>(vkCreateFramebuffer) },
    { "vkDestroyFramebuffer", reinterpret_cast<void (*)()>(vkDestroyFramebuffer) },
    { "vkCreateShaderModule", reinterpret_cast<void (*)()>(vkCreateShaderModule) },
    { "vkDestroyShaderModule", reinterpret_cast<void (*)()>(vkDestroyShaderModule) },
    { "vkCreatePipelineLayout", reinterpret_cast<void (*)()>(vkCreatePipelineLayout) },
    { "vkDestroyPipelineLayout", reinterpret_cast<void (*)()>(vkDestroyPipelineLayout) },
    { "vkCreateGraphicsPipelines", reinterpret_cast<void (*)()>(vkCreateGraphicsPipelines) },
    { "vkDestroyPipeline", reinterpret_cast<void (*)()>(vkDestroyPipeline) },
    { "vkCreateCommandPool", reinterpret_cast<void (*)()>(vkCreateCommandPool) },
    { "vkDestroyCommandPool", reinterpret_cast<void (*)()>(vkDestroyCommandPool) },
    { "vkAllocateCommandBuffers", reinterpret_cast<void (*)()>(vkAllocateCommandBuffers) },
    { "vkBeginCommandBuffer", reinterpret_cast<void (*)()>(vkBeginCommandBuffer) },
    { "vkEndCommandBuffer", reinterpret_cast<void (*)()>(vkEndCommandBuffer) },
    { "vkResetCommandBuffer", reinterpret_cast<void (*)()>(vkResetCommandBuffer) },
    { "vkCmdBeginRenderPass", reinterpret_cast<void (*)()>(vkCmdBeginRenderPass) },
    { "vkCmdEndRenderPass", reinterpret_cast<void (*)()>(vkCmdEndRenderPass) },
    { "vkCmdBindPipeline", reinterpret_cast<void (*)()>(vkCmdBindPipeline) },
    { "vkCmdBindVertexBuffers", reinterpret_cast<void (*)()>(vkCmdBindVertexBuffers) },
    { "vkCmdPushConstants", reinterpret_cast<void (*)()>(vkCmdPushConstants) },
    { "vkCmdSetViewport", reinterpret_cast<void (*)()>(vkCmdSetViewport) },
    { "vkCmdSetScissor", reinterpret_cast<void (*)()>(vkCmdSetScissor) },
    { "vkCmdPipelineBarrier", reinterpret_cast<void (*)()>(vkCmdPipelineBarrier) },
    { "vkCmdDraw", reinterpret_cast<void (*)()>(vkCmdDraw) },
    { "vkQueueSubmit", reinterpret_cast<void (*)()>(vkQueueSubmit) },
    { "vkCreateSemaphore", reinterpret_cast<void (*)()>(vkCreateSemaphore) },
    { "vkCreateFence", reinterpret_cast<void (*)()>(vkCreateFence) },
    { "vkWaitForFences", reinterpret_cast<void (*)()>(vkWaitForFences) },
    { "vkResetFences", reinterpret_cast<void (*)()>(vkResetFences) },
    { "vkDestroySemaphore", reinterpret_cast<void (*)()>(vkDestroySemaphore) },
    { "vkDestroyFence", reinterpret_cast<void (*)()>(vkDestroyFence) },
    { "vkUploadImageNova", reinterpret_cast<void (*)()>(vkUploadImageNova) },
    { "vkCmdBindTextureNova", reinterpret_cast<void (*)()>(vkCmdBindTextureNova) },
    { "nova_vk_bind_window", reinterpret_cast<void (*)()>(VkBindWindow) },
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

int PeRunImage(const u8* file, usize got, const char* path)
{
    // Snapshot the launch argument: NVP/DLL setup below may run guest code that
    // touches the shared slot before the guest's command line is composed.
    char launchArg[64];
    {
        const char* src = PeGetArg();
        usize n = 0;
        for (; src && src[n] && n + 1 < sizeof(launchArg); ++n) launchArg[n] = src[n];
        launchArg[n] = 0;
    }
    serial_printf("[pe] entry arg='%s' snap='%s'\n", PeGetArg(), launchArg);
    DllProcessScope dllScope;

    // Expose the bare file name as the command line / image name.
    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/')
            base = p + 1;
    copy_cstr(g_exeName, sizeof(g_exeName), base);

    // Import failures inside a guest are otherwise opaque ("No module named
    // ..."), so the shell exposes `fstrace N` to log the shim's answers.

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
    if (sizeOfImage == 0 || sizeOfImage > 512 * 1024 * 1024) {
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
    g_peImageBase = (u64)(usize)img;
    g_peImageSize = sizeOfImage;
    DllSetMain(g_exeName, img, sizeOfImage);

    // Copy headers (some images read them at runtime).
    u32 hdr = sizeOfHdrs < got ? sizeOfHdrs : (u32)got;
    if (hdr > sizeOfImage)
        hdr = sizeOfImage;
    memcpy(img, file, hdr);

    // Rust/mingw-style images can carry a .tls section without a TLS data
    // directory (no CRT `_tls_used`).  Remember the section while mapping so it
    // can be registered from its headers alone.
    u32 tlsSecVa = 0, tlsSecInit = 0, tlsSecZero = 0;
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
        if (s[0] == '.' && s[1] == 't' && s[2] == 'l' && s[3] == 's' && s[4] == 0) {
            tlsSecVa = vaddr;
            tlsSecInit = rsize < vsize ? rsize : vsize;
            tlsSecZero = vsize > tlsSecInit ? vsize - tlsSecInit : 0;
        }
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
        u32 relocApplied = 0;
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
                    ++relocApplied;
                } else if (type == 3) {    // IMAGE_REL_BASED_HIGHLOW
                    if (at + 4 > sizeOfImage)
                        continue;
                    u32 v = r32(img + at);
                    v = (u32)((i64)v + delta);
                    memcpy(img + at, &v, 4);
                    ++relocApplied;
                }
            }
            p += blockSize;
        }
        ShellPrint("[reloc] size=%u applied=%u delta=%llx\n", relocSize,
                   relocApplied, (unsigned long long)delta);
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
                if (at + 8 > sizeOfImage || iat + 8 > sizeOfImage) {
                    if (i == 0) serial_printf("[imp] bounds break j=%u at=%llx iat=%llx\n", (u32)j,
                                              (unsigned long long)at, (unsigned long long)iat);
                    break;
                }
                u64 thunk = r64(img + at);
                if (!thunk) {
                    if (i == 0) serial_printf("[imp] zero thunk j=%u at=%llx\n", (u32)j, (unsigned long long)at);
                    break;
                }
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
                if (nrva + 2 >= sizeOfImage) {
                    if (i == 0) serial_printf("[imp] bad nrva j=%u thunk=%llx\n", (u32)j, (unsigned long long)thunk);
                    break;
                }
                const char* fname = (const char*)img + nrva + 2;   // skip Hint
                char fnName[96];
                copy_cstr(fnName, sizeof(fnName), fname);
                u64 target = DllResolveExport(dll, fnName);
                if (i == 0 && (j < 3 || j % 20 == 0))
                    serial_printf("[imp] %s j=%u name=%s target=%p\n", dll, (u32)j, fnName, (void*)(usize)target);
                if (fnName[0]=='S' && strcmp(fnName, "SetLastError") == 0)
                    serial_printf("[imp] %s!SetLastError iat=%p -> %p\n", dll,
                                  (void*)(usize)(img + iat), (void*)(usize)target);
                if (!target) {
                    // Full upstream apps import Win32 APIs NovaOS doesn't
                    // implement (printing, WinRT, DirectWrite, cryptography).
                    // Bind those to a harmless stub so the app can start;
                    // the NovaOS window/GPU paths use the APIs it does provide.
                    target = (u64)(usize)&w_ordinalStub;
                }
                memcpy(img + iat, &target, 8);
            }
        }
    }

    if (!tlsStartRva && tlsSecVa) {
        tlsStartRva = tlsSecVa;
        tlsEndRva   = tlsSecVa + tlsSecInit;
        tlsZero     = tlsSecZero;
    }
    if (tlsIndexRva || tlsStartRva) {
        TlsResetImages();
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
    Win32SetHooks(api_write_n, api_exit);
    Win32BeginRun(g_exeName, img, launchArg);
    if (pe_setjmp(g_jmp) == 0)
        entry();
    if (g_outLen)
        api_flush_line();
    ShellPrint("run: '%s' returned (code %d)\n", path, g_exitCode);
    return 0;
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

    const char* base = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/')
            base = p + 1;

    usize fileSize = FsFileSize(path);
    if (!fileSize) {
        ShellPrint("run: '%s' not found or empty\n", path);
        return -1;
    }
    if (fileSize > 768ULL * 1024 * 1024) {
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
    return PeRunImage(file, got, path);
}
