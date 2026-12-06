#include "settings.h"
#include "gpu.h"
#include "icons.h"
#include "wm.h"
#include "wifi.h"
#include "sysmem.h"
#include "power.h"
#include "format.h"
#include "net.h"
#include "gfx3d.h"
#include "glass.h"

// ---------------------------------------------------------------------------
// NovaOS Settings — a Windows 11-inspired control panel.
//
// The app uses a two-pane layout: a fixed navigation rail on the left and a
// scrollable content region on the right.  Each page is a small collection of
// cards with toggles, sliders and radio rows.  State lives in the static
// variables below so changes persist for the session.
// ---------------------------------------------------------------------------

enum Page {
    PG_SYSTEM = 0,
    PG_BLUETOOTH,
    PG_NETWORK,
    PG_PERSONAL,
    PG_ACCOUNT,
    PG_TIME,
    PG_GAMING,
    PG_ACCESS,
    PG_ABOUT,
    PG_COUNT,
};

struct NavItem {
    const char* label;
    int icon;
    int page;
};

static const NavItem k_nav[] = {
    { "系统",         ICON_COMPUTER, PG_SYSTEM },
    { "蓝牙和其他设备", ICON_INFO,     PG_BLUETOOTH },
    { "网络和 Internet", ICON_WIFI,   PG_NETWORK },
    { "个性化",       ICON_PICTURES, PG_PERSONAL },
    { "账户",         ICON_DOWNLOAD, PG_ACCOUNT },
    { "时间和语言",   ICON_SETTINGS, PG_TIME },
    { "游戏",         ICON_BROWSER,  PG_GAMING },
    { "辅助功能",     ICON_INFO,     PG_ACCESS },
    { "关于",         ICON_INFO,     PG_ABOUT },
};

// ---- persistent settings state -------------------------------------------
static int  g_page = PG_SYSTEM;
static int  g_contentScroll = 0;
static int  g_theme = 0;                 // 0 dark, 1 light, 2 custom
static int  g_accentIndex = 0;           // index into k_accents
static bool g_nightLight = false;
static int  g_brightness = 80;           // 0..100
static int  g_volume = 65;               // 0..100
static bool g_wifiToggle = true;
static bool g_btToggle = true;
static bool g_airplane = false;
static bool g_notifications = true;
static bool g_animations = true;
static bool g_transparency = true;
static bool g_dns = true;
static bool g_firewall = true;
static int  g_scale = 100;               // 100/125/150/200

// Stored as RGB components and converted at use time: GpuColor() depends on
// the runtime BGR flag, so it cannot initialise a static array in a
// freestanding image (no CRT initialisers run).
struct Rgb { u8 r, g, b; };
static const Rgb k_accents[] = {
    {  35, 130, 220 },   // blue
    {   0, 153, 188 },   // cyan
    {  16, 137,  62 },   // green
    { 255, 185,   0 },   // yellow
    { 232,  93,  48 },   // orange
    { 220,  60,  80 },   // red
    { 160,  90, 220 },   // purple
    { 200, 120, 150 },   // pink
};
static inline u32 accent_color(int i) { return GpuColor(k_accents[i].r, k_accents[i].g, k_accents[i].b); }
static const char* k_accentNames[] = {
    "蓝色", "青色", "绿色", "黄色", "橙色", "红色", "紫色", "粉色"
};

// ---- palette (refreshed from theme each frame) ---------------------------
struct Palette {
    u32 bg, card, cardHover, text, sub, line, accent, switchOff, switchOn;
};
static Palette pal()
{
    Palette p;
    if (g_theme == 1) {
        p.bg = GpuColor(243, 243, 246);
        p.card = GpuColor(255, 255, 255);
        p.cardHover = GpuColor(236, 236, 240);
        p.text = GpuColor(24, 24, 28);
        p.sub = GpuColor(96, 100, 108);
        p.line = GpuColor(220, 220, 226);
        p.switchOff = GpuColor(190, 190, 196);
    } else {
        p.bg = GpuColor(32, 32, 36);
        p.card = GpuColor(44, 44, 49);
        p.cardHover = GpuColor(58, 58, 64);
        p.text = GpuColor(236, 238, 242);
        p.sub = GpuColor(158, 164, 172);
        p.line = GpuColor(62, 62, 68);
        p.switchOff = GpuColor(86, 88, 94);
    }
    p.accent = accent_color(g_accentIndex);
    p.switchOn = p.accent;
    return p;
}

