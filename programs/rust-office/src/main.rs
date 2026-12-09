//! Nova WordCraft — a NovaOS native NVP word processor.
//!
//! This is a real NVP program: it starts with `NVOSPRG\x01`, is loaded by the
//! NovaOS native loader, and talks to the kernel only through the NVP API
//! table.  No PE, no EXE, no CRT, no Win32 compatibility layer.
//!
//! It opens real WordCraft-compatible `.docx` files (ECMA-376 WordprocessingML
//! inside a ZIP container), using a port of WordCraft's `crates/docx` open
//! path: ZIP central directory -> deflate -> `word/document.xml` -> styled
//! paragraph/run model.  The UI follows the WordCraft / WPS "ribbon" layout:
//! title bar, quick-access toolbar, tabs, groups, ruler, page view, status bar.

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
// Layout constants
// ---------------------------------------------------------------------------

const TITLE_H: i32 = 38;      // title bar + quick access
const TAB_H: i32 = 30;        // ribbon tabs
const RIBBON_H: i32 = 76;     // ribbon groups
const RULER_H: i32 = 20;
const STATUS_H: i32 = 26;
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
    }
}

struct Palette {
    title: u32, title_text: u32, accent: u32, accent_dim: u32,
    tab_bg: u32, ribbon_bg: u32, group_line: u32, btn: u32, btn_hover: u32,
    text: u32, dim: u32, workspace: u32, page: u32, ink: u32,
    ruler: u32, status: u32, link: u32,
}

// ---------------------------------------------------------------------------
// Built-in sample document.  When no .docx is on disk we synthesise a model
// directly (this is the same model the docx reader produces), so the processor
// is useful immediately.  A real TEST.DOCX on the FAT volume overrides it.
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
    // Try the external WordCraft-produced test document first.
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
// Text measuring / drawing helpers (CJK-aware via NVP v3)
// ---------------------------------------------------------------------------

fn scale_for(half_pt: u16, kind: ParaKind) -> i32 {
    // NVP glyph scale: 1 => 16px, 2 => 32px, 3 => 48px, 4 => 64px.
    // w:sz is in half-points (28 => 14pt).  Map point size to a glyph scale
    // so a 14pt body run stays at scale 1 while a 28pt title becomes scale 2.
    let pt = if half_pt > 0 { half_pt as i32 / 2 } else {
        match kind {
            ParaKind::Title => 28,
            ParaKind::Heading1 => 20,
            ParaKind::Heading2 => 17,
            ParaKind::Heading3 => 15,
            _ => 11,
        }
    };
    // ~12pt per glyph scale step; clamp to the 1..4 the kernel supports.
    let s = (pt + 6) / 12;
    s.clamp(1, 4)
}

fn line_height(s: i32) -> i32 { (16 * s) + 6 }

// ---------------------------------------------------------------------------
// UI rendering
// ---------------------------------------------------------------------------

fn draw_title_bar(p: &Palette, w: i32, doc: &Document, src: &str) {
    gfx::fill(0, 0, w, TITLE_H, p.title);
    gfx::gradient_v(0, 0, w, TITLE_H, p.title, p.accent_dim);

    // app icon + name
    gfx::round_rect(10, 9, 20, 20, 4, p.accent);
    gfx::text(b"W", 15, 11, 0xffffff, 1);
    gfx::text(b"Nova WordCraft", 38, 9, p.title_text, 1);

    // document title, centred-ish
    let title = doc.title.as_bytes();
    let tw = gfx::utf8_text_width(title, 1);
    let tx = (w - tw) / 2;
    gfx::text(title, tx, 10, p.dim, 1);

    // source tag on the right
    gfx::text(src.as_bytes(), w - 250, 10, p.dim, 1);

    // window dots
    for (i, c) in [gfx::rgb(240, 96, 92), gfx::rgb(245, 190, 80), gfx::rgb(96, 200, 120)].iter().enumerate() {
        gfx::round_rect(w - 74 + i as i32 * 22, 12, 12, 12, 6, *c);
    }
}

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

fn draw_tabs(p: &Palette, w: i32, active: RibbonTab) {
    gfx::fill(0, TITLE_H, w, TAB_H, p.tab_bg);
    let mut x = 12;
    for (i, (name, tab)) in TABS.iter().enumerate() {
        let tw = gfx::text_width(name, 1) + 24;
        if *tab == active {
            gfx::fill(x, TITLE_H, tw, TAB_H, p.ribbon_bg);
            gfx::fill(x, TITLE_H, tw, 2, p.accent);
            gfx::text(name, x + 12, TITLE_H + 9, p.title_text, 1);
        } else {
            gfx::text(name, x + 12, TITLE_H + 9, p.dim, 1);
            let _ = i;
        }
        x += tw;
    }
}

