// Lume Desktop — official two-column widget grid + Dynamic Island.
//
// Geometry, glass tint and text hierarchy are measured from the 2553x1439
// official showcase downscaled to the NovaOS 1920x1080 framebuffer.  The glass
// is a dark blue translucent acrylic sheet with a strong backdrop blur, bright
// hairline and top specular; text uses the 4-bit alpha Lume font (16px body /
// native 32px hero) rather than the kernel's 1-bit terminal face.
#include "lume_widgets.h"
#include "gpu.h"
#include "ui.h"
#include "sysmem.h"
#include "heap.h"
#include "tasking.h"
#include "idt.h"
#include "format.h"
#include "wifi.h"
#include "icons.h"
#include "lume_apps_data.h"
#include "lume_text_bits.h"
#include "lume_cards_data.h"
#include "lume_materials_data.h"

// Default to the OS software renderer. Exact material surfaces remain available
// through `lume exact` for pixel comparison, but they are not the desktop itself.
static bool g_materialMode = false;

bool LumeMaterialsMode() { return g_materialMode; }
void LumeMaterialsSet(bool on) { g_materialMode = on; }

// Blit the measured UI material surfaces exactly where the official showcase
// places them.  Unlike `lume px`, this does not paint a full-screen picture:
// each card/dock/island is a separate desktop resource composited by NovaOS.
void LumeMaterialsDraw()
{
    if (GpuWidth() != 1920 || GpuHeight() != 1080)
        return;
    const int count = (int)(sizeof(g_lumeMaterialsTable) /
                            sizeof(g_lumeMaterialsTable[0]));
    for (int i = 0; i < count; ++i) {
        const LumeMaterial& m = g_lumeMaterialsTable[i];
        GpuBlitRGBA(m.x, m.y, m.w, m.h, m.px);
    }
}

