#include "gpu.h"
#include "gpu_drv.h"
#include "font16x32.h"
#include "font8x16.h"
#include "font_cjk.h"
#include "font_lume.h"
#include "lume_refraction_table.h"

static GpuModeInfo g_info{};
static u32* g_fb = nullptr;
static u32 g_stride = 0;
static u32 g_nativeW = 0, g_nativeH = 0, g_nativePitch = 0;
static u16 g_xmap[8192];
static int g_clip_x = 0, g_clip_y = 0, g_clip_w = 0, g_clip_h = 0;
static bool g_clip_on = false;
static bool g_smallFont = false;
static bool g_lumeFont = false;
static bool g_lumeHalf = false;
// Native drivers may hand us a framebuffer that is already the drawing
// surface (virtio-gpu attaches guest RAM as the resource backing store).  In
// that case the 8 MiB backbuffer -> framebuffer memcpy on every present is
// pure waste: the device reads the same pixels we draw into.
static bool g_directFramebuffer = false;

void GpuSetSmallFont(bool on) { g_smallFont = on; }
bool GpuSmallFont() { return g_smallFont; }
void GpuSetLumeFont(bool on) { g_lumeFont = on; }
void GpuSetLumeHalf(bool on) { g_lumeHalf = on; }
bool GpuLumeHalf() { return g_lumeHalf; }

// Blit a 4-bit coverage glyph.  The small face is 16px, the hero face is a
// native 32px raster so large headings are not just blown-up small glyphs.
// Half-size blit for the Lume big face: sample 32px glyphs down to 16px so
// per-card titles can use the smooth display hierarchy of the official UI
// without a second font table.
static void lume_blit_rows_half(const u8* rows, int stride, int w, int h,
                                int x, int y, u32 color)
{
    if (!rows) return;
    int hw = w / 2, hh = h / 2;
    for (int row = 0; row < hh; ++row) {
        int sr = row * 2, sr2 = row * 2 + 1;
        if (sr2 >= h) sr2 = h - 1;
        for (int col = 0; col < hw; ++col) {
            int sc = col * 2, sc2 = col * 2 + 1;
            if (sc2 >= w) sc2 = w - 1;
            int cov = 0;
            const int rs[2] = {sr, sr2};
            const int cs[2] = {sc, sc2};
            for (int i = 0; i < 2; ++i) {
                for (int j = 0; j < 2; ++j) {
                    u8 packed = rows[rs[i] * stride + (cs[j] >> 1)];
                    cov += (cs[j] & 1) ? (packed & 0x0F) : (packed >> 4);
                }
            }
            if (!cov) continue;
            GpuFillRectAlpha(x + col, y + row, 1, 1, color, (u8)(cov * 17 / 4));
        }
    }
}

static void lume_blit_rows(const u8* rows, int stride, int w, int h,
                           int x, int y, u32 color, int sx, int sy)
{
    if (!rows || sx < 1 || sy < 1) return;
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            u8 packed = rows[row * stride + (col >> 1)];
            int nib = (col & 1) ? (packed & 0x0F) : (packed >> 4);
            if (!nib) continue;
            GpuFillRectAlpha(x + col * sx, y + row * sy, sx, sy,
                             color, (u8)(nib * 17));
        }
    }
}

bool GpuInit(u64 fb_phys, u32 width, u32 height, u32 pitch, u32 format, void* backbuffer,
             u32 virtualWidth, u32 virtualHeight)
{
    if (!fb_phys || !backbuffer || !width || !height || !pitch)
        return false;
    if (!virtualWidth || !virtualHeight) {
        virtualWidth = width;
        virtualHeight = height;
    }
    g_nativeW = width;
    g_nativeH = height;
    g_nativePitch = pitch;
    g_info.fb_phys = fb_phys;
    g_info.width = virtualWidth;
    g_info.height = virtualHeight;
    g_info.pitch = virtualWidth * 4;
    g_info.format = format;
    g_info.bgr = (format == 1); // EFI_PIXEL_BLUE_GREEN_RED_RESERVED_8BIT
    g_info.back = (u32*)backbuffer;
    g_fb = (u32*)(usize)fb_phys;
    g_directFramebuffer = (g_info.back == g_fb);
    g_stride = virtualWidth;
    GpuResetClip();
    return true;
}

u32 GpuColor(u8 r, u8 g, u8 b)
{
    if (g_info.bgr)
        return ((u32)r << 16) | ((u32)g << 8) | b;
    return ((u32)b << 16) | ((u32)g << 8) | r;
}

// Exact rounded division by 255 without the CPU's slow integer divide.
static inline u32 div255(u32 v)
{
    return ((v + 128u) * 257u) >> 16;
}

u32 GpuBlend(u32 dst, u32 src, u8 alpha)
{
    u32 dr = (dst >> 16) & 0xFF, dg = (dst >> 8) & 0xFF, db = dst & 0xFF;
    u32 sr = (src >> 16) & 0xFF, sg = (src >> 8) & 0xFF, sb = src & 0xFF;
    u32 ia = 255u - alpha;
    u32 r = div255(sr * alpha + dr * ia);
    u32 g = div255(sg * alpha + dg * ia);
    u32 b = div255(sb * alpha + db * ia);
    return (r << 16) | (g << 8) | b;
}

void GpuSetClip(int x, int y, int w, int h)
{
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > (int)g_info.width) x2 = (int)g_info.width;
    if (y2 > (int)g_info.height) y2 = (int)g_info.height;
    if (x2 < x1) x2 = x1;
    if (y2 < y1) y2 = y1;
    g_clip_x = x1;
    g_clip_y = y1;
    g_clip_w = x2 - x1;
    g_clip_h = y2 - y1;
    g_clip_on = true;
}

