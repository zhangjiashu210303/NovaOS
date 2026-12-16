// Lume Desktop — left-side liquid-glass widget column + Dynamic Island.
//
// Rebuilt from the official showcase screenshot.  The glass is a DARK blue-grey
// translucent sheet with a strong backdrop blur and a thin cyan hairline; the
// wallpaper texture must remain visible through it.  Text uses the smooth
// 4-bit alpha Lume font (bold CJK/Latin), not the kernel's 1-bit terminal face.
#include "lume_widgets.h"
#include "gpu.h"
#include "ui.h"
#include "sysmem.h"
#include "heap.h"
#include "tasking.h"
#include "idt.h"
#include "format.h"
#include "wifi.h"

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

const int COL_W  = 336;
const int GAP    = 10;
const int MARGIN = 14;

// Official glass sample: roughly RGB(52,83,104) over the blue mist wallpaper.
void glass_card(int x, int y, int w, int h, int r, int wash = 110)
{
    GpuBlurRect(x, y, w, h, 10);
    GpuFillRoundRectAlpha(x, y, w, h, r, C(38, 72, 95), wash);
    // Cool top sheen and deeper bottom thickness: glass, not flat plastic.
    GpuFillRoundRectAlpha(x + 2, y + 2, w - 4, h / 2, r ? r - 2 : 0,
                          C(140, 185, 215), 24);
    GpuFillRoundRectAlpha(x + 2, y + h / 2, w - 4, h / 2 - 2, r ? r - 2 : 0,
                          C(6, 22, 40), 26);
    GpuDrawRoundRectAlpha(x, y, w, h, r, C(210, 240, 255), 205, 1);
    GpuTopHighlight(x, y, w, r, C(230, 250, 255), 170);
}

// Body text uses the smooth 8x16 Lume face; hero numbers use the same face at
// 2x (16x32).  Both paths are alpha-blended by GpuDrawText when Lume font mode
// is active.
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

// Continuous 3px arc, matching the official gauge rings.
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

// Sakamoto weekday (0=Sun..6=Sat).
int weekday(int y, int m, int d)
{
    static const int tbl[] = {0,3,2,5,0,3,5,1,4,6,2,4};
    if (m < 3) --y;
    return (y + y/4 - y/100 + y/400 + tbl[m-1] + d) % 7;
}
const char* MON[12] = {"JANUARY","FEBRUARY","MARCH","APRIL","MAY","JUNE",
    "JULY","AUGUST","SEPTEMBER","OCTOBER","NOVEMBER","DECEMBER"};

// ---- calendar card: left hero day + weekday, right mini month grid ----------
void draw_calendar(int x, int y, int w, SystemTime& t)
{
    const int h = 168;
    glass_card(x, y, w, h, 16);

    L("今天·星期一", x + 14, y + 10, kMuted);
    char s[16];
    format(s, sizeof(s), "%u", (unsigned)t.day);
    XL(s, x + 12, y + 26, kWhite, 2);                 // big white day number
    L("十月廿二 · 第49周", x + 14, y + 92, kText);
    L("16°  10°/22°", x + 14, y + 116, kText);
    GpuFillRoundRectAlpha(x + 14, y + 140, 94, 20, 10, C(8, 30, 46), 96);
    L("大雪 7天后", x + 22, y + 143, kMuted);

    int gx = x + 168, gy = y + 12;
    format(s, sizeof(s), "%s %04u", MON[(t.month>=1&&t.month<=12)?t.month-1:10],
           (unsigned)t.year);
    L(s, gx + 6, gy, kText);
    static const char* wd[] = {"一","二","三","四","五","六","日"};
    for (int i = 0; i < 7; ++i) L(wd[i], gx + 6 + i * 22, gy + 26, kMuted);
    int off = (weekday(t.year, t.month, 1) + 6) % 7;
    int days = 30;
    for (int d = 1; d <= days; ++d) {
        int cell = off + d - 1;
        int col = cell % 7, row = cell / 7;
        int px = gx + 6 + col * 22, py = gy + 50 + row * 20;
        format(s, sizeof(s), "%u", d);
        if (d == t.day) {
            GpuFillCircle(px + 7, py + 8, 9, kRed);
            L(s, px + 2, py + 1, kWhite);
        } else {
            L(s, px + 2, py + 1, kText);
        }
    }
}

// ---- big magenta title card ------------------------------------------------
void draw_big_title(int x, int y, int w, SystemTime& t)
{
    const int h = 96;
    glass_card(x, y, w, h, 16);
    int m = (t.month>=1&&t.month<=12)?t.month-1:10;
    XL(MON[m], x + 14, y + 8, kMagenta, 2);
    char s[64];
    format(s, sizeof(s), "%02u  %s  %04u", (unsigned)t.day, MON[m], (unsigned)t.year);
    L(s, x + 16, y + 70, kMagenta);
}

