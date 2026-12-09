//! `Path` / `PathBuf` — borrowed and owned filesystem paths.
//!
//! NovaOS paths are UTF-8 bytes (POSIX-like, with optional `N:` drive prefix).
//! `OsStr` here is a newtype over `[u8]` so paths need not be valid UTF-8.

use crate::string::String;
use crate::vec::Vec;
use core::fmt;

/// A borrowed OS string slice.
#[repr(transparent)]
pub struct OsStr { bytes: [u8] }

impl OsStr {
    pub fn new<S: AsRef<OsStr> + ?Sized>(s: &S) -> &OsStr { s.as_ref() }
    pub fn as_bytes(&self) -> &[u8] { &self.bytes }
    pub fn len(&self) -> usize { self.bytes.len() }
    pub fn is_empty(&self) -> bool { self.bytes.is_empty() }
    pub fn to_str(&self) -> Option<&str> { core::str::from_utf8(&self.bytes).ok() }
    pub fn to_string_lossy(&self) -> String { String::from_utf8_lossy(&self.bytes).into_owned() }
}

impl AsRef<OsStr> for OsStr { fn as_ref(&self) -> &OsStr { self } }
impl AsRef<[u8]> for OsStr { fn as_ref(&self) -> &[u8] { &self.bytes } }
impl AsRef<OsStr> for str {
    fn as_ref(&self) -> &OsStr { unsafe { &*(self.as_bytes() as *const [u8] as *const OsStr) } }
}
impl<'a> From<&'a str> for &'a OsStr {
    fn from(s: &'a str) -> &'a OsStr { unsafe { &*(s as *const str as *const OsStr) } }
}
impl fmt::Debug for OsStr {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "{:?}", self.to_string_lossy()) }
}

/// An owned OS string.
#[derive(Clone, Default, PartialEq, Eq)]
pub struct OsString { bytes: Vec<u8> }

impl OsString {
    pub fn new() -> OsString { OsString { bytes: Vec::new() } }
    pub fn as_os_str(&self) -> &OsStr { unsafe { &*(self.bytes.as_slice() as *const [u8] as *const OsStr) } }
    pub fn as_bytes(&self) -> &[u8] { &self.bytes }
    pub fn into_vec(self) -> Vec<u8> { self.bytes }
    pub fn len(&self) -> usize { self.bytes.len() }
    pub fn is_empty(&self) -> bool { self.bytes.is_empty() }
}

impl AsRef<OsStr> for OsString { fn as_ref(&self) -> &OsStr { self.as_os_str() } }
impl From<&str> for OsString { fn from(s: &str) -> OsString { OsString { bytes: s.as_bytes().to_vec() } } }
impl From<String> for OsString { fn from(s: String) -> OsString { OsString { bytes: s.into_bytes() } } }
impl From<Vec<u8>> for OsString { fn from(b: Vec<u8>) -> OsString { OsString { bytes: b } } }
impl fmt::Debug for OsString {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "{:?}", self.as_os_str()) }
}

/// A borrowed path.
#[repr(transparent)]
pub struct Path { inner: OsStr }

impl Path {
    pub fn new<S: AsRef<OsStr> + ?Sized>(s: &S) -> &Path { unsafe { &*(s.as_ref() as *const OsStr as *const Path) } }
    pub fn as_os_str(&self) -> &OsStr { &self.inner }
    pub fn as_bytes(&self) -> &[u8] { self.inner.as_bytes() }
    pub fn to_str(&self) -> Option<&str> { self.inner.to_str() }
    pub fn to_string_lossy(&self) -> String { self.inner.to_string_lossy() }
    pub fn is_empty(&self) -> bool { self.inner.is_empty() }

    pub fn file_name(&self) -> Option<&OsStr> {
        let b = self.as_bytes();
        let mut i = b.len();
        while i > 0 && b[i - 1] != b'/' && b[i - 1] != b'\\' { i -= 1; }
        if i >= b.len() { return None; }
        Some(unsafe { &*(&b[i..] as *const [u8] as *const OsStr) })
    }

    pub fn extension(&self) -> Option<&OsStr> {
        let name = self.file_name()?.as_bytes();
        let dot = name.iter().rposition(|&c| c == b'.')?;
        if dot + 1 >= name.len() { return None; }
        Some(unsafe { &*(&name[dot + 1..] as *const [u8] as *const OsStr) })
    }

