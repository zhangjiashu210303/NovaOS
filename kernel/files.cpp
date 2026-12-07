#include "files.h"
#include "gpu.h"
#include "icons.h"
#include "bootfs.h"
#include "ntfs.h"
#include "ramfs.h"
#include "shell.h"
#include "idt.h"
#include "format.h"
#include "wm.h"
#include "glass.h"

// ---------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------
struct FEntry {
    char name[64];
    u64  size;
    int  icon;
    int  target;                        // >=0 = folder view, -1 = file
};

static const int FMAX = 96;
static FEntry  g_entries[FMAX];
static int     g_count = 0;
static int     g_sel = -1;
static int     g_view = FV_COMPUTER;
static int     g_hist[16];
static int     g_histN = 0, g_histP = -1;
static bool    g_grid = true;
// Double-click detection for opening files in their apps.
static int     g_lastClickIdx = -1;
static u64     g_lastClickTick = 0;

// --- Explorer interaction state -------------------------------------------
static int     g_sort = 0;          // 0 name, 1 size, 2 type
static bool    g_sortAsc = true;
static char    g_search[64];        // active search filter (UTF-8 safe enough)
static bool    g_searchFocus = false;
static int     g_lastX = 0, g_lastY = 0, g_lastW = 0, g_lastH = 0;

enum OvKind { OV_NONE = 0, OV_MENU, OV_PROPS };
static OvKind  g_overlay = OV_NONE;
static int     g_menuX = 0, g_menuY = 0, g_menuW = 0, g_menuH = 0;
static int     g_menuSel = -1;      // item the menu was opened on
static int     g_menuHover = -1;

static char    g_clipName[64];      // clipboard payload
static int     g_clipIcon = ICON_FILE;
static u64     g_clipSize = 0;
static bool    g_clipValid = false;
static bool    g_clipCut = false;

struct ExtraEntry { FEntry e; int view; };
static ExtraEntry g_extras[16];
static int        g_extraCount = 0;

struct NamedList { char items[64][64]; int count; };
static NamedList g_trash;
static NamedList g_hidden;          // locally "deleted" names, hidden from view

struct NameOverride { char from[64]; char to[64]; };
static NameOverride g_names[32];
static int          g_nameCount = 0;

static const char* view_name(int v)
{
    switch (v) {
    case FV_COMPUTER:  return "此电脑";
    case FV_BOOT:      return "NOVAOS (F:)";
    case FV_NTFS:      return "NOVA-DATA (G:)";
    case FV_IMAGES:    return "图片";
    case FV_DOCS:      return "文档";
    case FV_MUSIC:     return "音乐";
    case FV_VIDEO:     return "视频";
    case FV_DOWNLOADS: return "下载";
    case FV_RAM:       return "Nova 盘 (N:)";
    case FV_TRASH:     return "回收站";
    default:           return "NovaOS";
    }
}

static int icon_for(const char* name)
{
    if (!name) return ICON_FILE;
    const char* dot = name;
    while (*dot && *dot != '.') ++dot;
    if (!*dot) return ICON_FILE;
    ++dot;
    struct Ext { const char* e; int icon; };
    static const Ext map[] = {
        { "jpg", ICON_IMAGE }, { "jpeg", ICON_IMAGE }, { "png", ICON_IMAGE },
        { "bmp", ICON_IMAGE }, { "gif", ICON_IMAGE }, { "ppm", ICON_IMAGE },
        { "txt", ICON_DOCUMENTS }, { "cfg", ICON_DOCUMENTS },
        { "json", ICON_DOCUMENTS }, { "md", ICON_DOCUMENTS },
        { "bat", ICON_TERMINAL }, { "cmd", ICON_TERMINAL },
        { "mp3", ICON_MUSIC }, { "wav", ICON_MUSIC },
        { "mp4", ICON_VIDEO }, { "avi", ICON_VIDEO },
    };
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        const char* a = dot, *b = map[i].e;
        while (*a && *b) {
            char ca = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
            char cb = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
            if (ca != cb) break;
            ++a; ++b;
        }
        if (!*a && !*b) return map[i].icon;
    }
    return ICON_FILE;
}

static void add_entry(const char* name, u64 size, int icon, int target)
{
    if (g_count >= FMAX) return;
    FEntry& e = g_entries[g_count++];
    usize n = 0;
    while (name && name[n] && n < sizeof(e.name) - 1) { e.name[n] = name[n]; ++n; }
    e.name[n] = 0;
    e.size = size;
    e.icon = icon;
    e.target = target;
}

static bool wants(int view, const char* name)
{
    int icon = icon_for(name);
    switch (view) {
    case FV_IMAGES: return icon == ICON_IMAGE;
    case FV_DOCS:   return icon == ICON_DOCUMENTS || icon == ICON_FILE;
    case FV_MUSIC:  return icon == ICON_MUSIC;
    case FV_VIDEO:  return icon == ICON_VIDEO;
    case FV_DOWNLOADS: return true;
    default: return false;
    }
}

static bool name_hidden(const char* name)
{
    for (int i = 0; i < g_hidden.count; ++i)
        if (strcmp(g_hidden.items[i], name) == 0) return true;
    return false;
}

static const char* display_name(const char* name)
{
    for (int i = 0; i < g_nameCount; ++i)
        if (strcmp(g_names[i].from, name) == 0) return g_names[i].to;
    return name;
}

static bool search_match(const char* name)
{
    if (!g_search[0]) return true;
    // Case-insensitive ASCII substring; CJK is matched byte-for-byte.
    const char* n = name;
    const char* h = g_search;
    while (*h) {
        char a = *h >= 'A' && *h <= 'Z' ? (char)(*h + 32) : *h;
        if (!*n) return false;
        char b = *n >= 'A' && *n <= 'Z' ? (char)(*n + 32) : *n;
        if (a != b) return false;
        ++h; ++n;
    }
    // If the user typed a prefix, also allow a substring match.
    const char* full = name;
    while (*full) {
        char a = g_search[0] >= 'A' && g_search[0] <= 'Z' ? (char)(g_search[0] + 32) : g_search[0];
        char b = *full >= 'A' && *full <= 'Z' ? (char)(*full + 32) : *full;
        if (a == b) {
            const char* p = g_search, *q = full;
            bool ok = true;
            while (*p && *q) {
                char ca = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
                char cb = *q >= 'A' && *q <= 'Z' ? (char)(*q + 32) : *q;
                if (ca != cb) { ok = false; break; }
                ++p; ++q;
            }
            if (ok && !*p) return true;
        }
        ++full;
    }
    return true;
}

