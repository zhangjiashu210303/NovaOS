#pragma once

#include "gpu.h"
#include "types.h"

// ---------------------------------------------------------------------------
// Glass design system (NovaOS "Liquid Glass")
//
// A single material specification shared by the taskbar, Start menu, window
// chrome, Settings cards and Explorer surfaces so every floating layer uses
// the same rules:
//   * translucent tint laid over a blurred backdrop
//   * a 1px low-contrast hairline (inner border)
//   * a subtle top specular highlight
//   * consistent corner radius
//
// Reference parameters from the design brief: glass fill 54% opacity, 22px
// background blur, dark titles and solid 44px primary buttons kept opaque.
// ---------------------------------------------------------------------------

struct GlassStyle {
    u32 tint;          // fill colour (without alpha)
    u8  fillAlpha;     // fill opacity, 0..255  (54% ~= 138)
    int blur;          // backdrop blur radius in px (~22)
    u32 border;        // hairline colour
    u8  borderAlpha;   // hairline opacity (low contrast)
    u32 highlight;     // top specular colour
    u8  highlightAlpha;
    int radius;        // corner radius
};

// Dark material: translucent dark grey over a blurred backdrop.  Used for the
// taskbar, Start menu and dark window chrome.
inline GlassStyle glassDark(int radius = 12)
{
    GlassStyle s;
    s.tint          = GpuColor(26, 28, 34);
    s.fillAlpha     = 138;   // 54% — let the backdrop colour breathe through
    s.blur          = 22;
    s.border        = GpuColor(190, 205, 225);
    s.borderAlpha   = 34;    // low-contrast hairline
    s.highlight     = GpuColor(255, 255, 255);
    s.highlightAlpha= 30;    // barely-there top sheen
    s.radius        = radius;
    return s;
}

// Slightly deeper variant for large panels (Start menu) that must keep text
// readable over bright wallpaper.
inline GlassStyle glassDeep(int radius = 14)
{
    GlassStyle s = glassDark(radius);
    s.tint      = GpuColor(20, 22, 28);
    s.fillAlpha = 168;
    s.blur      = 22;
    return s;
}

// Light material: low-saturation frosted white over a pastel backdrop.  Used
// by Settings' light theme and the light app shell.
inline GlassStyle glassLight(int radius = 12)
{
    GlassStyle s;
    s.tint          = GpuColor(246, 248, 252);
    s.fillAlpha     = 150;
    s.blur          = 22;
    s.border        = GpuColor(255, 255, 255);
    s.borderAlpha   = 150;
    s.highlight     = GpuColor(255, 255, 255);
    s.highlightAlpha= 190;
    s.radius        = radius;
    return s;
}

// Elevated card sitting on top of another glass layer — less blur (the layer
// beneath is already frosted), stronger fill for content separation.
inline GlassStyle glassCard(bool light, int radius = 10)
{
    GlassStyle s = light ? glassLight(radius) : glassDark(radius);
    s.blur      = 8;
    s.fillAlpha = light ? (u8)176 : (u8)150;
    s.borderAlpha = light ? (u8)170 : (u8)44;
    return s;
}

inline void glassDraw(int x, int y, int w, int h, const GlassStyle& s)
{
    GpuGlassPanel(x, y, w, h, s.radius,
                  s.tint, s.fillAlpha, s.blur,
                  s.border, s.borderAlpha,
                  s.highlight, s.highlightAlpha);
}

// Text colours that stay legible on either material.
inline u32 glassTextDark()   { return GpuColor(232, 236, 242); }
inline u32 glassTextMuted()  { return GpuColor(168, 178, 192); }
inline u32 glassTextOnLight(){ return GpuColor(28, 30, 36); }

// Solid accent used for primary actions (kept opaque per the brief — 44px
// play button stays solid while surrounding glass turns translucent).
inline u32 glassAccent()     { return GpuColor(60, 150, 235); }