void GpuResetClip()
{
    g_clip_x = 0;
    g_clip_y = 0;
    g_clip_w = (int)g_info.width;
    g_clip_h = (int)g_info.height;
    g_clip_on = false;
}

// Offscreen target stack: saves the drawing surface, dimensions and clip so
// SDK programs can draw into their own window buffers with all Gpu primitives.
struct TargetState {
    u32* back;
    u32  width, height;
    u32  stride;
    int  clipX, clipY, clipW, clipH;
    bool clipOn;
};
static TargetState g_targetStack[8];
static int g_targetDepth = 0;

void GpuPushTarget(u32* surface, int width, int height)
{
    if (!surface || width <= 0 || height <= 0 || g_targetDepth >= 8)
        return;
    TargetState& s = g_targetStack[g_targetDepth++];
    s.back = g_info.back;
    s.width = g_info.width;
    s.height = g_info.height;
    s.stride = g_stride;
    s.clipX = g_clip_x; s.clipY = g_clip_y;
    s.clipW = g_clip_w; s.clipH = g_clip_h;
    s.clipOn = g_clip_on;
    g_info.back = surface;
    g_info.width = (u32)width;
    g_info.height = (u32)height;
    g_stride = (u32)width;
    GpuResetClip();
}

void GpuPopTarget()
{
    if (g_targetDepth <= 0)
        return;
    TargetState& s = g_targetStack[--g_targetDepth];
    g_info.back = s.back;
    g_info.width = s.width;
    g_info.height = s.height;
    g_stride = s.stride;
    g_clip_x = s.clipX; g_clip_y = s.clipY;
    g_clip_w = s.clipW; g_clip_h = s.clipH;
    g_clip_on = s.clipOn;
}

void GpuPresent()
{
    if (g_nativeW == g_info.width && g_nativeH == g_info.height) {
        if (!g_directFramebuffer)
            memcpy((void*)(usize)g_info.fb_phys, g_info.back,
                   (usize)g_nativePitch * g_nativeH);
        GpuDriverPresentFrame();
        return;
    }

    // Scale the logical (UI) surface into the real framebuffer, preserving the
    // aspect ratio and centring it with black bars.  Works for both up-scaling
    // (2K/4K) and down-scaling (small panels), so the whole desktop is always
    // visible no matter which firmware mode we ended up with.
    const u32 lw = g_info.width, lh = g_info.height;
    u32 destW, destH;
    u64 byWidthH = (u64)g_nativeW * lh / lw;
    if (byWidthH <= g_nativeH) {
        destW = g_nativeW;
        destH = (u32)byWidthH;
    } else {
        destH = g_nativeH;
        destW = (u32)((u64)g_nativeH * lw / lh);
    }
    if (destW > g_nativeW) destW = g_nativeW;
    if (destH > g_nativeH) destH = g_nativeH;
    const u32 offX = (g_nativeW - destW) / 2;
    const u32 offY = (g_nativeH - destH) / 2;

    // Precompute the horizontal source mapping once per frame.
    for (u32 x = 0; x < g_nativeW && x < 8192; ++x) {
        if (x < offX || x >= offX + destW)
            g_xmap[x] = 0xFFFF;
        else
            g_xmap[x] = (u16)((u64)(x - offX) * lw / destW);
    }

    u32* src = g_info.back;
    u8* dst = (u8*)(usize)g_info.fb_phys;
    for (u32 y = 0; y < g_nativeH; ++y) {
        u32* drow = (u32*)(dst + (usize)y * g_nativePitch);
        if (y < offY || y >= offY + destH) {
            for (u32 x = 0; x < g_nativeW; ++x)
                drow[x] = 0;
            continue;
        }
        u32 sy = (u32)((u64)(y - offY) * lh / destH);
        const u32* srow = src + (usize)sy * g_stride;
        u32 x = 0;
        for (; x < offX && x < g_nativeW; ++x)
            drow[x] = 0;
        for (; x < offX + destW && x < g_nativeW; ++x)
            drow[x] = srow[g_xmap[x]];
        for (; x < g_nativeW; ++x)
            drow[x] = 0;
    }
    GpuDriverPresentFrame();
}

void GpuPresentRect(int x, int y, int w, int h)
{
    // Dirty-rectangle present used by the cursor fast path.  Only valid when
    // the UI surface maps 1:1 onto the native framebuffer.
    if (g_nativeW != g_info.width || g_nativeH != g_info.height) {
        GpuPresent();
        return;
    }
    if (w <= 0 || h <= 0)
        return;
    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = x + w; if (x2 > (int)g_info.width) x2 = (int)g_info.width;
    int y2 = y + h; if (y2 > (int)g_info.height) y2 = (int)g_info.height;
    if (x2 <= x1 || y2 <= y1)
        return;
    if (!g_directFramebuffer) {
        u8* dst = (u8*)(usize)g_info.fb_phys;
        const u32* src = g_info.back;
        usize rowBytes = (usize)(x2 - x1) * 4;
        for (int yy = y1; yy < y2; ++yy)
            memcpy(dst + (usize)yy * g_nativePitch + (usize)x1 * 4,
                   src + (usize)yy * g_stride + x1, rowBytes);
    }
    GpuDriverPresentFrameRect(x1, y1, x2 - x1, y2 - y1);
}

void GpuClear(u32 color)
{
    memset32(g_info.back, color, (usize)g_stride * g_info.height);
}

