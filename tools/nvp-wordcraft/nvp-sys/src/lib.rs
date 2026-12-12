//! nvp-sys — the bridge between Rust's *real* `std` (built with -Zbuild-std
//! for `x86_64-unknown-hermit`) and NovaOS's NVP ABI v4.
//!
//! The hermit std backend does NOT emit inline `syscall` instructions.  It
//! calls a set of external C symbols (`sys_malloc`, `sys_write`, `sys_exit`,
//! `sys_clock_gettime`, ...).  On a real hermit unikernel those symbols are
//! provided by the kernel.  On NVP there is no hermit kernel, so we provide
//! them here, forwarding every operation to the `NvpApi` v4 table that the
//! loader hands to `nvp_start` in RCX (Microsoft x64 calling convention).
//!
//! This crate is the ONLY platform-specific layer.  WordCraft's own .rs files
//! are untouched.

#![no_std]

use core::ffi::{c_char, c_int, c_void};
use core::sync::atomic::{AtomicPtr, Ordering};

// ---------------------------------------------------------------------------
// NVP ABI v4 table — mirrors kernel/nvp.h.  Field order is ABI.
// ---------------------------------------------------------------------------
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
    pub text: Option<unsafe extern "win64" fn(*const u8, i32, i32, u32, i32)>,
    pub text_width: Option<unsafe extern "win64" fn(*const u8, i32) -> i32>,
    pub text_height: Option<unsafe extern "win64" fn(i32) -> i32>,
    pub clear: Option<unsafe extern "win64" fn(u32)>,
    pub present: Option<unsafe extern "win64" fn()>,
    pub key: Option<unsafe extern "win64" fn() -> i32>,
    pub sleep: Option<unsafe extern "win64" fn(u32)>,
    pub http_get: Option<unsafe extern "win64" fn(*const u8, *const u8, *mut u8, u64) -> i32>,
    pub read_file: Option<unsafe extern "win64" fn(*const u8, *mut u8, u64) -> i32>,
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
    pub write_file: Option<unsafe extern "win64" fn(*const u8, *const u8, u64, bool) -> i32>,
    pub create_file: Option<unsafe extern "win64" fn(*const u8) -> i32>,
    pub delete_file: Option<unsafe extern "win64" fn(*const u8) -> i32>,
    pub create_dir: Option<unsafe extern "win64" fn(*const u8) -> i32>,
    pub file_size: Option<unsafe extern "win64" fn(*const u8) -> i64>,
    pub file_exists: Option<unsafe extern "win64" fn(*const u8) -> i32>,
    pub read_dir: Option<unsafe extern "win64" fn(*const u8, *mut u8, u64) -> i32>,
    pub now_ms: Option<unsafe extern "win64" fn() -> u64>,
    pub now_ns: Option<unsafe extern "win64" fn() -> u64>,
    pub random_u64: Option<unsafe extern "win64" fn() -> u64>,
    pub argc: Option<unsafe extern "win64" fn() -> i32>,
    pub argv: Option<unsafe extern "win64" fn(i32, *mut u8, u64) -> i32>,
    pub env_get: Option<unsafe extern "win64" fn(*const u8, *mut u8, u64) -> i32>,

    // --- ABI v5: TLS + shared libraries (offsets mirror kernel/nvp.h) -------
    pub set_tls: Option<unsafe extern "win64" fn(*const u8, u32, u32, u32) -> i32>,   // 0x1a0
    pub load_lib: Option<unsafe extern "win64" fn(*const u8) -> i32>,                 // 0x1a8
    pub get_export: Option<unsafe extern "win64" fn(i32, *const u8) -> *mut u8>,       // 0x1b0
    pub lib_api: Option<unsafe extern "win64" fn() -> *const NvpApi>,                 // 0x1b8

    // --- ABI v6: system TrueType face ---------------------------------------
    pub ttf_ready: Option<unsafe extern "win64" fn() -> i32>,                          // 0x1c0
    pub ttf_draw: Option<unsafe extern "win64" fn(u32, i32, i32, i32, u32) -> i32>,     // 0x1c8
    pub ttf_advance: Option<unsafe extern "win64" fn(u32, i32) -> i32>,                 // 0x1d0
    pub ttf_line_height: Option<unsafe extern "win64" fn(i32) -> i32>,                  // 0x1d8
    pub ttf_text: Option<unsafe extern "win64" fn(*const u8, i32, i32, i32, u32, i32) -> i32>, // 0x1e0
    pub ttf_face_name: Option<unsafe extern "win64" fn() -> *const u8>,                 // 0x1e8
}

