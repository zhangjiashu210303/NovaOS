#pragma once

// NovaApi ABI shared between kernel and subsystem DLLs. Layout must match.

#include "types.h"
#include "gpu.h"
#include "wm.h"
#include "serial.h"
#include "heap.h"
#include "icons.h"

struct NovaApi {
    // gpu.h
    u32  (*GpuColor)(u8, u8, u8);
    void (*GpuDrawLine)(int, int, int, int, u32);
    void (*GpuFillRect)(int, int, int, int, u32);
    void (*GpuFillRectAlpha)(int, int, int, int, u32, u8);
    void (*GpuFillRoundRect)(int, int, int, int, int, u32);
    void (*GpuFillRoundRectAlpha)(int, int, int, int, int, u32, u8);
    void (*GpuDrawRoundRectAlpha)(int, int, int, int, int, u32, u8, int);
    void (*GpuFillCircle)(int, int, int, u32);
    void (*GpuTopHighlight)(int, int, int, int, u32, u8);
    void (*GpuGlassPanel)(int, int, int, int, int, u32, u8, int,
                          u32, u8, u32, u8);
    void (*GpuDrawText)(const char*, int, int, u32, int);
    int  (*GpuTextWidth)(const char*, int);
    int  (*GpuTextHeight)(int);
    // wm.h
    u32* (*WmAppSurface)(int, int*, int*);
    // serial.h
    void (*serial_printf)(const char*, ...);
    // heap.h
    void* (*kmalloc)(usize, usize);
    // icons.h
    void (*IconDraw)(int, int, int, int);
    // GL bridge (used by VK.DLL): exported by GL.DLL, forwarded by kernel.
    void (*GlBindWindowBridge)(int);
    void (*GlSetWholeTransformBridge)(bool);
    void (*glClearColorBridge)(float, float, float, float);
    void (*glClearBridge)(unsigned);
    void (*glViewportBridge)(int, int, int, int);
    void (*glEnableBridge)(unsigned);
    void (*glDisableBridge)(unsigned);
    void (*glMatrixModeBridge)(unsigned);
    void (*glLoadIdentityBridge)();
    void (*glLoadMatrixfBridge)(const float*);
    void (*glBeginBridge)(unsigned);
    void (*glEndBridge)();
    void (*glVertex3fBridge)(float, float, float);
    void (*glColor4fBridge)(float, float, float, float);
    void (*glTexCoord2fBridge)(float, float);
    void (*glGenTexturesBridge)(int, unsigned*);
    void (*glBindTextureBridge)(unsigned, unsigned);
    void (*glTexImage2DBridge)(unsigned, int, int, int, int, int,
                               unsigned, unsigned, const void*);
    void (*glFlushBridge)();
    // gpu memory (used by VK.DLL, defined in GL.DLL)
    void* (*NovaGpuAlloc)(u64);
};
