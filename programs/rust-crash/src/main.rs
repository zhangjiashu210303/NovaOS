//! Fault injector for the NVP isolation test.
//!
//! One crate, five faults, selected at build time so the image stays tiny and
//! the loader sees five independent programs.  Each of them must be contained
//! by the kernel: the fault is reported, the program is torn down, and the
//! shell keeps running.

#![no_std]
#![no_main]
#![allow(static_mut_refs)]

mod api;


#[no_mangle]
pub extern "win64" fn nvp_main(api_ptr: *const api::NvpApi) -> ! {
    unsafe { api::API = api_ptr };
    api::print(b"crash: about to fault -> ");

    #[cfg(feature = "null")]
    {
        api::print(b"null write\n");
        unsafe {
            let p = 0x40 as *mut u64;
            core::ptr::write_volatile(p, 0xDEADBEEF);
        }
    }

    #[cfg(feature = "div0")]
    {
        api::print(b"divide by zero\n");
        // Real #DE: Rust would otherwise panic before the hardware ever sees a
        // divide error, and a panic is not what this test wants to prove.
        unsafe {
            core::arch::asm!("xor edx, edx", "xor ecx, ecx", "mov eax, 1",
                             "div ecx", options(nostack));
        }
    }

    #[cfg(feature = "ud2")]
    {
        api::print(b"invalid opcode\n");
        unsafe { core::arch::asm!("ud2", options(nostack, nomem)) };
    }

    #[cfg(feature = "stack")]
    {
        api::print(b"stack overflow\n");
        // Walk down the stack in 4 KiB steps, writing as we go: the first
        // store that lands beyond the guard page faults, which is exactly the
        // failure a runaway recursion produces.
        unsafe {
            for _ in 0..4096 {
                core::arch::asm!("sub rsp, 4096", "mov qword ptr [rsp], 0");
            }
        }
    }

    #[cfg(feature = "gp")]
    {
        api::print(b"system descriptor load\n");
        // Selector 0x18 is slot 3 of the kernel GDT: the 64-bit TSS.  Its
        // descriptor has S=0 (system), and a system descriptor may never be
        // loaded into a data segment register, so `mov ds, ax` raises #GP(0x18)
        // on every x86-64 implementation.  Unlike a reserved-MSR write -- which
        // some hypervisors silently ignore -- this fault is architectural.
        unsafe {
            core::arch::asm!("mov ax, 0x18", "mov ds, ax", options(nostack, nomem));
        }
    }

    #[cfg(not(any(feature = "null", feature = "div0", feature = "ud2",
                  feature = "stack", feature = "gp")))]
    api::print(b"nothing to do\n");

    api::print(b"crash: survived the fault (isolation failed)\n");
    api::exit(0)
}

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    api::print(b"crash: rust panic\n");
    api::exit(102)
}
