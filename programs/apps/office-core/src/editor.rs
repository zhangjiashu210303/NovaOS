//! Document editing engine: selection, undo/redo, text/style editing.
//! Ported from rust-office `office-core/src/editor.rs` to no_std with a fixed
//! depth snapshot stack.  Public method names match upstream.

use crate::document::*;
use crate::selection::*;
use crate::style::*;

/// Errors from editing operations.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EditError {
    InvalidParagraph,
    InvalidOffset,
    EmptyDocument,
    InvalidCell,
    InvalidReplacement,
    InvalidSection,
    InvalidPageStyle,
}

const UNDO_DEPTH: usize = 6;

// Snapshots store the document as plain text instead of a full Document tree.
// This keeps the editor small enough for the freestanding kernel stack while
// preserving the upstream undo/redo semantics for text editing.
#[derive(Clone)]
struct Snapshot {
    text: RunText,
    selection: Selection,
    edit_focus: EditFocus,
}

/// GUI-free editing engine over a `Document`.
#[derive(Clone)]
pub struct DocumentEditor {
    document: Document,
    selection: Selection,
    edit_focus: EditFocus,
    typing_style: TextStyle,
    undo_stack: [Snapshot; UNDO_DEPTH],
    undo_len: usize,
    redo_stack: [Snapshot; UNDO_DEPTH],
    redo_len: usize,
    dirty: bool,
}

impl DocumentEditor {
    pub fn new(document: Document) -> Self {
        Self {
            document,
            selection: Selection::default(),
            edit_focus: EditFocus::Body,
            typing_style: TextStyle::default(),
            undo_stack: core::array::from_fn(|_| Snapshot {
                text: RunText::new(), selection: Selection::default(), edit_focus: EditFocus::Body,
            }),
            undo_len: 0,
            redo_stack: core::array::from_fn(|_| Snapshot {
                text: RunText::new(), selection: Selection::default(), edit_focus: EditFocus::Body,
            }),
            redo_len: 0,
            dirty: false,
        }
    }

    // --- accessors --------------------------------------------------------
    pub fn document(&self) -> &Document { &self.document }
    pub fn document_mut(&mut self) -> &mut Document { &mut self.document }
    pub fn selection(&self) -> Selection { self.selection }
    pub fn edit_focus(&self) -> EditFocus { self.edit_focus }
    pub fn typing_style(&self) -> &TextStyle { &self.typing_style }
    pub fn is_dirty(&self) -> bool { self.dirty }
    pub fn mark_clean(&mut self) { self.dirty = false; }
    pub fn can_undo(&self) -> bool { self.undo_len > 0 }
    pub fn can_redo(&self) -> bool { self.redo_len > 0 }
    pub fn current_section(&self) -> usize {
        section_of(&self.document, self.selection.focus.paragraph)
    }
    pub fn current_named_paragraph_style(&self) -> NamedParagraphStyle {
        self.document.paragraph(self.selection.focus.paragraph)
            .map(|p| p.style.named).unwrap_or(NamedParagraphStyle::Normal)
    }

    // --- focus ------------------------------------------------------------
    pub fn focus_body(&mut self) { self.edit_focus = EditFocus::Body; }
    pub fn focus_cell(&mut self, addr: CellAddress, offset: usize) -> Result<(), EditError> {
        if self.document.cell_paragraph(addr).is_none() { return Err(EditError::InvalidCell); }
        self.edit_focus = EditFocus::Cell(addr);
        self.selection.focus = DocPosition::new(self.selection.focus.paragraph, offset);
        Ok(())
    }
    pub fn focus_header(&mut self, offset: usize) {
        self.edit_focus = EditFocus::Header(0);
        self.selection.focus.offset = offset;
    }
    pub fn focus_footer(&mut self, offset: usize) {
        self.edit_focus = EditFocus::Footer(0);
        self.selection.focus.offset = offset;
    }
    pub fn set_selection(&mut self, selection: Selection) { self.selection = selection; }
    pub fn select_all(&mut self) {
        let last = self.document.paragraph_count().saturating_sub(1);
        let end = self.document.paragraph(last).map(|p| p.char_len()).unwrap_or(0);
        self.selection = Selection {
            anchor: DocPosition::zero(),
            focus: DocPosition::new(last, end),
        };
    }

