//! office-core-nova - no_std port of rust-office's document model and editing
//! engine for the NovaOS freestanding environment.
//!
//! Upstream: https://github.com/rsasaki0109/rust-office (MIT OR Apache-2.0)
//! Adapted by the NovaOS project: `serde`/`String`/`Vec`/GUI deps replaced with
//! fixed-capacity, allocation-free equivalents; public API names preserved.
//! The original license and attribution are reproduced in office-core/LICENSE.

#![no_std]

mod document;
mod editor;
pub mod selection;
pub mod style;

pub use document::{
    Block, Document, Image, ImageSource, Paragraph,
    Run, Section, Table, TableCell, TableRow,
    MAX_BLOCKS, MAX_PARAS, MAX_RUNS, MAX_SECTIONS,
};
pub use editor::{DocumentEditor, EditError};
pub use selection::{CellAddress, DocPosition, EditFocus, Selection};
pub use style::{
    Alignment, ListKind, ListStyle, NamedParagraphStyle, PageStyle,
    ParagraphStyle, RunText, TextStyle,
};