void GpuPixel(int x, int y, u32 color)
{
    if (x < g_clip_x || y < g_clip_y || x >= g_clip_x + g_clip_w || y >= g_clip_y + g_clip_h)
        return;
    g_info.back[(usize)y * g_stride + (usize)x] = color;
}

void GpuFillRect(int x, int y, int w, int h, u32 color)
{
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    if (x2 <= x1 || y2 <= y1) return;
    for (int yy = y1; yy < y2; ++yy)
        memset32(g_info.back + (usize)yy * g_stride + x1, color, (usize)(x2 - x1));
}

void GpuFillRectAlpha(int x, int y, int w, int h, u32 color, u8 alpha)
{
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    if (x2 <= x1 || y2 <= y1) return;
    for (int yy = y1; yy < y2; ++yy) {
        u32* row = g_info.back + (usize)yy * g_stride;
        for (int xx = x1; xx < x2; ++xx)
            row[xx] = GpuBlend(row[xx], color, alpha);
    }
}

void GpuDrawIcon(int x, int y, int size, const u32* pixels, int srcW, int srcH)
{
    if (!pixels || srcW <= 0 || srcH <= 0 || size <= 0)
        return;
    int x1 = x, y1 = y, x2 = x + size, y2 = y + size;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    if (x2 <= x1 || y2 <= y1) return;
    for (int yy = y1; yy < y2; ++yy) {
        int sy = (yy - y) * srcH / size;
        u32* row = g_info.back + (usize)yy * g_stride;
        for (int xx = x1; xx < x2; ++xx) {
            int sx = (xx - x) * srcW / size;
            u32 c = pixels[(usize)sy * srcW + sx];
            u8 a = (u8)(c >> 24);
            if (!a) continue;
            if (a == 255) row[xx] = c & 0xFFFFFF;
            else row[xx] = GpuBlend(row[xx], c & 0xFFFFFF, a);
        }
    }
}

void GpuDrawRect(int x, int y, int w, int h, u32 color, int thickness)
{
    if (thickness < 1) thickness = 1;
    GpuFillRect(x, y, w, thickness, color);
    GpuFillRect(x, y + h - thickness, w, thickness, color);
    GpuFillRect(x, y, thickness, h, color);
    GpuFillRect(x + w - thickness, y, thickness, h, color);
}

