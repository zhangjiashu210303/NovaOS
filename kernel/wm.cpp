#include "wm.h"
#include "gpu.h"
#include "heap.h"
#include "serial.h"
#include "glass.h"
#include "ui.h"

// ---------------------------------------------------------------------------
// NovaOS window manager.
//
// The reference desktop uses a centred taskbar and dark, square title bars
// with thin glyph buttons.  Windows themselves use a small corner radius, so
// the shell can keep a fast rectangular clip for content while the frame is
// drawn with the round-rect helpers.
// ---------------------------------------------------------------------------

extern "C" {
    extern const u16 g_wallpaper[];         // kernel/wallpaper.asm
    extern const u32 g_wallpaper888[];      // kernel/wallpaper888.asm
}

static WmWindow g_windows[WM_MAX_WINDOWS];
static int g_screenW = 1920, g_screenH = 1080;
static int g_zCounter = 0;
static int g_defaultZ[WM_KIND_COUNT] = { 10, 11, 12, 13, 14, 15, 16, 17 };
static bool g_everOpened[WM_KIND_COUNT];    // tracks first-open for tip badges
static int  g_snapTarget = 0;                // 0 none, 1 left, 2 right, 3 max

struct AppSurface {
    bool used;
    bool dirty;                 // app called nova_win_present(); needs one redraw
    int  win;
    int  w, h;
    u32* pixels;
    AppDrawFn  draw;
    AppKeyFn   key;
    AppMouseFn mouse;
};
static AppSurface g_surfaces[WM_MAX_WINDOWS];

static const int WP_W = 1920, WP_H = 1080;
static WmContentClickFn g_contentClick = nullptr;
static AppSurface* surface_for_win(int index);   // defined below

void WmSetContentClick(WmContentClickFn fn) { g_contentClick = fn; }

enum DragMode { DRAG_NONE, DRAG_MOVE, DRAG_SIZE };
static DragMode g_drag = DRAG_NONE;
static int g_dragWin = -1;
static int g_dragStartX = 0, g_dragStartY = 0;
static int g_origX = 0, g_origY = 0, g_origW = 0, g_origH = 0;
static int g_edges = 0;                     // 1 left, 2 right, 4 top, 8 bottom

int WmTaskbarHeight() { return g_screenW < 1440 ? 62 : 84; }
int WmTitleHeight()   { return g_screenW < 1440 ? 32 : 44; }

static bool usable(const WmWindow& w) { return w.used && !w.minimized; }
static int button_width()  { return WmTitleHeight(); }
static int button_gap()    { return 0; }   // Win11 packs them edge to edge

// Hit-test helpers: callers set g_hitMouseX before using button_at().
static int g_hitMouseX = 0;
static inline bool mx_in_range(int bx, int bw)
{
    return g_hitMouseX >= bx && g_hitMouseX < bx + bw;
}

static int button_at(int wx, int ww, int my, int titleY)
{
    if (my < titleY || my >= titleY + WmTitleHeight())
        return -1;
    int bw = button_width(), gap = button_gap();
    int right = wx + ww;
    for (int i = 0; i < 3; ++i) {
        int bx = right - (3 - i) * bw - (2 - i) * gap;
        if (my >= titleY + 4 && my < titleY + WmTitleHeight() - 4 &&
            mx_in_range(bx, bw))
            return i;                       // 0 minimise, 1 maximise, 2 close
    }
    return -1;
}

static int edge_at(const WmWindow& w, int mx, int my)
{
    const int E = g_screenW < 1440 ? 6 : 8;
    int e = 0;
    if (mx >= w.x && mx < w.x + E) e |= 1;
    if (mx >= w.x + w.w - E && mx < w.x + w.w) e |= 2;
    if (my >= w.y && my < w.y + E) e |= 4;
    if (my >= w.y + w.h - E && my < w.y + w.h) e |= 8;
    return e;
}

static bool point_in(const WmWindow& w, int mx, int my)
{
    return mx >= w.x && mx < w.x + w.w && my >= w.y && my < w.y + w.h;
}

