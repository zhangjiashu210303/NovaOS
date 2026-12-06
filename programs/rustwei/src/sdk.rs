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
    pub fn present(&self) { unsafe { nova_window_present(self.id) } }

    /// Close this window explicitly.  Dropping the handle does not close it,
    /// so a program can create a window, draw, and exit while it stays visible.
    #[inline]
    pub fn close(self) { unsafe { nova_window_close(self.id) } }
}