static void add_visible(const char* name, u64 size, int icon, int target)
{
    if (!name || name_hidden(name) || !search_match(name)) return;
    add_entry(display_name(name), size, icon, target);
}

static void sort_entries()
{
    for (int i = 1; i < g_count; ++i) {
        FEntry cur = g_entries[i];
        int j = i - 1;
        while (j >= 0) {
            FEntry& prev = g_entries[j];
            bool before = false;
            if (g_sort == 1) before = g_sortAsc ? cur.size < prev.size : cur.size > prev.size;
            else if (g_sort == 2) {
                int a = icon_for(cur.name), b = icon_for(prev.name);
                before = g_sortAsc ? a < b : a > b;
            } else {
                int c = strcmp(cur.name, prev.name);
                before = g_sortAsc ? c < 0 : c > 0;
            }
            if (!before) break;
            g_entries[j + 1] = prev;
            --j;
        }
        g_entries[j + 1] = cur;
    }
}

static void refresh()
{
    g_count = 0;
    g_sel = -1;
    switch (g_view) {
    case FV_COMPUTER:
        add_visible("下载", 0, ICON_DOWNLOAD, FV_DOWNLOADS);
        add_visible("文档", 0, ICON_DOCUMENTS, FV_DOCS);
        add_visible("图片", 0, ICON_PICTURES, FV_IMAGES);
        add_visible("音乐", 0, ICON_MUSIC, FV_MUSIC);
        add_visible("视频", 0, ICON_VIDEO, FV_VIDEO);
        add_visible("回收站", 0, ICON_RECYCLE, FV_TRASH);
        add_visible("系统 (C:)", 0, ICON_DRIVE, -1);
        add_visible("软件 (D:)", 0, ICON_DRIVE, -1);
        add_visible("NOVAOS (F:)", 0, ICON_DRIVE, FV_BOOT);
        add_visible("NOVA-DATA (G:)", 0, ICON_DRIVE, FV_NTFS);
        add_visible("Nova 盘 (N:)", 0, ICON_DRIVE, FV_RAM);
        break;
    case FV_BOOT:
        for (int i = 0; i < BootFsCount(); ++i)
            add_visible(BootFsName(i), BootFsSize(i), icon_for(BootFsName(i)), -1);
        break;
    case FV_NTFS: {
        char names[128][64];
        u64 sizes[128];
        int n = NtfsRootSnapshot(names, sizes, 128);
        for (int i = 0; i < n; ++i)
            add_visible(names[i], sizes[i], icon_for(names[i]), -1);
        break;
    }
    case FV_RAM: {
        char names[128][64];
        u64 sizes[128];
        int n = RamFsSnapshot(names, sizes, 128);
        for (int i = 0; i < n; ++i)
            add_visible(names[i], sizes[i], icon_for(names[i]), -1);
        break;
    }
    case FV_TRASH:
        for (int i = 0; i < g_trash.count; ++i)
            add_visible(g_trash.items[i], 0, ICON_FILE, -1);
        break;
    default:
        for (int i = 0; i < BootFsCount(); ++i)
            if (wants(g_view, BootFsName(i)))
                add_visible(BootFsName(i), BootFsSize(i), icon_for(BootFsName(i)), -1);
        {
            char names[128][64];
            u64 sizes[128];
            int n = NtfsRootSnapshot(names, sizes, 128);
            for (int i = 0; i < n; ++i)
                if (wants(g_view, names[i]))
                    add_visible(names[i], sizes[i], icon_for(names[i]), -1);
        }
        break;
    }
    // Pasted items live in the view they were pasted into.
    for (int i = 0; i < g_extraCount; ++i)
        if (g_extras[i].view == g_view && search_match(g_extras[i].e.name))
            add_entry(g_extras[i].e.name, g_extras[i].e.size,
                      g_extras[i].e.icon, -1);
    sort_entries();
}

void FilesInit()
{
    g_histN = 1;
    g_hist[0] = FV_COMPUTER;
    g_histP = 0;
    g_view = FV_COMPUTER;
    refresh();
}

void FilesOpen(int view)
{
    if (view < 0 || view >= FV_COUNT) return;
    if (g_histP + 1 < (int)(sizeof(g_hist) / sizeof(g_hist[0])) && g_histP + 1 < g_histN)
        g_hist[++g_histP] = view;
    else {
        for (int i = 0; i + 1 < g_histN; ++i) g_hist[i] = g_hist[i + 1];
        if (g_histN > 1) g_hist[g_histN - 1] = view;
        g_histP = g_histN - 1;
    }
    g_view = view;
    refresh();
}

int FilesCurrentView() { return g_view; }

// ---------------------------------------------------------------------------
// Geometry shared by paint and click handling
// ---------------------------------------------------------------------------
struct FLayout {
    int x, y, w, h;
    int fh, navH, cmdH, statusH, paneW, detailsW;
    int gx, gy, gw, gh;
    int cellW, cellH, cols;
    int backX, fwdX, upX, refreshX, navBtnW;
    int crumbX, crumbW, searchX, searchW;
    int listRowH, nameX, sizeX, typeX;   // details-list view
};

static void layout(int x, int y, int w, int h, FLayout& L)
{
    L.x = x; L.y = y; L.w = w; L.h = h;
    L.fh = GpuTextHeight(1);
    L.navH = L.fh + 20;
    L.cmdH = L.fh + 18;
    L.statusH = L.fh + 10;
    L.paneW = w < 700 ? 128 : (w < 1000 ? 168 : 210);
    L.detailsW = w < 860 ? 0 : (w < 1200 ? 220 : 280);
    L.gx = x + L.paneW + 8;
    L.gy = y + L.navH + L.cmdH + 6;
    L.gw = w - L.paneW - L.detailsW - 16;
    if (L.gw < 80) L.gw = 80;
    L.gh = h - L.navH - L.cmdH - L.statusH - 12;
    if (L.gh < 40) L.gh = 40;
    L.cellW = w < 900 ? 84 : 104;
    L.cellH = L.cellW + 8;
    L.cols = L.gw / L.cellW;
    if (L.cols < 1) L.cols = 1;
    L.navBtnW = L.navH - 8;
    L.backX = x + 8;
    L.fwdX = L.backX + L.navBtnW + 2;
    L.upX = L.fwdX + L.navBtnW + 2;
    L.refreshX = L.upX + L.navBtnW + 2;
    L.crumbX = L.refreshX + L.navBtnW + 10;
    L.searchW = w < 900 ? 130 : 220;
    L.searchX = x + w - L.searchW - 8;
    L.crumbW = L.searchX - L.crumbX - 10;
    if (L.crumbW < 60) L.crumbW = 60;
    L.listRowH = L.fh + 12;
    L.nameX = L.gx + 30;
    L.sizeX = L.gx + L.gw - 150;
    L.typeX = L.gx + L.gw - 80;
    if (L.sizeX < L.nameX + 40) L.sizeX = L.nameX + 40;
    if (L.typeX < L.sizeX + 40) L.typeX = L.sizeX + 40;
}