void WmInit(int screenW, int screenH)
{
    g_screenW = screenW;
    g_screenH = screenH;
    memset(g_windows, 0, sizeof(g_windows));
    memset(g_surfaces, 0, sizeof(g_surfaces));
    g_zCounter = 0;

    int barH = WmTaskbarHeight();
    int th = WmTitleHeight();
    int w = screenW, h = screenH - barH;
    // A centred, slightly staggered cascade like a normal desktop session.
    int mw = w < 1440 ? w - 40 : (w * 3) / 5;
    int mh = h < 800 ? h - 40 : (h * 3) / 4;
    if (mw < 320) mw = 320;
    if (mh < 240) mh = 240;
    int cx = (w - mw) / 2, cy = (h - mh) / 2;
    for (int k = 0; k < 4; ++k) {
        int idx = WmCreate(k, k == 0 ? "nova-shell" :
                              k == 1 ? "3D renderer" :
                              k == 2 ? "system monitor" : "nova browser",
                           cx - 24 + k * 12, cy - 18 + k * 10, mw, mh);
        (void)idx;
    }
    // Wi-Fi settings gets a smaller, centred window.
    int ww = g_screenW < 1440 ? 420 : 560;
    int wh = g_screenW < 1440 ? 360 : 460;
    WmCreate(WM_WIFI, "Wi-Fi settings", (g_screenW - ww) / 2,
             (g_screenH - barH - wh) / 2, ww, wh);
    // Explorer-sized window, matching the dark Windows 11 reference.
    int fw = g_screenW < 1440 ? g_screenW - 48 : (g_screenW * 3) / 4;
    int fh = g_screenH < 800 ? g_screenH - barH - 48 : (g_screenH - barH) * 3 / 4;
    if (fw < 640) fw = 640;
    if (fh < 420) fh = 420;
    WmCreate(WM_FILES, "文件资源管理器", (g_screenW - fw) / 2,
             (g_screenH - barH - fh) / 2, fw, fh);
    // Settings window, sized like the reference Settings app.
    int sw = g_screenW < 1440 ? g_screenW - 80 : (g_screenW * 2) / 3;
    int sh = g_screenH < 800 ? g_screenH - barH - 60 : (g_screenH - barH) * 4 / 5;
    if (sw < 560) sw = 560;
    if (sh < 400) sh = 400;
    WmCreate(WM_SETTINGS, "设置", (g_screenW - sw) / 2,
             (g_screenH - barH - sh) / 2, sw, sh);
    // Built-in media player (ffmpeg / ffplay front end).
    int mediaW = g_screenW < 1440 ? 520 : 640;
    int mediaH = g_screenH < 800 ? 360 : 440;
    if (mediaW > g_screenW - 40) mediaW = g_screenW - 40;
    if (mediaH > g_screenH - barH - 40) mediaH = g_screenH - barH - 40;
    WmCreate(WM_MEDIA, "Media Player", (g_screenW - mediaW) / 2,
             (g_screenH - barH - mediaH) / 2, mediaW, mediaH);
    // Only the terminal starts visible; the other views open from the bar.
    for (int k = 1; k < WM_KIND_COUNT; ++k) {
        if (k == WM_APP) continue;
        int idx = WmIndexByKind(k);
        if (idx >= 0) g_windows[idx].minimized = true;
    }
    for (int k = 0; k < WM_KIND_COUNT; ++k) g_everOpened[k] = true;
    WmFocus(WmIndexByKind(WM_TERMINAL));
}

int WmCreate(int kind, const char* title, int x, int y, int w, int h)
{
    for (int i = 0; i < WM_MAX_WINDOWS; ++i) {
        if (g_windows[i].used)
            continue;
        WmWindow& win = g_windows[i];
        memset(&win, 0, sizeof(win));
        win.used = true;
        win.kind = kind;
        win.x = x; win.y = y; win.w = w; win.h = h;
        win.rx = x; win.ry = y; win.rw = w; win.rh = h;
        strncpy(win.title, title ? title : "window", sizeof(win.title) - 1);
        win.z = ++g_zCounter;
        return i;
    }
    return -1;
}

