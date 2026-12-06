#include "files.h"
#include "gpu.h"
#include "icons.h"
#include "bootfs.h"
#include "ntfs.h"
#include "format.h"
#include "wm.h"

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

static void refresh()
{
    g_count = 0;
    g_sel = -1;
    switch (g_view) {
    case FV_COMPUTER:
        add_entry("下载", 0, ICON_DOWNLOAD, FV_DOWNLOADS);
        add_entry("文档", 0, ICON_DOCUMENTS, FV_DOCS);
        add_entry("图片", 0, ICON_PICTURES, FV_IMAGES);
        add_entry("音乐", 0, ICON_MUSIC, FV_MUSIC);
        add_entry("视频", 0, ICON_VIDEO, FV_VIDEO);
        add_entry("回收站", 0, ICON_RECYCLE, FV_TRASH);
        add_entry("系统 (C:)", 0, ICON_DRIVE, -1);
        add_entry("软件 (D:)", 0, ICON_DRIVE, -1);
        add_entry("NOVAOS (F:)", 0, ICON_DRIVE, FV_BOOT);
        add_entry("NOVA-DATA (G:)", 0, ICON_DRIVE, FV_NTFS);
        break;
    case FV_BOOT:
        for (int i = 0; i < BootFsCount(); ++i)
            add_entry(BootFsName(i), BootFsSize(i), icon_for(BootFsName(i)), -1);
        break;
    case FV_NTFS: {
        char names[128][64];
        u64 sizes[128];
        int n = NtfsRootSnapshot(names, sizes, 128);
        for (int i = 0; i < n; ++i)
            add_entry(names[i], sizes[i], icon_for(names[i]), -1);
        break;
    }
    case FV_TRASH:
        break;
    default:
        for (int i = 0; i < BootFsCount(); ++i)
            if (wants(g_view, BootFsName(i)))
                add_entry(BootFsName(i), BootFsSize(i), icon_for(BootFsName(i)), -1);
        {
            char names[128][64];
            u64 sizes[128];
            int n = NtfsRootSnapshot(names, sizes, 128);
            for (int i = 0; i < n; ++i)
                if (wants(g_view, names[i]))
                    add_entry(names[i], sizes[i], icon_for(names[i]), -1);
        }
        break;
    }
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
              hover ? GpuColor(70, 74, 82) : GpuColor(52, 54, 60);
    GpuFillRoundRect(bx, by, size, size, 4, col);
    if (enabled) IconDraw(icon, bx + (size - 20) / 2, by + (size - 20) / 2, 20);
}

static void cmd_button(int bx, int by, int bw, int bh, int icon, const char* label,
                       bool hover, int fh)
{
    GpuFillRoundRect(bx, by, bw, bh, 4, hover ? GpuColor(70, 74, 82) : GpuColor(48, 49, 54));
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
    GpuFillRect(L.x, L.y + L.navH + L.cmdH, L.paneW,
                L.h - L.navH - L.cmdH, GpuColor(32, 32, 36));
    GpuFillRect(L.x + L.paneW - 1, L.y + L.navH + L.cmdH, 1,
                L.h - L.navH - L.cmdH, GpuColor(56, 56, 62));
    int yy = L.y + L.navH + L.cmdH + 8;
    const int rowH = L.fh + 12;
    GpuDrawText("快速访问", L.x + 12, yy, GpuColor(130, 138, 148));
    yy += rowH;
    for (unsigned i = 0; i < sizeof(kQuick) / sizeof(kQuick[0]) && yy < L.y + L.h - 20; ++i) {
        bool sel = g_view == kQuick[i].view;
        bool hover = mx >= L.x + 4 && mx < L.x + L.paneW - 4 &&
                     my >= yy - 2 && my < yy + rowH - 2;
        if (sel || hover)
            GpuFillRoundRect(L.x + 4, yy - 2, L.paneW - 8, rowH - 2, 4,
                             sel ? GpuColor(52, 76, 96) : GpuColor(58, 59, 64));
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
            GpuFillRoundRect(L.x + 4, yy - 2, L.paneW - 8, rowH - 2, 4,
                             sel ? GpuColor(52, 76, 96) : GpuColor(58, 59, 64));
        IconDraw(kPc[i].icon, L.x + 10, yy - 2, 18);
        char txt[32];
        fit_px(kPc[i].label, txt, sizeof(txt), L.paneW - 40);
        GpuDrawText(txt, L.x + 34, yy,
                    sel ? GpuColor(235, 245, 255) : GpuColor(205, 211, 218));
        yy += rowH;
    }
}

static void draw_grid(const FLayout& L, int mx, int my)
{
    GpuFillRect(L.gx - 8, L.gy - 4, L.gw + 8, L.gh + 4, GpuColor(27, 27, 30));
    int iconSize = L.cellW >= 100 ? 44 : 34;
    for (int i = 0; i < g_count; ++i) {
        int col = i % L.cols, row = i / L.cols;
        int cx = L.gx + col * L.cellW, cy = L.gy + row * L.cellH;
        if (cy > L.gy + L.gh) break;
        bool sel = i == g_sel;
        bool hover = mx >= cx && mx < cx + L.cellW && my >= cy && my < cy + L.cellH;
        if (sel || hover)
            GpuFillRoundRect(cx + 2, cy + 2, L.cellW - 6, L.cellH - 6, 5,
                             sel ? GpuColor(45, 82, 110) : GpuColor(52, 53, 58));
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

void FilesDraw(int x, int y, int w, int h, int mx, int my)
{
    if (w < 120 || h < 100) return;
    FLayout L;
    layout(x, y, w, h, L);
    GpuFillRect(x, y, w, h, GpuColor(28, 28, 31));

    // Navigation strip.
    GpuFillRect(x, y, w, L.navH, GpuColor(43, 43, 46));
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
    GpuFillRoundRect(L.crumbX, by + 1, L.crumbW, L.navBtnW - 2, 5, GpuColor(32, 32, 35));
    IconDraw(ICON_COMPUTER, L.crumbX + 6, by + 5, 18);
    char crumb[128];
    if (g_view == FV_COMPUTER)
        format(crumb, sizeof(crumb), "此电脑", view_name(g_view));
    else
        format(crumb, sizeof(crumb), "此电脑  >  %s", view_name(g_view));
    char fitCrumb[96];
    fit_px(crumb, fitCrumb, sizeof(fitCrumb), L.crumbW - 12);
    GpuDrawText(fitCrumb, L.crumbX + 30, by + (L.navBtnW - L.fh) / 2, GpuColor(226, 232, 238));
    GpuFillRoundRect(L.searchX, by + 1, L.searchW, L.navBtnW - 2, 5, GpuColor(32, 32, 35));
    IconDraw(ICON_SEARCH, L.searchX + 6, by + 5, 16);
    char hint[64];
    format(hint, sizeof(hint), "在 %s 中搜索", view_name(g_view));
    char fhint[48];
    fit_px(hint, fhint, sizeof(fhint), L.searchW - 30);
    GpuDrawText(fhint, L.searchX + 26, by + (L.navBtnW - L.fh) / 2, GpuColor(150, 158, 168));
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
}

void FilesClick(int mx, int my)
{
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
    if (mx >= L.gx && mx < L.gx + L.gw && my >= L.gy && my < L.gy + L.gh) {
        int col = (mx - L.gx) / L.cellW, row = (my - L.gy) / L.cellH;
        int i = row * L.cols + col;
        if (i >= 0 && i < g_count) {
            g_sel = i;
            if (g_entries[i].target >= 0)
                FilesOpen(g_entries[i].target);
        }
    }
}
