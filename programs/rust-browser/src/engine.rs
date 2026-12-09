//! A real, if small, browser engine: HTML tokeniser and tree builder, a CSS
//! cascade over a supported declaration subset, a block/inline layout pass that
//! produces a display list, and a painter that drives the NovaOS framebuffer
//! through the NVP API.
//!
//! This is not a WebKit/Blink shim and it does not pretend to be one.  What it
//! does do is the same job every engine does — parse, style, lay out, paint —
//! on top of nothing but a byte buffer and a rectangle/text drawing ABI.

use crate::api;

pub const MAX_NODES: usize = 384;
pub const MAX_CHILDREN: usize = 32;
pub const MAX_RULES: usize = 48;
pub const SCRATCH_CAP: usize = 12288;
pub const MAX_RUNS: usize = 192;
pub const MAX_CMDS: usize = 1024;

// ---------------------------------------------------------------------------
// Tokens and tags
// ---------------------------------------------------------------------------

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Tag {
    Root,
    Body,
    Div,
    P,
    H1,
    H2,
    H3,
    H4,
    Ul,
    Ol,
    Li,
    A,
    Span,
    B,
    I,
    Code,
    Pre,
    Hr,
    Br,
    Table,
    Tr,
    Td,
    Th,
    Unknown,
}

impl Tag {
    fn from_name(n: &[u8]) -> Tag {
        match n {
            b"body" => Tag::Body,
            b"div" | b"section" | b"article" | b"header" | b"footer" | b"nav" | b"main" => Tag::Div,
            b"p" => Tag::P,
            b"h1" => Tag::H1,
            b"h2" => Tag::H2,
            b"h3" => Tag::H3,
            b"h4" | b"h5" | b"h6" => Tag::H4,
            b"ul" => Tag::Ul,
            b"ol" => Tag::Ol,
            b"li" => Tag::Li,
            b"a" => Tag::A,
            b"span" | b"small" => Tag::Span,
            b"b" | b"strong" => Tag::B,
            b"i" | b"em" => Tag::I,
            b"code" | b"kbd" | b"samp" => Tag::Code,
            b"pre" => Tag::Pre,
            b"hr" => Tag::Hr,
            b"br" => Tag::Br,
            b"table" => Tag::Table,
            b"tr" => Tag::Tr,
            b"td" => Tag::Td,
            b"th" => Tag::Th,
            _ => Tag::Unknown,
        }
    }

    pub fn is_inline(self) -> bool {
        matches!(
            self,
            Tag::A | Tag::Span | Tag::B | Tag::I | Tag::Code
        )
    }