// UTF-8 aware truncation: never split a multi-byte character.
static int utf8_len(u8 c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static void fit(const char* src, char* dst, usize cap, int maxChars)
{
    if (!src) { dst[0] = 0; return; }
    usize n = 0;
    int chars = 0;
    while (src[n]) {
        int cl = utf8_len((u8)src[n]);
        if (n + (usize)cl + 3 >= cap || chars >= maxChars) break;
        for (int i = 0; i < cl; ++i) dst[n + i] = src[n + i];
        n += (usize)cl;
        ++chars;
    }
    if (src[n] && chars >= maxChars && n >= 2) {
        dst[n] = '.'; dst[n + 1] = '.'; dst[n + 2] = 0;
    } else dst[n] = 0;
}

// Truncate a UTF-8 string so its rendered pixel width fits maxPx.  Chinese
// glyphs occupy 16px versus 8px for ASCII, so a character-count limit would
// overflow the breadcrumb and search box.
static void fit_px(const char* src, char* dst, usize cap, int maxPx)
{
    if (!src || maxPx <= 0 || cap < 4) { if (cap) dst[0] = 0; return; }
    usize n = 0;
    while (src[n]) {
        int cl = utf8_len((u8)src[n]);
        if (n + (usize)cl + 3 >= cap) break;
        for (int i = 0; i < cl; ++i) dst[n + i] = src[n + i];
        dst[n + cl] = 0;
        if (GpuTextWidth(dst) > maxPx) {
            if (n >= 2) { dst[n] = '.'; dst[n + 1] = '.'; dst[n + 2] = 0; }
            else dst[0] = 0;
            return;
        }
        n += (usize)cl;
    }
    dst[n] = 0;
}

static void nav_button(int bx, int by, int size, int icon, bool hover, bool enabled)
{
    u32 col = !enabled ? GpuColor(90, 94, 100) :
              hover ? GpuColor(88, 120, 156) : GpuColor(52, 56, 64);
    GpuGlassPanel(bx, by, size, size, 6,
                  col, hover ? (u8)150 : (u8)100, 4,
                  GpuColor(210, 226, 244), hover ? (u8)60 : (u8)26,
                  GpuColor(255, 255, 255), hover ? (u8)48 : (u8)24);
    if (enabled) IconDraw(icon, bx + (size - 20) / 2, by + (size - 20) / 2, 20);
}

static void cmd_button(int bx, int by, int bw, int bh, int icon, const char* label,
                       bool hover, int fh)
{
    GpuGlassPanel(bx, by, bw, bh, 6,
                  hover ? GpuColor(88, 120, 156) : GpuColor(50, 54, 62),
                  hover ? (u8)148 : (u8)96, 4,
                  GpuColor(210, 226, 244), hover ? (u8)58 : (u8)24,
                  GpuColor(255, 255, 255), hover ? (u8)46 : (u8)22);
    if (icon >= 0) IconDraw(icon, bx + 5, by + (bh - 20) / 2, 20);
    int tx = bx + (icon >= 0 ? 28 : 8);
    char txt[32];
    fit(label, txt, sizeof(txt), 12);
    GpuDrawText(txt, tx, by + (bh - fh) / 2, GpuColor(220, 226, 232));
}

struct NavItem { const char* label; int icon; int view; };
static const NavItem kQuick[] = {
    { "下载", ICON_DOWNLOAD, FV_DOWNLOADS },
    { "文档", ICON_DOCUMENTS, FV_DOCS },
    { "图片", ICON_PICTURES, FV_IMAGES },
    { "音乐", ICON_MUSIC, FV_MUSIC },
    { "视频", ICON_VIDEO, FV_VIDEO },
    { "回收站", ICON_RECYCLE, FV_TRASH },
};
static const NavItem kPc[] = {
    { "此电脑", ICON_COMPUTER, FV_COMPUTER },
    { "NOVAOS (F:)", ICON_DRIVE, FV_BOOT },
    { "NOVA-DATA (G:)", ICON_DRIVE, FV_NTFS },
};

static void draw_nav_pane(const FLayout& L, int mx, int my)
{
    GpuFillRectAlpha(L.x, L.y + L.navH + L.cmdH, L.paneW,
                L.h - L.navH - L.cmdH, GpuColor(26, 29, 35), 150);
    GpuFillRect(L.x + L.paneW - 1, L.y + L.navH + L.cmdH, 1,
                L.h - L.navH - L.cmdH, GpuColor(96, 106, 122));
    int yy = L.y + L.navH + L.cmdH + 8;
    const int rowH = L.fh + 12;
    GpuDrawText("快速访问", L.x + 12, yy, GpuColor(130, 138, 148));
    yy += rowH;
    for (unsigned i = 0; i < sizeof(kQuick) / sizeof(kQuick[0]) && yy < L.y + L.h - 20; ++i) {
        bool sel = g_view == kQuick[i].view;
        bool hover = mx >= L.x + 4 && mx < L.x + L.paneW - 4 &&
                     my >= yy - 2 && my < yy + rowH - 2;
        if (sel || hover)
            GpuGlassPanel(L.x + 4, yy - 2, L.paneW - 8, rowH - 2, 6,
                          sel ? GpuColor(64, 124, 178) : GpuColor(66, 70, 80),
                          sel ? (u8)140 : (u8)96, 4,
                          GpuColor(210, 230, 250), sel ? (u8)54 : (u8)24,
                          GpuColor(255, 255, 255), sel ? (u8)40 : (u8)20);
        IconDraw(kQuick[i].icon, L.x + 10, yy - 2, 18);
        GpuDrawText(kQuick[i].label, L.x + 34, yy,
                    sel ? GpuColor(235, 245, 255) : GpuColor(205, 211, 218));
        yy += rowH;
    }
    yy += 6;
    GpuDrawText("此电脑", L.x + 12, yy, GpuColor(130, 138, 148));
    yy += rowH;
    for (unsigned i = 0; i < sizeof(kPc) / sizeof(kPc[0]) && yy < L.y + L.h - 20; ++i) {
        bool sel = g_view == kPc[i].view;
        bool hover = mx >= L.x + 4 && mx < L.x + L.paneW - 4 &&
                     my >= yy - 2 && my < yy + rowH - 2;
        if (sel || hover)
            GpuGlassPanel(L.x + 4, yy - 2, L.paneW - 8, rowH - 2, 6,
                          sel ? GpuColor(64, 124, 178) : GpuColor(66, 70, 80),
                          sel ? (u8)140 : (u8)96, 4,
                          GpuColor(210, 230, 250), sel ? (u8)54 : (u8)24,
                          GpuColor(255, 255, 255), sel ? (u8)40 : (u8)20);
        IconDraw(kPc[i].icon, L.x + 10, yy - 2, 18);
        char txt[32];
        fit_px(kPc[i].label, txt, sizeof(txt), L.paneW - 40);
        GpuDrawText(txt, L.x + 34, yy,
                    sel ? GpuColor(235, 245, 255) : GpuColor(205, 211, 218));
        yy += rowH;
    }
}

static void draw_list(const FLayout& L, int mx, int my)
{
    GpuFillRect(L.gx - 8, L.gy - 4, L.gw + 8, L.gh + 4, GpuColor(27, 27, 30));
    // Column header.
    GpuFillRect(L.gx - 8, L.gy - 4, L.gw + 8, L.listRowH, GpuColor(38, 38, 42));
    const char* sortMark = g_sortAsc ? "^" : "v";
    char head[64];
    format(head, sizeof(head), "名称 %s", g_sort == 0 ? sortMark : "");
    GpuDrawText(head, L.nameX - 22, L.gy - 2, GpuColor(185, 192, 200));
    format(head, sizeof(head), "大小 %s", g_sort == 1 ? sortMark : "");
    GpuDrawText(head, L.sizeX, L.gy - 2, GpuColor(185, 192, 200));
    format(head, sizeof(head), "类型 %s", g_sort == 2 ? sortMark : "");
    GpuDrawText(head, L.typeX, L.gy - 2, GpuColor(185, 192, 200));
    GpuFillRect(L.gx - 8, L.gy + L.listRowH - 5, L.gw + 8, 1, GpuColor(58, 58, 64));

    int y0 = L.gy + L.listRowH - 2;
    for (int i = 0; i < g_count; ++i) {
        int ry = y0 + i * L.listRowH;
        if (ry > L.gy + L.gh) break;
        bool sel = i == g_sel;
        bool hover = mx >= L.gx - 8 && mx < L.gx + L.gw &&
                     my >= ry && my < ry + L.listRowH;
        if (sel || hover)
            GpuFillRect(L.gx - 8, ry, L.gw + 8, L.listRowH,
                        sel ? GpuColor(45, 82, 110) : GpuColor(50, 51, 56));
        IconDraw(g_entries[i].icon, L.gx - 4, ry + 1, L.listRowH - 4);
        char name[64];
        fit_px(g_entries[i].name, name, sizeof(name), L.sizeX - L.nameX - 8);
        GpuDrawText(name, L.nameX, ry + (L.listRowH - L.fh) / 2,
                    sel ? GpuColor(240, 248, 255) : GpuColor(214, 220, 226));
        char sz[24];
        if (g_entries[i].target < 0 && g_entries[i].size)
            format(sz, sizeof(sz), "%u KB", (unsigned)(g_entries[i].size / 1024));
        else
            format(sz, sizeof(sz), "%s", g_entries[i].target >= 0 ? "文件夹" : "—");
        GpuDrawText(sz, L.sizeX, ry + (L.listRowH - L.fh) / 2,
                    GpuColor(176, 184, 192));
        const char* type = icon_for(g_entries[i].name) == ICON_IMAGE ? "图像" :
                           icon_for(g_entries[i].name) == ICON_DOCUMENTS ? "文档" :
                           g_entries[i].target >= 0 ? "文件夹" : "文件";
        GpuDrawText(type, L.typeX, ry + (L.listRowH - L.fh) / 2,
                    GpuColor(176, 184, 192));
    }
    if (!g_count)
        GpuDrawText("此文件夹为空", L.gx + 10, L.gy + 10, GpuColor(140, 146, 154));
}

static void draw_grid(const FLayout& L, int mx, int my)
{
    if (!g_grid) { draw_list(L, mx, my); return; }
    GpuFillRect(L.gx - 8, L.gy - 4, L.gw + 8, L.gh + 4, GpuColor(27, 27, 30));
    int iconSize = L.cellW >= 100 ? 44 : 34;
    for (int i = 0; i < g_count; ++i) {
        int col = i % L.cols, row = i / L.cols;
        int cx = L.gx + col * L.cellW, cy = L.gy + row * L.cellH;
        if (cy > L.gy + L.gh) break;
        bool sel = i == g_sel;
        bool hover = mx >= cx && mx < cx + L.cellW && my >= cy && my < cy + L.cellH;
        if (sel || hover)
            GpuGlassPanel(cx + 2, cy + 2, L.cellW - 6, L.cellH - 6, 8,
                          sel ? GpuColor(56, 122, 178) : GpuColor(64, 68, 78),
                          sel ? (u8)128 : (u8)88, 5,
                          GpuColor(210, 230, 250), sel ? (u8)52 : (u8)24,
                          GpuColor(255, 255, 255), sel ? (u8)40 : (u8)20);
        IconDraw(g_entries[i].icon, cx + (L.cellW - iconSize) / 2 - 2,
                 cy + 10, iconSize);
        char txt[64];
        fit_px(g_entries[i].name, txt, sizeof(txt), L.cellW - 8);
        int tw = GpuTextWidth(txt);
        int tx = cx + (L.cellW - tw) / 2;
        if (tx < cx + 4) tx = cx + 4;
        GpuDrawText(txt, tx, cy + 14 + iconSize,
                    sel ? GpuColor(240, 248, 255) : GpuColor(215, 220, 226));
    }
    if (!g_count)
        GpuDrawText("此文件夹为空", L.gx + 10, L.gy + 10, GpuColor(140, 146, 154));
}

static void draw_details(const FLayout& L, int mx, int my)
{
    if (L.detailsW <= 0) return;
    int dx = L.x + L.w - L.detailsW;
    GpuFillRect(dx, L.y + L.navH + L.cmdH, L.detailsW,
                L.h - L.navH - L.cmdH, GpuColor(32, 32, 36));
    GpuFillRect(dx, L.y + L.navH + L.cmdH, 1,
                L.h - L.navH - L.cmdH, GpuColor(56, 56, 62));
    const FEntry* e = g_sel >= 0 && g_sel < g_count ? &g_entries[g_sel] : nullptr;
    int pw = L.detailsW - 32;
    int ph = pw > 180 ? 130 : 100;
    int py = L.y + L.navH + L.cmdH + 14;
    GpuFillRoundRect(dx + 16, py, pw, ph, 6, GpuColor(24, 38, 52));
    if (e) IconDraw(e->icon, dx + (L.detailsW - 80) / 2, py + (ph - 80) / 2, 80);
    else IconDraw(ICON_FOLDER, dx + (L.detailsW - 80) / 2, py + (ph - 80) / 2, 80);
    py += ph + 12;
    char line[128];
    fit_px(e ? e->name : view_name(g_view), line, sizeof(line), L.detailsW - 28);
    GpuDrawText(line, dx + 16, py, GpuColor(232, 238, 244));
    py += L.fh + 14;
    GpuFillRoundRect(dx + 16, py, 74, L.fh + 10, 5, GpuColor(58, 59, 64));
    GpuDrawText("共享", dx + 34, py + 4, GpuColor(215, 222, 230));
    IconDraw(ICON_SHARE, dx + 20, py + 3, 14);
    py += L.fh + 26;
    GpuDrawText("详细信息", dx + 16, py, GpuColor(160, 170, 182));
    py += L.fh + 12;
    format(line, sizeof(line), "类型          %s",
           !e ? "文件夹" : icon_for(e->name) == ICON_IMAGE ? "JPG 文件" : "文件");
    GpuDrawText(line, dx + 16, py, GpuColor(205, 212, 220));
    py += L.fh + 10;
    format(line, sizeof(line), "大小          %u KB", (unsigned)(e ? e->size / 1024 : 0));
    GpuDrawText(line, dx + 16, py, GpuColor(205, 212, 220));
    py += L.fh + 10;
    GpuDrawText("位置          D:\\lume\\Wallpapers", dx + 16, py, GpuColor(205, 212, 220));
    py += L.fh + 18;
    bool hover = mx >= dx + 16 && mx < dx + 90 && my >= py && my < py + L.fh + 12;
    GpuFillRoundRect(dx + 16, py, 74, L.fh + 12, 5,
                     hover ? GpuColor(82, 84, 90) : GpuColor(58, 59, 64));
    IconDraw(ICON_SETTINGS, dx + 20, py + 3, 14);
    GpuDrawText("属性", dx + 40, py + 5, GpuColor(215, 222, 230));
}

// ---------------------------------------------------------------------------
// Context menu / properties overlay
// ---------------------------------------------------------------------------
struct MenuItem { int icon; const char* label; int id; };
static const MenuItem k_itemMenu[] = {
    { ICON_FOLDER,   "打开",        0 },
    { ICON_CUT,      "剪切",        1 },
    { ICON_COPY,     "复制",        2 },
    { ICON_PASTE,    "粘贴",        3 },
    { ICON_DELETE,   "删除",        4 },
    { ICON_SETTINGS, "属性",        5 },
};
static const MenuItem k_blankMenu[] = {
    { ICON_PLUS,     "新建文件夹",  6 },
    { ICON_PASTE,    "粘贴",        3 },
    { ICON_SORT,     "排序方式",    7 },
    { ICON_REFRESH,  "刷新",        8 },
};

static int menu_count()
{
    return g_menuSel >= 0 ? (int)(sizeof(k_itemMenu) / sizeof(k_itemMenu[0]))
                          : (int)(sizeof(k_blankMenu) / sizeof(k_blankMenu[0]));
}

static const MenuItem* menu_items()
{
    return g_menuSel >= 0 ? k_itemMenu : k_blankMenu;
}

static void draw_context_menu()
{
    int n = menu_count();
    int rowH = GpuTextHeight(1) + 14;
    int w = g_menuW, h = n * rowH + 8;
    GpuFillRoundRect(g_menuX + 3, g_menuY + 4, w, h, 8, GpuColor(0, 0, 0));
    GpuGlassPanel(g_menuX, g_menuY, w, h, 10,
                  GpuColor(38, 42, 50), 205, 18,
                  GpuColor(200, 216, 236), 56,
                  GpuColor(255, 255, 255), 34);
    const MenuItem* items = menu_items();
    for (int i = 0; i < n; ++i) {
        int ry = g_menuY + 4 + i * rowH;
        if (i == g_menuHover)
            GpuGlassPanel(g_menuX + 3, ry, w - 6, rowH, 6,
                          GpuColor(70, 122, 172), 130, 4,
                          GpuColor(210, 230, 250), 50,
                          GpuColor(255, 255, 255), 34);
        IconDraw(items[i].icon, g_menuX + 8, ry + (rowH - 18) / 2, 18);
        GpuDrawText(items[i].label, g_menuX + 34, ry + (rowH - GpuTextHeight(1)) / 2,
                    GpuColor(226, 232, 238));
    }
}

static void draw_properties(const FLayout& L, int mx, int my)
{
    int pw = L.gw < 460 ? L.gw - 40 : 460;
    int ph = L.gh < 360 ? L.gh - 40 : 360;
    int px = L.gx + (L.gw - pw) / 2;
    int py = L.gy + (L.gh - ph) / 2;
    GpuFillRoundRect(px + 4, py + 6, pw, ph, 10, GpuColor(0, 0, 0));
    GpuGlassPanel(px, py, pw, ph, 12,
                  GpuColor(34, 38, 46), 205, 20,
                  GpuColor(200, 216, 236), 60,
                  GpuColor(255, 255, 255), 38);
    int th = L.fh + 24;
    GpuFillRoundRectAlpha(px, py, pw, th, 10, GpuColor(52, 58, 68), 180);
    GpuDrawText("属性", px + 16, py + (th - L.fh) / 2, GpuColor(234, 238, 244));
    int cx = px + pw - 10 - L.fh, cy = py + 8;
    GpuDrawLine(cx, cy, cx + L.fh, cy + L.fh, GpuColor(220, 224, 230));
    GpuDrawLine(cx + L.fh, cy, cx, cy + L.fh, GpuColor(220, 224, 230));

    const FEntry* e = (g_menuSel >= 0 && g_menuSel < g_count) ? &g_entries[g_menuSel] : nullptr;
    int iy = py + th + 20;
    if (e) IconDraw(e->icon, px + 20, iy, 64);
    else IconDraw(ICON_FOLDER, px + 20, iy, 64);
    char line[192];
    fit_px(e ? e->name : view_name(g_view), line, sizeof(line), pw - 110);
    GpuDrawText(line, px + 96, iy + 6, GpuColor(236, 240, 246));
    iy += 84;
    GpuFillRect(px + 16, iy, pw - 32, 1, GpuColor(70, 70, 78));
    iy += 14;
    const char* rows[][2] = {
        { "类型", e ? (icon_for(e->name) == ICON_IMAGE ? "图像文件" :
                       icon_for(e->name) == ICON_DOCUMENTS ? "文本文档" : "文件") : "文件夹" },
        { "位置", view_name(g_view) },
        { "大小", e ? (e->size ? "见详细信息" : "0 KB") : "—" },
        { "创建时间", "2026/12/06" },
    };
    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        GpuDrawText(rows[i][0], px + 20, iy, GpuColor(160, 168, 178));
        GpuDrawText(rows[i][1], px + 96, iy, GpuColor(210, 216, 224));
        iy += L.fh + 14;
    }
    int bx = px + pw - 96, by = py + ph - L.fh - 22;
    bool hover = mx >= bx && mx < bx + 80 && my >= by && my < by + L.fh + 14;
    GpuFillRoundRect(bx, by, 80, L.fh + 14, 5, hover ? GpuColor(80, 82, 90) : GpuColor(58, 59, 64));
    GpuDrawText("确定", bx + 24, by + 6, GpuColor(226, 232, 238));
}