const _: () = assert!(core::mem::size_of::<NvpApi>() == 496);
const _: () = assert!(core::mem::offset_of!(NvpApi, print) == 0x08);
const _: () = assert!(core::mem::offset_of!(NvpApi, write_file) == 0x138);
const _: () = assert!(core::mem::offset_of!(NvpApi, env_get) == 0x198);
const _: () = assert!(core::mem::offset_of!(NvpApi, set_tls) == 0x1a0);
const _: () = assert!(core::mem::offset_of!(NvpApi, load_lib) == 0x1a8);
const _: () = assert!(core::mem::offset_of!(NvpApi, get_export) == 0x1b0);
const _: () = assert!(core::mem::offset_of!(NvpApi, lib_api) == 0x1b8);
const _: () = assert!(core::mem::offset_of!(NvpApi, ttf_ready) == 0x1c0);
const _: () = assert!(core::mem::offset_of!(NvpApi, ttf_draw) == 0x1c8);
const _: () = assert!(core::mem::offset_of!(NvpApi, ttf_text) == 0x1e0);
const _: () = assert!(core::mem::offset_of!(NvpApi, ttf_face_name) == 0x1e8);

static API: AtomicPtr<NvpApi> = AtomicPtr::new(core::ptr::null_mut());

#[inline]
pub fn table() -> &'static NvpApi {
    unsafe { &*API.load(Ordering::Relaxed) }
}

/// Publish the ABI table for code paths that don't go through `nvp_start`.
/// An NVL library is loaded by `api->load_lib` (not entered via nvp_start), so
/// it must call this once with the api pointer handed to its first export;
/// after that all `sys_*` symbols resolve through the shared table.
#[inline]
pub unsafe fn set_table(api: *const NvpApi) {
    API.store(api as *mut NvpApi, Ordering::Relaxed);
}

/// Saved by `nvp_start` before any std code runs.  The application runner can
/// read it to draw through the GPU/text ABI.
#[no_mangle]
pub extern "C" fn nvp_api_ptr() -> *const NvpApi {
    API.load(Ordering::Relaxed)
}

// ---------------------------------------------------------------------------
// Entry point.  The loader calls `((NvpEntry)img+entryOff)(api)` with the
// Microsoft x64 ABI, so `api` arrives in RCX.  `extern "win64"` makes Rust read
// the first argument from RCX.  We store it, then call the user entry.
// ---------------------------------------------------------------------------
#[no_mangle]
pub extern "win64" fn nvp_start(api: *const NvpApi) {
    // Store the ABI table before any std/libc code runs; all later sys_*
    // symbols resolve through it.
    API.store(api as *mut NvpApi, Ordering::Relaxed);

    // Enter through hermit std's runtime_entry, NOT straight into user code.
    // runtime_entry(argc, argv, env) calls sys::args::init and sys::env::init,
    // which populate the `args` and `ENV` OnceLocks.  Skipping it leaves ENV
    // uninitialized and any getenv/env::vars() panics on `.unwrap()` (this is
    // exactly what killed WordCraft with exit code 134).  Supply a minimal
    // argv and a NULL-terminated empty environ.
    unsafe {
        let name = b"nova-program\0";
        let argv: [*const i8; 2] = [name.as_ptr() as *const i8, core::ptr::null()];
        let envp: [*const i8; 1] = [core::ptr::null()];
        runtime_entry(1, argv.as_ptr(), envp.as_ptr());
    }
}

// hermit std's C runtime entry: initializes args/ENV, then calls `main`.
// Provided by build-std std; `main` is supplied by the final binary.
extern "C" {
    fn runtime_entry(argc: i32, argv: *const *const i8, env: *const *const i8) -> !;
}

