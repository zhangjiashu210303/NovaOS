#![allow(dead_code)]
#![allow(non_snake_case)]
//! NovaOS application SDK — safe wrappers around the native window/drawing ABI.
//!
//! Programs draw into their own kernel-owned window surface; the shell
//! composites that surface every frame, so drawing once is enough.

use core::ffi::c_char;

extern "C" {
    fn nova_color(r: u8, g: u8, b: u8) -> u32;
    fn nova_window_create(title: *const c_char, x: i32, y: i32, w: i32, h: i32) -> i32;
    fn nova_window_close(id: i32);
    fn nova_window_present(id: i32);
    fn nova_window_width(id: i32) -> u32;
    fn nova_window_height(id: i32) -> u32;
    fn nova_window_fill(id: i32, x: i32, y: i32, w: i32, h: i32, color: u32);
    fn nova_window_rect(id: i32, x: i32, y: i32, w: i32, h: i32,
                        color: u32, thickness: i32);
    fn nova_window_roundrect(id: i32, x: i32, y: i32, w: i32, h: i32,
                             radius: i32, color: u32);
    fn nova_window_line(id: i32, x0: i32, y0: i32, x1: i32, y1: i32, color: u32);
    fn nova_window_text(id: i32, text: *const c_char, x: i32, y: i32,
                        color: u32, scale: i32);
    fn nova_app_callbacks(id: i32, draw: Option<extern "C" fn(i32)>,
                          key: Option<extern "C" fn(i32, i32)>,
                          mouse: Option<extern "C" fn(i32, i32, i32, i32)>) -> bool;
    fn nova_app_find(title: *const c_char) -> i32;
    fn nova_window_blit(id: i32, pixels: *const u32, x: i32, y: i32, w: i32, h: i32);
}

// --- Built-in PCM playback -------------------------------------------------
extern "C" {
    fn nova_audio_ready() -> u32;
    fn nova_audio_rate() -> u32;
    fn nova_audio_play(frames: *const i16, count: u32, sample_rate: u32) -> i32;
    fn nova_audio_stop();
}

/// True when an AC'97 output device is available.
pub fn audio_ready() -> bool {
    unsafe { nova_audio_ready() != 0 }
}

/// Native DAC rate in Hz (44100).
pub fn audio_rate() -> u32 {
    unsafe { nova_audio_rate() }
}

/// Play interleaved stereo s16 frames; returns true on success.
pub fn audio_play(frames: &[i16], sample_rate: u32) -> bool {
    unsafe { nova_audio_play(frames.as_ptr(), (frames.len() / 2) as u32, sample_rate) == 0 }
}

pub fn audio_stop() {
    unsafe { nova_audio_stop() }
}

pub type DrawFn = extern "C" fn(i32);
pub type KeyFn = extern "C" fn(i32, i32);
pub type MouseFn = extern "C" fn(i32, i32, i32, i32);

/// Register event callbacks so the window stays interactive after start returns.
pub fn set_callbacks(id: i32, draw: DrawFn, key: KeyFn, mouse: MouseFn) -> bool {
    unsafe { nova_app_callbacks(id, Some(draw), Some(key), Some(mouse)) }
}

/// Focus an existing app window by title. Returns its id or -1 if not open.
pub fn find_window(title: &str) -> i32 {
    let mut buf = [0u8; 64];
    let n = title.len().min(buf.len() - 1);
    buf[..n].copy_from_slice(&title.as_bytes()[..n]);
    unsafe { nova_app_find(buf.as_ptr() as *const c_char) }
}

// --- Writable RAM file system --------------------------------------------
extern "C" {
    fn nova_fs_create(name: *const c_char) -> bool;
    fn nova_fs_mkdir(name: *const c_char) -> bool;
    fn nova_fs_delete(name: *const c_char) -> bool;
    fn nova_fs_rename(from: *const c_char, to: *const c_char) -> bool;
    fn nova_fs_write(name: *const c_char, data: *const u8, n: u32, append: bool) -> bool;
    fn nova_fs_read(name: *const c_char, out: *mut u8, cap: u32) -> u32;
    fn nova_fs_size(name: *const c_char) -> u32;
    fn nova_fs_exists(name: *const c_char) -> bool;
}

fn cname(name: &str, buf: &mut [u8; 64]) {
    let n = name.len().min(buf.len() - 1);
    buf[..n].copy_from_slice(&name.as_bytes()[..n]);
    buf[n] = 0;
}

