#include "ui.h"
#include "icons.h"
#include "format.h"

// ---------------------------------------------------------------------------
// Theme state.
// ---------------------------------------------------------------------------
static UiTheme g_theme;

u32 uiMix(u32 a, u32 b, int t)
{
    if (t <= 0) return a;
    if (t >= 255) return b;
    u32 ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    u32 br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    u32 r = (ar * (255 - t) + br * t) / 255;
    u32 g = (ag * (255 - t) + bg * t) / 255;
    u32 bl = (ab * (255 - t) + bb * t) / 255;
    return (r << 16) | (g << 8) | bl;
}

u32 uiAlpha(u32 color, u8 alpha) { return (color & 0xFFFFFF) | ((u32)alpha << 24); }

u32 uiTextOn(u32 bg)
{
    u32 r = (bg >> 16) & 0xFF, g = (bg >> 8) & 0xFF, b = bg & 0xFF;
    u32 lum = (r * 30 + g * 59 + b * 11) / 100;
    return lum > 140 ? GpuColor(20, 22, 26) : GpuColor(245, 248, 252);
}

void uiSetTheme(const UiTheme& t) { g_theme = t; }
const UiTheme& uiTheme() { return g_theme; }

void uiUseDarkPalette(u32 accent)
{
    // Lume "dark-violet" feel: near-black translucent surfaces, bright thin
    // hairlines, white text.  Fill alphas stay LOW so the wallpaper reads
    // through every glass layer (the whole point of the look).
    UiTheme t;
    t.window       = GpuColor(18, 19, 24);
    t.surface      = GpuColor(30, 32, 40);
    t.surfaceAlt   = GpuColor(42, 45, 55);
    t.surfaceHover = GpuColor(58, 62, 74);
    t.sunken       = GpuColor(14, 15, 19);
    t.hairline     = GpuColor(120, 128, 145);
    t.hairlineBright = GpuColor(255, 255, 255);
    t.text         = GpuColor(246, 248, 252);
    t.textDim      = GpuColor(198, 204, 216);
    t.textMuted    = GpuColor(148, 155, 170);
    t.textOnAccent = GpuColor(255, 255, 255);
    t.accent       = accent;
    t.accentSoft   = uiAlpha(accent, 64);
    t.ok           = GpuColor(96, 214, 156);
    t.warn         = GpuColor(244, 192, 98);
    t.danger       = GpuColor(232, 92, 102);
    t.solid        = accent;
    g_theme = t;
}

void uiUseLightPalette(u32 accent)
{
    UiTheme t;
    t.window       = GpuColor(246, 247, 250);
    t.surface      = GpuColor(255, 255, 255);
    t.surfaceAlt   = GpuColor(244, 246, 251);
    t.surfaceHover = GpuColor(232, 236, 243);
    t.sunken       = GpuColor(234, 237, 243);
    t.hairline     = GpuColor(196, 202, 214);
    t.hairlineBright = GpuColor(255, 255, 255);
    t.text         = GpuColor(24, 26, 32);
    t.textDim      = GpuColor(78, 84, 96);
    t.textMuted    = GpuColor(132, 140, 154);
    t.textOnAccent = GpuColor(255, 255, 255);
    t.accent       = accent;
    t.accentSoft   = uiAlpha(accent, 54);
    t.ok           = GpuColor(40, 168, 100);
    t.warn         = GpuColor(200, 142, 36);
    t.danger       = GpuColor(206, 60, 70);
    t.solid        = accent;
    g_theme = t;
}

// ---------------------------------------------------------------------------
// Animation pool: fixed-size, id-keyed.  Values ease toward their target each
// time uiAnim() is called; uiAnyAnimating() lets the shell keep redrawing.
// ---------------------------------------------------------------------------
struct AnimSlot { int id; float v; float target; };
static AnimSlot g_anims[96];
static int g_animCount = 0;
static bool g_anyAnimating = false;

static AnimSlot* findSlot(int id, bool create)
{
    for (int i = 0; i < g_animCount; ++i)
        if (g_anims[i].id == id)
            return &g_anims[i];
    if (!create || g_animCount >= 96)
        return nullptr;
    AnimSlot* s = &g_anims[g_animCount++];
    s->id = id;
    s->v = 0.0f;
    s->target = 0.0f;
    return s;
}

