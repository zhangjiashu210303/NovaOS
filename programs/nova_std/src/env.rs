//! Process arguments and environment, backed by ABI v4.

use crate::abi;
use crate::string::String;
use crate::vec::Vec;
use crate::path::PathBuf;

/// Returns the arguments passed to the program (argv[0] is the image name).
pub fn args() -> Args {
    let n = match abi::table().argc { Some(f) => unsafe { f() }, None => 0 };
    Args { index: 0, count: n.max(0) as usize }
}

pub struct Args { index: usize, count: usize }

impl Iterator for Args {
    type Item = String;
    fn next(&mut self) -> Option<String> {
        if self.index >= self.count { return None; }
        let f = abi::table().argv?;
        let mut buf = [0u8; 256];
        let n = unsafe { f(self.index as i32, buf.as_mut_ptr(), buf.len() as u64) };
        self.index += 1;
        if n < 0 { return Some(String::new()); }
        Some(String::from_utf8_lossy(&buf[..n as usize]).into_owned())
    }
}

/// Fetch an environment variable.
pub fn var<K: AsRef<str>>(key: K) -> core::result::Result<String, VarError> {
    let f = match abi::table().env_get { Some(f) => f, None => return Err(VarError::NotPresent) };
    let mut k = key.as_ref().as_bytes().to_vec();
    k.push(0);
    let mut buf = [0u8; 512];
    let n = unsafe { f(k.as_ptr(), buf.as_mut_ptr(), buf.len() as u64) };
    if n < 0 { return Err(VarError::NotPresent); }
    Ok(String::from_utf8_lossy(&buf[..n as usize]).into_owned())
}

pub fn var_os<K: AsRef<str>>(key: K) -> Option<String> { var(key).ok() }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VarError { NotPresent }

impl core::fmt::Display for VarError {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        match self { VarError::NotPresent => write!(f, "environment variable not present") }
    }
}

/// A small, fixed snapshot of known environment variables.
pub fn vars() -> Vars {
    let keys = ["NOVAOS", "OS", "PATH", "HOME", "TEMP"];
    Vars { keys: keys.iter().map(|s| String::from(*s)).collect(), index: 0 }
}

pub struct Vars { keys: Vec<String>, index: usize }
impl Iterator for Vars {
    type Item = (String, String);
    fn next(&mut self) -> Option<Self::Item> {
        if self.index >= self.keys.len() { return None; }
        let k = self.keys[self.index].clone();
        self.index += 1;
        let v = var(&k).unwrap_or_default();
        Some((k, v))
    }
}

pub fn current_dir() -> core::result::Result<PathBuf, crate::io::Error> { Ok(PathBuf::from("N:\\")) }
