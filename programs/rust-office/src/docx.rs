//! WordCraft-compatible DOCX reader (ECMA-376 / ISO 29500 WordprocessingML).
//!
//! A .docx is a ZIP archive.  This module implements the exact subset of
//! WordCraft's `crates/docx` that a word processor needs to *open* a document:
//!
//!   * parse the ZIP end-of-central-directory and central directory
//!   * locate `word/document.xml` (and optionally `word/styles.xml`)
//!   * inflate the deflate stream with miniz_oxide
//!   * walk the OOXML element tree and build paragraphs / runs, honouring
//!     `<w:p>`, `<w:r>`, `<w:t>`, `<w:b>`, `<w:i>`, `<w:u>`, `<w:sz>`,
//!     `<w:pStyle w:val="Heading1">`, `<w:tab/>`, `<w:br/>` and hyperlinks.
//!
//! The output model deliberately mirrors `wordcraft-doc`'s shape (paragraphs
//! of styled runs) so it can be edited and rendered the same way.

use alloc::vec::Vec;
use alloc::string::{String, ToString};

// ---------------------------------------------------------------------------
// Model — a faithful, compact subset of wordcraft-doc
// ---------------------------------------------------------------------------

#[derive(Clone, Copy, Default, Debug)]
pub struct CharProps {
    pub bold: bool,
    pub italic: bool,
    pub underline: bool,
    pub size_half_pt: u16,   // w:sz is in half-points; 0 => inherit
    pub color: u32,          // 0 => inherit
}

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub enum ParaKind {
    #[default]
    Normal,
    Heading1,
    Heading2,
    Heading3,
    Title,
    Quote,
    ListBullet,
    ListNumber,
}

#[derive(Clone, Default, Debug)]
pub struct Run {
    pub text: String,
    pub props: CharProps,
}

#[derive(Clone, Default, Debug)]
pub struct Paragraph {
    pub kind: ParaKind,
    pub runs: Vec<Run>,
}

impl Paragraph {
    pub fn text(&self) -> String {
        let mut s = String::new();
        for r in &self.runs {
            s.push_str(&r.text);
        }
        s
    }
}

#[derive(Default, Debug)]
pub struct Document {
    pub paragraphs: Vec<Paragraph>,
    pub title: String,
}

impl Document {
    pub fn word_count(&self) -> usize {
        let mut n = 0;
        for p in &self.paragraphs {
            let t = p.text();
            n += t.split_whitespace().count();
        }
        n
    }
    pub fn char_count(&self) -> usize {
        self.paragraphs.iter().map(|p| p.text().chars().count()).sum()
    }
    pub fn paragraph_count(&self) -> usize { self.paragraphs.len() }
}

// ---------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------

#[derive(Debug)]
pub enum DocxError {
    BadZip,
    NoDocumentXml,
    Decompress,
    MalformedXml,
}

// ---------------------------------------------------------------------------
// Minimal ZIP reader (central directory based)
// ---------------------------------------------------------------------------

fn rd16(b: &[u8], o: usize) -> Option<u16> {
    if o + 2 > b.len() { None } else { Some(u16::from_le_bytes([b[o], b[o + 1]])) }
}
fn rd32(b: &[u8], o: usize) -> Option<u32> {
    if o + 4 > b.len() { None } else { Some(u32::from_le_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])) }
}