int SettingsTheme()     { return g_theme; }
u32 SettingsAccent()    { return accent_color(g_accentIndex); }
bool SettingsNightLight() { return g_nightLight; }

void SettingsInit()
{
    g_page = PG_SYSTEM;
    g_contentScroll = 0;
}

// ---- layout ---------------------------------------------------------------
struct SLayout {
    int x, y, w, h;
    int fh, navW, headH, cx, cy, cw, ch;
    int searchX, searchY, searchW, searchH;
};

static void layout(int x, int y, int w, int h, SLayout& L)
{
    L.x = x; L.y = y; L.w = w; L.h = h;
    L.fh = GpuTextHeight(1);
    L.navW = w < 720 ? 0 : (w < 1000 ? 190 : 232);
    L.headH = L.fh + 30;
    L.cx = x + (L.navW ? L.navW : 0);
    L.cy = y;
    L.cw = w - (L.navW ? L.navW : 0);
    L.ch = h;
    L.searchW = L.cw - 48;
    if (L.searchW > 420) L.searchW = 420;
    L.searchX = L.cx + 24;
    L.searchY = y + L.headH;
    L.searchH = L.fh + 16;
}

// ---- reusable controls ----------------------------------------------------
static void draw_toggle(int x, int y, int w, int h, bool on, u32 accent,
                        bool hover)
{
    int tw = 40, th = 20;
    int tx = x + w - tw - 4, ty = y + (h - th) / 2;
    GpuFillRoundRect(tx, ty, tw, th, th / 2, on ? accent : GpuColor(100, 102, 108));
    int kx = on ? tx + tw - th + 2 : tx + 2;
    GpuFillCircle(kx + (th - 4) / 2, ty + th / 2, (th - 4) / 2,
                  GpuColor(255, 255, 255));
}

static void draw_slider(int x, int y, int w, int h, int value, u32 accent,
                        int* knobX, int* trackY)
{
    int tx = x, ty = y + (h - 6) / 2;
    GpuFillRoundRect(tx, ty + 2, w, 4, 2, GpuColor(110, 112, 118));
    GpuFillRoundRect(tx, ty + 2, w * value / 100, 4, 2, accent);
    int kx = tx + w * value / 100;
    GpuFillCircle(kx, ty + 4, 7, accent);
    if (knobX) *knobX = kx;
    if (trackY) *trackY = ty;
}

static void card(int x, int y, int w, int h, const Palette& p, bool hover)
{
    // Settings cards are glass: a light theme uses frosted white over the
    // blurred desktop, dark theme uses translucent dark grey.  Hover lifts
    // the fill slightly while keeping the same material language.
    bool light = (g_theme == 1);
    GlassStyle s = glassCard(light, 10);
    s.tint = hover ? p.cardHover : p.card;
    s.fillAlpha = light ? (hover ? (u8)196 : (u8)172)
                        : (hover ? (u8)172 : (u8)146);
    glassDraw(x, y, w, h, s);
}

static void row_text(const char* label, const char* sub, int x, int y,
                     const Palette& p, int fh)
{
    GpuDrawText(label, x, y, p.text);
    if (sub) GpuDrawText(sub, x, y + fh + 2, p.sub);
}

