#include "startmenu.h"
#include "gpu.h"
#include "icons.h"
#include "wm.h"
#include "format.h"
#include "power.h"
#include "bootfs.h"
#include "sysmem.h"
#include "shell.h"
#include "glass.h"
#include "ui.h"
#include "design.h"

// ---------------------------------------------------------------------------
// NovaOS Start menu — a centred, rounded panel above the taskbar with a
// pinned-app grid, a live app search, a recommended-files strip and a power
// flyout.  It is an overlay, not a WmWindow, so it never participates in
// z-ordering or resize logic.
// ---------------------------------------------------------------------------

static bool g_open = false;
static bool g_powerOpen = false;
static char g_query[64];
static int  g_focus = -1;           // focused pinned app index
static int  g_px = 0, g_py = 0, g_pw = 0, g_ph = 0;
static int  g_powerMenuX = 0, g_powerMenuY = 0;

struct Pin {
    const char* label;
    int icon;
    int kind;                       // WM_* to open, -1 = command action
    int action;                     // 0 window, 1 shutdown, 2 reboot, 3 launch EXE
    const char* exe;                // for action 3
};
static const Pin k_pins[] = {
    { "终端",       ICON_TERMINAL,  WM_TERMINAL, 0, nullptr },
    { "文件",       ICON_FOLDER, WM_FILES,  0, nullptr },
    { "NovaOffice", ICON_DOCUMENTS, -1, 3, "OFFICE.EXE" },
    { "NovaPaint",  ICON_PICTURES,  -1, 3, "PAINT.EXE"  },
    { "设置",       ICON_SETTINGS,  WM_SETTINGS, 0, nullptr },
    { "浏览器",     ICON_BROWSER,   WM_BROWSER, 0, nullptr },
    { "Wi-Fi",      ICON_WIFI,      WM_WIFI,    0, nullptr },
    { "监视器",     ICON_COMPUTER,  WM_SYSTEM,  0, nullptr },
    { "3D 渲染",    ICON_GRID,      WM_3D,      0, nullptr },
    { "图片",       ICON_PICTURES,  WM_FILES,   0, nullptr },
    { "文档",       ICON_DOCUMENTS, WM_FILES,   0, nullptr },
    { "下载",       ICON_DOWNLOAD,  WM_FILES,   0, nullptr },
    { "关机",       ICON_INFO,      -1,         1, nullptr },
    { "重启",       ICON_REFRESH,   -1,         2, nullptr },
};
static const int k_pinCount = (int)(sizeof(k_pins) / sizeof(k_pins[0]));

void StartMenuInit()
{
    g_open = false;
    g_powerOpen = false;
    g_query[0] = 0;
    g_focus = -1;
}

void StartMenuToggle()
{
    g_open = !g_open;
    if (!g_open) { g_powerOpen = false; g_query[0] = 0; g_focus = -1; }
}

void StartMenuClose()
{
    g_open = false;
    g_powerOpen = false;
    g_query[0] = 0;
    g_focus = -1;
}

bool StartMenuIsOpen() { return g_open; }

// ---- geometry -------------------------------------------------------------
static void layout(int barH, int* px, int* py, int* pw, int* ph)
{
    int sw = (int)GpuWidth();
    int sh = (int)GpuHeight();
    int w = sw < 1000 ? sw - 24 : (sw < 1500 ? 640 : 720);
    int h = sh < 720 ? sh - barH - 16 : (sh < 900 ? 560 : 640);
    if (w > sw - 24) w = sw - 24;
    if (h > sh - barH - 16) h = sh - barH - 16;
    int x = (sw - w) / 2;
    int y = sh - barH - h - 4;
    if (y < 4) y = 4;
    *px = x; *py = y; *pw = w; *ph = h;
}

