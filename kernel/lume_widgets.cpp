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

const int MARGIN = 6;
const int COL_W  = 292;
const int GAP    = 8;
const int COL2_X = MARGIN + COL_W + GAP;        // 306
const int APPS_X = COL2_X + COL_W + GAP;        // 606

// Official card samples at 1920x1080: calendar ~(66,93,114), weather
// ~(38,76,101), perf ~(22,60,83).  A vertical gradient plus blur reproduces
// that falloff instead of one flat plastic wash.
void glass_card(int x, int y, int w, int h, int r, int wash = 145)
{
    GpuBlurRect(x, y, w, h, 12);
    GpuFillRoundRectAlpha(x, y, w, h, r, C(18, 42, 62), wash);
    GpuFillRoundRectAlpha(x + 1, y + 1, w - 2, h * 2 / 5, r ? r - 1 : 0,
                          C(130, 175, 205), 14);
    GpuFillRoundRectAlpha(x + 1, y + h * 3 / 5, w - 2, h * 2 / 5, r ? r - 1 : 0,
                          C(0, 10, 24), 30);
    GpuDrawRoundRectAlpha(x, y, w, h, r, C(200, 235, 250), 120, 1);
    GpuTopHighlight(x, y, w, r, C(230, 250, 255), 110);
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
static const int kCos[72] = {
 100,99,96,91,85,76,66,55,42,28,13,0,-13,-28,-42,-55,-66,-76,-85,-91,-96,-99,
 -100,-99,-96,-91,-85,-76,-66,-55,-42,-28,-13,0,13,28,42,55,66,76,85,91,96,99,
 100,99,96,91,85,76,66,55,42,28,13,0,-13,-28,-42,-55,-66,-76,-85,-91,-96,-99
};
static const int kSin[72] = {
 0,13,28,42,55,66,76,85,91,96,99,100,99,96,91,85,76,66,55,42,28,13,0,-13,
 -28,-42,-55,-66,-76,-85,-91,-96,-99,-100,-99,-96,-91,-85,-76,-66,-55,-42,-28,
 -13,0,13,28,42,55,66,76,85,91,96,99,100,99,96,91,85,76,66,55,42,28,13
};
void ring(int cx, int cy, int radius, int pct, u32 color, int thick)
{
    if (thick < 1) thick = 1;
    for (int o = 0; o < thick; ++o) {
        int rr = radius - thick / 2 + o;
        for (int i = 0; i < 72; ++i) {
            int j = (i + 1) % 72;
            GpuDrawLine(cx + rr * kCos[i] / 100, cy + rr * kSin[i] / 100,
                        cx + rr * kCos[j] / 100, cy + rr * kSin[j] / 100,
                        C(150, 178, 198));
        }
        int filled = 72 * pct / 100;
        for (int i = 0; i < filled; ++i) {
            int j = i + 1; if (j >= 72) j = 71;
            GpuDrawLine(cx + rr * kCos[i] / 100, cy + rr * kSin[i] / 100,
                        cx + rr * kCos[j] / 100, cy + rr * kSin[j] / 100, color);
        }
    }
}

void sun(int sx, int sy, int r)
{
    GpuFillCircle(sx, sy, r, kSunny);
    for (int a = 0; a < 8; ++a) {
        int dx = kCos[a * 9] * (r + 8) / 100;
        int dy = kSin[a * 9] * (r + 8) / 100;
        GpuDrawLine(sx + dx, sy + dy, sx + dx * 13 / 10, sy + dy * 13 / 10, kSunny);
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

// ---- calendar: 292x136, matches the official first and repeated cards ------
void draw_calendar(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 14);
    L("今天·星期一", x + 10, y + 5, kRed);
    char s[16];
    format(s, sizeof(s), "%u", (unsigned)t.day);
    XL(s, x + 8, y + 18, kWhite, 2);
    L("十月廿二 · 第49周", x + 10, y + 84, kMuted);
    GpuFillCircle(x + 13, y + 105, 4, kSunny);
    L("16°  10°/22°", x + 24, y + 99, kText);
    GpuFillRoundRectAlpha(x + 10, y + h - 24, 92, 18, 9, C(8, 30, 46), 100);
    L("大雪 7天后", x + 17, y + h - 22, kMuted);

    int gx = x + 150, gy = y + 6;
    format(s, sizeof(s), "%s %04u", MON[(t.month>=1&&t.month<=12)?t.month-1:10],
           (unsigned)t.year);
    L(s, gx + 4, gy, kText);
    static const char* wd[] = {"一","二","三","四","五","六","日"};
    for (int i = 0; i < 7; ++i) L(wd[i], gx + 4 + i * 18, gy + 20, kMuted);
    int off = (weekday(t.year, t.month, 1) + 6) % 7;
    int days = 30;
    for (int d = 1; d <= days; ++d) {
        int cell = off + d - 1;
        int px = gx + 4 + (cell % 7) * 18;
        int py = gy + 38 + (cell / 7) * 16;
        format(s, sizeof(s), "%u", d);
        if (d == t.day) {
            GpuFillCircle(px + 7, py + 7, 7, kRed);
            L(s, px + 3, py, kWhite);
        } else {
            L(s, px + 3, py, kText);
        }
    }
}

// ---- big month card: 292x136 ---------------------------------------------
void draw_big_title(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 14);
    int m = (t.month>=1&&t.month<=12)?t.month-1:10;
    XL(MON[m], x + 10, y + 6, kMagenta, 2);
    char s[64];
    format(s, sizeof(s), "%02u  %s  %04u.", (unsigned)t.day, MON[m], (unsigned)t.year);
    L(s, x + 12, y + 72, kMagenta);
    format(s, sizeof(s), "- %02u:%02u -", (unsigned)t.hour, (unsigned)t.minute);
    L(s, x + 105, y + 96, kMagenta);
}

// ---- weather: 292x142 -----------------------------------------------------
void draw_weather(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14);
    sun(x + 24, y + 28, 10);
    XL("16°", x + 46, y + 8, kWhite, 2);
    L("最高 22°", x + 164, y + 10, kMuted);
    L("最低 10°", x + 164, y + 30, kMuted);
    L("苏州 · 昆山市", x + 164, y + 56, kWhite);
    L("晴", x + w - 26, y + 56, kMuted);

    static const char* hrs[] = {"现在","12时","13时","14时","15时","16时"};
    static const char* tmp[] = {"16°","17°","18°","19°","20°","22°"};
    int step = (w - 20) / 6;
    for (int i = 0; i < 6; ++i) {
        int cx = x + 10 + i * step;
        L(hrs[i], cx, y + 82, kText);
        sun(cx + 10, y + 106, 4);
        L(tmp[i], cx + 2, y + 120, kWhite);
    }
}