// ---- page painters --------------------------------------------------------
static void page_system(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 18;
    int cardW = cw > 620 ? cw : cw;

    // Display card.
    card(x, y, cardW, 84, p, false);
    IconDraw(ICON_PICTURES, x + 14, y + 16, 44);
    GpuDrawText("显示", x + 72, y + 14, p.text);
    char res[64];
    format(res, sizeof(res), "%ux%u  ·  缩放 %d%%", GpuWidth(), GpuHeight(), g_scale);
    GpuDrawText(res, x + 72, y + 14 + L.fh + 6, p.sub);
    y += 96;

    // Brightness slider.
    card(x, y, cardW, 62, p, false);
    GpuDrawText("亮度", x + 14, y + 12, p.text);
    int kx, ky;
    draw_slider(x + 14, y + 32, cardW - 28, 20, g_brightness, p.accent, &kx, &ky);
    y += 74;

    // Sound slider.
    card(x, y, cardW, 62, p, false);
    GpuDrawText("音量", x + 14, y + 12, p.text);
    draw_slider(x + 14, y + 32, cardW - 28, 20, g_volume, p.accent, &kx, &ky);
    y += 74;

    // Notification toggle.
    card(x, y, cardW, 52, p, false);
    row_text("通知", "管理系统通知", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cardW, 52, g_notifications, p.accent, false);
    y += 64;

    // Night light toggle.
    card(x, y, cardW, 52, p, false);
    row_text("夜间模式", "减少蓝光，偏暖色调", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cardW, 52, g_nightLight, p.accent, false);
    y += 64;

    // Animations toggle.
    card(x, y, cardW, 52, p, false);
    row_text("动画效果", "窗口与界面动画", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cardW, 52, g_animations, p.accent, false);
    y += 64;

    // Transparency toggle.
    card(x, y, cardW, 52, p, false);
    row_text("透明效果", "任务栏与窗口半透明", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cardW, 52, g_transparency, p.accent, false);
    y += 64;

    // Show desktop / power buttons.
    int bw = (cardW - 12) / 2;
    bool dh = mx >= x && mx < x + bw && my >= y && my < y + 40;
    bool ph = mx >= x + bw + 12 && mx < x + cardW && my >= y && my < y + 40;
    GpuFillRoundRect(x, y, bw, 40, 6, dh ? p.cardHover : p.card);
    GpuFillRoundRect(x + bw + 12, y, bw, 40, 6, ph ? p.cardHover : p.card);
    GpuDrawText("显示桌面", x + 14, y + 11, p.text);
    GpuDrawText("电源选项", x + bw + 26, y + 11, p.text);
}

static void page_bluetooth(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 18;

    card(x, y, cw, 52, p, false);
    row_text("蓝牙", g_btToggle ? "已开启 · 可发现" : "已关闭", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cw, 52, g_btToggle, p.accent, false);
    y += 64;

    card(x, y, cw, 52, p, false);
    row_text("飞行模式", g_airplane ? "所有无线设备已关闭" : "已关闭", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cw, 52, g_airplane, p.accent, false);
    y += 72;

    GpuDrawText("设备", x, y, p.sub);
    y += L.fh + 12;
    const char* devices[] = { "Nova 无线鼠标", "USB 键盘", "AC97 音频设备" };
    int dicons[] = { ICON_INFO, ICON_COMPUTER, ICON_MUSIC };
    for (int i = 0; i < 3; ++i) {
        bool hover = mx >= x && mx < x + cw && my >= y && my < y + 50;
        card(x, y, cw, 50, p, hover);
        IconDraw(dicons[i], x + 12, y + 8, 30);
        GpuDrawText(devices[i], x + 54, y + 14, p.text);
        y += 58;
    }
}

static void page_network(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 18;

    card(x, y, cw, 52, p, false);
    char wstat[128];
    WifiStatusText(wstat, sizeof(wstat));
    row_text("Wi-Fi", wstat, x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cw, 52, g_wifiToggle, p.accent, false);
    y += 64;

    // Adapter info.
    card(x, y, cw, 70, p, false);
    IconDraw(ICON_WIFI, x + 14, y + 16, 38);
    if (WifiHardwarePresent()) {
        const WifiDevice* dev = WifiDeviceAt(0);
        GpuDrawText(dev->name, x + 64, y + 12, p.text);
        char det[96];
        format(det, sizeof(det), "[%04x:%04x]  IRQ %u", (u32)dev->vendor,
               (u32)dev->device, (u32)dev->irqLine);
        GpuDrawText(det, x + 64, y + 12 + L.fh + 6, p.sub);
    } else {
        GpuDrawText("QEMU 演示适配器", x + 64, y + 12, p.text);
        GpuDrawText("未检测到无线 PCI 网卡", x + 64, y + 12 + L.fh + 6, p.sub);
    }
    y += 82;

    // Wired network from net stack.
    card(x, y, cw, 70, p, false);
    IconDraw(ICON_COMPUTER, x + 14, y + 16, 38);
    GpuDrawText("以太网", x + 64, y + 12, p.text);
    char netbuf[256];
    NetStatus(netbuf, sizeof(netbuf));
    char first[96];
    usize k = 0;
    while (netbuf[k] && netbuf[k] != '\n' && k < sizeof(first) - 1) { first[k] = netbuf[k]; ++k; }
    first[k] = 0;
    GpuDrawText(first, x + 64, y + 12 + L.fh + 6, p.sub);
    y += 82;

    card(x, y, cw, 52, p, false);
    row_text("DNS 自动配置", "使用系统 DNS 设置", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cw, 52, g_dns, p.accent, false);
    y += 64;
    card(x, y, cw, 52, p, false);
    row_text("防火墙", "当前已启用", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cw, 52, g_firewall, p.accent, false);
}

