//! Document tree: Document -> Section -> Block -> (Paragraph | Table | Image).
//! Ported from rust-office `office-core/src/document.rs` to no_std with fixed
//! capacities instead of Vec/String/based64/serde.

use crate::style::{PageStyle, ParagraphStyle, RunText, TextStyle};
use crate::selection::{CellAddress, DocPosition};

/// Maximum structural capacities (kept small for the freestanding heap).
pub const MAX_RUNS: usize = 4;
pub const MAX_PARAS: usize = 2;
pub const MAX_BLOCKS: usize = 16;
pub const MAX_SECTIONS: usize = 1;
pub const MAX_TABLE_ROWS: usize = 2;
pub const MAX_TABLE_COLS: usize = 2;

/// A contiguous run of text sharing the same character style.
#[derive(Debug, Clone, PartialEq)]
pub struct Run {
    pub text: RunText,
    pub style: TextStyle,
    /// Optional hyperlink URL for this run.
    pub link: RunText,
}

impl Run {
    pub fn new(text: &str, style: TextStyle) -> Self {
        Self { text: RunText::from_str(text), style, link: RunText::new() }
    }
    pub fn plain(text: &str) -> Self { Self::new(text, TextStyle::default()) }
    pub fn char_len(&self) -> usize { self.text.char_len() }
    pub fn is_empty(&self) -> bool { self.text.is_empty() }
    fn same_formatting(&self, other: &Self) -> bool {
        self.style == other.style && self.link == other.link
    }
}

/// A paragraph composed of styled runs.
#[derive(Debug, Clone, PartialEq)]
pub struct Paragraph {
    pub runs: [Run; MAX_RUNS],
    pub run_count: usize,
    pub style: ParagraphStyle,
}

impl Paragraph {
    pub fn empty() -> Self {
        Self {
            runs: core::array::from_fn(|_| Run::plain("")),
            run_count: 0,
            style: ParagraphStyle::default(),
        }
    }
    pub fn from_text(text: &str) -> Self {
        let mut p = Self::empty();
        if !text.is_empty() { p.runs[0] = Run::plain(text); p.run_count = 1; }
        p
    }
    pub fn runs(&self) -> &[Run] { &self.runs[..self.run_count] }
    pub fn runs_mut(&mut self) -> &mut [Run] { &mut self.runs[..self.run_count] }
    pub fn plain_text(&self) -> RunText {
        let mut out = RunText::new();
        for r in self.runs() { out.push_str(r.text.as_str()); }
        out
    }
    pub fn char_len(&self) -> usize { self.runs().iter().map(Run::char_len).sum() }
    pub fn is_empty(&self) -> bool { self.runs().iter().all(Run::is_empty) }

    /// Normalize empty / adjacent runs so editing stays predictable.
    pub fn normalize(&mut self) {
        // Drop empty runs.
        let mut w = 0usize;
        for i in 0..self.run_count {
            if !self.runs[i].is_empty() {
                if w != i { self.runs[w] = self.runs[i].clone(); }
                w += 1;
            }
        }
        self.run_count = w;
        // Merge adjacent runs with identical formatting.
        let mut i = 0usize;
        while i + 1 < self.run_count {
            if self.runs[i].same_formatting(&self.runs[i + 1]) {
                let next = self.runs[i + 1].clone();
                self.runs[i].text.push_str(next.text.as_str());
                let mut k = i + 1;
                while k + 1 < self.run_count {
                    self.runs[k] = self.runs[k + 1].clone();
                    k += 1;
                }
                self.run_count -= 1;
            } else {
                i += 1;
            }
        }
    }

    /// Insert `s` at a character offset within the run sequence.
    pub fn insert_text(&mut self, s: &str, offset: usize) -> bool {
        let mut remaining = offset;
        let mut target = None;
        let mut target_off = 0usize;
        for (i, r) in self.runs.iter_mut().enumerate().take(self.run_count) {
            let n = r.char_len();
            if remaining <= n {
                target = Some(i);
                target_off = remaining;
                break;
            }
            remaining -= n;
        }
        let idx = match target {
            Some(i) => i,
            None => {
                if self.run_count >= MAX_RUNS { return false; }
                self.runs[self.run_count] = Run::plain(s);
                self.run_count += 1;
                return true;
            }
        };
        // Build new text by taking chars.
        let mut out = RunText::new();
        let old = self.runs[idx].text.as_str();
        let mut ci = 0usize;
        for ch in old.chars() {
            if ci == target_off {
                for ins in s.chars() {
                    let mut b = [0u8; 4];
                    out.push_str(ins.encode_utf8(&mut b));
                }
            }
            let mut b = [0u8; 4];
            out.push_str(ch.encode_utf8(&mut b));
            ci += 1;
        }
        if target_off >= old.chars().count() {
            for ins in s.chars() {
                let mut b = [0u8; 4];
                out.push_str(ins.encode_utf8(&mut b));
            }
        }
        self.runs[idx].text = out;
        self.normalize();
        true
    }

