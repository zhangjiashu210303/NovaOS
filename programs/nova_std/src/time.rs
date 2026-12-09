//! Time types: `Duration`, `Instant`, `SystemTime`, built on ABI v4 clocks.

use crate::abi;
use core::fmt;
use core::ops::{Add, Sub};

pub use core::time::Duration;

/// A monotonic clock handle.  `now_ns` counts PIT ticks * 10ms, so the
/// resolution is 10 ms — enough for timing and deadlines.
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct Instant { nanos: u64 }

impl Instant {
    pub fn now() -> Instant {
        let f = abi::table().now_ns.unwrap_or(abi::table().ticks.unwrap());
        let nanos = unsafe { f() };
        Instant { nanos }
    }
    pub fn duration_since(&self, earlier: Instant) -> Duration {
        Duration::from_nanos(self.nanos.saturating_sub(earlier.nanos))
    }
    pub fn elapsed(&self) -> Duration { Instant::now().duration_since(*self) }
    pub fn checked_add(&self, d: Duration) -> Option<Instant> {
        self.nanos.checked_add(d.as_nanos() as u64).map(|n| Instant { nanos: n })
    }
    pub fn checked_duration_since(&self, earlier: Instant) -> Option<Duration> {
        if self.nanos >= earlier.nanos { Some(Duration::from_nanos(self.nanos - earlier.nanos)) } else { None }
    }
}

impl Add<Duration> for Instant {
    type Output = Instant;
    fn add(self, d: Duration) -> Instant { self.checked_add(d).unwrap_or(self) }
}

impl Sub<Duration> for Instant {
    type Output = Instant;
    fn sub(self, d: Duration) -> Instant { Instant { nanos: self.nanos.saturating_sub(d.as_nanos() as u64) } }
}

impl Sub<Instant> for Instant {
    type Output = Duration;
    fn sub(self, o: Instant) -> Duration { self.duration_since(o) }
}

impl fmt::Debug for Instant {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "Instant({:?})", Duration::from_nanos(self.nanos)) }
}

/// Wall-clock time since the Unix epoch, from the boot RTC.
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub struct SystemTime { millis: u64 }

pub const UNIX_EPOCH: SystemTime = SystemTime { millis: 0 };

#[derive(Clone, Copy, Debug)]
pub struct SystemTimeError(Duration);
impl SystemTimeError { pub fn duration(&self) -> Duration { self.0 } }
impl fmt::Display for SystemTimeError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "second time provided was later than self") }
}

impl SystemTime {
    pub fn now() -> SystemTime {
        let f = abi::table().now_ms.unwrap();
        SystemTime { millis: unsafe { f() } }
    }
    pub fn duration_since(&self, earlier: SystemTime) -> core::result::Result<Duration, SystemTimeError> {
        if self.millis >= earlier.millis {
            Ok(Duration::from_millis(self.millis - earlier.millis))
        } else {
            Err(SystemTimeError(Duration::from_millis(earlier.millis - self.millis)))
        }
    }
    pub fn elapsed(&self) -> core::result::Result<Duration, SystemTimeError> { SystemTime::now().duration_since(*self) }
}

impl Add<Duration> for SystemTime {
    type Output = SystemTime;
    fn add(self, d: Duration) -> SystemTime { SystemTime { millis: self.millis + d.as_millis() as u64 } }
}

impl Sub<Duration> for SystemTime {
    type Output = SystemTime;
    fn sub(self, d: Duration) -> SystemTime { SystemTime { millis: self.millis.saturating_sub(d.as_millis() as u64) } }
}

impl fmt::Debug for SystemTime {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result { write!(f, "SystemTime({} ms since epoch)", self.millis) }
}