pub fn fs_create(name: &str) -> bool {
    let mut b = [0u8; 64]; cname(name, &mut b);
    unsafe { nova_fs_create(b.as_ptr() as *const c_char) }
}
pub fn fs_mkdir(name: &str) -> bool {
    let mut b = [0u8; 64]; cname(name, &mut b);
    unsafe { nova_fs_mkdir(b.as_ptr() as *const c_char) }
}
pub fn fs_delete(name: &str) -> bool {
    let mut b = [0u8; 64]; cname(name, &mut b);
    unsafe { nova_fs_delete(b.as_ptr() as *const c_char) }
}
pub fn fs_rename(from: &str, to: &str) -> bool {
    let mut a = [0u8; 64]; let mut b = [0u8; 64];
    cname(from, &mut a); cname(to, &mut b);
    unsafe { nova_fs_rename(a.as_ptr() as *const c_char, b.as_ptr() as *const c_char) }
}
pub fn fs_write(name: &str, data: &[u8], append: bool) -> bool {
    let mut b = [0u8; 64]; cname(name, &mut b);
    unsafe { nova_fs_write(b.as_ptr() as *const c_char, data.as_ptr(), data.len() as u32, append) }
}
pub fn fs_read(name: &str, out: &mut [u8]) -> u32 {
    let mut b = [0u8; 64]; cname(name, &mut b);
    unsafe { nova_fs_read(b.as_ptr() as *const c_char, out.as_mut_ptr(), out.len() as u32) }
}
pub fn fs_size(name: &str) -> u32 {
    let mut b = [0u8; 64]; cname(name, &mut b);
    unsafe { nova_fs_size(b.as_ptr() as *const c_char) }
}
pub fn fs_exists(name: &str) -> bool {
    let mut b = [0u8; 64]; cname(name, &mut b);
    unsafe { nova_fs_exists(b.as_ptr() as *const c_char) }
}
extern "C" {
    fn nova_fs_count() -> u32;
    fn nova_fs_name(index: u32, out: *mut c_char, cap: u32) -> bool;
    fn nova_get_arg(out: *mut c_char, cap: u32);
}
pub fn fs_count() -> u32 { unsafe { nova_fs_count() } }
pub fn fs_name(index: u32) -> Option<[u8; 64]> {
    let mut b = [0u8; 64];
    if unsafe { nova_fs_name(index, b.as_mut_ptr() as *mut c_char, 64) } { Some(b) } else { None }
}
pub fn launch_arg() -> [u8; 64] {
    let mut b = [0u8; 64];
    unsafe { nova_get_arg(b.as_mut_ptr() as *mut c_char, 64) };
    b
}

// --- RustPython bridge ----------------------------------------------------
extern "C" {
    fn nova_python_run(script: *const c_char);
    fn nova_python_output(out: *mut c_char, cap: u32) -> u32;
}

/// Execute a Python source string in PYTHON.EXE; output is captured by the
/// kernel and can be read back with `python_output()`.
pub fn python_run(script: &str) {
    let mut buf = [0u8; 8192];
    let n = script.len().min(buf.len() - 1);
    buf[..n].copy_from_slice(&script.as_bytes()[..n]);
    buf[n] = 0;
    unsafe { nova_python_run(buf.as_ptr() as *const c_char) }
}

/// Copy the last interpreter output into `out`; returns the full byte length.
pub fn python_output(out: &mut [u8]) -> u32 {
    let cap = out.len().min(u32::MAX as usize) as u32;
    unsafe { nova_python_output(out.as_mut_ptr() as *mut c_char, cap) }
}

/// A framebuffer colour.  The kernel converts to the GPU's channel order.
#[inline]
pub fn color(r: u8, g: u8, b: u8) -> u32 {
    unsafe { nova_color(r, g, b) }
}

/// A drawable window owned by this program.
pub struct Window {
    id: i32,
}

impl Window {
    /// Create a new window at the given position and size.
    pub fn new(title: &str, x: i32, y: i32, w: i32, h: i32) -> Option<Self> {
        let mut buf = [0u8; 64];
        let n = title.len().min(buf.len() - 1);
        buf[..n].copy_from_slice(&title.as_bytes()[..n]);
        let id = unsafe { nova_window_create(buf.as_ptr() as *const c_char, x, y, w, h) };
        if id < 0 { None } else { Some(Self { id }) }
    }

    #[inline]
    pub fn id(&self) -> i32 { self.id }

    /// Wrap an existing window id (used inside callbacks).
    #[inline]
    pub unsafe fn from_id(id: i32) -> Self { Self { id } }

    #[inline]
    pub fn width(&self) -> u32 { unsafe { nova_window_width(self.id) } }

    #[inline]
    pub fn height(&self) -> u32 { unsafe { nova_window_height(self.id) } }

    #[inline]
    pub fn fill(&self, x: i32, y: i32, w: i32, h: i32, c: u32) {
        unsafe { nova_window_fill(self.id, x, y, w, h, c) }
    }

    #[inline]
    pub fn rect(&self, x: i32, y: i32, w: i32, h: i32, c: u32) {
        unsafe { nova_window_rect(self.id, x, y, w, h, c, 1) }
    }

    #[inline]
    pub fn rect_thick(&self, x: i32, y: i32, w: i32, h: i32, c: u32, thickness: i32) {
        unsafe { nova_window_rect(self.id, x, y, w, h, c, thickness) }
    }

    #[inline]
    pub fn roundrect(&self, x: i32, y: i32, w: i32, h: i32, r: i32, c: u32) {
        unsafe { nova_window_roundrect(self.id, x, y, w, h, r, c) }
    }

    #[inline]
    pub fn line(&self, x0: i32, y0: i32, x1: i32, y1: i32, c: u32) {
        unsafe { nova_window_line(self.id, x0, y0, x1, y1, c) }
    }

    #[inline]
    pub fn text(&self, s: &str, x: i32, y: i32, c: u32) {
        let mut buf = [0u8; 128];
        let n = s.len().min(buf.len() - 1);
        buf[..n].copy_from_slice(&s.as_bytes()[..n]);
        unsafe { nova_window_text(self.id, buf.as_ptr() as *const c_char, x, y, c, 1) }
    }

    #[inline]
    pub fn blit(&self, pixels: &[u32], x: i32, y: i32, w: i32, h: i32) {
        unsafe { nova_window_blit(self.id, pixels.as_ptr(), x, y, w, h) }
    }

    #[inline]
    pub fn present(&self) { unsafe { nova_window_present(self.id) } }

    /// Close this window explicitly.  Dropping the handle does not close it,
    /// so a program can create a window, draw, and exit while it stays visible.
    #[inline]
    pub fn close(self) { unsafe { nova_window_close(self.id) } }
}
