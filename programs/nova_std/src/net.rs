//! Minimal networking: an HTTP client built on the kernel's real TCP stack
//! (ABI v2 `http_get`).  The full socket API is intentionally thin here — the
//! substrate is what large programs need to compile and link.

use crate::abi;
use crate::io::{self, Error, ErrorKind};
use crate::string::String;
use crate::vec::Vec;

/// Perform an HTTP GET and return the response body bytes.
pub fn http_get(host: &str, path: &str) -> io::Result<Vec<u8>> {
    let mut h = host.as_bytes().to_vec(); h.push(0);
    let mut p = path.as_bytes().to_vec(); p.push(0);
    let f = abi::table().http_get.ok_or_else(|| Error::new(ErrorKind::Unsupported, 0))?;
    let mut buf = alloc::vec![0u8; 65536];
    let n = unsafe { f(h.as_ptr(), p.as_ptr(), buf.as_mut_ptr(), buf.len() as u64) };
    if n < 0 { return Err(Error::new(ErrorKind::NetworkUnreachable, n)); }
    buf.truncate(n as usize);
    Ok(buf)
}

/// Perform an HTTP GET and decode the body as UTF-8.
pub fn http_get_string(host: &str, path: &str) -> io::Result<String> {
    let bytes = http_get(host, path)?;
    String::from_utf8(bytes).map_err(|_| Error::new(ErrorKind::InvalidData, 0))
}

/// A parsed URL, sufficient for splitting host and request path.
pub struct Url { pub host: String, pub path: String }

impl Url {
    pub fn parse(s: &str) -> io::Result<Url> {
        let rest = s.strip_prefix("http://").or_else(|| s.strip_prefix("https://"))
            .ok_or_else(|| Error::new(ErrorKind::InvalidInput, 0))?;
        let (host, path) = match rest.find('/') {
            Some(i) => (&rest[..i], &rest[i..]),
            None => (rest, "/"),
        };
        Ok(Url { host: String::from(host), path: String::from(path) })
    }
}