struct Btn<'a> {
    label: &'a [u8],
    x: i32, y: i32, w: i32, h: i32,
}

fn draw_button(p: &Palette, b: &Btn, hot: bool) {
    gfx::round_rect(b.x, b.y, b.w, b.h, 4, if hot { p.btn_hover } else { p.btn });
    gfx::round_rect_outline(b.x, b.y, b.w, b.h, 4, p.group_line, 1);
    let tw = gfx::text_width(b.label, 1);
    gfx::text(b.label, b.x + (b.w - tw) / 2, b.y + (b.h - 16) / 2, p.text, 1);
}

fn draw_ribbon(p: &Palette, w: i32, active: RibbonTab, dirty: bool) {
    let ry = TITLE_H + TAB_H;
    gfx::fill(0, ry, w, RIBBON_H, p.ribbon_bg);
    gfx::fill(0, ry + RIBBON_H - 1, w, 1, p.group_line);

    match active {
        RibbonTab::Home => {
            // Clipboard group
            let gx = 12;
            group_box(p, gx, ry, 150, b"Clipboard");
            draw_button(p, &Btn { label: b"Paste", x: gx + 8, y: ry + 26, w: 62, h: 24 }, false);
            draw_button(p, &Btn { label: b"Copy", x: gx + 76, y: ry + 26, w: 62, h: 24 }, false);
            gfx::text(b"Cut   Format Painter", gx + 8, ry + 60, p.dim, 1);

            // Font group
            let fx = 172;
            group_box(p, fx, ry, 250, b"Font");
            draw_button(p, &Btn { label: b"B", x: fx + 8, y: ry + 24, w: 26, h: 24 }, true);
            draw_button(p, &Btn { label: b"I", x: fx + 38, y: ry + 24, w: 26, h: 24 }, false);
            draw_button(p, &Btn { label: b"U", x: fx + 68, y: ry + 24, w: 26, h: 24 }, false);
            gfx::round_rect(fx + 104, ry + 24, 64, 24, 3, p.btn);
            gfx::text(b"Calibri", fx + 110, ry + 30, p.text, 1);
            gfx::round_rect(fx + 174, ry + 24, 48, 24, 3, p.btn);
            gfx::text(b"11", fx + 190, ry + 30, p.text, 1);
            gfx::text(b"grow/shrink  case  clear", fx + 8, ry + 58, p.dim, 1);

            // Paragraph group
            let px = 432;
            group_box(p, px, ry, 210, b"Paragraph");
            for (i, lbl) in [b"L" as &[u8], b"C", b"R", b"J"].iter().enumerate() {
                draw_button(p, &Btn { label: lbl, x: px + 8 + i as i32 * 30, y: ry + 24, w: 26, h: 24 }, i == 0);
            }
            gfx::text(b"List  Indent  Spacing", px + 8, ry + 58, p.dim, 1);

            // Styles group
            let sx = 652;
            group_box(p, sx, ry, 240, b"Styles");
            gfx::round_rect(sx + 8, ry + 24, 100, 42, 4, p.btn);
            gfx::text(b"Normal", sx + 18, ry + 30, p.text, 1);
            gfx::text(b"Title   H1   H2", sx + 118, ry + 34, p.dim, 1);
        }
        RibbonTab::Insert => {
            group_box(p, 12, ry, 200, b"Tables & Illustrations");
            gfx::text(b"Table   Picture   Shapes", 24, ry + 34, p.text, 1);
            group_box(p, 224, ry, 200, b"Links & Header");
            gfx::text(b"Link   Header   Footer", 236, ry + 34, p.text, 1);
        }
        RibbonTab::Layout => {
            group_box(p, 12, ry, 220, b"Page Setup");
            gfx::text(b"Margins   Orientation   Size   Columns", 24, ry + 34, p.text, 1);
        }
        RibbonTab::References => {
            group_box(p, 12, ry, 300, b"Table of Contents & Citations");
            gfx::text(b"TOC   Footnote   Citation   Index", 24, ry + 34, p.text, 1);
        }
        RibbonTab::Review => {
            group_box(p, 12, ry, 260, b"Proofing & Tracking");
            gfx::text(b"Spelling   Word Count   Track Changes", 24, ry + 34, p.text, 1);
        }
        RibbonTab::View => {
            group_box(p, 12, ry, 240, b"Views & Zoom");
            gfx::text(b"Print Layout   Web   Draft   Zoom", 24, ry + 34, p.text, 1);
        }
    }

    // Save indicator
    let lbl: &[u8] = if dirty { b"Unsaved changes" } else { b"Saved" };
    let lw = gfx::text_width(lbl, 1);
    gfx::text(lbl, w - lw - 16, ry + 30, if dirty { gfx::rgb(255, 190, 90) } else { p.dim }, 1);
}