static void page_personal(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 18;

    // Theme selector.
    GpuDrawText("选择模式", x, y, p.sub);
    y += L.fh + 10;
    int modeW = (cw - 16) / 3;
    const char* modeNames[] = { "深色", "浅色", "自定义" };
    for (int i = 0; i < 3; ++i) {
        int bx = x + i * (modeW + 8);
        bool sel = g_theme == i;
        GpuFillRoundRect(bx, y, modeW, 62, 8, sel ? p.accent : p.card);
        GpuDrawText(modeNames[i], bx + 12, y + 20,
                    sel ? GpuColor(255, 255, 255) : p.text);
    }
    y += 76;

    // Accent colours.
    GpuDrawText("强调色", x, y, p.sub);
    y += L.fh + 12;
    int sw = 32, gap = 10;
    for (int i = 0; i < 8; ++i) {
        int sx = x + i * (sw + gap);
        if (sx + sw > x + cw) break;
        GpuFillRoundRect(sx, y, sw, sw, 6, accent_color(i));
        if (i == g_accentIndex)
            GpuDrawRect(sx - 3, y - 3, sw + 6, sw + 6, p.text, 2);
    }
    y += sw + 20;
    GpuDrawText(k_accentNames[g_accentIndex], x, y, p.text);
    y += L.fh + 22;

    // Wallpaper preview.
    GpuDrawText("背景", x, y, p.sub);
    y += L.fh + 10;
    int pw = cw > 300 ? 300 : cw;
    int ph = pw * 9 / 16;
    GpuFillRoundRect(x, y, pw, ph, 8, GpuColor(20, 34, 44));
    // Simple landscape preview.
    GpuFillRoundRect(x + 8, y + 8, pw - 16, ph - 16, 6, GpuColor(46, 78, 96));
    GpuFillCircle(x + pw - 60, y + 40, 18, GpuColor(230, 220, 180));
    GpuFillRect(x + 8, y + ph - 48, pw - 16, 40, GpuColor(38, 62, 48));
    GpuDrawText("森林晨雾", x + 14, y + ph - 36, GpuColor(220, 230, 220));
    y += ph + 16;

    // Scale radio rows.
    GpuDrawText("显示缩放", x, y, p.sub);
    y += L.fh + 10;
    int scales[] = { 100, 125, 150, 200 };
    for (int i = 0; i < 4; ++i) {
        int bx = x + i * (cw / 4);
        bool sel = g_scale == scales[i];
        char label[16];
        format(label, sizeof(label), "%d%%", scales[i]);
        GpuFillRoundRect(bx, y, cw / 4 - 8, 34, 6, sel ? p.accent : p.card);
        GpuDrawText(label, bx + 10, y + 9,
                    sel ? GpuColor(255, 255, 255) : p.text);
    }
}

static void page_account(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 24;

    GpuFillCircle(x + 40, y + 20, 38, p.accent);
    GpuDrawText("N", x + 26, y - 2, GpuColor(255, 255, 255), 2);
    GpuDrawText("Nova 用户", x + 96, y + 10, p.text);
    GpuDrawText("本地账户", x + 96, y + 10 + L.fh + 6, p.sub);
    y += 96;

    const char* rows[] = {
        "账户信息", "登录选项", "家庭和其他用户", "同步你的设置", "访问工作或学校"
    };
    for (int i = 0; i < 5; ++i) {
        bool hover = mx >= x && mx < x + cw && my >= y && my < y + 46;
        card(x, y, cw, 46, p, hover);
        GpuDrawText(rows[i], x + 14, y + 13, p.text);
        GpuDrawText(">", x + cw - 24, y + 13, p.sub);
        y += 54;
    }
}

