//! The NVP ABI, declared exactly as `kernel/nvp.h` defines it.
//!
//! Nothing here refers to PE, COFF, imports, a CRT or Win32: the program talks
//! to NovaOS through this one table and nothing else.  The table is passed in
//! RCX (Microsoft x64 ABI), which `extern "win64"` matches.

#[repr(C)]
pub struct NvpApi {
    pub size: u32,
    pub version: u32,
    pub print: Option<unsafe extern "win64" fn(*const u8)>,
    pub print_int: Option<unsafe extern "win64" fn(i64)>,
    pub exit: Option<unsafe extern "win64" fn(i32)>,
    pub ticks: Option<unsafe extern "win64" fn() -> u64>,
    pub alloc: Option<unsafe extern "win64" fn(u64) -> *mut u8>,
    pub free: Option<unsafe extern "win64" fn(*mut u8)>,
    pub width: Option<unsafe extern "win64" fn() -> i32>,
    pub height: Option<unsafe extern "win64" fn() -> i32>,
    pub color: Option<unsafe extern "win64" fn(u8, u8, u8) -> u32>,
    pub fill: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32)>,
    // ABI v2
    pub text: Option<unsafe extern "win64" fn(*const u8, i32, i32, u32, i32)>,
    pub text_width: Option<unsafe extern "win64" fn(*const u8, i32) -> i32>,
    pub text_height: Option<unsafe extern "win64" fn(i32) -> i32>,
    pub clear: Option<unsafe extern "win64" fn(u32)>,
    pub present: Option<unsafe extern "win64" fn()>,
    pub key: Option<unsafe extern "win64" fn() -> i32>,
    pub sleep: Option<unsafe extern "win64" fn(u32)>,
    pub http_get: Option<unsafe extern "win64" fn(*const u8, *const u8, *mut u8, u64) -> i32>,
    pub read_file: Option<unsafe extern "win64" fn(*const u8, *mut u8, u64) -> i32>,
    // ABI v3
    pub pixel: Option<unsafe extern "win64" fn(i32, i32, u32)>,
    pub line: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32)>,
    pub line_width: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, i32)>,
    pub draw_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, i32)>,
    pub round_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32, u32)>,
    pub round_rect_outline: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32, u32, i32)>,
    pub round_rect_alpha: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32, u32, u8)>,
    pub gradient_v: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, u32)>,
    pub fill_alpha: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, u8)>,
    pub text_shadow: Option<unsafe extern "win64" fn(*const u8, i32, i32, u32, u32, i32)>,
    pub cjk_text: Option<unsafe extern "win64" fn(*const u16, i32, i32, i32, u32, i32) -> i32>,
    pub cjk_text_width: Option<unsafe extern "win64" fn(*const u16, i32, i32) -> i32>,
    pub draw_icon: Option<unsafe extern "win64" fn(i32, i32, i32, *const u32, i32, i32)>,
    pub set_clip: Option<unsafe extern "win64" fn(i32, i32, i32, i32)>,
    pub reset_clip: Option<unsafe extern "win64" fn()>,
    pub blur_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32)>,
    pub present_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32)>,
    pub set_small_font: Option<unsafe extern "win64" fn(bool)>,
    pub utf8_text_width: Option<unsafe extern "win64" fn(*const u8, i32) -> i32>,
}

// The layout is the ABI.  If any of these fail to compile, the kernel table and
// the Rust declaration have drifted apart and every call would jump into data.
const _: () = assert!(core::mem::size_of::<NvpApi>() == 312);
const _: () = assert!(core::mem::offset_of!(NvpApi, print) == 0x08);
const _: () = assert!(core::mem::offset_of!(NvpApi, fill) == 0x50);
const _: () = assert!(core::mem::offset_of!(NvpApi, text) == 0x58);
const _: () = assert!(core::mem::offset_of!(NvpApi, http_get) == 0x90);
const _: () = assert!(core::mem::offset_of!(NvpApi, read_file) == 0x98);
const _: () = assert!(core::mem::offset_of!(NvpApi, pixel) == 0xa0);
const _: () = assert!(core::mem::offset_of!(NvpApi, gradient_v) == 0xd8);
const _: () = assert!(core::mem::offset_of!(NvpApi, cjk_text) == 0xf0);
const _: () = assert!(core::mem::offset_of!(NvpApi, set_clip) == 0x108);
const _: () = assert!(core::mem::offset_of!(NvpApi, utf8_text_width) == 0x130);

pub static mut API: *const NvpApi = core::ptr::null();

#[inline(always)]
pub fn api() -> &'static NvpApi {
    unsafe { &*API }
}