    // --- undo / redo ------------------------------------------------------
    fn take_snapshot(&self) -> Snapshot {
        Snapshot {
            text: self.document.plain_text(),
            selection: self.selection,
            edit_focus: self.edit_focus,
        }
    }
    fn apply_snapshot(&mut self, snap: &Snapshot) {
        self.document = Document::with_text(snap.text.as_str());
        self.selection = snap.selection;
        self.edit_focus = snap.edit_focus;
    }
    fn push_undo(&mut self) {
        let snap = self.take_snapshot();
        if self.undo_len < UNDO_DEPTH {
            self.undo_stack[self.undo_len] = snap;
        } else {
            for i in 0..UNDO_DEPTH - 1 { self.undo_stack[i] = self.undo_stack[i + 1].clone(); }
            self.undo_stack[UNDO_DEPTH - 1] = snap;
        }
        self.undo_len = self.undo_len.saturating_add(1).min(UNDO_DEPTH);
        self.redo_len = 0;
    }
    pub fn undo(&mut self) -> bool {
        if self.undo_len == 0 { return false; }
        self.undo_len -= 1;
        let snap = self.undo_stack[self.undo_len].clone();
        let redo = self.take_snapshot();
        if self.redo_len < UNDO_DEPTH { self.redo_stack[self.redo_len] = redo; self.redo_len += 1; }
        self.apply_snapshot(&snap);
        self.dirty = true;
        true
    }
    pub fn redo(&mut self) -> bool {
        if self.redo_len == 0 { return false; }
        self.redo_len -= 1;
        let snap = self.redo_stack[self.redo_len].clone();
        let undo = self.take_snapshot();
        if self.undo_len < UNDO_DEPTH { self.undo_stack[self.undo_len] = undo; self.undo_len += 1; }
        self.apply_snapshot(&snap);
        self.dirty = true;
        true
    }

    // --- target paragraph helper -----------------------------------------
    fn target_paragraph_mut(&mut self) -> Option<&mut Paragraph> {
        let pos = self.selection.focus;
        if self.edit_focus.is_body() {
            self.document.paragraph_mut(pos.paragraph)
        } else if let Some(addr) = self.edit_focus.cell() {
            self.document.cell_paragraph_mut(addr)
        } else {
            None
        }
    }

    // --- insert / delete --------------------------------------------------
    pub fn insert_text(&mut self, text: &str) -> Result<(), EditError> {
        if !self.selection.is_collapsed() { self.delete_selection()?; }
        self.push_undo();
        let pos = self.selection.focus;
        let mut insert_at = pos;
        let mut chars_iter = text.chars().peekable();
        while let Some(ch) = chars_iter.next() {
            if ch == '\n' || ch == '\r' {
                if ch == '\r' && chars_iter.peek() == Some(&'\n') { chars_iter.next(); }
                self.split_paragraph(insert_at)?;
                insert_at = DocPosition::new(insert_at.paragraph + 1, 0);
                continue;
            }
            let mut buf = [0u8; 4];
            let s = ch.encode_utf8(&mut buf);
            let para = self.target_paragraph_mut().ok_or(EditError::InvalidParagraph)?;
            if !para.insert_text(s, insert_at.offset) {
                return Err(EditError::InvalidOffset);
            }
            insert_at.offset += 1;
        }
        self.selection.focus = insert_at;
        self.selection.anchor = insert_at;
        self.dirty = true;
        Ok(())
    }

    pub fn paste_text(&mut self, text: &str) -> Result<(), EditError> {
        self.insert_text(text)
    }