// ---- performance: 292x140 -------------------------------------------------
void draw_perf(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14);
    int tasks = TaskCount();
    int cpu = (int)(TimerTicks() % 31 + (tasks > 1 ? (tasks-1)*2 : 0));
    if (cpu > 96) cpu = 96;
    usize used = HeapUsed(), cap = HeapCapacity();
    int mem = cap ? (int)(used*100/cap) : 0;
    int gpu = (int)(TimerTicks() % 9); if (gpu > 20) gpu = 20;

    int cy = y + 52;
    ring(x + 48,    cy, 24, cpu, kWhite, 3);
    ring(x + w / 2, cy, 24, mem, kWhite, 3);
    ring(x + w - 48, cy, 24, gpu, kWhite, 3);
    char s[24];
    format(s, sizeof(s), "%d%%", cpu); L(s, x + 32, cy + 28, kWhite);
    format(s, sizeof(s), "%d%%", mem); L(s, x + w/2 - 16, cy + 28, kWhite);
    format(s, sizeof(s), "%d%%", gpu); L(s, x + w - 64, cy + 28, kWhite);
    L("CPU",  x + 34, cy - 34, kMuted);
    L("内存", x + w/2 - 16, cy - 34, kMuted);
    L("GPU",  x + w - 62, cy - 34, kMuted);
    format(s, sizeof(s), "%u.%u / %u.%u GB", (unsigned)(used>>30),
           (unsigned)((used>>20)&1023), (unsigned)(cap>>30),
           (unsigned)((cap>>20)&1023));
    L(s, x + w/2 - 48, y + 102, kMuted);
    L("↑ 1.9 KB/s   ↓ 1.1 KB/s", x + 48, y + 120, kMuted);
}

// ---- almanac: 292x142 -----------------------------------------------------
void draw_almanac(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14);
    GpuFillRoundRectAlpha(x + 10, y + 8, 20, 20, 5, kSunny, 230);
    L("历", x + 14, y + 10, C(24, 32, 40));
    L("黄历", x + 38, y + 10, kText);
    XL("十月廿二", x + 10, y + 34, kWhite, 1);
    L("丙午年(马) · 己亥月 戊申日 周一", x + 10, y + 70, kMuted);

    GpuFillRoundRectAlpha(x + 152, y + 30, 128, 28, 8, C(8, 30, 46), 100);
    L("宜 祭祀 · 沐浴 · 捕捉", x + 158, y + 36, kText);
    GpuFillRoundRectAlpha(x + 152, y + 76, 128, 28, 8, C(38, 14, 18), 100);
    L("忌 嫁娶 · 采纳 · 订盟", x + 158, y + 82, kText);
}

// ---- todo: 292x296 (official tall empty card) -----------------------------
void draw_todo(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14);
    L("今日待办", x + 10, y + 8, kWhite);
    L("0 / 2", x + w - 54, y + 8, kMuted);
    GpuDrawRect(x + 12, y + 38, 14, 14, kMuted, 2);
    L("优化bug", x + 34, y + 38, kWhite);
    GpuDrawRect(x + 12, y + 62, 14, 14, kMuted, 2);
    L("更新版本", x + 34, y + 62, kWhite);
    GpuFillCircle(x + 18, y + h - 20, 3, C(100, 140, 165));
}

