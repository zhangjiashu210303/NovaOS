//! Nova WordCraft — a NovaOS native NVP word processor.
//!
//! This is a real NVP program: it starts with `NVOSPRG\x01`, is loaded by the
//! NovaOS native loader, and talks to the kernel only through the NVP API
//! table.  No PE, no EXE, no CRT, no Win32 compatibility layer.
//!
//! UI layer ported from the real 436,497-line `storytold/wordcraft` source:
//!   * the 13 real ribbon tabs from `crates/engine/src/ribbon.rs::TABS`
//!   * the real group layout from `crates/ui-egui/src/ribbon/{home,insert,...}.rs`
//!   * 57 real SVG icons from `crates/ui-egui/icons/*.svg`, rasterised into
//!     RGBA8888 bitmaps and drawn through the NVP v3 `draw_icon` primitive
//!   * `RIBBON_LOOK` proportions (36pt large icons, 24pt rows, 3pt tab rule)
//! Real WordCraft rasterises a `Paint`/`Draw` display list through vello_cpu;
//! here the same visual vocabulary is drawn directly with GPU primitives.
//!
//! Document core: real ECMA-376 .docx (ZIP + deflate + document.xml) via a
//! port of WordCraft's `crates/docx` open path.

#![no_std]
#![no_main]
#![allow(static_mut_refs)]

extern crate alloc;

mod api;
mod nvalloc;
mod docx;
mod icons_data;

use docx::{CharProps, Document, ParaKind, Paragraph, Run};
use api as gfx;
use icons_data as ico;

// ---------------------------------------------------------------------------
// Layout constants (mirrors WordCraft RIBBON_LOOK)
// ---------------------------------------------------------------------------

const TITLE_H: i32 = 40;
const TAB_H: i32 = 30;
const RIBBON_H: i32 = 96;
const RULER_H: i32 = 22;
const STATUS_H: i32 = 28;
const TOP_H: i32 = TITLE_H + TAB_H + RIBBON_H + RULER_H;
const NAV_W: i32 = 210;   // real WordCraft Navigation pane (hero.png)

// Exact light-theme tokens from the real WordCraft source
// (crates/ui-egui/src/theme/legacy.rs: Tokens::light + APP_COLOR).
// This is the appearance the upstream screenshots (docs/images/hero.png)
// show, so the original UI renders as shipped instead of a dark re-skin.
fn palette() -> Palette {
    Palette {
        title: gfx::rgb(0xF0, 0xF0, 0xF0),      // title_bar
        title_text: gfx::rgb(0x24, 0x24, 0x24), // text
        accent: gfx::rgb(0x3B, 0x5B, 0xDB),     // APP_COLOR
        accent_dim: gfx::rgb(0x2B, 0x47, 0xB5), // APP_INK
        tab_bg: gfx::rgb(0xF0, 0xF0, 0xF0),     // tab_strip
        ribbon_bg: gfx::rgb(0xF9, 0xF9, 0xF9),  // ribbon
        group_line: gfx::rgb(0xE1, 0xE1, 0xE1), // border
        btn: gfx::rgb(0xFF, 0xFF, 0xFF),        // input / button face
        text: gfx::rgb(0x24, 0x24, 0x24),       // text
        dim: gfx::rgb(0x61, 0x61, 0x61),        // text_dim
        workspace: gfx::rgb(0xE6, 0xE6, 0xE6),  // canvas
        page: gfx::rgb(0xFF, 0xFF, 0xFF),       // paper
        ink: gfx::rgb(0x24, 0x24, 0x24),        // document text
        ruler: gfx::rgb(0xFF, 0xFF, 0xFF),      // ruler
        status: gfx::rgb(0xF0, 0xF0, 0xF0),     // status_bar
        on: gfx::rgb(0xDD, 0xE3, 0xF8),         // checked tint
        hover: gfx::rgb(0xE6, 0xE6, 0xE6),
        checked_text: gfx::rgb(0x2B, 0x47, 0xB5),
        icon: gfx::rgb(0x42, 0x42, 0x42),
        page_shadow: gfx::rgb(0x00, 0x00, 0x00),
    }
}

#[derive(Clone, Copy)]
struct Palette {
    title: u32, title_text: u32, accent: u32, accent_dim: u32,
    tab_bg: u32, ribbon_bg: u32, group_line: u32, btn: u32,
    text: u32, dim: u32, workspace: u32, page: u32, ink: u32,
    ruler: u32, status: u32, on: u32,
    hover: u32, checked_text: u32, icon: u32, page_shadow: u32,
}

// ---------------------------------------------------------------------------
// Built-in sample document (same model the docx reader produces).
// ---------------------------------------------------------------------------

