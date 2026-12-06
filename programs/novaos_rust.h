#pragma once

// ---------------------------------------------------------------------------
// novaos_rust.h - NovaOS native ABI for Rust (and any C-ABI language).
//
// The kernel resolves these symbols by name when it loads a PE32+ program, so
// a freestanding Rust staticlib can call them directly.  This header mirrors
// programs/novaos_api.h but uses plain C signatures so it can be `include!`d
// from Rust with `core::ffi` types, or used from C/C++.
//
// Rust usage (see programs/rustwei):
//
//     #[link(name = "novaos")]      // optional; the final MSVC link adds it
//     extern "C" {
//         fn nova_print(s: *const u8);
//         fn nova_exit(code: i32) -> !;
//     }
//
// Build:  cargo build --release          (staticlib, x86_64-pc-windows-msvc)
// Link :  link /ENTRY:nova_start /NODEFAULTLIB rustwei.lib novaos.lib
// ---------------------------------------------------------------------------

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*nova_void_fn)(void);

// Write a NUL-terminated UTF-8/ASCII string to the shell console.
void nova_print(const char* s);

// Print a signed 64-bit integer in decimal.
void nova_print_int(int64_t v);

// Milliseconds-ish scheduler ticks since boot.
uint32_t nova_ticks(void);

// Allocate `size` bytes from the kernel heap (16-byte aligned).  Returns 0 on
// failure.  Memory is not reclaimed when the program exits yet.
void* nova_alloc(uint64_t size);

// Current framebuffer size in pixels.
uint32_t nova_width(void);
uint32_t nova_height(void);

// Play a short tone on the PC speaker at `hz`.
void nova_beep(uint32_t hz);

// Terminate the program and return `code` to the shell.  Does not return.
void nova_exit(int32_t code);


// Native window/drawing API (application SDK).
unsigned nova_color(unsigned char r, unsigned char g, unsigned char b);
int  nova_window_create(const char* title, int x, int y, int w, int h);
void nova_window_close(int id);
void nova_window_present(int id);
unsigned nova_window_width(int id);
unsigned nova_window_height(int id);
void nova_window_fill(int id, int x, int y, int w, int h, unsigned color);
void nova_window_rect(int id, int x, int y, int w, int h, unsigned color, int thickness);
void nova_window_roundrect(int id, int x, int y, int w, int h, int radius, unsigned color);
void nova_window_line(int id, int x0, int y0, int x1, int y1, unsigned color);
void nova_window_text(int id, const char* text, int x, int y, unsigned color, int scale);

#ifdef __cplusplus
}
#endif