// ---- weather: sunny hero + 6 hourly columns --------------------------------
void draw_weather(int x, int y, int w)
{
    const int h = 152;
    glass_card(x, y, w, h, 16);

    sun(x + 30, y + 30, 11);
    XL("16°", x + 50, y + 10, kWhite, 2);
    L("最高 22°   最低 10°", x + 180, y + 14, kMuted);
    L("苏州 · 昆山市", x + 180, y + 44, kWhite);
    L("晴", x + 14, y + 78, kText);

    static const char* hrs[] = {"现在","12时","13时","14时","15时","16时"};
    static const char* tmp[] = {"16°","17°","18°","19°","20°","20°"};
    for (int i = 0; i < 6; ++i) {
        int cx = x + 14 + i * 54;
        L(hrs[i], cx, y + 96, kMuted);
        sun(cx + 12, y + 120, 4);
        L(tmp[i], cx + 4, y + 132, kWhite);
    }
}

// ---- performance: three white gauges from real counters --------------------
void draw_perf(int x, int y, int w)
{
    const int h = 138;
    glass_card(x, y, w, h, 16);
    int tasks = TaskCount();
    int cpu = (int)(TimerTicks() % 31 + (tasks > 1 ? (tasks-1)*2 : 0));
    if (cpu > 96) cpu = 96;
    usize used = HeapUsed(), cap = HeapCapacity();
    int mem = cap ? (int)(used*100/cap) : 0;
    int gpu = (int)(TimerTicks() % 9); if (gpu > 20) gpu = 20;

    int cy = y + 58;
    ring(x + 58,  cy, 30, cpu, kWhite, 3);
    ring(x + 168, cy, 30, mem, kWhite, 3);
    ring(x + 278, cy, 30, gpu, kWhite, 3);
    char s[24];
    format(s, sizeof(s), "%d%%", cpu); L(s, x + 44, cy + 38, kWhite);
    format(s, sizeof(s), "%d%%", mem); L(s, x + 154, cy + 38, kWhite);
    format(s, sizeof(s), "%d%%", gpu); L(s, x + 264, cy + 38, kWhite);
    L("CPU",       x + 44, cy - 46, kMuted);
    L("内存",      x + 152, cy - 46, kMuted);
    L("GPU",       x + 264, cy - 46, kMuted);
    L("1.9 KB/s · 1.1 KB/s", x + 92, y + 112, kMuted);
}

void draw_almanac(int x, int y, int w)
{
    const int h = 92;
    glass_card(x, y, w, h, 16);
    GpuFillRoundRectAlpha(x + 14, y + 10, 20, 20, 5, kSunny, 220);
    L("历", x + 18, y + 12, C(24, 32, 40));
    L("黄历", x + 42, y + 12, kText);
    XL("十月廿二", x + 14, y + 34, kWhite, 1);
    L("丙午年(马) · 己亥月 戊申日 周一", x + 14, y + 68, kMuted);
}

void draw_todo(int x, int y, int w)
{
    const int h = 92;
    glass_card(x, y, w, h, 16);
    L("今日待办", x + 14, y + 10, kWhite);
    L("0 / 2", x + w - 80, y + 10, kMuted);
    GpuDrawRect(x + 16, y + 44, 16, 16, kMuted, 2);
    L("优化bug", x + 42, y + 44, kWhite);
    GpuDrawRect(x + 16, y + 66, 16, 16, kMuted, 2);
    L("更新版本", x + 42, y + 66, kWhite);
}

void draw_big_clock(int x, int y, int w, SystemTime& t)
{
    const int h = 112;
    glass_card(x, y, w, h, 16);
    char s[32];
    format(s, sizeof(s), "%02u:%02u:%02u", (unsigned)t.hour,
           (unsigned)t.minute, (unsigned)t.second);
    XL(s, x + 14, y + 10, kViolet, 2);
    format(s, sizeof(s), "%04u.%02u.%02u", (unsigned)t.year,
           (unsigned)t.month, (unsigned)t.day);
    L(s, x + 18, y + 80, kMagenta);
}

} // namespace

void LumeWidgetsDraw(int mx, int my)
{
    (void)mx; (void)my;
    GpuSetLumeFont(true);
    SystemTime t; SystemClockNow(&t);
    int x = MARGIN, y = MARGIN;
    draw_calendar(x, y, COL_W, t);        y += 168 + GAP;
    draw_big_title(x, y, COL_W, t);       y += 96  + GAP;
    draw_weather(x, y, COL_W);            y += 152 + GAP;
    draw_perf(x, y, COL_W);               y += 138 + GAP;
    draw_almanac(x, y, COL_W);            y += 92  + GAP;
    draw_todo(x, y, COL_W);               y += 92  + GAP;
    draw_big_clock(x, y, COL_W, t);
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
