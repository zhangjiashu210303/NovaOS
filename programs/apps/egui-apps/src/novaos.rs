//! NovaOS 原生 ABI 绑定（仅 x86_64-pc-windows-msvc PE 目标）。
//! 符号由内核 PE loader 按名字解析，见 NovaOS/kernel/pe.cpp 的 kApi 表。

#![allow(dead_code, non_snake_case)]

pub type DrawFn = unsafe extern "C" fn(i32);
pub type KeyFn = unsafe extern "C" fn(i32, i32);
pub type MouseFn = unsafe extern "C" fn(i32, i32, i32, i32);

extern "C" {
    pub fn nova_print(s: *const u8);
    pub fn nova_ticks() -> u32;
    pub fn nova_proc_count() -> u32;
    pub fn nova_proc_info(index: u32, out: *mut ProcInfo) -> i32;
    pub fn nova_sys_info(out: *mut SysInfo);
    pub fn nova_width() -> u32;
    pub fn nova_height() -> u32;
    pub fn nova_alloc(size: u64) -> *mut core::ffi::c_void;
    pub fn nova_exit(code: i32) -> !;

    pub fn nova_color(r: u8, g: u8, b: u8) -> u32;
    pub fn nova_window_create(title: *const u8, x: i32, y: i32, w: i32, h: i32) -> i32;
    pub fn nova_window_present(id: i32);
    pub fn nova_window_blit(id: i32, pixels: *const u32, x: i32, y: i32, w: i32, h: i32);
    pub fn nova_app_callbacks(
        id: i32,
        draw: Option<DrawFn>,
        key: Option<KeyFn>,
        mouse: Option<MouseFn>,
    ) -> i32;
}

#[repr(C)]
pub struct ProcInfo {
    pub id: u64,
    pub slices: u64,
    pub name: [u8; 32],
    pub alive: u32,
    pub reserved: u32,
}

#[repr(C)]
pub struct SysInfo {
    pub ticks: u32,
    pub proc_count: u32,
    pub mem_total_mb: u32,
    pub heap_used_kb: u32,
    pub heap_cap_kb: u32,
    pub reserved: [u32; 3],
}

pub fn cstr(s: &str) -> Vec<u8> {
    let mut v = s.as_bytes().to_vec();
    v.push(0);
    v
}

pub fn log(s: &str) {
    let c = cstr(s);
    unsafe { nova_print(c.as_ptr()) };
}