// Truncate a UTF-8 label to a pixel width (CJK glyphs are 16px vs 8px ASCII).
static void fit_label(const char* src, char* dst, usize cap, int maxPx)
{
    if (!src || cap < 4) { if (cap) dst[0] = 0; return; }
    usize n = 0;
    while (src[n]) {
        int cl = (src[n] & 0xE0) == 0xC0 ? 2 :
                 (src[n] & 0xF0) == 0xE0 ? 3 :
                 (src[n] & 0xF8) == 0xF0 ? 4 : 1;
        if (n + (usize)cl + 1 >= cap) break;
        for (int k = 0; k < cl; ++k) dst[n + k] = src[n + k];
        dst[n + cl] = 0;
        if (GpuTextWidth(dst) > maxPx) {
            if (n >= 3) { dst[n] = '.'; dst[n+1] = '.'; dst[n+2] = 0; }
            else dst[0] = 0;
            return;
        }
        n += (usize)cl;
    }
    dst[n] = 0;
}

static bool query_match(const char* label)
{
    if (!g_query[0]) return true;
    const char* p = g_query;
    const char* q = label;
    while (*p && *q) {
        char a = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
        char b = *q >= 'A' && *q <= 'Z' ? (char)(*q + 32) : *q;
        if (a != b) return false;
        ++p; ++q;
    }
    return !*p;
}

static int visible_pin_count()
{
    if (!g_query[0]) return k_pinCount;
    int n = 0;
    for (int i = 0; i < k_pinCount; ++i)
        if (query_match(k_pins[i].label)) ++n;
    return n;
}