    fn split_paragraph(&mut self, at: DocPosition) -> Result<(), EditError> {
        if self.edit_focus.is_single_paragraph() { return Ok(()); }
        let sec_idx = section_of(&self.document, at.paragraph);
        let local = at.paragraph - self.document.paragraph_offset_of_section(sec_idx);
        let block_idx = self.document.sections[sec_idx].block_index_of_paragraph(local)
            .ok_or(EditError::InvalidParagraph)?;
        let section = &mut self.document.sections[sec_idx];
        if section.block_count >= MAX_BLOCKS { return Err(EditError::InvalidParagraph); }
        // Shift blocks after block_idx down by one.
        let mut k = section.block_count;
        while k > block_idx + 1 {
            section.blocks[k] = section.blocks[k - 1].clone();
            k -= 1;
        }
        section.block_count += 1;
        // Split the paragraph at the caret.
        let old = section.blocks[block_idx].as_paragraph().cloned()
            .ok_or(EditError::InvalidParagraph)?;
        let mut left = old.clone();
        let mut right = Paragraph::empty();
        right.style = old.style.clone();
        let mut chars: [char; 64] = ['\0'; 64];
        let mut ci = 0usize;
        for r in old.runs() {
            for ch in r.text.as_str().chars() {
                if ci < 64 { chars[ci] = ch; ci += 1; }
            }
        }
        let split = at.offset.min(ci);
        let mut lt = RunText::new(); let mut rt = RunText::new();
        for j in 0..ci {
            let mut b = [0u8; 4];
            if j < split { lt.push_str(chars[j].encode_utf8(&mut b)); }
            else { rt.push_str(chars[j].encode_utf8(&mut b)); }
        }
        left.runs[0] = Run::new(lt.as_str(), left.runs[0].style.clone());
        left.run_count = 1;
        right.runs[0] = Run::new(rt.as_str(), right.runs[0].style.clone());
        right.run_count = 1;
        left.normalize(); right.normalize();
        section.blocks[block_idx] = Block::Paragraph(left);
        section.blocks[block_idx + 1] = Block::Paragraph(right);
        Ok(())
    }

    fn delete_selection(&mut self) -> Result<(), EditError> {
        let start = self.selection.start();
        let end = self.selection.end();
        if start == end { return Ok(()); }
        // Simple implementation: collapse by deleting backward from end.
        while self.selection.focus > start {
            self.delete_backward()?;
        }
        Ok(())
    }

    pub fn delete_backward(&mut self) -> Result<(), EditError> {
        if !self.selection.is_collapsed() {
            self.push_undo();
            self.delete_selection()?;
            return Ok(());
        }
        let pos = self.selection.focus;
        if pos.offset == 0 {
            if pos.paragraph == 0 { return Ok(()); }
            // Merge with previous paragraph.
            self.push_undo();
            let sec_idx = section_of(&self.document, pos.paragraph);
            let local = pos.paragraph - self.document.paragraph_offset_of_section(sec_idx);
            let bi = self.document.sections[sec_idx].block_index_of_paragraph(local)
                .ok_or(EditError::InvalidParagraph)?;
            if bi == 0 { return Ok(()); }
            let section = &mut self.document.sections[sec_idx];
            let prev = section.blocks[bi - 1].as_paragraph().cloned().unwrap_or_else(Paragraph::empty);
            let cur = section.blocks[bi].as_paragraph().cloned().unwrap_or_else(Paragraph::empty);
            let join_off = prev.char_len();
            let mut merged = prev;
            let mut text = merged.plain_text();
            text.push_str(cur.plain_text().as_str());
            merged.runs[0] = Run::new(text.as_str(), merged.runs[0].style.clone());
            merged.run_count = 1;
            merged.normalize();
            // Remove current block, shift up.
            let mut k = bi;
            while k + 1 < section.block_count {
                section.blocks[k] = section.blocks[k + 1].clone();
                k += 1;
            }
            section.block_count -= 1;
            section.blocks[bi - 1] = Block::Paragraph(merged);
            self.selection.focus = DocPosition::new(pos.paragraph - 1, join_off);
            self.selection.anchor = self.selection.focus;
            self.dirty = true;
            return Ok(());
        }
        self.push_undo();
        let para = self.target_paragraph_mut().ok_or(EditError::InvalidParagraph)?;
        if !para.delete_backward(pos.offset) { return Err(EditError::InvalidOffset); }
        self.selection.focus.offset -= 1;
        self.selection.anchor = self.selection.focus;
        self.dirty = true;
        Ok(())
    }

