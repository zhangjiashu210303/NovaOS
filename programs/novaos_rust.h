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

// ---- Real process / system telemetry (for the built-in task manager) -------
// One live kernel task.  Layout must match kernel/pe.cpp::NovaProcInfo.
typedef struct {
    uint64_t id;
    uint64_t slices;
    char     name[32];
    uint32_t alive;
    uint32_t reserved;
} nova_proc_info_t;
// Aggregate system counters.  Matches kernel/pe.cpp::NovaSysInfo.
typedef struct {
    uint32_t ticks;
    uint32_t proc_count;
    uint32_t mem_total_mb;
    uint32_t heap_used_kb;
    uint32_t heap_cap_kb;
    uint32_t reserved[3];
} nova_sys_info_t;
unsigned nova_proc_count(void);
int      nova_proc_info(unsigned index, nova_proc_info_t* out);
void     nova_sys_info(nova_sys_info_t* out);

// Allocate `size` bytes from the kernel heap (16-byte aligned).  Returns 0 on
// failure.  Memory is not reclaimed when the program exits yet.
void* nova_alloc(uint64_t size);

// Current framebuffer size in pixels.
uint32_t nova_width(void);
uint32_t nova_height(void);

// Play a short tone on the PC speaker at `hz`.
void nova_beep(uint32_t hz);

// Built-in PCM playback (interleaved stereo signed 16-bit).  The kernel
// resamples to the AC'97 rate and blocks until playback finishes.
uint32_t nova_audio_ready(void);
uint32_t nova_audio_rate(void);
int32_t  nova_audio_play(const int16_t* frames, uint32_t count, uint32_t sampleRate);
void     nova_audio_stop(void);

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
void nova_window_blit(int id, const unsigned* pixels, int x, int y, int w, int h);

// Interactive applications: register callbacks and keep the window alive after
// nova_start returns.  draw(id) repaints the window surface; key(id,key) and
// mouse(id,x,y,buttons) receive input.  Buttons bit0=left, bit1=right.
typedef void (*nova_draw_fn)(int id);
typedef void (*nova_key_fn)(int id, int key);
typedef void (*nova_mouse_fn)(int id, int x, int y, int buttons);
int  nova_app_callbacks(int id, nova_draw_fn draw, nova_key_fn key, nova_mouse_fn mouse);
int  nova_app_find(const char* title);   // focus an existing window; -1 if none

// Writable RAM file system (session-persistent for this boot).
int  nova_fs_create(const char* name);
int  nova_fs_mkdir(const char* name);
int  nova_fs_delete(const char* name);
int  nova_fs_rename(const char* from, const char* to);
int  nova_fs_write(const char* name, const void* data, unsigned n, int append);
unsigned nova_fs_read(const char* name, void* out, unsigned cap);
unsigned nova_fs_size(const char* name);
int  nova_fs_exists(const char* name);
unsigned nova_fs_count(void);
int  nova_fs_name(unsigned index, char* out, unsigned cap);
void nova_get_arg(char* out, unsigned cap);

#ifdef __cplusplus
}
#endif