// ---- drawing --------------------------------------------------------------
void StartMenuDraw(int mx, int my, int barH)
{
    if (!g_open) return;
    layout(barH, &g_px, &g_py, &g_pw, &g_ph);
    int fh = GpuTextHeight(1);

    // Deep frosted-glass panel: soft shadow, then a deep translucent fill over
    // the blurred desktop, a low-contrast hairline and a top specular sheen.
    GpuFillRoundRectAlpha(g_px + 3, g_py + 8, g_pw, g_ph, 28, design::ink0(), 70);
    GpuFillRoundRectAlpha(g_px + 1, g_py + 12, g_pw, g_ph, 26, design::ink0(), 40);
    GpuGlassPanel(g_px, g_py, g_pw, g_ph, 24,
                  design::ink1(), 176, 44,
                  design::hairline(), 48,
                  design::hairline(), 24);

    int pad = 22;
    int cx = g_px + pad, cw = g_pw - 2 * pad;

    // Search box.
    int sy = g_py + 18, sh = fh + 18;
    GpuGlassPanel(cx, sy, cw, sh, sh / 2,
                  design::ink0(), 150, 8,
                  design::hairline(), 44,
                  design::text(), 20);
    IconDraw(ICON_SEARCH, cx + 10, sy + (sh - 16) / 2, 16);
    if (g_query[0]) {
        GpuDrawText(g_query, cx + 32, sy + (sh - fh) / 2, design::text());
        GpuFillRect(cx + 32 + GpuTextWidth(g_query) + 1, sy + 5, 1, sh - 10,
                    design::textDim());
    } else {
        GpuDrawText("搜索应用、文件和设置", cx + 32, sy + (sh - fh) / 2,
                    design::textMuted());
    }

    // Pinned section header.
    int yy = sy + sh + 14;
    GpuDrawText(g_query[0] ? "搜索结果" : "已固定", cx, yy,
                design::text());
    yy += fh + 14;

    // App grid: 6 columns on wide screens, 4 on narrow.
    int cols = g_pw < 560 ? 4 : 5;
    int cellW = cw / cols;
    int cellH = g_pw < 560 ? 70 : 78;
    int iconSize = g_pw < 560 ? 32 : 40;
    int shown = 0, drawn = 0;
    for (int i = 0; i < k_pinCount; ++i) {
        if (!query_match(k_pins[i].label)) continue;
        int col = shown % cols, row = shown / cols;
        int ax = cx + col * cellW, ay = yy + row * cellH;
        if (ay + cellH > g_py + g_ph - 138) break;
        bool hover = mx >= ax && mx < ax + cellW && my >= ay && my < ay + cellH;
        if (hover || g_focus == i)
            GpuGlassPanel(ax + 2, ay, cellW - 4, cellH - 4, 8,
                          design::accent(), 120, 6,
                          design::hairline(), 60,
                          design::text(), 40);
        IconDraw(k_pins[i].icon, ax + (cellW - iconSize) / 2, ay + 6, iconSize);
        char label[32];
        fit_label(k_pins[i].label, label, sizeof(label), cellW - 12);
        int tw = GpuTextWidth(label);
        int tx = ax + (cellW - tw) / 2;
        if (tx < ax + 2) tx = ax + 2;
        GpuDrawText(label, tx, ay + 8 + iconSize,
                    design::text());
        ++shown;
        ++drawn;
    }
    if (drawn == 0)
        GpuDrawText("没有匹配的应用", cx, yy + 10, design::textMuted());

    // Recommended strip (only when not searching).
    if (!g_query[0]) {
        int ry = g_py + g_ph - 132;
        GpuFillRectAlpha(cx, ry - 12, cw, 1, design::text(), 40);
        GpuDrawText("推荐的文件", cx, ry, design::text());
        ry += fh + 12;
        int recs = BootFsCount() < 3 ? BootFsCount() : 3;
        int recW = cw / 3;
        for (int i = 0; i < recs; ++i) {
            int rx = cx + i * recW;
            bool hover = mx >= rx && mx < rx + recW && my >= ry && my < ry + 40;
            if (hover) GpuGlassPanel(rx, ry, recW - 8, 38, 7,
                                     design::accent(), 110, 5,
                                     design::hairline(), 54,
                                     design::text(), 34);
            IconDraw(ICON_FILE, rx + 4, ry + 8, 20);
            char name[32];
            fit_label(BootFsName(i), name, sizeof(name), recW - 34);
            GpuDrawText(name, rx + 28, ry + 10, design::text());
        }
    }

    // Bottom bar: user profile + power button.
    int by = g_py + g_ph - 48;
    GpuGlassPanel(g_px + 12, by, g_pw - 24, 40, 10,
                  design::ink3(), 130, 6,
                  design::hairline(), 40,
                  design::text(), 28);
    GpuFillCircle(g_px + 36, by + 20, 14, design::accent());
    GpuDrawText("N", g_px + 31, by + 9, design::text());
    GpuDrawText("Nova 用户", g_px + 58, by + 12, design::text());
    int powerX = g_px + g_pw - 56;
    bool powerHover = mx >= powerX && mx < powerX + 36 && my >= by && my < by + 40;
    GpuGlassPanel(powerX, by + 2, 36, 36, 8,
                  powerHover ? design::bad() : design::ink3(),
                  powerHover ? 170 : 120, 4,
                  design::hairline(), powerHover ? 80 : 40,
                  design::text(), 34);
    int pcx = powerX + 18, pcy = by + 20;
    GpuDrawLine(pcx, pcy - 9, pcx, pcy + 1, design::text());
    GpuDrawRect(pcx - 7, pcy - 2, 14, 7, design::text(), 2);
    g_powerMenuX = powerX;
    g_powerMenuY = by;

    // Power flyout.
    if (g_powerOpen) {
        int mw = 150, mh = 96;
        int mxp = powerX - mw + 36, myp = by - mh - 8;
        if (myp < g_py + 4) myp = g_py + 4;
        GpuFillRoundRect(mxp + 3, myp + 4, mw, mh, 8, design::ink0());
        GpuGlassPanel(mxp, myp, mw, mh, 10,
                      design::ink2(), 200, 18,
                      design::hairline(), 70,
                      design::text(), 40);
        const char* labels[] = { "睡眠", "关机", "重启" };
        for (int i = 0; i < 3; ++i) {
            bool h = mx >= mxp && mx < mxp + mw && my >= myp + 4 + i * 30 &&
                     my < myp + 4 + (i + 1) * 30;
            if (h) GpuGlassPanel(mxp + 3, myp + 4 + i * 30, mw - 6, 28, 6,
                                 design::accent(), 120, 4,
                                 design::hairline(), 50,
                                 design::text(), 30);
            GpuDrawText(labels[i], mxp + 14, myp + 9 + i * 30,
                        design::text());
        }
    }
}

