//! Raw NVP ABI v4 table — the single substrate every `std` module builds on.
//!
//! This mirrors `kernel/nvp.h` exactly.  Field order is ABI: offsets are
//! asserted so a kernel/program version drift fails at compile time instead of
//! jumping into data.  The program never calls a kernel symbol directly; the
//! entry thunk hands it this one table pointer.

#[repr(C)]
pub struct NvpApi {
    pub size: u32,                                       // 0x000
    pub version: u32,                                    // 0x004
    pub print: Option<unsafe extern "win64" fn(*const u8)>,            // 0x008
    pub print_int: Option<unsafe extern "win64" fn(i64)>,              // 0x010
    pub exit: Option<unsafe extern "win64" fn(i32)>,                   // 0x018
    pub ticks: Option<unsafe extern "win64" fn() -> u64>,              // 0x020
    pub alloc: Option<unsafe extern "win64" fn(u64) -> *mut u8>,       // 0x028
    pub free: Option<unsafe extern "win64" fn(*mut u8)>,               // 0x030
    pub width: Option<unsafe extern "win64" fn() -> i32>,              // 0x038
    pub height: Option<unsafe extern "win64" fn() -> i32>,             // 0x040
    pub color: Option<unsafe extern "win64" fn(u8, u8, u8) -> u32>,    // 0x048
    pub fill: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32)>, // 0x050
    // v2
    pub text: Option<unsafe extern "win64" fn(*const u8, i32, i32, u32, i32)>, // 0x058
    pub text_width: Option<unsafe extern "win64" fn(*const u8, i32) -> i32>,   // 0x060
    pub text_height: Option<unsafe extern "win64" fn(i32) -> i32>,             // 0x068
    pub clear: Option<unsafe extern "win64" fn(u32)>,                          // 0x070
    pub present: Option<unsafe extern "win64" fn()>,                           // 0x078
    pub key: Option<unsafe extern "win64" fn() -> i32>,                        // 0x080
    pub sleep: Option<unsafe extern "win64" fn(u32)>,                          // 0x088
    pub http_get: Option<unsafe extern "win64" fn(*const u8, *const u8, *mut u8, u64) -> i32>, // 0x090
    pub read_file: Option<unsafe extern "win64" fn(*const u8, *mut u8, u64) -> i32>,           // 0x098
    // v3
    pub pixel: Option<unsafe extern "win64" fn(i32, i32, u32)>,                 // 0x0a0
    pub line: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32)>,        // 0x0a8
    pub line_width: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, i32)>, // 0x0b0
    pub draw_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, i32)>, // 0x0b8
    pub round_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32, u32)>, // 0x0c0
    pub round_rect_outline: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32, u32, i32)>, // 0x0c8
    pub round_rect_alpha: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32, u32, u8)>, // 0x0d0
    pub gradient_v: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, u32)>, // 0x0d8
    pub fill_alpha: Option<unsafe extern "win64" fn(i32, i32, i32, i32, u32, u8)>, // 0x0e0
    pub text_shadow: Option<unsafe extern "win64" fn(*const u8, i32, i32, u32, u32, i32)>, // 0x0e8
    pub cjk_text: Option<unsafe extern "win64" fn(*const u16, i32, i32, i32, u32, i32) -> i32>, // 0x0f0
    pub cjk_text_width: Option<unsafe extern "win64" fn(*const u16, i32, i32) -> i32>,         // 0x0f8
    pub draw_icon: Option<unsafe extern "win64" fn(i32, i32, i32, *const u32, i32, i32)>,     // 0x100
    pub set_clip: Option<unsafe extern "win64" fn(i32, i32, i32, i32)>,          // 0x108
    pub reset_clip: Option<unsafe extern "win64" fn()>,                          // 0x110
    pub blur_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32, i32)>,    // 0x118
    pub present_rect: Option<unsafe extern "win64" fn(i32, i32, i32, i32)>,      // 0x120
    pub set_small_font: Option<unsafe extern "win64" fn(bool)>,                  // 0x128
    pub utf8_text_width: Option<unsafe extern "win64" fn(*const u8, i32) -> i32>, // 0x130
    // v4 — std substrate
    pub write_file: Option<unsafe extern "win64" fn(*const u8, *const u8, u64, bool) -> i32>, // 0x138
    pub create_file: Option<unsafe extern "win64" fn(*const u8) -> i32>,         // 0x140
    pub delete_file: Option<unsafe extern "win64" fn(*const u8) -> i32>,         // 0x148
    pub create_dir: Option<unsafe extern "win64" fn(*const u8) -> i32>,          // 0x150
    pub file_size: Option<unsafe extern "win64" fn(*const u8) -> i64>,           // 0x158
    pub file_exists: Option<unsafe extern "win64" fn(*const u8) -> i32>,         // 0x160
    pub read_dir: Option<unsafe extern "win64" fn(*const u8, *mut u8, u64) -> i32>, // 0x168
    pub now_ms: Option<unsafe extern "win64" fn() -> u64>,                       // 0x170
    pub now_ns: Option<unsafe extern "win64" fn() -> u64>,                       // 0x178
    pub random_u64: Option<unsafe extern "win64" fn() -> u64>,                   // 0x180
    pub argc: Option<unsafe extern "win64" fn() -> i32>,                         // 0x188
    pub argv: Option<unsafe extern "win64" fn(i32, *mut u8, u64) -> i32>,        // 0x190
    pub env_get: Option<unsafe extern "win64" fn(*const u8, *mut u8, u64) -> i32>, // 0x198
}