// ---------------------------------------------------------------------------
// hermit std external symbols.  Signatures mirror hermit-abi 0.5.3.
// ---------------------------------------------------------------------------

#[no_mangle]
pub unsafe extern "C" fn sys_malloc(size: usize) -> *mut u8 {
    match table().alloc {
        Some(f) => f(size as u64),
        None => core::ptr::null_mut(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn sys_alloc(size: usize) -> *mut u8 {
    sys_malloc(size)
}

#[no_mangle]
pub unsafe extern "C" fn sys_alloc_zeroed(size: usize) -> *mut u8 {
    let p = sys_malloc(size);
    if !p.is_null() {
        core::ptr::write_bytes(p, 0, size);
    }
    p
}

#[no_mangle]
pub unsafe extern "C" fn sys_calloc(nmemb: usize, size: usize) -> *mut u8 {
    let total = nmemb.wrapping_mul(size);
    sys_alloc_zeroed(total)
}

#[no_mangle]
pub unsafe extern "C" fn sys_free(ptr: *mut u8) {
    if let Some(f) = table().free {
        f(ptr)
    }
}

#[no_mangle]
pub unsafe extern "C" fn sys_dealloc(ptr: *mut u8, _size: usize) {
    sys_free(ptr)
}

#[no_mangle]
pub unsafe extern "C" fn sys_realloc(
    ptr: *mut u8,
    old_size: usize,
    _align: usize,
    new_size: usize,
) -> *mut u8 {
    // hermit-abi's real signature is (ptr, old_size, align, new_size).  The old
    // 2-arg stub read only (ptr, size) and copied `size` bytes while allocating
    // that same size — Vec/RawVec growth then wrote past the undersized new
    // buffer and scribbled over &str/Arc pointers (font names became 0x3c8,
    // command ids 0x9).  Honour all four arguments: allocate the NEW size and
    // copy exactly the OLD bytes.
    if ptr.is_null() {
        return sys_malloc(new_size);
    }
    if new_size == 0 {
        sys_free(ptr);
        return core::ptr::null_mut();
    }
    let n = sys_malloc(new_size);
    if n.is_null() {
        return core::ptr::null_mut();
    }
    let copy = if old_size < new_size { old_size } else { new_size };
    core::ptr::copy_nonoverlapping(ptr, n, copy);
    sys_free(ptr);
    n
}

// errno: single-threaded NVP has no TLS errno storage.  A static word suffices.
static mut ERRNO: i32 = 0;

#[no_mangle]
pub unsafe extern "C" fn sys_get_errno() -> i32 {
    ERRNO
}

#[no_mangle]
pub unsafe extern "C" fn sys_errno() -> i32 {
    ERRNO
}

#[no_mangle]
pub unsafe extern "C" fn sys_set_errno(v: i32) {
    ERRNO = v;
}

// write / writev: route stdout+stderr to the ABI print (serial).  Other fds
// are silently dropped (NVP has no files behind fd numbers).
#[no_mangle]
pub unsafe extern "C" fn sys_write(fd: c_int, buf: *const u8, len: usize) -> isize {
    if fd == 1 || fd == 2 {
        if let Some(f) = table().print {
            // NVP print takes a NUL-terminated string; chunk to a stack buffer.
            let mut chunk = [0u8; 512];
            let mut off = 0;
            while off < len {
                let n = core::cmp::min(len - off, chunk.len() - 1);
                core::ptr::copy_nonoverlapping(buf.add(off), chunk.as_mut_ptr(), n);
                chunk[n] = 0;
                f(chunk.as_ptr());
                off += n;
            }
        }
        return len as isize;
    }
    // Regular fd: write through the NVP RamFs path stored in the fd table.
    if fd >= 0 && (fd as usize) < MAX_FDS {
        if let Some(path) = &FD_PATHS[fd as usize] {
            if let Some(f) = table().write_file {
                let r = f(cptr(path), buf as *const u8, len as u64, false);
                return if r < 0 { -1 } else { len as isize };
            }
        }
    }
    -1
}

#[no_mangle]
pub unsafe extern "C" fn sys_writev(fd: c_int, iov: *const c_void, iovcnt: c_int) -> isize {
    #[repr(C)]
    struct Iovec { base: *const u8, len: usize }
    let mut total = 0isize;
    for i in 0..iovcnt.max(0) as usize {
        let v = &*((iov as *const Iovec).add(i));
        let n = sys_write(fd, v.base, v.len);
        if n < 0 {
            return -1;
        }
        total += n;
    }
    total
}

// exit / abort
#[no_mangle]
pub unsafe extern "C" fn sys_exit(code: c_int) -> ! {
    if let Some(f) = table().exit {
        f(code)
    }
    loop { core::hint::spin_loop() }
}

#[no_mangle]
pub unsafe extern "C" fn sys_abort() -> ! {
    sys_exit(134)
}

// clock_gettime — CLOCK_REALTIME=1, CLOCK_MONOTONIC=4.
#[repr(C)]
pub struct Timespec {
    pub tv_sec: i64,
    pub tv_nsec: i64,
}

#[no_mangle]
pub unsafe extern "C" fn sys_clock_gettime(id: c_int, tp: *mut Timespec) -> c_int {
    let ns = if id == 1 {
        match table().now_ms { Some(f) => f() * 1_000_000, None => 0 }
    } else {
        match table().now_ns { Some(f) => f(), None => 0 }
    };
    if !tp.is_null() {
        (*tp).tv_sec = (ns / 1_000_000_000) as i64;
        (*tp).tv_nsec = (ns % 1_000_000_000) as i64;
    }
    0
}

// futex: NVP is single-threaded today; wait returns timeout, wake is a no-op.
#[no_mangle]
pub unsafe extern "C" fn sys_futex_wait(
    _address: *mut u32,
    _expected: u32,
    _timeout: *const Timespec,
    _flags: u32,
) -> c_int {
    -110 // -ETIMEDOUT
}

#[no_mangle]
pub unsafe extern "C" fn sys_futex_wake(_address: *mut u32, count: c_int) -> c_int {
    count.max(0)
}

// getpagesize / cpu counts / pid
#[no_mangle]
pub unsafe extern "C" fn sys_getpagesize() -> c_int {
    4096
}

#[no_mangle]
pub unsafe extern "C" fn sys_get_processor_count() -> c_int {
    1
}

#[no_mangle]
pub unsafe extern "C" fn sys_available_parallelism() -> usize {
    1
}

#[no_mangle]
pub unsafe extern "C" fn sys_getpid() -> c_int {
    1
}

#[no_mangle]
pub unsafe extern "C" fn sys_yield() {}

#[no_mangle]
pub unsafe extern "C" fn sys_usleep(us: u32) {
    if let Some(f) = table().sleep {
        f(us.max(1) / 1000)
    }
}

#[no_mangle]
pub unsafe extern "C" fn sys_nanosleep(req: *const Timespec, _rem: *mut Timespec) -> c_int {
    if !req.is_null() {
        let ms = ((*req).tv_sec as u64 * 1000) + ((*req).tv_nsec as u64 / 1_000_000);
        if let Some(f) = table().sleep {
            f(ms.min(u32::MAX as u64) as u32)
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn sys_random(_buf: *mut u8, len: usize) -> isize {
    if let Some(f) = table().random_u64 {
        let mut off = 0;
        while off < len {
            let r = f();
            let n = core::cmp::min(len - off, 8);
            core::ptr::copy_nonoverlapping(
                &r as *const u64 as *const u8,
                _buf.add(off),
                n,
            );
            off += n;
        }
    }
    len as isize
}

#[no_mangle]
pub unsafe extern "C" fn sys_read_entropy(buf: *mut u8, len: usize, _flags: u32) -> isize {
    sys_random(buf, len)
}

// ---------------------------------------------------------------------------
// Filesystem.  NVP ABI v4 exposes a path-based RamFs (read_file/write_file/
// file_size/create_dir/...).  Rust std's hermit backend is fd-based, so keep a
// tiny fd table mapping small integer descriptors to NUL-terminated paths.
// ---------------------------------------------------------------------------
const MAX_FDS: usize = 64;
static mut FD_PATHS: [Option<[u8; 256]>; MAX_FDS] = [None; MAX_FDS];

unsafe fn cstr_len(p: *const u8) -> usize {
    let mut n = 0usize;
    while *p.add(n) != 0 && n < 4096 { n += 1; }
    n
}

unsafe fn path_bytes(p: *const u8) -> [u8; 256] {
    let mut b = [0u8; 256];
    let n = core::cmp::min(cstr_len(p), 255);
    core::ptr::copy_nonoverlapping(p, b.as_mut_ptr(), n);
    b
}

fn cptr(b: &[u8; 256]) -> *const u8 { b.as_ptr() }

fn alloc_fd() -> i32 {
    unsafe {
        for i in 0..MAX_FDS {
            if FD_PATHS[i].is_none() {
                FD_PATHS[i] = Some([0u8; 256]);
                return i as i32;
            }
        }
    }
    -1
}

/// stat layout mirrors hermit-abi::stat exactly.
#[repr(C)]
pub struct Stat {
    pub st_dev: u64,
    pub st_ino: u64,
    pub st_nlink: u64,
    pub st_mode: u32,
    pub st_uid: u32,
    pub st_gid: u32,
    pub st_rdev: u64,
    pub st_size: i64,
    pub st_blksize: i64,
    pub st_blocks: i64,
    pub st_atim: Timespec,
    pub st_mtim: Timespec,
    pub st_ctim: Timespec,
}

unsafe fn fill_stat(path: *const u8, st: *mut Stat) -> i32 {
    if st.is_null() { return -1; }
    core::ptr::write_bytes(st, 0, 1);
    let size = match table().file_size { Some(f) => f(path), None => -1 };
    if size < 0 { return -1; }
    (*st).st_size = size;
    (*st).st_mode = 0o100000; // S_IFREG
    (*st).st_nlink = 1;
    (*st).st_blksize = 4096;
    (*st).st_blocks = (size + 511) / 512;
    0
}

#[no_mangle]
pub unsafe extern "C" fn sys_open(name: *const c_char, flags: c_int, _mode: i32) -> c_int {
    let path = path_bytes(name as *const u8);
    // O_CREAT (0o100): create empty file first.
    if flags & 0o100 != 0 {
        if let Some(f) = table().create_file { f(cptr(&path)); }
    }
    alloc_fd()
}

#[no_mangle]
pub unsafe extern "C" fn sys_stat(name: *const c_char, st: *mut Stat) -> c_int {
    fill_stat(name as *const u8, st)
}

#[no_mangle]
pub unsafe extern "C" fn sys_lstat(name: *const c_char, st: *mut Stat) -> c_int {
    fill_stat(name as *const u8, st)
}

#[no_mangle]
pub unsafe extern "C" fn sys_fstat(fd: c_int, st: *mut Stat) -> c_int {
    if fd < 0 || (fd as usize) >= MAX_FDS { return -1; }
    match &FD_PATHS[fd as usize] {
        Some(p) => fill_stat(cptr(p), st),
        None => -1,
    }
}

#[no_mangle]
pub unsafe extern "C" fn sys_mkdir(name: *const i8, _mode: u32) -> c_int {
    match table().create_dir { Some(f) => f(name as *const u8), None => -1 }
}

#[no_mangle]
pub unsafe extern "C" fn sys_unlink(name: *const c_char) -> c_int {
    match table().delete_file { Some(f) => f(name as *const u8), None => -1 }
}

#[no_mangle]
pub unsafe extern "C" fn sys_rmdir(name: *const c_char) -> c_int {
    sys_unlink(name)
}

#[no_mangle]
pub unsafe extern "C" fn sys_close(fd: c_int) -> c_int {
    if fd >= 0 && (fd as usize) < MAX_FDS { FD_PATHS[fd as usize] = None; 0 } else { -1 }
}

// std reads files through sys_read(fd,...).  The fd table stores paths; load
// the file into a per-call static buffer and serve chunks from it.  A single
// active read cursor is enough for the headless UI's config/font lookups.
static mut READ_BUF: [u8; 1 << 20] = [0u8; 1 << 20];
static mut READ_LEN: usize = 0;
static mut READ_OFF: usize = 0;

#[no_mangle]
pub unsafe extern "C" fn sys_read(fd: c_int, buf: *mut u8, len: usize) -> isize {
    if fd < 0 || (fd as usize) >= MAX_FDS { return -1; }
    let path = match &FD_PATHS[fd as usize] { Some(p) => *p, None => return -1 };
    if READ_OFF == 0 {
        READ_LEN = match table().read_file {
            Some(f) => {
                let n = f(cptr(&path), READ_BUF.as_mut_ptr(), READ_BUF.len() as u64);
                if n < 0 { 0 } else { n as usize }
            }
            None => 0,
        };
    }
    let avail = READ_LEN.saturating_sub(READ_OFF);
    let n = core::cmp::min(len, avail);
    core::ptr::copy_nonoverlapping(READ_BUF.as_ptr().add(READ_OFF), buf, n);
    READ_OFF += n;
    n as isize
}

#[no_mangle]
pub unsafe extern "C" fn sys_lseek(fd: c_int, off: i64, whence: c_int) -> i64 {
    let _ = fd;
    match whence {
        0 => READ_OFF = off.max(0) as usize,      // SEEK_SET
        1 => READ_OFF = READ_OFF.saturating_add(off.max(0) as usize), // SEEK_CUR
        2 => READ_OFF = READ_LEN,                  // SEEK_END
        _ => return -1,
    }
    READ_OFF as i64
}

// A few more std fs symbols that may be referenced.
#[no_mangle]
pub unsafe extern "C" fn sys_fsync(_fd: c_int) -> c_int { 0 }
#[no_mangle]
pub unsafe extern "C" fn sys_fcntl(_fd: c_int, _cmd: c_int, _arg: i32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_ioctl(_s: c_int, _cmd: c_int, _argp: *mut c_void) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_getdents64(_fd: c_int, _buf: *mut u8, _len: usize) -> isize { 0 }
#[no_mangle]
pub unsafe extern "C" fn sys_opendir(name: *const c_char) -> *mut c_void {
    let fd = alloc_fd();
    if fd < 0 { return core::ptr::null_mut(); }
    if (fd as usize) < MAX_FDS { FD_PATHS[fd as usize] = Some(path_bytes(name as *const u8)); }
    fd as *mut c_void
}
#[no_mangle]
pub unsafe extern "C" fn sys_readdir(_dir: *mut c_void) -> *mut c_void { core::ptr::null_mut() }
#[no_mangle]
pub unsafe extern "C" fn sys_closedir(_dir: *mut c_void) -> c_int { 0 }

// --- threads: NVP is single-threaded today.  Run spawned closures inline so
//     background work (font scan etc.) still completes and join() never hangs.
//     `arg` is a leaked Box pointer that `func` takes ownership of.
static mut NEXT_TID: u32 = 1;

#[no_mangle]
pub unsafe extern "C" fn sys_spawn2(
    func: extern "C" fn(usize),
    arg: usize,
    _prio: u8,
    _stack_size: usize,
    _core_id: isize,
) -> u32 {
    let tid = NEXT_TID;
    NEXT_TID = NEXT_TID.wrapping_add(1);
    // NVP is single-threaded.  Running the closure inline would invoke
    // thread_cleanup() on the *main* thread (see std's thread_start), corrupting
    // its TLS.  Do not run it: background scans are optional and have fallbacks.
    let _ = (func, arg); // box in `arg` is intentionally leaked (harmless)
    tid
}

#[no_mangle]
pub unsafe extern "C" fn sys_spawn(
    id: *mut u32,
    func: extern "C" fn(usize),
    arg: usize,
    _prio: u8,
    _core_id: isize,
) -> c_int {
    let tid = NEXT_TID;
    NEXT_TID = NEXT_TID.wrapping_add(1);
    if !id.is_null() { *id = tid; }
    let _ = (func, arg); // see sys_spawn2: no inline execution on NVP
    0
}

#[no_mangle]
pub unsafe extern "C" fn sys_join(_id: u32) -> c_int { 0 }

// --- libc strings / stack guard used by ring's C code -----------------------
#[no_mangle]
pub unsafe extern "C" fn strlen(s: *const u8) -> usize {
    let mut n = 0usize;
    while *s.add(n) != 0 { n += 1; }
    n
}

#[no_mangle]
pub unsafe extern "C" fn __stack_chk_fail() { sys_abort() }

// --- sockets: NVP has no BSD socket layer; report "not supported". ---------
static mut SOCK_ERRNO: i32 = 0; // -EAFNOSUPPORT-ish sentinel

#[no_mangle]
pub unsafe extern "C" fn sys_socket(_domain: c_int, _ty: c_int, _proto: c_int) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_connect(_s: c_int, _name: *const c_void, _len: u32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_getpeername(_s: c_int, _name: *mut c_void, _len: *mut u32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_getsockname(_s: c_int, _name: *mut c_void, _len: *mut u32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_getsockopt(_s: c_int, _lvl: c_int, _opt: c_int, _v: *mut c_void, _len: *mut u32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_setsockopt(_s: c_int, _lvl: c_int, _opt: c_int, _v: *const c_void, _len: u32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_send(_s: c_int, _buf: *const u8, _len: usize, _flags: c_int) -> isize { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_recv(_s: c_int, _buf: *mut u8, _len: usize, _flags: c_int) -> isize { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_getaddrinfo(_node: *const c_char, _svc: *const c_char, _hints: *const c_void, _res: *mut *mut c_void) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_freeaddrinfo(_ai: *mut c_void) {}
#[no_mangle]
pub unsafe extern "C" fn sys_shutdown(_s: c_int, _how: c_int) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_accept(_s: c_int, _addr: *mut c_void, _len: *mut u32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_bind(_s: c_int, _addr: *const c_void, _len: u32) -> c_int { -1 }
#[no_mangle]
pub unsafe extern "C" fn sys_listen(_s: c_int, _backlog: c_int) -> c_int { -1 }

// ---------------------------------------------------------------------------
// compiler_builtins memory routines.  rust-lld does not satisfy these from a
// no_std image, so provide minimal correct versions.
// ---------------------------------------------------------------------------
// These MUST be explicit loops.  Using core::ptr::{copy,copy_nonoverlapping,
// write_bytes} lets LLVM lower the body back into a call to these very symbols
// (compiler-builtins intrinsics), producing a self-recursive `jmp memset`
// infinite loop in release+LTO builds.  Hand-rolled byte loops cannot be
// re-intrinsified into a self-call.
#[no_mangle]
pub unsafe extern "C" fn memcpy(dst: *mut u8, src: *const u8, n: usize) -> *mut u8 {
    for i in 0..n {
        *dst.add(i) = *src.add(i);
    }
    dst
}

#[no_mangle]
pub unsafe extern "C" fn memmove(dst: *mut u8, src: *const u8, n: usize) -> *mut u8 {
    if (dst as usize) < (src as usize) {
        for i in 0..n {
            *dst.add(i) = *src.add(i);
        }
    } else {
        for i in (0..n).rev() {
            *dst.add(i) = *src.add(i);
        }
    }
    dst
}

#[no_mangle]
pub unsafe extern "C" fn memset(dst: *mut u8, c: c_int, n: usize) -> *mut u8 {
    let v = c as u8;
    for i in 0..n {
        *dst.add(i) = v;
    }
    dst
}

#[no_mangle]
pub unsafe extern "C" fn memcmp(a: *const u8, b: *const u8, n: usize) -> c_int {
    for i in 0..n {
        let x = *a.add(i);
        let y = *b.add(i);
        if x != y {
            return x as c_int - y as c_int;
        }
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn bcmp(a: *const u8, b: *const u8, n: usize) -> c_int {
    memcmp(a, b, n)
}

// Panic is provided by the real std (panic=abort), which calls sys_abort()
// above on unwind.  Do not declare #[panic_handler] here: std already owns it.