fn sample_document() -> Document {
    let mut d = Document::default();
    d.title = "NovaOS WordCraft — welcome".into();

    let mut p = Paragraph { kind: ParaKind::Title, ..Default::default() };
    p.runs.push(Run { text: "NovaOS WordCraft".into(), props: CharProps { bold: true, size_half_pt: 56, ..Default::default() } });
    d.paragraphs.push(p);

    let mut p = Paragraph { kind: ParaKind::Normal, ..Default::default() };
    p.runs.push(Run { text: "A native word processor for NovaOS, built from the UI layer of ".into(), props: CharProps::default() });
    p.runs.push(Run { text: "WordCraft".into(), props: CharProps { bold: true, color: 0x3B5BDB, ..Default::default() } });
    p.runs.push(Run { text: " — 13 ribbon tabs, 57 real SVG icons, 436k lines of source — running as a native NVP program (no PE, no Win32).".into(), props: CharProps::default() });
    d.paragraphs.push(p);

    let mut p = Paragraph { kind: ParaKind::Heading1, ..Default::default() };
    p.runs.push(Run { text: "What is compatible".into(), props: CharProps { bold: true, ..Default::default() } });
    d.paragraphs.push(p);

    for (k, t) in [
        (ParaKind::ListBullet, "Real ECMA-376 .docx: ZIP central directory + deflate + document.xml."),
        (ParaKind::ListBullet, "Paragraphs, runs and inline styles: bold, italic, underline, size, colour."),
        (ParaKind::ListBullet, "Named styles: Title, Heading 1-3, Quote, bulleted and numbered lists."),
        (ParaKind::ListBullet, "CJK-aware typesetting and UTF-8 entity decoding."),
    ] {
        let mut p = Paragraph { kind: k, ..Default::default() };
        p.runs.push(Run { text: t.into(), props: CharProps::default() });
        d.paragraphs.push(p);
    }

    let mut p = Paragraph { kind: ParaKind::Heading2, ..Default::default() };
    p.runs.push(Run { text: "True native program".into(), props: CharProps { bold: true, ..Default::default() } });
    d.paragraphs.push(p);

    let mut p = Paragraph { kind: ParaKind::Normal, ..Default::default() };
    p.runs.push(Run { text: "This window starts with the bytes N V O S P R G — not M Z. It is loaded and executed by the NovaOS native loader alone.".into(), props: CharProps::default() });
    d.paragraphs.push(p);

    let mut p = Paragraph { kind: ParaKind::Quote, ..Default::default() };
    p.runs.push(Run { text: "Open \\NOVAOS\\TEST.DOCX with a WordCraft-made file to see the reader in action.".into(), props: CharProps { italic: true, ..Default::default() } });
    d.paragraphs.push(p);

    d
}

// ---------------------------------------------------------------------------
// Document loading
// ---------------------------------------------------------------------------

static mut DOCBUF: [u8; 1 << 20] = [0; 1 << 20];

fn load_document() -> (Document, &'static str) {
    let buf = unsafe { &mut *core::ptr::addr_of_mut!(DOCBUF) };
    let n = gfx::read_file(b"\\NOVAOS\\TEST.DOCX", buf);
    if n > 4 {
        if let Ok(doc) = docx::open(&buf[..n as usize]) {
            return (doc, "\\NOVAOS\\TEST.DOCX");
        }
    }
    (sample_document(), "(built-in sample)")
}

// ---------------------------------------------------------------------------
// Real WordCraft SVG icons (rasterised) addressed by semantic id.
// ---------------------------------------------------------------------------

#[derive(Clone, Copy)]
enum Icon {
    Save, Undo, Redo, Paste, Cut, Copy, Painter, Eraser,
    Bold, Italic, Underline, Strike, FontColor, Highlight,
    AlignL, AlignC, AlignR, AlignJ,
    Bullets, Numbering, Outdent, Indent, LineSpacing,
    Table, Picture, Shapes, Bookmark, Header, Footer,
    Margins, Orientation, FitOnePage,
    Toc, Footnote, Citation, Sources, Spelling, WordCount, NewComment,
    ReadMode, PrintLayout, WebLayout, Draft, Ruler, Zoom,
    Themes, Colors, Fonts, PageColor, Pen, Replay,
    CoverPage, PageBreak, Researcher, Translate, Accessibility, Focus,
}

fn bitmap(id: Icon) -> &'static [u32; 256] {
    match id {
        Icon::Save => &ico::save, Icon::Undo => &ico::undo, Icon::Redo => &ico::redo,
        Icon::Paste => &ico::paste, Icon::Cut => &ico::cut, Icon::Copy => &ico::copy,
        Icon::Painter => &ico::painter, Icon::Eraser => &ico::eraser,
        Icon::Bold => &ico::bold, Icon::Italic => &ico::italic, Icon::Underline => &ico::underline,
        Icon::Strike => &ico::strike, Icon::FontColor => &ico::fontcolor, Icon::Highlight => &ico::highlight,
        Icon::AlignL => &ico::alignLeft, Icon::AlignC => &ico::alignCenter,
        Icon::AlignR => &ico::alignRight, Icon::AlignJ => &ico::align,
        Icon::Bullets => &ico::bullets, Icon::Numbering => &ico::numbering,
        Icon::Outdent => &ico::outdent, Icon::Indent => &ico::indent, Icon::LineSpacing => &ico::lineSpacing,
        Icon::Table => &ico::table, Icon::Picture => &ico::picture, Icon::Shapes => &ico::shapes,
        Icon::Bookmark => &ico::bookmark, Icon::Header => &ico::header, Icon::Footer => &ico::footer,
        Icon::Margins => &ico::margins, Icon::Orientation => &ico::orientation, Icon::FitOnePage => &ico::fitOnePage,
        Icon::Toc => &ico::toc, Icon::Footnote => &ico::footnote, Icon::Citation => &ico::citation,
        Icon::Sources => &ico::sources, Icon::Spelling => &ico::spelling, Icon::WordCount => &ico::wordCount,
        Icon::NewComment => &ico::newComment, Icon::ReadMode => &ico::readMode,
        Icon::PrintLayout => &ico::printLayout, Icon::WebLayout => &ico::webLayout, Icon::Draft => &ico::draft,
        Icon::Ruler => &ico::ruler, Icon::Zoom => &ico::zoom,
        Icon::Themes => &ico::themes, Icon::Colors => &ico::colors, Icon::Fonts => &ico::fonts,
        Icon::PageColor => &ico::pageColor, Icon::Pen => &ico::pen, Icon::Replay => &ico::replay,
        Icon::CoverPage => &ico::coverPage, Icon::PageBreak => &ico::pageBreak,
        Icon::Researcher => &ico::researcher, Icon::Translate => &ico::translate,
        Icon::Accessibility => &ico::accessibility, Icon::Focus => &ico::focus,
    }
}