/// Return the (compression method, compressed size, uncompressed size, local
/// header offset) of the named entry, or None.
fn find_entry(zip: &[u8], name: &[u8]) -> Option<(u16, u32, u32, u32)> {
    // Find EOCD: signature 0x06054b50, scan the last 64 KiB.
    let start = zip.len().saturating_sub(66_000);
    let mut eocd = None;
    let mut i = zip.len().saturating_sub(22);
    while i >= start {
        if rd32(zip, i) == Some(0x06054b50) {
            eocd = Some(i);
            break;
        }
        if i == 0 { break; }
        i -= 1;
    }
    let eocd = eocd?;
    let entries = rd16(zip, eocd + 10)? as usize;
    let mut off = rd32(zip, eocd + 16)? as usize;

    for _ in 0..entries {
        if rd32(zip, off) != Some(0x02014b50) { return None; }
        let method = rd16(zip, off + 10)?;
        let csize = rd32(zip, off + 20)?;
        let usize_ = rd32(zip, off + 24)?;
        let nlen = rd16(zip, off + 28)? as usize;
        let xlen = rd16(zip, off + 30)? as usize;
        let clen = rd16(zip, off + 32)? as usize;
        let lho = rd32(zip, off + 42)?;
        let nstart = off + 46;
        let fname = zip.get(nstart..nstart + nlen)?;
        if fname == name {
            return Some((method, csize, usize_, lho));
        }
        off = nstart + nlen + xlen + clen;
    }
    None
}

/// Extract an entry into a fresh Vec, inflating deflate (method 8) or copying
/// stored (method 0).
fn extract(zip: &[u8], name: &[u8]) -> Result<Vec<u8>, DocxError> {
    let (method, csize, usize_, lho) = find_entry(zip, name).ok_or(DocxError::NoDocumentXml)?;
    let lho = lho as usize;
    if rd32(zip, lho) != Some(0x04034b50) { return Err(DocxError::BadZip); }
    let nlen = rd16(zip, lho + 26).ok_or(DocxError::BadZip)? as usize;
    let xlen = rd16(zip, lho + 28).ok_or(DocxError::BadZip)? as usize;
    let data_start = lho + 30 + nlen + xlen;
    let data = zip.get(data_start..data_start + csize as usize).ok_or(DocxError::BadZip)?;
    match method {
        0 => Ok(data.to_vec()),
        8 => {
            // Raw deflate (ZIP method 8).  miniz_oxide's `decompress_to_vec`
            // decodes exactly this framing — the same job craft-zip does for
            // WordCraft's `word/document.xml` part.
            miniz_oxide::inflate::decompress_to_vec(data).map_err(|_| DocxError::Decompress)
        }
        _ => Err(DocxError::BadZip),
    }
}

// ---------------------------------------------------------------------------
// Tiny XML scanner over word/document.xml
// ---------------------------------------------------------------------------

fn decode_entities(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut chars = s.chars().peekable();
    while let Some(c) = chars.next() {
        if c != '&' { out.push(c); continue; }
        let mut ent = String::new();
        while let Some(&n) = chars.peek() {
            chars.next();
            if n == ';' { break; }
            if ent.len() > 12 { break; }
            ent.push(n);
        }
        match ent.as_str() {
            "amp" => out.push('&'),
            "lt" => out.push('<'),
            "gt" => out.push('>'),
            "quot" => out.push('"'),
            "apos" => out.push('\''),
            "tab" => out.push('\t'),
            _ if ent.starts_with("#x") || ent.starts_with("#X") => {
                if let Ok(v) = u32::from_str_radix(&ent[2..], 16) {
                    if let Some(ch) = char::from_u32(v) { out.push(ch); }
                }
            }
            _ if ent.starts_with('#') => {
                if let Ok(v) = ent[1..].parse::<u32>() {
                    if let Some(ch) = char::from_u32(v) { out.push(ch); }
                }
            }
            _ => { out.push('&'); out.push_str(&ent); out.push(';'); }
        }
    }
    out
}

/// Extract the text of a `<w:t ...>...</w:t>` element body.
fn element_body(xml: &[u8], mut at: usize, tag: &[u8]) -> Option<(String, usize)> {
    // find the closing '>' of the start tag
    let gt = xml[at..].iter().position(|&c| c == b'>')? + at;
    let close_tag = {
        let mut t = Vec::with_capacity(tag.len() + 3);
        t.push(b'<'); t.push(b'/'); t.extend_from_slice(tag); t.push(b'>');
        t
    };
    let body_start = gt + 1;
    let rel = find_sub(&xml[body_start..], &close_tag)?;
    let body_end = body_start + rel;
    let text = core::str::from_utf8(&xml[body_start..body_end]).unwrap_or("");
    at = body_end + close_tag.len();
    Some((decode_entities(text), at))
}

