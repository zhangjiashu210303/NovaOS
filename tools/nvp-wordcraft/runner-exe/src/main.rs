//! Thin NVP client that loads the NVL shared library at runtime.
//!
//! The "EXE" half of NovaOS's EXE + DLL model.  It contains NO library code and
//! NO std/alloc — it only talks to the kernel through NvpApi and reaches the
//! library through ABI v5: load_lib / get_export / indirect call.  All
//! WordCraft-class logic lives in the library and can be rebuilt independently.
#![no_std]
#![no_main]

fn say(s: &str) {
    unsafe {
        if let Some(f) = nvp_sys::table().print {
            let mut b = [0u8; 256];
            let n = core::cmp::min(s.len(), b.len() - 1);
            b[..n].copy_from_slice(&s.as_bytes()[..n]);
            b[n] = 0;
            f(b.as_ptr());
        }
    }
}

fn cstr(s: &str) -> [u8; 32] {
    let mut b = [0u8; 32];
    let n = core::cmp::min(s.len(), b.len() - 1);
    b[..n].copy_from_slice(&s.as_bytes()[..n]);
    b
}

/// Tiny stack-only integer formatter (no alloc, no fmt machinery).
fn say_int(prefix: &str, v: i64) {
    let mut b = [0u8; 256];
    let mut p = 0usize;
    for &c in prefix.as_bytes() { b[p] = c; p += 1; }
    let neg = v < 0;
    let mut mag = if neg { -(v as i128) } else { v as i128 } as u64;
    let mut tmp = [0u8; 20];
    let mut t = 0usize;
    if mag == 0 { tmp[t] = b'0'; t += 1; }
    while mag > 0 { tmp[t] = b'0' + (mag % 10) as u8; mag /= 10; t += 1; }
    if neg { b[p] = b'-'; p += 1; }
    while t > 0 { t -= 1; b[p] = tmp[t]; p += 1; }
    b[p] = b'\n'; p += 1;
    b[p] = 0;
    unsafe {
        if let Some(f) = nvp_sys::table().print { f(b.as_ptr()); }
    }
}

#[unsafe(no_mangle)]
pub extern "win64" fn nvp_user_entry(api: *const nvp_sys::NvpApi) -> ! {
    say("EXE: thin client starting\n");

    let a = unsafe { &*api };
    let load_lib = match a.load_lib {
        Some(f) => f,
        None => { say("EXE: kernel lacks ABI v5 load_lib\n"); finish(api, 1); }
    };
    let get_export = match a.get_export {
        Some(f) => f,
        None => { say("EXE: kernel lacks ABI v5 get_export\n"); finish(api, 1); }
    };

    let path = cstr("WCLIB.NVL");
    let handle = unsafe { load_lib(path.as_ptr()) };
    if handle <= 0 {
        say_int("EXE: load_lib failed, code", handle as i64);
        finish(api, 2);
    }
    say_int("EXE: library loaded, handle", handle as i64);

    // wc_hello(api)
    let n = cstr("wc_hello");
    let p = unsafe { get_export(handle, n.as_ptr()) };
    if p.is_null() { say("EXE: wc_hello missing\n"); finish(api, 3); }
    unsafe {
        let f: unsafe extern "win64" fn(*const nvp_sys::NvpApi) = core::mem::transmute(p);
        f(api);
    }

    // wc_add(api, 123, 456) -> 579
    let n = cstr("wc_add");
    let p = unsafe { get_export(handle, n.as_ptr()) };
    if p.is_null() { say("EXE: wc_add missing\n"); finish(api, 3); }
    let sum = unsafe {
        let f: unsafe extern "win64" fn(*const nvp_sys::NvpApi, i64, i64) -> i64 =
            core::mem::transmute(p);
        f(api, 123, 456)
    };
    say_int("EXE: wc_add(123,456) =", sum);

    // wc_bump twice -> library keeps private static state across calls.
    let n = cstr("wc_bump");
    let p = unsafe { get_export(handle, n.as_ptr()) };
    if !p.is_null() {
        let f: unsafe extern "win64" fn(*const nvp_sys::NvpApi) -> u64 =
            unsafe { core::mem::transmute(p) };
        say_int("EXE: wc_bump =", unsafe { f(api) } as i64);
        say_int("EXE: wc_bump =", unsafe { f(api) } as i64);
    }

    // wc_alloc_test: prove library-side Rust allocator works.
    let n = cstr("wc_alloc_test");
    let p = unsafe { get_export(handle, n.as_ptr()) };
    if !p.is_null() {
        let f: unsafe extern "win64" fn(*const nvp_sys::NvpApi, u64) -> u64 =
            unsafe { core::mem::transmute(p) };
        let len = unsafe { f(api, 4096) };
        say_int("EXE: library alloc len =", len as i64);
    }

    say("EXE: all library calls OK\n");
    finish(api, 0);
}

fn finish(api: *const nvp_sys::NvpApi, code: i32) -> ! {
    unsafe { if let Some(f) = (*api).exit { f(code) } }
    loop { core::hint::spin_loop() }
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    loop { core::hint::spin_loop() }
}
