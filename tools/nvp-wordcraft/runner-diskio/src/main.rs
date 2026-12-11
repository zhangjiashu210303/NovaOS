//! NVP disk-I/O proof: use the NvpApi ABI to read files from several real,
//! differently-formatted volumes (NTFS, FAT32, ISO9660) and write+readback a
//! file.  This proves user-mode NVP programs do real disk I/O.
//! Links against build-std std (for runtime_entry), with nvp-sys bridging all
//! sys_* calls back to the NVP ABI.
#![no_std]
#![no_main]

extern crate std;

fn say(s: &str) {
    unsafe {
        if let Some(f) = nvp_sys::table().print {
            let mut b = [0u8; 512];
            let n = core::cmp::min(s.len(), b.len() - 1);
            b[..n].copy_from_slice(&s.as_bytes()[..n]);
            b[n] = 0;
            f(b.as_ptr());
        }
    }
}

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
    b[p] = b'\n'; p += 1; b[p] = 0;
    unsafe { if let Some(f) = nvp_sys::table().print { f(b.as_ptr()); } }
}

fn cstr(s: &str) -> [u8; 64] {
    let mut b = [0u8; 64];
    let n = core::cmp::min(s.len(), b.len() - 1);
    b[..n].copy_from_slice(&s.as_bytes()[..n]);
    b
}

// Read a volume-qualified path through the ABI and print what came back.
fn try_read(path: &str, buf: &mut [u8]) -> bool {
    let p = cstr(path);
    let read_file = match nvp_sys::table().read_file {
        Some(f) => f, None => return false,
    };
    for b in buf.iter_mut() { *b = 0; }
    let n = unsafe { read_file(p.as_ptr(), buf.as_mut_ptr(), (buf.len() - 1) as u64) };
    if n <= 0 {
        say_int("DISKIO: read FAILED", n as i64);
        return false;
    }
    say_int("DISKIO: read bytes", n as i64);
    // Contents are printed by the caller (kernel print needs NUL).
    return true;
}

// nvp_start (nvp-sys) calls hermit runtime_entry, which initializes args/ENV
// and then calls this `main`.  Fetch the saved API pointer from nvp-sys.
#[unsafe(no_mangle)]
pub extern "C" fn main(_argc: isize, _argv: *const *const i8) -> i32 {
    say("DISKIO: NovaOS real disk I/O via NvpApi\n");

    let api = nvp_sys::nvp_api_ptr();
    let a = unsafe { &*api };

    // 1) NTFS read: E:\HELLO.TXT
    let mut buf = [0u8; 512];
    if try_read("E:\\HELLO.TXT", &mut buf) { say("DISKIO NTFS> "); print_c(&buf); }
    // 2) FAT32 read: D:\HELLO.TXT
    if try_read("D:\\HELLO.TXT", &mut buf) { say("DISKIO FAT32> "); print_c(&buf); }
    // 3) ISO9660 read: Z:\README.TXT
    if try_read("Z:\\README.TXT", &mut buf) { say("DISKIO ISO> "); print_c(&buf); }

    // 4) file_size ABI on a real file
    if let Some(f) = a.file_size {
        let p = cstr("E:\\WRITETEST.TXT");
        say_int("DISKIO: NTFS WRITETEST.TXT size", unsafe { f(p.as_ptr()) });
    }

    // 5) write_file ABI: write to RAM drive then read back
    if let (Some(w), Some(r)) = (a.write_file, a.read_file) {
        let p = cstr("N:\\NVPWRITE.TXT");
        let payload = b"written by NVP through NvpApi write_file";
        let rc = unsafe { w(p.as_ptr(), payload.as_ptr(), payload.len() as u64, false) };
        say_int("DISKIO: write_file rc", rc as i64);
        let mut rb = [0u8; 128];
        let n = unsafe { r(p.as_ptr(), rb.as_mut_ptr(), 127) };
        say_int("DISKIO: write readback bytes", n as i64);
        if n > 0 { say("DISKIO WRITE> "); print_c(&rb); }
    }

    // 6) read_dir ABI on RAM drive
    if let Some(rd) = a.read_dir {
        let p = cstr("N:\\");
        let mut db = [0u8; 256];
        let n = unsafe { rd(p.as_ptr(), db.as_mut_ptr(), 255) };
        say_int("DISKIO: read_dir entries", n as i64);
    }

    say("DISKIO: ALL TESTS DONE\n");
    0
}

fn print_c(buf: &[u8]) {
    let mut s = [0u8; 520];
    let n = core::cmp::min(buf.len(), 511);
    s[..n].copy_from_slice(&buf[..n]);
    // Drop trailing newlines of source, we add our own via next print.
    let mut e = n;
    while e > 0 && (s[e - 1] == b'\n' || s[e - 1] == 0) { e -= 1; }
    s[e] = b'\n'; s[e + 1] = 0;
    unsafe { if let Some(f) = nvp_sys::table().print { f(s.as_ptr()); } }
}

fn finish(api: *const nvp_sys::NvpApi, code: i32) -> ! {
    unsafe { if let Some(f) = (*api).exit { f(code) } }
    loop { core::hint::spin_loop() }
}