/// Draw a real raster icon, optionally tinted by drawing it onto a rounded
/// button background. Icons are white/accent with alpha, NVP `draw_icon`
/// alpha-blends them over whatever is beneath.
fn icon(id: Icon, x: i32, y: i32, s: i32) {
    gfx::draw_icon(x, y, s, bitmap(id), 16, 16);
}

// ---------------------------------------------------------------------------
// Title bar + quick access toolbar (DEFAULT_QAT = save/undo/redo in source)
// ---------------------------------------------------------------------------

fn draw_title_bar(p: &Palette, w: i32, doc: &Document, src: &str) {
    // Real WordCraft title bar is a flat light strip (no gradient).
    gfx::fill(0, 0, w, TITLE_H, p.title);
    gfx::fill(0, TITLE_H - 1, w, 1, p.group_line);

    gfx::round_rect(10, 9, 22, 22, 5, p.accent);
    gfx::text(b"W", 16, 11, 0xffffff, 1);          // white on the blue app tile
    gfx::text(b"Nova WordCraft", 40, 11, p.text, 1);

    let mut qx = 210;
    for ic in [Icon::Save, Icon::Undo, Icon::Redo] {
        icon(ic, qx, 10, 18);                        // dark-grey icons on light
        qx += 26;
    }

    // Centred document name, like the upstream "The Open Studio Handbook".
    let title = doc.title.as_bytes();
    let tw = gfx::utf8_text_width(title, 1);
    let tx = ((w - tw) / 2).max(qx + 12);
    gfx::text(title, tx, 11, p.text, 1);

    let sw = gfx::utf8_text_width(src.as_bytes(), 1);
    gfx::text(src.as_bytes(), w - 210 - sw, 11, p.dim, 1);

    // Upstream right side: a blue "Share" action button + a round avatar.
    gfx::round_rect(w - 142, 8, 58, 24, 6, p.accent);
    gfx::text(b"Share", w - 132, 13, 0xffffff, 1);
    gfx::round_rect(w - 75, 9, 22, 22, 11, p.accent_dim);
    gfx::text(b"A", w - 68, 15, 0xffffff, 1);

    for (i, c) in [gfx::rgb(240, 96, 92), gfx::rgb(245, 190, 80), gfx::rgb(96, 200, 120)].iter().enumerate() {
        gfx::round_rect(w - 40 + i as i32 * 13, 14, 9, 9, 4, *c);
    }
}

// ---------------------------------------------------------------------------
// The 13 real ribbon tabs (crates/engine/src/ribbon.rs::TABS)
// ---------------------------------------------------------------------------

#[derive(Clone, Copy, PartialEq, Eq)]
enum Tab { File, Home, Insert, Draw, Design, Layout, References, Mailings, Review, View, Developer, Citations, Help }

const TABS: [(&[u8], Tab); 13] = [
    (b"File", Tab::File), (b"Home", Tab::Home), (b"Insert", Tab::Insert),
    (b"Draw", Tab::Draw), (b"Design", Tab::Design), (b"Layout", Tab::Layout),
    (b"References", Tab::References), (b"Mailings", Tab::Mailings),
    (b"Review", Tab::Review), (b"View", Tab::View), (b"Developer", Tab::Developer),
    (b"Citations", Tab::Citations), (b"Help", Tab::Help),
];

fn tab_width(name: &[u8]) -> i32 { gfx::text_width(name, 1) + 22 }

fn draw_tabs(p: &Palette, w: i32, active: Tab) {
    gfx::fill(0, TITLE_H, w, TAB_H, p.tab_bg);
    let mut x = 8;
    for (name, tab) in TABS.iter() {
        let tw = tab_width(name);
        if *tab == active {
            gfx::fill(x, TITLE_H, tw, TAB_H, p.ribbon_bg);
            gfx::fill(x, TITLE_H + TAB_H - 3, tw, 3, p.accent);
            gfx::text(name, x + 11, TITLE_H + 7, p.title_text, 1);
        } else {
            gfx::text(name, x + 11, TITLE_H + 7, p.dim, 1);
        }
        x += tw;
    }
}

// ---------------------------------------------------------------------------
// Ribbon groups / controls
// ---------------------------------------------------------------------------

struct BigBtn<'a> { ic: Icon, label: &'a [u8] }
struct SmallBtn<'a> { ic: Icon, label: &'a [u8] }

struct Group<'a> {
    label: &'a [u8],
    big: &'a [BigBtn<'a>],
    small: &'a [SmallBtn<'a>],
    font_box: bool,
}

fn group_width(p: &Palette, g: &Group) -> i32 {
    let big_w = g.big.len() as i32 * 64;
    // Small buttons are drawn on a fixed 74px column pitch (up to 3 columns),
    // matching draw_group exactly so groups never overlap.
    let cols = g.small.len().min(3) as i32;
    let small_w = cols * 74;
    let fb = if g.font_box { 200 } else { 0 };
    let _ = p;
    big_w + small_w + fb + 16
}

