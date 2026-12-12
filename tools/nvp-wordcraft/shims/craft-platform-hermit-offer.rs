//! The offer on NovaOS (hermit).
//!
//! There is no system clipboard on bare metal: no X11, no Wayland, no pasteboard.
//! The clipboard the hosted UI uses is the host's (`craft_platform::Clipboard`
//! over an in-process buffer), so an *offer* here is what arboard's shim holds
//! and nothing more: no side formats, no owner marker, and no way to tell
//! ownership. Every function therefore answers "nothing extra", which is exactly
//! what a single-process clipboard can honestly report.

use super::{ClipboardError, Plan, arboard_write};

/// Nothing is cached between calls: there is no selection to query.
pub(super) struct State;

impl State {
    pub(super) fn new() -> Self {
        State
    }

    /// Forget the last write. Nothing to forget.
    pub(super) fn forget(&mut self) {}
}

/// Writes the primary shape through arboard's in-process buffer.
pub(super) fn write(handle: &mut arboard::Clipboard, _state: &mut State, plan: &Plan<'_>, _owner: &[u8]) -> Result<usize, ClipboardError> {
    arboard_write(handle, plan).map(|(index, _)| index)
}

/// No RTF: the buffer holds text, and RTF is a second format beside it.
pub(super) fn rtf(_state: &mut State, _limit: u64) -> Result<Option<Vec<u8>>, ClipboardError> {
    Ok(None)
}

/// No formats on offer beyond what arboard holds.
pub(super) fn formats(_state: &mut State) -> Vec<String> {
    Vec::new()
}

/// Ownership can't be told apart in a single address space.
pub(super) fn owns(_state: &mut State, _owner: &[u8]) -> Option<bool> {
    None
}
