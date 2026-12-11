#include "argus_render.h"

#include "gpu.h"
#include "format.h"

namespace argusui {

// --- themes ---------------------------------------------------------------
// Built on first use, NOT as static globals: GpuColor() reads g_info.bgr, which
// is still zero during static initialisation, so a global Theme would carry
// byte-swapped (or, without a C++ runtime, all-zero) colours.
static Theme g_themeLight;
static Theme g_themeDark;
static bool  g_themesReady = false;

static void build_themes()
{
    g_themeLight = Theme{
        "浅色",
        GpuColor(245, 246, 248),   // bg
        GpuColor(251, 251, 252),   // chrome
        GpuColor(255, 255, 255),   // card
        GpuColor(243, 245, 248),   // cardAlt
        GpuColor(224, 228, 234),   // border
        GpuColor(214, 219, 227),   // hairline
        GpuColor(27, 31, 39),      // text
        GpuColor(90, 98, 115),     // textDim
        GpuColor(138, 146, 166),   // textMuted
        GpuColor(47, 111, 235),    // accent
        GpuColor(224, 234, 252),   // accentSoft
        GpuColor(46, 158, 91),     // good
        GpuColor(201, 138, 46),    // warn
        GpuColor(212, 84, 78),     // bad
        GpuColor(237, 239, 243),   // track
        false,
    };
    g_themeDark = Theme{
        "深色",
        GpuColor(22, 24, 28),
        GpuColor(26, 28, 33),
        GpuColor(30, 33, 38),
        GpuColor(37, 40, 46),
        GpuColor(44, 48, 56),
        GpuColor(56, 61, 71),
        GpuColor(231, 234, 240),
        GpuColor(160, 168, 184),
        GpuColor(110, 119, 135),
        GpuColor(76, 141, 246),
        GpuColor(38, 52, 78),
        GpuColor(84, 184, 126),
        GpuColor(220, 168, 86),
        GpuColor(226, 110, 104),
        GpuColor(38, 42, 49),
        true,
    };
    g_themesReady = true;
}

static bool g_dark = false;
static bool g_savedSmall = false;
static int  g_clipX = 0, g_clipY = 0, g_clipW = 0, g_clipH = 0;

const Theme& Light()
{
    if (!g_themesReady) build_themes();
    return g_themeLight;
}

const Theme& Dark()
{
    if (!g_themesReady) build_themes();
    return g_themeDark;
}

void SetDark(bool on) { g_dark = on; }
bool IsDark() { return g_dark; }

const Theme& Current()
{
    if (!g_themesReady) build_themes();
    return g_dark ? g_themeDark : g_themeLight;
}

void Begin(int x, int y, int w, int h)
{
    g_clipX = x; g_clipY = y; g_clipW = w; g_clipH = h;
    g_savedSmall = GpuSmallFont();
    GpuSetSmallFont(true);
    GpuSetClip(x, y, w, h);
}

void End()
{
    GpuResetClip();
    GpuSetSmallFont(g_savedSmall);
}

// --- primitives -----------------------------------------------------------
void Fill(int x, int y, int w, int h, u32 color)
{
    if (w > 0 && h > 0) GpuFillRect(x, y, w, h, color);
}

void FillAlpha(int x, int y, int w, int h, u32 color, u8 alpha)
{
    if (w > 0 && h > 0) GpuFillRectAlpha(x, y, w, h, color, alpha);
}

void FillRound(int x, int y, int w, int h, int radius, u32 color)
{
    if (w <= 0 || h <= 0) return;
    if (radius > 0) GpuFillRoundRect(x, y, w, h, radius, color);
    else            GpuFillRect(x, y, w, h, color);
}

void OutlineRound(int x, int y, int w, int h, int radius, u32 color, int thickness)
{
    if (w <= 0 || h <= 0 || !color) return;
    if (radius > 0) GpuDrawRoundRect(x, y, w, h, radius, color, thickness);
    else            GpuDrawRect(x, y, w, h, color, thickness);
}

void Outline(int x, int y, int w, int h, u32 color, int thickness)
{
    if (w <= 0 || h <= 0 || !color) return;
    GpuDrawRect(x, y, w, h, color, thickness);
}

void FillCircle(int cx, int cy, int r, u32 color)
{
    if (r > 0) GpuFillCircle(cx, cy, r, color);
}

void Line(int x0, int y0, int x1, int y1, u32 color)
{
    GpuDrawLine(x0, y0, x1, y1, color);
}

void Panel(int x, int y, int w, int h, int radius, u32 fill, u32 border)
{
    if (w <= 0 || h <= 0) return;
    if (radius > 0) GpuFillRoundRect(x, y, w, h, radius, fill);
    else            GpuFillRect(x, y, w, h, fill);
    if (border) {
        if (radius > 0) GpuDrawRoundRect(x, y, w, h, radius, border, 1);
        else            GpuDrawRect(x, y, w, h, border, 1);
    }
}

void Card(int x, int y, int w, int h, int radius)
{
    const Theme& t = Current();
    Panel(x, y, w, h, radius, t.card, t.border);
}

void Well(int x, int y, int w, int h, int radius)
{
    const Theme& t = Current();
    if (radius > 0) GpuFillRoundRect(x, y, w, h, radius, t.cardAlt);
    else            GpuFillRect(x, y, w, h, t.cardAlt);
}

void HLine(int x, int y, int w, u32 color)
{
    GpuFillRect(x, y, w, 1, color);
}

void VLine(int x, int y, int h, u32 color)
{
    GpuFillRect(x, y, 1, h, color);
}

void SectionLabel(int x, int y, const char* s)
{
    const Theme& t = Current();
    Text(s, x, y, t.textMuted);
}

// --- text -----------------------------------------------------------------
void Text(const char* s, int x, int y, u32 color, int scale)
{
    if (!s || !*s) return;
    GpuDrawText(s, x, y, color, scale);
}

int Width(const char* s, int scale)
{
    if (!s) return 0;
    return GpuUtf8TextWidth(s, scale);
}

int Height(int scale)
{
    return GpuTextHeight(scale);
}

void TextCenter(const char* s, int cx, int y, u32 color, int scale)
{
    if (!s) return;
    Text(s, cx - Width(s, scale) / 2, y, color, scale);
}

void TextRight(const char* s, int rx, int y, u32 color, int scale)
{
    if (!s) return;
    Text(s, rx - Width(s, scale), y, color, scale);
}

static int utf8_seq(u8 c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    return 4;
}

int TextEllipsis(const char* s, int x, int y, int maxW, u32 color, int scale)
{
    if (!s || !*s || maxW <= 0) return 0;
    int full = Width(s, scale);
    if (full <= maxW) {
        Text(s, x, y, color, scale);
        return full;
    }
    int dotsW = Width("...", scale);
    int budget = maxW > dotsW ? maxW - dotsW : 0;
    char buf[192];
    usize o = 0;
    int used = 0;
    const char* p = s;
    while (*p && o + 4 < sizeof(buf)) {
        int n = utf8_seq((u8)*p);
        int cw = 0;
        char tmp[5];
        for (int i = 0; i < n && p[i]; ++i) tmp[i] = p[i];
        tmp[n] = 0;
        cw = Width(tmp, scale);
        if (used + cw > budget) break;
        for (int i = 0; i < n; ++i) buf[o++] = p[i];
        used += cw;
        p += n;
    }
    buf[o] = 0;
    if (o == 0) return 0;
    for (int i = 0; i < 3 && o + 1 < sizeof(buf); ++i) buf[o++] = '.';
    buf[o] = 0;
    Text(buf, x, y, color, scale);
    return used + dotsW;
}

void TextEllipsisCenter(const char* s, int cx, int y, int maxW, u32 color, int scale)
{
    if (!s) return;
    int w = Width(s, scale);
    if (w <= maxW) {
        TextCenter(s, cx, y, color, scale);
        return;
    }
    int dotsW = Width("...", scale);
    int budget = maxW > dotsW ? maxW - dotsW : 0;
    char buf[192];
    usize o = 0;
    int used = 0;
    const char* p = s;
    while (*p && o + 4 < sizeof(buf)) {
        int n = utf8_seq((u8)*p);
        char tmp[5];
        for (int i = 0; i < n && p[i]; ++i) tmp[i] = p[i];
        tmp[n] = 0;
        int cw = Width(tmp, scale);
        if (used + cw > budget) break;
        for (int i = 0; i < n; ++i) buf[o++] = p[i];
        used += cw;
        p += n;
    }
    for (int i = 0; i < 3 && o + 1 < sizeof(buf); ++i) buf[o++] = '.';
    buf[o] = 0;
    TextCenter(buf, cx, y, color, scale);
}

// --- controls -------------------------------------------------------------
int TabWidth(const char* s)
{
    return Width(s) + 24;
}

void Tab(const char* s, int x, int y, int h, bool active)
{
    const Theme& t = Current();
    int w = TabWidth(s);
    if (active) {
        GpuFillRoundRect(x, y + 4, w, h - 4, 8, t.accentSoft);
        TextCenter(s, x + w / 2, y + (h - Height()) / 2, t.accent);
        GpuFillRoundRect(x + 8, y + h - 2, w - 16, 2, 1, t.accent);
    } else {
        TextCenter(s, x + w / 2, y + (h - Height()) / 2, t.textDim);
    }
}

void Badge(const char* s, int x, int y, int h, u32 bg, u32 fg)
{
    int w = Width(s) + 12;
    int r = h / 2 > 2 ? h / 2 : 2;
    GpuFillRoundRect(x, y, w, h, r, bg);
    TextCenter(s, x + w / 2, y + (h - Height()) / 2, fg);
}

void Button(const char* s, int x, int y, int w, int h, bool primary, bool hover)
{
    const Theme& t = Current();
    u32 fill = primary ? t.accent : (hover ? t.cardAlt : t.card);
    u32 border = primary ? t.accent : t.border;
    u32 fg = primary ? GpuColor(255, 255, 255) : t.text;
    GpuFillRoundRect(x, y, w, h, 7, fill);
    if (border) GpuDrawRoundRect(x, y, w, h, 7, border, 1);
    TextCenter(s, x + w / 2, y + (h - Height()) / 2, fg);
}

void Progress(int x, int y, int w, int h, u32 permille, u32 fill)
{
    const Theme& t = Current();
    int r = h / 2;
    GpuFillRoundRect(x, y, w, h, r, t.track);
    if (permille > 1000) permille = 1000;
    int fw = (int)((u64)w * permille / 1000);
    if (fw < h && permille > 0) fw = h;   // keep a visible dot for tiny values
    if (fw > 0) GpuFillRoundRect(x, y, fw, h, r, fill);
}

void Meter(int x, int y, int w, int h, u32 permille, u32 fill)
{
    const Theme& t = Current();
    GpuFillRect(x, y, w, h, t.track);
    if (permille > 1000) permille = 1000;
    int fh = (int)((u64)h * permille / 1000);
    if (fh > 0) GpuFillRect(x, y + h - fh, w, fh, fill);
}

void Dot(int cx, int cy, int r, u32 color)
{
    if (r < 1) r = 1;
    GpuFillCircle(cx, cy, r, color);
}

void Sparkline(int x, int y, int w, int h, const u8* pts, int n, u32 color, bool area)
{
    if (!pts || n < 1 || w < 4 || h < 4) return;

    auto column_y = [&](int i) -> int {
        int v = pts[i];
        if (v > 100) v = 100;
        return y + h - 1 - (int)((long)v * (h - 1) / 100);
    };

    if (n == 1) {
        int py = column_y(0);
        GpuFillRect(x, py, w, 1, color);
        return;
    }

    // Area: exactly one fill per screen column.  Filling per data point would
    // overlap when n < w and produce a visible comb pattern.
    if (area) {
        for (int c = 0; c < w; ++c) {
            int i = c * (n - 1) / (w - 1);
            int py = column_y(i);
            if (py < y + h)
                GpuFillRectAlpha(x + c, py, 1, y + h - py, color, 30);
        }
    }

    int prevX = x, prevY = column_y(0);
    for (int i = 1; i < n; ++i) {
        int px = x + (int)((long)i * (w - 1) / (n - 1));
        int py = column_y(i);
        GpuDrawLine(prevX, prevY, px, py, color);
        prevX = px; prevY = py;
    }
}

void GridLines(int x, int y, int w, int h, int rows)
{
    const Theme& t = Current();
    if (rows < 1) return;
    for (int i = 0; i <= rows; ++i) {
        int yy = y + (int)((long)i * h / rows);
        GpuFillRectAlpha(x, yy, w, 1, t.hairline, 90);
    }
}

// --- formatting -----------------------------------------------------------
void FmtPercent(char* out, usize cap, u32 permille)
{
    if (!out || !cap) return;
    if (permille > 1000) permille = 1000;
    u32 whole = permille / 10;
    u32 frac = permille % 10;
    if (whole >= 100)
        format(out, cap, "%u%%", whole);
    else
        format(out, cap, "%u.%u%%", whole, frac);
}

void FmtBytes(char* out, usize cap, u64 bytes)
{
    if (!out || !cap) return;
    const u64 KiB = 1024ULL, MiB = 1024ULL * 1024, GiB = 1024ULL * 1024 * 1024;
    if (bytes >= GiB) {
        u64 whole = bytes / GiB;
        u64 frac = (bytes % GiB) * 10 / GiB;
        format(out, cap, "%llu.%llu GiB", whole, frac);
    } else if (bytes >= MiB) {
        u64 whole = bytes / MiB;
        u64 frac = (bytes % MiB) * 10 / MiB;
        format(out, cap, "%llu.%llu MiB", whole, frac);
    } else if (bytes >= KiB) {
        u64 whole = bytes / KiB;
        u64 frac = (bytes % KiB) * 10 / KiB;
        format(out, cap, "%llu.%llu KiB", whole, frac);
    } else {
        format(out, cap, "%llu B", bytes);
    }
}

void FmtRate(char* out, usize cap, u64 bytesPerSec)
{
    char tmp[32];
    FmtBytes(tmp, sizeof(tmp), bytesPerSec);
    format(out, cap, "%s/s", tmp);
}

void FmtUptime(char* out, usize cap, u64 seconds)
{
    if (!out || !cap) return;
    u64 days = seconds / 86400;
    u64 rem = seconds % 86400;
    u32 h = (u32)(rem / 3600);
    u32 m = (u32)((rem % 3600) / 60);
    u32 s = (u32)(rem % 60);
    if (days)
        format(out, cap, "%llu天 %02u:%02u:%02u", days, h, m, s);
    else
        format(out, cap, "%02u:%02u:%02u", h, m, s);
}

} // namespace argusui