// ABI layout locks.  If these fail the kernel table and this declaration have
// drifted; every indirect call would otherwise land in the wrong slot.
const _: () = assert!(core::mem::size_of::<NvpApi>() == 416);
const _: () = assert!(core::mem::offset_of!(NvpApi, print) == 0x08);
const _: () = assert!(core::mem::offset_of!(NvpApi, read_file) == 0x98);
const _: () = assert!(core::mem::offset_of!(NvpApi, utf8_text_width) == 0x130);
const _: () = assert!(core::mem::offset_of!(NvpApi, write_file) == 0x138);
const _: () = assert!(core::mem::offset_of!(NvpApi, now_ms) == 0x170);
const _: () = assert!(core::mem::offset_of!(NvpApi, env_get) == 0x198);

/// The table pointer, stored once by the entry thunk before user code runs.
pub static mut API: *const NvpApi = core::ptr::null();

/// Called by the `nvp_main!` entry macro.  Must be the very first thing a
/// program does so that every `std` module sees a valid table.
#[inline(always)]
pub unsafe fn init(api: *const NvpApi) {
    API = api;
}

#[inline(always)]
pub fn table() -> &'static NvpApi {
    unsafe { &*API }
}

// --- NUL helpers -----------------------------------------------------------

/// Copy a byte slice into `dst` and NUL-terminate it.  Kernel strings are all
/// C strings; Rust slices handed to us are not guaranteed terminated.
#[inline]
pub fn cstr(dst: &mut [u8], s: &[u8]) -> usize {
    let n = s.len().min(dst.len().saturating_sub(1));
    dst[..n].copy_from_slice(&s[..n]);
    dst[n] = 0;
    n
}

// --- Raw service wrappers used by the std modules --------------------------

#[inline(always)]
pub fn raw_print(s: &[u8]) {
    let mut buf = [0u8; 1024];
    cstr(&mut buf, s);
    if let Some(f) = table().print { unsafe { f(buf.as_ptr()) } }
}

#[inline(always)]
pub fn raw_exit(code: i32) -> ! {
    if let Some(f) = table().exit { unsafe { f(code) } }
    loop { core::hint::spin_loop(); }
}

#[inline(always)]
pub fn raw_alloc(size: usize, align: usize) -> *mut u8 {
    let f = match table().alloc { Some(f) => f, None => return core::ptr::null_mut() };
    let need = size.checked_add(align).unwrap_or(usize::MAX);
    let raw = unsafe { f(need as u64) } as *mut u8;
    if raw.is_null() { return core::ptr::null_mut(); }
    if align <= 16 { return raw; }
    // Over-allocate and align up, storing the original pointer just before the
    // aligned block so dealloc can recover it.
    let aligned = (raw as usize + align) & !(align - 1);
    unsafe { *((aligned - core::mem::size_of::<*const u8>()) as *mut *const u8) = raw as *const u8; }
    aligned as *mut u8
}

#[inline(always)]
pub fn raw_free(ptr: *mut u8, align: usize) {
    if ptr.is_null() { return; }
    let original = if align > 16 {
        unsafe { *((ptr as usize - core::mem::size_of::<*const u8>()) as *const *const u8) as *mut u8 }
    } else { ptr };
    if let Some(f) = table().free { unsafe { f(original) } }
}
