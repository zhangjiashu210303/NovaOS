#include "wm.h"
#include "gpu.h"
#include "heap.h"
#include "serial.h"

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
}

static WmWindow g_windows[WM_MAX_WINDOWS];
static int g_screenW = 1920, g_screenH = 1080;
static int g_zCounter = 0;
static int g_defaultZ[WM_KIND_COUNT] = { 10, 11, 12, 13, 14 };

struct AppSurface {
    bool used;
    int  win;
    int  w, h;
    u32* pixels;
};
static AppSurface g_surfaces[WM_MAX_WINDOWS];

static const int WP_W = 480, WP_H = 270;
static WmContentClickFn g_contentClick = nullptr;

void WmSetContentClick(WmContentClickFn fn) { g_contentClick = fn; }

enum DragMode { DRAG_NONE, DRAG_MOVE, DRAG_SIZE };
static DragMode g_drag = DRAG_NONE;
static int g_dragWin = -1;
static int g_dragStartX = 0, g_dragStartY = 0;
static int g_origX = 0, g_origY = 0, g_origW = 0, g_origH = 0;
static int g_edges = 0;                     // 1 left, 2 right, 4 top, 8 bottom

int WmTaskbarHeight() { return g_screenW < 1440 ? 44 : 56; }
int WmTitleHeight()   { return g_screenW < 1440 ? 32 : 44; }

static bool usable(const WmWindow& w) { return w.used && !w.minimized; }
static int button_width()  { return WmTitleHeight(); }
static int button_gap()    { return g_screenW < 1440 ? 4 : 8; }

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
    // Only the terminal starts visible; the other views open from the bar.
    for (int k = 1; k < WM_KIND_COUNT; ++k) {
        if (k == WM_APP) continue;
        g_windows[WmIndexByKind(k)].minimized = true;
    }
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

bool WmMouse(int mx, int my, u8 buttons, u8 prevButtons)
{
    bool down = (buttons & 1) && !(prevButtons & 1);
    bool held = (buttons & 1) != 0;
    bool up = !(buttons & 1) && (prevButtons & 1);
    bool changed = false;

    if (up && g_drag != DRAG_NONE) {
        g_drag = DRAG_NONE;
        g_dragWin = -1;
        changed = true;
    }

    if (held && g_drag == DRAG_MOVE && g_dragWin >= 0) {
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

static void glyph_min(int x, int y, int bw, u32 col)
{
    GpuFillRect(x + bw / 4, y + WmTitleHeight() / 2, bw / 2, 2, col);
}

static void glyph_max(int x, int y, int bw, u32 col)
{
    int m = bw / 4, s = bw / 2, yy = y + WmTitleHeight() / 2 - s / 2;
    GpuDrawRect(x + m, yy, s, s, col, 1);
}

static void glyph_restore(int x, int y, int bw, u32 col)
{
    int m = bw / 4, s = bw / 2;
    int yy = y + WmTitleHeight() / 2 - s / 2;
    GpuDrawRect(x + m + 3, yy, s - 3, s - 3, col, 1);
    GpuFillRect(x + m, yy + 3, s - 3, 1, col);
    GpuFillRect(x + m, yy + 3, 1, s - 3, col);
}

static void glyph_close(int x, int y, int bw, u32 col)
{
    int cx = x + bw / 2, cy = y + WmTitleHeight() / 2, r = bw / 5;
    GpuDrawLine(cx - r, cy - r, cx + r, cy + r, col);
    GpuDrawLine(cx + r, cy - r, cx - r, cy + r, col);
}

void WmDrawAll(int mx, int my, WmPaintFn paint)
{
    for (int z = 0; z <= g_zCounter; ++z) {
        for (int i = 0; i < WM_MAX_WINDOWS; ++i) {
            if (!usable(g_windows[i]) || g_windows[i].z != z)
                continue;
            WmWindow& w = g_windows[i];
            int th = WmTitleHeight();
            int radius = g_screenW < 1440 ? 8 : 12;
            u32 shadow = GpuColor(0, 0, 0);
            u32 frame  = GpuColor(56, 56, 62);
            u32 body   = GpuColor(22, 22, 26);
            u32 bar    = GpuColor(32, 32, 32);   // matches the reference exactly

            GpuFillRoundRect(w.x + 6, w.y + 8, w.w, w.h, radius, shadow);
            GpuFillRoundRect(w.x - 1, w.y - 1, w.w + 2, w.h + 2, radius + 1, frame);
            GpuFillRoundRect(w.x, w.y, w.w, w.h, radius, body);

            // Title bar with round top corners.
            top_round(w.x, w.y, w.w, th, radius, bar);
            GpuFillRect(w.x + 2, w.y + th - 2, w.w - 4, 2, GpuColor(60, 60, 66));

            // Content is clipped inset from the rounded corners.
            int inset = radius - 2;
            int cx = w.x + inset, cy = w.y + th;
            int cw = w.w - 2 * inset, ch = w.h - th - inset;
            if (cw > 8 && ch > 8) {
                GpuSetClip(cx, cy, cw, ch);
                if (w.kind == WM_APP) {
                    AppSurface& s = g_surfaces[i];
                    if (s.used && s.pixels) {
                        int sw = s.w < cw ? s.w : cw;
                        int sh = s.h < ch ? s.h : ch;
                        for (int yy = 0; yy < sh; ++yy)
                            memcpy(GpuInfo().back + (usize)(cy + yy) * (usize)GpuWidth() + cx,
                                   s.pixels + (usize)yy * (usize)s.w,
                                   (usize)sw * 4);
                    }
                } else if (paint) {
                    paint(w.kind, cx, cy, cw, ch, mx, my);
                }
                GpuResetClip();
            }

            // Title text.
            int tx = w.x + radius + 4;
            int ty = w.y + (th - GpuTextHeight()) / 2;
            GpuDrawText(w.title, tx, ty, GpuColor(226, 230, 236));

            // Thin glyph buttons on the right, like the reference bar.
            int bw = button_width(), gap = button_gap();
            for (int b = 0; b < 3; ++b) {
                int bx = w.x + w.w - (3 - b) * bw - (2 - b) * gap;
                bool hover = mx >= bx && mx < bx + bw && my >= w.y && my < w.y + th;
                if (hover)
                    GpuFillRect(bx, w.y + 2, bw, th - 4,
                                b == 2 ? GpuColor(200, 48, 56) : GpuColor(68, 68, 74));
                u32 fg = GpuColor(232, 234, 238);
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
            GpuPixel(x, y, GpuColor((u8)(r * 255 / 31), (u8)(g * 255 / 63),
                                    (u8)(b * 255 / 31)));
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
    (void)index;                            // repaint is driven by the shell tick
}

void WmAppClose(int index)
{
    for (int i = 0; i < WM_MAX_WINDOWS; ++i)
        if (g_surfaces[i].used && g_surfaces[i].win == index) {
            g_surfaces[i].used = false;
            g_surfaces[i].pixels = nullptr;  // kernel heap is bump allocated
            break;
        }
    if (index >= 0 && index < WM_MAX_WINDOWS)
        g_windows[index].used = false;
}