pub fn rgb(r: u8, g: u8, b: u8) -> u32 {
    match api().color {
        Some(f) => unsafe { f(r, g, b) },
        None => 0,
    }
}

pub fn fill(x: i32, y: i32, w: i32, h: i32, c: u32) {
    if w <= 0 || h <= 0 {
        return;
    }
    if let Some(f) = api().fill {
        unsafe { f(x, y, w, h, c) }
    }
}

/// The kernel side takes NUL terminated strings, so every slice is copied into
/// a small scratch buffer first.  Slices handed to us by the layout pass are
/// words cut out of a larger buffer and are *not* NUL terminated.
fn cstr(dst: &mut [u8], s: &[u8]) -> usize {
    let n = s.len().min(dst.len() - 1);
    dst[..n].copy_from_slice(&s[..n]);
    dst[n] = 0;
    n
}

pub fn text(s: &[u8], x: i32, y: i32, fg: u32, scale: i32) {
    if s.is_empty() {
        return;
    }
    let mut buf = [0u8; 192];
    cstr(&mut buf, s);
    if let Some(f) = api().text {
        unsafe { f(buf.as_ptr(), x, y, fg, scale) }
    }
}

pub fn text_width(s: &[u8], scale: i32) -> i32 {
    if s.is_empty() {
        return 0;
    }
    let mut buf = [0u8; 192];
    cstr(&mut buf, s);
    match api().text_width {
        Some(f) => unsafe { f(buf.as_ptr(), scale) },
        None => 0,
    }
}

pub fn text_height(scale: i32) -> i32 {
    match api().text_height {
        Some(f) => unsafe { f(scale) },
        None => 16,
    }
}

pub fn clear(c: u32) {
    if let Some(f) = api().clear {
        unsafe { f(c) }
    }
}

pub fn present() {
    if let Some(f) = api().present {
        unsafe { f() }
    }
}

pub fn key() -> i32 {
    match api().key {
        Some(f) => unsafe { f() },
        None => -1,
    }
}

pub fn sleep(ms: u32) {
    if let Some(f) = api().sleep {
        unsafe { f(ms) }
    }
}

/// Monotonic tick count, used for the blinking caret and hover animation.
pub fn ticks() -> u64 {
    match api().ticks {
        Some(f) => unsafe { f() },
        None => 0,
    }
}

pub fn width() -> i32 {
    match api().width {
        Some(f) => unsafe { f() },
        None => 1024,
    }
}

pub fn height() -> i32 {
    match api().height {
        Some(f) => unsafe { f() },
        None => 768,
    }
}

pub fn exit(code: i32) -> ! {
    if let Some(f) = api().exit {
        unsafe { f(code) }
    }
    loop {}
}

pub fn print(s: &[u8]) {
    let mut buf = [0u8; 256];
    cstr(&mut buf, s);
    if let Some(f) = api().print {
        unsafe { f(buf.as_ptr()) }
    }
}

pub fn print_int(v: i32) {
    if let Some(f) = api().print_int {
        unsafe { f(v as i64) }
    }
}

pub fn read_file(path: &[u8], out: &mut [u8]) -> i32 {
    let mut buf = [0u8; 128];
    cstr(&mut buf, path);
    match api().read_file {
        Some(f) => unsafe { f(buf.as_ptr(), out.as_mut_ptr(), out.len() as u64) },
        None => -1,
    }
}

pub fn http_get(host: &[u8], path: &[u8], out: &mut [u8]) -> i32 {
    let mut hbuf = [0u8; 128];
    let mut pbuf = [0u8; 256];
    cstr(&mut hbuf, host);
    cstr(&mut pbuf, path);
    match api().http_get {
        Some(f) => unsafe {
            f(hbuf.as_ptr(), pbuf.as_ptr(), out.as_mut_ptr(), out.len() as u64)
        },
        None => -1,
    }
}

// --- ABI v3 drawing primitives ---------------------------------------------

#[inline(always)]
pub fn pixel(x: i32, y: i32, c: u32) {
    if let Some(f) = api().pixel { unsafe { f(x, y, c) } }
}

#[inline(always)]
pub fn line(x0: i32, y0: i32, x1: i32, y1: i32, c: u32) {
    if let Some(f) = api().line { unsafe { f(x0, y0, x1, y1, c) } }
}

#[inline(always)]
pub fn line_width(x0: i32, y0: i32, x1: i32, y1: i32, c: u32, w: i32) {
    if let Some(f) = api().line_width { unsafe { f(x0, y0, x1, y1, c, w) } }
}

#[inline(always)]
pub fn draw_rect(x: i32, y: i32, w: i32, h: i32, c: u32, t: i32) {
    if let Some(f) = api().draw_rect { unsafe { f(x, y, w, h, c, t) } }
}