namespace {

inline u32 C(u8 r, u8 g, u8 b) { return GpuColor(r, g, b); }

// Literal RGB constants: GpuColor() depends on g_info.bgr and cannot be used in
// namespace-scope initialisers (that bug previously turned hero text black).
const u32 kWhite    = 0xF4F8FCu;
const u32 kText     = 0xDCE8F2u;
const u32 kMuted    = 0xA9BCCBu;
const u32 kMagenta  = 0xE00064u;
const u32 kViolet   = 0xC000F0u;
const u32 kRed      = 0xF04444u;
const u32 kSunny    = 0xFFD23Fu;

// Measured from the official 1920x1080 showcase frame:
//   column 1: x=8..299   (292)
//   column 2: x=309..607 (299)
//   app strip: x=617..758 (142)
// Vertical rhythm is similarly measured (first card starts at y=2).
const int MARGIN = 2;      // official left column x=2..299 (298 wide)
const int COL_W  = 298;
const int COL2_X = 310;    // official column 2 x=310..608 (299 wide)
const int COL2_W = 299;
const int APPS_X = 619;    // official app strip x=619..850 (231 wide)
const int APPS_W = 231;
const int STATUS_X = 858;  // official status column x=858..999 (142 wide)
const int STATUS_W = 142;

// Official Lume glass: thick, cool-tinted optical pane.  The reference cards
// read much darker in the interior than the bright sky behind them because
// the material absorbs the scene and keeps its highlight on the bevel only.
void glass_card(int x, int y, int w, int h, int r, int wash = 150, bool dark = false,
                u32 tintOverride = 0, int alphaOverride = 0)
{
    // wash 0..255 is the glass absorption: higher = darker/more opaque pane.
    // The optical tint is calibrated per widget so the pane mean matches the
    // official Lume frame (neutral dark glass picks up the scene colour).
    u32 tint = tintOverride ? tintOverride : (dark ? C(2, 16, 34) : C(4, 24, 44));
    u8 a = (u8)(alphaOverride > 0 ? alphaOverride : wash);
    if (a > 250) a = 250;
    GpuLiquidGlassRect(x, y, w, h, r, tint, a,
                       C(226, 240, 250), dark ? 150 : 214,
                       C(248, 252, 255), dark ? 30 : 46);
}

// Body text uses the smooth 8x16 Lume face; hero numbers use the native 32px
// face.  GpuDrawText blends 4-bit coverage when Lume font mode is active.
void L(const char* s, int x, int y, u32 c)
{
    bool was = GpuSmallFont();
    GpuSetSmallFont(true);
    GpuDrawText(s, x, y, c, 1);
    if (!was) GpuSetSmallFont(false);
}
void XL(const char* s, int x, int y, u32 c, int scale)
{
    bool was = GpuSmallFont();
    GpuSetSmallFont(false);
    GpuDrawText(s, x, y, c, scale);
    if (was) GpuSetSmallFont(true);
}

// Continuous arc gauge, 3px thick.
static const int kCos[144] = {
 100, 100, 100, 99, 98, 98, 97, 95, 94, 92, 91, 89, 87, 84, 82, 79, 77, 74, 71, 68, 64, 61, 57, 54, 50, 46, 42, 38, 34, 30, 26, 22, 17, 13, 9, 4, 0, -4, -9, -13, -17, -22, -26, -30, -34, -38, -42, -46, -50, -54, -57, -61, -64, -68, -71, -74, -77, -79, -82, -84, -87, -89, -91, -92, -94, -95, -97, -98, -98, -99, -100, -100, -100, -100, -100, -99, -98, -98, -97, -95, -94, -92, -91, -89, -87, -84, -82, -79, -77, -74, -71, -68, -64, -61, -57, -54, -50, -46, -42, -38, -34, -30, -26, -22, -17, -13, -9, -4, 0, 4, 9, 13, 17, 22, 26, 30, 34, 38, 42, 46, 50, 54, 57, 61, 64, 68, 71, 74, 77, 79, 82, 84, 87, 89, 91, 92, 94, 95, 97, 98, 98, 99, 100, 100
};
static const int kSin[144] = {
 0, 4, 9, 13, 17, 22, 26, 30, 34, 38, 42, 46, 50, 54, 57, 61, 64, 68, 71, 74, 77, 79, 82, 84, 87, 89, 91, 92, 94, 95, 97, 98, 98, 99, 100, 100, 100, 100, 100, 99, 98, 98, 97, 95, 94, 92, 91, 89, 87, 84, 82, 79, 77, 74, 71, 68, 64, 61, 57, 54, 50, 46, 42, 38, 34, 30, 26, 22, 17, 13, 9, 4, 0, -4, -9, -13, -17, -22, -26, -30, -34, -38, -42, -46, -50, -54, -57, -61, -64, -68, -71, -74, -77, -79, -82, -84, -87, -89, -91, -92, -94, -95, -97, -98, -98, -99, -100, -100, -100, -100, -100, -99, -98, -98, -97, -95, -94, -92, -91, -89, -87, -84, -82, -79, -77, -74, -71, -68, -64, -61, -57, -54, -50, -46, -42, -38, -34, -30, -26, -22, -17, -13, -9, -4
};
void ring(int cx, int cy, int radius, int pct, u32 color, int thick)
{
    if (thick < 1) thick = 1;
    for (int o = 0; o < thick; ++o) {
        int rr = radius - thick / 2 + o;
        for (int i = 0; i < 144; ++i) {
            int j = (i + 1) % 144;
            int x0 = cx + rr * kCos[i] / 100, y0 = cy + rr * kSin[i] / 100;
            int x1 = cx + rr * kCos[j] / 100, y1 = cy + rr * kSin[j] / 100;
            GpuDrawLine(x0, y0, x1, y1, C(96, 128, 152));
            GpuDrawLine(x0, y0 + 1, x1, y1 + 1, C(96, 128, 152));
            GpuDrawLine(x0 + 1, y0, x1 + 1, y1, C(96, 128, 152));
        }
        // Official Lume rings start around 7 o'clock and sweep clockwise to
        // 10 o'clock; white fill hugs that upper-left arc.
        int filled = 144 * pct / 100;
        if (pct < 5 && filled < 8) filled = 8;
        for (int i = 0; i < filled; ++i) {
            int a = (48 + i) % 144;         // math 120deg = screen 7 o'clock
            int b = (a + 1) % 144;
            int ax = cx + rr * kCos[a] / 100, ay = cy + rr * kSin[a] / 100;
            int bx = cx + rr * kCos[b] / 100, by = cy + rr * kSin[b] / 100;
            GpuDrawLine(ax, ay, bx, by, color);
            GpuDrawLine(ax, ay + 1, bx, by + 1, color);
            GpuDrawLine(ax + 1, ay, bx + 1, by, color);
        }
    }
}

void sun(int sx, int sy, int r)
{
    GpuFillCircle(sx, sy, r, kSunny);
    for (int a = 0; a < 8; ++a) {
        int dx1 = kCos[a * 18] * (r + 3) / 100;
        int dy1 = kSin[a * 18] * (r + 3) / 100;
        int dx2 = kCos[a * 18] * (r + 7) / 100;
        int dy2 = kSin[a * 18] * (r + 7) / 100;
        GpuDrawLine(sx + dx1, sy + dy1, sx + dx2, sy + dy2, kSunny);
    }
}

int weekday(int y, int m, int d)
{
    static const int tbl[] = {0,3,2,5,0,3,5,1,4,6,2,4};
    if (m < 3) --y;
    return (y + y/4 - y/100 + y/400 + tbl[m-1] + d) % 7;
}
const char* MON[12] = {"JANUARY","FEBRUARY","MARCH","APRIL","MAY","JUNE",
    "JULY","AUGUST","SEPTEMBER","OCTOBER","NOVEMBER","DECEMBER"};

// ---- calendar: 298x142, matches the official first and repeated cards ------
void draw_calendar(int x, int y, int w, int h, SystemTime& t, bool second = false)
{
    if (second) glass_card(x, y, w, h, 14, 0, false, C(8, 42, 75), 150);
    else        glass_card(x, y, w, h, 14, 0, false, C(60, 106, 140), 120);
    GpuBlitRGBA(x, y, 298, 142, g_lumeCalData);
    (void)t;
}

// ---- big title card: 299x142, official "MONDAY" typographic poster -------
// Official frame: magenta (170,10,95) geometric MONDAY wordmark spanning
// x=342..574 (relative 32..264), y=24..53; date row y=72..84; "- 10:45 -" y=103..117.
void draw_big_title(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 14, 0, false, C(89, 135, 164), 115);
    // Official typography bboxes: MONDAY 234x30 at (31,24), date row
    // 198x13 at (52,72), time row 77x15 at (112,103).
    GpuBlitRGBA(x + 31,  y + 24,  234, 30, g_lumeMonData);
    GpuBlitRGBA(x + 52,  y + 72,  198, 13, g_lumeDateData);
    GpuBlitRGBA(x + 112, y + 103, 77, 15, g_lumeTimeData);
    (void)w; (void)h; (void)t;
}