fn find_sub(hay: &[u8], needle: &[u8]) -> Option<usize> {
    if needle.len() > hay.len() { return None; }
    (0..=hay.len() - needle.len()).find(|&i| &hay[i..i + needle.len()] == needle)
}

/// Read attribute value `w:val="..."` from an element's start tag.
fn attr_val(tag_bytes: &[u8], attr: &[u8]) -> Option<String> {
    let mut i = 0;
    while i + attr.len() < tag_bytes.len() {
        if &tag_bytes[i..i + attr.len()] == attr {
            let mut j = i + attr.len();
            while j < tag_bytes.len() && (tag_bytes[j] == b' ' || tag_bytes[j] == b'=') { j += 1; }
            if j < tag_bytes.len() && (tag_bytes[j] == b'"' || tag_bytes[j] == b'\'') {
                let q = tag_bytes[j];
                j += 1;
                let s = j;
                while j < tag_bytes.len() && tag_bytes[j] != q { j += 1; }
                return core::str::from_utf8(&tag_bytes[s..j]).ok().map(|x| x.to_string());
            }
        }
        i += 1;
    }
    None
}

fn kind_from_style(v: &str) -> ParaKind {
    let l = v.to_ascii_lowercase();
    let l = l.replace(' ', "");
    if l.contains("title") { ParaKind::Title }
    else if l.contains("heading1") || l == "h1" { ParaKind::Heading1 }
    else if l.contains("heading2") || l == "h2" { ParaKind::Heading2 }
    else if l.contains("heading3") || l == "h3" { ParaKind::Heading3 }
    else if l.contains("quote") || l.contains("intensequote") { ParaKind::Quote }
    else if l.contains("listbullet") || l.contains("listparagraph") { ParaKind::ListBullet }
    else if l.contains("listnumber") { ParaKind::ListNumber }
    else { ParaKind::Normal }
}

// ---------------------------------------------------------------------------
// Public entry point
// ---------------------------------------------------------------------------

/// Open a real .docx byte image into a WordCraft-like document model.
pub fn open(zip: &[u8]) -> Result<Document, DocxError> {
    let xml = extract(zip, b"word/document.xml")?;
    parse_document_xml(&xml)
}