    /// Remove one character before `offset` (backspace). Returns true if removed.
    pub fn delete_backward(&mut self, offset: usize) -> bool {
        if offset == 0 { return false; }
        let mut remaining = offset;
        let mut target = None;
        let mut target_off = 0usize;
        for (i, r) in self.runs.iter_mut().enumerate().take(self.run_count) {
            let n = r.char_len();
            if remaining <= n {
                target = Some(i);
                target_off = remaining;
                break;
            }
            remaining -= n;
        }
        let idx = match target { Some(i) => i, None => return false };
        let mut chars: [char; TEXT_CHAR_CAP] = [ '\0'; TEXT_CHAR_CAP ];
        let mut ci = 0usize;
        for ch in self.runs[idx].text.as_str().chars() {
            if ci >= TEXT_CHAR_CAP { break; }
            chars[ci] = ch; ci += 1;
        }
        if target_off == 0 || target_off > ci { return false; }
        let mut out = RunText::new();
        for j in 0..ci {
            if j + 1 == target_off { continue; }
            let mut b = [0u8; 4];
            out.push_str(chars[j].encode_utf8(&mut b));
        }
        self.runs[idx].text = out;
        self.normalize();
        true
    }

    /// Remove one character at `offset` (Delete). Returns true if removed.
    pub fn delete_forward(&mut self, offset: usize) -> bool {
        let mut remaining = offset;
        for (i, r) in self.runs.iter_mut().enumerate().take(self.run_count) {
            let n = r.char_len();
            if remaining < n {
                let mut chars: [char; TEXT_CHAR_CAP] = [ '\0'; TEXT_CHAR_CAP ];
                let mut ci = 0usize;
                for ch in r.text.as_str().chars() {
                    if ci >= TEXT_CHAR_CAP { break; }
                    chars[ci] = ch; ci += 1;
                }
                let mut out = RunText::new();
                for j in 0..ci {
                    if j == remaining { continue; }
                    let mut b = [0u8; 4];
                    out.push_str(chars[j].encode_utf8(&mut b));
                }
                r.text = out;
                self.normalize();
                return true;
            }
            remaining -= n;
        }
        false
    }
}

const TEXT_CHAR_CAP: usize = 64;

/// One cell in a table (paragraphs for MVP).
#[derive(Debug, Clone, PartialEq)]
pub struct TableCell {
    pub paragraphs: [Paragraph; MAX_PARAS],
    pub paragraph_count: usize,
}

impl TableCell {
    pub fn empty() -> Self {
        let mut c = Self {
            paragraphs: core::array::from_fn(|_| Paragraph::empty()),
            paragraph_count: 1,
        };
        c.paragraphs[0] = Paragraph::empty();
        c
    }
    pub fn from_text(text: &str) -> Self {
        let mut c = Self::empty();
        c.paragraphs[0] = Paragraph::from_text(text);
        c
    }
    pub fn plain_text(&self) -> RunText {
        let mut out = RunText::new();
        for p in self.paragraphs[..self.paragraph_count].iter() {
            out.push_str(p.plain_text().as_str());
        }
        out
    }
}

/// A table row.
#[derive(Debug, Clone, PartialEq)]
pub struct TableRow {
    pub cells: [TableCell; MAX_TABLE_COLS],
    pub cell_count: usize,
}

/// A simple grid table.
#[derive(Debug, Clone, PartialEq)]
pub struct Table {
    pub rows: [TableRow; MAX_TABLE_ROWS],
    pub row_count: usize,
    pub col_count: usize,
}

impl Table {
    pub fn new(rows: usize, cols: usize) -> Self {
        let rows = rows.max(1).min(MAX_TABLE_ROWS);
        let cols = cols.max(1).min(MAX_TABLE_COLS);
        Self {
            rows: core::array::from_fn(|_| TableRow {
                cells: core::array::from_fn(|_| TableCell::empty()),
                cell_count: cols,
            }),
            row_count: rows,
            col_count: cols,
        }
    }
    pub fn column_count(&self) -> usize { self.col_count }
    pub fn plain_text(&self) -> RunText {
        let mut out = RunText::new();
        for r in self.rows[..self.row_count].iter() {
            for c in r.cells[..r.cell_count].iter() {
                out.push_str(c.plain_text().as_str());
                out.push_str("\t");
            }
            out.push_str("\n");
        }
        out
    }
}