static void page_time(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 24;
    SystemTime now;
    SystemClockNow(&now);
    char date[64], time[32];
    format(date, sizeof(date), "%04u年%02u月%02u日", (u32)now.year,
           (u32)now.month, (u32)now.day);
    format(time, sizeof(time), "%02u:%02u:%02u", (u32)now.hour,
           (u32)now.minute, (u32)now.second);
    GpuDrawText(date, x, y, p.text);
    GpuDrawText(time, x, y + L.fh + 10, p.sub, 2);
    y += L.fh * 3 + 30;

    const char* rows[] = {
        "日期和时间  ·  自动", "时区  ·  (UTC+08:00) 北京", "语言  ·  简体中文",
        "键盘  ·  中文(简体)"
    };
    for (int i = 0; i < 4; ++i) {
        bool hover = mx >= x && mx < x + cw && my >= y && my < y + 48;
        card(x, y, cw, 48, p, hover);
        GpuDrawText(rows[i], x + 14, y + 14, p.text);
        y += 56;
    }
}

static void page_gaming(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 24;
    GpuDrawText("游戏栏", x, y, p.sub);
    y += L.fh + 12;
    card(x, y, cw, 52, p, false);
    row_text("游戏栏", "使用 Win+G 打开", x + 14, y + 10, p, L.fh);
    draw_toggle(x, y, cw, 52, true, p.accent, false);
    y += 72;
    card(x, y, cw, 100, p, false);
    GpuDrawText("3D 渲染演示", x + 14, y + 14, p.text);
    char info[64];
    format(info, sizeof(info), "%u 帧已渲染", Gfx3dFrames());
    GpuDrawText(info, x + 14, y + 14 + L.fh + 8, p.sub);
}

static void page_access(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 24;
    const char* rows[] = { "文本大小", "对比度主题", "讲述人", "键盘", "鼠标", "视觉特效" };
    for (int i = 0; i < 6; ++i) {
        bool hover = mx >= x && mx < x + cw && my >= y && my < y + 46;
        card(x, y, cw, 46, p, hover);
        GpuDrawText(rows[i], x + 14, y + 13, p.text);
        y += 54;
    }
}

static void page_about(const SLayout& L, const Palette& p, int mx, int my)
{
    int cw = L.cw - 48;
    int x = L.cx + 24, y = L.searchY + L.searchH + 20;

    card(x, y, cw, 150, p, false);
    GpuFillRoundRect(x + 20, y + 24, 64, 64, 12, p.accent);
    GpuDrawText("N", x + 36, y + 34, GpuColor(255, 255, 255), 3);
    GpuDrawText("NovaOS 64", x + 104, y + 30, p.text, 2);
    GpuDrawText("版本 1.0.2026 · 内核 0.9.4", x + 104, y + 70, p.sub);
    GpuDrawText("NASM + MSVC + 自研内核", x + 104, y + 70 + L.fh + 6, p.sub);
    y += 170;

    card(x, y, cw, 190, p, false);
    GpuDrawText("设备规格", x + 18, y + 16, p.text);
    y += L.fh + 20;
    char line[256];
    u32 mb = SystemMemoryMb();
    format(line, sizeof(line), "处理器      见 sysinfo 命令");
    GpuDrawText(line, x + 18, y, p.sub);
    y += L.fh + 12;
    format(line, sizeof(line), "内存        %u MB (%llu MB 已安装)",
           mb, (unsigned long long)(SystemMemoryBytes() / (1024 * 1024)));
    GpuDrawText(line, x + 18, y, p.sub);
    y += L.fh + 12;
    format(line, sizeof(line), "显示        %ux%u", GpuWidth(), GpuHeight());
    GpuDrawText(line, x + 18, y, p.sub);
    y += L.fh + 12;
    format(line, sizeof(line), "系统类型    64 位操作系统");
    GpuDrawText(line, x + 18, y, p.sub);
    y += L.fh + 12;
    GpuDrawText("Windows 兼容层: Win32 shim / D2D1-lite", x + 18, y, p.sub);
}