#[inline(always)]
pub fn round_rect(x: i32, y: i32, w: i32, h: i32, r: i32, c: u32) {
    if let Some(f) = api().round_rect { unsafe { f(x, y, w, h, r, c) } }
}

#[inline(always)]
pub fn round_rect_outline(x: i32, y: i32, w: i32, h: i32, r: i32, c: u32, t: i32) {
    if let Some(f) = api().round_rect_outline { unsafe { f(x, y, w, h, r, c, t) } }
}

#[inline(always)]
pub fn round_rect_alpha(x: i32, y: i32, w: i32, h: i32, r: i32, c: u32, a: u8) {
    if let Some(f) = api().round_rect_alpha { unsafe { f(x, y, w, h, r, c, a) } }
}

#[inline(always)]
pub fn gradient_v(x: i32, y: i32, w: i32, h: i32, top: u32, bottom: u32) {
    if let Some(f) = api().gradient_v { unsafe { f(x, y, w, h, top, bottom) } }
}

#[inline(always)]
pub fn fill_alpha(x: i32, y: i32, w: i32, h: i32, c: u32, a: u8) {
    if let Some(f) = api().fill_alpha { unsafe { f(x, y, w, h, c, a) } }
}

/// Draw NUL-terminated UTF-8 text with a one-pixel drop shadow.
#[inline(always)]
pub fn text_shadow(s: &[u8], x: i32, y: i32, fg: u32, shadow: u32, scale: i32) {
    if s.is_empty() { return; }
    let mut buf = [0u8; 192];
    cstr(&mut buf, s);
    if let Some(f) = api().text_shadow {
        unsafe { f(buf.as_ptr(), x, y, fg, shadow, scale) }
    }
}

/// Draw UTF-16 text (host-order code units).  Returns code units consumed.
#[inline(always)]
pub fn cjk_text(s: &[u16], x: i32, y: i32, fg: u32, scale: i32) -> i32 {
    if s.is_empty() { return 0; }
    match api().cjk_text {
        Some(f) => unsafe { f(s.as_ptr(), s.len() as i32, x, y, fg, scale) },
        None => 0,
    }
}

#[inline(always)]
pub fn cjk_text_width(s: &[u16], scale: i32) -> i32 {
    if s.is_empty() { return 0; }
    match api().cjk_text_width {
        Some(f) => unsafe { f(s.as_ptr(), s.len() as i32, scale) },
        None => 0,
    }
}

/// Accurate UTF-8 text width (counts CJK as full width).  Falls back to the
/// v2 text_width when running against an older kernel.
#[inline(always)]
pub fn utf8_text_width(s: &[u8], scale: i32) -> i32 {
    if s.is_empty() { return 0; }
    let mut buf = [0u8; 192];
    cstr(&mut buf, s);
    if let Some(f) = api().utf8_text_width {
        unsafe { f(buf.as_ptr(), scale) }
    } else if let Some(f) = api().text_width {
        unsafe { f(buf.as_ptr(), scale) }
    } else {
        0
    }
}

#[inline(always)]
pub fn set_clip(x: i32, y: i32, w: i32, h: i32) {
    if let Some(f) = api().set_clip { unsafe { f(x, y, w, h) } }
}

#[inline(always)]
pub fn reset_clip() {
    if let Some(f) = api().reset_clip { unsafe { f() } }
}

#[inline(always)]
pub fn blur_rect(x: i32, y: i32, w: i32, h: i32, r: i32) {
    if let Some(f) = api().blur_rect { unsafe { f(x, y, w, h, r) } }
}

#[inline(always)]
pub fn present_rect(x: i32, y: i32, w: i32, h: i32) {
    if let Some(f) = api().present_rect { unsafe { f(x, y, w, h) } }
}

#[inline(always)]
pub fn set_small_font(on: bool) {
    if let Some(f) = api().set_small_font { unsafe { f(on) } }
}

/// Draw a raster icon (RGBA8888, row-major) sampled from the real WordCraft
/// SVG icon set.  `size` is the destination square in pixels.
#[inline(always)]
pub fn draw_icon(x: i32, y: i32, size: i32, px: &[u32], src_w: i32, src_h: i32) {
    if let Some(f) = api().draw_icon {
        unsafe { f(x, y, size, px.as_ptr(), src_w, src_h) }
    }
}

/// Raw COM1 write used for bring-up diagnostics; costs nothing and needs no
/// kernel services, so it works even when the API table is suspect.
#[inline(always)]
pub unsafe fn dbg(c: u8) {
    core::arch::asm!("out dx, al", in("dx") 0x3f8u16, in("al") c);
}