float uiAnim(int id, float target, float ease)
{
    AnimSlot* s = findSlot(id, true);
    if (!s) return target;
    s->target = target;
    float d = target - s->v;
    if (d > -0.001f && d < 0.001f) {
        s->v = target;
    } else {
        s->v += d * ease;
        g_anyAnimating = true;
    }
    return s->v;
}

bool uiAnimSettled(int id)
{
    AnimSlot* s = findSlot(id, false);
    if (!s) return true;
    float d = s->target - s->v;
    return d > -0.01f && d < 0.01f;
}

bool uiAnyAnimating() { return g_anyAnimating; }
void uiAnimReset()
{
    g_animCount = 0;
    g_anyAnimating = false;
}
// Called once per full repaint by the shell to re-arm the "is animating" flag.
void uiAnimBeginFrame() { g_anyAnimating = false; }

// ---------------------------------------------------------------------------
// Primitives.
// ---------------------------------------------------------------------------
void uiText(int x, int y, const char* s, u32 color, int scale)
{
    GpuDrawText(s, x, y, color, scale);
}
int uiTextW(const char* s, int scale) { return GpuTextWidth(s, scale); }
int uiTextH(int scale) { return GpuTextHeight(scale); }

void uiDivider(int x, int y, int w)
{
    GpuFillRectAlpha(x, y, w, 1, g_theme.hairlineBright, 60);
}

void uiSectionLabel(int x, int y, const char* text)
{
    GpuDrawText(text, x, y, g_theme.textMuted);
}

void uiPanel(int x, int y, int w, int h, int radius)
{
    // Lume surface: low-opacity dark fill over the blur, bright 1px hairline,
    // subtle top sheen.  Wallpaper must read through.
    GlassStyle s = glassDark(radius);
    s.tint = g_theme.window;
    s.fillAlpha = 150;
    s.blur = 22;
    s.border = g_theme.hairlineBright;
    s.borderAlpha = 52;
    s.highlightAlpha = 44;
    glassDraw(x, y, w, h, s);
}

void uiCard(int x, int y, int w, int h, int radius, int id, bool hot)
{
    int lift = (int)(uiAnim(id, hot ? 1.0f : 0.0f) * 1000.0f); // 0..1000
    // Fill lifts from surface to surfaceHover as the card is hovered.
    u32 fill = uiMix(g_theme.surface, g_theme.surfaceHover, lift / 4);
    GpuFillRoundRectAlpha(x, y, w, h, radius, fill, 150);
    GpuDrawRoundRectAlpha(x, y, w, h, radius, g_theme.hairlineBright,
                          (u8)(34 + lift / 30), 1);
    GpuTopHighlight(x, y, w, radius, GpuColor(255, 255, 255),
                    (u8)(20 + lift / 40));
}

void uiCardTint(int x, int y, int w, int h, int radius, int id, bool hot,
                u32 tint, u8 alpha)
{
    int lift = (int)(uiAnim(id, hot ? 1.0f : 0.0f) * 1000.0f);
    GpuFillRoundRectAlpha(x, y, w, h, radius, tint, (u8)(alpha + lift / 20));
    GpuDrawRoundRectAlpha(x, y, w, h, radius, g_theme.hairlineBright,
                          (u8)(34 + lift / 30), 1);
    GpuTopHighlight(x, y, w, radius, GpuColor(255, 255, 255), 34);
}

static u32 styleFill(UiButtonStyle st, bool enabled, bool hot, bool pressed, float a)
{
    const UiTheme& t = g_theme;
    u32 base;
    switch (st) {
    case UI_BTN_SOLID:  base = t.solid; break;
    case UI_BTN_DANGER: base = t.danger; break;
    case UI_BTN_TONAL:  base = t.accentSoft; break;
    case UI_BTN_GHOST:  base = t.surfaceHover; break;
    case UI_BTN_ICON:   base = t.surfaceHover; break;
    default:            base = t.surface; break;
    }
    if (pressed) base = uiMix(base, GpuColor(0, 0, 0), 60);
    else if (hot) base = uiMix(base, GpuColor(255, 255, 255), 40);
    if (!enabled) base = uiMix(base, t.sunken, 120);
    (void)a;
    return base;
}

