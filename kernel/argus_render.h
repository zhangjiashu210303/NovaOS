#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// Argus render layer
//
// The upstream Argus is a GPUI (wgpu) application.  NovaOS has no compositor
// for arbitrary GPU shaders, so the visual language is re-expressed on top of
// the kernel's immediate-mode primitives (rounded fills, hairlines, bitmap
// text, alpha layers).  This header is the seam: argus.cpp asks for a card,
// a sparkline or a table row and never touches GpuDraw* directly, so a future
// windowed backend (or a user-mode NVP canvas) only needs to reimplement
// argusui::*.
//
// Metrics follow the upstream layout: 8px grid, 10px card radius, 1px
// hairlines, one accent.  Text is the embedded 8x16 glyph font at scale 1.
// ---------------------------------------------------------------------------

namespace argusui {

struct Theme {
    const char* name;
    u32 bg;          // window background
    u32 chrome;      // sidebar / top bar
    u32 card;        // card surface
    u32 cardAlt;     // table row alternate / inset well
    u32 border;
    u32 hairline;
    u32 text;
    u32 textDim;
    u32 textMuted;
    u32 accent;
    u32 accentSoft;  // translucent accent for selection
    u32 good, warn, bad;
    u32 track;       // progress / chart grid base
    bool dark;
};

const Theme& Light();
const Theme& Dark();
void SetDark(bool on);
bool IsDark();
const Theme& Current();

// Frame scope: sets the clip and switches to the compact glyph font.
void Begin(int x, int y, int w, int h);
void End();

// --- primitives -----------------------------------------------------------
// Raw canvas ops.  argus.cpp uses these instead of Gpu* so the drawing
// backend stays behind this seam.
void Fill(int x, int y, int w, int h, u32 color);
void FillAlpha(int x, int y, int w, int h, u32 color, u8 alpha);
void FillRound(int x, int y, int w, int h, int radius, u32 color);
void OutlineRound(int x, int y, int w, int h, int radius, u32 color, int thickness = 1);
void Outline(int x, int y, int w, int h, u32 color, int thickness = 1);
void FillCircle(int cx, int cy, int r, u32 color);
void Line(int x0, int y0, int x1, int y1, u32 color);

void Panel(int x, int y, int w, int h, int radius, u32 fill, u32 border);
void Card(int x, int y, int w, int h, int radius = 10);
void Well(int x, int y, int w, int h, int radius = 8);
void HLine(int x, int y, int w, u32 color);
void VLine(int x, int y, int h, u32 color);
void SectionLabel(int x, int y, const char* s);

// --- text -----------------------------------------------------------------
void Text(const char* s, int x, int y, u32 color, int scale = 1);
int  Width(const char* s, int scale = 1);
int  Height(int scale = 1);
void TextCenter(const char* s, int cx, int y, u32 color, int scale = 1);
void TextRight(const char* s, int rx, int y, u32 color, int scale = 1);
// Truncate with an ellipsis so a long task name never bleeds into the next
// column.  Returns the width actually used.
int  TextEllipsis(const char* s, int x, int y, int maxW, u32 color, int scale = 1);
void TextEllipsisCenter(const char* s, int cx, int y, int maxW, u32 color, int scale = 1);

// --- controls -------------------------------------------------------------
int  TabWidth(const char* s);
void Tab(const char* s, int x, int y, int h, bool active);   // returns nothing; use TabWidth
void Badge(const char* s, int x, int y, int h, u32 bg, u32 fg);
void Button(const char* s, int x, int y, int w, int h, bool primary, bool hover);
void Progress(int x, int y, int w, int h, u32 permille, u32 fill);
// Vertical 1px bars, used by the per-core column in the performance page.
void Meter(int x, int y, int w, int h, u32 permille, u32 fill);
void Sparkline(int x, int y, int w, int h, const u8* pts, int n, u32 color, bool area);
void GridLines(int x, int y, int w, int h, int rows);
void Dot(int cx, int cy, int r, u32 color);

// --- formatting helpers ---------------------------------------------------
void FmtPercent(char* out, usize cap, u32 permille);      // "42%"
void FmtBytes(char* out, usize cap, u64 bytes);           // "1.2 GiB"
void FmtRate(char* out, usize cap, u64 bytesPerSec);      // "1.2 MiB/s"
void FmtUptime(char* out, usize cap, u64 seconds);        // "1天 02:03:04"

} // namespace argusui
