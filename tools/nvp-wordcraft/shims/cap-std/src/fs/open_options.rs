//! A thin wrapper over `std::fs::OpenOptions` with the builder calls
//! GridCraft's engine uses (`write`, `create_new`, and the unix-only `mode`).
use std::path::Path;

pub struct OpenOptions {
    pub(super) inner: std::fs::OpenOptions,
}

impl OpenOptions {
    pub fn new() -> Self {
        Self { inner: std::fs::OpenOptions::new() }
    }
    pub fn read(&mut self, read: bool) -> &mut Self {
        self.inner.read(read);
        self
    }
    pub fn write(&mut self, write: bool) -> &mut Self {
        self.inner.write(write);
        self
    }
    pub fn append(&mut self, append: bool) -> &mut Self {
        self.inner.append(append);
        self
    }
    pub fn truncate(&mut self, truncate: bool) -> &mut Self {
        self.inner.truncate(truncate);
        self
    }
    pub fn create(&mut self, create: bool) -> &mut Self {
        self.inner.create(create);
        self
    }
    pub fn create_new(&mut self, create_new: bool) -> &mut Self {
        self.inner.create_new(create_new);
        self
    }
    pub(super) fn open<P: AsRef<Path>>(&self, path: P) -> std::io::Result<std::fs::File> {
        self.inner.open(path)
    }
}

impl Default for OpenOptions {
    fn default() -> Self {
        Self::new()
    }
}

/// The unix `mode` setter GridCraft's engine calls under `#[cfg(unix)]`; hermit
/// never compiles that branch, but the trait must exist for type-checking when
/// the crate is inspected on a unix host.
#[cfg(unix)]
pub trait OpenOptionsExt {
    fn mode(&mut self, mode: u32) -> &mut Self;
}

#[cfg(unix)]
impl OpenOptionsExt for OpenOptions {
    fn mode(&mut self, mode: u32) -> &mut Self {
        use std::os::unix::fs::OpenOptionsExt as _;
        self.inner.mode(mode);
        self
    }
}
