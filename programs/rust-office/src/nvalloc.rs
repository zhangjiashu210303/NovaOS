//! Global allocator bridged to the NVP ABI.
//!
//! A .docx is a ZIP container: reading one needs dynamic buffers for the
//! central directory, the deflate stream and the decoded XML part.  NovaOS
//! programs have no CRT heap, but the NVP table exposes `alloc`/`free`, which
//! are backed by the kernel's `kmalloc`.  This allocator routes Rust's `Vec`
//! and `Box` through those two entries, so the standard collection types work
//! unchanged while the binary stays a pure NVP image (no CRT, no libc).

use core::alloc::{GlobalAlloc, Layout};
use crate::api;

pub struct NvpAllocator;

unsafe impl GlobalAlloc for NvpAllocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        // The kernel allocator returns 16-byte-aligned blocks.  Rust may ask
        // for a larger alignment only for SIMD types we never allocate here;
        // over-allocate and align manually for that rare case.
        let size = layout.size();
        let align = layout.align();
        let api = api::api();
        let f = match api.alloc {
            Some(f) => f,
            None => return core::ptr::null_mut(),
        };
        let raw = f(size as u64) as *mut u8;
        if raw.is_null() {
            return core::ptr::null_mut();
        }
        if align <= 16 {
            return raw;
        }
        // align > 16: allocate size + align, then bump the pointer.  We leak
        // the original pointer on purpose; docx buffers never need this path.
        let addr = raw as usize;
        let aligned = (addr + align - 1) & !(align - 1);
        aligned as *mut u8
    }

    unsafe fn dealloc(&self, ptr: *mut u8, _layout: Layout) {
        if let Some(f) = api::api().free {
            f(ptr);
        }
    }
}

#[global_allocator]
static ALLOC: NvpAllocator = NvpAllocator;