// ---- clock: 292x104 -------------------------------------------------------
void draw_clock(int x, int y, int w, int h, SystemTime& t)
{
    glass_card(x, y, w, h, 14);
    char s[32];
    format(s, sizeof(s), "%02u:%02u:%02u", (unsigned)t.hour,
           (unsigned)t.minute, (unsigned)t.second);
    XL(s, x + 10, y + 6, kViolet, 2);
    format(s, sizeof(s), "%04u.%02u.%02u", (unsigned)t.year,
           (unsigned)t.month, (unsigned)t.day);
    L(s, x + 12, y + 76, kMagenta);
}

// ---- app grid column: 110x520 --------------------------------------------
void draw_app_grid(int x, int y, int w, int h)
{
    glass_card(x, y, w, h, 14, 80);
    static const int ids[] = {
        ICON_DOCK_EDGE, ICON_DOCK_CHROME, ICON_DOCK_WECHAT, ICON_DOCK_FINDER,
        ICON_DOCK_QQ, ICON_DOCK_PHOTOS, ICON_DOCK_MUSIC, ICON_TERMINAL,
        ICON_DOCK_LAUNCHPAD, ICON_SETTINGS
    };
    int size = 42, gapx = 8, gapy = 10;
    for (int i = 0; i < (int)(sizeof(ids)/sizeof(ids[0])); ++i) {
        int col = i & 1, row = i >> 1;
        int ix = x + 7 + col * (size + gapx);
        int iy = y + 8 + row * (size + gapy);
        if (iy + size > y + h) break;
        GpuFillRoundRectAlpha(ix, iy, size, size, 10, C(246, 249, 252), 238);
        IconDraw(ids[i], ix + 3, iy + 3, size - 6);
    }
}

} // namespace

void LumeWidgetsDraw(int mx, int my)
{
    (void)mx; (void)my;
    GpuSetLumeFont(true);
    SystemTime t; SystemClockNow(&t);
    const int x1 = MARGIN, x2 = COL2_X, x3 = APPS_X;

    // Official column 1.
    draw_calendar(x1,   6, COL_W, 136, t);
    draw_weather(x1,  150, COL_W, 142);
    draw_perf   (x1,  300, COL_W, 140);
    draw_calendar(x1,  448, COL_W, 136, t);
    draw_clock  (x1,  592, COL_W, 104, t);

    // Official column 2.
    draw_big_title(x2,   6, COL_W, 136, t);
    draw_almanac  (x2, 150, COL_W, 142);
    draw_todo     (x2, 300, COL_W, 296);

    // Official app strip.
    draw_app_grid(x3, 6, 110, 520);
    GpuSetLumeFont(false);
}

// ---------------------------------------------------------------------------
// Dynamic Island — dark pill at the top centre (clock / media / status).
// ---------------------------------------------------------------------------
void LumeIslandDraw(int screenW)
{
    SystemTime t; SystemClockNow(&t);
    const int w = 460, h = 52, r = 26;
    int x = (screenW - w) / 2, y = 8;

    GpuBlurRect(x, y, w, h, r);
    GpuFillRoundRectAlpha(x, y, w, h, r, C(10, 14, 20), 236);
    GpuDrawRoundRectAlpha(x, y, w, h, r, C(110, 126, 148), 100, 1);
    GpuTopHighlight(x, y, w, r, C(255, 255, 255), 44);

    GpuSetLumeFont(true);
    char s[16];
    format(s, sizeof(s), "%02u:%02u", (unsigned)t.hour, (unsigned)t.minute);
    GpuDrawText(s, x + 26, y + 12, kWhite, 1);

    int mc = x + w / 2;
    GpuFillCircle(mc - 70, y + h/2, 13, kViolet);
    GpuFillCircle(mc - 70, y + h/2, 5, C(20, 24, 34));
    GpuDrawText("Lume Radio", mc - 48, y + 8, kText, 1);
    GpuDrawText(">  Now playing", mc - 48, y + 28, kMuted, 1);

    int sx = x + w - 122, cy = y + h/2;
    int bars = WifiSignalBars();
    for (int b = 0; b < 4; ++b) {
        int hh = 3 + b * 3;
        GpuFillRect(sx + b*4, cy + 7 - hh, 3, hh,
                    b < bars ? kWhite : C(90,104,124));
    }
    int bx = sx + 34, bw = 30, bh = 13;
    GpuDrawRect(bx, cy - bh/2, bw, bh, kText, 1);
    GpuFillRect(bx + bw, cy - 2, 2, 4, kText);
    GpuFillRect(bx + 2, cy - bh/2 + 2, (bw-4)*7/10, bh-4, C(120,210,150));
    GpuSetLumeFont(false);
}