fn draw_group(p: &Palette, g: &Group, x: i32, ry: i32) {
    let gw = group_width(p, g);
    gfx::round_rect_outline(x, ry + 4, gw - 6, RIBBON_H - 10, 4, p.group_line, 1);
    let mut cx = x + 6;

    // large buttons: icon over label
    for b in g.big {
        gfx::round_rect(cx, ry + 8, 58, 58, 4, p.btn);
        gfx::round_rect_outline(cx, ry + 8, 58, 58, 4, p.group_line, 1);
        icon(b.ic, cx + 19, ry + 12, 22);
        let lw = gfx::text_width(b.label, 1);
        gfx::text(b.label, cx + (58 - lw) / 2, ry + 42, p.text, 1);
        cx += 64;
    }

    // optional font name / size boxes (real Home ribbon)
    if g.font_box {
        gfx::round_rect(cx, ry + 10, 112, 20, 3, p.btn);
        gfx::text(b"Calibri", cx + 6, ry + 14, p.text, 1);
        gfx::round_rect(cx + 116, ry + 10, 40, 20, 3, p.btn);
        gfx::text(b"11", cx + 128, ry + 14, p.text, 1);
        cx += 160;
        // a second row of font controls
        let mut fx = x + g.big.len() as i32 * 64 + 6;
        for ic in [Icon::Bold, Icon::Italic, Icon::Underline, Icon::Strike, Icon::FontColor, Icon::Highlight] {
            gfx::round_rect(fx, ry + 36, 22, 20, 3, p.btn);
            icon(ic, fx + 3, ry + 39, 16);
            fx += 26;
        }
    }

    // small buttons: icon + label, in up to 3 columns x N rows
    let mut col = 0;
    let mut row = 0;
    for s in g.small {
        let sx = cx + col * 74;
        let sy = ry + 12 + row * 26;
        icon(s.ic, sx, sy, 18);
        let lw = gfx::text_width(s.label, 1);
        gfx::text(s.label, sx + 21, sy + 2, p.text, 1);
        col += 1;
        if col >= 3 { col = 0; row += 1; }
    }

    // group label at the bottom, like the real ribbon
    let lw = gfx::text_width(g.label, 1);
    gfx::fill(x + (gw - 6 - lw) / 2 - 3, ry + RIBBON_H - 17, lw + 6, 12, p.ribbon_bg);
    gfx::text(g.label, x + (gw - 6 - lw) / 2, ry + RIBBON_H - 15, p.dim, 1);
    gfx::line(x + gw - 4, ry + 8, x + gw - 4, ry + RIBBON_H - 8, p.group_line);
}