void WmOpen(int kind)
{
    int idx = WmIndexByKind(kind);
    if (idx < 0) {
        int barH = WmTaskbarHeight();
        int w = g_screenW < 1440 ? g_screenW - 40 : (g_screenW * 3) / 5;
        int h = (g_screenH - barH) * 3 / 4;
        WmCreate(kind, "nova window", (g_screenW - w) / 2,
                 (g_screenH - barH - h) / 2, w, h);
        idx = WmIndexByKind(kind);
    }
    if (idx >= 0) {
        g_windows[idx].minimized = false;
        if (kind >= 0 && kind < WM_KIND_COUNT) g_everOpened[kind] = true;
        WmFocus(idx);
    }
}

void WmClose(int kind)
{
    int idx = WmIndexByKind(kind);
    if (idx >= 0)
        g_windows[idx].minimized = true;
}

void WmFocus(int index)
{
    if (index < 0 || index >= WM_MAX_WINDOWS || !g_windows[index].used)
        return;
    g_windows[index].z = ++g_zCounter;
}

int WmFront()
{
    int best = -1;
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (usable(g_windows[i]) && (best < 0 || g_windows[i].z > g_windows[best].z))
            best = i;
    return best;
}

int WmIndexByKind(int kind)
{
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_windows[i].used && g_windows[i].kind == kind)
            return i;
    return -1;
}

WmWindow* WmAt(int index)
{
    return (index >= 0 && index < WM_MAX_WINDOWS) ? &g_windows[index] : nullptr;
}

int WmCount()
{
    int n = 0;
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_windows[i].used) ++n;
    return n;
}

static void minimise_window(int idx)
{
    if (idx < 0) return;
    g_windows[idx].minimized = true;
    int front = WmFront();
    if (front >= 0) WmFocus(front);
}

static void toggle_maximise(int idx)
{
    if (idx < 0) return;
    WmWindow& w = g_windows[idx];
    if (w.maximized) {
        w.x = w.rx; w.y = w.ry; w.w = w.rw; w.h = w.rh;
        w.maximized = false;
    } else {
        w.rx = w.x; w.ry = w.y; w.rw = w.w; w.rh = w.h;
        w.x = 0; w.y = 0;
        w.w = g_screenW; w.h = g_screenH - WmTaskbarHeight();
        w.maximized = true;
    }
}

static void close_window(int idx)
{
    if (idx < 0) return;
    if (g_windows[idx].kind == WM_APP)
        WmAppClose(idx);
    else
        g_windows[idx].minimized = true;
    int front = WmFront();
    if (front >= 0) WmFocus(front);
}

// ---------------------------------------------------------------------------
// Snap assist.  Dragging a window to the left/right edge reserves half the
// work area; dragging it to the top maximises.  The same target drives a
// translucent preview so the drop result is obvious before releasing.
// ---------------------------------------------------------------------------
static int snap_at(int mx, int my)
{
    const int edge = g_screenW < 1440 ? 10 : 14;
    const int workH = g_screenH - WmTaskbarHeight();
    if (my <= edge) return 3;                        // top -> maximise
    if (mx <= edge) return 1;                        // left half
    if (mx >= g_screenW - edge) return 2;            // right half
    (void)workH;
    return 0;
}

static void apply_snap(int idx, int target)
{
    if (idx < 0 || idx >= WM_MAX_WINDOWS) return;
    WmWindow& w = g_windows[idx];
    int workH = g_screenH - WmTaskbarHeight();
    if (target == 3) {
        if (!w.maximized) toggle_maximise(idx);
        return;
    }
    if (w.maximized) {                               // restore geometry first
        w.x = w.rx; w.y = w.ry; w.w = w.rw; w.h = w.rh;
        w.maximized = false;
    }
    int half = g_screenW / 2;
    w.x = (target == 1) ? 0 : half;
    w.y = 0;
    w.w = (target == 1) ? half : g_screenW - half;
    w.h = workH;
}

int WmSnapTarget() { return g_snapTarget; }

void WmDrawSnapPreview()
{
    if (!g_snapTarget) return;
    int workH = g_screenH - WmTaskbarHeight();
    int x, y, w, h;
    if (g_snapTarget == 3) { x = 0; y = 0; w = g_screenW; h = workH; }
    else if (g_snapTarget == 1) { x = 0; y = 0; w = g_screenW / 2; h = workH; }
    else { x = g_screenW / 2; y = 0; w = g_screenW - g_screenW / 2; h = workH; }
    GpuFillRectAlpha(x + 4, y + 4, w - 8, h - 8, GpuColor(120, 190, 235), 48);
    GpuDrawRect(x + 4, y + 4, w - 8, h - 8, GpuColor(150, 215, 255), 2);
}