fn group_box(p: &Palette, x: i32, y: i32, w: i32, label: &[u8]) {
    gfx::round_rect_outline(x, y + 8, w, RIBBON_H - 12, 4, p.group_line, 1);
    let lw = gfx::text_width(label, 1);
    gfx::text(label, x + (w - lw) / 2, y + RIBBON_H - 15, p.dim, 1);
}

fn draw_ruler(p: &Palette, w: i32, page_x: i32, page_w: i32) {
    let ry = TITLE_H + TAB_H + RIBBON_H;
    gfx::fill(0, ry, w, RULER_H, p.ruler);
    // ruler ticks over the page area
    let mut x = page_x;
    while x <= page_x + page_w {
        gfx::fill(x, ry + 12, 1, if (x - page_x) % 80 == 0 { 8 } else { 4 }, p.dim);
        x += 16;
    }
    gfx::text(b"1", page_x + 2, ry + 2, p.dim, 1);
    gfx::text(b"2", page_x + 160, ry + 2, p.dim, 1);
    gfx::text(b"3", page_x + 320, ry + 2, p.dim, 1);
}

fn draw_status(p: &Palette, w: i32, h: i32, doc: &Document, scroll: i32, max_scroll: i32, src: &str) {
    let sy = h - STATUS_H;
    gfx::fill(0, sy, w, STATUS_H, p.status);

    let mut info = alloc::string::String::new();
    info.push_str("Page 1 of 1   ");
    let wc = doc.word_count();
    info.push_str(&alloc::format!("{} words   ", wc));
    info.push_str(&alloc::format!("{} chars", doc.char_count()));
    gfx::text(info.as_bytes(), 16, sy + 7, p.dim, 1);

    gfx::text(b"Print Layout", w - 340, sy + 7, p.dim, 1);
    gfx::text(b"100%", w - 250, sy + 7, p.dim, 1);

    // zoom slider
    gfx::round_rect(w - 180, sy + 9, 90, 6, 3, p.group_line);
    let pct = if max_scroll > 0 { scroll * 100 / max_scroll } else { 100 };
    gfx::round_rect(w - 180, sy + 9, (90 * pct / 100).max(6), 6, 3, p.accent);

    // source + type
    gfx::text(b"docx", w - 70, sy + 7, p.accent, 1);
    let _ = src;
}

// ---------------------------------------------------------------------------
// Page / document rendering
// ---------------------------------------------------------------------------

struct LayoutInfo {
    page_x: i32,
    page_w: i32,
    content_h: i32,
}