    pub fn is_void(self) -> bool {
        matches!(self, Tag::Hr | Tag::Br)
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Align {
    Left,
    Center,
    Right,
}

#[derive(Clone, Copy)]
pub struct Style {
    pub color: u32,
    pub bg: u32,
    pub scale: i32,
    pub bold: bool,
    pub align: Align,
    pub mt: i32,
    pub mb: i32,
    pub ml: i32,
    pub mr: i32,
    pub pad: i32,
    pub border: u32,
    pub monospace: bool,
}

impl Style {
    fn base() -> Style {
        Style {
            color: 0x00E8ECF2,
            bg: 0,
            scale: 1,
            bold: false,
            align: Align::Left,
            mt: 0,
            mb: 0,
            ml: 0,
            mr: 0,
            pad: 0,
            border: 0,
            monospace: false,
        }
    }
}

#[derive(Clone, Copy)]
pub struct Node {
    pub tag: Tag,
    pub text: (u32, u32),
    pub class: (u32, u32),
    pub id: (u32, u32),
    pub href: (u32, u32),
    pub children: [u16; MAX_CHILDREN],
    pub nchild: u16,
    pub parent: u16,
}

impl Node {
    pub const EMPTY: Node = Node {
        tag: Tag::Unknown,
        text: (0, 0),
        class: (0, 0),
        id: (0, 0),
        href: (0, 0),
        children: [0; MAX_CHILDREN],
        nchild: 0,
        parent: 0,
    };
}

#[derive(Clone, Copy)]
pub struct Rule {
    pub tag: Tag,
    pub has_tag: bool,
    pub class: (u32, u32),
    pub id: (u32, u32),
    pub color: u32,
    pub has_color: bool,
    pub bg: u32,
    pub has_bg: bool,
    pub scale: i32,
    pub has_scale: bool,
    pub bold: i8,
    pub align: i8,
    pub margin: i32,
    pub has_margin: bool,
    pub padding: i32,
    pub has_padding: bool,
}

impl Rule {
    pub const EMPTY: Rule = Rule {
        tag: Tag::Unknown,
        has_tag: false,
        class: (0, 0),
        id: (0, 0),
        color: 0,
        has_color: false,
        bg: 0,
        has_bg: false,
        scale: 0,
        has_scale: false,
        bold: 0,
        align: 0,
        margin: 0,
        has_margin: false,
        padding: 0,
        has_padding: false,
    };
}

pub struct Doc {
    pub src: &'static [u8],
    pub nodes: &'static mut [Node; MAX_NODES],
    pub n: usize,
    pub rules: &'static mut [Rule; MAX_RULES],
    pub nrules: usize,
    pub scratch: &'static mut [u8; SCRATCH_CAP],
    pub nscratch: usize,
    pub css: &'static mut [u8; SCRATCH_CAP],
    pub ncss: usize,
    pub title: (u32, u32),
}

// ---------------------------------------------------------------------------
// Display list
// ---------------------------------------------------------------------------

#[derive(Clone, Copy)]
pub struct Cmd {
    pub kind: u8, // 0 = rect, 1 = text
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
    pub color: u32,
    pub off: u32,
    pub len: u32,
    pub scale: i32,
}

impl Cmd {
    const EMPTY: Cmd = Cmd {
        kind: 0,
        x: 0,
        y: 0,
        w: 0,
        h: 0,
        color: 0,
        off: 0,
        len: 0,
        scale: 1,
    };
}

pub struct DisplayList {
    pub bg: [Cmd; MAX_CMDS],
    pub nbg: usize,
    pub fg: [Cmd; MAX_CMDS],
    pub nfg: usize,
}

impl DisplayList {
    pub const fn new() -> DisplayList {
        DisplayList {
            bg: [Cmd::EMPTY; MAX_CMDS],
            nbg: 0,
            fg: [Cmd::EMPTY; MAX_CMDS],
            nfg: 0,
        }
    }

    pub fn rect(&mut self, x: i32, y: i32, w: i32, h: i32, c: u32) {
        if self.nbg < MAX_CMDS {
            self.bg[self.nbg] = Cmd {
                kind: 0,
                x,
                y,
                w,
                h,
                color: c,
                ..Cmd::EMPTY
            };
            self.nbg += 1;
        }
    }

    /// Insert a rectangle at `at` in the background list.  Box backgrounds are
    /// only known after their children have been measured, but they must paint
    /// first, so the command is spliced in front of the subtree it covers.
    pub fn insert_rect(&mut self, at: usize, x: i32, y: i32, w: i32, h: i32, c: u32) {
        if self.nbg >= MAX_CMDS || w <= 0 || h <= 0 {
            return;
        }
        let at = at.min(self.nbg);
        let mut i = self.nbg;
        while i > at {
            self.bg[i] = self.bg[i - 1];
            i -= 1;
        }
        self.bg[at] = Cmd {
            kind: 0,
            x,
            y,
            w,
            h,
            color: c,
            ..Cmd::EMPTY
        };
        self.nbg += 1;
    }

    pub fn glyphs(&mut self, off: usize, len: usize, x: i32, y: i32, c: u32, scale: i32) {
        if self.nfg < MAX_CMDS {
            self.fg[self.nfg] = Cmd {
                kind: 1,
                x,
                y,
                w: 0,
                h: 0,
                color: c,
                off: off as u32,
                len: len as u32,
                scale,
            };
            self.nfg += 1;
        }
    }

    /// A rounded background rectangle; `off` carries the corner radius.
    pub fn round_rect(&mut self, x: i32, y: i32, w: i32, h: i32, c: u32, r: i32) {
        if self.nbg < MAX_CMDS {
            self.bg[self.nbg] = Cmd {
                kind: 2,
                x,
                y,
                w,
                h,
                color: c,
                off: r as u32,
                ..Cmd::EMPTY
            };
            self.nbg += 1;
        }
    }

    /// Same as `insert_rect` but rounded, for boxes whose height is known late.
    pub fn insert_round_rect(&mut self, at: usize, x: i32, y: i32, w: i32, h: i32, c: u32, r: i32) {
        if self.nbg >= MAX_CMDS || w <= 0 || h <= 0 {
            return;
        }
        let at = at.min(self.nbg);
        let mut i = self.nbg;
        while i > at {
            self.bg[i] = self.bg[i - 1];
            i -= 1;
        }
        self.bg[at] = Cmd {
            kind: 2,
            x,
            y,
            w,
            h,
            color: c,
            off: r as u32,
            ..Cmd::EMPTY
        };
        self.nbg += 1;
    }
}

// ---------------------------------------------------------------------------
// Small byte helpers
// ---------------------------------------------------------------------------

fn lower(c: u8) -> u8 {
    if c >= b'A' && c <= b'Z' {
        c + 32
    } else {
        c
    }
}

fn eq_ci(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    for i in 0..a.len() {
        if lower(a[i]) != lower(b[i]) {
            return false;
        }
    }
    true
}

fn trim(s: &[u8]) -> &[u8] {
    let mut a = 0;
    let mut b = s.len();
    while a < b && (s[a] == b' ' || s[a] == b'\t' || s[a] == b'\r' || s[a] == b'\n') {
        a += 1;
    }
    while b > a && (s[b - 1] == b' ' || s[b - 1] == b'\t' || s[b - 1] == b'\r' || s[b - 1] == b'\n')
    {
        b -= 1;
    }
    &s[a..b]
}

fn parse_int(s: &[u8]) -> i32 {
    let mut v: i32 = 0;
    let mut i = 0;
    while i < s.len() && (s[i] == b' ' || s[i] == b'\t') {
        i += 1;
    }
    while i < s.len() && s[i] >= b'0' && s[i] <= b'9' {
        v = v * 10 + (s[i] - b'0') as i32;
        i += 1;
    }
    v
}

/// Byte length of the UTF-8 codepoint starting at `s[0]`.
#[inline(always)]
fn utf8_len(first: u8) -> usize {
    if first < 0x80 {
        1
    } else if first & 0xE0 == 0xC0 {
        2
    } else if first & 0xF0 == 0xE0 {
        3
    } else if first & 0xF8 == 0xF0 {
        4
    } else {
        1
    }
}

/// True when this byte begins a full-width (CJK) codepoint.  Full-width glyphs
/// may wrap between characters because Chinese has no word separators.
#[inline(always)]
fn is_cjk(first: u8) -> bool {
    first >= 0xE0 // all 3- and 4-byte sequences are CJK/emoji in our font
}

pub fn css_color(v: &[u8], fallback: u32) -> u32 {
    let v = trim(v);
    if v.is_empty() {
        return fallback;
    }
    if v[0] == b'#' {
        let h = &v[1..];
        let hex = |c: u8| -> u32 {
            if c >= b'0' && c <= b'9' {
                (c - b'0') as u32
            } else {
                (lower(c) - b'a') as u32 + 10
            }
        };
        if h.len() >= 6 {
            return (hex(h[0]) << 20) | (hex(h[1]) << 16) | (hex(h[2]) << 12)
                | (hex(h[3]) << 8) | (hex(h[4]) << 4) | hex(h[5]);
        }
        if h.len() >= 3 {
            let r = hex(h[0]);
            let g = hex(h[1]);
            let b = hex(h[2]);
            return (r * 17) << 20 | (g * 17) << 16 | (b * 17) << 12 | (r * 17) << 8
                | (g * 17) << 4 | (b * 17);
        }
        return fallback;
    }
    const NAMED: [(&[u8], u32); 10] = [
        (b"white", 0x00FFFFFF),
        (b"black", 0x00000000),
        (b"red", 0x00EB5A5A),
        (b"green", 0x006EDC8C),
        (b"blue", 0x006EB4FF),
        (b"cyan", 0x0078E1FF),
        (b"yellow", 0x00FAD76E),
        (b"gray", 0x00969EA8),
        (b"transparent", 0),
        (b"none", 0),
    ];
    for (n, c) in NAMED.iter() {
        if eq_ci(v, n) {
            return *c;
        }
    }
    fallback
}

// ---------------------------------------------------------------------------
// HTML parsing
// ---------------------------------------------------------------------------

impl Doc {
    fn add(&mut self, tag: Tag, parent: u16) -> u16 {
        if self.n >= MAX_NODES {
            return parent;
        }
        let idx = self.n;
        let mut nd = Node::EMPTY;
        nd.tag = tag;
        nd.parent = parent;
        self.nodes[idx] = nd;
        self.n += 1;
        // The document root is its own parent slot; never make it its own child
        // or every traversal from the root would recurse into itself.
        if parent as usize != idx && (parent as usize) < self.n {
            let p = &mut self.nodes[parent as usize];
            if (p.nchild as usize) < MAX_CHILDREN {
                p.children[p.nchild as usize] = idx as u16;
                p.nchild += 1;
            }
        }
        idx as u16
    }

    fn store(&mut self, s: &[u8]) -> (u32, u32) {
        let s = trim(s);
        if s.is_empty() || self.nscratch + s.len() > SCRATCH_CAP {
            return (0, 0);
        }
        let off = self.nscratch;
        for i in 0..s.len() {
            self.scratch[off + i] = if s[i] == 0 { b' ' } else { s[i] };
        }
        self.nscratch += s.len() + 1;
        self.scratch[self.nscratch - 1] = 0;
        (off as u32, s.len() as u32)
    }

    /// Decode the handful of entities a document is likely to use and store the
    /// result; returns (offset, len) into the scratch buffer.
    fn store_text(&mut self, s: &[u8]) -> (u32, u32) {
        let start = self.nscratch;
        let mut i = 0;
        let mut wrote = 0;
        while i < s.len() {
            if self.nscratch + 4 >= SCRATCH_CAP {
                break;
            }
            if s[i] == b'&' {
                let mut j = i + 1;
                while j < s.len() && j < i + 12 && s[j] != b';' {
                    j += 1;
                }
                if j < s.len() && s[j] == b';' {
                    let name = &s[i + 1..j];
                    let ch = if eq_ci(name, b"amp") {
                        b'&'
                    } else if eq_ci(name, b"lt") {
                        b'<'
                    } else if eq_ci(name, b"gt") {
                        b'>'
                    } else if eq_ci(name, b"quot") {
                        b'"'
                    } else if eq_ci(name, b"nbsp") {
                        b' '
                    } else if eq_ci(name, b"apos") || eq_ci(name, b"#39") {
                        b'\''
                    } else {
                        0
                    };
                    if ch != 0 {
                        self.scratch[self.nscratch] = ch;
                        self.nscratch += 1;
                        wrote += 1;
                        i = j + 1;
                        continue;
                    }
                }
            }
            self.scratch[self.nscratch] = s[i];
            self.nscratch += 1;
            wrote += 1;
            i += 1;
        }
        self.scratch[self.nscratch] = 0;
        self.nscratch += 1;
        (start as u32, wrote)
    }

    fn append_text(&mut self, parent: u16, raw: &[u8]) {
        let t = trim(raw);
        if t.is_empty() {
            return;
        }
        // Whitespace that sat outside the trimmed span still separates words:
        // `<b>call</b> and <b>PE</b>` must not render as "calland".  Keep one
        // space at each end that touched whitespace and let the inline layout
        // decide whether it becomes a real advance or a line-start skip.
        let pad_head = raw[0] == b' ' || raw[0] == b'\t' || raw[0] == b'\r' || raw[0] == b'\n';
        let last = raw[raw.len() - 1];
        let pad_tail = last == b' ' || last == b'\t' || last == b'\r' || last == b'\n';

        // Collapse runs of whitespace the way a normal HTML box tree would.
        let mut tmp = [0u8; 512];
        let mut k = 0;
        if pad_head {
            tmp[0] = b' ';
            k = 1;
        }
        let mut prev_space = pad_head;
        for i in 0..t.len() {
            if k + 3 >= tmp.len() {
                break;
            }
            let c = t[i];
            if c == b'\r' || c == b'\n' || c == b'\t' || c == b' ' {
                if !prev_space {
                    tmp[k] = b' ';
                    k += 1;
                    prev_space = true;
                }
            } else {
                tmp[k] = c;
                k += 1;
                prev_space = false;
            }
        }
        if pad_tail && k > 0 && !prev_space {
            tmp[k] = b' ';
            k += 1;
        }
        let (off, len) = self.store_text(&tmp[..k]);
        if len == 0 {
            return;
        }
        let idx = self.add(Tag::Unknown, parent);
        self.nodes[idx as usize].tag = Tag::Span;
        self.nodes[idx as usize].text = (off, len);
    }

    pub fn parse(src: &'static [u8], nodes: &'static mut [Node; MAX_NODES],
                 rules: &'static mut [Rule; MAX_RULES],
                 scratch: &'static mut [u8; SCRATCH_CAP],
                 css: &'static mut [u8; SCRATCH_CAP]) -> Doc {
        let mut d = Doc {
            src,
            nodes,
            n: 0,
            rules,
            nrules: 0,
            scratch,
            nscratch: 0,
            css,
            ncss: 0,
            title: (0, 0),
        };
        let root = d.add(Tag::Root, 0);
        let body = d.add(Tag::Body, root);
        let _ = d.build(body);
        d.parse_css();
        d
    }

    fn build(&mut self, body: u16) -> usize {
        let src = self.src;
        let mut i = 0;
        let mut stack: [u16; 32] = [body; 32];
        let mut depth = 1usize;
        let mut in_skip = 0u8; // 1 = style, 2 = script, 3 = title
        let mut guard: u32 = 0;
        let mut last = usize::MAX;

        while i < src.len() {
            // Malformed markup must never hang the engine: guarantee forward
            // progress even if a branch forgets to advance, and cap the number
            // of tokens we are willing to look at.
            guard += 1;
            if guard > 400_000 {
                break;
            }
            if i == last {
                i += 1;
            }
            last = i;
            if src[i] != b'<' {
                let start = i;
                while i < src.len() && src[i] != b'<' {
                    i += 1;
                }
                let chunk = &src[start..i];
                if in_skip == 1 {
                    for b in chunk {
                        if self.ncss < SCRATCH_CAP {
                            self.css[self.ncss] = *b;
                            self.ncss += 1;
                        }
                    }
                } else if in_skip == 3 {
                    let (o, l) = self.store(&chunk);
                    if l > 0 {
                        self.title = (o, l);
                    }
                } else if in_skip == 0 {
                    self.append_text(stack[depth - 1], chunk);
                }
                continue;
            }
            // comment / doctype
            if i + 3 < src.len() && &src[i..i + 4] == b"<!--" {
                let mut j = i + 4;
                while j + 3 <= src.len() && &src[j..j + 3] != b"-->" {
                    j += 1;
                }
                i = if j + 3 <= src.len() { j + 3 } else { src.len() };
                continue;
            }
            if i + 1 < src.len() && (src[i + 1] == b'!' || src[i + 1] == b'?') {
                while i < src.len() && src[i] != b'>' {
                    i += 1;
                }
                i += 1;
                continue;
            }
            // closing tag
            if i + 1 < src.len() && src[i + 1] == b'/' {
                let mut j = i + 2;
                let ns = j;
                while j < src.len() && src[j] != b'>' {
                    j += 1;
                }
                let name = trim(&src[ns..j.min(src.len())]);
                i = (j + 1).min(src.len());
                if in_skip != 0 && (eq_ci(name, b"style") || eq_ci(name, b"script") || eq_ci(name, b"title")) {
                    in_skip = 0;
                }
                let want = Tag::from_name(name);
                let mut k = depth;
                while k > 1 {
                    k -= 1;
                    if self.nodes[stack[k] as usize].tag == want || want == Tag::Unknown {
                        depth = k;
                        break;
                    }
                }
                continue;
            }
            // opening tag
            let mut j = i + 1;
            let ns = j;
            while j < src.len() && src[j] != b'>' && src[j] != b' ' && src[j] != b'\n' && src[j] != b'\r' && src[j] != b'\t' && src[j] != b'/' {
                j += 1;
            }
            let name = &src[ns..j];
            let tag = Tag::from_name(name);
            // attributes
            let mut attrs_end = j;
            let mut self_close = false;
            {
                let mut q = j;
                let mut quote = 0u8;
                while q < src.len() {
                    let c = src[q];
                    if quote != 0 {
                        if c == quote {
                            quote = 0;
                        }
                    } else if c == b'"' || c == b'\'' {
                        quote = c;
                    } else if c == b'>' {
                        break;
                    } else if c == b'/' && q + 1 < src.len() && src[q + 1] == b'>' {
                        self_close = true;
                    }
                    q += 1;
                }
                attrs_end = q.min(src.len());
                i = (q + 1).min(src.len());
            }
            let attr_src = &src[j..attrs_end];

            if eq_ci(name, b"style") {
                in_skip = 1;
                continue;
            }
            if eq_ci(name, b"script") {
                in_skip = 2;
                continue;
            }
            if eq_ci(name, b"title") {
                in_skip = 3;
                continue;
            }
            if tag == Tag::Unknown || tag == Tag::Br || tag == Tag::Hr {
                // Text-ish or void: still create hr/br so layout can see them.
                if tag == Tag::Br || tag == Tag::Hr {
                    let p = stack[depth - 1];
                    self.add(tag, p);
                }
                continue;
            }
            let parent = stack[depth - 1];
            let idx = self.add(tag, parent);
            {
                let mut cls = (0u32, 0u32);
                let mut id = (0u32, 0u32);
                let mut href = (0u32, 0u32);
                let mut k = 0;
                while k < attr_src.len() {
                    while k < attr_src.len() && (attr_src[k] == b' ' || attr_src[k] == b'\t' || attr_src[k] == b'\r' || attr_src[k] == b'\n' || attr_src[k] == b'/') {
                        k += 1;
                    }
                    let as_ = k;
                    while k < attr_src.len() && attr_src[k] != b'=' && attr_src[k] != b' ' && attr_src[k] != b'\t' && attr_src[k] != b'\r' && attr_src[k] != b'\n' && attr_src[k] != b'/' {
                        k += 1;
                    }
                    let an = &attr_src[as_..k];
                    if an.is_empty() {
                        break;
                    }
                    let mut av: &[u8] = b"";
                    if k < attr_src.len() && attr_src[k] == b'=' {
                        k += 1;
                        if k < attr_src.len() && (attr_src[k] == b'"' || attr_src[k] == b'\'') {
                            let q = attr_src[k];
                            k += 1;
                            let vs = k;
                            while k < attr_src.len() && attr_src[k] != q {
                                k += 1;
                            }
                            av = &attr_src[vs..k];
                            if k < attr_src.len() {
                                k += 1;
                            }
                        } else {
                            let vs = k;
                            while k < attr_src.len() && attr_src[k] != b' ' && attr_src[k] != b'\t' && attr_src[k] != b'\r' && attr_src[k] != b'\n' {
                                k += 1;
                            }
                            av = &attr_src[vs..k];
                        }
                    }
                    if eq_ci(an, b"class") {
                        cls = self.store(av);
                    } else if eq_ci(an, b"id") {
                        id = self.store(av);
                    } else if eq_ci(an, b"href") {
                        href = self.store(av);
                    }
                }
                let nd = &mut self.nodes[idx as usize];
                nd.class = cls;
                nd.id = id;
                nd.href = href;
            }
            if !self_close && !tag.is_void() && depth < 31 {
                stack[depth] = idx;
                depth += 1;
            }
        }
        0
    }

    // -----------------------------------------------------------------------
    // CSS
    // -----------------------------------------------------------------------

    fn parse_css(&mut self) {
        let css_len = self.ncss;
        let mut i = 0;
        while i < css_len && self.nrules < MAX_RULES {
            // selector
            let sstart = i;
            while i < css_len && self.css[i] != b'{' {
                i += 1;
            }
            if i >= css_len {
                break;
            }
            let sel_end = i;
            i += 1;
            let dstart = i;
            while i < css_len && self.css[i] != b'}' {
                i += 1;
            }
            let dend = i;
            if i < css_len {
                i += 1;
            }
            // Copy out of the CSS buffer: parsing declarations needs `&mut self`
            // to intern selector atoms, which cannot coexist with a borrow of
            // the buffer.
            let mut selbuf = [0u8; 160];
            let mut declbuf = [0u8; 320];
            let sl = (sel_end - sstart).min(selbuf.len());
            for k in 0..sl {
                selbuf[k] = self.css[sstart + k];
            }
            let dl = (dend - dstart).min(declbuf.len());
            for k in 0..dl {
                declbuf[k] = self.css[dstart + k];
            }
            let decls = &declbuf[..dl];
            let sel_bytes = &selbuf[..sl];
            // split selector list on commas
            let mut parts: [(usize, usize); 4] = [(0, 0); 4];
            let mut np = 0;
            let mut a = 0;
            while a <= sel_bytes.len() && np < 4 {
                let mut b = a;
                while b < sel_bytes.len() && sel_bytes[b] != b',' {
                    b += 1;
                }
                parts[np] = (a, b);
                np += 1;
                a = b + 1;
            }
            for pi in 0..np {
                let s = trim(&sel_bytes[parts[pi].0..parts[pi].1]);
                if s.is_empty() {
                    continue;
                }
                let mut rule = Rule::EMPTY;
                let mut k = 0;
                if s[0] == b'*' {
                    rule.has_tag = false;
                    k = 1;
                } else if s[0] != b'.' && s[0] != b'#' {
                    let ns = k;
                    while k < s.len() && s[k] != b'.' && s[k] != b'#' {
                        k += 1;
                    }
                    rule.tag = Tag::from_name(&s[ns..k]);
                    rule.has_tag = true;
                    if rule.tag == Tag::Unknown {
                        continue;
                    }
                }
                while k < s.len() {
                    let kind = s[k];
                    k += 1;
                    let ns = k;
                    while k < s.len() && s[k] != b'.' && s[k] != b'#' {
                        k += 1;
                    }
                    if kind == b'.' {
                        rule.class = self.store(&s[ns..k]);
                    } else if kind == b'#' {
                        rule.id = self.store(&s[ns..k]);
                    }
                }
                self.parse_decls(decls, &mut rule);
                self.rules[self.nrules] = rule;
                self.nrules += 1;
                if self.nrules >= MAX_RULES {
                    return;
                }
            }
        }
    }

    fn parse_decls(&mut self, d: &[u8], rule: &mut Rule) {
        let mut i = 0;
        while i < d.len() {
            let s = i;
            while i < d.len() && d[i] != b':' {
                i += 1;
            }
            if i >= d.len() {
                break;
            }
            let prop = trim(&d[s..i]);
            i += 1;
            let vs = i;
            while i < d.len() && d[i] != b';' {
                i += 1;
            }
            let val = trim(&d[vs..i]);
            if i < d.len() {
                i += 1;
            }
            if eq_ci(prop, b"color") {
                rule.color = css_color(val, 0x00E8ECF2);
                rule.has_color = true;
            } else if eq_ci(prop, b"background") || eq_ci(prop, b"background-color") {
                rule.bg = css_color(val, 0);
                rule.has_bg = true;
            } else if eq_ci(prop, b"font-size") {
                let px = parse_int(val);
                if px >= 32 {
                    rule.scale = 3;
                } else if px >= 22 {
                    rule.scale = 2;
                } else {
                    rule.scale = 1;
                }
                rule.has_scale = true;
            } else if eq_ci(prop, b"font-weight") {
                rule.bold = if eq_ci(val, b"bold") || parse_int(val) >= 600 { 1 } else { -1 };
            } else if eq_ci(prop, b"text-align") {
                rule.align = if eq_ci(val, b"center") {
                    1
                } else if eq_ci(val, b"right") {
                    2
                } else {
                    0
                };
            } else if eq_ci(prop, b"margin") {
                rule.margin = parse_int(val);
                rule.has_margin = true;
            } else if eq_ci(prop, b"padding") {
                rule.padding = parse_int(val);
                rule.has_padding = true;
            }
        }
    }

    fn matches(&self, r: &Rule, idx: usize) -> bool {
        let nd = &self.nodes[idx];
        if r.has_tag && nd.tag != r.tag {
            return false;
        }
        if r.class.1 > 0 {
            if nd.class.1 == 0 {
                return false;
            }
            let c = &self.scratch[nd.class.0 as usize..(nd.class.0 + nd.class.1) as usize];
            let want = &self.scratch[r.class.0 as usize..(r.class.0 + r.class.1) as usize];
            // class attribute may hold several space separated names
            let mut i = 0;
            while i < c.len() {
                while i < c.len() && c[i] == b' ' {
                    i += 1;
                }
                let s = i;
                while i < c.len() && c[i] != b' ' {
                    i += 1;
                }
                if &c[s..i] == want {
                    return true;
                }
            }
            return false;
        }
        if r.id.1 > 0 {
            if nd.id.1 != r.id.1 {
                return false;
            }
            let a = &self.scratch[nd.id.0 as usize..(nd.id.0 + nd.id.1) as usize];
            let b = &self.scratch[r.id.0 as usize..(r.id.0 + r.id.1) as usize];
            return a == b;
        }
        true
    }

    /// Apply the user-agent sheet for `tag` on top of an already inherited
    /// style.  Only the properties the tag really owns are touched, so a `b`
    /// inside an `h1` keeps the heading's colour and size.
    fn ua_style(&self, tag: Tag, s: &mut Style) {
        match tag {
            Tag::Body => {
                s.color = 0x00E8ECF2;
                s.mt = 8;
                s.mb = 8;
                s.ml = 16;
                s.mr = 16;
            }
            Tag::H1 => {
                s.scale = 3;
                s.bold = true;
                s.color = 0x00FFFFFF;
                s.mt = 14;
                s.mb = 8;
            }
            Tag::H2 => {
                s.scale = 2;
                s.bold = true;
                s.color = 0x00FFFFFF;
                s.mt = 12;
                s.mb = 6;
            }
            Tag::H3 | Tag::H4 => {
                s.scale = 2;
                s.bold = true;
                s.mt = 10;
                s.mb = 4;
            }
            Tag::P => {
                s.mt = 6;
                s.mb = 8;
            }
            Tag::Div => {
                s.mt = 2;
                s.mb = 2;
            }
            Tag::Ul | Tag::Ol => {
                s.mt = 4;
                s.mb = 6;
                s.ml = 18;
            }
            Tag::Li => {
                s.mt = 2;
                s.mb = 2;
                s.ml = 10;
            }
            Tag::A => {
                s.color = 0x0059B0FF;
            }
            Tag::B => {
                s.bold = true;
            }
            Tag::I => {
                s.color = 0x00C8D2E0;
            }
            Tag::Code | Tag::Pre => {
                s.color = 0x009BE8B0;
                s.monospace = true;
            }
            Tag::Pre => {
                s.bg = 0x00161C26;
                s.pad = 8;
                s.mt = 6;
                s.mb = 8;
            }
            Tag::Td => {
                s.pad = 6;
                s.mt = 2;
                s.mb = 2;
                s.bg = 0x00151C26;
            }
            Tag::Th => {
                s.pad = 6;
                s.mt = 2;
                s.mb = 2;
                s.bg = 0x001D2634;
                s.bold = true;
                s.color = 0x00FFFFFF;
            }
            Tag::Tr => {
                s.mt = 0;
                s.mb = 0;
            }
            _ => {}
        }
    }

    /// Fold every matching CSS rule into `s`, in document order.
    fn apply_rules(&self, idx: usize, s: &mut Style) {
        for i in 0..self.nrules {
            let r = self.rules[i];
            if !self.matches(&r, idx) {
                continue;
            }
            if r.has_color {
                s.color = r.color;
            }
            if r.has_bg {
                s.bg = r.bg;
            }
            if r.has_scale {
                s.scale = r.scale;
            }
            if r.bold > 0 {
                s.bold = true;
            } else if r.bold < 0 {
                s.bold = false;
            }
            if r.align == 1 {
                s.align = Align::Center;
            } else if r.align == 2 {
                s.align = Align::Right;
            }
            if r.has_margin {
                s.mt = r.margin;
                s.mb = r.margin;
                s.ml = r.margin;
                s.mr = r.margin;
            }
            if r.has_padding {
                s.pad = r.padding;
            }
        }
        // `h1 { font-size: 34px }` must not resurrect a bold flag the sheet
        // never mentioned; bold already came from the user-agent sheet.
    }

    /// Fully resolved style for a root-level box (no parent to inherit from).
    pub fn style_of(&self, idx: usize) -> Style {
        let mut s = Style::base();
        self.ua_style(self.nodes[idx].tag, &mut s);
        self.apply_rules(idx, &mut s);
        s
    }

    /// Style of a child box, inheriting from its parent.  A text node owns no
    /// box at all, so it simply takes the parent's style — this is what makes
    /// `<h1>Title</h1>` render as a heading instead of as body text.
    pub fn style_in(&self, idx: usize, parent: Style) -> Style {
        let nd = &self.nodes[idx];
        if nd.text.1 > 0 {
            return parent;
        }
        let mut s = parent;
        self.ua_style(nd.tag, &mut s);
        self.apply_rules(idx, &mut s);
        s
    }

    pub fn text_of(&self, idx: usize) -> &[u8] {
        let t = self.nodes[idx].text;
        if t.1 == 0 {
            return b"";
        }
        &self.scratch[t.0 as usize..(t.0 + t.1) as usize]
    }
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

#[derive(Clone, Copy)]
pub struct Run {
    off: u32,
    len: u32,
    color: u32,
    scale: i32,
}

impl Run {
    pub const EMPTY: Run = Run {
        off: 0,
        len: 0,
        color: 0,
        scale: 1,
    };
}

pub struct Layout<'a> {
    pub doc: &'a Doc,
    pub list: &'a mut DisplayList,
    pub runs: &'a mut [Run; MAX_RUNS],
    pub nruns: usize,
    pub viewport_w: i32,
    pub viewport_h: i32,
    pub content_h: i32,
    pub depth_limit: i32,
}

impl<'a> Layout<'a> {
    pub fn new(
        doc: &'a Doc,
        list: &'a mut DisplayList,
        runs: &'a mut [Run; MAX_RUNS],
        w: i32,
        h: i32,
    ) -> Layout<'a> {
        Layout {
            doc,
            list,
            runs,
            nruns: 0,
            viewport_w: w,
            viewport_h: h,
            content_h: 0,
            depth_limit: 0,
        }
    }

    pub fn run(&mut self) {
        let root = 0usize;
        if self.doc.n <= 1 {
            return;
        }
        let body = self.doc.nodes[root].children[0] as usize;
        let w = self.viewport_w;
        let bottom = self.block(body, 0, 0, w, 0);
        self.content_h = bottom;
    }

    /// Flatten the inline content of `idx` into wraps of styled text.  Text is
    /// emitted with the style it inherited, never with a fresh-from-root style.
    fn collect_runs(&mut self, idx: usize, st: Style) {
        let nd = self.doc.nodes[idx];
        if nd.text.1 > 0 {
            if self.nruns < MAX_RUNS {
                self.runs[self.nruns] = Run {
                    off: nd.text.0,
                    len: nd.text.1,
                    color: st.color,
                    scale: st.scale,
                };
                self.nruns += 1;
            }
            return;
        }
        let nk = nd.nchild as usize;
        for i in 0..nk {
            let c = nd.children[i] as usize;
            let ct = self.doc.nodes[c].tag;
            if ct == Tag::Br {
                if self.nruns < MAX_RUNS {
                    // scale 0 encodes a hard line break
                    self.runs[self.nruns] = Run { scale: 0, ..Run::EMPTY };
                    self.nruns += 1;
                }
                continue;
            }
            if ct.is_inline() || self.doc.nodes[c].text.1 > 0 {
                let cs = self.doc.style_in(c, st);
                self.collect_runs(c, cs);
            }
        }
    }

    fn inline_height(&self, st: Style) -> i32 {
        let mut sc = st.scale;
        for i in 0..self.nruns {
            if self.runs[i].scale > sc {
                sc = self.runs[i].scale;
            }
        }
        api::text_height(sc) + 2
    }

    /// Lay out the inline content of `idx` starting at (x, y) inside width `w`.
    /// Returns the bottom edge.
    fn inline(&mut self, idx: usize, x: i32, y: i32, w: i32, st: Style) -> i32 {
        self.nruns = 0;
        self.collect_runs(idx, st);
        if self.nruns == 0 {
            return y;
        }

        let line_h = self.inline_height(st);
        let space_w = api::utf8_text_width(b" ", 1);
        let mut cx = x;
        let mut cy = y + 2;
        let mut line_start = true;

        for ri in 0..self.nruns {
            let run = self.runs[ri];
            if run.scale == 0 {
                cy += line_h;
                cx = x;
                line_start = true;
                continue;
            }
            let text = &self.doc.scratch[run.off as usize..(run.off + run.len) as usize];
            let mut i = 0;
            while i < text.len() {
                // Whitespace is handled one byte at a time so CJK and Latin can
                // sit in the same run without one dictating the other's wrap.
                if text[i] == b' ' || text[i] == b'\t' || text[i] == b'\n' {
                    if !line_start {
                        cx += space_w;
                    }
                    i += 1;
                    continue;
                }

                let clen = utf8_len(text[i]);
                let end = (i + clen).min(text.len());
                let ch = &text[i..end];
                let wide = is_cjk(text[i]);
                let cw = api::utf8_text_width(ch, run.scale);

                // Latin text is grouped into a word for word-wrap; CJK wraps
                // per glyph.  For a Latin word, measure the whole run first.
                if !wide {
                    let mut we = i;
                    while we < text.len() && text[we] != b' ' && text[we] != b'\t'
                        && !is_cjk(text[we])
                    {
                        we += utf8_len(text[we]);
                    }
                    let word = &text[i..we.min(text.len())];
                    let ww = api::utf8_text_width(word, run.scale);
                    if cx + ww > x + w && !line_start {
                        cy += line_h;
                        cx = x;
                        line_start = true;
                    }
                    let off = (word.as_ptr() as usize) - (self.doc.scratch.as_ptr() as usize);
                    self.list.glyphs(off, word.len(), cx, cy, run.color, run.scale);
                    cx += ww;
                    i = we.min(text.len());
                    line_start = false;
                    continue;
                }

                // CJK glyph: wrap per character.
                if cx + cw > x + w && !line_start {
                    cy += line_h;
                    cx = x;
                    line_start = true;
                }
                let off = (ch.as_ptr() as usize) - (self.doc.scratch.as_ptr() as usize);
                self.list.glyphs(off, ch.len(), cx, cy, run.color, run.scale);
                cx += cw;
                i = end;
                line_start = false;
            }
        }
        cy + line_h
    }

    fn block(&mut self, idx: usize, x: i32, y: i32, w: i32, depth: i32) -> i32 {
        if depth > 24 || idx >= self.doc.n {
            return y;
        }
        let st = self.doc.style_of(idx);
        let nd = self.doc.nodes[idx];
        let mut cy = y + st.mt;
        let bx = x + st.ml;
        let bw = (w - st.ml - st.mr).max(24);
        let inner_x = bx + st.pad;
        let inner_w = (bw - 2 * st.pad).max(16);

        if nd.tag == Tag::Hr {
            self.list.rect(inner_x, cy + 6, inner_w, 1, 0x00344052);
            return cy + 14;
        }

        // Tables degrade gracefully: a row is a block, cells split the width.
        if nd.tag == Tag::Table {
            let mut ry = cy;
            let nk = nd.nchild as usize;
            let has_rows = nk > 0 && self.doc.nodes[nd.children[0] as usize].tag == Tag::Tr;
            if has_rows {
                for i in 0..nk {
                    let tr = nd.children[i] as usize;
                    if self.doc.nodes[tr].tag != Tag::Tr {
                        continue;
                    }
                    let cells = self.doc.nodes[tr].nchild as usize;
                    if cells == 0 {
                        continue;
                    }
                    // Columns are sized to a readable measure instead of
                    // stretching across a 1920 px surface.
                    let cw = (inner_w / cells as i32).min(320);
                    let row_top = ry;
                    let mut maxh = 0;
                    for c in 0..cells {
                        let td = self.doc.nodes[tr].children[c] as usize;
                        let hh = self.block(td, inner_x + cw * c as i32, ry, cw, depth + 1) - ry;
                        if hh > maxh {
                            maxh = hh;
                        }
                        self.list.rect(inner_x + cw * (c as i32 + 1) - 1, row_top, 1, hh, 0x002A3546);
                    }
                    self.list.rect(inner_x, row_top + maxh, inner_w, 1, 0x002A3546);
                    ry = row_top + maxh;
                }
            }
            return ry;
        }

        let nk = nd.nchild as usize;
        let mut has_block_child = false;
        for i in 0..nk {
            let c = nd.children[i] as usize;
            if !self.doc.nodes[c].tag.is_inline() && self.doc.nodes[c].text.1 == 0
                && self.doc.nodes[c].tag != Tag::Unknown {
                has_block_child = true;
            }
        }

        // Remember where this box's own background has to end up: in front of
        // every command its descendants emit, so children never get covered.
        let bg_at = self.list.nbg;

        if has_block_child {
            for i in 0..nk {
                let c = nd.children[i] as usize;
                let ct = self.doc.nodes[c].tag;
                if ct.is_inline() || self.doc.nodes[c].text.1 > 0 {
                    let cs = self.doc.style_in(c, st);
                    cy = self.inline(c, inner_x, cy, inner_w, cs);
                    continue;
                }
                cy = self.block(c, inner_x, cy, inner_w, depth + 1);
            }
        } else {
            cy = self.inline(idx, inner_x, cy, inner_w, st);
        }

        let h = (cy - y).max(st.pad * 2);
        if st.bg != 0 {
            // Padded boxes (pre/td/th/cards) get soft rounded corners via the
            // v3 primitive; flat inline backgrounds stay cheap rectangles.
            if st.pad >= 4 {
                self.list.insert_round_rect(bg_at, bx, y + st.mt, bw, h, st.bg, 5);
            } else {
                self.list.insert_rect(bg_at, bx, y + st.mt, bw, h, st.bg);
            }
        }
        // A left accent bar reads as a border without needing a full box model.
        if st.border != 0 {
            self.list.insert_rect(bg_at + if st.bg != 0 { 1 } else { 0 },
                                  bx, y + st.mt, 2, h, st.border);
        }
        if nd.tag == Tag::Li {
            self.list.rect(inner_x - 10, cy - api::text_height(st.scale) + 3, 4, 4, 0x004E7FB8);
        }
        cy + st.mb
    }
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

pub struct Painter;

impl Painter {
    pub fn paint(list: &DisplayList, doc: &Doc, scroll: i32, clip_h: i32, chrome: i32) {
        let vx = 0;
        let vy = chrome;
        let vh = clip_h;
        for i in 0..list.nbg {
            let c = list.bg[i];
            let y = c.y - scroll + vy;
            if y + c.h < vy || y > vy + vh {
                continue;
            }
            let yy = y.max(vy);
            let hh = (y + c.h).min(vy + vh) - yy;
            if c.kind == 2 {
                // Rounded card background — clipping the rounded corners at
                // the viewport edge is fine because the kernel clips to frame.
                api::round_rect(c.x + vx, yy, c.w, hh, c.off as i32, c.color);
            } else {
                api::fill(c.x + vx, yy, c.w, hh, c.color);
            }
        }
        for i in 0..list.nfg {
            let c = list.fg[i];
            let y = c.y - scroll + vy;
            if y + 20 < vy || y > vy + vh {
                continue;
            }
            if y < vy - 2 {
                continue;
            }
            let s = &doc.scratch[c.off as usize..(c.off + c.len) as usize];
            if c.scale >= 2 {
                // A subtle drop shadow gives headings real depth on the
                // framebuffer without any per-pixel work in the program.
                let shadow = api::rgb(0, 0, 0);
                api::text_shadow(s, c.x + vx, y, c.color, shadow, c.scale);
            } else {
                api::text(s, c.x + vx, y, c.color, c.scale);
            }
        }
    }
}
