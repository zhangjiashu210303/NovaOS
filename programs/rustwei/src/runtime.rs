#![allow(dead_code)]
#![allow(non_snake_case)]
//! Shared no_std runtime for NovaOS Rust applications.
//! Included via `#[path = "..."] mod runtime;` so each app links the panic
//! handler, personality and memory intrinsics exactly once.

use core::panic::PanicInfo;

extern "C" {
    fn nova_print(s: *const u8);
    fn nova_exit(code: i32) -> !;
}

pub fn print(s: &str) {
    let bytes = s.as_bytes();
    let mut buf = [0u8; 128];
    let mut n = 0usize;
    for &b in bytes {
        if b == 0 || n + 1 >= buf.len() {
            buf[n] = 0;
            unsafe { nova_print(buf.as_ptr()) };
            n = 0;
            if b == 0 { continue; }
        }
        buf[n] = b;
        n += 1;
    }
    if n > 0 {
        buf[n] = 0;
        unsafe { nova_print(buf.as_ptr()) };
    }
}

/// Format an unsigned integer into `buf`, returning the NUL-terminated string.
pub fn itoa(v: usize, buf: &mut [u8]) -> &[u8] {
    let mut digits = [0u8; 20];
    let mut n = 0usize;
    let mut x = v;
    if x == 0 { digits[n] = b'0'; n += 1; }
    while x > 0 { digits[n] = b'0' + (x % 10) as u8; x /= 10; n += 1; }
    let outn = n.min(buf.len().saturating_sub(1));
    for i in 0..outn { buf[i] = digits[n - 1 - i]; }
    buf[outn] = 0;
    &buf[..outn]
}

pub fn print_u64(mut v: u64) {
    let mut digits = [0u8; 20];
    let mut n = 0usize;
    if v == 0 { print("0"); return; }
    while v > 0 {
        digits[n] = b'0' + (v % 10) as u8;
        v /= 10;
        n += 1;
    }
    let mut out = [0u8; 21];
    for i in 0..n { out[i] = digits[n - 1 - i]; }
    out[n] = 0;
    unsafe { nova_print(out.as_ptr()) };
}

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    print("app: panic!\n");
    unsafe { nova_exit(1) }
}

#[no_mangle]
pub extern "C" fn rust_eh_personality() {}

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
        if x != y { return x as i32 - y as i32; }
        i += 1;
    }
    0
}

#[no_mangle]
pub unsafe extern "C" fn __chkstk() {}

// MSVC's floating-point support references this symbol.  The office engine
// uses f32 for point sizes / margins, so define it for all freestanding apps.
#[no_mangle]
pub static _fltused: i32 = 0;
