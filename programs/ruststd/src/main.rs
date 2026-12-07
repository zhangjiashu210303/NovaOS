//! A normal, dynamically linked Rust std program running on NovaOS.
//!
//! It exercises the Win32/UCRT compatibility layer: native TLS, command
//! line, environment, threads, synchronization, and the writable N: drive.

use std::cell::RefCell;
use std::env;
use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::sync::{Arc, Condvar, Mutex, Once};
use std::thread;
use std::time::Instant;

thread_local! {
    static COUNTER: RefCell<u32> = const { RefCell::new(40) };
}

static INIT: Once = Once::new();
static mut INIT_CALLS: u32 = 0;

fn main() {
    let start = Instant::now();

    COUNTER.with(|c| *c.borrow_mut() += 2);
    let value = COUNTER.with(|c| *c.borrow());
    println!("RUSTSTD: hello from Rust std (tls = {})", value);
    println!("RUSTSTD: args = {:?}", env::args().collect::<Vec<_>>());
    println!("RUSTSTD: env PATH = {:?}", env::var("PATH"));
    println!("RUSTSTD: env NOVAOS = {:?}", env::var("NOVAOS"));

    // Writable file I/O on the RAM drive (N:).
    let path = "N:\\RUSTSTD.TXT";
    match fs::write(path, b"hello from Rust std on NovaOS\n") {
        Ok(()) => println!("RUSTSTD: wrote {}", path),
        Err(e) => println!("RUSTSTD: write failed: {}", e),
    }
    match fs::read_to_string(path) {
        Ok(text) => println!("RUSTSTD: read {:?}", text.trim_end()),
        Err(e) => println!("RUSTSTD: read failed: {}", e),
    }
    match OpenOptions::new().append(true).open(path) {
        Ok(mut f) => {
            let _ = f.write_all(b"append ok\n");
            println!("RUSTSTD: append size = {}",
                     fs::metadata(path).map(|m| m.len()).unwrap_or(0));
        }
        Err(e) => println!("RUSTSTD: append failed: {}", e),
    }
    let _ = fs::create_dir("N:\\RUSTDIR");
    println!("RUSTSTD: exists = {}", fs::metadata(path).is_ok());

    // Threads with a shared Mutex and a condition variable.
    let worker = thread::spawn(|| (1..=100).sum::<u64>());
    let shared = Arc::new(Mutex::new(0u32));
    let mut handles = Vec::new();
    for _ in 0..2 {
        let s = shared.clone();
        handles.push(thread::spawn(move || {
            let mut n = s.lock().unwrap();
            *n += 1;
        }));
    }
    for h in handles {
        h.join().unwrap();
    }

    let pair = Arc::new((Mutex::new(0u32), Condvar::new()));
    let signal = pair.clone();
    let notifier = thread::spawn(move || {
        let (lock, cv) = &*signal;
        *lock.lock().unwrap() = 42;
        cv.notify_one();
    });
    notifier.join().unwrap();
    let (lock, cv) = &*pair;
    let mut ready = lock.lock().unwrap();
    while *ready == 0 {
        ready = cv.wait(ready).unwrap();
    }
    println!("RUSTSTD: worker sum = {:?}, mutex = {}, condvar = {}",
             worker.join().ok(), *shared.lock().unwrap(), *ready);
    drop(ready);

    INIT.call_once(|| unsafe { INIT_CALLS += 1 });
    INIT.call_once(|| unsafe { INIT_CALLS += 100 });
    println!("RUSTSTD: init calls = {}", unsafe { INIT_CALLS });
    println!("RUSTSTD: elapsed ms = {}", start.elapsed().as_millis());
    io::stdout().flush().ok();
}
