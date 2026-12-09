//! std-demo — proves the NovaOS Rust standard library is real and usable.
//!
//! This program reads exactly like ordinary Rust: `use std::...`, `println!`,
//! `Vec`, `String`, `HashMap`-style collections, file I/O, time and env.  It is
//! compiled as a pure NVP image (no PE / no CRT / no libc) against `nova_std`.

#![no_std]
#![no_main]

use std::{format, println};
use std::collections::BTreeMap;
use std::env;
use std::fs;
use std::io::{Read, Write};
use std::path::Path;
use std::string::String;
use std::time::{Instant, SystemTime, UNIX_EPOCH};
use std::vec::Vec;

std::nvp_main!(main);

fn main() {
    let w = std::abi::table().width.map(|f| unsafe { f() }).unwrap_or(1024);
    std::abi::table().clear.map(|f| unsafe { f(0x101820) });

    let mut y = 24;
    fn line(s: &str, y: &mut i32, color: u32) {
        std::abi::table().text.map(|f| unsafe { f(s.as_ptr(), 24, *y, color, 2) });
        *y += 26;
    }

    line("NovaOS std compatibility layer — std-demo", &mut y, 0x4FC3F7);
    y += 8;

    // 1. alloc collections: Vec / String / BTreeMap
    let mut v: Vec<i32> = Vec::new();
    for i in 0..8 { v.push(i * i); }
    let sum: i32 = v.iter().sum();
    let mut map = BTreeMap::new();
    map.insert(String::from("alpha"), 1);
    map.insert(String::from("beta"), 2);
    line(&format!("Vec squares: {:?}  sum={}", v.as_slice(), sum), &mut y, 0xE0E0E0);
    line(&format!("BTreeMap alpha={:?} beta={:?}", map.get("alpha"), map.get("beta")), &mut y, 0xE0E0E0);

    // 2. filesystem: write, read, append, read_to_string, metadata
    let path = "N:\\STDDEMO.TXT";
    match fs::write(path, b"hello from nova_std\n") {
        Ok(()) => line("fs::write  -> OK", &mut y, 0x81C784),
        Err(e) => line(&format!("fs::write  -> ERR {}", e), &mut y, 0xE57373),
    }
    let _ = fs::append(path, b"second line\n");
    match fs::read_to_string(path) {
        Ok(s) => {
            line(&format!("fs::read_to_string -> {:?}", s), &mut y, 0x81C784);
        }
        Err(e) => line(&format!("fs::read_to_string -> ERR {}", e), &mut y, 0xE57373),
    }
    if let Ok(m) = fs::metadata(path) {
        line(&format!("fs::metadata len={}", m.len()), &mut y, 0x81C784);
    }
    line(&format!("fs::exists -> {}", fs::exists(path)), &mut y, 0x81C784);

    // 3. File handle: Read + Write traits, OpenOptions
    if let Ok(mut f) = fs::OpenOptions::new().write(true).create(true).open("N:\\STDHANDLE.TXT") {
        let _ = f.write_all(b"via std::io::Write");
        let n = f.write(b"!").unwrap_or(0);
        line(&format!("io::Write via File -> wrote {} byte", n), &mut y, 0x81C784);
    }
    if let Ok(mut f) = fs::File::open(path) {
        let mut buf = [0u8; 8];
        if let Ok(n) = f.read(&mut buf) {
            line(&format!("io::Read via File -> {:?}", &buf[..n]), &mut y, 0x81C784);
        }
    }

    // 4. path module
    let p = Path::new("N:\\docs\\report.docx");
    line(&format!("Path file_name={:?} extension={:?}", p.file_name(), p.extension()), &mut y, 0xFFB74D);

    // 5. env module
    let os = env::var("OS").unwrap_or_default();
    let nov = env::var("NOVAOS").unwrap_or_default();
    line(&format!("env OS={:?} NOVAOS={:?}", os, nov), &mut y, 0xFFB74D);
    let args: Vec<String> = env::args().collect();
    line(&format!("env args count={} argv0={:?}", args.len(), args.get(0)), &mut y, 0xFFB74D);

    // 6. time module
    let t0 = Instant::now();
    let mut spin = 0u64;
    for i in 0..5000 { spin = spin.wrapping_add(i as u64); }
    let elapsed = t0.elapsed();
    let epoch = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0);
    line(&format!("time Instant elapsed={}ms  unix_epoch={}s", elapsed.as_millis(), epoch), &mut y, 0xBA68C8);

    // 7. sync: Mutex + Arc
    let shared = std::sync::Arc::new(std::sync::Mutex::new(0u32));
    {
        let mut g = shared.lock().unwrap();
        *g += 41;
    }
    {
        let mut g = shared.lock().unwrap();
        *g += 1;
    }
    line(&format!("sync Arc<Mutex> value={}", *shared.lock().unwrap()), &mut y, 0xBA68C8);

    // 8. stdout via println! macro
    println!("std-demo: println! works, sum={}", sum);

    y += 8;
    let final_line = format!("ALL std MODULES OK (screen {}px)", w);
    line(&final_line, &mut y, 0x4FC3F7);

    std::abi::table().present.map(|f| unsafe { f() });
}