void FilesDraw(int x, int y, int w, int h, int mx, int my)
{
    if (w < 120 || h < 100) return;
    FLayout L;
    layout(x, y, w, h, L);
    g_lastX = x; g_lastY = y; g_lastW = w; g_lastH = h;
    // Dark frosted surface: translucent wash over the window's blurred body,
    // so the wallpaper colour permeates the card grid without hurting text.
    GpuFillRectAlpha(x, y, w, h, GpuColor(24, 27, 33), 176);

    // Navigation strip (glass).
    GpuFillRectAlpha(x, y, w, L.navH, GpuColor(44, 48, 56), 170);
    GpuFillRect(x, y + L.navH - 1, w, 1, GpuColor(96, 106, 122));
    int by = y + 4;
    nav_button(L.backX, by, L.navBtnW, ICON_BACK,
               mx >= L.backX && mx < L.backX + L.navBtnW && my >= by && my < by + L.navBtnW,
               g_histP > 0);
    nav_button(L.fwdX, by, L.navBtnW, ICON_FORWARD,
               mx >= L.fwdX && mx < L.fwdX + L.navBtnW && my >= by && my < by + L.navBtnW,
               g_histP + 1 < g_histN);
    nav_button(L.upX, by, L.navBtnW, ICON_UP,
               mx >= L.upX && mx < L.upX + L.navBtnW && my >= by && my < by + L.navBtnW,
               g_view != FV_COMPUTER);
    nav_button(L.refreshX, by, L.navBtnW, ICON_REFRESH,
               mx >= L.refreshX && mx < L.refreshX + L.navBtnW && my >= by && my < by + L.navBtnW,
               true);
    GpuGlassPanel(L.crumbX, by + 1, L.crumbW, L.navBtnW - 2, 7,
                  GpuColor(38, 42, 50), 120, 4,
                  GpuColor(200, 216, 236), 30,
                  GpuColor(255, 255, 255), 22);
    IconDraw(ICON_COMPUTER, L.crumbX + 6, by + 5, 18);
    char crumb[128];
    if (g_view == FV_COMPUTER)
        format(crumb, sizeof(crumb), "此电脑", view_name(g_view));
    else
        format(crumb, sizeof(crumb), "此电脑  >  %s", view_name(g_view));
    char fitCrumb[96];
    fit_px(crumb, fitCrumb, sizeof(fitCrumb), L.crumbW - 12);
    GpuDrawText(fitCrumb, L.crumbX + 30, by + (L.navBtnW - L.fh) / 2, GpuColor(226, 232, 238));
    GpuFillRoundRect(L.searchX, by + 1, L.searchW, L.navBtnW - 2, 5,
                     g_searchFocus ? GpuColor(48, 60, 72) : GpuColor(32, 32, 35));
    IconDraw(ICON_SEARCH, L.searchX + 6, by + 5, 16);
    char hint[64];
    if (g_search[0])
        format(hint, sizeof(hint), "%s", g_search);
    else
        format(hint, sizeof(hint), "在 %s 中搜索", view_name(g_view));
    char fhint[48];
    fit_px(hint, fhint, sizeof(fhint), L.searchW - 30);
    GpuDrawText(fhint, L.searchX + 26, by + (L.navBtnW - L.fh) / 2,
                g_search[0] ? GpuColor(226, 232, 238) : GpuColor(150, 158, 168));
    if (g_searchFocus)
        GpuFillRect(L.searchX + 26 + GpuTextWidth(fhint) + 1, by + 5, 1,
                    L.navBtnW - 10, GpuColor(180, 200, 220));
    GpuFillRect(x, y + L.navH - 1, w, 1, GpuColor(60, 60, 66));

    // Command bar.
    int cy = y + L.navH;
    GpuFillRect(x, cy, w, L.cmdH, GpuColor(38, 38, 42));
    int bh = L.cmdH - 8, bx = x + 8;
    struct Cmd { int icon; const char* label; int id; int width; };
    static const Cmd cmds[] = {
        { ICON_PLUS, "新建", 0, 76 }, { ICON_CUT, "", 1, 36 }, { ICON_COPY, "", 2, 36 },
        { ICON_PASTE, "", 3, 36 }, { ICON_DELETE, "", 4, 36 },
        { ICON_SORT, "排序", 5, 76 }, { ICON_GRID, "查看", 6, 76 },
    };
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[i]); ++i) {
        int bw = cmds[i].width;
        bool hover = mx >= bx && mx < bx + bw && my >= cy + 4 && my < cy + 4 + bh;
        cmd_button(bx, cy + 4, bw, bh, cmds[i].icon, cmds[i].label, hover, L.fh);
        bx += bw + 4;
    }
    GpuFillRect(x + w - 1, cy, 1, L.cmdH, GpuColor(60, 60, 66));
    GpuFillRect(x, cy + L.cmdH - 1, w, 1, GpuColor(60, 60, 66));

    draw_nav_pane(L, mx, my);
    draw_grid(L, mx, my);
    draw_details(L, mx, my);

    // Status bar.
    int sy = y + h - L.statusH;
    GpuFillRect(x, sy, w, L.statusH, GpuColor(35, 35, 39));
    char status[128];
    format(status, sizeof(status), "%d 个项目   %s%d 个项目   %u KB",
           g_count, g_sel >= 0 ? "选中 " : "", g_sel >= 0 ? 1 : 0,
           (unsigned)(g_sel >= 0 ? g_entries[g_sel].size / 1024 : 0));
    GpuDrawText(status, x + 12, sy + (L.statusH - L.fh) / 2, GpuColor(165, 172, 180));

    // Overlays draw last so they sit above the file grid and details pane.
    if (g_overlay == OV_MENU) draw_context_menu();
    else if (g_overlay == OV_PROPS) draw_properties(L, mx, my);
}

