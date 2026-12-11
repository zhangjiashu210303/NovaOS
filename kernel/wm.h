#pragma once

#include "types.h"

// Window kinds double as taskbar identities.
enum WmKind {
    WM_TERMINAL = 0,
    WM_3D       = 1,
    WM_SYSTEM   = 2,
    WM_BROWSER  = 3,
    WM_WIFI     = 4,
    WM_APP      = 5,
    WM_FILES    = 6,
    WM_SETTINGS = 7,
    WM_ARGUS    = 8,
    WM_KIND_COUNT = 9,
};

static const int WM_MAX_WINDOWS = 16;

struct WmWindow {
    bool  used;
    bool  minimized;
    bool  maximized;
    int   kind;
    int   z;                         // higher = closer to the viewer
    int   x, y, w, h;                // current rectangle
    int   rx, ry, rw, rh;            // rectangle before maximize
    char  title[64];
};

// Layout constants shared with the shell taskbar painting code.
int  WmTaskbarHeight();
int  WmTitleHeight();

void WmInit(int screenW, int screenH);
int  WmCreate(int kind, const char* title, int x, int y, int w, int h);
void WmOpen(int kind);                       // un-minimise / create default
void WmClose(int kind);                      // hide a built-in window
void WmFocus(int index);
int  WmFront();                              // topmost visible window, -1 if none
int  WmIndexByKind(int kind);
WmWindow* WmAt(int index);
int  WmCount();

// Returns true when the mouse event changed window state and a full repaint
// (or a new cursor underlay) is required.
bool WmMouse(int mx, int my, u8 buttons, u8 prevButtons);

// Paint every visible window, back to front.  `paint` draws the content area
// of built-in windows; app windows are blitted from their own surface.
typedef void (*WmPaintFn)(int kind, int x, int y, int w, int h, int mx, int my);
void WmDrawAll(int mx, int my, WmPaintFn paint);

// Called when a click lands inside a window's client area (after focus).
typedef void (*WmContentClickFn)(int kind, int mx, int my);
void WmSetContentClick(WmContentClickFn fn);

// Draw the wallpaper scaled from the embedded RGB565 reference image.
void WmDrawWallpaper(int w, int h);

// Native SDK surface support (used by the nova_window_* API).
int  WmAppCreate(const char* title, int x, int y, int w, int h);
u32* WmAppSurface(int index, int* w, int* h);
void WmAppDirty(int index);
// True when an app has unpublished pixels; clears the flags.  The shell uses
// it so an idle app window does not force a full repaint on every loop pass.
bool WmAppsConsumeDirty();
void WmAppClose(int index);

// --- Interactive application callbacks -----------------------------------
// Once a Rust app creates a window it registers callbacks and returns; the
// PE image stays resident so these function pointers remain valid.  The shell
// dispatches draw/key/mouse events into the app on subsequent frames.
typedef void (*AppDrawFn)(int id);
typedef void (*AppKeyFn)(int id, int key);
typedef void (*AppMouseFn)(int id, int x, int y, int buttons);
// buttons bit0 = left, bit1 = right; x/y are window-client relative.
bool WmAppSetCallbacks(int index, AppDrawFn draw, AppKeyFn key, AppMouseFn mouse);
int  WmAppFindByTitle(const char* title);  // find a live app window by title
void WmAppCallDraw(int index);
void WmAppCallKey(int index, int key);
void WmAppCallMouse(int index, int x, int y, int buttons);
// Convert screen coordinates to a window's client-relative coordinates.
bool WmAppScreenToClient(int index, int sx, int sy, int* cx, int* cy);

// --- Visual polish -------------------------------------------------------
// Snapping state used during a drag: 0 none, 1 left, 2 right, 3 maximise.
int  WmSnapTarget();
// Draw a translucent snap-preview overlay after the windows are painted.
void WmDrawSnapPreview();
// Title-bar application glyph for a built-in window kind.
void WmTitleGlyph(int kind, int x, int y, int size, u32 color);
// True when a built-in kind has never been created yet.
bool WmNeverOpened(int kind);
// Minimise every visible window (Show Desktop).
void WmShowDesktop();
// Client rectangle for a kind, in screen coordinates (for content hit tests).
bool WmClientRect(int kind, int* x, int* y, int* w, int* h);
