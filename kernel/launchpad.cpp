// Lume-style Launchpad — a full-screen frosted overlay with a grid of coloured
// application tiles, built from the actual boot-set programs (BootFs).  Click a
// tile to launch it; Esc or a click on empty space dismisses the overlay.
#include "launchpad.h"
#include "gpu.h"
#include "ui.h"
#include "bootfs.h"
#include "shell.h"
#include "format.h"
#include "icons.h"
#include "keyboard.h"

namespace {

bool  g_open = false;
bool  g_power = false;
char  g_query[48] = { 0 };
int   g_hover = -1;

struct Tile { int x, y, w, h; const char* exe; int icon; };
#define LP_MAX 40
Tile  g_tiles[LP_MAX];
int   g_tileCount = 0;

inline u32 C(u8 r, u8 g, u8 b) { return GpuColor(r, g, b); }

bool str_contains(const char* hay, const char* needle);

// Pick a coloured icon and a short display label from an executable name.
int icon_for(const char* name)
{
    if (str_contains(name, "FILEMGR")||str_contains(name,"ARKE")) return ICON_FOLDER;
    if (str_contains(name, "WORD"))   return ICON_DOCUMENTS;
    if (str_contains(name, "GRID"))   return ICON_GRID;
    if (str_contains(name, "DECK"))   return ICON_GRID;
    if (str_contains(name, "PDF"))    return ICON_FILE;
    if (str_contains(name, "PHOTO"))  return ICON_PICTURES;
    if (str_contains(name, "OFFICE")) return ICON_DOCUMENTS;
    if (str_contains(name, "PAINT"))  return ICON_PICTURES;
    if (str_contains(name, "ARGUS"))  return ICON_DOCK_WECHAT;
    if (str_contains(name, "BROWSER")||str_contains(name,"WEB")||str_contains(name,"VK")) return ICON_DOCK_CHROME;
    if (str_contains(name, "GL"))     return ICON_DOCK_EDGE;
    if (str_contains(name, "MEDIA") || str_contains(name, "MUSIC")||str_contains(name,"FF")) return ICON_DOCK_MUSIC;
    if (str_contains(name, "PY"))     return ICON_TERMINAL;
    if (str_contains(name, "RUST"))   return ICON_DOCK_QQ;
    if (str_contains(name, "REAL")||str_contains(name,"WINAPI")) return ICON_COMPUTER;
    if (str_contains(name, "PLAIN"))  return ICON_FILE;
    return ICON_DOCK_LAUNCHPAD;
}

bool str_contains(const char* hay, const char* needle_src)
{
    // Avoid a dependency on <string.h>; case-insensitive ASCII search.
    char needle[32]; int n = 0;
    for (const char* p = needle_src; *p && n < 30; ++p) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        needle[n++] = c;
    }
    needle[n] = 0;
    for (const char* p = hay; *p; ++p) {
        int k = 0;
        while (needle[k] && p[k]) {
            char c = p[k];
            if (c >= 'a' && c <= 'z') c -= 32;
            if (c != needle[k]) break;
            ++k;
        }
        if (needle[k] == 0) return true;
    }
    return false;
}

bool match_query(const char* name)
{
    if (!g_query[0]) return true;
    return str_contains(name, g_query);
}

void rebuild_tiles(int w, int h)
{
    g_tileCount = 0;
    const int cols = (w < 1100) ? 5 : 7;
    const int cellW = 170, cellH = 168;
    int gridW = cols * cellW;
    int startX = (w - gridW) / 2;
    int startY = 150;
    for (int i = 0; i < BootFsCount() && g_tileCount < LP_MAX; ++i) {
        const char* name = BootFsName(i);
        bool app = str_contains(name, ".EXE") || str_contains(name, ".NVP");
        if (!app || !match_query(name)) continue;
        int idx = g_tileCount++;
        int col = idx % cols, row = idx / cols;
        g_tiles[idx].x = startX + col * cellW + (cellW - 128) / 2;
        g_tiles[idx].y = startY + row * cellH;
        g_tiles[idx].w = 128; g_tiles[idx].h = 128;
        g_tiles[idx].exe = name;
        g_tiles[idx].icon = icon_for(name);
        if (g_tiles[idx].y + cellH > h - 60 && row > 0) break;
    }
}

