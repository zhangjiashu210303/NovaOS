#pragma once

// Minimal Direct2D-compatible drawing surface.  This is a C ABI subset of
// D2D1 concepts (factory / render target / brushes) mapped onto NovaOS's GPU
// primitives.  It is intentionally not binary-compatible with d2d1.dll -- it
// gives Windows-style programs a familiar shape without a COM runtime.
struct D2D1ColorF { float r, g, b, a; };
struct D2D1RectF { float x, y, w, h; };

void* D2D1CreateFactory();
void* D2D1CreateRenderTarget(unsigned width, unsigned height);
void  D2D1DestroyRenderTarget(void* target);
void  D2D1BeginDraw(void* target);
void  D2D1EndDraw(void* target);
void  D2D1Clear(void* target, D2D1ColorF color);
void  D2D1FillRect(void* target, D2D1RectF rect, D2D1ColorF color);
void  D2D1DrawRect(void* target, D2D1RectF rect, D2D1ColorF color, float stroke);
void  D2D1FillRoundedRect(void* target, D2D1RectF rect, float radius, D2D1ColorF color);
void  D2D1DrawLine(void* target, float x0, float y0, float x1, float y1,
                   D2D1ColorF color, float stroke);
void  D2D1DrawText(void* target, const char* text, float x, float y,
                   D2D1ColorF color, int scale);
void  D2D1DrawIcon(void* target, int icon, float x, float y, float size);
// Copy a completed render target into a native SDK window surface.
int   D2D1Present(void* target, int windowId);
