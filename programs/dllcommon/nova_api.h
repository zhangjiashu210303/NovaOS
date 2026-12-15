#pragma once

// NovaApi — the kernel service table injected into UI.DLL / GL.DLL / VK.DLL.
//
// The three subsystems are compiled from their original kernel sources with
// NO_<MOD>_DLL defined.  This header supplies same-signature forwarding stubs
// for every kernel symbol they reference; each stub calls through g_api.  The
// kernel builds this table with the real function addresses at boot and passes
// it via nova_mod_init().  Result: the subsystem sources stay byte-identical
// and the DLLs have no PE imports at all — they are pure, self-contained
// NOVAOS-class modules.

#include "nova_api_types.h"


extern NovaApi* g_api;

// Each DLL defines exactly one of these before including this header so the
// stubs match only the symbols that subsystem actually references.
#if defined(NO_GL_DLL)
u32 GpuColor(u8 a, u8 b, u8 c) { return g_api->GpuColor(a, b, c); }
void serial_printf(const char* f, ...) { (void)f; }   // unused in practice
u32* WmAppSurface(int a, int* b, int* c) { return g_api->WmAppSurface(a, b, c); }
// GL.DLL defines NovaGpuAlloc itself (internal gpu arena).
#endif

#if defined(NO_VK_DLL)
void* kmalloc(usize a, usize b) { return g_api->kmalloc(a, b); }
u32* WmAppSurface(int a, int* b, int* c) { return g_api->WmAppSurface(a, b, c); }
extern "C" void* NovaGpuAlloc(u64 n) { return g_api->NovaGpuAlloc(n); }
void GlBindWindow(int a) { g_api->GlBindWindowBridge(a); }
void GlSetWholeTransform(bool a) { g_api->GlSetWholeTransformBridge(a); }
extern "C" {
void glClearColor(float a, float b, float c, float d) { g_api->glClearColorBridge(a,b,c,d); }
void glClear(unsigned a) { g_api->glClearBridge(a); }
void glViewport(int a,int b,int c,int d) { g_api->glViewportBridge(a,b,c,d); }
void glEnable(unsigned a) { g_api->glEnableBridge(a); }
void glDisable(unsigned a) { g_api->glDisableBridge(a); }
void glMatrixMode(unsigned a) { g_api->glMatrixModeBridge(a); }
void glLoadIdentity() { g_api->glLoadIdentityBridge(); }
void glLoadMatrixf(const float* a) { g_api->glLoadMatrixfBridge(a); }
void glBegin(unsigned a) { g_api->glBeginBridge(a); }
void glEnd() { g_api->glEndBridge(); }
void glVertex3f(float a,float b,float c) { g_api->glVertex3fBridge(a,b,c); }
void glColor4f(float a,float b,float c,float d) { g_api->glColor4fBridge(a,b,c,d); }
void glTexCoord2f(float a,float b) { g_api->glTexCoord2fBridge(a,b); }
void glGenTextures(int a,unsigned* b) { g_api->glGenTexturesBridge(a,b); }
void glBindTexture(unsigned a,unsigned b) { g_api->glBindTextureBridge(a,b); }
void glTexImage2D(unsigned a,int b,int c,int d,int e,int f,unsigned g,unsigned h,const void* i)
{ g_api->glTexImage2DBridge(a,b,c,d,e,f,g,h,i); }
void glFlush() { g_api->glFlushBridge(); }
}
#endif

#if defined(NO_UI_DLL)
u32 GpuColor(u8 a, u8 b, u8 c) { return g_api->GpuColor(a, b, c); }
void GpuDrawText(const char* a,int b,int c,u32 d,int e) { g_api->GpuDrawText(a,b,c,d,e); }
int GpuTextWidth(const char* a,int b) { return g_api->GpuTextWidth(a,b); }
int GpuTextHeight(int a) { return g_api->GpuTextHeight(a); }
void GpuFillRect(int a,int b,int c,int d,u32 e) { g_api->GpuFillRect(a,b,c,d,e); }
void GpuFillRectAlpha(int a,int b,int c,int d,u32 e,u8 f) { g_api->GpuFillRectAlpha(a,b,c,d,e,f); }
void GpuFillRoundRect(int a,int b,int c,int d,int e,u32 f) { g_api->GpuFillRoundRect(a,b,c,d,e,f); }
void GpuFillRoundRectAlpha(int a,int b,int c,int d,int e,u32 f,u8 g) { g_api->GpuFillRoundRectAlpha(a,b,c,d,e,f,g); }
void GpuDrawRoundRectAlpha(int a,int b,int c,int d,int e,u32 f,u8 g,int h) { g_api->GpuDrawRoundRectAlpha(a,b,c,d,e,f,g,h); }
void GpuFillCircle(int a,int b,int c,u32 d) { g_api->GpuFillCircle(a,b,c,d); }
void GpuTopHighlight(int a,int b,int c,int d,u32 e,u8 f) { g_api->GpuTopHighlight(a,b,c,d,e,f); }
void GpuGlassPanel(int a,int b,int c,int d,int e,u32 f,u8 g,int h,u32 i,u8 j,u32 k,u8 l)
{ g_api->GpuGlassPanel(a,b,c,d,e,f,g,h,i,j,k,l); }
void IconDraw(int a,int b,int c,int d) { g_api->IconDraw(a,b,c,d); }
#endif
