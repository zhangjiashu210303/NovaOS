// D2D1-lite imports for PE programs.  Parameters use pointers for the small
// float structs so the ABI matches the Windows x64 calling convention.
#include "d2d1.h"

static void* w_D2D1CreateFactory() { return D2D1CreateFactory(); }
static void* w_D2D1CreateRenderTarget(unsigned w, unsigned h)
{
    return D2D1CreateRenderTarget(w, h);
}
static void w_D2D1DestroyRenderTarget(void* t) { D2D1DestroyRenderTarget(t); }
static void w_D2D1BeginDraw(void* t) { D2D1BeginDraw(t); }
static void w_D2D1EndDraw(void* t) { D2D1EndDraw(t); }
static void w_D2D1Clear(void* t, const D2D1ColorF* c)
{
    if (c) D2D1Clear(t, *c);
}
static void w_D2D1FillRect(void* t, const D2D1RectF* r, const D2D1ColorF* c)
{
    if (r && c) D2D1FillRect(t, *r, *c);
}
static void w_D2D1DrawRect(void* t, const D2D1RectF* r, const D2D1ColorF* c, float stroke)
{
    if (r && c) D2D1DrawRect(t, *r, *c, stroke);
}
static void w_D2D1FillRoundedRect(void* t, const D2D1RectF* r, float radius,
                                  const D2D1ColorF* c)
{
    if (r && c) D2D1FillRoundedRect(t, *r, radius, *c);
}
static void w_D2D1DrawLine(void* t, float x0, float y0, float x1, float y1,
                           const D2D1ColorF* c, float stroke)
{
    if (c) D2D1DrawLine(t, x0, y0, x1, y1, *c, stroke);
}
static void w_D2D1DrawText(void* t, const char* text, float x, float y,
                           const D2D1ColorF* c, int scale)
{
    if (c) D2D1DrawText(t, text, x, y, *c, scale);
}
static void w_D2D1DrawIcon(void* t, int icon, float x, float y, float size)
{
    D2D1DrawIcon(t, icon, x, y, size);
}
static int w_D2D1Present(void* t, int windowId) { return D2D1Present(t, windowId); }
