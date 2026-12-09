#pragma once

#include "types.h"

struct GpuModeInfo {
    u64 fb_phys;
    u32 width;
    u32 height;
    u32 pitch;
    u32 format;
    bool bgr;
    u32* back;
};

bool GpuInit(u64 fb_phys, u32 width, u32 height, u32 pitch, u32 format, void* backbuffer,
             u32 virtualWidth = 0, u32 virtualHeight = 0);
void GpuPresent();
void GpuPresentRect(int x, int y, int w, int h);
void GpuClear(u32 color);
void GpuSetClip(int x, int y, int w, int h);
void GpuResetClip();

// Draw into an offscreen u32 surface instead of the desktop backbuffer.
// Targets stack (useful for nested window painting) and restore the clip.
void GpuPushTarget(u32* surface, int width, int height);
void GpuPopTarget();

void GpuPixel(int x, int y, u32 color);
void GpuFillRect(int x, int y, int w, int h, u32 color);
void GpuFillRectAlpha(int x, int y, int w, int h, u32 color, u8 alpha);
// Scale an RGBA8888 bitmap (0xAARRGGBB) into a square and alpha-blend it.
void GpuDrawIcon(int x, int y, int size, const u32* pixels, int srcW, int srcH);
void GpuDrawRect(int x, int y, int w, int h, u32 color, int thickness = 1);
void GpuDrawLine(int x0, int y0, int x1, int y1, u32 color);
void GpuDrawLineWidth(int x0, int y0, int x1, int y1, u32 color, int width);
void GpuFillCircle(int cx, int cy, int radius, u32 color);
void GpuFillRoundRect(int x, int y, int w, int h, int radius, u32 color);
void GpuGradientV(int x, int y, int w, int h, u32 top, u32 bottom);

// --- Glassmorphism primitives --------------------------------------------
// Separable sliding-window box blur applied IN PLACE to the current target.
// Reads the pixels already composited underneath, so call it before drawing
// the translucent panel.  Radius is clamped to a sane range; cost is O(w*h)
// independent of radius.  Respects the active clip rectangle.
void GpuBlurRect(int x, int y, int w, int h, int radius);
// Fill a rounded rectangle with alpha blending (glass tint layers).
void GpuFillRoundRectAlpha(int x, int y, int w, int h, int radius, u32 color, u8 alpha);
// Stroke a rounded rectangle outline with alpha (1px inner hairline / border).
void GpuDrawRoundRectAlpha(int x, int y, int w, int h, int radius, u32 color, u8 alpha, int thickness = 1);
void GpuDrawRoundRect(int x, int y, int w, int h, int radius, u32 color, int thickness = 1);
// Subtle top-edge specular highlight that makes a glass panel read as glass.
void GpuTopHighlight(int x, int y, int w, int radius, u32 color, u8 alpha);
// One-call frosted panel: blur backdrop -> tint -> hairline -> highlight.
void GpuGlassPanel(int x, int y, int w, int h, int radius,
                   u32 tint, u8 fillAlpha, int blurRadius,
                   u32 border, u8 borderAlpha, u32 highlight, u8 highlightAlpha);

void GpuDrawChar(char c, int x, int y, u32 color, int scale = 1);
void GpuDrawText(const char* text, int x, int y, u32 color, int scale = 1);
void GpuDrawTextShadow(const char* text, int x, int y, u32 color, u32 shadow, int scale = 1);
int  GpuTextWidth(const char* text, int scale = 1);
int  GpuUtf8TextWidth(const char* text, int scale = 1);
int  GpuTextHeight(int scale = 1);

// UTF-16 text (code units, host order).  Surrogate pairs are decoded to a
// single codepoint; BMP chars map straight into the embedded glyph tables.
// Returns the number of code units consumed.
int  GpuDrawCjkText(const u16* utf16, int len, int x, int y, u32 color, int scale = 1);
int  GpuCjkTextWidth(const u16* utf16, int len, int scale = 1);

// Compact text mode: render the 16x32 glyph font at 8x16 (sampled), which
// keeps low-resolution panels (1024x768, 1280x800) readable instead of using
// enormous characters.  All text helpers honour this flag.
void GpuSetSmallFont(bool on);
bool GpuSmallFont();

u32 GpuColor(u8 r, u8 g, u8 b);
u32 GpuBlend(u32 dst, u32 src, u8 alpha);
u32 GpuWidth();
u32 GpuHeight();
u32 GpuPitch();
u32 GpuNativeWidth();
u32 GpuNativeHeight();
u64 GpuFbPhys();

// Firmware GOP mode list captured at boot (for diagnostics).
int GopModeCount();
bool GopModeAt(int index, u32* w, u32* h, u32* fmt);
int GopModeChosen();
const GpuModeInfo& GpuInfo();
