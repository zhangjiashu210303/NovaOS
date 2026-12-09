//! Minimal `dirs-sys` shim for the bare-metal NVP (x86_64-unknown-hermit) target.
//! All user directories resolve under a fixed NVP home. No source file of the
//! original 438k-line WordCraft tree is modified.
#![allow(dead_code)]
use std::ffi::OsString;
use std::path::{Path, PathBuf};

const HOME: &str = "/NOVA/home";

pub fn home_dir() -> Option<PathBuf> { Some(PathBuf::from(HOME)) }

pub fn is_absolute_path(path: OsString) -> Option<PathBuf> {
    let p = PathBuf::from(path);
    if p.is_absolute() { Some(p) } else { None }
}

pub fn user_dir<S: AsRef<str>>(name: S) -> Option<PathBuf> {
    Some(PathBuf::from(HOME).join(name.as_ref().to_ascii_lowercase()))
}

pub fn user_dirs(_home: &Path) -> std::collections::HashMap<String, PathBuf> {
    std::collections::HashMap::new()
}
