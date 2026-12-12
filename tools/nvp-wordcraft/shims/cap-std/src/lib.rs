//! Minimal `cap-std` shim for the bare-metal hermit (NVP) target.
//!
//! GridCraft's engine uses cap-std for sandboxed, directory-relative file I/O.
//! On bare metal there are no symlink attacks and the filesystem is a simple
//! RamFs, so this shim resolves every operation against an absolute base path
//! with plain `std::fs`.  It removes the whole `io-extras` -> `rustix 1.x`
//! chain (which has no hermit backend) without touching upstream sources.
//!
//! Only the API surface GridCraft's engine actually calls is implemented.
#![allow(dead_code, unused_variables)]

use std::ffi::OsStr;
use std::io;
use std::path::{Path, PathBuf};

#[derive(Copy, Clone)]
pub struct AmbientAuthority;
pub fn ambient_authority() -> AmbientAuthority {
    AmbientAuthority
}

pub mod fs {
    use super::*;

    mod open_options;
    pub use open_options::OpenOptions;
    mod metadata;
    pub use metadata::Metadata;

    /// A directory handle: an absolute base path that relative operations join.
    #[derive(Debug, Clone)]
    pub struct Dir {
        base: PathBuf,
    }

    impl Dir {
        /// Open an existing directory by absolute path.
        pub fn open_ambient_dir<P: AsRef<Path>>(path: P, _a: super::AmbientAuthority) -> io::Result<Dir> {
            let p = path.as_ref();
            let md = std::fs::metadata(p)?;
            if !md.is_dir() {
                return Err(io::Error::from(io::ErrorKind::NotADirectory));
            }
            Ok(Dir { base: std::path::absolute(p).unwrap_or_else(|_| p.to_path_buf()) })
        }

        /// Open a subdirectory relative to this one.
        pub fn open_dir<P: AsRef<Path>>(&self, path: P) -> io::Result<Dir> {
            let target = self.base.join(path.as_ref());
            let md = std::fs::metadata(&target)?;
            if !md.is_dir() {
                return Err(io::Error::from(io::ErrorKind::NotADirectory));
            }
            Ok(Dir { base: target })
        }

        /// Open a file read-only (relative to this directory).
        pub fn open<P: AsRef<Path>>(&self, path: P) -> io::Result<File> {
            let f = std::fs::File::open(self.base.join(path.as_ref()))?;
            Ok(File { inner: f })
        }

        /// Open a file with explicit options (relative to this directory).
        pub fn open_with<P: AsRef<Path>>(&self, path: P, opts: &OpenOptions) -> io::Result<File> {
            let f = opts.inner.open(self.base.join(path.as_ref()))?;
            Ok(File { inner: f })
        }

        /// Create/truncate a file and write all bytes.
        pub fn write<P: AsRef<Path>, C: AsRef<[u8]>>(&self, path: P, contents: C) -> io::Result<()> {
            std::fs::write(self.base.join(path.as_ref()), contents)
        }

        /// Read a file to a byte vector.
        pub fn read<P: AsRef<Path>>(&self, path: P) -> io::Result<Vec<u8>> {
            std::fs::read(self.base.join(path.as_ref()))
        }

        /// Metadata of a path (follows symlinks).
        pub fn metadata<P: AsRef<Path>>(&self, path: P) -> io::Result<Metadata> {
            std::fs::metadata(self.base.join(path.as_ref())).map(Metadata::from_just_metadata)
        }

        /// Metadata of a path (does not follow symlinks).
        pub fn symlink_metadata<P: AsRef<Path>>(&self, path: P) -> io::Result<Metadata> {
            std::fs::symlink_metadata(self.base.join(path.as_ref())).map(Metadata::from_just_metadata)
        }

        /// Remove a file (relative to this directory).
        pub fn remove_file<P: AsRef<Path>>(&self, path: P) -> io::Result<()> {
            std::fs::remove_file(self.base.join(path.as_ref()))
        }

        /// Rename `from` (relative to this dir) to `to` (relative to `to_dir`).
        pub fn rename<P: AsRef<Path>, Q: AsRef<Path>>(&self, from: P, to_dir: &Dir, to: Q) -> io::Result<()> {
            std::fs::rename(self.base.join(from.as_ref()), to_dir.base.join(to.as_ref()))
        }

        /// Whether a path exists.
        pub fn exists<P: AsRef<Path>>(&self, path: P) -> bool {
            self.base.join(path.as_ref()).exists()
        }

        /// Create a directory (relative to this dir).
        pub fn create_dir<P: AsRef<Path>>(&self, path: P) -> io::Result<()> {
            std::fs::create_dir(self.base.join(path.as_ref()))
        }

        /// Create a directory and all parents (relative to this dir).
        pub fn create_dir_all<P: AsRef<Path>>(&self, path: P) -> io::Result<()> {
            std::fs::create_dir_all(self.base.join(path.as_ref()))
        }

        /// This directory's ambient path.
        pub fn as_std_path(&self) -> &Path {
            &self.base
        }
    }

    /// A file opened through a `Dir`.
    pub struct File {
        inner: std::fs::File,
    }

    impl File {
        /// The ordinary `std::fs::File` underneath.
        pub fn into_std(self) -> std::fs::File {
            self.inner
        }
        /// Borrow as the ordinary file.
        pub fn as_std(&self) -> &std::fs::File {
            &self.inner
        }
        /// Apply permissions from a metadata's permission set.
        pub fn set_permissions(&self, perm: std::fs::Permissions) -> io::Result<()> {
            self.inner.set_permissions(perm)
        }
        /// Flush all OS buffers to disk.
        pub fn sync_all(&self) -> io::Result<()> {
            self.inner.sync_all()
        }
        /// Flush data buffers (not necessarily metadata) to disk.
        pub fn sync_data(&self) -> io::Result<()> {
            self.inner.sync_data()
        }
        /// The file's metadata.
        pub fn metadata(&self) -> io::Result<std::fs::Metadata> {
            self.inner.metadata()
        }
    }

    impl std::io::Read for File {
        fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
            self.inner.read(buf)
        }
    }
    impl std::io::Write for File {
        fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
            self.inner.write(buf)
        }
        fn flush(&mut self) -> io::Result<()> {
            self.inner.flush()
        }
    }
}

pub use fs::Dir;