// ---- main draw ------------------------------------------------------------
void SettingsDraw(int x, int y, int w, int h, int mx, int my)
{
    if (w < 120 || h < 100) return;
    SLayout L;
    layout(x, y, w, h, L);
    Palette p = pal();
    // Translucent wash over the window's frosted body: keeps text crisp while
    // letting the blurred desktop tint the large surface.
    GpuFillRectAlpha(x, y, w, h, p.bg, g_theme == 1 ? (u8)224 : (u8)214);

    // Navigation rail.
    if (L.navW) {
        GpuFillRectAlpha(x, y, L.navW, h,
                         g_theme == 1 ? GpuColor(236, 236, 240) : GpuColor(27, 27, 30),
                         g_theme == 1 ? (u8)180 : (u8)170);
        GpuDrawText("设置", x + 18, y + 16, p.text, 2);
        int yy = y + L.headH + 30;
        int rowH = L.fh + 16;
        for (int i = 0; i < PG_COUNT; ++i) {
            bool sel = g_page == k_nav[i].page;
            bool hover = mx >= x + 8 && mx < x + L.navW - 8 &&
                         my >= yy - 3 && my < yy + rowH - 3;
            if (sel)
                GpuFillRoundRect(x + 8, yy - 3, L.navW - 16, rowH - 2, 5,
                                 g_theme == 1 ? GpuColor(214, 226, 240) : GpuColor(48, 52, 60));
            else if (hover)
                GpuFillRoundRect(x + 8, yy - 3, L.navW - 16, rowH - 2, 5, p.cardHover);
            IconDraw(k_nav[i].icon, x + 14, yy - 3, 18);
            char label[24];
            usize n = 0;
            while (k_nav[i].label[n] && n < sizeof(label) - 1) { label[n] = k_nav[i].label[n]; ++n; }
            label[n] = 0;
            GpuDrawText(label, x + 40, yy,
                        sel ? p.accent : (g_theme == 1 ? GpuColor(40, 44, 50) : p.text));
            yy += rowH;
        }
    }

    // Header + search box.
    GpuDrawText(k_nav[g_page].label, L.cx + 24, y + 14, p.text, 2);
    GpuFillRoundRect(L.searchX, L.searchY, L.searchW, L.searchH, L.searchH / 2,
                     g_theme == 1 ? GpuColor(255, 255, 255) : GpuColor(24, 24, 28));
    IconDraw(ICON_SEARCH, L.searchX + 8, L.searchY + (L.searchH - 16) / 2, 16);
    GpuDrawText("搜索设置", L.searchX + 30,
                L.searchY + (L.searchH - L.fh) / 2, p.sub);

    // Content region clipped below the search box.
    GpuSetClip(L.cx + 2, L.searchY + L.searchH + 8,
               L.cw - 4, L.h - L.searchY - L.searchH - 10);
    int shift = -g_contentScroll;
    switch (g_page) {
    case PG_SYSTEM:     page_system(L, p, mx, my + shift); break;
    case PG_BLUETOOTH:  page_bluetooth(L, p, mx, my + shift); break;
    case PG_NETWORK:    page_network(L, p, mx, my + shift); break;
    case PG_PERSONAL:   page_personal(L, p, mx, my + shift); break;
    case PG_ACCOUNT:    page_account(L, p, mx, my + shift); break;
    case PG_TIME:       page_time(L, p, mx, my + shift); break;
    case PG_GAMING:     page_gaming(L, p, mx, my + shift); break;
    case PG_ACCESS:     page_access(L, p, mx, my + shift); break;
    case PG_ABOUT:      page_about(L, p, mx, my + shift); break;
    }
    GpuResetClip();
}

// ---- interaction ----------------------------------------------------------
// Maps the mouse X position on a slider track to a 0..100 value.
static int toggle_slider(int x, int y, int w, int mx)
{
    (void)y;
    int v = (mx - x) * 100 / (w > 0 ? w : 1);
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return v;
}

