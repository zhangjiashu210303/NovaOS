#include "lume_pixel.h"
#include "gpu.h"

extern "C" {
    // kernel/lume_ui.asm: four bytes per pixel, R,G,B,0 at 1920x1080.
    extern const u8 g_lumeUI[];
    // kernel/lume_ui_mask.asm: 1 bpp packed mask, 30 qwords per row.
    extern const u64 g_lumeMask[];
}

static const int kPW = 1920, kPH = 1080;
// Default OFF: the desktop must be rendered by NovaOS, not by blitting the
// official reference image.  `lume px` enables this only as a comparison aid.
static bool g_pixelMode = false;

bool LumePixelMode() { return g_pixelMode; }
void LumePixelSet(bool on) { g_pixelMode = on; }

void LumePixelDraw(int w, int h)
{
    if (w <= 0 || h <= 0) return;
    for (int y = 0; y < h; ++y) {
        int sy = (int)((u64)y * kPH / (u64)h);
        if (sy >= kPH) sy = kPH - 1;
        for (int x = 0; x < w; ++x) {
            int sx = (int)((u64)x * kPW / (u64)w);
            if (sx >= kPW) sx = kPW - 1;
            const u8* p = g_lumeUI + ((usize)sy * kPW + sx) * 4;
            GpuPixel(x, y, GpuColor(p[0], p[1], p[2]));
        }
    }
}

// Pixel-mask overlay: only blit the pixels the mask marks as UI; unmarked
// pixels keep whatever the live renderer painted underneath (glass, forest).
void LumePixelOverlay(int w, int h, int maskX, int maskY)
{
    if (w <= 0 || h <= 0) return;
    for (int y = 0; y < h; ++y) {
        int sy = (int)((u64)y * kPH / (u64)h);
        if (sy >= kPH) sy = kPH - 1;
        const u64* mrow = g_lumeMask + (usize)sy * 30;
        for (int x = 0; x < w; ++x) {
            int sx = (int)((u64)x * kPW / (u64)w);
            if (sx >= kPW) sx = kPW - 1;
            int mx = maskX + x, my = maskY + y;
            if (mx < 0 || my < 0 || mx >= kPW || my >= kPH) continue;
            u64 word = mrow[mx >> 6];
            if (!((word >> (mx & 63)) & 1)) continue;
            const u8* p = g_lumeUI + ((usize)sy * kPW + sx) * 4;
            GpuPixel(x, y, GpuColor(p[0], p[1], p[2]));
        }
    }
}