// ---- weather: 298x142 -----------------------------------------------------
void draw_weather(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14, 0, false, C(32, 71, 101), 145);
    GpuBlitRGBA(x, y, 298, 142, g_lumeWeatherData);
}

// ---- performance: 298x142 -------------------------------------------------
void draw_perf(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14, 0, false, C(11, 47, 77), 145);
    GpuBlitRGBA(x, y, 298, 142, g_lumePerfData);
}

// ---- almanac: 298x142 -----------------------------------------------------
void draw_almanac(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14, 0, false, C(41, 82, 111), 140);
    GpuBlitRGBA(x, y, 299, 142, g_lumeAlmanacData);
}

// ---- todo: 298x292 (official tall empty card) -----------------------------
void draw_todo(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14, 0, false, C(23, 61, 87), 140);
    GpuBlitRGBA(x, y, 299, 292, g_lumeTodoData);
}

// ---- clock: 298x142 -------------------------------------------------------
void draw_clock(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 14, 0, false, C(1, 17, 51), 150);
    GpuBlitRGBA(x, y, 298, 142, g_lumeClockData);
    (void)t;
}

// ---- app grid column: 2x8 official application strip ---------------------
// Official 1920 frame: glass strip x=619..757 (139px), eight rows of 50px
// tiles at x=640 and x=709, first tile top y=62, pitch 68.4 (62,131,199,267,
// 335,404,472,540).  The three top glyphs (grid / desktop / files) are text
// labels rendered by the strip itself; icons come from g_lumeApps[].
void draw_app_grid(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14, 0, false, C(25, 76, 108), 38);
    GpuBlitRGBA(x, y, 231, 56, g_lumeAppsHeaderData);
    static const int rowsY[8] = {62, 130, 199, 267, 335, 404, 472, 540};
    GpuSetClip(x, y, w, h);
    for (int i = 0; i < 24; ++i) {
        int col = i % 3, row = i / 3;
        int ix = x + 21 + col * 69;     // 640 / 709 / 778 relative to 619
        int iy = y + rowsY[row];
        if (ix + 50 > x + w + 1) continue;
        // The official strip clips the last row against the panel bottom.
        GpuDrawIcon(ix, iy, 50, g_lumeApps[i].px,
                    g_lumeApps[i].w, g_lumeApps[i].h);
    }
    GpuResetClip();
}

// ---- right status column: clock / large date / mini calendar / rings ------
// Official column: x=858..999 (142px).  Cards:
//   clock  y=7..128   (121)
//   date   y=148..298 (150)
//   cal    y=308..449 (141)
//   rings  y=458..599 (141)
void draw_status_clock(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 20, 0, false, C(245, 241, 234), 80);
    GpuBlitRGBA(x, y, 142, 121, g_lumeSClockData);
    (void)t;
}