// Resolve which entry is under a point, in either view mode.
static int entry_at(const FLayout& L, int mx, int my)
{
    if (mx < L.gx || mx >= L.gx + L.gw || my < L.gy || my >= L.gy + L.gh)
        return -1;
    if (!g_grid) {
        int i = (my - (L.gy + L.listRowH - 2)) / L.listRowH;
        return (i >= 0 && i < g_count) ? i : -1;
    }
    int col = (mx - L.gx) / L.cellW, row = (my - L.gy) / L.cellH;
    int i = row * L.cols + col;
    return (i >= 0 && i < g_count) ? i : -1;
}

static void cmd_copy(bool cut)
{
    if (g_sel < 0 || g_sel >= g_count) return;
    FEntry& e = g_entries[g_sel];
    strncpy(g_clipName, e.name, sizeof(g_clipName) - 1);
    g_clipName[sizeof(g_clipName) - 1] = 0;
    g_clipIcon = e.icon;
    g_clipSize = e.size;
    g_clipValid = true;
    g_clipCut = cut;
}

static void cmd_paste()
{
    if (!g_clipValid || g_extraCount >= (int)(sizeof(g_extras) / sizeof(g_extras[0])))
        return;
    ExtraEntry& x = g_extras[g_extraCount++];
    memset(&x, 0, sizeof(x));
    strncpy(x.e.name, g_clipName, sizeof(x.e.name) - 1);
    x.e.icon = g_clipIcon;
    x.e.size = g_clipSize;
    x.e.target = -1;
    x.view = g_view;
    g_clipCut = false;               // a cut becomes a copy after one paste
    refresh();
}

