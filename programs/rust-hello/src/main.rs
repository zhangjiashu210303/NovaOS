#![no_std]
#![no_main]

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
}

const _: () = assert!(core::mem::size_of::<NvpApi>() == 160);

static mut API: *const NvpApi = core::ptr::null();

fn say(s: &[u8]) {
    let mut buf = [0u8; 96];
    let n = s.len().min(95);
    buf[..n].copy_from_slice(&s[..n]);
    buf[n] = 0;
    unsafe {
        if let Some(f) = (*API).print {
            f(buf.as_ptr());
        }
    }
}

#[no_mangle]
pub extern "win64" fn nvp_main(api: *const NvpApi) -> ! {
    unsafe { API = api };
    say(b"hello from rust: NVP image, no PE, no Win32\n");
    unsafe {
        let a = &*api;
        if let Some(f) = a.print_int { f(core::mem::size_of::<NvpApi>() as i64) }
        say(b" bytes ABI, version=\n");
        if let Some(f) = a.print_int { f(a.version as i64) }
        say(b"\n");
        if let Some(c) = a.color { let bg = c(12, 16, 24); if let Some(cl) = a.clear { cl(bg) } }
        if let Some(t) = a.text {
            let s = b"Rust RENDERED THIS TEXT THROUGH api->text\0";
            t(s.as_ptr(), 120, 160, 0x00FFD479, 2);
            let s2 = b"scale 1: NVP v2 ABI, 19 entry points\0";
            t(s2.as_ptr(), 120, 220, 0x00E8ECF2, 1);
            if let Some(p) = a.present { p() }
        }
        if let Some(sl) = a.sleep { sl(1200) }
    }
    say(b"calling api->exit(0)\n");
    unsafe {
        if let Some(f) = (*API).exit {
            f(0);
        }
    }
    loop {}
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    unsafe {
        if let Some(f) = (*API).exit {
            f(101);
        }
    }
    loop {}
}
