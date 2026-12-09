//! Filesystem operations, backed by ABI v4 (kernel RamFs + read-only volumes).
//!
//! Files live on the writable in-memory drive (`N:` / POSIX paths) or are read
//! from the boot volume.  The API mirrors `std::fs`: `File`, `read`, `write`,
//! `read_to_string`, `metadata`, `create_dir`, `remove_file`, `read_dir`.

use crate::abi;
use crate::io::{Error, ErrorKind, Read, Result, Write};
use crate::path::{Path, PathBuf};
use crate::string::String;
use crate::vec::Vec;

fn path_bytes<P: AsRef<Path>>(p: P) -> Vec<u8> {
    p.as_ref().as_os_str().as_bytes().to_vec()
}

fn ioerr(code: i32) -> Error {
    match code {
        -1 => Error::new(ErrorKind::NotFound, code),
        _ => Error::new(ErrorKind::Other, code),
    }
}

/// Read the entire contents of a file into a byte vector.
pub fn read<P: AsRef<Path>>(path: P) -> Result<Vec<u8>> {
    let mut p = path_bytes(path);
    p.push(0);
    let f = abi::table().file_size.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let size = unsafe { f(p.as_ptr()) };
    if size < 0 { return Err(Error::new(ErrorKind::NotFound, -1)); }
    let mut buf = alloc::vec![0u8; size as usize];
    let rf = abi::table().read_file.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let n = unsafe { rf(p.as_ptr(), buf.as_mut_ptr(), size as u64) };
    if n < 0 { return Err(ioerr(n)); }
    buf.truncate(n as usize);
    Ok(buf)
}

/// Read the entire contents of a file into a UTF-8 string.
pub fn read_to_string<P: AsRef<Path>>(path: P) -> Result<String> {
    let bytes = read(path)?;
    String::from_utf8(bytes).map_err(|_| Error::new(ErrorKind::InvalidData, 0))
}

/// Write a whole byte slice to a file (truncating), creating it if needed.
pub fn write<P: AsRef<Path>, C: AsRef<[u8]>>(path: P, contents: C) -> Result<()> {
    let mut p = path_bytes(path);
    p.push(0);
    let data = contents.as_ref();
    let f = abi::table().write_file.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let rc = unsafe { f(p.as_ptr(), data.as_ptr(), data.len() as u64, false) };
    if rc < 0 { Err(ioerr(rc)) } else { Ok(()) }
}

/// Append a byte slice to a file.
pub fn append<P: AsRef<Path>, C: AsRef<[u8]>>(path: P, contents: C) -> Result<()> {
    let mut p = path_bytes(path);
    p.push(0);
    let data = contents.as_ref();
    let f = abi::table().write_file.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let rc = unsafe { f(p.as_ptr(), data.as_ptr(), data.len() as u64, true) };
    if rc < 0 { Err(ioerr(rc)) } else { Ok(()) }
}

/// Returns true if the path exists.
pub fn exists<P: AsRef<Path>>(path: P) -> bool {
    let mut p = path_bytes(path);
    p.push(0);
    match abi::table().file_exists {
        Some(f) => unsafe { f(p.as_ptr()) != 0 },
        None => false,
    }
}

/// Create a new, empty file.  Fails if it already exists.
pub fn file_create<P: AsRef<Path>>(path: P) -> Result<()> {
    let mut p = path_bytes(path);
    p.push(0);
    let f = abi::table().create_file.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let rc = unsafe { f(p.as_ptr()) };
    if rc < 0 { Err(Error::new(ErrorKind::AlreadyExists, rc)) } else { Ok(()) }
}

/// Remove a file.
pub fn remove_file<P: AsRef<Path>>(path: P) -> Result<()> {
    let mut p = path_bytes(path);
    p.push(0);
    let f = abi::table().delete_file.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let rc = unsafe { f(p.as_ptr()) };
    if rc < 0 { Err(Error::new(ErrorKind::NotFound, rc)) } else { Ok(()) }
}

/// Create a directory (recursively for `create_dir_all`, though the flat
/// RamFs treats every component as a single entry).
pub fn create_dir<P: AsRef<Path>>(path: P) -> Result<()> {
    let mut p = path_bytes(path);
    p.push(0);
    let f = abi::table().create_dir.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let rc = unsafe { f(p.as_ptr()) };
    if rc < 0 { Err(Error::new(ErrorKind::AlreadyExists, rc)) } else { Ok(()) }
}

pub fn create_dir_all<P: AsRef<Path>>(path: P) -> Result<()> {
    match create_dir(path) {
        Ok(()) => Ok(()),
        Err(e) if e.kind() == ErrorKind::AlreadyExists => Ok(()),
        Err(e) => Err(e),
    }
}

pub fn remove_dir<P: AsRef<Path>>(path: P) -> Result<()> { remove_file(path) }

/// Metadata for a path: length and directory/file flag.
#[derive(Clone, Copy, Debug)]
pub struct Metadata { len: u64, is_dir: bool }

impl Metadata {
    pub fn len(&self) -> u64 { self.len }
    pub fn is_empty(&self) -> bool { self.len == 0 }
    pub fn is_dir(&self) -> bool { self.is_dir }
    pub fn is_file(&self) -> bool { !self.is_dir }
}

