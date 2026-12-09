//! Core I/O traits and standard streams, backed by the NVP ABI.
//!
//! `Read` is implemented for `&[u8]` and `Cursor`; `Write` is implemented for
//! `Vec<u8>` and the standard output/error sinks.  This is the surface most
//! Rust programs reach for first, so matching the real `std::io` shapes is
//! what lets large codebases compile unchanged.

use crate::abi;
use crate::string::String;
use crate::vec::Vec;
use core::fmt;

/// The error type for I/O operations.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Error {
    kind: ErrorKind,
    code: i32,
}

impl Error {
    #[inline]
    pub fn new(kind: ErrorKind, code: i32) -> Error { Error { kind, code } }
    #[inline]
    pub fn kind(&self) -> ErrorKind { self.kind }
    #[inline]
    pub fn raw_os_error(&self) -> Option<i32> { Some(self.code) }
}

/// A list of general I/O error categories, mirroring `std::io::ErrorKind`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub enum ErrorKind {
    NotFound,
    PermissionDenied,
    ConnectionRefused,
    ConnectionReset,
    HostUnreachable,
    NetworkUnreachable,
    ConnectionAborted,
    NotConnected,
    AddrInUse,
    AddrNotAvailable,
    NetworkDown,
    BrokenPipe,
    AlreadyExists,
    WouldBlock,
    NotADirectory,
    IsADirectory,
    DirectoryNotEmpty,
    ReadOnlyFilesystem,
    NotSeekable,
    StaleNetworkFileHandle,
    InvalidInput,
    InvalidData,
    TimedOut,
    WriteZero,
    StorageFull,
    NotFoundAlternate,
    Interrupted,
    Unsupported,
    UnexpectedEof,
    OutOfMemory,
    Other,
}

impl ErrorKind {
    pub fn as_str(&self) -> &'static str {
        match self {
            ErrorKind::NotFound => "entity not found",
            ErrorKind::PermissionDenied => "permission denied",
            ErrorKind::AlreadyExists => "entity already exists",
            ErrorKind::InvalidInput => "invalid input",
            ErrorKind::InvalidData => "invalid data",
            ErrorKind::TimedOut => "timed out",
            ErrorKind::UnexpectedEof => "failed to fill whole buffer",
            ErrorKind::Unsupported => "unsupported",
            ErrorKind::OutOfMemory => "out of memory",
            _ => "I/O error",
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{} (os error {})", self.kind.as_str(), self.code)
    }
}

/// A specialized `Result` type for I/O operations.
pub type Result<T> = core::result::Result<T, Error>;

#[inline]
pub fn err<T>(kind: ErrorKind) -> Result<T> { Err(Error::new(kind, 0)) }

/// The `Read` trait.
pub trait Read {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize>;

    fn read_to_end(&mut self, buf: &mut Vec<u8>) -> Result<usize> {
        let mut tmp = [0u8; 256];
        let mut total = 0;
        loop {
            let n = self.read(&mut tmp)?;
            if n == 0 { break; }
            buf.extend_from_slice(&tmp[..n]);
            total += n;
        }
        Ok(total)
    }

    fn read_to_string(&mut self, buf: &mut String) -> Result<usize> {
        let mut bytes = Vec::new();
        let n = self.read_to_end(&mut bytes)?;
        match String::from_utf8(bytes) {
            Ok(s) => { buf.push_str(&s); Ok(n) }
            Err(_) => err(ErrorKind::InvalidData),
        }
    }

    fn read_exact(&mut self, buf: &mut [u8]) -> Result<()> {
        let mut off = 0;
        while off < buf.len() {
            let n = self.read(&mut buf[off..])?;
            if n == 0 { return err(ErrorKind::UnexpectedEof); }
            off += n;
        }
        Ok(())
    }
}

impl Read for &[u8] {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize> {
        let n = self.len().min(buf.len());
        buf[..n].copy_from_slice(&self[..n]);
        *self = &self[n..];
        Ok(n)
    }
}

impl<T: Read + ?Sized> Read for &mut T {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize> { (**self).read(buf) }
}

/// The `Write` trait.
pub trait Write {
    fn write(&mut self, buf: &[u8]) -> Result<usize>;
    fn flush(&mut self) -> Result<()> { Ok(()) }

