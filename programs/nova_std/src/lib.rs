//! # nova_std — NovaOS native Rust standard library
//!
//! This crate is deliberately named `std`.  A NovaOS program declares
//!
//! ```toml
//! std = { package = "nova_std", path = "../nova_std" }
//! ```
//!
//! and then writes *ordinary Rust*: `use std::fs; println!(...); Vec::new()`.
//! It is a real `no_std` crate built for `x86_64-unknown-none`; there is no PE,
//! no CRT, no Win32 and no Windows compatibility layer anywhere on the path.
//! Every OS capability is routed through the NVP ABI table passed to the
//! entry point.
//!
//! The API surface mirrors `std` so large codebases (WordCraft-class) can be
//! ported by resetting the UI, not by rewriting their data/model layer.

#![no_std]
#![allow(dead_code)]
#![allow(clippy::all)]

extern crate alloc;

// --- OS-backed modules -----------------------------------------------------
pub mod abi;
pub mod io;
pub mod fs;
pub mod path;
pub mod time;
pub mod env;
pub mod process;
pub mod thread;
pub mod sync;
pub mod net;
pub mod ffi;
pub mod error;

// --- core / alloc re-exports: the "pure" half of the standard library ------
// These need no OS support and are the exact upstream implementations.
pub use core::{
    array, ascii, cell, char, clone, cmp, convert, default, fmt, hash,
    iter, marker, mem, num, ops, option, result, slice, str,
};
pub use core::primitive;
pub use alloc::boxed;
pub use alloc::collections;
pub use alloc::rc;
pub use alloc::string;
pub use alloc::vec;

/// `std::borrow` = core::borrow (Borrow/BorrowMut) + alloc::borrow (Cow/ToOwned).
pub mod borrow {
    pub use core::borrow::{Borrow, BorrowMut};
    pub use alloc::borrow::{Cow, ToOwned};
}

// Frequently used root types, matching `std` prelude expectations.
pub use alloc::borrow::{Cow, ToOwned};
pub use alloc::boxed::Box;
pub use alloc::format;
pub use alloc::rc::Rc;
pub use alloc::string::{String, ToString};
pub use alloc::sync::Weak;
pub use alloc::vec::Vec;
pub use core::cmp::{Eq, Ord, Ordering, PartialEq, PartialOrd};
pub use core::clone::Clone;
pub use core::convert::{AsMut, AsRef, From, Into};
pub use core::default::Default;
pub use core::fmt::Debug;
pub use core::iter::{Extend, IntoIterator, Iterator};
pub use core::marker::{Copy, Send, Sized, Sync};
pub use core::ops::Drop;
pub use core::option::Option::{self, None, Some};
pub use core::result::Result::{self, Err, Ok};

/// The `std` prelude — everything Rust programs get implicitly.
pub mod prelude {
    pub mod v1 {
        pub use crate::{
            Box, String, ToOwned, ToString, Vec,
            Clone, Copy, Debug, Default, Drop, Eq, Ord, PartialEq, PartialOrd,
            AsRef, AsMut, From, Into, Iterator, IntoIterator, Extend,
            Option::{self, Some, None},
            Result::{self, Ok, Err},
        };
        pub use core::marker::Send;
        pub use core::marker::Sync;
        pub use core::ops::Fn;
        pub use core::ops::FnMut;
        pub use core::ops::FnOnce;
    }
}
// Make `use std::prelude::v1::*` work, and also re-export the common names at
// the crate root so programs that rely on the implicit std prelude compile.
pub use prelude::v1::*;

// --- Printing macros --------------------------------------------------------
#[macro_export]
macro_rules! print {
    ($($arg:tt)*) => {{ $crate::io::_print(format_args!($($arg)*)); }};
}

#[macro_export]
macro_rules! println {
    () => {{ $crate::io::_print(format_args!("\n")); }};
    ($($arg:tt)*) => {{ $crate::io::_print(format_args!($($arg)*)); $crate::io::_print(format_args!("\n")); }};
}

#[macro_export]
macro_rules! eprint {
    ($($arg:tt)*) => {{ $crate::io::_eprint(format_args!($($arg)*)); }};
}

#[macro_export]
macro_rules! eprintln {
    () => {{ $crate::io::_eprint(format_args!("\n")); }};
    ($($arg:tt)*) => {{ $crate::io::_eprint(format_args!($($arg)*)); $crate::io::_eprint(format_args!("\n")); }};
}

#[macro_export]
macro_rules! dbg {
    () => { $crate::eprintln!("[{}:{}]", file!(), line!()) };
    ($val:expr $(,)?) => {
        match $val {
            tmp => {
                $crate::eprintln!("[{}:{}] {} = {:#?}", file!(), line!(), stringify!($val), &tmp);
                tmp
            }
        }
    };
}

// --- Global allocator: bridges Rust's Vec/String/Box to NVP alloc/free -----
struct NvpAllocator;
unsafe impl alloc::alloc::GlobalAlloc for NvpAllocator {
    unsafe fn alloc(&self, layout: core::alloc::Layout) -> *mut u8 {
        abi::raw_alloc(layout.size(), layout.align())
    }
    unsafe fn dealloc(&self, ptr: *mut u8, layout: core::alloc::Layout) {
        abi::raw_free(ptr, layout.align())
    }
    unsafe fn realloc(&self, ptr: *mut u8, layout: core::alloc::Layout, new_size: usize) -> *mut u8 {
        let new_layout = core::alloc::Layout::from_size_align_unchecked(new_size, layout.align());
        let new_ptr = abi::raw_alloc(new_size, layout.align());
        if !new_ptr.is_null() {
            core::ptr::copy_nonoverlapping(ptr, new_ptr, layout.size().min(new_size));
            abi::raw_free(ptr, layout.align());
        }
        let _ = new_layout;
        new_ptr
    }
}

#[global_allocator]
static ALLOCATOR: NvpAllocator = NvpAllocator;

// --- Panic handler ----------------------------------------------------------
#[panic_handler]
fn panic(info: &core::panic::PanicInfo) -> ! {
    let msg = info.message();
    io::_eprint(format_args!("panic: {}\n", msg));
    process::abort()
}

/// Entry macro.  Generates the `nvp_main` symbol the loader calls, stores the
/// ABI table pointer, then hands control to a normal Rust `fn main()`.
///
/// Usage:
/// ```ignore
/// std::nvp_main!(main);
/// fn main() { println!("hello"); }
/// ```
#[macro_export]
macro_rules! nvp_main {
    ($user_main:path) => {
        #[no_mangle]
        #[link_section = ".text.nvp_main"]
        pub extern "win64" fn nvp_main(api: *const $crate::abi::NvpApi) {
            unsafe { $crate::abi::init(api); }
            $user_main();
            // End through the ABI instead of returning.  Returning from a
            // Rust extern "win64" function can run compiler-generated unwind
            // trailer code that the NVP loader's longjmp recovery does not
            // expect; exiting explicitly is the documented contract.
            $crate::process::exit(0);
        }
    };
}