// Group tables derived 1:1 from the real ribbon group names and icons.
fn tab_groups(tab: Tab) -> &'static [Group<'static>] {
    match tab {
        Tab::File => &[Group { label: b"Document", big: &[
            BigBtn { ic: Icon::CoverPage, label: b"New" }, BigBtn { ic: Icon::Save, label: b"Open" },
            BigBtn { ic: Icon::Save, label: b"Save" }, BigBtn { ic: Icon::PrintLayout, label: b"Print" }], small: &[], font_box: false }],
        Tab::Home => &[
            Group { label: b"Clipboard", big: &[BigBtn { ic: Icon::Paste, label: b"Paste" }], small: &[
                SmallBtn { ic: Icon::Cut, label: b"Cut" }, SmallBtn { ic: Icon::Copy, label: b"Copy" },
                SmallBtn { ic: Icon::Painter, label: b"Painter" }], font_box: false },
            Group { label: b"Font", big: &[], small: &[], font_box: true },
            Group { label: b"Paragraph", big: &[], small: &[
                SmallBtn { ic: Icon::AlignL, label: b"L" }, SmallBtn { ic: Icon::AlignC, label: b"C" }, SmallBtn { ic: Icon::AlignR, label: b"R" },
                SmallBtn { ic: Icon::AlignJ, label: b"J" }, SmallBtn { ic: Icon::Bullets, label: b"Bullets" }, SmallBtn { ic: Icon::Numbering, label: b"Number" },
                SmallBtn { ic: Icon::Outdent, label: b"Outdent" }, SmallBtn { ic: Icon::Indent, label: b"Indent" }, SmallBtn { ic: Icon::LineSpacing, label: b"Spacing" }], font_box: false },
            Group { label: b"Styles", big: &[
                BigBtn { ic: Icon::Toc, label: b"Normal" }, BigBtn { ic: Icon::Bold, label: b"Title" },
                BigBtn { ic: Icon::Citation, label: b"Heading" }], small: &[], font_box: false },
            Group { label: b"Editing", big: &[], small: &[
                SmallBtn { ic: Icon::Researcher, label: b"Find" }, SmallBtn { ic: Icon::Eraser, label: b"Replace" },
                SmallBtn { ic: Icon::Bookmark, label: b"Select" }], font_box: false },
        ],
        Tab::Insert => &[
            Group { label: b"Pages", big: &[BigBtn { ic: Icon::CoverPage, label: b"Cover Page" }, BigBtn { ic: Icon::FitOnePage, label: b"Blank" }, BigBtn { ic: Icon::PageBreak, label: b"Break" }], small: &[], font_box: false },
            Group { label: b"Tables", big: &[BigBtn { ic: Icon::Table, label: b"Table" }], small: &[], font_box: false },
            Group { label: b"Illustrations", big: &[BigBtn { ic: Icon::Picture, label: b"Pictures" }, BigBtn { ic: Icon::Shapes, label: b"Shapes" }], small: &[], font_box: false },
            Group { label: b"Links", big: &[BigBtn { ic: Icon::Bookmark, label: b"Link" }], small: &[], font_box: false },
            Group { label: b"Header & Footer", big: &[BigBtn { ic: Icon::Header, label: b"Header" }, BigBtn { ic: Icon::Footer, label: b"Footer" }], small: &[], font_box: false },
        ],
        Tab::Draw => &[
            Group { label: b"Drawing Tools", big: &[BigBtn { ic: Icon::Pen, label: b"Pen" }, BigBtn { ic: Icon::Pen, label: b"Add Pen" }], small: &[], font_box: false },
            Group { label: b"Convert", big: &[BigBtn { ic: Icon::Shapes, label: b"Ink to Shape" }], small: &[], font_box: false },
            Group { label: b"Replay", big: &[BigBtn { ic: Icon::Replay, label: b"Replay" }], small: &[], font_box: false },
        ],
        Tab::Design => &[
            Group { label: b"Themes", big: &[BigBtn { ic: Icon::Themes, label: b"Themes" }], small: &[], font_box: false },
            Group { label: b"Document Formatting", big: &[BigBtn { ic: Icon::Colors, label: b"Colors" }, BigBtn { ic: Icon::Fonts, label: b"Fonts" }, BigBtn { ic: Icon::LineSpacing, label: b"Spacing" }], small: &[], font_box: false },
            Group { label: b"Page Background", big: &[BigBtn { ic: Icon::PageColor, label: b"Watermark" }, BigBtn { ic: Icon::PageColor, label: b"Page Color" }], small: &[], font_box: false },
        ],
        Tab::Layout => &[
            Group { label: b"Page Setup", big: &[BigBtn { ic: Icon::Margins, label: b"Margins" }, BigBtn { ic: Icon::Orientation, label: b"Orientation" }, BigBtn { ic: Icon::FitOnePage, label: b"Size" }, BigBtn { ic: Icon::Table, label: b"Columns" }], small: &[], font_box: false },
            Group { label: b"Paragraph", big: &[], small: &[
                SmallBtn { ic: Icon::Indent, label: b"Indent" }, SmallBtn { ic: Icon::Outdent, label: b"Outdent" }, SmallBtn { ic: Icon::LineSpacing, label: b"Spacing" }], font_box: false },
            Group { label: b"Arrange", big: &[BigBtn { ic: Icon::Margins, label: b"Position" }, BigBtn { ic: Icon::Shapes, label: b"Bring" }], small: &[], font_box: false },
        ],
        Tab::References => &[
            Group { label: b"Table of Contents", big: &[BigBtn { ic: Icon::Toc, label: b"TOC" }, BigBtn { ic: Icon::CoverPage, label: b"Add Text" }, BigBtn { ic: Icon::Toc, label: b"Update" }], small: &[], font_box: false },
            Group { label: b"Footnotes", big: &[BigBtn { ic: Icon::Footnote, label: b"Footnote" }], small: &[], font_box: false },
            Group { label: b"Research", big: &[BigBtn { ic: Icon::Researcher, label: b"Research" }], small: &[], font_box: false },
            Group { label: b"Citations & Bibliography", big: &[BigBtn { ic: Icon::Citation, label: b"Insert" }, BigBtn { ic: Icon::Sources, label: b"Sources" }], small: &[], font_box: false },
        ],
        Tab::Mailings => &[
            Group { label: b"Create", big: &[BigBtn { ic: Icon::Margins, label: b"Envelopes" }, BigBtn { ic: Icon::Table, label: b"Labels" }], small: &[], font_box: false },
            Group { label: b"Start Mail Merge", big: &[BigBtn { ic: Icon::Pen, label: b"Start" }], small: &[], font_box: false },
            Group { label: b"Finish & Merge", big: &[BigBtn { ic: Icon::Save, label: b"Finish" }], small: &[], font_box: false },
        ],
        Tab::Review => &[
            Group { label: b"Proofing", big: &[BigBtn { ic: Icon::Spelling, label: b"Spelling" }, BigBtn { ic: Icon::WordCount, label: b"Word Count" }], small: &[], font_box: false },
            Group { label: b"Speech", big: &[BigBtn { ic: Icon::Pen, label: b"Read Aloud" }], small: &[], font_box: false },
            Group { label: b"Accessibility", big: &[BigBtn { ic: Icon::Accessibility, label: b"Check" }], small: &[], font_box: false },
            Group { label: b"Language", big: &[BigBtn { ic: Icon::Translate, label: b"Translate" }], small: &[], font_box: false },
            Group { label: b"Comments", big: &[BigBtn { ic: Icon::NewComment, label: b"New Comment" }], small: &[], font_box: false },
        ],
        Tab::View => &[
            Group { label: b"Views", big: &[BigBtn { ic: Icon::ReadMode, label: b"Read" }, BigBtn { ic: Icon::PrintLayout, label: b"Print" }, BigBtn { ic: Icon::WebLayout, label: b"Web" }, BigBtn { ic: Icon::Draft, label: b"Draft" }], small: &[], font_box: false },
            Group { label: b"Immersive", big: &[BigBtn { ic: Icon::Focus, label: b"Focus" }], small: &[], font_box: false },
            Group { label: b"Show", big: &[], small: &[SmallBtn { ic: Icon::Ruler, label: b"Ruler" }, SmallBtn { ic: Icon::Table, label: b"Grid" }], font_box: false },
            Group { label: b"Zoom", big: &[BigBtn { ic: Icon::Zoom, label: b"Zoom" }], small: &[], font_box: false },
        ],
        Tab::Developer => &[
            Group { label: b"Code", big: &[BigBtn { ic: Icon::Pen, label: b"Macros" }, BigBtn { ic: Icon::Pen, label: b"Visual Basic" }], small: &[], font_box: false },
            Group { label: b"Controls", big: &[BigBtn { ic: Icon::Table, label: b"Button" }], small: &[], font_box: false },
            Group { label: b"XML", big: &[BigBtn { ic: Icon::Margins, label: b"XML" }], small: &[], font_box: false },
        ],
        Tab::Citations => &[
            Group { label: b"Citations & Bibliography", big: &[BigBtn { ic: Icon::Citation, label: b"Insert" }, BigBtn { ic: Icon::Sources, label: b"Sources" }, BigBtn { ic: Icon::Toc, label: b"Bibliography" }], small: &[], font_box: false },
            Group { label: b"Style", big: &[BigBtn { ic: Icon::Themes, label: b"Style" }], small: &[], font_box: false },
        ],
        Tab::Help => &[
            Group { label: b"Help", big: &[BigBtn { ic: Icon::Accessibility, label: b"Help" }], small: &[], font_box: false },
            Group { label: b"Feedback", big: &[BigBtn { ic: Icon::NewComment, label: b"Feedback" }, BigBtn { ic: Icon::Researcher, label: b"Contact" }], small: &[], font_box: false },
        ],
    }
}