    fn write_all(&mut self, mut buf: &[u8]) -> Result<()> {
        while !buf.is_empty() {
            let n = self.write(buf)?;
            if n == 0 { return err(ErrorKind::WriteZero); }
            buf = &buf[n..];
        }
        Ok(())
    }

    fn write_fmt(&mut self, args: fmt::Arguments<'_>) -> Result<()> {
        struct Adapter<'a, W: ?Sized>(&'a mut W, Result<()>);
        impl<W: Write + ?Sized> fmt::Write for Adapter<'_, W> {
            fn write_str(&mut self, s: &str) -> fmt::Result {
                self.1 = self.0.write_all(s.as_bytes());
                if self.1.is_err() { fmt::Result::Err(fmt::Error) } else { Ok(()) }
            }
        }
        let mut a = Adapter(self, Ok(()));
        let _ = fmt::Write::write_fmt(&mut a, args);
        a.1
    }
}

impl Write for Vec<u8> {
    fn write(&mut self, buf: &[u8]) -> Result<usize> {
        self.extend_from_slice(buf);
        Ok(buf.len())
    }
}

impl<T: Write + ?Sized> Write for &mut T {
    fn write(&mut self, buf: &[u8]) -> Result<usize> { (**self).write(buf) }
    fn flush(&mut self) -> Result<()> { (**self).flush() }
}

/// A cursor wrapping an in-memory buffer, with a position for Read/Write/Seek.
pub struct Cursor<T> {
    inner: T,
    pos: u64,
}

impl<T> Cursor<T> {
    pub fn new(inner: T) -> Cursor<T> { Cursor { inner, pos: 0 } }
    pub fn position(&self) -> u64 { self.pos }
    pub fn set_position(&mut self, pos: u64) { self.pos = pos; }
    pub fn get_ref(&self) -> &T { &self.inner }
    pub fn into_inner(self) -> T { self.inner }
}

impl Read for Cursor<&[u8]> {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize> {
        let data = self.inner;
        let p = self.pos as usize;
        if p >= data.len() { return Ok(0); }
        let n = (data.len() - p).min(buf.len());
        buf[..n].copy_from_slice(&data[p..p + n]);
        self.pos += n as u64;
        Ok(n)
    }
}

impl Write for Cursor<Vec<u8>> {
    fn write(&mut self, buf: &[u8]) -> Result<usize> {
        let p = self.pos as usize;
        if p > self.inner.len() { return err(ErrorKind::InvalidInput); }
        if p + buf.len() > self.inner.len() { self.inner.resize(p + buf.len(), 0); }
        self.inner[p..p + buf.len()].copy_from_slice(buf);
        self.pos += buf.len() as u64;
        Ok(buf.len())
    }
}

// --- Standard streams -------------------------------------------------------

/// Handle to the process-wide standard output stream.
#[derive(Clone, Copy)]
pub struct Stdout;
/// Handle to the process-wide standard error stream.
#[derive(Clone, Copy)]
pub struct Stderr;
/// Handle to the process-wide standard input stream (keyboard).
#[derive(Clone, Copy)]
pub struct Stdin;

#[inline]
pub fn stdout() -> Stdout { Stdout }
#[inline]
pub fn stderr() -> Stderr { Stderr }
#[inline]
pub fn stdin() -> Stdin { Stdin }

impl Write for Stdout {
    fn write(&mut self, buf: &[u8]) -> Result<usize> {
        // Kernel print takes a NUL-terminated string; chunk to stay in range.
        for chunk in buf.chunks(512) { abi::raw_print(chunk); }
        Ok(buf.len())
    }
}

impl Write for Stderr {
    fn write(&mut self, buf: &[u8]) -> Result<usize> {
        for chunk in buf.chunks(512) { abi::raw_print(chunk); }
        Ok(buf.len())
    }
}

impl Read for Stdin {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize> {
        if buf.is_empty() { return Ok(0); }
        let f = match abi::table().key { Some(f) => f, None => return Ok(0) };
        let c = unsafe { f() };
        if c < 0 { return Ok(0); }
        buf[0] = c as u8;
        Ok(1)
    }
}

/// Internal sink used by the `print!`/`eprint!` macros.
#[doc(hidden)]
#[inline]
pub fn _print(args: fmt::Arguments<'_>) {
    let _ = stdout().write_fmt(args);
}

#[doc(hidden)]
#[inline]
pub fn _eprint(args: fmt::Arguments<'_>) {
    let _ = stderr().write_fmt(args);
}
