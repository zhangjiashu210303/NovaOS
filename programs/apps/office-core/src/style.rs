//! Character / paragraph styles.
//!
//! Ported from rust-office `office-core/src/style.rs` to freestanding no_std:
//! serde derives and `String` were removed; all other semantics are kept.

/// Horizontal alignment of a paragraph.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Alignment {
    #[default]
    Left,
    Center,
    Right,
    Justify,
}

/// List marker kind for a paragraph participating in a list.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ListKind {
    Bullet,
    Numbered,
}

/// Paragraph list membership (consecutive paragraphs form a list).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ListStyle {
    pub kind: ListKind,
    /// Nesting level (0 = top). Indent/outdent adjusts this (max 8).
    pub level: u8,
}

impl ListStyle {
    pub const MAX_LEVEL: u8 = 8;
    pub fn bullet() -> Self { Self { kind: ListKind::Bullet, level: 0 } }
    pub fn numbered() -> Self { Self { kind: ListKind::Numbered, level: 0 } }
    pub fn with_level(mut self, level: u8) -> Self {
        self.level = level.min(Self::MAX_LEVEL);
        self
    }
}

/// Built-in named paragraph styles (Word / LibreOffice shortcuts).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum NamedParagraphStyle {
    #[default]
    Normal,
    Heading1,
    Heading2,
    Heading3,
}

impl NamedParagraphStyle {
    pub const ALL: &'static [NamedParagraphStyle] = &[
        NamedParagraphStyle::Normal,
        NamedParagraphStyle::Heading1,
        NamedParagraphStyle::Heading2,
        NamedParagraphStyle::Heading3,
    ];

    pub fn display_name(self) -> &'static str {
        match self {
            NamedParagraphStyle::Normal => "Normal",
            NamedParagraphStyle::Heading1 => "Heading 1",
            NamedParagraphStyle::Heading2 => "Heading 2",
            NamedParagraphStyle::Heading3 => "Heading 3",
        }
    }

    pub fn builtin_paragraph(self) -> ParagraphStyle {
        let (space_after, line_spacing) = match self {
            NamedParagraphStyle::Normal => (6.0, 1.15),
            NamedParagraphStyle::Heading1 => (14.0, 1.2),
            NamedParagraphStyle::Heading2 => (10.0, 1.2),
            NamedParagraphStyle::Heading3 => (8.0, 1.2),
        };
        ParagraphStyle {
            named: self,
            alignment: Alignment::Left,
            space_after,
            line_spacing,
            list: None,
        }
    }

    pub fn builtin_text(self) -> TextStyle {
        match self {
            NamedParagraphStyle::Normal => TextStyle::default(),
            NamedParagraphStyle::Heading1 => TextStyle {
                bold: true, italic: false, underline: false,
                font_size: 20.0, font_family: Text::from_str("Sans"),
            },
            NamedParagraphStyle::Heading2 => TextStyle {
                bold: true, italic: false, underline: false,
                font_size: 16.0, font_family: Text::from_str("Sans"),
            },
            NamedParagraphStyle::Heading3 => TextStyle {
                bold: true, italic: false, underline: false,
                font_size: 14.0, font_family: Text::from_str("Sans"),
            },
        }
    }
}

// --- fixed-capacity text --------------------------------------------------

/// A NUL-terminated, fixed-capacity UTF-8 string used instead of `String`.
#[derive(Clone)]
pub struct Text<const N: usize> {
    pub buf: [u8; N],
    pub len: usize,
}

impl<const N: usize> Text<N> {
    pub const fn new() -> Self { Self { buf: [0; N], len: 0 } }
    pub fn from_str(s: &str) -> Self {
        let mut t = Self::new();
        t.push_str(s);
        t
    }
    pub fn as_str(&self) -> &str {
        unsafe { core::str::from_utf8_unchecked(&self.buf[..self.len]) }
    }
    pub fn push_str(&mut self, s: &str) {
        for &b in s.as_bytes() {
            if self.len + 1 >= N { break; }
            self.buf[self.len] = b;
            self.len += 1;
        }
        self.buf[self.len] = 0;
    }
    pub fn clear(&mut self) { self.len = 0; self.buf[0] = 0; }
    pub fn is_empty(&self) -> bool { self.len == 0 }
    pub fn char_len(&self) -> usize { self.as_str().chars().count() }
}

