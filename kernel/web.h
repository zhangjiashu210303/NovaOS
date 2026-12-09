#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// NovaOS web engine -- LEGACY C++ PROTOTYPE, kept as the visual reference
// ---------------------------------------------------------------------------
// The shipped engine is the Rust one: programs/rust-browser -> BROWSER.NVP,
// launched with `run browser.nvp`.  This in-kernel copy is what that engine was
// ported from and is still handy for A/B screenshots; it is not the deliverable.
//
// A small but real rendering engine: HTML tokeniser, tree builder, CSS cascade,
// block/inline layout, display list and a framebuffer painter.  It is not
// WebKit/Blink — Chrome cannot be ported to a kernel with no POSIX layer — but
// it does the same four jobs in the same order on top of NovaOS primitives.
//
// Supported markup: h1-h4, p, div/section/article/header/footer/nav/main, ul,
// ol, li, a, span/b/strong/i/em, code, pre, hr, br, table/tr/td/th, style,
// title.  Supported CSS: color, background(-color), font-size, font-weight,
// text-align, margin, padding, with tag / .class / #id / * selectors.

void WebInit();

// Load a document.  Accepts:
//   ""                      -> built-in start page
//   "http://host/path"      -> real HTTP GET through the kernel TCP client
//   anything else           -> file path through the boot filesystem
bool WebLoad(const char* url);

// Lay out for the given content width (no-op when the width is unchanged).
void WebEnsureLayout(int width);

int  WebContentHeight();
void WebPaint(int x, int y, int w, int h, int scroll);

const char* WebTitle();
const char* WebUrl();
bool        WebExternal();      // true when the document came from disk/HTTP
int         WebNodeCount();
int         WebRuleCount();