/// Where image bytes / path live.
#[derive(Debug, Clone, PartialEq)]
pub enum ImageSource {
    Path { path: RunText },
    Embedded { mime: RunText, data_len: usize },
}

/// An image anchored in the document flow.
#[derive(Debug, Clone, PartialEq)]
pub struct Image {
    pub source: ImageSource,
    pub alt_text: RunText,
    pub width_pt: f32,
    pub height_pt: f32,
}

impl Image {
    pub fn from_path(path: &str, width_pt: f32, height_pt: f32) -> Self {
        Self {
            source: ImageSource::Path { path: RunText::from_str(path) },
            alt_text: RunText::from_str(path),
            width_pt, height_pt,
        }
    }
}

/// Top-level flow content inside a section.
#[derive(Debug, Clone, PartialEq)]
pub enum Block {
    Paragraph(Paragraph),
    // Table variant omitted in the embedded no_std port: the Table type is
    // retained for API compatibility but the block tree stays small so the
    // document fits the freestanding kernel stack.
    Image(Image),
    PageBreak,
}

impl Block {
    pub fn as_paragraph(&self) -> Option<&Paragraph> {
        match self { Self::Paragraph(p) => Some(p), _ => None }
    }
    pub fn as_paragraph_mut(&mut self) -> Option<&mut Paragraph> {
        match self { Self::Paragraph(p) => Some(p), _ => None }
    }
    pub fn is_paragraph(&self) -> bool { matches!(self, Self::Paragraph(_)) }
}

/// A document section with its own page geometry and margin content.
#[derive(Debug, Clone, PartialEq)]
pub struct Section {
    pub blocks: [Block; MAX_BLOCKS],
    pub block_count: usize,
    pub page_style: PageStyle,
    pub header: Option<Paragraph>,
    pub footer: Option<Paragraph>,
}

impl Section {
    pub fn empty() -> Self {
        let mut s = Self {
            blocks: core::array::from_fn(|_| Block::Paragraph(Paragraph::empty())),
            block_count: 1,
            page_style: PageStyle::default(),
            header: None,
            footer: None,
        };
        s.blocks[0] = Block::Paragraph(Paragraph::empty());
        s
    }
    pub fn ensure_paragraph(&mut self) {
        if !self.blocks[..self.block_count].iter().any(Block::is_paragraph) {
            if self.block_count < MAX_BLOCKS {
                self.blocks[self.block_count] = Block::Paragraph(Paragraph::empty());
                self.block_count += 1;
            }
        }
    }
    pub fn paragraph_count(&self) -> usize {
        self.blocks[..self.block_count].iter().filter(|b| b.is_paragraph()).count()
    }
    pub fn block_index_of_paragraph(&self, paragraph: usize) -> Option<usize> {
        let mut seen = 0usize;
        for (i, block) in self.blocks[..self.block_count].iter().enumerate() {
            if block.is_paragraph() {
                if seen == paragraph { return Some(i); }
                seen += 1;
            }
        }
        None
    }
    pub fn paragraph(&self, index: usize) -> Option<&Paragraph> {
        self.block_index_of_paragraph(index)
            .and_then(|i| self.blocks[i].as_paragraph())
    }
    pub fn paragraph_mut(&mut self, index: usize) -> Option<&mut Paragraph> {
        let bi = self.block_index_of_paragraph(index)?;
        self.blocks[bi].as_paragraph_mut()
    }
}

/// Top-level document.
#[derive(Debug, Clone, PartialEq)]
pub struct Document {
    pub title: RunText,
    pub sections: [Section; MAX_SECTIONS],
    pub section_count: usize,
    pub format_version: u32,
}

impl Default for Document {
    fn default() -> Self { Self::new() }
}

impl Document {
    pub const CURRENT_FORMAT_VERSION: u32 = 3;

    pub fn new() -> Self {
        Self {
            title: RunText::new(),
            sections: core::array::from_fn(|_| Section::empty()),
            section_count: 1,
            format_version: Self::CURRENT_FORMAT_VERSION,
        }
    }

