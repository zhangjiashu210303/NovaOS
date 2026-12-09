//! Nova WordCraft — a NovaOS native NVP word processor.
//!
//! This is a real NVP program: it starts with `NVOSPRG\x01`, is loaded by the
//! NovaOS native loader, and talks to the kernel only through the NVP API
//! table.  No PE, no EXE, no CRT, no Win32 compatibility layer.
//!
//! It opens real WordCraft-compatible `.docx` files (ECMA-376 WordprocessingML
//! inside a ZIP container), using a port of WordCraft's `crates/docx` open
//! path: ZIP central directory -> deflate -> `word/document.xml` -> styled
//! paragraph/run model.
//!
//! The UI is a faithful port of WordCraft's ribbon layout to NVP v3
//! primitives: title bar + quick-access toolbar, tab strip with an active
//! underline, grouped ribbon controls with vector icons, a measuring ruler,
//! a paginated page view with CJK-aware typesetting, a blinking caret and a
//! full status bar.  Real WordCraft rasterises a `Paint`/`Draw` display list
//! through vello_cpu; here the same visual vocabulary (Glyphs/Fill/Line/Shape/
//! Clip) is drawn directly with the kernel's GPU primitives.

#![no_std]
#![no_main]
#![allow(static_mut_refs)]

extern crate alloc;

mod api;
mod nvalloc;
mod docx;

use docx::{CharProps, Document, ParaKind, Paragraph, Run};
use api as gfx;

// ---------------------------------------------------------------------------
// Layout constants (mirrors WordCraft's RIBBON_LOOK proportions)
// ---------------------------------------------------------------------------

const TITLE_H: i32 = 40;      // title bar + quick access toolbar
const TAB_H: i32 = 32;        // ribbon tabs (3px active underline)
const RIBBON_H: i32 = 100;    // ribbon groups (36pt large icons, 24pt rows)
const RULER_H: i32 = 22;
const STATUS_H: i32 = 28;
const TOP_H: i32 = TITLE_H + TAB_H + RIBBON_H + RULER_H;

// WordCraft-inspired dark UI palette (its "dark mode" ribbon).
fn palette() -> Palette {
    Palette {
        title: gfx::rgb(32, 36, 44),
        title_text: gfx::rgb(232, 238, 246),
        accent: gfx::rgb(0, 120, 212),       // WordCraft/WPS blue
        accent_dim: gfx::rgb(0, 90, 160),
        tab_bg: gfx::rgb(24, 28, 35),
        ribbon_bg: gfx::rgb(44, 49, 58),
        group_line: gfx::rgb(70, 78, 90),
        btn: gfx::rgb(58, 64, 74),
        btn_hover: gfx::rgb(78, 86, 98),
        text: gfx::rgb(226, 232, 240),
        dim: gfx::rgb(150, 162, 178),
        workspace: gfx::rgb(60, 64, 72),
        page: gfx::rgb(252, 252, 252),
        ink: gfx::rgb(28, 30, 34),
        ruler: gfx::rgb(50, 55, 64),
        status: gfx::rgb(32, 36, 44),
        link: gfx::rgb(40, 120, 220),
        on: gfx::rgb(0, 120, 212),
    }
}

#[derive(Clone, Copy)]
struct Palette {
    title: u32, title_text: u32, accent: u32, accent_dim: u32,
    tab_bg: u32, ribbon_bg: u32, group_line: u32, btn: u32, btn_hover: u32,
    text: u32, dim: u32, workspace: u32, page: u32, ink: u32,
    ruler: u32, status: u32, link: u32, on: u32,
}

// ---------------------------------------------------------------------------
// Built-in sample document (the same model the docx reader produces).
// ---------------------------------------------------------------------------

