//! Minimal `cap-primitives` shim for the bare-metal NVP target.
//! Only `craft-font-store`'s language-pack removal path uses this crate.
//! On NVP's RamFs there are no symlink attacks, so the directory-relative
//! operations are implemented with plain `std::fs`. This removes the entire
//! `rustix` -> `libc` Unix syscall chain from the bare-metal build without
//! touching any original WordCraft source file.
#![allow(dead_code, unused_variables)]
use std::path::{Path, PathBuf};

#[derive(Copy, Clone)]
pub struct AmbientAuthority;
pub fn ambient_authority() -> AmbientAuthority { AmbientAuthority }

#[derive(Default, Copy, Clone)]
pub struct DirOptions;
impl DirOptions { pub fn new() -> Self { Self } }

#[derive(Copy, Clone)]
pub enum FollowSymlinks { Yes, No }

pub mod fs {
    use super::*;
    use std::fs;
    pub use super::{DirOptions, FollowSymlinks, AmbientAuthority};
    pub type Dir = std::fs::File;

    pub fn open_ambient_dir<P: AsRef<Path>>(path: P, _a: super::AmbientAuthority) -> std::io::Result<Dir> {
        fs::File::open(path.as_ref())
    }
    pub fn open_dir_nofollow<P: AsRef<Path>>(_dir: &Dir, path: P) -> std::io::Result<Dir> {
        fs::File::open(path.as_ref())
    }
    pub fn create_dir<P: AsRef<Path>>(_dir: &Dir, path: P, _o: &super::DirOptions) -> std::io::Result<()> {
        fs::create_dir(path.as_ref())
    }
    pub fn remove_dir<P: AsRef<Path>>(_dir: &Dir, path: P) -> std::io::Result<()> {
        fs::remove_dir(path.as_ref())
    }
    pub fn remove_dir_all<P: AsRef<Path>>(_dir: &Dir, path: P) -> std::io::Result<()> {
        fs::remove_dir_all(path.as_ref())
    }
    pub fn stat<P: AsRef<Path>>(_dir: &Dir, path: P, _f: super::FollowSymlinks) -> std::io::Result<fs::Metadata> {
        fs::metadata(path.as_ref())
    }
    pub fn rename<P: AsRef<Path>, Q: AsRef<Path>>(_old_dir: &Dir, old: P, _new_dir: &Dir, new: Q) -> std::io::Result<()> {
        fs::rename(old.as_ref(), new.as_ref())
    }
}