static void cmd_delete()
{
    if (g_sel < 0 || g_sel >= g_count) return;
    const char* name = g_entries[g_sel].name;
    if (g_trash.count < (int)(sizeof(g_trash.items) / sizeof(g_trash.items[0]))) {
        strncpy(g_trash.items[g_trash.count++], name, 63);
        g_trash.items[g_trash.count - 1][63] = 0;
    }
    if (g_hidden.count < (int)(sizeof(g_hidden.items) / sizeof(g_hidden.items[0]))) {
        strncpy(g_hidden.items[g_hidden.count++], name, 63);
        g_hidden.items[g_hidden.count - 1][63] = 0;
    }
    refresh();
}

static void run_menu(int id)
{
    switch (id) {
    case 0:                          // open
        if (g_menuSel >= 0 && g_menuSel < g_count &&
            g_entries[g_menuSel].target >= 0)
            FilesOpen(g_entries[g_menuSel].target);
        break;
    case 1: cmd_copy(true); break;
    case 2: cmd_copy(false); break;
    case 3: cmd_paste(); break;
    case 4: cmd_delete(); break;
    case 5: g_overlay = OV_PROPS; return;
    case 6:                          // new folder (local only)
        if (g_extraCount < (int)(sizeof(g_extras) / sizeof(g_extras[0]))) {
            ExtraEntry& x = g_extras[g_extraCount++];
            memset(&x, 0, sizeof(x));
            strcpy(x.e.name, "新建文件夹");
            x.e.icon = ICON_FOLDER;
            x.e.target = -1;
            x.view = g_view;
            refresh();
        }
        break;
    case 7: FilesToggleView(); break;
    case 8: refresh(); break;
    }
    g_overlay = OV_NONE;
}