    pub fn parent(&self) -> Option<&Path> {
        let b = self.as_bytes();
        let mut end = b.len();
        while end > 0 && (b[end - 1] == b'/' || b[end - 1] == b'\\') { end -= 1; }
        let mut i = end;
        while i > 0 && b[i - 1] != b'/' && b[i - 1] != b'\\' { i -= 1; }
        if i == 0 { return None; }
        Some(Path::new(unsafe { &*(&b[..i - 1] as *const [u8] as *const OsStr) }))
    }

    pub fn with_extension<S: AsRef<str>>(&self, ext: S) -> PathBuf {
        let mut s = self.to_string_lossy();
        if let Some(dot) = s.rfind('.') { s.truncate(dot); }
        s.push('.');
        s.push_str(ext.as_ref());
        PathBuf::from(s)
    }

    pub fn starts_with<P: AsRef<Path>>(&self, base: P) -> bool {
        self.as_bytes().starts_with(base.as_ref().as_bytes())
    }

    pub fn components(&self) -> ComponentIter<'_> { ComponentIter { path: self, pos: 0 } }
}

impl AsRef<Path> for Path { fn as_ref(&self) -> &Path { self } }
impl AsRef<Path> for OsStr { fn as_ref(&self) -> &Path { Path::new(self) } }
impl AsRef<Path> for OsString { fn as_ref(&self) -> &Path { self.as_os_str().as_ref() } }
impl AsRef<Path> for str { fn as_ref(&self) -> &Path { Path::new(self) } }
impl AsRef<Path> for String { fn as_ref(&self) -> &Path { Path::new(self.as_str()) } }
impl<'a> From<&'a str> for &'a Path { fn from(s: &'a str) -> &'a Path { Path::new(s) } }
impl fmt::Debug for Path {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "{:?}", self.to_string_lossy()) }
}
impl PartialEq for Path { fn eq(&self, o: &Path) -> bool { self.as_bytes() == o.as_bytes() } }
impl Eq for Path {}

/// Iterator over the `/`- or `\`-separated components of a path.
pub struct ComponentIter<'a> { path: &'a Path, pos: usize }

impl<'a> Iterator for ComponentIter<'a> {
    type Item = &'a OsStr;
    fn next(&mut self) -> Option<Self::Item> {
        let b = self.path.as_bytes();
        if self.pos >= b.len() { return None; }
        while self.pos < b.len() && (b[self.pos] == b'/' || b[self.pos] == b'\\') { self.pos += 1; }
        let start = self.pos;
        while self.pos < b.len() && b[self.pos] != b'/' && b[self.pos] != b'\\' { self.pos += 1; }
        if start == self.pos { return None; }
        Some(unsafe { &*(&b[start..self.pos] as *const [u8] as *const OsStr) })
    }
}

/// An owned, growable path.
#[derive(Clone, Default)]
pub struct PathBuf { inner: OsString }

impl PathBuf {
    pub fn new() -> PathBuf { PathBuf { inner: OsString::new() } }
    pub fn as_path(&self) -> &Path { Path::new(&self.inner) }
    pub fn as_bytes(&self) -> &[u8] { self.inner.as_bytes() }
    pub fn push<P: AsRef<Path>>(&mut self, path: P) {
        let mut b = core::mem::take(&mut self.inner.bytes);
        if !b.is_empty() && *b.last().unwrap() != b'/' && *b.last().unwrap() != b'\\' { b.push(b'/'); }
        b.extend_from_slice(path.as_ref().as_bytes());
        self.inner = OsString { bytes: b };
    }
    pub fn set_extension<S: AsRef<str>>(&mut self, ext: S) -> bool {
        let p = self.as_path().with_extension(ext);
        let bytes = p.as_path().as_os_str().as_bytes().to_vec();
        self.inner = OsString { bytes };
        true
    }
}

impl AsRef<Path> for PathBuf { fn as_ref(&self) -> &Path { self.as_path() } }
impl From<&str> for PathBuf { fn from(s: &str) -> PathBuf { PathBuf { inner: OsString::from(s) } } }
impl From<String> for PathBuf { fn from(s: String) -> PathBuf { PathBuf { inner: OsString::from(s) } } }
impl From<&Path> for PathBuf { fn from(p: &Path) -> PathBuf { PathBuf { inner: OsString { bytes: p.as_bytes().to_vec() } } } }
impl fmt::Debug for PathBuf { fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "{:?}", self.as_path()) } }
impl PartialEq for PathBuf { fn eq(&self, o: &PathBuf) -> bool { self.as_bytes() == o.as_bytes() } }
impl Eq for PathBuf {}
