//! Minimal probe: does thread_local! work under NVP v5 TLS?
#![no_std]
#![no_main]
extern crate alloc;
extern crate std;

use core::cell::Cell;

#[global_allocator]
static ALLOC: std::alloc::System = std::alloc::System;

std::thread_local! {
    static COUNTER: Cell<u64> = const { Cell::new(0) };
    static VEC: std::cell::RefCell<alloc::vec::Vec<u64>> =
        const { std::cell::RefCell::new(alloc::vec::Vec::new()) };
}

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

#[unsafe(no_mangle)]
pub extern "win64" fn nvp_user_entry(api: *const nvp_sys::NvpApi) -> ! {
    unsafe {
        if let Some(f) = (*api).print { f(b"TLS-TEST: entry\n\0".as_ptr()); }
    }
    say("TLS-TEST: reading COUNTER\n");
    let a = COUNTER.get();
    COUNTER.set(a + 1);
    let b = COUNTER.get();
    say("TLS-TEST: COUNTER ok\n");
    say("TLS-TEST: pushing VEC\n");
    VEC.with(|v| v.borrow_mut().push(42));
    let n = VEC.with(|v| v.borrow().len());
    say("TLS-TEST: VEC ok\n");
    // Format the numbers through alloc to prove heap works after TLS.
    let msg = alloc::format!("TLS-TEST: a={} b={} veclen={}\n", a, b, n);
    say(&msg);
    unsafe { (*api).exit.unwrap()(0); }
    loop {}
}