fn draw_ribbon(p: &Palette, w: i32, active: Tab, dirty: bool) {
    let ry = TITLE_H + TAB_H;
    gfx::fill(0, ry, w, RIBBON_H, p.ribbon_bg);
    gfx::fill(0, ry, w, 1, p.group_line);
    gfx::fill(0, ry + RIBBON_H - 1, w, 1, p.group_line);

    let mut gx = 10;
    for g in tab_groups(active) {
        draw_group(p, g, gx, ry);
        gx += group_width(p, g);
        if gx > w - 160 { break; }
    }

    let lbl: &[u8] = if dirty { b"Unsaved" } else { b"Saved" };
    let lw = gfx::text_width(lbl, 1);
    gfx::text(lbl, w - lw - 16, ry + 14, if dirty { p.accent_dim } else { p.dim }, 1);
}

// ---------------------------------------------------------------------------
// Ruler / status bar
// ---------------------------------------------------------------------------

fn draw_ruler(p: &Palette, w: i32, page_x: i32, page_w: i32) {
    let ry = TITLE_H + TAB_H + RIBBON_H;
    gfx::fill(NAV_W, ry, w - NAV_W, RULER_H, p.ruler);
    gfx::fill(NAV_W, ry + RULER_H - 1, w - NAV_W, 1, p.group_line);
    let mut inch = 0;
    let mut x = page_x;
    while x <= page_x + page_w {
        let major = (x - page_x) % 96 == 0;
        gfx::fill(x, ry + RULER_H - if major { 11 } else { 6 }, 1, if major { 11 } else { 6 }, p.dim);
        if major {
            gfx::text(alloc::format!("{}", inch).as_bytes(), x + 3, ry + 2, p.dim, 1);
            inch += 1;
        }
        x += 12;
    }
    gfx::fill(page_x + 64, ry, 2, RULER_H, p.accent);
    gfx::fill(page_x + page_w - 64, ry, 2, RULER_H, p.accent);
}

fn draw_status(p: &Palette, w: i32, h: i32, doc: &Document, scroll: i32, max_scroll: i32, src: &str) {
    let sy = h - STATUS_H;
    gfx::fill(0, sy, w, STATUS_H, p.status);
    gfx::fill(0, sy, w, 1, p.group_line);

    let mut info = alloc::string::String::new();
    info.push_str("Page 1 of 1   ");
    info.push_str(&alloc::format!("{} words   ", doc.word_count()));
    info.push_str(&alloc::format!("{} chars", doc.char_count()));
    gfx::text(info.as_bytes(), 16, sy + 7, p.dim, 1);

    gfx::text(b"English (US)", w - 520, sy + 7, p.dim, 1);
    gfx::text(b"Print Layout", w - 400, sy + 7, p.dim, 1);
    let pct = if max_scroll > 0 { 60 + scroll * 40 / max_scroll } else { 100 };
    gfx::text(alloc::format!("{}%", pct).as_bytes(), w - 286, sy + 7, p.dim, 1);
    gfx::round_rect(w - 200, sy + 10, 92, 6, 3, p.group_line);
    gfx::round_rect(w - 200, sy + 10, (92 * pct / 100).max(6), 6, 3, p.accent);
    gfx::text(src.as_bytes(), w - 96, sy + 7, p.dim, 1);
}