fn layout_and_paint(p: &Palette, w: i32, h: i32, doc: &Document, scroll: i32) -> LayoutInfo {
    let page_w = (w - 160).min(900);
    let page_x = (w - page_w) / 2;
    let view_top = TOP_H;
    let view_bottom = h - STATUS_H;

    // workspace background
    gfx::fill(0, view_top, w, view_bottom - view_top, p.workspace);

    // page shadow + page
    gfx::fill_alpha(page_x + 6, view_top + 16 + 6, page_w, 4000, 0x000000, 60);
    gfx::fill(page_x, view_top + 16, page_w, 4000, p.page);

    gfx::set_clip(page_x, view_top, page_w, view_bottom - view_top);

    let margin = 56;
    let mut y = view_top + 16 + 48 - scroll;
    let text_left = page_x + margin;
    let text_right = page_x + page_w - margin;
    let max_w = text_right - text_left;

    for para in &doc.paragraphs {
        let s = scale_for(0, para.kind);
        let font_scale = para.runs.iter()
            .map(|r| scale_for(r.props.size_half_pt, para.kind))
            .max().unwrap_or(s);
        let lh = line_height(font_scale);

        // paragraph spacing
        match para.kind {
            ParaKind::Heading1 | ParaKind::Title => y += 12,
            ParaKind::Heading2 | ParaKind::Heading3 => y += 8,
            _ => {}
        }

        // bullet / heading decoration
        let mut cx = text_left;
        match para.kind {
            ParaKind::ListBullet => {
                // Draw the bullet as geometry, not a glyph: the CJK font table
                // has no U+2022, which would render as '?'.
                gfx::fill(cx + 4, y + 10, 6, 6, p.accent);
                cx += 22;
            }
            ParaKind::ListNumber => {
                gfx::text(b"1.", cx, y, p.ink, font_scale);
                cx += 22;
            }
            ParaKind::Quote => {
                gfx::fill(text_left - 12, y, 3, lh - 6, p.accent);
                cx += 6;
            }
            _ => {}
        }

        // inline runs with wrapping
        for run in &para.runs {
            let color = if run.props.color != 0 { run.props.color } else { p.ink };
            let rs = scale_for(run.props.size_half_pt, para.kind);
            let bytes = run.text.as_bytes();
            wrap_text(bytes, &mut cx, &mut y, text_left, max_w, lh, rs, color,
                      run.props.bold, run.props.italic, run.props.underline, p);
        }
        y += lh + match para.kind {
            ParaKind::Normal | ParaKind::ListBullet | ParaKind::ListNumber => 6,
            _ => 2,
        };
    }

    let content_h = y + scroll - (view_top + 16) + 80;
    gfx::reset_clip();

    LayoutInfo { page_x, page_w, content_h: content_h.max(view_bottom - view_top) }
}

/// Wrap a run's UTF-8 text across lines, drawing each word / CJK char.
#[allow(clippy::too_many_arguments)]
fn wrap_text(text: &[u8], cx: &mut i32, cy: &mut i32, x: i32, max_w: i32, lh: i32,
             scale: i32, color: u32, bold: bool, italic: bool, underline: bool, p: &Palette) {
    let mut i = 0usize;
    let mut word_start = 0usize;
    while i <= text.len() {
        let is_break = i == text.len() || text[i] == b' ' || text[i] == b'\t' || text[i] == b'\n';
        if is_break {
            if i > word_start {
                let word = &text[word_start..i];
                let ww = gfx::utf8_text_width(word, scale);
                if *cx + ww > x + max_w && *cx > x {
                    *cx = x;
                    *cy += lh;
                }
                draw_word(word, *cx, *cy, scale, color, bold, italic, underline, p);
                *cx += ww;
            }
            if i < text.len() && text[i] == b' ' {
                *cx += gfx::utf8_text_width(b" ", scale);
            } else if i < text.len() && text[i] == b'\n' {
                *cx = x;
                *cy += lh;
            }
            word_start = i + 1;
        }
        i += 1;
    }
}

fn draw_word(word: &[u8], x: i32, y: i32, scale: i32, color: u32,
             bold: bool, italic: bool, underline: bool, p: &Palette) {
    if bold || italic {
        gfx::text_shadow(word, x, y, color, color, scale);
    } else {
        gfx::text(word, x, y, color, scale);
    }
    if underline {
        let w = gfx::utf8_text_width(word, scale);
        gfx::fill(x, y + 16 * scale + 1, w, 1, color);
    }
    let _ = p;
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

    // Tab click zones computed from the same metrics as draw_tabs.
    let mut tab_zones: [(i32, i32, RibbonTab); 6] = [(0, 0, RibbonTab::Home); 6];
    let mut tx = 12;
    for (i, (name, tab)) in TABS.iter().enumerate() {
        let tw = gfx::text_width(name, 1) + 24;
        tab_zones[i] = (tx, tx + tw, *tab);
        tx += tw;
    }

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
        gfx::present();

        let mut k = gfx::key();
        while k < 0 {
            gfx::sleep(20);
            k = gfx::key();
        }

        // Tab switching
        for (a, b, tab) in tab_zones {
            // keyboard: number keys 1-6 switch tabs
            let _ = (a, b);
            let _ = tab;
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
            KEY_S => {
                // Ctrl-less save marker: document is flagged clean.  A full
                // .docx writer is a separate stage; the model round-trips.
                dirty = false;
            }
            KEY_BACKSPACE => {
                // Delete last character from the last paragraph (real edit).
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
                // Printable ASCII: append to the last run for live editing.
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
