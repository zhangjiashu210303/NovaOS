#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// TTF / TTC rasteriser — TrueType outlines, no external dependencies.
//
// The font is loaded at runtime from a file in the ESP root (the volume
// manager's bare-name path): "float.ttf" or "float.ttc".  Nothing is baked
// into the kernel image, so the file can be replaced or deleted freely; when
// absent, callers fall back to the legacy 8x16 bitmap face.
//
// Supported: sfnt 0x00010000 / 'true', TTC collections, cmap format 4 and 12,
// glyf simple + composite contours, quadratic Bezier outlines, hmtx advances.
// Variable-font defaults are used as-is (gvar is not applied).
// ---------------------------------------------------------------------------

// Try to load the system font from the root directory.  Call once at boot
// (idempotent).  Returns true when a usable face is resident.
bool  TtfInit();

// True when a font was loaded and glyph outlines can be rasterised.
bool  TtfReady();

// Draw one codepoint at (x, baseline) with a target cap height in pixels.
// `color` is already in framebuffer byte order (GpuColor).  Returns the
// horizontal advance in pixels (0 on a missing glyph: caller falls back).
int   TtfDraw(u32 codepoint, int x, int baseline, int px, u32 color);

// Metrics only (no drawing): advance width of a codepoint at px height.
int   TtfAdvance(u32 codepoint, int px);

// Nominal line height (ascent + descent scaled to px).
int   TtfLineHeight(int px);

// Width of a UTF-8 string at px height, summed advances.
int   TtfTextWidth(const char* utf8, int px);

// Draw a UTF-8 string; returns the final pen x.  `spacing` extra pixels are
// inserted between glyphs (the "letter spacing" tweak).
int   TtfText(const char* utf8, int x, int baseline, int px, u32 color,
              int spacing = 0);

// Name of the loaded face (for diagnostics), or "" when none.
const char* TtfFaceName();