void draw_search(int w)
{
    int sw = 520, sh = 46, sx = (w - sw) / 2, sy = 68, r = 23;
    GpuBlurRect(sx, sy, sw, sh, r);
    GpuFillRoundRectAlpha(sx, sy, sw, sh, r, C(246, 249, 255), 150);
    GpuDrawRoundRectAlpha(sx, sy, sw, sh, r, C(255, 255, 255), 120, 1);
    GpuFillCircle(sx + 24, sy + 17, 6, C(150, 164, 186));
    GpuDrawLine(sx + 28, sy + 21, sx + 34, sy + 27, C(150, 164, 186));
    bool small = GpuSmallFont();
    GpuSetSmallFont(true);
    char q[64];
    format(q, sizeof(q), "%s▌", g_query);
    GpuDrawText(q, sx + 44, sy + 15, C(40, 52, 70), 1);
    if (!small) GpuSetSmallFont(false);
}

} // namespace

void LaunchpadInit()
{
    g_open = false; g_query[0] = 0; g_hover = -1;
}

void LaunchpadToggle()
{
    if (g_open) LaunchpadClose();
    else { g_open = true; g_query[0] = 0; g_hover = -1; }
}

void LaunchpadClose()
{
    g_open = false; g_query[0] = 0; g_hover = -1;
}

bool LaunchpadIsOpen() { return g_open; }

void LaunchpadDraw(int mx, int my, int w, int h)
{
    if (!g_open) return;
    rebuild_tiles(w, h);

    // Frosted full-screen veil with a soft dark wash.
    GpuBlurRect(0, 0, w, h, 0);
    GpuFillRectAlpha(0, 0, w, h, C(18, 26, 40), 150);

    bool small = GpuSmallFont();
    GpuSetSmallFont(true);
    GpuDrawText("启动台", (w - GpuTextWidth("启动台", 1)) / 2, 22, C(244, 248, 255), 1);
    draw_search(w);

    g_hover = -1;
    for (int i = 0; i < g_tileCount; ++i) {
        Tile& t = g_tiles[i];
        bool hover = mx >= t.x && mx < t.x + t.w && my >= t.y && my < t.y + t.h;
        if (hover) g_hover = i;

        // Glass tile with a coloured squircle glyph.
        int r = 26;
        GpuFillRoundRectAlpha(t.x, t.y, t.w, t.h, r, C(232, 238, 248), hover ? 235 : 205);
        GpuDrawRoundRectAlpha(t.x, t.y, t.w, t.h, r, C(255, 255, 255), hover ? 150 : 90, 1);
        GpuTopHighlight(t.x, t.y, t.w, r, C(255, 255, 255), hover ? 90 : 55);
        IconDraw(t.icon, t.x + 24, t.y + 12, 80);

        // Short label (strip extension).
        const char* name = t.exe;
        char label[40]; int n = 0;
        for (const char* p = name; *p && *p != '.' && n < 36; ++p) label[n++] = *p;
        label[n] = 0;
        int lw = GpuTextWidth(label, 1);
        GpuDrawText(label, t.x + (t.w - lw) / 2, t.y + 100, C(246, 250, 255), 1);
    }

    GpuDrawText("点击应用启动 · Esc 关闭", (w - GpuTextWidth("点击应用启动 · Esc 关闭", 1)) / 2,
                h - 44, C(180, 196, 218), 1);
    if (!small) GpuSetSmallFont(false);
}

bool LaunchpadClick(int mx, int my, int w, int h)
{
    if (!g_open) return false;
    for (int i = 0; i < g_tileCount; ++i) {
        Tile& t = g_tiles[i];
        if (mx >= t.x && mx < t.x + t.w && my >= t.y && my < t.y + t.h) {
            const char* exe = t.exe;
            LaunchpadClose();
            ShellLaunchApp(exe, "");
            return true;
        }
    }
    // Search box click keeps the overlay open; elsewhere dismisses.
    if (!(my >= 68 && my <= 114)) LaunchpadClose();
    return true;
}

void LaunchpadKey(int key)
{
    if (!g_open) return;
    if (key == 27) { LaunchpadClose(); return; }         // Esc
    if (key == 8) {                                      // Backspace
        int n = 0; while (g_query[n]) ++n;
        if (n > 0) g_query[n - 1] = 0;
        return;
    }
    if (key >= 32 && key < 127) {
        int n = 0; while (g_query[n] && n < 46) ++n;
        if (n < 46) { g_query[n] = (char)key; g_query[n + 1] = 0; }
    }
}
