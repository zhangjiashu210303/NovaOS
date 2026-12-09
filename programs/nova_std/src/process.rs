//! Process control: exit, abort, id.

use crate::abi;

/// Exit the process with the given status code.  Never returns.
pub fn exit(code: i32) -> ! { abi::raw_exit(code) }

/// Terminate abnormally.
pub fn abort() -> ! { abi::raw_exit(134) }

/// A pseudo process id (NovaOS runs one NVP program at a time in this ABI).
pub fn id() -> u32 { 1 }

pub struct ExitCode(u8);
impl ExitCode {
    pub const SUCCESS: ExitCode = ExitCode(0);
    pub const FAILURE: ExitCode = ExitCode(1);
    pub fn new(code: u8) -> ExitCode { ExitCode(code) }
}
impl core::fmt::Debug for ExitCode {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result { write!(f, "ExitCode({})", self.0) }
}
