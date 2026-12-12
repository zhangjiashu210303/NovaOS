//! A thin wrapper over `std::fs::Metadata` exposing the accessors GridCraft's
//! engine calls (`is_file`, `file_type`, `len`, permissions) plus
//! `from_just_metadata` used to adopt a `std::fs::Metadata`.
use std::time::SystemTime;

pub struct Metadata {
    inner: std::fs::Metadata,
}

impl Metadata {
    /// Adopt an ordinary `std::fs::Metadata`.
    pub fn from_just_metadata(m: std::fs::Metadata) -> Self {
        Self { inner: m }
    }

    pub fn is_file(&self) -> bool {
        self.inner.is_file()
    }
    pub fn is_dir(&self) -> bool {
        self.inner.is_dir()
    }
    pub fn is_symlink(&self) -> bool {
        self.inner.file_type().is_symlink()
    }
    pub fn len(&self) -> u64 {
        self.inner.len()
    }
    pub fn is_empty(&self) -> bool {
        self.inner.len() == 0
    }
    pub fn file_type(&self) -> std::fs::FileType {
        self.inner.file_type()
    }
    pub fn permissions(&self) -> std::fs::Permissions {
        self.inner.permissions()
    }
    pub fn modified(&self) -> std::io::Result<SystemTime> {
        self.inner.modified()
    }
    pub fn accessed(&self) -> std::io::Result<SystemTime> {
        self.inner.accessed()
    }
    pub fn created(&self) -> std::io::Result<SystemTime> {
        self.inner.created()
    }
    pub fn as_std(&self) -> &std::fs::Metadata {
        &self.inner
    }
}
