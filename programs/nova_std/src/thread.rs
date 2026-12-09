//! Threading primitives.  NVP programs are single-threaded, so `spawn` runs
//! the closure immediately and `sleep`/`yield_now` map to the kernel scheduler
//! yield.  The API shape matches `std::thread` so code compiles unchanged.

use crate::abi;
use crate::time::Duration;

/// Put the current thread to sleep for at least `d`.
pub fn sleep(d: Duration) {
    let ms = (d.as_millis() as u32).max(1);
    if let Some(f) = abi::table().sleep { unsafe { f(ms) } }
}

/// Cooperatively yield the CPU.
pub fn yield_now() {
    if let Some(f) = abi::table().sleep { unsafe { f(0) } }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ThreadId(u64);

impl ThreadId {
    pub fn as_u64(&self) -> u64 { self.0 }
}

pub struct Thread { id: ThreadId }
impl Thread {
    pub fn current() -> Thread { Thread { id: ThreadId(1) } }
    pub fn id(&self) -> ThreadId { self.id }
    pub fn name(&self) -> Option<&str> { Some("main") }
}

/// A handle to a completed spawned task.  Since execution is synchronous the
/// result is stored directly.
pub struct JoinHandle<T> { result: Option<T> }

impl<T> JoinHandle<T> {
    pub fn join(self) -> crate::io::Result<T> {
        self.result.ok_or_else(|| crate::io::Error::new(crate::io::ErrorKind::Other, 0))
    }
    pub fn thread(&self) -> Thread { Thread::current() }
}

/// Spawn a task.  NVP is single-threaded, so the closure runs to completion
/// immediately and its return value is captured for `join`.
pub fn spawn<F, T>(f: F) -> JoinHandle<T> where F: FnOnce() -> T {
    JoinHandle { result: Some(f()) }
}

/// Builder with the familiar `std::thread::Builder` surface.
pub struct Builder { name: Option<StringAlias> }
type StringAlias = crate::string::String;
impl Builder {
    pub fn new() -> Builder { Builder { name: None } }
    pub fn name<S: Into<StringAlias>>(mut self, name: S) -> Builder { self.name = Some(name.into()); self }
    pub fn spawn<F, T>(self, f: F) -> crate::io::Result<JoinHandle<T>> where F: FnOnce() -> T {
        Ok(spawn(f))
    }
}