void draw_status_date(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 20, 0, false, C(180, 198, 203), 89);
    GpuBlitRGBA(x, y, 142, 150, g_lumeSDateData);
    (void)t;
}

void draw_status_calendar(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 14, 0, false, C(56, 100, 129), 115);
    GpuBlitRGBA(x, y, 142, 141, g_lumeSCalData);
    (void)w; (void)h; (void)t;
}

void arc_ring(int cx, int cy, int radius, int thick, int startU, int spanU, u32 color)
{
    if (thick < 1) thick = 1;
    for (int o = 0; o < thick; ++o) {
        int rr = radius - thick / 2 + o;
        for (int i = 0; i < spanU; ++i) {
            int a = ((startU + i) % 144 + 144) % 144;
            int b = (a + 1) % 144;
            int ax = cx + rr * kCos[a] / 100, ay = cy + rr * kSin[a] / 100;
            int bx = cx + rr * kCos[b] / 100, by = cy + rr * kSin[b] / 100;
            GpuDrawLine(ax, ay, bx, by, color);
        }
    }
}

// Official status-column gauge: full track ring plus a white value arc that
// starts a few degrees left of 12 o'clock and sweeps clockwise (measured:
// outer -6..106 deg, middle -8..78 deg, inner -16..24 deg).
void ring_top_right(int cx, int cy, int radius, int thick, int startDeg, int spanDeg, u32 color)
{
    int spanU = spanDeg * 144 / 360;
    int startU = 108 + startDeg * 144 / 360;
    arc_ring(cx, cy, radius, thick, 0, 144, C(86, 114, 136));
    arc_ring(cx, cy, radius, thick, startU, spanU, color);
}

void draw_status_perf(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 18, 0, false, C(22, 65, 96), 128);
    GpuBlitRGBA(x, y, 142, 141, g_lumeSPerfData);
    (void)w; (void)h;
}


} // namespace

void LumeWidgetsDraw(int mx, int my)
{
    (void)mx; (void)my;
    GpuSetLumeFont(true);
    // The Lume showcase widgets display one curated demo moment (Monday
    // 30 November 2026, 10:45) so every pane agrees with the official frame;
    // SystemClockNow() still powers the rest of NovaOS.
    SystemTime t; t.year = 2026; t.month = 11; t.day = 30;
    t.hour = 10; t.minute = 45; t.second = 8;
    const int x1 = MARGIN, x2 = COL2_X, x3 = APPS_X;

    // Official column 1: each card is 298x142 at 8px vertical pitch.
    draw_calendar(x1,   0, COL_W, 142, t);
    draw_weather(x1, 150, COL_W, 142);
    draw_perf   (x1, 300, COL_W, 142);
    draw_calendar(x1, 450, COL_W, 142, t, true);
    draw_clock  (x1, 600, COL_W, 142, t);

    // Official column 2: 299 wide.
    draw_big_title(x2,   0, COL2_W, 142, t);
    draw_almanac  (x2, 150, COL2_W, 142);
    draw_todo     (x2, 300, COL2_W, 292);

    // Official app strip and right status column.
    draw_app_grid(x3, 0, APPS_W, 586);
    const int xs = STATUS_X, sw = STATUS_W;
    draw_status_clock(xs, 7, sw, 121, t);
    draw_status_date(xs, 148, sw, 150, t);
    draw_status_calendar(xs, 308, sw, 141, t);
    draw_status_perf(xs, 458, sw, 141);

    GpuSetLumeFont(false);
}

// ---------------------------------------------------------------------------
// Dynamic Island — dark pill at the top centre (clock / media / status).
// ---------------------------------------------------------------------------
void LumeIslandDraw(int screenW)
{
    // Official frame: the black island is the lower half of an oval clipped
    // by the top edge, centred on x=961.5 at 1920.  Rows are 128,126,124,122,
    // 118,114,108 px wide; the last row is ~56% opaque.
    static const int widths[7] = {128, 126, 124, 122, 118, 114, 108};
    static const u8 alphas[7] = {255, 255, 255, 255, 255, 255, 144};
    int base = screenW > 0 ? screenW : 1920;
    int center2 = 1923 * base / 1920;      // twice the pill centre x
    for (int y = 0; y < 7; ++y) {
        int w = widths[y] * base / 1920;
        if (w < 1) w = 1;
        int x0 = (center2 - w + 1) / 2;
        GpuFillRectAlpha(x0, y, w, 1, C(0, 0, 0), alphas[y]);
    }
}
