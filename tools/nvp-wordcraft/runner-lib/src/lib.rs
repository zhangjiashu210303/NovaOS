//! NVL standard library demo — "wcstdlib".
//!
//! A shared library in NovaOS's NVL format (EXE + DLL model).  It owns its own
//! Rust `std`/allocator and exposes functions tagged by the `wc_` prefix.  The
//! `mknvl.py` packer scans the ELF symbol table for these and builds the export
//! table, so no hand-maintained table lives in source.  The loading EXE reaches
//! them only via `api->load_lib` / `api->get_export`.
//!
//! Every export uses the Microsoft x64 ABI and takes `NvpApi*` first, so the
//! library uses the SAME kernel service table as the EXE (no duplicate state).
#![no_std]
#![no_main]
extern crate alloc;
extern crate std;

use core::sync::atomic::{AtomicU64, Ordering};

#[global_allocator]
static ALLOC: std::alloc::System = std::alloc::System;

/// Minimal front of NvpApi (size/version/print) — must match kernel/nvp.h.
#[repr(C)]
struct ApiHead {
    size: u32,
    version: u32,
    print: Option<unsafe extern "win64" fn(*const u8)>,
}

unsafe fn say(api: *const ApiHead, s: &str) {
    if let Some(f) = (*api).print {
        let mut b = [0u8; 256];
        let n = core::cmp::min(s.len(), b.len() - 1);
        b[..n].copy_from_slice(&s.as_bytes()[..n]);
        b[n] = 0;
        f(b.as_ptr());
    }
}

/// Publish the shared NvpApi into nvp-sys so the library's own `sys_*` symbols
/// (allocator, time, etc.) resolve.  NVL libs are not entered via nvp_start.
#[inline]
unsafe fn bind(api: *const ApiHead) {
    nvp_sys::set_table(api as *const nvp_sys::NvpApi);
}

static COUNTER: AtomicU64 = AtomicU64::new(0);

#[no_mangle]
pub unsafe extern "win64" fn wc_hello(api: *const ApiHead) {
    bind(api);
    say(api, "WCLIB: hello from NVL shared library\n");
}

#[no_mangle]
pub unsafe extern "win64" fn wc_add(api: *const ApiHead, a: i64, b: i64) -> i64 {
    bind(api);
    a + b
}

#[no_mangle]
pub unsafe extern "win64" fn wc_bump(api: *const ApiHead) -> u64 {
    bind(api);
    COUNTER.fetch_add(1, Ordering::SeqCst) + 1
}

#[no_mangle]
pub unsafe extern "win64" fn wc_alloc_test(api: *const ApiHead, n: u64) -> u64 {
    bind(api);
    // Prove the library owns a working Rust allocator by actually allocating.
    let v = alloc::vec![0u8; n as usize];
    let len = v.len() as u64;
    drop(v);
    say(api, "WCLIB: library-side alloc+free ok\n");
    len
}

// nvp_start (from nvp-sys) references nvp_user_entry, which is entry-reachable.
// Use it to force-reference every export so section GC keeps them in the image
// (the loader resolves them by symbol name at runtime, so nothing calls them
// statically).  We link real std, which already provides the panic handler.
#[unsafe(no_mangle)]
pub extern "win64" fn nvp_user_entry(_api: *const nvp_sys::NvpApi) -> ! {
    let keep: [*const u8; 4] = [
        wc_hello as *const u8,
        wc_add as *const u8,
        wc_bump as *const u8,
        wc_alloc_test as *const u8,
    ];
    core::hint::black_box(keep);
    loop { core::hint::spin_loop() }
}
