// NovaOS OpenGL 1.x subset.
//
// A software implementation of the fixed-function pipeline that PE programs
// link against by name (glBegin/glVertex3f/glEnd/...).  It renders into a
// dedicated colour+depth buffer sized to the bound window and blits the result
// into that window's surface on glFlush().
//
// Deliberately scoped to what a 3D UI needs: matrix stacks, immediate-mode
// triangles/quads, per-vertex colour and normals, one directional light, depth
// test, back-face culling and perspective-correct interpolation.  No textures,
// no shaders, no display lists.
#pragma once

#include "types.h"

// Per-window GL surface: call before drawing so the size and target are known.
void GlBindWindow(int winId);

// Blit the rendered frame into the bound window surface.
void GlFlush();

// True once a window is bound and buffers exist.
bool GlReady();

// When on, glLoadMatrixf supplies a complete MVP and the projection stack is
// bypassed (used by the Vulkan layer, which hands over a finished MVP).
void GlSetWholeTransform(bool on);

// Tile-level dirty tracking: call GlDirtyBegin() then GlDirtyRect() for each
// changed screen region; the rasterizer, glClear and GlFlush then touch only
// those tiles and reuse the rest of the persistent framebuffer.
void GlDirtyBegin();
void GlDirtyAll();
void GlDirtyRect(int x, int y, int w, int h);

// Fixed-function entry points (implemented in gl.cpp).
extern "C" {
void glClearColor(float r, float g, float b, float a);
void glClear(unsigned mask);
void glViewport(int x, int y, int w, int h);
void glMatrixMode(unsigned mode);
void glLoadIdentity();
void glLoadMatrixf(const float* m);
void glPushMatrix();
void glPopMatrix();
void glTranslatef(float x, float y, float z);
void glRotatef(float angle, float x, float y, float z);
void glEnable(unsigned cap);
void glDisable(unsigned cap);
void glLightfv(unsigned light, unsigned pname, const float* params);
void glColor3f(float r, float g, float b);
void glColor4f(float r, float g, float b, float a);
void glNormal3f(float x, float y, float z);
void glBegin(unsigned mode);
void glEnd();
void glVertex3f(float x, float y, float z);
void glFlush();
void glGenTextures(int n, unsigned* ids);
void glDeleteTextures(int n, const unsigned* ids);
void glBindTexture(unsigned target, unsigned id);
void glTexParameteri(unsigned target, unsigned pname, int param);
void glTexImage2D(unsigned target, int level, int ifmt, int w, int h, int border, unsigned fmt, unsigned type, const void* px);
void glTexCoord2f(float u, float v);
}