bool WmNeverOpened(int kind)
{
    return kind >= 0 && kind < WM_KIND_COUNT && !g_everOpened[kind];
}

void WmShowDesktop()
{
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_windows[i].used) g_windows[i].minimized = true;
    g_snapTarget = 0;
}

bool WmClientRect(int kind, int* x, int* y, int* w, int* h)
{
    int idx = WmIndexByKind(kind);
    if (idx < 0) return false;
    WmWindow& win = g_windows[idx];
    int radius = g_screenW < 1440 ? 8 : 12;
    int inset = radius - 2;
    if (x) *x = win.x + inset;
    if (y) *y = win.y + WmTitleHeight();
    if (w) *w = win.w - 2 * inset;
    if (h) *h = win.h - WmTitleHeight() - inset;
    return true;
}

bool WmMouse(int mx, int my, u8 buttons, u8 prevButtons)
{
    bool down = (buttons & 1) && !(prevButtons & 1);
    bool held = (buttons & 1) != 0;
    bool up = !(buttons & 1) && (prevButtons & 1);
    bool changed = false;

    if (up && g_drag != DRAG_NONE) {
        if (g_drag == DRAG_MOVE && g_dragWin >= 0 && g_snapTarget)
            apply_snap(g_dragWin, g_snapTarget);
        g_snapTarget = 0;
        g_drag = DRAG_NONE;
        g_dragWin = -1;
        changed = true;
    }

    if (held && g_drag == DRAG_MOVE && g_dragWin >= 0) {
        g_snapTarget = snap_at(mx, my);
        WmWindow& w = g_windows[g_dragWin];
        if (!w.maximized) {
            int nx = g_origX + mx - g_dragStartX;
            int ny = g_origY + my - g_dragStartY;
            if (nx < -w.w + 80) nx = -w.w + 80;
            if (nx > g_screenW - 80) nx = g_screenW - 80;
            if (ny < 0) ny = 0;
            if (ny > g_screenH - WmTaskbarHeight() - WmTitleHeight())
                ny = g_screenH - WmTaskbarHeight() - WmTitleHeight();
            if (nx != w.x || ny != w.y) {
                w.x = nx; w.y = ny; changed = true;
            }
        }
        return changed;
    }

    if (held && g_drag == DRAG_SIZE && g_dragWin >= 0) {
        WmWindow& w = g_windows[g_dragWin];
        int dx = mx - g_dragStartX, dy = my - g_dragStartY;
        int nx = g_origX, ny = g_origY, nw = g_origW, nh = g_origH;
        if (g_edges & 1) { nx = g_origX + dx; nw = g_origW - dx; }
        if (g_edges & 2) { nw = g_origW + dx; }
        if (g_edges & 4) { ny = g_origY + dy; nh = g_origH - dy; }
        if (g_edges & 8) { nh = g_origH + dy; }
        if (nw < 260) { if (g_edges & 1) nx = g_origX + g_origW - 260; nw = 260; }
        if (nh < 180) { if (g_edges & 4) ny = g_origY + g_origH - 180; nh = 180; }
        if (nx < 0) { nw += nx; nx = 0; }
        if (ny < 0) { nh += ny; ny = 0; }
        if (nx + nw > g_screenW) nw = g_screenW - nx;
        if (ny + nh > g_screenH - WmTaskbarHeight())
            nh = g_screenH - WmTaskbarHeight() - ny;
        if (nx != w.x || ny != w.y || nw != w.w || nh != w.h) {
            w.x = nx; w.y = ny; w.w = nw; w.h = nh; changed = true;
        }
        return changed;
    }

    if (!down)
        return false;

    // Front-to-back hit test.
    for (int z = g_zCounter; z >= 0; --z) {
        for (int i = 0; i < WM_MAX_WINDOWS; ++i) {
            if (!usable(g_windows[i]) || g_windows[i].z != z)
                continue;
            WmWindow& w = g_windows[i];
            if (!point_in(w, mx, my))
                continue;
            g_hitMouseX = mx;
            int btn = button_at(w.x, w.w, my, w.y);
            if (btn >= 0) {
                if (btn == 0) minimise_window(i);
                else if (btn == 1) toggle_maximise(i);
                else close_window(i);
                return true;
            }
            WmFocus(i);
            if (my >= w.y + WmTitleHeight() && g_contentClick)
                g_contentClick(w.kind, mx, my);
            if (!w.maximized) {
                int e = edge_at(w, mx, my);
                if (e) {
                    g_drag = DRAG_SIZE; g_edges = e;
                } else if (my < w.y + WmTitleHeight()) {
                    g_drag = DRAG_MOVE; g_edges = 0;
                }
            } else if (my < w.y + WmTitleHeight()) {
                g_drag = DRAG_MOVE; g_edges = 0;
            }
            if (g_drag != DRAG_NONE) {
                g_dragWin = i;
                g_dragStartX = mx; g_dragStartY = my;
                g_origX = w.x; g_origY = w.y; g_origW = w.w; g_origH = w.h;
            }
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

static void top_round(int x, int y, int w, int h, int r, u32 col)
{
    GpuFillRect(x + r, y, w - 2 * r, h, col);
    GpuFillRect(x, y + r, r, h - r, col);
    GpuFillRect(x + w - r, y + r, r, h - r, col);
    GpuFillCircle(x + r, y + r, r, col);
    GpuFillCircle(x + w - r - 1, y + r, r, col);
}

// Windows 11 caption glyphs: 10x10, one-pixel strokes, optically centred.
static void glyph_min(int x, int y, int bw, u32 col)
{
    int cy = y + WmTitleHeight() / 2;
    GpuFillRect(x + bw / 2 - 5, cy, 10, 1, col);
}

static void glyph_max(int x, int y, int bw, u32 col)
{
    int cy = y + WmTitleHeight() / 2;
    GpuDrawRect(x + bw / 2 - 5, cy - 5, 10, 10, col, 1);
}

static void glyph_restore(int x, int y, int bw, u32 col)
{
    int cy = y + WmTitleHeight() / 2;
    int x0 = x + bw / 2 - 5;
    // Back pane (top-right), then the front pane overlapping it.
    GpuFillRect(x0 + 3, cy - 5, 7, 1, col);
    GpuFillRect(x0 + 9, cy - 5, 1, 7, col);
    GpuDrawRect(x0, cy - 2, 8, 8, col, 1);
}

static void glyph_close(int x, int y, int bw, u32 col)
{
    int cy = y + WmTitleHeight() / 2;
    int x0 = x + bw / 2 - 5;
    GpuDrawLine(x0, cy - 5, x0 + 9, cy + 4, col);
    GpuDrawLine(x0 + 9, cy - 5, x0, cy + 4, col);
}

// Small kind-specific glyph drawn at the left edge of the title bar.
void WmTitleGlyph(int kind, int x, int y, int size, u32 col)
{
    int cx = x + size / 2, cy = y + size / 2, r = size / 3;
    switch (kind) {
    case WM_TERMINAL:
        GpuDrawRect(x + 2, y + 2, size - 4, size - 4, col, 1);
        GpuDrawLine(cx - r + 1, cy - r / 2, cx, cy, col);
        GpuDrawLine(cx, cy, cx - r + 1, cy + r / 2, col);
        GpuDrawLine(cx + 1, cy + r / 2, cx + r, cy + r / 2, col);
        break;
    case WM_FILES:
        GpuFillRect(x + 2, cy - r / 2, size - 4, r + 2, col);
        GpuFillRect(x + 2, cy - r / 2 - 2, size / 2, 3, col);
        break;
    case WM_BROWSER:
        GpuFillCircle(cx, cy, r, col);
        GpuDrawLine(cx - r, cy, cx + r, cy, GpuColor(32, 32, 32));
        GpuDrawLine(cx, cy - r, cx, cy + r, GpuColor(32, 32, 32));
        break;
    case WM_WIFI:
        for (int b = 0; b < 3; ++b)
            GpuFillRect(cx - r, cy + r - 2 - b * 3, 2 + b * 3, 2, col);
        GpuFillCircle(cx, cy + r, 2, col);
        break;
    case WM_SETTINGS:
        GpuFillCircle(cx, cy, r - 1, col);
        GpuFillCircle(cx, cy, r / 2, GpuColor(32, 32, 32));
        for (int a = 0; a < 4; ++a) {
            int ox = (a & 1) ? r : -r, oy = (a & 2) ? r : -r;
            GpuFillRect(cx + ox - 1, cy + oy - 1, 3, 3, col);
        }
        break;
    case WM_SYSTEM:
        GpuDrawLine(cx - r, cy + r / 2, cx, cy - r, col);
        GpuDrawLine(cx, cy - r, cx + r, cy + r / 2, col);
        break;
    case WM_3D:
        GpuDrawRect(cx - r, cy - r, r * 2, r * 2, col, 1);
        GpuDrawLine(cx - r, cy - r, cx - r / 2, cy - r - 2, col);
        GpuDrawLine(cx + r, cy - r, cx + r / 2, cy - r - 2, col);
        break;
    case WM_MEDIA:
        GpuFillCircle(cx - r / 2, cy + r / 2, r / 2, col);
        GpuFillRect(cx - r / 2, cy - r, 2, r + 2, col);
        GpuDrawLine(cx - r / 2, cy - r, cx + r, cy - r + 2, col);
        break;
    default:
        GpuFillCircle(cx, cy, r - 1, col);
        break;
    }
}

void WmDrawAll(int mx, int my, WmPaintFn paint)
{
    for (int z = 0; z <= g_zCounter; ++z) {
        for (int i = 0; i < WM_MAX_WINDOWS; ++i) {
            if (!usable(g_windows[i]) || g_windows[i].z != z)
                continue;
            WmWindow& w = g_windows[i];
            int th = WmTitleHeight();
            int radius = g_screenW < 1440 ? 14 : 20;
            const UiTheme& t = uiTheme();
            bool focused = (WmFront() == i);

            // Frosted window shell: a soft layered drop shadow (no hard black
            // slab), then a light glass body that actually lets the wallpaper
            // read through, a bright hairline and a specular top edge.
            GpuFillRoundRectAlpha(w.x + 3, w.y + 8, w.w, w.h, radius,
                                  GpuColor(0, 0, 0), focused ? (u8)96 : (u8)64);
            GpuGlassPanel(w.x, w.y, w.w, w.h, radius,
                          t.window, focused ? (u8)208 : (u8)196, 0,
                          t.hairlineBright, focused ? (u8)96 : (u8)52,
                          GpuColor(255, 255, 255), focused ? (u8)66 : (u8)0);

            // Title strip: a light wash over the glass (not a separate grey bar)
            // so the whole shell reads as one pane of frosted material.
            GpuSetClip(w.x, w.y, w.w, th + radius);
            GpuFillRoundRectAlpha(w.x, w.y, w.w, w.h, radius,
                                  GpuColor(255, 255, 255), focused ? (u8)26 : (u8)14);
            GpuResetClip();
            GpuFillRectAlpha(w.x + 1, w.y + th, w.w - 2, 1,
                             GpuColor(255, 255, 255), focused ? (u8)46 : (u8)26);

            // Content is clipped inset from the rounded corners.
            int inset = radius - 2;
            int cx = w.x + inset, cy = w.y + th;
            int cw = w.w - 2 * inset, ch = w.h - th - inset;
            if (cw > 8 && ch > 8) {
                GpuSetClip(cx, cy, cw, ch);
                if (w.kind == WM_APP) {
                    AppSurface* sp = surface_for_win(i);
                    if (sp && sp->used && sp->pixels) {
                        // Let the app repaint its surface on demand.
                        if (sp->draw) sp->draw(i);
                        int sw = sp->w < cw ? sp->w : cw;
                        int sh = sp->h < ch ? sp->h : ch;
                        for (int yy = 0; yy < sh; ++yy)
                            memcpy(GpuInfo().back + (usize)(cy + yy) * (usize)GpuWidth() + cx,
                                   sp->pixels + (usize)yy * (usize)sp->w,
                                   (usize)sw * 4);
                    }
                } else if (paint) {
                    paint(w.kind, cx, cy, cw, ch, mx, my);
                }
                GpuResetClip();
            }

            // Title glyph + text.
            int glyphSize = th - 12;
            int gx = w.x + radius + 2;
            WmTitleGlyph(w.kind, gx, w.y + 6, glyphSize,
                         focused ? t.accent : t.textMuted);
            int tx = gx + glyphSize + 8;
            int ty = w.y + (th - GpuTextHeight()) / 2;
            GpuDrawText(w.title, tx, ty, focused ? t.text : t.textDim);

            // Window controls: animated glass hover, red for close.
            int bw = button_width(), gap = button_gap();
            for (int b = 0; b < 3; ++b) {
                int bx = w.x + w.w - (3 - b) * bw - (2 - b) * gap;
                bool hover = mx >= bx && mx < bx + bw && my >= w.y && my < w.y + th;
                int bid = 0x7000 + i * 4 + b;
                float k = uiAnim(bid, hover ? 1.0f : 0.0f);
                if (k > 0.02f) {
                    // Win11: neutral wash for min/max, solid #C42B1C for close.
                    if (b == 2)
                        GpuFillRectAlpha(bx, w.y + 1, bw, th - 2, GpuColor(196, 43, 28),
                                         (u8)((int)(k * 255)));
                    else
                        GpuFillRectAlpha(bx, w.y + 1, bw, th - 2, GpuColor(255, 255, 255),
                                         (u8)((int)(k * 22)));
                }
                u32 fg = (b == 2 && k > 0.5f) ? GpuColor(255, 255, 255) : t.text;
                if (b == 0) glyph_min(bx, w.y, bw, fg);
                else if (b == 1) {
                    if (w.maximized) glyph_restore(bx, w.y, bw, fg);
                    else glyph_max(bx, w.y, bw, fg);
                } else glyph_close(bx, w.y, bw, fg);
            }
        }
    }
}

void WmDrawWallpaper(int w, int h)
{
    // Native 1920x1080 uses the lossless RGBA8888 wallpaper.  The old RGB565
    // source left a 3.8 mean error even outside the UI; this copy is exact.
    if (w == WP_W && h == WP_H && (int)GpuWidth() == WP_W && GpuInfo().back) {
        u32* dst = GpuInfo().back;
        if (GpuInfo().bgr) {
            // Generator stores GpuColor()-encoded words (0xAARRGGBB in a BGR
            // framebuffer), so the backbuffer can be copied verbatim.
            for (int y = 0; y < WP_H; ++y)
                memcpy(dst + (usize)y * (usize)WP_W,
                       g_wallpaper888 + (usize)y * (usize)WP_W,
                       (usize)WP_W * 4);
            return;
        }
        for (int y = 0; y < WP_H; ++y) {
            for (int x = 0; x < WP_W; ++x) {
                u32 v = g_wallpaper888[(usize)y * WP_W + x];
                // 0xAARRGGBB -> RGB framebuffer word 0xAABBGGRR.
                dst[(usize)y * WP_W + x] =
                    (v & 0xFF000000u) | ((v & 0xFFu) << 16) |
                    (v & 0xFF00u) | ((v >> 16) & 0xFFu);
            }
        }
        return;
    }

    for (int y = 0; y < h; ++y) {
        int sy = (int)((u64)y * WP_H / (u64)(h > 0 ? h : 1));
        if (sy >= WP_H) sy = WP_H - 1;
        for (int x = 0; x < w; ++x) {
            int sx = (int)((u64)x * WP_W / (u64)(w > 0 ? w : 1));
            if (sx >= WP_W) sx = WP_W - 1;
            u16 v = g_wallpaper[(usize)sy * WP_W + sx];
            u8 r = (u8)((v >> 11) & 0x1F);
            u8 g = (u8)((v >> 5) & 0x3F);
            u8 b = (u8)(v & 0x1F);
            // Wallpaper is now cropped from the official showcase itself; render
            // the RGB565 samples unchanged so the mist and tree colours match.
            u32 rr = r * 255 / 31, gg = g * 255 / 63, bb = b * 255 / 31;
            GpuPixel(x, y, GpuColor((u8)rr, (u8)gg, (u8)bb));
        }
    }
}

// ---------------------------------------------------------------------------
// SDK window surfaces
// ---------------------------------------------------------------------------

int WmAppCreate(const char* title, int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0 || w > 4096 || h > 2160)
        return -1;
    int idx = WmCreate(WM_APP, title, x, y, w, h);
    if (idx < 0)
        return -1;
    for (int i = 0; i < WM_MAX_WINDOWS; ++i) {
        if (g_surfaces[i].used)
            continue;
        u32* pixels = (u32*)kmalloc((usize)w * h * 4, 16);
        if (!pixels) {
            g_windows[idx].used = false;
            return -1;
        }
        memset(pixels, 0, (usize)w * h * 4);
        g_surfaces[i].used = true;
        g_surfaces[i].win = idx;
        g_surfaces[i].w = w;
        g_surfaces[i].h = h;
        g_surfaces[i].pixels = pixels;
        WmFocus(idx);
        serial_printf("[wm] app window id=%d surface=%dx%d\n", idx, w, h);
        return idx;
    }
    g_windows[idx].used = false;
    return -1;
}

u32* WmAppSurface(int index, int* w, int* h)
{
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_surfaces[i].used && g_surfaces[i].win == index) {
            if (w) *w = g_surfaces[i].w;
            if (h) *h = g_surfaces[i].h;
            return g_surfaces[i].pixels;
        }
    return nullptr;
}

void WmAppDirty(int index)
{
    AppSurface* s = surface_for_win(index);
    if (s) s->dirty = true;
}

// True when any app surface has unpublished pixels, and clears the flags.
// Lets the shell avoid full repaints on every tick while an app is frontmost.
bool WmAppsConsumeDirty()
{
    bool any = false;
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_surfaces[i].used && g_surfaces[i].dirty) {
            g_surfaces[i].dirty = false;
            any = true;
        }
    return any;
}