    pub fn with_text(text: &str) -> Self {
        let mut doc = Self::new();
        let sec = &mut doc.sections[0];
        sec.block_count = 0;
        if text.is_empty() {
            sec.blocks[0] = Block::Paragraph(Paragraph::empty());
            sec.block_count = 1;
        } else {
            for line in text.split('\n') {
                if sec.block_count >= MAX_BLOCKS { break; }
                sec.blocks[sec.block_count] = Block::Paragraph(Paragraph::from_text(line));
                sec.block_count += 1;
            }
        }
        doc
    }

    pub fn main_section(&self) -> &Section { &self.sections[0] }
    pub fn main_section_mut(&mut self) -> &mut Section { &mut self.sections[0] }
    pub fn section_count(&self) -> usize { self.section_count.max(1) }
    pub fn blocks(&self) -> &[Block] { &self.main_section().blocks[..self.main_section().block_count] }
    pub fn blocks_mut(&mut self) -> &mut [Block] {
        let s = self.main_section_mut();
        &mut s.blocks[..s.block_count]
    }

    pub fn locate_paragraph(&self, global: usize) -> Option<(usize, usize)> {
        let mut remaining = global;
        for (si, section) in self.sections[..self.section_count].iter().enumerate() {
            let n = section.paragraph_count();
            if remaining < n { return Some((si, remaining)); }
            remaining -= n;
        }
        None
    }

    pub fn paragraph_offset_of_section(&self, section_index: usize) -> usize {
        self.sections[..section_index.min(self.section_count)].iter()
            .map(Section::paragraph_count).sum()
    }

    pub fn block_loc_of_paragraph(&self, global: usize) -> Option<(usize, usize)> {
        let (si, local) = self.locate_paragraph(global)?;
        let bi = self.sections.get(si)?.block_index_of_paragraph(local)?;
        Some((si, bi))
    }

    pub fn paragraph_count(&self) -> usize {
        self.sections[..self.section_count].iter().map(Section::paragraph_count).sum()
    }
    pub fn paragraph(&self, index: usize) -> Option<&Paragraph> {
        let (si, local) = self.locate_paragraph(index)?;
        self.sections.get(si)?.paragraph(local)
    }
    pub fn paragraph_mut(&mut self, index: usize) -> Option<&mut Paragraph> {
        let (si, local) = self.locate_paragraph(index)?;
        self.sections.get_mut(si)?.paragraph_mut(local)
    }

    // Tables are omitted from the embedded block tree (see `Block`), so cell
    // addressing is not available in this no_std port.
    pub fn cell_paragraph(&self, _addr: CellAddress) -> Option<&Paragraph> { None }
    pub fn cell_paragraph_mut(&mut self, _addr: CellAddress) -> Option<&mut Paragraph> { None }

    pub fn page_style(&self) -> &PageStyle { &self.main_section().page_style }
    pub fn header(&self) -> Option<&Paragraph> { self.main_section().header.as_ref() }
    pub fn footer(&self) -> Option<&Paragraph> { self.main_section().footer.as_ref() }

    pub fn link_at(&self, pos: DocPosition) -> Option<&str> {
        let para = self.paragraph(pos.paragraph)?;
        let total = para.char_len();
        let mut offset = pos.offset;
        if offset >= total && total > 0 { offset = total - 1; }
        let mut cur = 0usize;
        for run in para.runs() {
            let len = run.char_len();
            if offset < cur + len {
                return if run.link.is_empty() { None } else { Some(run.link.as_str()) };
            }
            cur += len;
        }
        None
    }

    pub fn plain_text(&self) -> RunText {
        let mut out = RunText::new();
        for section in self.sections[..self.section_count].iter() {
            for block in section.blocks[..section.block_count].iter() {
                match block {
                    Block::Paragraph(p) => out.push_str(p.plain_text().as_str()),
                    Block::Image(img) => { out.push_str("["); out.push_str(img.alt_text.as_str()); out.push_str("]"); },
                    Block::PageBreak => {}
                }
                out.push_str("\n");
            }
        }
        out
    }

    pub fn word_count(&self) -> usize {
        let text = self.plain_text();
        let mut n = 0usize;
        let mut in_word = false;
        for ch in text.as_str().chars() {
            if ch.is_whitespace() {
                if in_word { n += 1; in_word = false; }
            } else { in_word = true; }
        }
        if in_word { n += 1; }
        n
    }

    pub fn char_count(&self) -> usize {
        self.sections[..self.section_count].iter()
            .flat_map(|s| s.blocks[..s.block_count].iter())
            .filter_map(Block::as_paragraph)
            .map(Paragraph::char_len).sum()
    }
}
