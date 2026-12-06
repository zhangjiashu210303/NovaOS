//! rustwei - a freestanding Rust program for NovaOS.
//!
//! Built as a `staticlib` for `x86_64-pc-windows-msvc` with no std and no CRT,
//! then linked by MSVC `link` against the NovaOS import table.  The kernel PE
//! loader maps it, applies relocations and resolves the `nova_*` imports just
//! like any other NovaOS program.

#![no_std]
#![no_builtins]
#![allow(non_snake_case)]

use core::panic::PanicInfo;

mod sdk;

// ---------------------------------------------------------------------------
// NovaOS native API (see programs/novaos_rust.h)
// ---------------------------------------------------------------------------
extern "C" {
    fn nova_print(s: *const u8);
    fn nova_print_int(v: i64);
    fn nova_ticks() -> u32;
    fn nova_alloc(size: u64) -> *mut u8;
    fn nova_width() -> u32;
    fn nova_height() -> u32;
    fn nova_beep(hz: u32);
    fn nova_exit(code: i32) -> !;
}

fn print(s: &str) {
    // NovaOS expects NUL-terminated strings; &str is not guaranteed to be.
    // Split into chunks copied to a small stack buffer.
    let bytes = s.as_bytes();
    let mut buf = [0u8; 128];
    let mut n = 0usize;
    for &b in bytes {
        if b == 0 || n + 1 >= buf.len() {
            buf[n] = 0;
            unsafe { nova_print(buf.as_ptr()) };
            n = 0;
            if b == 0 {
                continue;
            }
        }
        buf[n] = b;
        n += 1;
    }
    if n > 0 {
        buf[n] = 0;
        unsafe { nova_print(buf.as_ptr()) };
    }
}

fn print_u64(mut v: u64) {
    let mut digits = [0u8; 20];
    let mut n = 0usize;
    if v == 0 {
        print("0");
        return;
    }
    while v > 0 {
        digits[n] = b'0' + (v % 10) as u8;
        v /= 10;
        n += 1;
    }
    let mut out = [0u8; 21];
    for i in 0..n {
        out[i] = digits[n - 1 - i];
    }
    out[n] = 0;
    unsafe { nova_print(out.as_ptr()) };
}

// ---------------------------------------------------------------------------
// Rust runtime bits required by no_std
// ---------------------------------------------------------------------------
#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    print("rustwei: panic!\n");
    unsafe { nova_exit(1) }
}

#[no_mangle]
pub extern "C" fn rust_eh_personality() {}

// Memory intrinsics that libcore/compiler_builtins may reference.  Kept simple
// and volatile so the compiler cannot turn them back into calls to themselves.
#[no_mangle]
pub unsafe extern "C" fn memcpy(dst: *mut u8, src: *const u8, n: usize) -> *mut u8 {
    let mut i = 0;
    while i < n {
        core::ptr::write_volatile(dst.add(i), core::ptr::read_volatile(src.add(i)));
        i += 1;
    }
    dst
}

#[no_mangle]
pub unsafe extern "C" fn memmove(dst: *mut u8, src: *const u8, n: usize) -> *mut u8 {
    if (dst as usize) < (src as usize) {
        let mut i = 0;
        while i < n {
            core::ptr::write_volatile(dst.add(i), core::ptr::read_volatile(src.add(i)));
            i += 1;
        }
    } else {
        let mut i = n;
        while i > 0 {
            i -= 1;
            core::ptr::write_volatile(dst.add(i), core::ptr::read_volatile(src.add(i)));
        }
    }
    dst
}

#[no_mangle]
pub unsafe extern "C" fn memset(dst: *mut u8, c: i32, n: usize) -> *mut u8 {
    let mut i = 0;
    while i < n {
        core::ptr::write_volatile(dst.add(i), c as u8);
        i += 1;
    }
    dst
}

#[no_mangle]
pub unsafe extern "C" fn memcmp(a: *const u8, b: *const u8, n: usize) -> i32 {
    let mut i = 0;
    while i < n {
        let x = core::ptr::read_volatile(a.add(i));
        let y = core::ptr::read_volatile(b.add(i));
        if x != y {
            return x as i32 - y as i32;
        }
        i += 1;
    }
    0
}

// Stack probe stub.  These programs use tiny frames, so an empty probe is safe.
#[no_mangle]
pub unsafe extern "C" fn __chkstk() {}

// ---------------------------------------------------------------------------
// Program entry point (the PE loader jumps here)
// ---------------------------------------------------------------------------
#[no_mangle]
pub extern "C" fn nova_start() -> ! {
    print("RUSTWEI.EXE: a real Rust program running under NovaOS\n");
    print("compiled with rustc, no_std, no CRT, linked as a PE32+\n\n");

    print("  ticks since boot : ");
    print_u64(unsafe { nova_ticks() } as u64);
    print("\n");

    print("  framebuffer      : ");
    print_u64(unsafe { nova_width() } as u64);
    print(" x ");
    print_u64(unsafe { nova_height() } as u64);
    print("\n");

    let block = unsafe { nova_alloc(64) };
    print("  nova_alloc(64)   : ");
    print_u64(block as u64);
    print("\n\n");

    print("  squares from Rust:");
    let mut i = 1u64;
    while i <= 8 {
        print(" ");
        print_u64(i * i);
        i += 1;
    }
    print("\n\n");

    // -----------------------------------------------------------------------
    // Application SDK demo: create a window from Rust and draw into it.
    // The shell composites the surface every frame, so it stays visible even
    // after this program exits.
    // -----------------------------------------------------------------------
    print("Creating a window with nova_window_create...\n");
    if let Some(win) = sdk::Window::new("Rust SDK demo", 260, 170, 520, 340) {
        let bg = sdk::color(16, 22, 34);
        let accent = sdk::color(70, 200, 235);
        let warm = sdk::color(240, 170, 80);
        let panel = sdk::color(26, 38, 56);

        win.fill(0, 0, win.width() as i32, win.height() as i32, bg);
        win.roundrect(16, 16, win.width() as i32 - 32, 56, 8, panel);
        win.text("NOVAOS RUST SDK", 30, 28, accent);

        // Simple line chart drawn entirely with SDK primitives.
        win.rect(16, 88, win.width() as i32 - 32, 190, accent);
        let mut i = 0;
        while i < 12 {
            let x = 30 + i * 40;
            let y = 250 - (i * i * 3) / 8;
            if i > 0 {
                let px = 30 + (i - 1) * 40;
                let py = 250 - ((i - 1) * (i - 1) * 3) / 8;
                win.line(px, py, x, y, warm);
            }
            win.roundrect(x - 4, y - 4, 8, 8, 4, accent);
            i += 1;
        }
        win.text("nova_window_* drawing API", 30, 292, sdk::color(200, 220, 240));
        win.present();
        print("Window created and drawn (520x340).\n");
        // Intentionally leak the handle: the window manager owns the surface
        // and keeps it on screen after this program returns.
        core::mem::forget(win);
    } else {
        print("Window creation failed (no free slots).\n");
    }

    print("\nCalling nova_exit(0)...\n");
    unsafe { nova_beep(880) };
    unsafe { nova_exit(0) }
}