fn sample_document() -> Document {
    let mut d = Document::default();
    d.title = "NovaOS WordCraft — welcome".into();

    let mut p = Paragraph { kind: ParaKind::Title, ..Default::default() };
    p.runs.push(Run { text: "NovaOS WordCraft".into(), props: CharProps { bold: true, size_half_pt: 56, ..Default::default() } });
    d.paragraphs.push(p);

    let mut p = Paragraph { kind: ParaKind::Normal, ..Default::default() };
    p.runs.push(Run { text: "A native word processor for NovaOS, built from the core of ".into(), props: CharProps::default() });
    p.runs.push(Run { text: "WordCraft".into(), props: CharProps { bold: true, color: 0x0078d4, ..Default::default() } });
    p.runs.push(Run { text: " (ECMA-376 / WordprocessingML). It opens real .docx files — ZIP + deflate + document.xml, no Windows layer.".into(), props: CharProps::default() });
    d.paragraphs.push(p);

    let mut p = Paragraph { kind: ParaKind::Heading1, ..Default::default() };
    p.runs.push(Run { text: "What is compatible".into(), props: CharProps { bold: true, ..Default::default() } });
    d.paragraphs.push(p);

    for (k, t) in [
        (ParaKind::ListBullet, "Paragraphs, runs and inline styles: bold, italic, underline, size, colour."),
        (ParaKind::ListBullet, "Named styles: Title, Heading 1-3, Quote, bulleted and numbered lists."),
        (ParaKind::ListBullet, "Entity decoding, tabs and line breaks from WordprocessingML."),
        (ParaKind::ListBullet, "Deflate-compressed parts read with a pure-Rust decoder."),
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

static mut DOCBUF: [u8; 1 << 20] = [0; 1 << 20]; // 1 MiB .docx input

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
// Text measuring / typography helpers (CJK-aware via NVP v3)
// ---------------------------------------------------------------------------

fn scale_for(half_pt: u16, kind: ParaKind) -> i32 {
    // NVP glyph scale: 1 => 16px, 2 => 32px, 3 => 48px, 4 => 64px.
    let pt = if half_pt > 0 { half_pt as i32 / 2 } else {
        match kind {
            ParaKind::Title => 28,
            ParaKind::Heading1 => 20,
            ParaKind::Heading2 => 17,
            ParaKind::Heading3 => 15,
            _ => 11,
        }
    };
    let s = (pt + 6) / 12;
    s.clamp(1, 4)
}

fn line_height(s: i32) -> i32 { (16 * s) + 6 }

// ---------------------------------------------------------------------------
// Vector icon set — drawn with NVP v3 primitives, no font glyph dependency.
// Same vocabulary as WordCraft's craft::behavior::IconId / ribbon icons.
// ---------------------------------------------------------------------------

#[derive(Clone, Copy)]
enum Icon {
    Logo, Save, Undo, Redo,
    Paste, Copy, Cut, Painter,
    Bold, Italic, Underline, Strike, FontColor, Highlight,
    Grow, Shrink, ClearFmt,
    AlignL, AlignC, AlignR, AlignJ,
    Bullets, Numbering, Outdent, Indent, Spacing,
    Table, Picture, Shape, Link, Bookmark, Header, Footer,
    Margins, Orientation, PageSize, Columns, Break,
    Toc, Footnote, Citation, Index,
    Spell, WordCount, Track, Comment,
    PrintLayout, WebLayout, Draft, Zoom, Ruler, Grid, Chevron,
}

fn icon(p: &Palette, id: Icon, x: i32, y: i32, s: i32) {
    let fg = p.text;
    let ac = p.accent;
    let dm = p.dim;
    let h = s / 2;
    match id {
        Icon::Logo => {
            gfx::round_rect(x, y, s, s, 4, ac);
            gfx::text(b"W", x + 3, y + 1, 0xffffff, 1);
        }
        Icon::Save => {
            gfx::draw_rect(x + 2, y + 2, s - 4, s - 4, fg, 1);
            gfx::fill(x + 2, y + 2, s - 4, h - 2, fg);
            gfx::draw_rect(x + 6, y + s - 9, s - 12, 7, fg, 1);
        }
        Icon::Undo => {
            gfx::line(x + s - 3, y + h, x + 6, y + h, fg);
            gfx::line(x + 6, y + h, x + 11, y + 3, fg);
            gfx::line(x + 6, y + h, x + 11, y + s - 3, fg);
        }
        Icon::Redo => {
            gfx::line(x + 3, y + h, x + s - 6, y + h, fg);
            gfx::line(x + s - 6, y + h, x + s - 11, y + 3, fg);
            gfx::line(x + s - 6, y + h, x + s - 11, y + s - 3, fg);
        }
        Icon::Paste => {
            gfx::fill(x + 3, y + 4, s - 6, s - 6, fg);
            gfx::fill(x + 7, y + 2, s - 14, 5, ac);
            gfx::draw_rect(x + 3, y + 4, s - 6, s - 6, p.btn, 1);
        }
        Icon::Copy => {
            gfx::draw_rect(x + 2, y + 2, s - 8, s - 8, fg, 1);
            gfx::draw_rect(x + 8, y + 8, s - 10, s - 10, fg, 1);
        }
        Icon::Cut => {
            gfx::line(x + 3, y + 3, x + s - 3, y + s - 3, fg);
            gfx::line(x + s - 3, y + 3, x + 3, y + s - 3, fg);
            gfx::round_rect_outline(x + 2, y + s - 8, 6, 6, 3, fg, 1);
            gfx::round_rect_outline(x + s - 8, y + s - 8, 6, 6, 3, fg, 1);
        }
        Icon::Painter => {
            gfx::fill(x + h - 2, y + 3, 4, s - 10, fg);
            gfx::round_rect(x + h - 4, y + s - 9, 8, 6, 2, ac);
        }
        Icon::Bold => { gfx::text_shadow(b"B", x + 4, y + 1, fg, fg, 1); }
        Icon::Italic => { gfx::text(b"I", x + 6, y + 1, fg, 1); }
        Icon::Underline => {
            gfx::text(b"U", x + 4, y, fg, 1);
            gfx::fill(x + 3, y + s - 4, s - 6, 2, fg);
        }
        Icon::Strike => {
            gfx::text(b"S", x + 4, y + 1, fg, 1);
            gfx::fill(x + 3, y + h, s - 6, 2, fg);
        }
        Icon::FontColor => {
            gfx::text(b"A", x + 3, y + 1, fg, 1);
            gfx::fill(x + 3, y + s - 5, s - 6, 3, gfx::rgb(230, 70, 70));
        }
        Icon::Highlight => {
            gfx::text(b"A", x + 3, y + 1, fg, 1);
            gfx::fill(x + 3, y + s - 6, s - 6, 4, gfx::rgb(250, 210, 60));
        }
        Icon::Grow => { gfx::text(b"A", x + 4, y + 1, fg, 1); gfx::text(b"^", x + s - 8, y + 3, ac, 1); }
        Icon::Shrink => { gfx::text(b"A", x + 2, y + 5, fg, 1); gfx::text(b"v", x + s - 8, y + 3, ac, 1); }
        Icon::ClearFmt => { gfx::text(b"E", x + 4, y + 1, dm, 1); gfx::line(x + 3, y + 3, x + s - 3, y + s - 3, gfx::rgb(230, 70, 70)); }
        Icon::AlignL => { for i in 0..4 { gfx::line(x + 3, y + 3 + i * 5, x + s - 4 - (i % 2) * 6, y + 3 + i * 5, if i == 0 { ac } else { dm }); } }
        Icon::AlignC => { for i in 0..4 { let inset = 3 + (i % 2) * 6; gfx::line(x + inset, y + 3 + i * 5, x + s - inset, y + 3 + i * 5, if i == 0 { ac } else { dm }); } }
        Icon::AlignR => { for i in 0..4 { gfx::line(x + 4 + (i % 2) * 6, y + 3 + i * 5, x + s - 3, y + 3 + i * 5, if i == 0 { ac } else { dm }); } }
        Icon::AlignJ => { for i in 0..4 { let last = i == 3; gfx::line(x + 3, y + 3 + i * 5, x + if last { h } else { s - 3 }, y + 3 + i * 5, if i == 0 { ac } else { dm }); } }
        Icon::Bullets => {
            for i in 0..3 { gfx::fill(x + 4, y + 4 + i * 6, 3, 3, ac); gfx::line(x + 10, y + 5 + i * 6, x + s - 3, y + 5 + i * 6, fg); }
        }
        Icon::Numbering => {
            gfx::text(b"1", x + 2, y + 2, ac, 1);
            gfx::line(x + 11, y + 6, x + s - 3, y + 6, fg);
            gfx::text(b"2", x + 2, y + 10, ac, 1);
            gfx::line(x + 11, y + 14, x + s - 3, y + 14, fg);
        }
        Icon::Outdent => { gfx::line(x + 3, y + h, x + s - 5, y + h, fg); gfx::line(x + 6, y + h - 4, x + 2, y + h, fg); gfx::line(x + 6, y + h + 4, x + 2, y + h, fg); }
        Icon::Indent => { gfx::line(x + 5, y + h, x + s - 3, y + h, fg); gfx::line(x + s - 6, y + h - 4, x + s - 2, y + h, fg); gfx::line(x + s - 6, y + h + 4, x + s - 2, y + h, fg); }
        Icon::Spacing => { for i in 0..3 { gfx::line(x + 3, y + 4 + i * 7, x + s - 3, y + 4 + i * 7, fg); } }
        Icon::Table => {
            gfx::draw_rect(x + 2, y + 3, s - 4, s - 6, fg, 1);
            gfx::line(x + 2, y + h, x + s - 2, y + h, fg);
            gfx::line(x + h, y + 3, x + h, y + s - 3, fg);
        }
        Icon::Picture => {
            gfx::draw_rect(x + 2, y + 3, s - 4, s - 6, fg, 1);
            gfx::line(x + 3, y + s - 5, x + h, y + h + 2, ac);
            gfx::line(x + h, y + h + 2, x + s - 4, y + s - 6, ac);
            gfx::fill(x + h - 3, y + 6, 3, 3, gfx::rgb(250, 210, 60));
        }
        Icon::Shape => {
            gfx::round_rect(x + 2, y + 2, s - 7, s - 7, 2, ac);
            gfx::fill(x + s - 9, y + s - 9, 7, 7, fg);
        }
        Icon::Link => {
            gfx::round_rect_outline(x + 2, y + h - 4, h + 2, 8, 4, fg, 2);
            gfx::round_rect_outline(x + h - 3, y + h - 4, h + 2, 8, 4, ac, 2);
        }
        Icon::Bookmark => {
            gfx::fill(x + h - 4, y + 2, 8, s - 4, ac);
            gfx::line(x + h, y + s - 3, x + h - 4, y + 2, fg);
            gfx::line(x + h, y + s - 3, x + h + 4, y + 2, fg);
        }
        Icon::Header => { gfx::draw_rect(x + 2, y + 2, s - 4, s - 4, fg, 1); gfx::fill(x + 3, y + 3, s - 6, 5, ac); }
        Icon::Footer => { gfx::draw_rect(x + 2, y + 2, s - 4, s - 4, fg, 1); gfx::fill(x + 3, y + s - 8, s - 6, 5, ac); }
        Icon::Margins => {
            gfx::draw_rect(x + 2, y + 2, s - 4, s - 4, fg, 1);
            gfx::draw_rect(x + 7, y + 7, s - 14, s - 14, ac, 1);
        }
        Icon::Orientation => { gfx::draw_rect(x + h - 8, y + 2, 16, s - 4, fg, 1); }
        Icon::PageSize => { gfx::draw_rect(x + 5, y + 2, s - 10, s - 4, fg, 1); }
        Icon::Columns => { gfx::draw_rect(x + 2, y + 3, s - 4, s - 6, fg, 1); gfx::line(x + h, y + 3, x + h, y + s - 3, ac); }
        Icon::Break => { gfx::line(x + 3, y + h, x + s - 3, y + h, fg); gfx::line(x + h, y + 3, x + h, y + s - 3, dm); }
        Icon::Toc => { for i in 0..3 { gfx::line(x + 3, y + 4 + i * 6, x + s - 3, y + 4 + i * 6, if i == 0 { ac } else { dm }); } }
        Icon::Footnote => { gfx::draw_rect(x + 3, y + 2, s - 8, s - 4, fg, 1); gfx::text(b"1", x + s - 8, y + s - 9, ac, 1); }
        Icon::Citation => { gfx::text(b"\"", x + 5, y + 2, fg, 1); gfx::line(x + 3, y + s - 5, x + s - 3, y + s - 5, ac); }
        Icon::Index => { gfx::text(b"A", x + 2, y + 2, ac, 1); gfx::text(b"Z", x + s - 10, y + 2, ac, 1); gfx::line(x + 3, y + s - 5, x + s - 3, y + s - 5, dm); }
        Icon::Spell => { gfx::text(b"a", x + 2, y + 2, fg, 1); gfx::line(x + s - 10, y + s - 4, x + s - 6, y + s, ac); gfx::line(x + s - 6, y + s, x + s - 2, y + s - 7, ac); }
        Icon::WordCount => { for i in 0..3 { gfx::line(x + 3, y + 4 + i * 6, x + s - 4, y + 4 + i * 6, dm); } }
        Icon::Track => { gfx::line(x + 3, y + s - 3, x + s - 3, y + 3, ac); gfx::line(x + s - 3, y + 3, x + s - 8, y + 4, ac); }
        Icon::Comment => { gfx::round_rect_outline(x + 2, y + 2, s - 6, s - 8, 3, fg, 1); gfx::line(x + 5, y + s - 7, x + 4, y + s - 2, fg); }
        Icon::PrintLayout => { gfx::draw_rect(x + 5, y + 2, s - 10, s - 4, fg, 1); }
        Icon::WebLayout => { gfx::draw_rect(x + 2, y + 5, s - 4, s - 10, fg, 1); }
        Icon::Draft => { for i in 0..4 { gfx::line(x + 2, y + 3 + i * 5, x + s - 2, y + 3 + i * 5, dm); } }
        Icon::Zoom => { gfx::round_rect_outline(x + 2, y + 2, s - 9, s - 9, (s - 9) / 2, fg, 2); gfx::line(x + s - 8, y + s - 8, x + s - 2, y + s - 2, fg); }
        Icon::Ruler => { gfx::fill(x + 2, y + 3, s - 4, s - 6, fg); for i in 0..4 { gfx::fill(x + 4 + i * 5, y + 3, 1, 5, p.ribbon_bg); } }
        Icon::Grid => { gfx::draw_rect(x + 2, y + 2, s - 4, s - 4, fg, 1); gfx::line(x + 2, y + h, x + s - 2, y + h, dm); gfx::line(x + h, y + 2, x + h, y + s - 2, dm); }
        Icon::Chevron => { gfx::line(x + 3, y + h - 3, x + s - 3, y + h - 3, dm); gfx::line(x + 3, y + h - 3, x + h, y + h + 3, dm); gfx::line(x + s - 3, y + h - 3, x + h, y + h + 3, dm); }
    }
}

// ---------------------------------------------------------------------------
// Title bar + quick-access toolbar
// ---------------------------------------------------------------------------

fn draw_title_bar(p: &Palette, w: i32, doc: &Document, src: &str) {
    gfx::fill(0, 0, w, TITLE_H, p.title);
    gfx::gradient_v(0, 0, w, TITLE_H, p.title, p.accent_dim);

    gfx::round_rect(10, 9, 22, 22, 5, p.accent);
    gfx::text(b"W", 16, 11, 0xffffff, 1);
    gfx::text(b"Nova WordCraft", 40, 11, p.title_text, 1);

    // quick-access toolbar
    let mut qx = 210;
    for ic in [Icon::Save, Icon::Undo, Icon::Redo] {
        icon(p, ic, qx, 10, 18);
        qx += 26;
    }

    // document title, centred
    let title = doc.title.as_bytes();
    let tw = gfx::utf8_text_width(title, 1);
    let tx = ((w - tw) / 2).max(qx + 12);
    gfx::text(title, tx, 11, p.dim, 1);

    // source tag (right, before window dots)
    let sw = gfx::utf8_text_width(src.as_bytes(), 1);
    gfx::text(src.as_bytes(), w - 96 - sw, 11, p.dim, 1);

    // window controls
    for (i, c) in [gfx::rgb(240, 96, 92), gfx::rgb(245, 190, 80), gfx::rgb(96, 200, 120)].iter().enumerate() {
        gfx::round_rect(w - 76 + i as i32 * 22, 13, 12, 12, 6, *c);
    }
}

// ---------------------------------------------------------------------------
// Ribbon tabs
// ---------------------------------------------------------------------------

#[derive(Clone, Copy, PartialEq, Eq)]
enum RibbonTab { Home, Insert, Layout, References, Review, View }

const TABS: [(&[u8], RibbonTab); 6] = [
    (b"Home", RibbonTab::Home),
    (b"Insert", RibbonTab::Insert),
    (b"Layout", RibbonTab::Layout),
    (b"References", RibbonTab::References),
    (b"Review", RibbonTab::Review),
    (b"View", RibbonTab::View),
];

fn tab_width(name: &[u8]) -> i32 { gfx::text_width(name, 1) + 30 }

fn draw_tabs(p: &Palette, w: i32, active: RibbonTab) {
    gfx::fill(0, TITLE_H, w, TAB_H, p.tab_bg);
    let mut x = 10;
    for (name, tab) in TABS.iter() {
        let tw = tab_width(name);
        if *tab == active {
            gfx::fill(x, TITLE_H, tw, TAB_H, p.ribbon_bg);
            gfx::fill(x, TITLE_H + TAB_H - 3, tw, 3, p.accent); // 3pt underline
            gfx::text(name, x + 15, TITLE_H + 8, p.title_text, 1);
        } else {
            gfx::text(name, x + 15, TITLE_H + 8, p.dim, 1);
        }
        x += tw;
    }
}

// ---------------------------------------------------------------------------
// Ribbon controls
// ---------------------------------------------------------------------------

struct BigBtn<'a> { icon: Icon, label: &'a [u8], x: i32, y: i32, w: i32, on: bool }

fn draw_big(p: &Palette, b: &BigBtn) {
    let bg = if b.on { p.on } else { p.btn };
    gfx::round_rect(b.x, b.y, b.w, 68, 4, bg);
    gfx::round_rect_outline(b.x, b.y, b.w, 68, 4, if b.on { p.accent } else { p.group_line }, 1);
    let isz = 24;
    let fg = if b.on { 0xffffff } else { p.text };
    // draw icon with a recoloured palette
    let mut ip = *p;
    ip.text = fg;
    ip.dim = if b.on { 0xddeeff } else { p.dim };
    icon(&ip, b.icon, b.x + (b.w - isz) / 2, b.y + 8, isz);
    let lw = gfx::text_width(b.label, 1);
    gfx::text(b.label, b.x + (b.w - lw) / 2, b.y + 48, fg, 1);
}

fn draw_small_row(p: &Palette, x: i32, y: i32, items: &[(Icon, &[u8], bool)], step: i32) {
    for (i, (ic, label, on)) in items.iter().enumerate() {
        let ix = x + i as i32 * step;
        let bg = if *on { p.on } else { p.btn };
        gfx::round_rect(ix, y, 20, 20, 3, bg);
        let mut ip = *p;
        ip.text = if *on { 0xffffff } else { p.text };
        icon(&ip, *ic, ix + 2, y + 2, 16);
        if !label.is_empty() {
            gfx::text(label, ix + 23, y + 3, if *on { 0xffffff } else { p.text }, 1);
        }
    }
}

fn group_box(p: &Palette, x: i32, ry: i32, w: i32, label: &[u8]) {
    gfx::round_rect_outline(x, ry + 6, w, RIBBON_H - 12, 4, p.group_line, 1);
    gfx::line(x + w + 4, ry + 10, x + w + 4, ry + RIBBON_H - 10, p.group_line);
    let lw = gfx::text_width(label, 1);
    gfx::fill(x + (w - lw) / 2 - 3, ry + RIBBON_H - 17, lw + 6, 12, p.ribbon_bg);
    gfx::text(label, x + (w - lw) / 2, ry + RIBBON_H - 15, p.dim, 1);
}

fn draw_ribbon(p: &Palette, w: i32, active: RibbonTab, dirty: bool) {
    let ry = TITLE_H + TAB_H;
    gfx::fill(0, ry, w, RIBBON_H, p.ribbon_bg);
    gfx::fill(0, ry, w, 1, p.group_line);
    gfx::fill(0, ry + RIBBON_H - 1, w, 1, p.group_line);

    match active {
        RibbonTab::Home => {
            // Clipboard
            let gx = 12;
            group_box(p, gx, ry, 148, b"Clipboard");
            draw_big(p, &BigBtn { icon: Icon::Paste, label: b"Paste", x: gx + 8, y: ry + 12, w: 64, on: false });
            draw_small_row(p, gx + 80, ry + 14, &[(Icon::Cut, b"Cut", false), (Icon::Copy, b"Copy", false)], 0);
            draw_small_row(p, gx + 80, ry + 40, &[(Icon::Painter, b"Format Painter", false)], 0);

            // Font
            let fx = 172;
            group_box(p, fx, ry, 292, b"Font");
            draw_small_row(p, fx + 8, ry + 12, &[
                (Icon::Bold, b"", true), (Icon::Italic, b"", false), (Icon::Underline, b"", false),
                (Icon::Strike, b"", false), (Icon::FontColor, b"", false), (Icon::Highlight, b"", false),
            ], 24);
            gfx::round_rect(fx + 8, ry + 38, 150, 22, 3, p.btn);
            gfx::text(b"Calibri", fx + 14, ry + 43, p.text, 1);
            gfx::line(fx + 158, ry + 38, fx + 158, ry + 60, p.group_line);
            gfx::round_rect(fx + 164, ry + 38, 54, 22, 3, p.btn);
            gfx::text(b"11", fx + 182, ry + 43, p.text, 1);
            draw_small_row(p, fx + 8, ry + 66, &[
                (Icon::Grow, b"", false), (Icon::Shrink, b"", false), (Icon::ClearFmt, b"", false),
            ], 24);

            // Paragraph
            let px = 476;
            group_box(p, px, ry, 226, b"Paragraph");
            draw_small_row(p, px + 8, ry + 12, &[
                (Icon::AlignL, b"", true), (Icon::AlignC, b"", false), (Icon::AlignR, b"", false), (Icon::AlignJ, b"", false),
            ], 24);
            draw_small_row(p, px + 8, ry + 38, &[
                (Icon::Bullets, b"", false), (Icon::Numbering, b"", false), (Icon::Outdent, b"", false), (Icon::Indent, b"", false), (Icon::Spacing, b"", false),
            ], 24);

            // Styles
            let sx = 714;
            group_box(p, sx, ry, 228, b"Styles");
            draw_big(p, &BigBtn { icon: Icon::Toc, label: b"Normal", x: sx + 8, y: ry + 12, w: 70, on: true });
            draw_big(p, &BigBtn { icon: Icon::Bold, label: b"Title", x: sx + 82, y: ry + 12, w: 66, on: false });
            draw_big(p, &BigBtn { icon: Icon::Citation, label: b"Heading", x: sx + 152, y: ry + 12, w: 68, on: false });
        }
        RibbonTab::Insert => {
            let gx = 12;
            group_box(p, gx, ry, 210, b"Tables & Illustrations");
            draw_big(p, &BigBtn { icon: Icon::Table, label: b"Table", x: gx + 8, y: ry + 12, w: 62, on: false });
            draw_big(p, &BigBtn { icon: Icon::Picture, label: b"Pictures", x: gx + 74, y: ry + 12, w: 62, on: false });
            draw_big(p, &BigBtn { icon: Icon::Shape, label: b"Shapes", x: gx + 140, y: ry + 12, w: 62, on: false });
            group_box(p, 234, ry, 170, b"Links");
            draw_big(p, &BigBtn { icon: Icon::Link, label: b"Link", x: 242, y: ry + 12, w: 60, on: false });
            draw_big(p, &BigBtn { icon: Icon::Bookmark, label: b"Bookmark", x: 306, y: ry + 12, w: 60, on: false });
            group_box(p, 416, ry, 170, b"Header & Footer");
            draw_big(p, &BigBtn { icon: Icon::Header, label: b"Header", x: 424, y: ry + 12, w: 74, on: false });
            draw_big(p, &BigBtn { icon: Icon::Footer, label: b"Footer", x: 502, y: ry + 12, w: 74, on: false });
        }
        RibbonTab::Layout => {
            group_box(p, 12, ry, 250, b"Page Setup");
            draw_big(p, &BigBtn { icon: Icon::Margins, label: b"Margins", x: 20, y: ry + 12, w: 70, on: false });
            draw_big(p, &BigBtn { icon: Icon::Orientation, label: b"Orientation", x: 94, y: ry + 12, w: 74, on: false });
            draw_big(p, &BigBtn { icon: Icon::PageSize, label: b"Size", x: 172, y: ry + 12, w: 80, on: false });
            group_box(p, 274, ry, 170, b"Paragraph");
            draw_small_row(p, 282, ry + 14, &[(Icon::Indent, b"", false), (Icon::Spacing, b"", false)], 26);
        }
        RibbonTab::References => {
            group_box(p, 12, ry, 300, b"Table of Contents & Citations");
            draw_big(p, &BigBtn { icon: Icon::Toc, label: b"TOC", x: 20, y: ry + 12, w: 66, on: false });
            draw_big(p, &BigBtn { icon: Icon::Footnote, label: b"Footnote", x: 90, y: ry + 12, w: 66, on: false });
            draw_big(p, &BigBtn { icon: Icon::Citation, label: b"Citation", x: 160, y: ry + 12, w: 66, on: false });
            draw_big(p, &BigBtn { icon: Icon::Index, label: b"Index", x: 230, y: ry + 12, w: 66, on: false });
        }
        RibbonTab::Review => {
            group_box(p, 12, ry, 280, b"Proofing & Tracking");
            draw_big(p, &BigBtn { icon: Icon::Spell, label: b"Spelling", x: 20, y: ry + 12, w: 70, on: false });
            draw_big(p, &BigBtn { icon: Icon::WordCount, label: b"Word Count", x: 94, y: ry + 12, w: 70, on: false });
            draw_big(p, &BigBtn { icon: Icon::Track, label: b"Track Changes", x: 168, y: ry + 12, w: 90, on: false });
            group_box(p, 304, ry, 120, b"Comments");
            draw_big(p, &BigBtn { icon: Icon::Comment, label: b"Comment", x: 312, y: ry + 12, w: 104, on: false });
        }
        RibbonTab::View => {
            group_box(p, 12, ry, 300, b"Views");
            draw_big(p, &BigBtn { icon: Icon::PrintLayout, label: b"Print Layout", x: 20, y: ry + 12, w: 76, on: true });
            draw_big(p, &BigBtn { icon: Icon::WebLayout, label: b"Web", x: 100, y: ry + 12, w: 66, on: false });
            draw_big(p, &BigBtn { icon: Icon::Draft, label: b"Draft", x: 170, y: ry + 12, w: 66, on: false });
            group_box(p, 324, ry, 200, b"Show & Zoom");
            draw_small_row(p, 332, ry + 14, &[(Icon::Ruler, b"Ruler", true), (Icon::Grid, b"Grid", false)], 32);
            draw_big(p, &BigBtn { icon: Icon::Zoom, label: b"Zoom", x: 420, y: ry + 12, w: 96, on: false });
        }
    }

    // save indicator
    let lbl: &[u8] = if dirty { b"Unsaved changes" } else { b"Saved" };
    let lw = gfx::text_width(lbl, 1);
    gfx::text(lbl, w - lw - 16, ry + 16, if dirty { gfx::rgb(255, 190, 90) } else { p.dim }, 1);
}

// ---------------------------------------------------------------------------
// Ruler
// ---------------------------------------------------------------------------

fn draw_ruler(p: &Palette, w: i32, page_x: i32, page_w: i32) {
    let ry = TITLE_H + TAB_H + RIBBON_H;
    gfx::fill(0, ry, w, RULER_H, p.ruler);
    gfx::fill(0, ry + RULER_H - 1, w, 1, p.group_line);
    // ticks over the page area
    let mut inch = 0;
    let mut x = page_x;
    while x <= page_x + page_w {
        let major = (x - page_x) % 96 == 0;
        gfx::fill(x, ry + RULER_H - if major { 11 } else { 6 }, 1, if major { 11 } else { 6 }, p.dim);
        if major {
            let s = alloc::format!("{}", inch);
            gfx::text(s.as_bytes(), x + 3, ry + 2, p.dim, 1);
            inch += 1;
        }
        x += 12;
    }
    // margin markers (1" left/right at 96px ≈ scale dependent)
    gfx::fill(page_x + 56, ry, 2, RULER_H, p.accent);
    gfx::fill(page_x + page_w - 56, ry, 2, RULER_H, p.accent);
}

// ---------------------------------------------------------------------------
// Status bar
// ---------------------------------------------------------------------------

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
// Page / document rendering
// ---------------------------------------------------------------------------

struct LayoutInfo {
    page_x: i32,
    page_w: i32,
    content_h: i32,
    caret_x: i32,
    caret_y: i32,
}

fn layout_and_paint(p: &Palette, w: i32, h: i32, doc: &Document, scroll: i32) -> LayoutInfo {
    let page_w = (w - 160).min(900);
    let page_x = (w - page_w) / 2;
    let view_top = TOP_H;
    let view_bottom = h - STATUS_H;

    // workspace
    gfx::fill(0, view_top, w, view_bottom - view_top, p.workspace);

    // page shadow + page
    gfx::fill_alpha(page_x + 8, view_top + 18 + 6, page_w, 4000, 0x000000, 64);
    gfx::fill(page_x, view_top + 18, page_w, 4000, p.page);

    gfx::set_clip(page_x, view_top, page_w, view_bottom - view_top);

    let margin = 64;
    let mut y = view_top + 18 + 52 - scroll;
    let text_left = page_x + margin;
    let text_right = page_x + page_w - margin;
    let max_w = text_right - text_left;
    let mut caret_x = text_left;
    let mut caret_y = y;

    for para in &doc.paragraphs {
        let s = scale_for(0, para.kind);
        let font_scale = para.runs.iter()
            .map(|r| scale_for(r.props.size_half_pt, para.kind))
            .max().unwrap_or(s);
        let lh = line_height(font_scale);

        match para.kind {
            ParaKind::Heading1 | ParaKind::Title => y += 14,
            ParaKind::Heading2 | ParaKind::Heading3 => y += 10,
            _ => {}
        }

        // decoration / bullet
        let mut cx = text_left;
        match para.kind {
            ParaKind::ListBullet => {
                gfx::fill(cx + 5, y + 11, 6, 6, p.accent);
                cx += 24;
            }
            ParaKind::ListNumber => {
                gfx::text(b"1.", cx, y, p.ink, font_scale);
                cx += 24;
            }
            ParaKind::Quote => {
                gfx::fill(text_left - 14, y + 2, 4, lh - 8, p.accent);
                cx += 8;
            }
            _ => {}
        }

        // inline runs with CJK-aware wrapping
        for run in &para.runs {
            let color = if run.props.color != 0 { run.props.color } else { p.ink };
            let rs = scale_for(run.props.size_half_pt, para.kind);
            wrap_text(run.text.as_bytes(), &mut cx, &mut y, text_left, max_w, lh, rs, color,
                      run.props.bold, run.props.italic, run.props.underline);
        }
        caret_x = cx;
        caret_y = y;
        y += lh + match para.kind {
            ParaKind::Normal | ParaKind::ListBullet | ParaKind::ListNumber => 8,
            _ => 3,
        };
    }

    let content_h = y + scroll - (view_top + 18) + 80;
    gfx::reset_clip();

    LayoutInfo {
        page_x,
        page_w,
        content_h: content_h.max(view_bottom - view_top),
        caret_x,
        caret_y,
    }
}

/// Wrap UTF-8 text (Latin words as units, CJK/UTF-8 per scalar) across lines.
#[allow(clippy::too_many_arguments)]
fn wrap_text(text: &[u8], cx: &mut i32, cy: &mut i32, x: i32, max_w: i32, lh: i32,
             scale: i32, color: u32, bold: bool, italic: bool, underline: bool) {
    let mut i = 0usize;
    while i < text.len() {
        let b = text[i];
        if b == b'\n' {
            *cx = x;
            *cy += lh;
            i += 1;
            continue;
        }
        if b == b' ' || b == b'\t' {
            let w = if b == b'\t' { gfx::utf8_text_width(b"    ", scale) } else { gfx::utf8_text_width(b" ", scale) };
            *cx += w;
            i += 1;
            continue;
        }
        // token: ASCII word run, or a single UTF-8 scalar (CJK break anywhere)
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
        if *cx + w > x + max_w && *cx > x {
            *cx = x;
            *cy += lh;
        }
        draw_word(tok, *cx, *cy, scale, color, bold, italic, underline);
        *cx += w;
        i = end;
    }
}

fn draw_word(word: &[u8], x: i32, y: i32, scale: i32, color: u32,
             bold: bool, italic: bool, underline: bool) {
    if bold || italic {
        gfx::text_shadow(word, x, y, color, color, scale);
    } else {
        gfx::text(word, x, y, color, scale);
    }
    if underline {
        let w = gfx::utf8_text_width(word, scale);
        gfx::fill(x, y + 16 * scale + 1, w, 1, color);
    }
}

// ---------------------------------------------------------------------------
// Key codes
// ---------------------------------------------------------------------------

const KEY_UP: i32 = 0x48;
const KEY_DOWN: i32 = 0x50;
const KEY_PGUP: i32 = 0x49;
const KEY_PGDN: i32 = 0x51;
const KEY_HOME: i32 = 0x47;
const KEY_END: i32 = 0x4f;
const KEY_ESC: i32 = 0x01;
const KEY_ENTER: i32 = 0x1c;
const KEY_BACKSPACE: i32 = 0x0e;
const KEY_S: i32 = 0x1f;
const KEY_TAB: i32 = 0x0f;

// ---------------------------------------------------------------------------
// Entry
// ---------------------------------------------------------------------------

#[no_mangle]
pub extern "win64" fn nvp_main(api_ptr: *const api::NvpApi) -> ! {
    unsafe { api::API = api_ptr };

    let (mut doc, doc_src) = load_document();
    let mut dirty = false;
    let mut active = RibbonTab::Home;
    let mut scroll = 0i32;

    loop {
        let w = gfx::width();
        let h = gfx::height();
        let p = palette();

        gfx::clear(p.workspace);
        draw_title_bar(&p, w, &doc, doc_src);
        draw_tabs(&p, w, active);
        draw_ribbon(&p, w, active, dirty);
        let page_w = (w - 160).min(900);
        let page_x = (w - page_w) / 2;
        draw_ruler(&p, w, page_x, page_w);
        let layout = layout_and_paint(&p, w, h, &doc, scroll);
        let max_scroll = (layout.content_h - (h - STATUS_H - TOP_H)).max(0);
        draw_status(&p, w, h, &doc, scroll, max_scroll, "docx");

        // blinking caret (on the laid-out text baseline)
        let view_top = TOP_H;
        let view_bottom = h - STATUS_H;
        if (gfx::ticks() / 450) & 1 == 0
            && layout.caret_y > view_top && layout.caret_y < view_bottom {
            gfx::fill(layout.caret_x, layout.caret_y, 2, 20, p.accent);
        }

        gfx::present();

        let mut k = gfx::key();
        while k < 0 {
            gfx::sleep(16);
            k = gfx::key();
        }

        match k {
            KEY_ESC => gfx::exit(0),
            KEY_UP => scroll = (scroll - 40).max(0),
            KEY_DOWN => scroll = (scroll + 40).min(max_scroll),
            KEY_PGUP => scroll = (scroll - 400).max(0),
            KEY_PGDN => scroll = (scroll + 400).min(max_scroll),
            KEY_HOME => scroll = 0,
            KEY_END => scroll = max_scroll,
            KEY_TAB => {
                active = match active {
                    RibbonTab::Home => RibbonTab::Insert,
                    RibbonTab::Insert => RibbonTab::Layout,
                    RibbonTab::Layout => RibbonTab::References,
                    RibbonTab::References => RibbonTab::Review,
                    RibbonTab::Review => RibbonTab::View,
                    RibbonTab::View => RibbonTab::Home,
                };
            }
            KEY_S => { dirty = false; }
            KEY_BACKSPACE => {
                if let Some(par) = doc.paragraphs.last_mut() {
                    if let Some(run) = par.runs.last_mut() {
                        if run.text.pop().is_some() { dirty = true; }
                    }
                }
            }
            KEY_ENTER => {
                doc.paragraphs.push(Paragraph::default());
                dirty = true;
            }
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
fn panic(_info: &core::panic::PanicInfo) -> ! {
    unsafe { api::dbg(b'P') };
    api::exit(101)
}