    pub fn delete_forward(&mut self) -> Result<(), EditError> {
        if !self.selection.is_collapsed() {
            self.push_undo();
            self.delete_selection()?;
            return Ok(());
        }
        let pos = self.selection.focus;
        let para_len = self.document.paragraph(pos.paragraph).map(|p| p.char_len()).unwrap_or(0);
        if pos.offset >= para_len {
            // Merge next paragraph into current.
            let next = pos.paragraph + 1;
            if self.document.paragraph(next).is_none() { return Ok(()); }
            self.selection.focus = DocPosition::new(next, 0);
            self.selection.anchor = self.selection.focus;
            return self.delete_backward();
        }
        self.push_undo();
        let para = self.target_paragraph_mut().ok_or(EditError::InvalidParagraph)?;
        if !para.delete_forward(pos.offset) { return Err(EditError::InvalidOffset); }
        self.dirty = true;
        Ok(())
    }

    pub fn cut(&mut self) -> Result<RunText, EditError> {
        let text = self.selected_text();
        if !self.selection.is_collapsed() {
            self.push_undo();
            self.delete_selection()?;
        }
        Ok(text)
    }

    // --- caret movement ---------------------------------------------------
    pub fn move_left(&mut self, extend: bool) {
        let mut pos = self.selection.focus;
        if pos.offset > 0 { pos.offset -= 1; }
        else if pos.paragraph > 0 {
            pos.paragraph -= 1;
            pos.offset = self.document.paragraph(pos.paragraph).map(|p| p.char_len()).unwrap_or(0);
        }
        self.set_caret(pos, extend);
    }
    pub fn move_right(&mut self, extend: bool) {
        let mut pos = self.selection.focus;
        let len = self.document.paragraph(pos.paragraph).map(|p| p.char_len()).unwrap_or(0);
        if pos.offset < len { pos.offset += 1; }
        else if self.document.paragraph(pos.paragraph + 1).is_some() {
            pos.paragraph += 1; pos.offset = 0;
        }
        self.set_caret(pos, extend);
    }
    pub fn move_up(&mut self, extend: bool) {
        let pos = self.selection.focus;
        if pos.paragraph > 0 {
            self.set_caret(DocPosition::new(pos.paragraph - 1, pos.offset.min(
                self.document.paragraph(pos.paragraph - 1).map(|p| p.char_len()).unwrap_or(0))), extend);
        }
    }
    pub fn move_down(&mut self, extend: bool) {
        let pos = self.selection.focus;
        if self.document.paragraph(pos.paragraph + 1).is_some() {
            self.set_caret(DocPosition::new(pos.paragraph + 1, pos.offset.min(
                self.document.paragraph(pos.paragraph + 1).map(|p| p.char_len()).unwrap_or(0))), extend);
        }
    }
    pub fn move_home(&mut self, extend: bool) {
        let pos = DocPosition::new(self.selection.focus.paragraph, 0);
        self.set_caret(pos, extend);
    }
    pub fn move_end(&mut self, extend: bool) {
        let p = self.selection.focus.paragraph;
        let len = self.document.paragraph(p).map(|x| x.char_len()).unwrap_or(0);
        self.set_caret(DocPosition::new(p, len), extend);
    }
    fn set_caret(&mut self, pos: DocPosition, extend: bool) {
        self.selection.focus = pos;
        if !extend { self.selection.anchor = pos; }
    }