// Handle a click while an overlay is on screen.  Returns true if consumed.
static bool overlay_click(int mx, int my)
{
    if (g_overlay == OV_PROPS) {
        g_overlay = OV_NONE;         // any click dismisses the dialog
        return true;
    }
    if (g_overlay == OV_MENU) {
        int n = menu_count();
        int rowH = GpuTextHeight(1) + 14;
        if (mx >= g_menuX && mx < g_menuX + g_menuW &&
            my >= g_menuY && my < g_menuY + n * rowH + 8) {
            int i = (my - g_menuY - 4) / rowH;
            if (i >= 0 && i < n) run_menu(menu_items()[i].id);
            else g_overlay = OV_NONE;
        } else {
            g_overlay = OV_NONE;     // click outside dismisses
        }
        return true;
    }
    return false;
}

// Open a file entry in the matching app based on its extension.  Word files
// go to the ported rust-office engine (OFFICE.EXE), images to PAINT.EXE.
static void open_file_entry(const FEntry& e)
{
    const char* name = e.name;
    const char* dot = name;
    while (*dot && *dot != '.') ++dot;
    if (*dot) ++dot;
    bool image = false;
    if (strncmp(dot, "pic", 3) == 0 || strncmp(dot, "bmp", 3) == 0 ||
        strncmp(dot, "png", 3) == 0 || strncmp(dot, "jpg", 3) == 0)
        image = true;
    if (image)
        ShellLaunchApp("PAINT.EXE", name);
    else
        ShellLaunchApp("OFFICE.EXE", name);
}

