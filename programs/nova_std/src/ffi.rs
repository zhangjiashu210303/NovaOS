//! `std::ffi` compatibility — re-exports core::ffi (CStr/CString live in alloc).
pub use core::ffi::{
    c_char, c_double, c_float, c_int, c_long, c_longlong, c_schar, c_short,
    c_uchar, c_uint, c_ulong, c_ulonglong, c_ushort, c_void,
    CStr, FromBytesWithNulError,
};
pub use alloc::ffi::{CString, NulError, IntoStringError};

/// OsStr/OsString in NovaOS are plain UTF-8 byte strings.
pub use crate::path::{OsStr, OsString};