void WmAppClose(int index)
{
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_surfaces[i].used && g_surfaces[i].win == index) {
        g_surfaces[i].used = false;
        g_surfaces[i].pixels = nullptr;  // kernel heap is bump allocated
        g_surfaces[i].draw = nullptr;
        g_surfaces[i].key = nullptr;
        g_surfaces[i].mouse = nullptr;
            break;
        }
    if (index >= 0 && index < WM_MAX_WINDOWS)
        g_windows[index].used = false;
}

// ---------------------------------------------------------------------------
// Interactive applications
// ---------------------------------------------------------------------------

static AppSurface* surface_for_win(int index)
{
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_surfaces[i].used && g_surfaces[i].win == index)
            return &g_surfaces[i];
    return nullptr;
}

bool WmAppSetCallbacks(int index, AppDrawFn draw, AppKeyFn key, AppMouseFn mouse)
{
    AppSurface* s = surface_for_win(index);
    if (!s) return false;
    s->draw = draw;
    s->key = key;
    s->mouse = mouse;
    return true;
}

int WmAppFindByTitle(const char* title)
{
    if (!title) return -1;
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_surfaces[i].used && strcmp(g_windows[g_surfaces[i].win].title, title) == 0)
            return g_surfaces[i].win;
    return -1;
}

void WmAppCallDraw(int index)
{
    AppSurface* s = surface_for_win(index);
    if (s && s->draw) s->draw(index);
}

void WmAppCallKey(int index, int key)
{
    AppSurface* s = surface_for_win(index);
    if (s && s->key) s->key(index, key);
}

void WmAppCallMouse(int index, int x, int y, int buttons)
{
    AppSurface* s = surface_for_win(index);
    if (s && s->mouse) s->mouse(index, x, y, buttons);
}

bool WmAppScreenToClient(int index, int sx, int sy, int* cx, int* cy)
{
    if (index < 0 || index >= WM_MAX_WINDOWS) return false;
    WmWindow& w = g_windows[index];
    if (!w.used || w.minimized) return false;
    int radius = g_screenW < 1440 ? 8 : 12;
    int inset = radius - 2;
    int x0 = w.x + inset, y0 = w.y + WmTitleHeight();
    int x1 = x0 + w.w - 2 * inset, y1 = y0 + w.h - WmTitleHeight() - inset;
    if (sx < x0 || sx >= x1 || sy < y0 || sy >= y1) return false;
    if (cx) *cx = sx - x0;
    if (cy) *cy = sy - y0;
    return true;
}