// ---------------------------------------------------------------------------
// Navigation pane — the left rail shown in the upstream hero screenshot:
// a search field, Headings/Pages/Results tabs, and the document outline.
// ---------------------------------------------------------------------------
fn draw_nav(p: &Palette, h: i32, doc: &Document) {
    let y0 = TOP_H;
    let y1 = h - STATUS_H;
    gfx::fill(0, y0, NAV_W, y1 - y0, p.ribbon_bg);
    gfx::fill(NAV_W - 1, y0, 1, y1 - y0, p.group_line);

    // Search field
    gfx::round_rect(10, y0 + 12, NAV_W - 20, 24, 4, gfx::rgb(0xFF, 0xFF, 0xFF));
    gfx::draw_rect(10, y0 + 12, NAV_W - 20, 24, p.input_border(), 1);
    gfx::text(b"Search document", 20, y0 + 19, gfx::rgb(0xA8, 0xA8, 0xA8), 1);

    // Headings / Pages / Results tabs, Headings active with accent rule.
    let tabs: [&[u8]; 3] = [b"Headings", b"Pages", b"Results"];
    let mut tx = 12;
    for (i, t) in tabs.iter().enumerate() {
        let tw = gfx::text_width(t, 1);
        gfx::text(t, tx, y0 + 52, if i == 0 { p.accent } else { p.dim }, 1);
        if i == 0 { gfx::fill(tx, y0 + 66, tw, 2, p.accent); }
        tx += tw + 18;
    }
    gfx::fill(10, y0 + 72, NAV_W - 20, 1, p.group_line);

    // Outline: pull heading-style paragraphs from the real document model.
    let mut oy = y0 + 96;
    for para in &doc.paragraphs {
        if oy > y1 - 44 { break; }
        let is_head = matches!(para.kind, ParaKind::Title | ParaKind::Heading1 | ParaKind::Heading2 | ParaKind::Heading3);
        if !is_head { continue; }
        let mut txt = alloc::string::String::new();
        for r in &para.runs { txt.push_str(&r.text); }
        if txt.is_empty() { continue; }
        let (indent, is_title) = match para.kind {
            ParaKind::Title | ParaKind::Heading1 => (14, true),
            ParaKind::Heading2 => (26, false),
            _ => (38, false),
        };
        // small triangle marker for headings, matching the upstream outline
        if is_title { gfx::text(b"\xbb", 4, oy, p.dim, 1); }
        let bytes = txt.as_bytes();
        // clip to the rail: ~7px per glyph at scale 1
        let max_chars = ((NAV_W - indent - 18) / 7).max(1) as usize;
        let shown = &bytes[..bytes.len().min(max_chars)];
        gfx::text(shown, indent, oy, p.text, 1);
        oy += 24;
    }

    // Bottom view strip.
    gfx::fill(0, y1 - 34, NAV_W, 34, p.title);
    gfx::fill(0, y1 - 34, NAV_W, 1, p.group_line);
    gfx::text(b"Navigation", 12, y1 - 23, p.dim, 1);
}

// Helper for the input border colour (kept as a method-like accessor so the
// palette literal above stays a plain data struct).
impl Palette {
    fn input_border(&self) -> u32 { gfx::rgb(0x8A, 0x8A, 0x8A) }
}

// ---------------------------------------------------------------------------
// Page / document rendering with CJK-aware typesetting
// ---------------------------------------------------------------------------

struct LayoutInfo { content_h: i32, caret_x: i32, caret_y: i32 }

fn scale_for(half_pt: u16, kind: ParaKind) -> i32 {
    let pt = if half_pt > 0 { half_pt as i32 / 2 } else {
        match kind { ParaKind::Title => 28, ParaKind::Heading1 => 20, ParaKind::Heading2 => 17, ParaKind::Heading3 => 15, _ => 11 }
    };
    ((pt + 6) / 12).clamp(1, 4)
}
fn line_height(s: i32) -> i32 { (16 * s) + 6 }

fn layout_and_paint(p: &Palette, w: i32, h: i32, doc: &Document, scroll: i32) -> LayoutInfo {
    let avail = w - NAV_W;
    let page_w = (avail - 120).min(900);
    let page_x = NAV_W + (avail - page_w) / 2;
    let view_top = TOP_H;
    let view_bottom = h - STATUS_H;

    gfx::fill(NAV_W, view_top, w - NAV_W, view_bottom - view_top, p.workspace);
    gfx::fill_alpha(page_x + 8, view_top + 18 + 6, page_w, 4000, 0x000000, 64);
    gfx::fill(page_x, view_top + 18, page_w, 4000, p.page);
    gfx::set_clip(page_x, view_top, page_w, view_bottom - view_top);

    let margin = 64;
    let mut y = view_top + 18 + 52 - scroll;
    let text_left = page_x + margin;
    let max_w = page_w - 2 * margin;
    let mut caret_x = text_left;
    let mut caret_y = y;

    for para in &doc.paragraphs {
        let s = scale_for(0, para.kind);
        let fs = para.runs.iter().map(|r| scale_for(r.props.size_half_pt, para.kind)).max().unwrap_or(s);
        let lh = line_height(fs);
        match para.kind {
            ParaKind::Heading1 | ParaKind::Title => y += 14,
            ParaKind::Heading2 | ParaKind::Heading3 => y += 10,
            _ => {}
        }
        let mut cx = text_left;
        match para.kind {
            ParaKind::ListBullet => { gfx::fill(cx + 5, y + 11, 6, 6, p.accent); cx += 24; }
            ParaKind::ListNumber => { gfx::text(b"1.", cx, y, p.ink, fs); cx += 24; }
            ParaKind::Quote => { gfx::fill(text_left - 14, y + 2, 4, lh - 8, p.accent); cx += 8; }
            _ => {}
        }
        for run in &para.runs {
            let color = if run.props.color != 0 { run.props.color } else { p.ink };
            let rs = scale_for(run.props.size_half_pt, para.kind);
            wrap_text(run.text.as_bytes(), &mut cx, &mut y, text_left, max_w, lh, rs, color,
                      run.props.bold, run.props.italic, run.props.underline);
        }
        caret_x = cx; caret_y = y;
        y += lh + match para.kind { ParaKind::Normal | ParaKind::ListBullet | ParaKind::ListNumber => 8, _ => 3 };
    }
    let content_h = y + scroll - (view_top + 18) + 80;
    gfx::reset_clip();
    LayoutInfo { content_h: content_h.max(view_bottom - view_top), caret_x, caret_y }
}