void uiButton(int x, int y, int w, int h, const char* label, UiButtonStyle style,
              int id, bool hot, bool pressed, bool enabled)
{
    float lift = uiAnim(id, hot ? 1.0f : 0.0f);
    int r = (h >= 40) ? ui::R_MD : ui::R_SM;
    u32 fill = styleFill(style, enabled, hot, pressed, lift);
    u8 alpha = (style == UI_BTN_GHOST) ? (u8)(hot ? 150 : 0)
             : (style == UI_BTN_TONAL) ? 210 : 235;
    if (style == UI_BTN_GHOST && alpha == 0) {
        // nothing behind: only the label shows until hovered
    } else {
        GpuFillRoundRectAlpha(x, y, w, h, r, fill, alpha);
        if (style == UI_BTN_SOLID || style == UI_BTN_DANGER)
            GpuTopHighlight(x, y, w, r, GpuColor(255, 255, 255), 40);
        else
            GpuDrawRoundRectAlpha(x, y, w, h, r, g_theme.hairlineBright, 40, 1);
    }
    if (label) {
        u32 fg = (style == UI_BTN_SOLID || style == UI_BTN_DANGER)
                     ? uiTextOn(fill) : g_theme.text;
        if (!enabled) fg = g_theme.textMuted;
        int tw = GpuTextWidth(label);
        GpuDrawText(label, x + (w - tw) / 2, y + (h - GpuTextHeight()) / 2, fg);
    }
}

void uiIconButton(int x, int y, int size, int icon, int id, bool hot, bool pressed,
                  bool enabled)
{
    uiButton(x, y, size, size, nullptr, UI_BTN_GHOST, id, hot, pressed, enabled);
    u32 col = enabled ? g_theme.text : g_theme.textMuted;
    IconDraw(icon, x + (size - 20) / 2, y + (size - 20) / 2, 20);
    (void)col;
}

void uiToggle(int x, int y, int w, int h, bool on, int id, bool hot)
{
    const UiTheme& t = g_theme;
    int tw = 44, th = 24;
    int tx = x + w - tw;
    int ty = y + (h - th) / 2;
    float k = uiAnim(id, on ? 1.0f : 0.0f);
    u32 track = uiMix(t.sunken, t.accent, (int)(k * 255) * (hot ? 1 : 1));
    if (!on) track = uiMix(t.sunken, t.hairline, hot ? 40 : 0);
    GpuFillRoundRect(tx, ty, tw, th, th / 2, track);
    if (on)
        GpuFillRoundRect(tx, ty, tw, th, th / 2, uiMix(t.sunken, t.accent, (int)(k * 255)));
    int kx = (int)(tx + 2 + (tw - th) * k);
    GpuFillCircle(kx + (th - 4) / 2, ty + th / 2, (th - 4) / 2, GpuColor(255, 255, 255));
    GpuFillCircle(kx + (th - 4) / 2, ty + th / 2, (th - 4) / 2 - 1,
                  GpuColor(250, 252, 255));
}

void uiSlider(int x, int y, int w, int h, int value, int id, bool hot)
{
    const UiTheme& t = g_theme;
    float k = uiAnim(id, (float)value / 100.0f);
    int ty = y + h / 2;
    int trackH = hot ? 6 : 5;
    GpuFillRoundRect(x, ty - trackH / 2, w, trackH, trackH / 2, t.sunken);
    int fillW = (int)(w * k);
    if (fillW > 0)
        GpuFillRoundRect(x, ty - trackH / 2, fillW, trackH, trackH / 2, t.accent);
    int kx = x + fillW;
    int kr = hot ? 9 : 8;
    GpuFillCircle(kx, ty, kr, t.accent);
    GpuFillCircle(kx, ty, kr - 3, GpuColor(255, 255, 255));
}

void uiSegmented(int x, int y, int w, int h, const char* const* items, int count,
                 int selected, int id)
{
    const UiTheme& t = g_theme;
    if (count <= 0) return;
    int segW = w / count;
    GpuFillRoundRect(x, y, w, h, ui::R_MD, t.sunken);
    // Sliding highlight.
    float k = uiAnim(id, (float)selected);
    int hx = x + (int)(k * segW);
    GpuFillRoundRect(hx + 2, y + 2, segW - 4, h - 4, ui::R_MD - 2, t.accent);
    for (int i = 0; i < count; ++i) {
        u32 fg = (i == selected) ? uiTextOn(t.accent) : t.text;
        int tw = GpuTextWidth(items[i]);
        GpuDrawText(items[i], x + i * segW + (segW - tw) / 2,
                    y + (h - GpuTextHeight()) / 2, fg);
    }
}