static void launch_pin(int i)
{
    if (i < 0 || i >= k_pinCount) return;
    const Pin& p = k_pins[i];
    StartMenuClose();
    if (p.action == 1) PowerShutdown();
    else if (p.action == 2) PowerReboot();
    else if (p.action == 3) ShellLaunchApp(p.exe, "");
    else if (p.kind >= 0) WmOpen(p.kind);
}

bool StartMenuClick(int mx, int my, int barH)
{
    if (!g_open) return false;
    layout(barH, &g_px, &g_py, &g_pw, &g_ph);
    int fh = GpuTextHeight(1);

    // Power flyout clicks first.
    if (g_powerOpen) {
        int mw = 150, mh = 96;
        int mxp = g_powerMenuX - mw + 36, myp = g_powerMenuY - mh - 8;
        if (myp < g_py + 4) myp = g_py + 4;
        if (mx >= mxp && mx < mxp + mw && my >= myp && my < myp + mh) {
            int row = (my - myp - 4) / 30;
            if (row == 1) PowerShutdown();
            else if (row == 2) PowerReboot();
            // row 0 sleep -> treat as close
            StartMenuClose();
            return true;
        }
        g_powerOpen = false;
    }

    // Power button.
    if (mx >= g_powerMenuX && mx < g_powerMenuX + 36 &&
        my >= g_powerMenuY && my < g_powerMenuY + 40) {
        g_powerOpen = !g_powerOpen;
        return true;
    }

    // Click outside the panel closes it.
    if (mx < g_px || mx >= g_px + g_pw || my < g_py || my >= g_py + g_ph) {
        StartMenuClose();
        return true;
    }

    int pad = 22;
    int cx = g_px + pad, cw = g_pw - 2 * pad;

    // Search box click keeps the menu open.
    int sy = g_py + 18, sh = fh + 18;
    if (my >= sy && my < sy + sh) return true;

    // Pinned grid.
    int yy = sy + sh + 20 + fh + 20;
    int cols = g_pw < 560 ? 4 : 6;
    int cellW = cw / cols;
    int cellH = g_pw < 560 ? 68 : 76;
    int shown = 0;
    for (int i = 0; i < k_pinCount; ++i) {
        if (!query_match(k_pins[i].label)) continue;
        int col = shown % cols, row = shown / cols;
        int ax = cx + col * cellW, ay = yy + row * cellH;
        if (ay + cellH > g_py + g_ph - 138) break;
        if (mx >= ax && mx < ax + cellW && my >= ay && my < ay + cellH) {
            launch_pin(i);
            return true;
        }
        ++shown;
    }
    return true;                     // consumed any click inside the panel
}

void StartMenuKey(int key)
{
    if (!g_open) return;
    if (key == 27) {                 // Escape
        if (g_powerOpen) g_powerOpen = false;
        else StartMenuClose();
        return;
    }
    if (key == '\n' || key == '\r') {
        int n = visible_pin_count();
        int chosen = g_focus >= 0 ? g_focus : 0;
        if (n > 0) launch_pin(chosen);
        return;
    }
    if (key == '\b') {
        usize n = strlen(g_query);
        if (n > 0) g_query[n - 1] = 0;
        g_focus = -1;
        return;
    }
    if (key >= 32 && key < 127 && strlen(g_query) < 60) {
        usize n = strlen(g_query);
        g_query[n] = (char)key;
        g_query[n + 1] = 0;
        g_focus = -1;
    }
}
