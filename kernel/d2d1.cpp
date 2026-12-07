#include "d2d1.h"
#include "gpu.h"
#include "heap.h"
#include "icons.h"
#include "wm.h"

// A render target is just a u32 RGB offscreen surface.  GpuPushTarget makes
// every subsequent Gpu* call land in it, so the whole D2D1 layer stays tiny.
struct D2D1Target {
    u32* pixels;
    int  w, h;
};

// The kernel uses a bump allocator, so destruction is a no-op for now.
static void d2d1_free(void* p) { (void)p; }

void* D2D1CreateFactory() { return (void*)0x44443244u; }

void* D2D1CreateRenderTarget(unsigned width, unsigned height)
{
    if (!width || !height || width > 4096 || height > 4096)
        return nullptr;
    D2D1Target* t = (D2D1Target*)kmalloc(sizeof(D2D1Target), 16);
    if (!t) return nullptr;
    u32* px = (u32*)kmalloc((usize)width * height * 4, 16);
    if (!px) { d2d1_free(t); return nullptr; }
    memset32(px, 0, (usize)width * height);
    t->pixels = px;
    t->w = (int)width;
    t->h = (int)height;
    return t;
}

void D2D1DestroyRenderTarget(void* target)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return;
    if (t->pixels) d2d1_free(t->pixels);
    d2d1_free(t);
}

static u32 to_color(D2D1ColorF c)
{
    int r = (int)(c.r * 255.0f), g = (int)(c.g * 255.0f), b = (int)(c.b * 255.0f);
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    u32 col = GpuColor((u8)r, (u8)g, (u8)b);
    if (c.a < 0.999f) {
        int a = (int)(c.a * 255.0f);
        if (a < 0) a = 0;
        col = (u32)a << 24 | col;
    }
    return col;
}

void D2D1BeginDraw(void* target)
{
    D2D1Target* t = (D2D1Target*)target;
    if (t) GpuPushTarget(t->pixels, t->w, t->h);
}

void D2D1EndDraw(void* target)
{
    (void)target;
    GpuPopTarget();
}

void D2D1Clear(void* target, D2D1ColorF color)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return;
    D2D1BeginDraw(t);
    GpuFillRect(0, 0, t->w, t->h, to_color(color));
    D2D1EndDraw(t);
}

void D2D1FillRect(void* target, D2D1RectF rect, D2D1ColorF color)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return;
    D2D1BeginDraw(t);
    GpuFillRect((int)rect.x, (int)rect.y, (int)rect.w, (int)rect.h, to_color(color));
    D2D1EndDraw(t);
}

void D2D1DrawRect(void* target, D2D1RectF rect, D2D1ColorF color, float stroke)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return;
    D2D1BeginDraw(t);
    GpuDrawRect((int)rect.x, (int)rect.y, (int)rect.w, (int)rect.h, to_color(color),
                stroke > 1.0f ? (int)stroke : 1);
    D2D1EndDraw(t);
}

void D2D1FillRoundedRect(void* target, D2D1RectF rect, float radius, D2D1ColorF color)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return;
    D2D1BeginDraw(t);
    GpuFillRoundRect((int)rect.x, (int)rect.y, (int)rect.w, (int)rect.h,
                     radius > 1.0f ? (int)radius : 4, to_color(color));
    D2D1EndDraw(t);
}

void D2D1DrawLine(void* target, float x0, float y0, float x1, float y1,
                  D2D1ColorF color, float stroke)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return;
    D2D1BeginDraw(t);
    GpuDrawLineWidth((int)x0, (int)y0, (int)x1, (int)y1, to_color(color),
                     stroke > 1.0f ? (int)stroke : 1);
    D2D1EndDraw(t);
}

void D2D1DrawText(void* target, const char* text, float x, float y,
                  D2D1ColorF color, int scale)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t || !text) return;
    D2D1BeginDraw(t);
    GpuDrawText(text, (int)x, (int)y, to_color(color), scale > 0 ? scale : 1);
    D2D1EndDraw(t);
}

void D2D1DrawIcon(void* target, int icon, float x, float y, float size)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return;
    D2D1BeginDraw(t);
    IconDraw(icon, (int)x, (int)y, size > 8 ? (int)size : 16);
    D2D1EndDraw(t);
}

int D2D1Present(void* target, int windowId)
{
    D2D1Target* t = (D2D1Target*)target;
    if (!t) return -1;
    int w = 0, h = 0;
    u32* surface = WmAppSurface(windowId, &w, &h);
    if (!surface) return -1;
    int cw = w < t->w ? w : t->w, ch = h < t->h ? h : t->h;
    for (int y = 0; y < ch; ++y)
        memcpy(surface + (usize)y * (usize)w, t->pixels + (usize)y * (usize)t->w,
               (usize)cw * 4);
    WmAppDirty(windowId);
    return 0;
}