void GpuDrawLine(int x0, int y0, int x1, int y1, u32 color)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        GpuPixel(x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void GpuDrawLineWidth(int x0, int y0, int x1, int y1, u32 color, int width)
{
    if (width <= 1) {
        GpuDrawLine(x0, y0, x1, y1, color);
        return;
    }
    int r = width / 2;
    for (int oy = -r; oy <= r; ++oy)
        for (int ox = -r; ox <= r; ++ox)
            GpuDrawLine(x0 + ox, y0 + oy, x1 + ox, y1 + oy, color);
}

void GpuFillCircle(int cx, int cy, int radius, u32 color)
{
    int x = radius;
    int y = 0;
    int err = 1 - x;
    while (x >= y) {
        GpuFillRect(cx - x, cy + y, 2 * x + 1, 1, color);
        GpuFillRect(cx - x, cy - y, 2 * x + 1, 1, color);
        GpuFillRect(cx - y, cy + x, 2 * y + 1, 1, color);
        GpuFillRect(cx - y, cy - x, 2 * y + 1, 1, color);
        ++y;
        if (err < 0) err += 2 * y + 1;
        else { --x; err += 2 * (y - x) + 1; }
    }
}

// 1px circle outline (for checkbox rings etc.)
void GpuDrawCircleOutline(int cx, int cy, int radius, u32 color)
{
    if (radius <= 0) return;
    int x = radius, y = 0, err = 1 - x;
    while (x >= y) {
        GpuPixel(cx + x, cy + y, color); GpuPixel(cx + y, cy + x, color);
        GpuPixel(cx - y, cy + x, color); GpuPixel(cx - x, cy + y, color);
        GpuPixel(cx - x, cy - y, color); GpuPixel(cx - y, cy - x, color);
        GpuPixel(cx + y, cy - x, color); GpuPixel(cx + x, cy - y, color);
        ++y;
        if (err < 0) err += 2 * y + 1;
        else { --x; err += 2 * (y - x) + 1; }
    }
}


void GpuFillRoundRect(int x, int y, int w, int h, int radius, u32 color)
{
    if (radius <= 0) {
        GpuFillRect(x, y, w, h, color);
        return;
    }
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;
    GpuFillRect(x + radius, y, w - 2 * radius, h, color);
    GpuFillRect(x, y + radius, radius, h - 2 * radius, color);
    GpuFillRect(x + w - radius, y + radius, radius, h - 2 * radius, color);
    GpuFillCircle(x + radius, y + radius, radius, color);
    GpuFillCircle(x + w - radius - 1, y + radius, radius, color);
    GpuFillCircle(x + radius, y + h - radius - 1, radius, color);
    GpuFillCircle(x + w - radius - 1, y + h - radius - 1, radius, color);
}

void GpuGradientV(int x, int y, int w, int h, u32 top, u32 bottom)
{
    if (h <= 0) return;
    for (int i = 0; i < h; ++i) {
        u8 a = (u8)((i * 255) / (h > 1 ? h - 1 : 1));
        u32 c = GpuBlend(top, bottom, a);
        GpuFillRect(x, y + i, w, 1, c);
    }
}

// ---------------------------------------------------------------------------
// Glassmorphism primitives.
// ---------------------------------------------------------------------------

// Scratch lines for the separable blur.  Max UI surface width is 8192.
static u32 g_blurA[8192];
static u32 g_blurB[8192];

// Box-blur a single line of `n` pixels with edge replication.  Sliding-window
// accumulation keeps the cost linear in n regardless of the radius.
static void blur_line(const u32* src, u32* dst, int n, int radius)
{
    if (n <= 0) return;
    if (radius < 1) { memcpy(dst, src, (usize)n * 4); return; }
    if (radius > n - 1) radius = n - 1;
    const int win = 2 * radius + 1;
    u64 sr = 0, sg = 0, sb = 0;
    // Prime the window with indices [-radius .. radius], clamped to edges.
    for (int k = -radius; k <= radius; ++k) {
        int idx = k < 0 ? 0 : (k >= n ? n - 1 : k);
        u32 c = src[idx];
        sr += (c >> 16) & 0xFF;
        sg += (c >> 8) & 0xFF;
        sb += c & 0xFF;
    }
    for (int i = 0; i < n; ++i) {
        dst[i] = (u32)(((sr / win) << 16) | ((sg / win) << 8) | (sb / win));
        // Slide: drop the pixel leaving on the left, add the one entering right.
        int outIdx = i - radius;
        if (outIdx < 0) outIdx = 0;
        u32 oc = src[outIdx];
        sr -= (oc >> 16) & 0xFF; sg -= (oc >> 8) & 0xFF; sb -= oc & 0xFF;
        int inIdx = i + radius + 1;
        if (inIdx >= n) inIdx = n - 1;
        u32 ic = src[inIdx];
        sr += (ic >> 16) & 0xFF; sg += (ic >> 8) & 0xFF; sb += ic & 0xFF;
    }
}

void GpuBlurRect(int x, int y, int w, int h, int radius)
{
    if (w <= 0 || h <= 0 || radius < 1) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    if (x2 <= x1 || y2 <= y1) return;
    if (radius > 40) radius = 40;
    const int cw = x2 - x1, ch = y2 - y1;

    // Horizontal pass.
    for (int yy = y1; yy < y2; ++yy) {
        u32* row = g_info.back + (usize)yy * g_stride;
        for (int xx = 0; xx < cw; ++xx) g_blurA[xx] = row[x1 + xx];
        blur_line(g_blurA, g_blurB, cw, radius);
        for (int xx = 0; xx < cw; ++xx) row[x1 + xx] = g_blurB[xx];
    }
    // Vertical pass.
    for (int xx = x1; xx < x2; ++xx) {
        for (int yy = 0; yy < ch; ++yy)
            g_blurA[yy] = g_info.back[(usize)(y1 + yy) * g_stride + xx];
        blur_line(g_blurA, g_blurB, ch, radius);
        for (int yy = 0; yy < ch; ++yy)
            g_info.back[(usize)(y1 + yy) * g_stride + xx] = g_blurB[yy];
    }
}

// Rounded-rectangle coverage test, mirrored on all four corners.
static bool round_contains(int px, int py, int x, int y, int w, int h, int r)
{
    if (px < x || px >= x + w || py < y || py >= y + h) return false;
    if (r <= 0) return true;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    // The overwhelming majority of pixels are far from all four corners.
    if (px >= x + r && px < x + w - r &&
        py >= y + r && py < y + h - r)
        return true;
    int cx, cy;
    if (px < x + r) cx = x + r; else if (px >= x + w - r) cx = x + w - r - 1; else cx = px;
    if (py < y + r) cy = y + r; else if (py >= y + h - r) cy = y + h - r - 1; else cy = py;
    if (cx == px && cy == py) return true; // interior
    int dx = px - cx, dy = py - cy;
    return (dx * dx + dy * dy) <= r * r;
}

// Per-row horizontal extent of a rounded rect.  Scanning spans instead of
// testing every pixel turns the O(w*h) corner math into O(h+radius) -- the
// dominant cost of drawing glass windows on a software framebuffer.
static void round_row_span(int yy, int x, int y, int w, int h, int r,
                           int* outL, int* outR)
{
    *outL = x;
    *outR = x + w;
    if (r <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int dy = 0;
    if (yy < y + r) dy = y + r - yy;
    else if (yy >= y + h - r) dy = yy - (y + h - r - 1);
    if (dy <= 0) return;
    // Largest dx with dx*dx + dy*dy <= r*r, searched from the corner inward.
    int dx = 0;
    while (dx < r && (dx + 1) * (dx + 1) + dy * dy <= r * r) ++dx;
    *outL = x + r - dx;
    *outR = x + w - r + dx;
}

void GpuFillRoundRectAlpha(int x, int y, int w, int h, int radius, u32 color, u8 alpha)
{
    if (w <= 0 || h <= 0 || alpha == 0) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    for (int yy = y1; yy < y2; ++yy) {
        int L, R;
        round_row_span(yy, x, y, w, h, radius, &L, &R);
        if (L < x1) L = x1;
        if (R > x2) R = x2;
        u32* row = g_info.back + (usize)yy * g_stride;
        for (int xx = L; xx < R; ++xx)
            row[xx] = GpuBlend(row[xx], color, alpha);
    }
}

void GpuDrawRoundRectAlpha(int x, int y, int w, int h, int radius, u32 color, u8 alpha, int thickness)
{
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (thickness < 1) thickness = 1;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    int ir = radius > thickness ? radius - thickness : 0;
    for (int yy = y1; yy < y2; ++yy) {
        int L, R;
        round_row_span(yy, x, y, w, h, radius, &L, &R);
        int iL, iR;
        round_row_span(yy, x + thickness, y + thickness,
                       w - 2 * thickness, h - 2 * thickness, ir, &iL, &iR);
        u32* row = g_info.back + (usize)yy * g_stride;
        // Left edge segment [L, iL), right edge segment [iR, R).
        for (int xx = L; xx < iL && xx < x2; ++xx)
            if (xx >= x1) row[xx] = GpuBlend(row[xx], color, alpha);
        for (int xx = iR; xx < R && xx < x2; ++xx)
            if (xx >= x1) row[xx] = GpuBlend(row[xx], color, alpha);
        // Top/bottom horizontal segments where the inner span is empty.
        if (iL >= iR) {
            for (int xx = L; xx < R && xx < x2; ++xx)
                if (xx >= x1) row[xx] = GpuBlend(row[xx], color, alpha);
        }
    }
}

void GpuDrawRoundRect(int x, int y, int w, int h, int radius, u32 color, int thickness)
{
    GpuDrawRoundRectAlpha(x, y, w, h, radius, color, 255, thickness);
}

void GpuTopHighlight(int x, int y, int w, int radius, u32 color, u8 alpha)
{
    if (w <= 0 || alpha == 0) return;
    if (radius > w / 2) radius = w / 2;
    GpuFillRectAlpha(x + radius, y, w - 2 * radius, 1, color, alpha);
    // Fade the extreme corners so the highlight tapers with the curvature.
    if (radius > 2) {
        GpuFillRectAlpha(x + radius / 2, y + 1, radius / 2, 1, color, (u8)(alpha / 2));
        GpuFillRectAlpha(x + w - radius, y + 1, radius / 2, 1, color, (u8)(alpha / 2));
    }
}

// Scratch for liquid-glass refraction.  Largest Lume panel is 292x296; keep
// headroom for the full app strip (110x520) and a few future panels.
static u32 g_liquidScratch[524288];

// Integer sqrt: freestanding link has no libm, and squared distances here are
// small enough (< 200k) that this exact bit-scan is cheaper than a call.
static int liquid_isqrt(int v)
{
    unsigned int n = (unsigned int)v, res = 0, bit = 1u << 30;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= res + bit) { n -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return (int)res;
}

static float liquid_sd(float px, float py, int x, int y, int w, int h, int r)
{
    float hw = 0.5f * (float)w, hh = 0.5f * (float)h;
    float cx = (float)x + hw, cy = (float)y + hh;
    float ax = px - cx; if (ax < 0) ax = -ax;
    float ay = py - cy; if (ay < 0) ay = -ay;
    float qx = ax - (hw - (float)r); if (qx < 0) qx = 0;
    float qy = ay - (hh - (float)r); if (qy < 0) qy = 0;
    // 1/64 px fixed point so pixel centres land on the true boundary.
    int ix = (int)(qx * 64.0f + 0.5f);
    int iy = (int)(qy * 64.0f + 0.5f);
    int dsc = liquid_isqrt(ix * ix + iy * iy);
    return (float)dsc * (1.0f / 64.0f) - (float)r;
}

void GpuLiquidGlassRect(int x, int y, int w, int h, int radius,
                        u32 tint, u8 tintAlpha,
                        u32 rim, u8 rimAlpha,
                        u32 specular, u8 specAlpha)
{
    if (w <= 0 || h <= 0) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    if (x2 <= x1 || y2 <= y1) return;
    int cw = x2 - x1, ch = y2 - y1;
    if ((usize)cw * ch > sizeof(g_liquidScratch) / sizeof(g_liquidScratch[0])) return;
    if (radius < 1) radius = 1;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;

    // Snapshot the backdrop before touching it: refraction must sample the
    // unmodified wallpaper, not the pixels we are currently writing.
    for (int yy = 0; yy < ch; ++yy)
        for (int xx = 0; xx < cw; ++xx)
            g_liquidScratch[(usize)yy * cw + xx] =
                g_info.back[(usize)(y1 + yy) * g_stride + x1 + xx];

    auto sample = [&](int lx, int ly) -> u32 {
        // Mirror instead of clamp so the edge refraction bends interior
        // content outward instead of smearing one border column.
        if (lx < 0) lx = -lx; else if (lx >= cw) lx = 2 * cw - 2 - lx;
        if (ly < 0) ly = -ly; else if (ly >= ch) ly = 2 * ch - 2 - ly;
        if (lx < 0) lx = 0; else if (lx >= cw) lx = cw - 1;
        if (ly < 0) ly = 0; else if (ly >= ch) ly = ch - 1;
        return g_liquidScratch[(usize)ly * cw + lx];
    };

    int hw = w / 2, hh = h / 2;
    int icx = x + hw, icy = y + hh;
    for (int py = y1; py < y2; ++py) {
        for (int px = x1; px < x2; ++px) {
            float sd = liquid_sd((float)px + 0.5f, (float)py + 0.5f,
                                 x, y, w, h, radius);
            if (sd > 0.5f) continue;           // outside the rounded lens
            float cov = 0.5f - sd;             // 1px antialiased edge coverage
            if (cov > 1.0f) cov = 1.0f;
            if (cov < 0.0f) continue;
            float edge = -sd;
            if (edge < 0.0f) edge = 0.0f;
            // Real lens optics (ported from gentpan/liquidglass): a squircle
            // surface h(s)=(1-(1-s)^k)^(1/k) bends a vertical ray by
            // tan(theta-asin(sin(theta)/ior)).  The profile is precomputed in
            // lume_refraction_table.h (no libm in the freestanding kernel).
            // It is 1 at the bezel and 0 in the clear centre.
            float bezel = 0.30f * (float)(w < h ? w : h);
            if (bezel < 4.0f) bezel = 4.0f;
            float sf = edge / bezel;
            float k = 0.0f;
            if (sf < 1.0f) {
                int ti = (int)(sf * 512.0f + 0.5f);
                if (ti > 512) ti = 512;
                k = g_liquidProfile[ti];
            }

            int ax = px - icx; if (ax < 0) ax = -ax;
            int ay = py - icy; if (ay < 0) ay = -ay;
            int qx = ax - (hw - radius); if (qx < 0) qx = 0;
            int qy = ay - (hh - radius); if (qy < 0) qy = 0;
            float nx = 0, ny = 0;
            if (qx > 0 || qy > 0) {
                int len = liquid_isqrt(qx * qx + qy * qy);
                if (len < 1) len = 1;
                nx = ((float)qx / len) * (px < icx ? -1 : 1);
                ny = ((float)qy / len) * (py < icy ? -1 : 1);
            } else {
                int dl = px - x, dr = x + w - px;
                int dt = py - y, db = y + h - py;
                int m = dl; nx = -1; ny = 0;
                if (dr < m) { m = dr; nx = 1; ny = 0; }
                if (dt < m) { m = dt; nx = 0; ny = -1; }
                if (db < m) { m = db; nx = 0; ny = 1; }
            }

            // Snell displacement with a 12% channel spread: blue bends most,
            // giving the chromatic fringe of a real convex liquid lens.
            int ox = (int)(nx * 11.0f * k);
            int oy = (int)(ny * 11.0f * k);
            int oxg = (int)(nx * 11.66f * k);
            int oyg = (int)(ny * 11.66f * k);
            int oxb = (int)(nx * 12.32f * k);
            int oyb = (int)(ny * 12.32f * k);
            u32 cr = sample(px - x1 + ox,  py - y1 + oy);
            u32 cg = sample(px - x1 + oxg, py - y1 + oyg);
            u32 cb = sample(px - x1 + oxb, py - y1 + oyb);
            u32 c = GpuColor((u8)((cr >> 16) & 0xFF),
                             (u8)((cg >> 8) & 0xFF),
                             (u8)(cb & 0xFF));
            // tint is stored as GpuColor()-encoded 0xAARRGGBB in the BGR frame
            c = GpuBlend(c, (tint & 0xFFFFFF) | 0xFF000000u, tintAlpha);
            // depth darkening toward the bottom of the pane
            int shadeK = (int)((py - y) * 18 / (h > 0 ? h : 1));
            u32 r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            r = r > (u32)shadeK ? r - shadeK : 0;
            g = g > (u32)shadeK ? g - shadeK : 0;
            b = b > (u32)shadeK ? b - shadeK : 0;

            // Optical rim: the pane catches near-white light on its top edge
            // and only faintly on the sides / bottom (measured from the
            // official frame: top row ~236, sides +25, bottom +60).
            {
                // Specular rim: a crisp 2px line plus a soft 10px inner glow,
                // lit from the upper-left (lightAngle -120 in the web engine).
                float crisp = 1.0f - edge / 2.0f;
                if (crisp < 0.0f) crisp = 0.0f;
                float glow = 1.0f - edge / 10.0f;
                if (glow < 0.0f) glow = 0.0f;
                float facing = nx * -0.5f + ny * -0.866f;
                float shade = facing > 0.0f ? facing : -0.4f * facing;
                float wsum = (crisp * crisp + 0.3f * glow * glow) *
                             (0.12f + 0.88f * shade);
                if (wsum > 1.0f) wsum = 1.0f;
                int a = (int)(rimAlpha * wsum);
                if (a > 255) a = 255;
                r = r + (((rim >> 16) & 0xFF) - (int)r) * a / 255;
                g = g + (((rim >> 8) & 0xFF) - (int)g) * a / 255;
                b = b + ((rim & 0xFF) - (int)b) * a / 255;
            }
            (void)specular; (void)specAlpha;
            u32 outc = GpuColor((u8)r, (u8)g, (u8)b);
            if (cov < 1.0f) {
                u32 oc = g_liquidScratch[(usize)(py - y1) * cw + (px - x1)];
                outc = GpuBlend(oc, outc, (u8)(int)(cov * 255.0f + 0.5f));
            }
            g_info.back[(usize)py * g_stride + px] = outc;
        }
    }
}

void GpuGlassPanel(int x, int y, int w, int h, int radius,
                   u32 tint, u8 fillAlpha, int blurRadius,
                   u32 border, u8 borderAlpha, u32 highlight, u8 highlightAlpha)
{
    if (w <= 0 || h <= 0) return;
    if (blurRadius > 0) GpuBlurRect(x, y, w, h, blurRadius);
    GpuFillRoundRectAlpha(x, y, w, h, radius, tint, fillAlpha);
    if (borderAlpha > 0) GpuDrawRoundRectAlpha(x, y, w, h, radius, border, borderAlpha, 1);
    if (highlightAlpha > 0) GpuTopHighlight(x, y, w, radius, highlight, highlightAlpha);
}

void GpuDrawChar(char c, int x, int y, u32 color, int scale)
{
    if (scale < 1) scale = 1;
    if (g_lumeFont && (unsigned char)c >= 32 && (unsigned char)c <= 126) {
        u32 cp = (u32)(unsigned char)c;
        if (g_smallFont) {
            const LumeGlyph* g = LumeAsciiGlyph(cp);
            lume_blit_rows(g->rows, g->stride, g->w, g->h,
                           x, y, color, scale, scale);
        } else {
            const LumeBigGlyph* g = LumeBigAsciiGlyph(cp);
            if (g_lumeHalf && scale == 1)
                lume_blit_rows_half(g->rows, g->stride, g->w, g->h, x, y, color);
            else
                lume_blit_rows(g->rows, g->stride, g->w, g->h,
                               x, y, color, scale, scale);
        }
        return;
    }
    if ((unsigned char)c < 32 || (unsigned char)c > 126)
        c = '?';
    const u16* glyph = g_font16x32[(unsigned char)c - 32];

    if (g_smallFont) {
        // Native 8x16 glyphs rasterised at their final size: no subsampling,
        // so small panels (1024x768, 1366x768) stay crisp like a real OS.
        const u8* small = g_font8x16[(unsigned char)c - 32];
        for (int row = 0; row < 16; ++row) {
            u8 bits = small[row];
            if (!bits) continue;
            for (int col = 0; col < 8; ++col) {
                if (bits & (1 << (7 - col)))
                    GpuFillRect(x + col * scale, y + row * scale, scale, scale, color);
            }
        }
        return;
    }

    if (scale == 1) {
        for (int row = 0; row < 32; ++row) {
            u16 bits = glyph[row];
            if (!bits) continue;
            for (int col = 0; col < 16; ++col)
                if (bits & (1 << (15 - col)))
                    GpuPixel(x + col, y + row, color);
        }
        return;
    }
    for (int row = 0; row < 32; ++row) {
        u16 bits = glyph[row];
        if (!bits) continue;
        for (int col = 0; col < 16; ++col) {
            if (bits & (1 << (15 - col)))
                GpuFillRect(x + col * scale, y + row * scale, scale, scale, color);
        }
    }
}

// UTF-8 decode and the embedded CJK subset.  ASCII still uses the fast 8x16 /
// 16x32 tables; only codepoints above 0x7F consult g_cjkFont.
static u32 utf8_decode(const char* s, int* len)
{
    u8 c = (u8)s[0];
    if (c < 0x80) { *len = 1; return c; }
    if ((c & 0xE0) == 0xC0 && ((u8)s[1] & 0xC0) == 0x80) {
        *len = 2;
        return ((u32)(c & 0x1F) << 6) | ((u8)s[1] & 0x3F);
    }
    if ((c & 0xF0) == 0xE0 && ((u8)s[1] & 0xC0) == 0x80 &&
        ((u8)s[2] & 0xC0) == 0x80) {
        *len = 3;
        return ((u32)(c & 0x0F) << 12) | ((u32)((u8)s[1] & 0x3F) << 6) |
               ((u8)s[2] & 0x3F);
    }
    *len = 1;
    return '?';
}

// CJK glyphs are rasterised at their native 16x16 size from KaiTi, so Chinese
// keeps its square, full-width proportions and is never stretched.  The large
// face simply draws them at an even 2x2, which stays square.
static void draw_cjk(u32 cp, int x, int y, u32 color, int scale)
{
    if (g_lumeFont) {
        if (g_smallFont) {
            const LumeGlyph* g = LumeCjkGlyph(cp);
            if (g) {
                lume_blit_rows(g->rows, g->stride, g->w, g->h,
                               x, y, color, scale, scale);
                return;
            }
        } else {
            const LumeBigGlyph* g = LumeBigCjkGlyph(cp);
            if (g) {
                if (g_lumeHalf && scale == 1)
                    lume_blit_rows_half(g->rows, g->stride, g->w, g->h,
                                        x, y, color);
                else
                    lume_blit_rows(g->rows, g->stride, g->w, g->h,
                                   x, y, color, scale, scale);
                return;
            }
        }
    }
    int i = CjkFind(cp);
    if (i < 0) { GpuDrawChar('?', x, y, color, scale); return; }
    const u16* rows = g_cjkFont[i].rows;
    int s = g_smallFont ? scale : scale * 2;   // even scale on both axes
    if (s == 1) {
        for (int row = 0; row < 16; ++row) {
            u16 bits = rows[row];
            if (!bits) continue;
            int py = y + row;
            for (int col = 0; col < 16; ++col)
                if (bits & (1u << (15 - col)))
                    GpuPixel(x + col, py, color);
        }
        return;
    }
    for (int row = 0; row < 16; ++row) {
        u16 bits = rows[row];
        if (!bits) continue;
        for (int col = 0; col < 16; ++col)
            if (bits & (1u << (15 - col)))
                GpuFillRect(x + col * s, y + row * s, s, s, color);
    }
}

void GpuDrawText(const char* text, int x, int y, u32 color, int scale)
{
    if (!text) return;
    if (scale < 1) scale = 1;
    const int cw = (g_smallFont ? 8 : 16) * scale;
    const int ch = (g_smallFont ? 16 : 32) * scale;
    int cx = x;
    while (*text) {
        int len = 1;
        u32 cp = utf8_decode(text, &len);
        if (cp == '\n') {
            cx = x;
            y += ch;
            text += len;
            continue;
        }
        if (cp == '\r') { text += len; continue; }
        if (cp == '\t') { cx += 4 * cw; text += len; continue; }
        if (cp >= 0x80) {
            draw_cjk(cp, cx, y, color, scale);
            cx += g_lumeFont ? (g_smallFont ? 12 : 32) * scale
                             : (g_smallFont ? 16 : 32) * scale;
        } else {
            GpuDrawChar((char)cp, cx, y, color, scale);
            cx += g_lumeFont ? (g_smallFont ? 6 : 16) * scale : cw;
        }
        text += len;
    }
}



// Anisotropic big-glyph text for condensed display lines (e.g. 十月廿二).
void GpuDrawLumeAniso(const char* text, int x, int y, u32 color, int sx, int sy, int adv)
{
    if (!text || sx < 1 || sy < 1) return;
    int cx = x;
    while (*text) {
        int len = 1;
        u32 cp = utf8_decode(text, &len);
        if (cp >= 0x80) {
            const LumeBigGlyph* g = LumeBigCjkGlyph(cp);
            if (g) lume_blit_rows(g->rows, g->stride, g->w, g->h, cx, y, color, sx, sy);
            cx += adv;
        } else {
            const LumeBigGlyph* g = LumeBigAsciiGlyph(cp);
            if (g) lume_blit_rows(g->rows, g->stride, g->w, g->h, cx, y, color, sx, sy);
            cx += adv;
        }
        text += len;
    }
}

static void lume_blit_rows_scaled(const u8* rows, int stride, int w, int h,
                                   int x, int y, u32 color, int xpct, int ypct)
{
    if (!rows || xpct < 1 || ypct < 1) return;
    int dw = (w * xpct + 50) / 100;
    int dh = (h * ypct + 50) / 100;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    for (int row = 0; row < dh; ++row) {
        int sr = row * h / dh;
        for (int col = 0; col < dw; ++col) {
            int sc = col * w / dw;
            u8 packed = rows[sr * stride + (sc >> 1)];
            int nib = (sc & 1) ? (packed & 0x0F) : (packed >> 4);
            if (!nib) continue;
            GpuFillRectAlpha(x + col, y + row, 1, 1, color, (u8)(nib * 17));
        }
    }
}

void GpuDrawLumeScaled(const char* text, int x, int y, u32 color, int xpct, int ypct, int adv)
{
    if (!text) return;
    int cx = x;
    while (*text) {
        int len = 1;
        u32 cp = utf8_decode(text, &len);
        if (cp >= 0x80) {
            const LumeBigGlyph* g = LumeBigCjkGlyph(cp);
            if (g) lume_blit_rows_scaled(g->rows, g->stride, g->w, g->h, cx, y, color, xpct, ypct);
        } else {
            const LumeBigGlyph* g = LumeBigAsciiGlyph(cp);
            if (g) lume_blit_rows_scaled(g->rows, g->stride, g->w, g->h, cx, y, color, xpct, ypct);
        }
        cx += adv;
        text += len;
    }
}

void GpuDrawLumeSmallScaled(const char* text, int x, int y, u32 color,
                            int xpct, int ypct, int advA, int advC)
{
    if (!text) return;
    int cx = x;
    while (*text) {
        int len = 1;
        u32 cp = utf8_decode(text, &len);
        if (cp >= 0x80) {
            const LumeGlyph* g = LumeCjkGlyph(cp);
            if (g) lume_blit_rows_scaled(g->rows, g->stride, g->w, g->h, cx, y, color, xpct, ypct);
            cx += advC;
        } else {
            const LumeGlyph* g = LumeAsciiGlyph(cp);
            if (g) lume_blit_rows_scaled(g->rows, g->stride, g->w, g->h, cx, y, color, xpct, ypct);
            cx += advA;
        }
        text += len;
    }
}

void GpuBlitRGBA(int x, int y, int w, int h, const u32* pixels)
{
    if (!pixels || w <= 0 || h <= 0) return;
    int x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    if (x1 < g_clip_x) x1 = g_clip_x;
    if (y1 < g_clip_y) y1 = g_clip_y;
    if (x2 > g_clip_x + g_clip_w) x2 = g_clip_x + g_clip_w;
    if (y2 > g_clip_y + g_clip_h) y2 = g_clip_y + g_clip_h;
    if (x2 <= x1 || y2 <= y1) return;
    for (int yy = y1; yy < y2; ++yy) {
        u32* row = g_info.back + (usize)yy * g_stride;
        for (int xx = x1; xx < x2; ++xx) {
            u32 c = pixels[(usize)(yy - y) * w + (xx - x)];
            u8 a = (u8)(c >> 24);
            if (!a) continue;
            if (a == 255) row[xx] = c & 0xFFFFFF;
            else row[xx] = GpuBlend(row[xx], c & 0xFFFFFF, a);
        }
    }
}

void GpuDrawTextShadow(const char* text, int x, int y, u32 color, u32 shadow, int scale)
{
    GpuDrawText(text, x + scale, y + scale, shadow, scale);
    GpuDrawText(text, x, y, color, scale);
}

int GpuTextWidth(const char* text, int scale)
{
    if (!text) return 0;
    if (scale < 1) scale = 1;
    const int cw = (g_smallFont ? 8 : 16) * scale;
    int maxw = 0, w = 0;
    while (*text) {
        int len = 1;
        u32 cp = utf8_decode(text, &len);
        if (cp == '\n') {
            if (w > maxw) maxw = w;
            w = 0;
        } else if (cp != '\r') {
            if (g_lumeFont)
                w += (cp >= 0x80 ? (g_smallFont ? 12 : 32)
                                 : (g_smallFont ? 6 : 16)) * scale;
            else
                w += cp >= 0x80 ? (g_smallFont ? 16 : 32) * scale : cw;
        }
        text += len;
    }
    return w > maxw ? w : maxw;
}

int GpuTextHeight(int scale)
{
    if (scale < 1) scale = 1;
    return (g_smallFont ? 16 : 32) * scale;
}

u32 GpuWidth() { return g_info.width; }
u32 GpuHeight() { return g_info.height; }
u32 GpuPitch() { return g_info.pitch; }
u32 GpuNativeWidth() { return g_nativeW; }
u32 GpuNativeHeight() { return g_nativeH; }
u64 GpuFbPhys() { return g_info.fb_phys; }
const GpuModeInfo& GpuInfo() { return g_info; }