    // --- text selection / copy -------------------------------------------
    pub fn selected_text(&self) -> RunText {
        let mut out = RunText::new();
        if self.selection.is_collapsed() { return out; }
        let start = self.selection.start();
        let end = self.selection.end();
        for pi in start.paragraph..=end.paragraph {
            let para = match self.document.paragraph(pi) { Some(p) => p, None => break };
            let text = para.plain_text();
            let chars: alloc_chars::Chars = alloc_chars::Chars::new(text.as_str());
            let from = if pi == start.paragraph { start.offset } else { 0 };
            let to = if pi == end.paragraph { end.offset } else { chars.count() };
            for (i, ch) in chars.iter().enumerate() {
                if i >= from && i < to {
                    let mut b = [0u8; 4];
                    out.push_str(ch.encode_utf8(&mut b));
                }
            }
            if pi < end.paragraph { out.push_str("\n"); }
        }
        out
    }
    pub fn copy_text(&self) -> RunText { self.selected_text() }

    // --- styles -----------------------------------------------------------
    pub fn set_alignment(&mut self, alignment: Alignment) -> Result<(), EditError> {
        self.push_undo();
        let start = self.selection.start().paragraph;
        let end = self.selection.end().paragraph;
        for pi in start..=end {
            if let Some(p) = self.document.paragraph_mut(pi) { p.style.alignment = alignment; }
        }
        self.dirty = true;
        Ok(())
    }
    pub fn set_named_paragraph_style(&mut self, named: NamedParagraphStyle) -> Result<(), EditError> {
        self.push_undo();
        let pi = self.selection.focus.paragraph;
        if let Some(p) = self.document.paragraph_mut(pi) {
            apply_named_paragraph_defaults(&mut p.style, named);
            for r in p.runs_mut() { r.style = named.builtin_text(); }
        }
        self.dirty = true;
        Ok(())
    }
    pub fn toggle_list(&mut self, kind: ListKind) -> Result<(), EditError> {
        self.push_undo();
        let pi = self.selection.focus.paragraph;
        if let Some(p) = self.document.paragraph_mut(pi) {
            p.style.list = match p.style.list {
                Some(ls) if ls.kind == kind => None,
                Some(ls) => Some(ListStyle { kind, level: ls.level }),
                None => Some(ListStyle { kind, level: 0 }),
            };
        }
        self.dirty = true;
        Ok(())
    }
    pub fn toggle_bullet_list(&mut self) -> Result<(), EditError> { self.toggle_list(ListKind::Bullet) }
    pub fn toggle_numbered_list(&mut self) -> Result<(), EditError> { self.toggle_list(ListKind::Numbered) }
    pub fn indent_list(&mut self) -> Result<(), EditError> {
        self.push_undo();
        let pi = self.selection.focus.paragraph;
        if let Some(p) = self.document.paragraph_mut(pi) {
            if let Some(ls) = p.style.list.as_mut() { ls.level = (ls.level + 1).min(ListStyle::MAX_LEVEL); }
        }
        self.dirty = true; Ok(())
    }
    pub fn outdent_list(&mut self) -> Result<(), EditError> {
        self.push_undo();
        let pi = self.selection.focus.paragraph;
        if let Some(p) = self.document.paragraph_mut(pi) {
            if let Some(ls) = p.style.list.as_mut() { ls.level = ls.level.saturating_sub(1); }
        }
        self.dirty = true; Ok(())
    }