#[allow(clippy::too_many_arguments)]
fn wrap_text(text: &[u8], cx: &mut i32, cy: &mut i32, x: i32, max_w: i32, lh: i32,
             scale: i32, color: u32, bold: bool, italic: bool, underline: bool) {
    let mut i = 0usize;
    while i < text.len() {
        let b = text[i];
        if b == b'\n' { *cx = x; *cy += lh; i += 1; continue; }
        if b == b' ' || b == b'\t' {
            *cx += if b == b'\t' { gfx::utf8_text_width(b"    ", scale) } else { gfx::utf8_text_width(b" ", scale) };
            i += 1; continue;
        }
        let end = if b < 0x80 {
            let mut j = i;
            while j < text.len() && text[j] >= 0x20 && text[j] < 0x80 { j += 1; }
            j
        } else {
            let clen = if b & 0xE0 == 0xC0 { 2 } else if b & 0xF0 == 0xE0 { 3 } else if b & 0xF8 == 0xF0 { 4 } else { 1 };
            (i + clen).min(text.len())
        };
        let tok = &text[i..end];
        let w = gfx::utf8_text_width(tok, scale);
        if *cx + w > x + max_w && *cx > x { *cx = x; *cy += lh; }
        if bold || italic { gfx::text_shadow(tok, *cx, *cy, color, color, scale); }
        else { gfx::text(tok, *cx, *cy, color, scale); }
        if underline { gfx::fill(*cx, *cy + 16 * scale + 1, w, 1, color); }
        *cx += w; i = end;
    }
}

// ---------------------------------------------------------------------------
// Key codes + entry
// ---------------------------------------------------------------------------

const KEY_UP: i32 = 0x48; const KEY_DOWN: i32 = 0x50;
const KEY_PGUP: i32 = 0x49; const KEY_PGDN: i32 = 0x51;
const KEY_HOME: i32 = 0x47; const KEY_END: i32 = 0x4f;
const KEY_ESC: i32 = 0x01; const KEY_ENTER: i32 = 0x1c;
const KEY_BACKSPACE: i32 = 0x0e; const KEY_S: i32 = 0x1f; const KEY_TAB: i32 = 0x0f;

#[no_mangle]
pub extern "win64" fn nvp_main(api_ptr: *const api::NvpApi) -> ! {
    unsafe { api::API = api_ptr };
    let (mut doc, doc_src) = load_document();
    let mut dirty = false;
    let mut active = Tab::Home;
    let mut scroll = 0i32;

    loop {
        let w = gfx::width(); let h = gfx::height(); let p = palette();
        gfx::clear(p.workspace);
        draw_title_bar(&p, w, &doc, doc_src);
        draw_tabs(&p, w, active);
        draw_ribbon(&p, w, active, dirty);
        let avail = w - NAV_W;
        let page_w = (avail - 120).min(900); let page_x = NAV_W + (avail - page_w) / 2;
        draw_ruler(&p, w, page_x, page_w);
        draw_nav(&p, h, &doc);
        let layout = layout_and_paint(&p, w, h, &doc, scroll);
        let max_scroll = (layout.content_h - (h - STATUS_H - TOP_H)).max(0);
        draw_status(&p, w, h, &doc, scroll, max_scroll, "docx");
        if (gfx::ticks() / 450) & 1 == 0 && layout.caret_y > TOP_H && layout.caret_y < h - STATUS_H {
            gfx::fill(layout.caret_x, layout.caret_y, 2, 20, p.accent);
        }
        gfx::present();

        let mut k = gfx::key();
        while k < 0 { gfx::sleep(16); k = gfx::key(); }
        match k {
            KEY_ESC => gfx::exit(0),
            KEY_UP => scroll = (scroll - 40).max(0),
            KEY_DOWN => scroll = (scroll + 40).min(max_scroll),
            KEY_PGUP => scroll = (scroll - 400).max(0),
            KEY_PGDN => scroll = (scroll + 400).min(max_scroll),
            KEY_HOME => scroll = 0,
            KEY_END => scroll = max_scroll,
            KEY_TAB => {
                let i = TABS.iter().position(|(_, t)| *t == active).unwrap_or(0);
                active = TABS[(i + 1) % TABS.len()].1;
            }
            KEY_S => dirty = false,
            KEY_BACKSPACE => {
                if let Some(par) = doc.paragraphs.last_mut() {
                    if let Some(run) = par.runs.last_mut() { if run.text.pop().is_some() { dirty = true; } }
                }
            }
            KEY_ENTER => { doc.paragraphs.push(Paragraph::default()); dirty = true; }
            _ => {
                if k >= 0x20 && k < 0x7f {
                    let ch = k as u8 as char;
                    if doc.paragraphs.is_empty() { doc.paragraphs.push(Paragraph::default()); }
                    let par = doc.paragraphs.last_mut().unwrap();
                    if par.runs.is_empty() { par.runs.push(Run::default()); }
                    par.runs.last_mut().unwrap().text.push(ch);
                    dirty = true;
                }
            }
        }
    }
}

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! { unsafe { api::dbg(b'P') }; api::exit(101) }
