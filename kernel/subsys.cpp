#include "subsys.h"
#include "dll.h"
#include "mod.h"
#include "gpu.h"
#include "wm.h"
#include "serial.h"
#include "heap.h"
#include "icons.h"
#include "gl.h"
#include "format.h"

// Shared ABI with the DLLs (struct layout must be identical).  Types-only
// header: no forwarding stubs, no extern g_api (we own the kernel-side table).
#include "../programs/dllcommon/nova_api_types.h"

// The real kernel function table injected into every subsystem DLL.  All the
// subsystem sources are compiled unchanged, so the DLL rendering path is the
// exact same code the static kernel uses — Lume pixels are identical.
static NovaApi g_api;
static void* g_ui = nullptr;
static void* g_gl = nullptr;
static void* g_vk = nullptr;
static bool  g_ready = false;

static void fill_api()
{
    memset(&g_api, 0, sizeof(g_api));
    g_api.GpuColor              = GpuColor;
    g_api.GpuDrawLine           = GpuDrawLine;
    g_api.GpuFillRect           = GpuFillRect;
    g_api.GpuFillRectAlpha      = GpuFillRectAlpha;
    g_api.GpuFillRoundRect      = GpuFillRoundRect;
    g_api.GpuFillRoundRectAlpha = GpuFillRoundRectAlpha;
    g_api.GpuDrawRoundRectAlpha = GpuDrawRoundRectAlpha;
    g_api.GpuFillCircle         = GpuFillCircle;
    g_api.GpuTopHighlight       = GpuTopHighlight;
    g_api.GpuGlassPanel         = GpuGlassPanel;
    g_api.GpuDrawText           = GpuDrawText;
    g_api.GpuTextWidth          = GpuTextWidth;
    g_api.GpuTextHeight         = GpuTextHeight;
    g_api.WmAppSurface          = WmAppSurface;
    g_api.serial_printf         = serial_printf;
    g_api.kmalloc               = kmalloc;
    g_api.IconDraw              = IconDraw;
    // GL bridges (VK.DLL -> GL.DLL exports) are filled after GL.DLL loads.
    g_api.NovaGpuAlloc          = nullptr;   // filled from GL.DLL
}

static void bind_gl_bridges()
{
    if (!g_gl) return;
    g_api.GlBindWindowBridge      = (void(*)(int))DllGetProc(g_gl, "GlBindWindow");
    g_api.GlSetWholeTransformBridge = (void(*)(bool))DllGetProc(g_gl, "GlSetWholeTransform");
    g_api.glClearColorBridge      = (void(*)(float,float,float,float))DllGetProc(g_gl, "glClearColor");
    g_api.glClearBridge           = (void(*)(unsigned))DllGetProc(g_gl, "glClear");
    g_api.glViewportBridge        = (void(*)(int,int,int,int))DllGetProc(g_gl, "glViewport");
    g_api.glEnableBridge          = (void(*)(unsigned))DllGetProc(g_gl, "glEnable");
    g_api.glDisableBridge         = (void(*)(unsigned))DllGetProc(g_gl, "glDisable");
    g_api.glMatrixModeBridge      = (void(*)(unsigned))DllGetProc(g_gl, "glMatrixMode");
    g_api.glLoadIdentityBridge    = (void(*)())DllGetProc(g_gl, "glLoadIdentity");
    g_api.glLoadMatrixfBridge     = (void(*)(const float*))DllGetProc(g_gl, "glLoadMatrixf");
    g_api.glBeginBridge           = (void(*)(unsigned))DllGetProc(g_gl, "glBegin");
    g_api.glEndBridge             = (void(*)())DllGetProc(g_gl, "glEnd");
    g_api.glVertex3fBridge        = (void(*)(float,float,float))DllGetProc(g_gl, "glVertex3f");
    g_api.glColor4fBridge         = (void(*)(float,float,float,float))DllGetProc(g_gl, "glColor4f");
    g_api.glTexCoord2fBridge      = (void(*)(float,float))DllGetProc(g_gl, "glTexCoord2f");
    g_api.glGenTexturesBridge     = (void(*)(int,unsigned*))DllGetProc(g_gl, "glGenTextures");
    g_api.glBindTextureBridge     = (void(*)(unsigned,unsigned))DllGetProc(g_gl, "glBindTexture");
    g_api.glTexImage2DBridge      = (void(*)(unsigned,int,int,int,int,int,unsigned,unsigned,const void*))DllGetProc(g_gl, "glTexImage2D");
    g_api.glFlushBridge           = (void(*)())DllGetProc(g_gl, "glFlush");
    g_api.NovaGpuAlloc            = (void*(*)(u64))DllGetProc(g_gl, "NovaGpuAlloc");
}

// Load one DLL and hand it the API table.  Returns its module handle.
static void* load_one(const char* file, const char* modname)
{
    void* h = DllLoad(file);
    if (!h) {
        serial_printf("SUBSYS: load '%s' failed\n", file);
        return nullptr;
    }
    typedef int (*InitFn)(void*);
    InitFn init = (InitFn)DllGetProc(h, "nova_mod_init");
    if (init && init(&g_api) != 0)
        serial_printf("SUBSYS: '%s' nova_mod_init failed\n", file);
    // Register in the NOVAOS module registry for `mod` / crash attribution.
    int slot = NvaModRegisterCore(modname, (u64)(usize)h, 0);
    (void)slot;
    serial_printf("SUBSYS: %s -> module '%s' base=%p\n", file, modname, h);
    return h;
}

bool SubsysInit()
{
    if (g_ready) return true;
    fill_api();
    g_ui = load_one("UI.DLL", "UI");
    g_gl = load_one("GL.DLL", "GL");
    bind_gl_bridges();               // GL exports must be ready before VK init
    g_vk = load_one("VK.DLL", "VK");
    g_ready = (g_ui && g_gl && g_vk);
    serial_printf("SUBSYS: UI/GL/VK DLLs %s\n", g_ready ? "ready" : "PARTIAL");
    return g_ready;
}

void* SubsysHandle(const char* name)
{
    if (!name) return nullptr;
    if (strcmp(name, "UI") == 0) return g_ui;
    if (strcmp(name, "GL") == 0) return g_gl;
    if (strcmp(name, "VK") == 0) return g_vk;
    return nullptr;
}

void* SubsysProc(const char* name, const char* func)
{
    void* h = SubsysHandle(name);
    return h ? DllGetProc(h, func) : nullptr;
}

bool SubsysReady() { return g_ready; }
int SubsysLoadedCount() { return (g_ui?1:0) + (g_gl?1:0) + (g_vk?1:0); }

void SubsysInfo(char* out, usize cap)
{
    char line[160];
    usize o = 0;
    auto add = [&](const char* s){ for (usize i=0; s[i]&&o+1<cap; ++i) out[o++]=s[i]; };
    format(line, sizeof(line), "Subsystem DLLs: %d/3 ready\n", SubsysLoadedCount()); add(line);
    const char* names[] = {"UI.DLL","GL.DLL","VK.DLL"};
    void* hs[] = {g_ui,g_gl,g_vk};
    for (int i=0;i<3;++i) {
        format(line, sizeof(line), "  %-8s %s base=%p\n", names[i], hs[i]?"loaded":"MISSING", hs[i]);
        add(line);
    }
    out[o]=0;
}
