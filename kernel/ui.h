#pragma once

// ---------------------------------------------------------------------------
// NovaOS UI toolkit — one design system, one set of widgets, used by every
// surface (taskbar, Start menu, window chrome, Settings, Explorer, built-in
// panels).  Nothing draws raw rectangles for interactive chrome any more;
// everything goes through here so hover/active/focus feel identical and the
// whole desktop can be rethemed from a single palette.
//
// Layout is immediate-mode: widgets are pure draw functions taking the current
// hit-test state.  Animation is kept in a small id-keyed pool so a capsule can
// grow, a toggle can slide and a card can lift without any retained state in
// the caller.
// ---------------------------------------------------------------------------

#include "types.h"
#include "gpu.h"
#include "glass.h"

// ---- design tokens --------------------------------------------------------

struct UiTheme {
    // Surfaces, back to front.
    u32 window;        // window body wash
    u32 surface;       // panel / card fill
    u32 surfaceAlt;    // raised card
    u32 surfaceHover;  // hover tint
    u32 sunken;        // input wells / track backgrounds
    // Strokes.
    u32 hairline;      // 1px separator / border
    u32 hairlineBright;
    // Text.
    u32 text;          // primary
    u32 textDim;       // secondary
    u32 textMuted;     // tertiary / placeholder
    u32 textOnAccent;  // labels on a filled accent
    // Accent + semantic.
    u32 accent;
    u32 accentSoft;    // translucent accent for selected rows
    u32 ok, warn, danger;
    // Opaque primary-action colour (kept solid per the design brief).
    u32 solid;
};

// Radius + spacing scale (device-independent).  Lume uses generous radii:
// cards 20-26, dock pills fully round, tiles ~14.
namespace ui {
    constexpr int R_SM   = 8;
    constexpr int R_MD   = 12;
    constexpr int R_LG   = 18;
    constexpr int R_XL   = 24;
    constexpr int R_2XL  = 28;
    constexpr int R_PILL = 999;

    constexpr int S_XS   = 4;
    constexpr int S_SM   = 8;
    constexpr int S_MD   = 12;
    constexpr int S_LG   = 18;
    constexpr int S_XL   = 24;

    constexpr int FONT_H = 16;    // logical small-font height
    constexpr float EASE = 0.22f; // easing fraction-per-frame toward target
}

// Colour helpers.
u32  uiMix(u32 a, u32 b, int t);            // lerp, t in 0..255
u32  uiAlpha(u32 color, u8 alpha);          // strip + reserve alpha byte
u32  uiTextOn(u32 bg);                      // black or white, whichever reads

// ---- theme selection ------------------------------------------------------

void            uiSetTheme(const UiTheme& t);
const UiTheme&  uiTheme();
// Installs the built-in dark or light palette (accent applied on top).
void            uiUseDarkPalette(u32 accent);
void            uiUseLightPalette(u32 accent);

// ---- animation pool -------------------------------------------------------
// Each animated widget asks for a value that eases toward `target`.  Callers
// pass a stable `id` (any hash of kind + index).  Returns the eased value.
float uiAnim(int id, float target, float ease = ui::EASE);
bool  uiAnimSettled(int id);                // true when at rest
bool  uiAnyAnimating();                     // drives the repaint scheduler
void  uiAnimBeginFrame();                   // call once at the start of each full repaint
void  uiAnimReset();                        // clear (e.g. on theme swap)

// ---- widgets --------------------------------------------------------------
// All take absolute screen coords.  `hot` = pointer is over the widget,
// `pressed` = it is being held.  Widgets return nothing; the caller owns
// hit-testing so interaction logic stays with the owning surface.

// Frosted panel (wraps glassDraw with theme tint + consistent radius).
void uiPanel(int x, int y, int w, int h, int radius);
// Elevated card that lifts slightly on hover (animated).
void uiCard(int x, int y, int w, int h, int radius, int id, bool hot);
// Tinted card variant (e.g. accent-tinted settings group).
void uiCardTint(int x, int y, int w, int h, int radius, int id, bool hot, u32 tint, u8 alpha);

enum UiButtonStyle {
    UI_BTN_SOLID,     // opaque accent/primary
    UI_BTN_TONAL,     // translucent tinted
    UI_BTN_GHOST,     // borderless, hover-only fill
    UI_BTN_DANGER,    // opaque red
    UI_BTN_ICON      // square icon button
};
// Draws a button.  `enabled` dims it.  `active` shows the pressed look.
void uiButton(int x, int y, int w, int h, const char* label,
              UiButtonStyle style, int id, bool hot, bool pressed, bool enabled = true);
void uiIconButton(int x, int y, int size, int icon, int id,
                  bool hot, bool pressed, bool enabled = true);

// Toggle switch (animated knob + track).
void uiToggle(int x, int y, int w, int h, bool on, int id, bool hot);
// Horizontal slider 0..100 (animated knob).  Returns nothing; caller maps x.
void uiSlider(int x, int y, int w, int h, int value, int id, bool hot);
// Segmented control.  items/selected count; draws a sliding highlight.
void uiSegmented(int x, int y, int w, int h, const char* const* items, int count,
                 int selected, int id);
// Navigation row for a sidebar.
void uiNavRow(int x, int y, int w, int h, const char* label, int icon,
              int id, bool selected, bool hot);
// Generic list row (Explorer entries, Wi-Fi networks, recommendations).
void uiListRow(int x, int y, int w, int h, const char* label, const char* sub,
               int icon, int id, bool selected, bool hot);
// Search / text input well.
void uiInput(int x, int y, int w, int h, const char* text, const char* placeholder,
             bool focused, bool caretOn);
// Progress / usage bar 0..100.
void uiProgress(int x, int y, int w, int h, int value, u32 color);
// Small pill badge.
void uiBadge(int x, int y, const char* text, u32 bg, u32 fg);
// 1px divider.
void uiDivider(int x, int y, int w);
// Vertical scrollbar track + thumb.  `pos`/`total`/`view` are item counts.
void uiScrollbar(int x, int y, int h, int pos, int view, int total);
// Section header (small caps style, dim).
void uiSectionLabel(int x, int y, const char* text);

// Convenience: text with theme defaults.
void uiText(int x, int y, const char* s, u32 color, int scale = 1);
int  uiTextW(const char* s, int scale = 1);
int  uiTextH(int scale = 1);