void FilesClick(int mx, int my)
{
    if (overlay_click(mx, my)) return;

    int idx = WmIndexByKind(WM_FILES);
    if (idx < 0) return;
    WmWindow* win = WmAt(idx);
    if (!win || win->minimized) return;
    int radius = GpuWidth() < 1440 ? 8 : 12;
    int inset = radius - 2;
    FLayout L;
    layout(win->x + inset, win->y + WmTitleHeight(),
           win->w - 2 * inset, win->h - WmTitleHeight() - inset, L);
    int by = L.y + 4, bs = L.navBtnW;
    if (mx >= L.backX && mx < L.backX + bs && my >= by && my < by + bs) {
        if (g_histP > 0) { --g_histP; g_view = g_hist[g_histP]; refresh(); }
        return;
    }
    if (mx >= L.fwdX && mx < L.fwdX + bs && my >= by && my < by + bs) {
        if (g_histP + 1 < g_histN) { ++g_histP; g_view = g_hist[g_histP]; refresh(); }
        return;
    }
    if (mx >= L.upX && mx < L.upX + bs && my >= by && my < by + bs) {
        FilesOpen(FV_COMPUTER); return;
    }
    if (mx >= L.refreshX && mx < L.refreshX + bs && my >= by && my < by + bs) {
        refresh(); return;
    }
    // Search box toggles keyboard focus.
    if (mx >= L.searchX && mx < L.searchX + L.searchW &&
        my >= by && my < by + bs) {
        g_searchFocus = !g_searchFocus;
        return;
    }
    // Command bar buttons.
    int cy = L.y + L.navH;
    int bh = L.cmdH - 8, bx = L.x + 8;
    static const int cmdWidths[] = { 76, 36, 36, 36, 36, 76, 76 };
    static const int cmdIds[] = { -1, 1, 2, 3, 4, 7, 6 };
    for (unsigned i = 0; i < sizeof(cmdIds) / sizeof(cmdIds[0]); ++i) {
        if (mx >= bx && mx < bx + cmdWidths[i] &&
            my >= cy + 4 && my < cy + 4 + bh) {
            if (cmdIds[i] == -1) run_menu(6);        // new folder
            else run_menu(cmdIds[i]);
            g_searchFocus = false;
            return;
        }
        bx += cmdWidths[i] + 4;
    }
    int rowH = L.fh + 12;
    int yy = L.y + L.navH + L.cmdH + 8 + rowH;
    for (unsigned i = 0; i < sizeof(kQuick) / sizeof(kQuick[0]); ++i, yy += rowH)
        if (mx >= L.x + 4 && mx < L.x + L.paneW - 4 && my >= yy - 2 && my < yy + rowH - 2) {
            FilesOpen(kQuick[i].view); return;
        }
    yy += 6 + rowH;
    for (unsigned i = 0; i < sizeof(kPc) / sizeof(kPc[0]); ++i, yy += rowH)
        if (mx >= L.x + 4 && mx < L.x + L.paneW - 4 && my >= yy - 2 && my < yy + rowH - 2) {
            FilesOpen(kPc[i].view); return;
        }
    // Details pane "属性" button.
    if (L.detailsW > 0) {
        int px = L.x + L.w - L.detailsW;
        int pyBase = L.y + L.navH + L.cmdH + 14;
        int pw = L.detailsW - 32, ph = pw > 180 ? 130 : 100;
        int ay = pyBase + ph + 12 + L.fh + 14 + L.fh + 26 + L.fh + 12 + L.fh + 10 + L.fh + 10 + L.fh + 18;
        if (mx >= px + 16 && mx < px + 90 && my >= ay && my < ay + L.fh + 12) {
            g_overlay = OV_PROPS; return;
        }
    }
    int i = entry_at(L, mx, my);
    if (i >= 0) {
        g_sel = i;
        g_searchFocus = false;
        if (g_entries[i].target >= 0) {
            FilesOpen(g_entries[i].target);
        } else {
            // Double-click a file (within 500ms on the same entry) opens it.
            u64 now = TimerTicks();
            if (g_lastClickIdx == i && now - g_lastClickTick < 500 && g_entries[i].size >= 0)
                open_file_entry(g_entries[i]);
            g_lastClickIdx = i;
            g_lastClickTick = now;
        }
    } else {
        g_searchFocus = false;
        g_lastClickIdx = -1;
    }
}

void FilesRightClick(int mx, int my)
{
    if (overlay_click(mx, my)) return;
    int idx = WmIndexByKind(WM_FILES);
    if (idx < 0) return;
    WmWindow* win = WmAt(idx);
    if (!win || win->minimized) return;
    int radius = GpuWidth() < 1440 ? 8 : 12;
    int inset = radius - 2;
    FLayout L;
    layout(win->x + inset, win->y + WmTitleHeight(),
           win->w - 2 * inset, win->h - WmTitleHeight() - inset, L);
    int i = entry_at(L, mx, my);
    g_menuSel = i;
    if (i >= 0) g_sel = i;
    int n = menu_count();
    int rowH = GpuTextHeight(1) + 14;
    int mw = 150, mh = n * rowH + 8;
    g_menuX = mx; g_menuY = my;
    if (g_menuX + mw > L.x + L.w - 4) g_menuX = L.x + L.w - mw - 4;
    if (g_menuY + mh > L.y + L.h - 4) g_menuY = L.y + L.h - mh - 4;
    g_menuW = mw; g_menuH = mh;
    g_menuHover = -1;
    g_overlay = OV_MENU;
}

bool FilesOverlayActive()
{
    return g_overlay != OV_NONE;
}

void FilesDismissOverlay()
{
    g_overlay = OV_NONE;
    g_searchFocus = false;
}

void FilesToggleView()
{
    g_grid = !g_grid;
    g_overlay = OV_NONE;
}

const char* FilesSelectedName()
{
    return (g_sel >= 0 && g_sel < g_count) ? g_entries[g_sel].name : nullptr;
}

void FilesKey(int key, bool ctrl)
{
    if (ctrl) {
        if (key == 'c' || key == 'C') cmd_copy(false);
        else if (key == 'x' || key == 'X') cmd_copy(true);
        else if (key == 'v' || key == 'V') cmd_paste();
        return;
    }
    if (g_searchFocus) {
        if (key == '\b') {
            usize n = strlen(g_search);
            if (n > 0) g_search[n - 1] = 0;
        } else if (key == '\n' || key == '\r' || key == 27) {
            g_searchFocus = false;
        } else if (key >= 32 && key < 127 && strlen(g_search) < 60) {
            usize n = strlen(g_search);
            g_search[n] = (char)key;
            g_search[n + 1] = 0;
        }
        refresh();
        return;
    }
    if (key == 46)                   // Delete
        cmd_delete();
    else if (key == 27)              // Escape clears search / selection
    {
        if (g_search[0]) { g_search[0] = 0; refresh(); }
        else g_sel = -1;
    }
}