    pub fn toggle_bold(&mut self) {
        self.push_undo();
        self.typing_style.bold = !self.typing_style.bold;
        let pi = self.selection.focus.paragraph;
        if !self.selection.is_collapsed() {
            let s = self.selection.start(); let e = self.selection.end();
            for p in s.paragraph..=e.paragraph {
                if let Some(par) = self.document.paragraph_mut(p) {
                    for r in par.runs_mut() { r.style.bold = self.typing_style.bold; }
                }
            }
        } else if let Some(p) = self.document.paragraph_mut(pi) {
            for r in p.runs_mut() { r.style.bold = self.typing_style.bold; }
        }
        self.dirty = true;
    }
    pub fn toggle_italic(&mut self) {
        self.push_undo();
        self.typing_style.italic = !self.typing_style.italic;
        let pi = self.selection.focus.paragraph;
        if let Some(p) = self.document.paragraph_mut(pi) {
            for r in p.runs_mut() { r.style.italic = self.typing_style.italic; }
        }
        self.dirty = true;
    }
    pub fn toggle_underline(&mut self) {
        self.push_undo();
        self.typing_style.underline = !self.typing_style.underline;
        let pi = self.selection.focus.paragraph;
        if let Some(p) = self.document.paragraph_mut(pi) {
            for r in p.runs_mut() { r.style.underline = self.typing_style.underline; }
        }
        self.dirty = true;
    }
    pub fn set_font_size(&mut self, size: f32) {
        self.typing_style.font_size = size.clamp(6.0, 96.0);
    }
    pub fn link_at(&self, pos: DocPosition) -> Option<&str> { self.document.link_at(pos) }
    pub fn set_hyperlink(&mut self, url: Option<&str>) -> Result<(), EditError> {
        if self.selection.is_collapsed() { return Ok(()); }
        self.push_undo();
        let s = self.selection.start(); let e = self.selection.end();
        for p in s.paragraph..=e.paragraph {
            if let Some(par) = self.document.paragraph_mut(p) {
                for r in par.runs_mut() {
                    r.link = match url { Some(u) => RunText::from_str(u), None => RunText::new() };
                }
            }
        }
        self.dirty = true; Ok(())
    }

    // --- page / section ---------------------------------------------------
    pub fn set_header_text(&mut self, text: &str) -> Result<(), EditError> {
        self.push_undo();
        let p = if text.is_empty() { Paragraph::empty() } else { Paragraph::from_text(text) };
        self.document.main_section_mut().header = Some(p);
        self.dirty = true; Ok(())
    }
    pub fn set_footer_text(&mut self, text: &str) -> Result<(), EditError> {
        self.push_undo();
        let p = if text.is_empty() { Paragraph::empty() } else { Paragraph::from_text(text) };
        self.document.main_section_mut().footer = Some(p);
        self.dirty = true; Ok(())
    }

    // --- document replace / restore / new ---------------------------------
    pub fn replace_document(&mut self, document: Document) {
        self.document = document;
        self.selection = Selection::default();
        self.edit_focus = EditFocus::Body;
        self.typing_style = TextStyle::default();
        self.undo_len = 0; self.redo_len = 0;
        self.dirty = false;
    }
    pub fn restore_unsaved_document(&mut self, document: Document) {
        self.replace_document(document);
        self.dirty = true;
    }
    pub fn new_document(&mut self) { self.replace_document(Document::new()); }
}

impl Default for DocumentEditor {
    fn default() -> Self { Self::new(Document::new()) }
}

fn section_of(doc: &Document, paragraph: usize) -> usize {
    let mut remaining = paragraph;
    for (si, section) in doc.sections[..doc.section_count].iter().enumerate() {
        let n = section.paragraph_count();
        if remaining < n { return si; }
        remaining -= n;
    }
    doc.section_count.saturating_sub(1)
}

/// Tiny helper to iterate chars without allocating.
mod alloc_chars {
    pub struct Chars<'a> { s: &'a str }
    impl<'a> Chars<'a> {
        pub fn new(s: &'a str) -> Self { Self { s } }
        pub fn count(&self) -> usize { self.s.chars().count() }
        pub fn iter(&self) -> core::str::Chars<'a> { self.s.chars() }
    }
}