void uiNavRow(int x, int y, int w, int h, const char* label, int icon,
              int id, bool selected, bool hot)
{
    const UiTheme& t = g_theme;
    float k = uiAnim(id, (hot || selected) ? 1.0f : 0.0f);
    if (selected) {
        GpuFillRoundRectAlpha(x, y, w, h, ui::R_SM + 1, t.accent, 60);
        // Accent pill on the leading edge.
        GpuFillRoundRect(x + 2, y + h / 4, 3, h / 2, 2, t.accent);
    } else if (k > 0.02f) {
        GpuFillRoundRectAlpha(x, y, w, h, ui::R_SM + 1, t.surfaceHover,
                              (u8)((int)(k * 140)));
    }
    u32 fg = selected ? t.text : t.textDim;
    if (icon >= 0) IconDraw(icon, x + 12, y + (h - 18) / 2, 18);
    GpuDrawText(label, x + 40, y + (h - GpuTextHeight()) / 2, fg);
}

void uiListRow(int x, int y, int w, int h, const char* label, const char* sub,
               int icon, int id, bool selected, bool hot)
{
    const UiTheme& t = g_theme;
    float k = uiAnim(id, (hot || selected) ? 1.0f : 0.0f);
    if (selected) {
        GpuFillRoundRectAlpha(x, y, w, h, ui::R_SM + 1, t.accent, 66);
        GpuDrawRoundRectAlpha(x, y, w, h, ui::R_SM + 1, t.accent, 120, 1);
    } else if (k > 0.02f) {
        GpuFillRoundRectAlpha(x, y, w, h, ui::R_SM + 1, t.surfaceHover,
                              (u8)((int)(k * 150)));
    }
    int textX = x + 12;
    if (icon >= 0) { IconDraw(icon, x + 10, y + (h - 20) / 2, 20); textX = x + 38; }
    u32 fg = selected ? t.text : t.text;
    if (sub) {
        GpuDrawText(label, textX, y + 6, fg);
        GpuDrawText(sub, textX, y + 6 + GpuTextHeight() + 2, t.textMuted);
    } else {
        GpuDrawText(label, textX, y + (h - GpuTextHeight()) / 2, fg);
    }
}

void uiInput(int x, int y, int w, int h, const char* text, const char* placeholder,
             bool focused, bool caretOn)
{
    const UiTheme& t = g_theme;
    GpuFillRoundRect(x, y, w, h, h / 2, t.sunken);
    GpuDrawRoundRectAlpha(x, y, w, h, h / 2,
                          focused ? t.accent : t.hairline, focused ? 180 : 90, 1);
    IconDraw(ICON_SEARCH, x + 10, y + (h - 16) / 2, 16);
    int tx = x + 34;
    int ty = y + (h - GpuTextHeight()) / 2;
    if (text && text[0]) {
        GpuDrawText(text, tx, ty, t.text);
        if (focused && caretOn) {
            int cw = GpuTextWidth(text) + 1;
            GpuFillRect(tx + cw, y + 5, 1, h - 10, t.accent);
        }
    } else {
        GpuDrawText(placeholder ? placeholder : "", tx, ty, t.textMuted);
        if (focused && caretOn)
            GpuFillRect(tx, y + 5, 1, h - 10, t.accent);
    }
}

void uiProgress(int x, int y, int w, int h, int value, u32 color)
{
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    GpuFillRoundRect(x, y, w, h, h / 2, g_theme.sunken);
    int fw = w * value / 100;
    if (fw > 0) GpuFillRoundRect(x, y, fw, h, h / 2, color);
}

void uiBadge(int x, int y, const char* text, u32 bg, u32 fg)
{
    int tw = GpuTextWidth(text);
    int w = tw + 14, h = GpuTextHeight() + 6;
    GpuFillRoundRect(x, y, w, h, h / 2, bg);
    GpuDrawText(text, x + 7, y + 3, fg);
}

void uiScrollbar(int x, int y, int h, int pos, int view, int total)
{
    if (total <= view || h <= 0) return;
    int th = h * view / total;
    if (th < 24) th = 24;
    int ty = y + (h - th) * pos / (total - view > 0 ? total - view : 1);
    GpuFillRoundRect(x, y, 4, h, 2, uiAlpha(g_theme.hairline, 60));
    GpuFillRoundRect(x, ty, 4, th, 2, uiAlpha(g_theme.hairlineBright, 150));
}