pub fn metadata<P: AsRef<Path>>(path: P) -> Result<Metadata> {
    let mut p = path_bytes(path);
    p.push(0);
    let f = abi::table().file_size.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let size = unsafe { f(p.as_ptr()) };
    if size < 0 { return Err(Error::new(ErrorKind::NotFound, -1)); }
    Ok(Metadata { len: size as u64, is_dir: false })
}

/// An iterator over the newline-separated listing returned by `FsList`.
pub struct ReadDir {
    lines: Vec<u8>,
    pos: usize,
}

impl ReadDir {
    pub fn new() -> Result<ReadDir> {
        let mut buf = alloc::vec![0u8; 16384];
        let f = abi::table().read_dir.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
        let n = unsafe { f(b"\0".as_ptr(), buf.as_mut_ptr(), buf.len() as u64) };
        if n < 0 { return Err(Error::new(ErrorKind::Other, n)); }
        buf.truncate(n as usize);
        Ok(ReadDir { lines: buf, pos: 0 })
    }
}

impl Iterator for ReadDir {
    type Item = Result<DirEntry>;
    fn next(&mut self) -> Option<Self::Item> {
        if self.pos >= self.lines.len() { return None; }
        let start = self.pos;
        while self.pos < self.lines.len() && self.lines[self.pos] != b'\n' { self.pos += 1; }
        let end = self.pos;
        self.pos += 1;
        let mut line = &self.lines[start..end];
        // FsList format: "NAME  SIZE  SOURCE".  The first whitespace-delimited
        // token is the file name.
        let mut name_end = line.len();
        for (i, &b) in line.iter().enumerate() {
            if b == b' ' || b == b'\t' { name_end = i; break; }
        }
        line = &line[..name_end];
        if line.is_empty() { return self.next(); }
        Some(Ok(DirEntry { name: String::from_utf8_lossy(line).into_owned() }))
    }
}

pub struct DirEntry { name: String }
impl DirEntry {
    pub fn file_name(&self) -> String { self.name.clone() }
    pub fn path(&self) -> PathBuf { PathBuf::from(self.name.as_str()) }
}

/// An open file handle.  Data is held in memory; reads/writes move a cursor.
pub struct File {
    data: Vec<u8>,
    pos: usize,
    dirt: bool,
    writable: bool,
}

impl File {
    pub fn open<P: AsRef<Path>>(path: P) -> Result<File> {
        let data = read(path)?;
        Ok(File { data, pos: 0, dirt: false, writable: false })
    }
    pub fn create<P: AsRef<Path>>(path: P) -> Result<File> {
        let mut p = path_bytes(path);
        p.push(0);
        let f = abi::table().create_file.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
        let rc = unsafe { f(p.as_ptr()) };
        if rc < 0 { return Err(Error::new(ErrorKind::AlreadyExists, rc)); }
        Ok(File { data: Vec::new(), pos: 0, dirt: true, writable: true })
    }
    pub fn options() -> OpenOptions { OpenOptions::new() }
}

impl Read for File {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize> {
        if self.pos >= self.data.len() { return Ok(0); }
        let n = (self.data.len() - self.pos).min(buf.len());
        buf[..n].copy_from_slice(&self.data[self.pos..self.pos + n]);
        self.pos += n;
        Ok(n)
    }
}

impl Write for File {
    fn write(&mut self, buf: &[u8]) -> Result<usize> {
        if !self.writable { return Err(Error::new(ErrorKind::PermissionDenied, 0)); }
        if self.pos + buf.len() > self.data.len() { self.data.resize(self.pos + buf.len(), 0); }
        self.data[self.pos..self.pos + buf.len()].copy_from_slice(buf);
        self.pos += buf.len();
        Ok(buf.len())
    }
    fn flush(&mut self) -> Result<()> { Ok(()) }
}

/// Builder for opening files with read/write/append/truncate/create flags.
#[derive(Default)]
pub struct OpenOptions {
    read: bool,
    write: bool,
    append: bool,
    create: bool,
    create_new_flag: bool,
    truncate: bool,
}

impl OpenOptions {
    pub fn new() -> OpenOptions { OpenOptions::default() }
    pub fn read(&mut self, v: bool) -> &mut Self { self.read = v; self }
    pub fn write(&mut self, v: bool) -> &mut Self { self.write = v; self }
    pub fn append(&mut self, v: bool) -> &mut Self { self.append = v; self }
    pub fn create(&mut self, v: bool) -> &mut Self { self.create = v; self }
    pub fn truncate(&mut self, v: bool) -> &mut Self { self.truncate = v; self }
    pub fn create_new(&mut self, v: bool) -> &mut Self { self.create_new_flag = v; self }

    pub fn open<P: AsRef<Path>>(&self, path: P) -> Result<File> {
        let writable = self.write || self.append || self.create || self.truncate;
        if !writable {
            let mut f = File::open(path)?;
            f.writable = false;
            return Ok(f);
        }
        if exists(&path) && !self.truncate && !self.append {
            let mut f = File::open(&path)?;
            f.writable = true;
            if self.append { f.pos = f.data.len(); }
            return Ok(f);
        }
        let mut p = path_bytes(&path);
        p.push(0);
        if self.create || self.create_new_flag {
            if let Some(cf) = abi::table().create_file {
                unsafe { cf(p.as_ptr()); } // ignore "already exists"
            }
        }
        let mut data = Vec::new();
        if !self.truncate {
            data = read(&path).unwrap_or_default();
        }
        let pos = if self.append { data.len() } else { 0 };
        Ok(File { data, pos, dirt: true, writable: true })
    }
}
