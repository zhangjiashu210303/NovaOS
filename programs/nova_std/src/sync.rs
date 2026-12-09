//! Synchronization primitives.  Single-threaded NVP programs need the types
//! to exist with the right API; atomic operations map to real CPU atomics and
//! locks are uncontended.

pub use core::sync::atomic;
pub use alloc::sync::Arc;

use core::cell::UnsafeCell;
use core::ops::{Deref, DerefMut};
use core::sync::atomic::{AtomicBool, Ordering};

/// A mutual exclusion primitive.
pub struct Mutex<T: ?Sized> {
    locked: AtomicBool,
    data: UnsafeCell<T>,
}

unsafe impl<T: ?Sized + Send> Send for Mutex<T> {}
unsafe impl<T: ?Sized + Send> Sync for Mutex<T> {}

impl<T> Mutex<T> {
    pub const fn new(data: T) -> Mutex<T> {
        Mutex { locked: AtomicBool::new(false), data: UnsafeCell::new(data) }
    }
    pub fn into_inner(self) -> T { self.data.into_inner() }
}

impl<T: ?Sized> Mutex<T> {
    pub fn lock(&self) -> crate::io::Result<MutexGuard<'_, T>> {
        while self.locked.swap(true, Ordering::Acquire) {
            // Single-threaded: a set flag without an owner can only mean a
            // poisoned-after-panic scenario; clear and proceed.
            self.locked.store(false, Ordering::Release);
        }
        Ok(MutexGuard { mutex: self })
    }
    pub fn try_lock(&self) -> crate::io::Result<MutexGuard<'_, T>> { self.lock() }
    pub fn get_mut(&mut self) -> &mut T { unsafe { &mut *self.data.get() } }
}

pub struct MutexGuard<'a, T: ?Sized> { mutex: &'a Mutex<T> }
impl<T: ?Sized> Deref for MutexGuard<'_, T> {
    type Target = T;
    fn deref(&self) -> &T { unsafe { &*self.mutex.data.get() } }
}
impl<T: ?Sized> DerefMut for MutexGuard<'_, T> {
    fn deref_mut(&mut self) -> &mut T { unsafe { &mut *self.mutex.data.get() } }
}
impl<T: ?Sized> Drop for MutexGuard<'_, T> {
    fn drop(&mut self) { self.mutex.locked.store(false, Ordering::Release); }
}

/// A reader-writer lock (uncontended in NVP).
pub struct RwLock<T: ?Sized> { data: UnsafeCell<T> }
unsafe impl<T: ?Sized + Send> Send for RwLock<T> {}
unsafe impl<T: ?Sized + Send + Sync> Sync for RwLock<T> {}

impl<T> RwLock<T> {
    pub const fn new(data: T) -> RwLock<T> { RwLock { data: UnsafeCell::new(data) } }
    pub fn into_inner(self) -> T { self.data.into_inner() }
}
impl<T: ?Sized> RwLock<T> {
    pub fn read(&self) -> crate::io::Result<RwLockReadGuard<'_, T>> {
        Ok(RwLockReadGuard { data: unsafe { &*self.data.get() } })
    }
    pub fn write(&self) -> crate::io::Result<RwLockWriteGuard<'_, T>> {
        Ok(RwLockWriteGuard { data: unsafe { &mut *self.data.get() } })
    }
    pub fn get_mut(&mut self) -> &mut T { unsafe { &mut *self.data.get() } }
}

pub struct RwLockReadGuard<'a, T: ?Sized> { data: &'a T }
impl<T: ?Sized> Deref for RwLockReadGuard<'_, T> { type Target = T; fn deref(&self) -> &T { self.data } }

pub struct RwLockWriteGuard<'a, T: ?Sized> { data: &'a mut T }
impl<T: ?Sized> Deref for RwLockWriteGuard<'_, T> { type Target = T; fn deref(&self) -> &T { self.data } }
impl<T: ?Sized> DerefMut for RwLockWriteGuard<'_, T> { fn deref_mut(&mut self) -> &mut T { self.data } }

/// A one-time initialization guard.
pub struct Once { done: AtomicBool }
impl Once {
    pub const fn new() -> Once { Once { done: AtomicBool::new(false) } }
    pub fn call_once<F: FnOnce()>(&self, f: F) {
        if !self.done.load(Ordering::Acquire) {
            f();
            self.done.store(true, Ordering::Release);
        }
    }
}

/// A cell holding a value initialized at most once.
pub struct OnceLock<T> { once: Once, value: UnsafeCell<Option<T>> }
unsafe impl<T: Send + Sync> Send for OnceLock<T> {}
unsafe impl<T: Send + Sync> Sync for OnceLock<T> {}

impl<T> OnceLock<T> {
    pub const fn new() -> OnceLock<T> { OnceLock { once: Once::new(), value: UnsafeCell::new(None) } }
    pub fn get(&self) -> Option<&T> {
        if self.once.done.load(Ordering::Acquire) { unsafe { (*self.value.get()).as_ref() } } else { None }
    }
    pub fn get_or_init<F: FnOnce() -> T>(&self, f: F) -> &T {
        self.once.call_once(|| unsafe { *self.value.get() = Some(f()) });
        unsafe { (*self.value.get()).as_ref().unwrap() }
    }
    pub fn set(&self, value: T) -> core::result::Result<(), T> {
        if self.once.done.load(Ordering::Acquire) { return Err(value); }
        unsafe { *self.value.get() = Some(value); }
        self.once.done.store(true, Ordering::Release);
        Ok(())
    }
}

/// A condition variable (no-op signal: single-threaded).
pub struct Condvar;
impl Condvar {
    pub const fn new() -> Condvar { Condvar }
    pub fn notify_one(&self) {}
    pub fn notify_all(&self) {}
    pub fn wait<'a, T>(&self, guard: MutexGuard<'a, T>) -> crate::io::Result<MutexGuard<'a, T>> { Ok(guard) }
}