impl<const N: usize> Default for Text<N> {
    fn default() -> Self { Self::new() }
}

impl<const N: usize> PartialEq for Text<N> {
    fn eq(&self, other: &Self) -> bool { self.as_str() == other.as_str() }
}
impl<const N: usize> Eq for Text<N> {}

impl<const N: usize> core::fmt::Debug for Text<N> {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        write!(f, "{:?}", self.as_str())
    }
}

/// Default text capacity for runs and links.
pub const TEXT_CAP: usize = 64;
pub type RunText = Text<TEXT_CAP>;

/// Character-level formatting applied to a run.
#[derive(Debug, Clone, PartialEq)]
pub struct TextStyle {
    pub bold: bool,
    pub italic: bool,
    pub underline: bool,
    /// Font size in points.
    pub font_size: f32,
    /// Font family name (logical; renderer maps to a concrete face).
    pub font_family: RunText,
}

impl Default for TextStyle {
    fn default() -> Self {
        Self {
            bold: false,
            italic: false,
            underline: false,
            font_size: 12.0,
            font_family: RunText::from_str("Sans"),
        }
    }
}

/// Paragraph-level formatting.
#[derive(Debug, Clone, PartialEq)]
pub struct ParagraphStyle {
    pub named: NamedParagraphStyle,
    pub alignment: Alignment,
    /// Space after the paragraph in points.
    pub space_after: f32,
    /// Line spacing multiplier (1.0 = single).
    pub line_spacing: f32,
    /// When set, this paragraph is a list item.
    pub list: Option<ListStyle>,
}

impl Default for ParagraphStyle {
    fn default() -> Self { NamedParagraphStyle::Normal.builtin_paragraph() }
}

/// Apply named-style defaults onto `style`, preserving alignment and list.
pub fn apply_named_paragraph_defaults(style: &mut ParagraphStyle, named: NamedParagraphStyle) {
    let list = style.list;
    let alignment = style.alignment;
    *style = named.builtin_paragraph();
    style.alignment = alignment;
    style.list = list;
}

/// Page geometry and margins in points.
#[derive(Debug, Clone, PartialEq)]
pub struct PageStyle {
    pub width: f32,
    pub height: f32,
    pub margin_top: f32,
    pub margin_bottom: f32,
    pub margin_left: f32,
    pub margin_right: f32,
}

impl Default for PageStyle {
    fn default() -> Self {
        // A4 at 72 dpi: 210mm x 297mm ~= 595.28 x 841.89 pt
        Self {
            width: 595.28, height: 841.89,
            margin_top: 72.0, margin_bottom: 72.0,
            margin_left: 72.0, margin_right: 72.0,
        }
    }
}

impl PageStyle {
    pub fn is_valid(&self) -> bool {
        let good = |v: f32| v.is_finite();
        good(self.width) && good(self.height) && (72.0..=2880.0).contains(&self.width) &&
        (72.0..=2880.0).contains(&self.height) &&
        [self.margin_top, self.margin_bottom, self.margin_left, self.margin_right]
            .iter().all(|v| v.is_finite() && *v >= 0.0) &&
        self.width - self.margin_left - self.margin_right >= 36.0 &&
        self.height - self.margin_top - self.margin_bottom >= 36.0
    }
    pub fn content_width(&self) -> f32 { (self.width - self.margin_left - self.margin_right).max(1.0) }
    pub fn content_height(&self) -> f32 { (self.height - self.margin_top - self.margin_bottom).max(1.0) }
}