void SettingsClick(int mx, int my)
{
    int idx = WmIndexByKind(WM_SETTINGS);
    if (idx < 0) return;
    WmWindow* win = WmAt(idx);
    if (!win || win->minimized) return;
    int radius = GpuWidth() < 1440 ? 8 : 12;
    int inset = radius - 2;
    SLayout L;
    layout(win->x + inset, win->y + WmTitleHeight(),
           win->w - 2 * inset, win->h - WmTitleHeight() - inset, L);

    // Navigation rail clicks.
    if (L.navW && mx >= L.x && mx < L.x + L.navW) {
        int yy = L.y + L.headH + 30;
        int rowH = L.fh + 16;
        for (int i = 0; i < PG_COUNT; ++i, yy += rowH)
            if (my >= yy - 3 && my < yy + rowH - 3) {
                g_page = k_nav[i].page;
                g_contentScroll = 0;
                return;
            }
    }

    // Content region: adjust for scroll.
    int cy = my - L.searchY - L.searchH - 8 + g_contentScroll;
    int cw = L.cw - 48;
    int cx = L.cx + 24;
    int y = L.searchY + L.searchH + 18;

    if (g_page == PG_SYSTEM) {
        y += 96;
        if (cy >= y && cy < y + 62) { g_brightness = toggle_slider(cx + 14, cy - y + 32, cw - 28, mx); return; }
        y += 74;
        if (cy >= y && cy < y + 62) { g_volume = toggle_slider(cx + 14, cy - y + 32, cw - 28, mx); return; }
        y += 74;
        bool* toggles[] = { &g_notifications, &g_nightLight, &g_animations, &g_transparency };
        for (int i = 0; i < 4; ++i) {
            if (cy >= y && cy < y + 52) { *toggles[i] = !*toggles[i]; return; }
            y += 64;
        }
        int bw = (cw - 12) / 2;
        if (cy >= y && cy < y + 40) {
            if (mx >= cx && mx < cx + bw) WmShowDesktop();
            else if (mx >= cx + bw + 12 && mx < cx + cw) PowerShutdown();
            return;
        }
    } else if (g_page == PG_BLUETOOTH) {
        if (cy >= y && cy < y + 52) { g_btToggle = !g_btToggle; return; }
        y += 64;
        if (cy >= y && cy < y + 52) { g_airplane = !g_airplane; return; }
    } else if (g_page == PG_NETWORK) {
        if (cy >= y && cy < y + 52) { g_wifiToggle = !g_wifiToggle; return; }
        y += 64 + 82 + 82;
        if (cy >= y && cy < y + 52) { g_dns = !g_dns; return; }
        y += 64;
        if (cy >= y && cy < y + 52) { g_firewall = !g_firewall; return; }
    } else if (g_page == PG_PERSONAL) {
        y += L.fh + 10;
        if (cy >= y && cy < y + 62) {
            int modeW = (cw - 16) / 3;
            int i = (mx - cx) / (modeW + 8);
            if (i >= 0 && i < 3) g_theme = i;
            return;
        }
        y += 76 + L.fh + 12;
        int sw = 32, gap = 10;
        for (int i = 0; i < 8; ++i) {
            int sx = cx + i * (sw + gap);
            if (mx >= sx - 3 && mx < sx + sw + 3 && cy >= y - 3 && cy < y + sw + 3) {
                g_accentIndex = i;
                return;
            }
        }
        y += sw + 20 + L.fh + 22 + L.fh + 10;
        int pw = cw > 300 ? 300 : cw;
        y += pw * 9 / 16 + 16 + L.fh + 10;
        int scales[] = { 100, 125, 150, 200 };
        for (int i = 0; i < 4; ++i) {
            int bx = cx + i * (cw / 4);
            if (mx >= bx && mx < bx + cw / 4 - 8 && cy >= y && cy < y + 34) {
                g_scale = scales[i];
                return;
            }
        }
    }
}

void SettingsKey(int key)
{
    if (key == 27) {
        WmClose(WM_SETTINGS);
    } else if (key == 38 || key == 'w' || key == 'W') {  // up
        g_contentScroll -= 40;
        if (g_contentScroll < 0) g_contentScroll = 0;
    } else if (key == 40 || key == 's' || key == 'S') {  // down
        g_contentScroll += 40;
    }
}