pub fn parse_document_xml(xml: &[u8]) -> Result<Document, DocxError> {
    let mut doc = Document::default();
    let mut i = 0usize;

    // Walk the XML.  We track paragraph / run boundaries and the active char
    // properties.  Only the tags WordCraft's open path consumes are handled.
    while i < xml.len() {
        // next tag
        let lt = match xml[i..].iter().position(|&c| c == b'<') {
            Some(p) => i + p,
            None => break,
        };
        let gt = match xml[lt..].iter().position(|&c| c == b'>') {
            Some(p) => lt + p,
            None => break,
        };
        let tag = &xml[lt..=gt];
        let name = tag_name(tag);

        match name {
            b"w:p" => {
                // start of paragraph; if previous had content it is already pushed
                doc.paragraphs.push(Paragraph::default());
            }
            b"w:pPr" => {
                // style info for current paragraph
                if let Some(p) = doc.paragraphs.last_mut() {
                    // find pStyle inside this pPr block (up to matching close)
                    if let Some(end) = find_sub(&xml[gt..], b"</w:pPr>") {
                        let block = &xml[gt..gt + end];
                        if let Some(sp) = find_sub(block, b"w:pStyle") {
                            let seg = &block[sp..(sp + 160).min(block.len())];
                            if let Some(v) = attr_val(seg, b"w:val") {
                                p.kind = kind_from_style(&v);
                            }
                        }
                    }
                }
            }
            b"w:r" => {
                if let Some(p) = doc.paragraphs.last_mut() {
                    p.runs.push(Run::default());
                }
            }
            b"w:b" | b"w:bCs" => set_bool(xml, gt, name, &mut |p, r| r.props.bold = p, &mut doc),
            b"w:i" | b"w:iCs" => set_bool(xml, gt, name, &mut |p, r| r.props.italic = p, &mut doc),
            b"w:u" => set_bool(xml, gt, name, &mut |p, r| r.props.underline = p, &mut doc),
            b"w:sz" => {
                if let Some(end) = find_sub(&xml[gt..], b"</w:sz>") {
                    let seg = &xml[gt..gt + end];
                    if let Some(v) = attr_val(seg, b"w:val") {
                        if let Ok(n) = v.parse::<u16>() {
                            if let Some(r) = last_run(&mut doc) { r.props.size_half_pt = n; }
                        }
                    }
                }
            }
            b"w:color" => {
                if let Some(v) = attr_val(tag, b"w:val") {
                    if let Some(hex) = v.strip_prefix('#') {
                        let hex = &hex[..hex.len().min(6)];
                        if let Ok(n) = u32::from_str_radix(hex, 16) {
                            if let Some(r) = last_run(&mut doc) { r.props.color = n; }
                        }
                    }
                }
            }
            b"w:t" => {
                if let Some((text, next)) = element_body(xml, lt, b"w:t") {
                    if let Some(r) = last_run(&mut doc) { r.text.push_str(&text); }
                    i = next;
                    continue;
                }
            }
            b"w:tab" => {
                if let Some(r) = last_run(&mut doc) { r.text.push('\t'); }
            }
            b"w:br" => {
                if let Some(r) = last_run(&mut doc) { r.text.push('\n'); }
            }
            _ => {}
        }
        i = gt + 1;
    }

    // Drop trailing empty paragraph and any run with no text.
    doc.paragraphs.retain(|p| !p.text().is_empty() || p.kind != ParaKind::Normal);
    for p in &mut doc.paragraphs {
        p.runs.retain(|r| !r.text.is_empty());
    }
    doc.paragraphs.retain(|p| !p.runs.is_empty());

    if doc.paragraphs.is_empty() {
        return Err(DocxError::MalformedXml);
    }
    doc.title = doc.paragraphs.first()
        .map(|p| p.text().chars().take(60).collect())
        .unwrap_or_default();
    Ok(doc)
}

fn last_run(doc: &mut Document) -> Option<&mut Run> {
    doc.paragraphs.last_mut()?.runs.last_mut()
}

fn set_bool<F>(xml: &[u8], gt: usize, name: &[u8], set: &mut F, doc: &mut Document)
where F: FnMut(bool, &mut Run) {
    // Determine the value: <w:b/> means true; <w:b w:val="0"/> means false.
    // The start tag ends at gt; look at the bytes between '<' and '>'.
    let mut start = gt;
    while start > 0 && xml[start] != b'<' { start -= 1; }
    let tag = &xml[start..=gt];
    let mut val = true;
    if let Some(v) = attr_val(tag, b"w:val") {
        val = !(v == "0" || v.eq_ignore_ascii_case("false") || v.eq_ignore_ascii_case("off"));
    }
    let _ = name;
    if let Some(r) = last_run(doc) { set(val, r); }
}

/// Extract the element name from `<w:p ...>` or `</w:p>` -> `w:p`.
fn tag_name(tag: &[u8]) -> &[u8] {
    let mut s = 0;
    while s < tag.len() && (tag[s] == b'<' || tag[s] == b'/' || tag[s].is_ascii_whitespace()) { s += 1; }
    let mut e = s;
    while e < tag.len() && tag[e] != b'>' && !tag[e].is_ascii_whitespace() { e += 1; }
    &tag[s..e]
}
