#pragma once

#include "gpu.h"

// ---------------------------------------------------------------------------
// NovaOS design tokens
//
// Direction: an instrument panel, not a toy.  The desktop chrome stays quiet
// (one tinted neutral ramp, one accent); colour belongs to the content — the
// wallpaper, the 3D view, the app artwork — not to every label and border.
//
// These helpers replace the scattered GpuColor(120, 235, 210) literals that
// made each panel a slightly different neon.  Everything drawn as chrome
// should read its colour from here or from UiTheme.
// ---------------------------------------------------------------------------

namespace design {

// Tinted neutral ramp, dark to light.  A cold graphite with a slight blue
// cast, like machined metal under a monitor's light.
inline u32 ink0()  { return GpuColor(12, 14, 18); }
inline u32 ink1()  { return GpuColor(20, 23, 29); }
inline u32 ink2()  { return GpuColor(30, 34, 42); }
inline u32 ink3()  { return GpuColor(44, 49, 59); }
inline u32 ink4()  { return GpuColor(62, 68, 80); }
inline u32 ink5()  { return GpuColor(96, 104, 119); }

// Three text roles only.  No fifth shade of cyan.
inline u32 text()       { return GpuColor(232, 236, 242); }
inline u32 textDim()    { return GpuColor(176, 184, 197); }
inline u32 textMuted()  { return GpuColor(132, 141, 157); }

// One accent, used for selection and the primary action.  It never colours
// body text, separators or every icon in a row.
inline u32 accent()     { return GpuColor(74, 148, 226); }

// Semantic colours are toned down: they carry meaning, not decoration.
inline u32 good()       { return GpuColor(108, 178, 142); }
inline u32 warn()       { return GpuColor(196, 158, 88); }
inline u32 bad()        { return GpuColor(206, 108, 114); }

// Hairlines and fills used by chrome.  Draw them through the alpha variants
// so the wallpaper still reads through the layers.
inline u32 hairline()   { return GpuColor(186, 198, 214); }
inline u32 fill()       { return GpuColor(26, 30, 38); }

// 4px spacing grid.  Two-pixel steps are only for nudging inside a control.
constexpr int S1 = 4;
constexpr int S2 = 8;
constexpr int S3 = 12;
constexpr int S4 = 16;
constexpr int S5 = 20;
constexpr int S6 = 24;
constexpr int S8 = 32;

} // namespace design
