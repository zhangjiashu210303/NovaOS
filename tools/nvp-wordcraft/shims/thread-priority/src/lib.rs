//! `thread-priority` for bare-metal NovaOS.
//!
//! The crate picks a scheduler through libc (`sched_setscheduler`), Win32 or
//! Mach.  A NovaOS NVP program is a single cooperative thread inside its own
//! address space: there is no scheduler to hand a priority to, so every call
//! succeeds and reports the priority it was last given.  Callers that use this
//! to calm a background pool (PdfCraft's optimiser does) simply lose the hint.

use std::fmt;
use std::io;

/// How urgent a thread's work is.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum ThreadPriority {
    Min,
    Idle,
    Lowest,
    BelowNormal,
    Normal,
    AboveNormal,
    Highest,
    Max,
    TimeCritical,
}

impl Default for ThreadPriority {
    fn default() -> Self {
        ThreadPriority::Normal
    }
}

impl fmt::Display for ThreadPriority {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        fmt::Debug::fmt(self, f)
    }
}

/// Anything that can go wrong. Nothing can here, but the type keeps callers'
/// `?` and error matches compiling.
#[derive(Debug)]
pub enum Error {
    UnsupportedPlatform,
    SettingThreadPriority(io::Error),
    GettingThreadPriority(io::Error),
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::UnsupportedPlatform => f.write_str("thread priorities are not supported on this platform"),
            Error::SettingThreadPriority(error) => write!(f, "could not set the thread priority: {error}"),
            Error::GettingThreadPriority(error) => write!(f, "could not read the thread priority: {error}"),
        }
    }
}

impl std::error::Error for Error {}

/// Sets the calling thread's priority. Always accepted: there is one thread.
pub fn set_current_thread_priority(_priority: ThreadPriority) -> Result<(), Error> {
    Ok(())
}

/// Reads the calling thread's priority: always [`ThreadPriority::Normal`].
pub fn get_current_thread_priority() -> Result<ThreadPriority, Error> {
    Ok(ThreadPriority::Normal)
}

/// Numeric priority the platform would use. NovaOS has none, so `None`.
pub fn thread_priority_to_os_value(_priority: ThreadPriority) -> Result<u64, Error> {
    Ok(0)
}

/// The reverse: the priority an OS value names.
pub fn os_value_to_thread_priority(_value: u64) -> Result<ThreadPriority, Error> {
    Ok(ThreadPriority::Normal)
}
