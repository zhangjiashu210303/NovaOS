//! NVP v1 (NovaOS Virtual Program) package reader and writer, pure Rust.
//!
//! Layout, byte for byte identical to `tools/nvp.py`:
//!
//! ```text
//! header (64 B) | manifest (JSON) | resource table | resource blobs | PE32+ payload
//! ```
//!
//! The kernel loader in `kernel/nvp.cpp` consumes exactly this format.

pub mod cargo_toml;
pub mod json;

use std::collections::HashSet;
use std::fmt;
use std::fs;
use std::io;
use std::path::Path;
use std::sync::OnceLock;

pub const MAGIC: [u8; 4] = *b"NVP1";
pub const HEADER_SIZE: usize = 64;
pub const RES_ENTRY_SIZE: usize = 44;
pub const FORMAT_VERSION: u16 = 1;
pub const FLAG_PE_PAYLOAD: u32 = 1;
pub const ENTRY_KIND_PE64: u16 = 1;

#[derive(Debug, Clone)]
pub struct Resource<'a> {
    pub name: String,
    pub data: &'a [u8],
}

impl<'a> Resource<'a> {
    pub fn new(name: impl Into<String>, data: &'a [u8]) -> Self {
        Self {
            name: name.into(),
            data,
        }
    }
}

#[derive(Debug, Clone)]
pub struct PackOptions<'a> {
    /// Manifest JSON.  Must contain string fields `id`, `name` and `version`.
    pub manifest: &'a [u8],
    /// PE32+ image (must start with `MZ`).
    pub payload: &'a [u8],
    pub resources: &'a [Resource<'a>],
    /// Unix timestamp; 0 means reproducible build.
    pub build_time: u32,
}

#[derive(Debug, Clone, Copy)]
pub struct Header {
    pub version: u16,
    pub header_size: u16,
    pub flags: u32,
    pub payload_off: u32,
    pub payload_len: u32,
    pub manifest_off: u32,
    pub manifest_len: u32,
    pub resource_table_off: u32,
    pub resource_count: u16,
    pub entry_kind: u16,
    pub payload_crc: u32,
    pub manifest_crc: u32,
    pub total_len: u32,
    pub build_time: u32,
}

#[derive(Debug, Clone)]
pub struct ResourceView<'a> {
    pub name: String,
    pub data: &'a [u8],
    pub crc: u32,
    /// Relative to the start of the resource table, as in `nvp.py`.
    pub offset: u32,
}

#[derive(Debug)]
pub enum NvpError {
    InvalidManifest(String),
    InvalidPayload,
    InvalidResource(String),
    BadHeader(String),
    Overflow,
    Io(io::Error),
}

impl fmt::Display for NvpError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::InvalidManifest(s) => write!(f, "nvp: invalid manifest: {}", s),
            Self::InvalidPayload => write!(f, "nvp: payload is not a PE image"),
            Self::InvalidResource(s) => write!(f, "nvp: {}", s),
            Self::BadHeader(s) => write!(f, "nvp: bad header: {}", s),
            Self::Overflow => write!(f, "nvp: package is too large for the 32-bit format"),
            Self::Io(e) => write!(f, "nvp: I/O error: {}", e),
        }
    }
}

impl std::error::Error for NvpError {}

impl From<io::Error> for NvpError {
    fn from(e: io::Error) -> Self {
        Self::Io(e)
    }
}

fn align16(n: usize) -> usize {
    (n + 15) & !15
}

fn u32_at(n: usize) -> Result<u32, NvpError> {
    u32::try_from(n).map_err(|_| NvpError::Overflow)
}

fn crc_table() -> &'static [u32; 256] {
    static TABLE: OnceLock<[u32; 256]> = OnceLock::new();
    TABLE.get_or_init(|| {
        let mut t = [0u32; 256];
        for (i, slot) in t.iter_mut().enumerate() {
            let mut c = i as u32;
            for _ in 0..8 {
                c = if c & 1 != 0 {
                    0xEDB8_8320 ^ (c >> 1)
                } else {
                    c >> 1
                };
            }
            *slot = c;
        }
        t
    })
}

/// CRC-32 IEEE 802.3 — the same checksum used by `zlib.crc32` and `kernel/nvp.cpp`.
pub fn crc32(data: &[u8]) -> u32 {
    let table = crc_table();
    let mut c = 0xFFFF_FFFFu32;
    for &b in data {
        c = table[((c ^ b as u32) & 0xFF) as usize] ^ (c >> 8);
    }
    c ^ 0xFFFF_FFFF
}

fn le16(b: &[u8]) -> u16 {
    u16::from_le_bytes([b[0], b[1]])
}

fn le32(b: &[u8]) -> u32 {
    u32::from_le_bytes([b[0], b[1], b[2], b[3]])
}

fn put_u16(out: &mut Vec<u8>, n: u16) {
    out.extend_from_slice(&n.to_le_bytes());
}

fn put_u32(out: &mut Vec<u8>, n: u32) {
    out.extend_from_slice(&n.to_le_bytes());
}

/// Build a complete `.NVP` package in memory.
pub fn pack(opts: &PackOptions<'_>) -> Result<Vec<u8>, NvpError> {
    if opts.payload.len() < 2 || &opts.payload[..2] != b"MZ" {
        return Err(NvpError::InvalidPayload);
    }
    let manifest = json::compact_manifest(opts.manifest).map_err(NvpError::InvalidManifest)?;

    let mut names = HashSet::new();
    for res in opts.resources {
        if res.name.is_empty() || res.name.len() > 31 {
            return Err(NvpError::InvalidResource(format!(
                "resource name {:?} must be 1..31 bytes",
                res.name
            )));
        }
        if !names.insert(res.name.as_str()) {
            return Err(NvpError::InvalidResource(format!(
                "duplicate resource {:?}",
                res.name
            )));
        }
    }

    let man_off = HEADER_SIZE;
    let res_off = align16(man_off + manifest.len());
    let table_len = RES_ENTRY_SIZE * opts.resources.len();
    let data_off = res_off + table_len;

    let mut entries = Vec::with_capacity(table_len);
    let mut blobs = Vec::new();
    for res in opts.resources {
        let off = u32_at(data_off - res_off + blobs.len())?;
        let mut name = [0u8; 32];
        name[..res.name.len()].copy_from_slice(res.name.as_bytes());
        entries.extend_from_slice(&name);
        put_u32(&mut entries, off);
        put_u32(&mut entries, u32_at(res.data.len())?);
        put_u32(&mut entries, crc32(res.data));
        blobs.extend_from_slice(res.data);
        blobs.resize(align16(blobs.len()), 0);
    }

    let pay_off = if opts.resources.is_empty() {
        align16(man_off + manifest.len())
    } else {
        align16(data_off + blobs.len())
    };
    let total = pay_off + opts.payload.len();

    let mut out = Vec::with_capacity(total);
    out.extend_from_slice(&MAGIC);
    put_u16(&mut out, FORMAT_VERSION);
    put_u16(&mut out, HEADER_SIZE as u16);
    put_u32(&mut out, FLAG_PE_PAYLOAD);
    put_u32(&mut out, u32_at(pay_off)?);
    put_u32(&mut out, u32_at(opts.payload.len())?);
    put_u32(&mut out, u32_at(man_off)?);
    put_u32(&mut out, u32_at(manifest.len())?);
    put_u32(
        &mut out,
        if opts.resources.is_empty() {
            0
        } else {
            u32_at(res_off)?
        },
    );
    put_u16(&mut out, opts.resources.len() as u16);
    put_u16(&mut out, ENTRY_KIND_PE64);
    put_u32(&mut out, crc32(opts.payload));
    put_u32(&mut out, crc32(&manifest));
    put_u32(&mut out, u32_at(total)?);
    put_u32(&mut out, opts.build_time);
    out.resize(HEADER_SIZE, 0);
    debug_assert_eq!(out.len(), HEADER_SIZE);

    out.extend_from_slice(&manifest);
    out.resize(res_off, 0);
    out.extend_from_slice(&entries);
    out.extend_from_slice(&blobs);
    out.resize(pay_off, 0);
    out.extend_from_slice(&opts.payload);
    debug_assert_eq!(out.len(), total);
    Ok(out)
}

pub fn read_header(data: &[u8]) -> Result<Header, NvpError> {
    if data.len() < HEADER_SIZE {
        return Err(NvpError::BadHeader("file is smaller than 64 bytes".into()));
    }
    if data[..4] != MAGIC {
        return Err(NvpError::BadHeader("bad magic, expected NVP1".into()));
    }
    Ok(Header {
        version: le16(&data[4..]),
        header_size: le16(&data[6..]),
        flags: le32(&data[8..]),
        payload_off: le32(&data[12..]),
        payload_len: le32(&data[16..]),
        manifest_off: le32(&data[20..]),
        manifest_len: le32(&data[24..]),
        resource_table_off: le32(&data[28..]),
        resource_count: le16(&data[32..]),
        entry_kind: le16(&data[34..]),
        payload_crc: le32(&data[36..]),
        manifest_crc: le32(&data[40..]),
        total_len: le32(&data[44..]),
        build_time: le32(&data[48..]),
    })
}

fn checked_slice<'a>(data: &'a [u8], off: u32, len: u32) -> Option<&'a [u8]> {
    let off = off as usize;
    let len = len as usize;
    data.get(off..off.checked_add(len)?)
}

pub fn manifest_bytes<'a>(data: &'a [u8], hdr: &Header) -> Result<&'a [u8], NvpError> {
    checked_slice(data, hdr.manifest_off, hdr.manifest_len)
        .ok_or_else(|| NvpError::BadHeader("manifest is out of bounds".into()))
}

pub fn payload_bytes<'a>(data: &'a [u8], hdr: &Header) -> Result<&'a [u8], NvpError> {
    checked_slice(data, hdr.payload_off, hdr.payload_len)
        .ok_or_else(|| NvpError::BadHeader("payload is out of bounds".into()))
}

pub fn resources<'a>(data: &'a [u8], hdr: &Header) -> Result<Vec<ResourceView<'a>>, NvpError> {
    let mut out = Vec::new();
    if hdr.resource_table_off == 0 || hdr.resource_count == 0 {
        return Ok(out);
    }
    let base = hdr.resource_table_off as usize;
    let table_len = RES_ENTRY_SIZE * hdr.resource_count as usize;
    let table_end = base.checked_add(table_len).ok_or(NvpError::Overflow)?;
    let _entries = data
        .get(base..table_end)
        .ok_or_else(|| NvpError::BadHeader("resource table is out of bounds".into()))?;
    // Resource offsets are relative to the table base, but blobs follow the
    // entry table, so the whole tail of the file is the addressable region.
    let table = data
        .get(base..)
        .ok_or_else(|| NvpError::BadHeader("resource table is out of bounds".into()))?;
    for i in 0..hdr.resource_count as usize {
        let e = &table[i * RES_ENTRY_SIZE..(i + 1) * RES_ENTRY_SIZE];
        let name = e[..32].split(|&b| b == 0).next().unwrap_or(&[]);
        let name = String::from_utf8_lossy(name).into_owned();
        let off = le32(&e[32..]);
        let len = le32(&e[36..]);
        let crc = le32(&e[40..]);
        let blob = checked_slice(table, off, len)
            .ok_or_else(|| NvpError::BadHeader(format!("resource {:?} is out of bounds", name)))?;
        out.push(ResourceView {
            name,
            data: blob,
            crc,
            offset: off,
        });
    }
    Ok(out)
}

#[derive(Debug)]
pub struct VerifyReport {
    pub ok: bool,
    pub problems: Vec<String>,
    pub name: String,
    pub version: String,
}

pub fn verify(data: &[u8]) -> Result<VerifyReport, NvpError> {
    let hdr = read_header(data)?;
    let mut problems = Vec::new();
    if hdr.version != FORMAT_VERSION {
        problems.push(format!("unsupported format version {}", hdr.version));
    }
    if hdr.total_len as usize != data.len() {
        problems.push(format!(
            "total length: header {}, file {}",
            hdr.total_len,
            data.len()
        ));
    }
    let pay = match payload_bytes(data, &hdr) {
        Ok(p) => p,
        Err(e) => {
            problems.push(e.to_string());
            &[][..]
        }
    };
    if crc32(pay) != hdr.payload_crc {
        problems.push("payload checksum mismatch".into());
    }
    if pay.len() < 2 || &pay[..2] != b"MZ" {
        problems.push("payload has no MZ header".into());
    }
    let man = match manifest_bytes(data, &hdr) {
        Ok(m) => m,
        Err(e) => {
            problems.push(e.to_string());
            &[][..]
        }
    };
    if crc32(man) != hdr.manifest_crc {
        problems.push("manifest checksum mismatch".into());
    }
    let mut name = String::from("?");
    let mut version = String::from("?");
    match json::parse(man) {
        Ok(json::Value::Object(fields)) => {
            for (key, target) in [("name", &mut name), ("version", &mut version)] {
                if let Some((_, json::Value::String(s))) = fields.iter().find(|(k, _)| k == key) {
                    *target = s.clone();
                }
            }
        }
        Ok(_) => problems.push("manifest is not a JSON object".into()),
        Err(e) => problems.push(format!("manifest JSON: {}", e)),
    }
    match resources(data, &hdr) {
        Ok(list) => {
            for r in list {
                if crc32(r.data) != r.crc {
                    problems.push(format!("resource {:?} checksum mismatch", r.name));
                }
            }
        }
        Err(e) => problems.push(e.to_string()),
    }
    Ok(VerifyReport {
        ok: problems.is_empty(),
        problems,
        name,
        version,
    })
}

/// Extract manifest, payload and resources into `dir`.  Resource names are
/// sanitised so a package cannot write outside the target directory.
pub fn unpack(data: &[u8], dir: &Path) -> Result<Vec<String>, NvpError> {
    let hdr = read_header(data)?;
    fs::create_dir_all(dir)?;
    let man = manifest_bytes(data, &hdr)?;
    let pay = payload_bytes(data, &hdr)?;
    fs::write(dir.join("manifest.json"), man)?;
    fs::write(dir.join("payload.exe"), pay)?;
    let mut written = vec!["manifest.json".to_string(), "payload.exe".to_string()];
    for r in resources(data, &hdr)? {
        let safe = r
            .name
            .chars()
            .map(|c| {
                if c == '/' || c == '\\' || c == ':' {
                    '_'
                } else {
                    c
                }
            })
            .collect::<String>();
        if safe.is_empty() || safe == "." || safe == ".." {
            return Err(NvpError::InvalidResource(format!(
                "unsafe resource name {:?}",
                r.name
            )));
        }
        fs::write(dir.join(safe.clone()), r.data)?;
        written.push(safe);
    }
    Ok(written)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn manifest() -> Vec<u8> {
        br#"{"id":"demo","name":"Demo","version":"0.1"}"#.to_vec()
    }

    #[test]
    fn pack_layout_and_crc_match() {
        let payload = b"MZ\x90\x00payload-bytes";
        let res = Resource::new("doc.md", b"hello");
        let bytes = pack(&PackOptions {
            manifest: &manifest(),
            payload,
            resources: &[res],
            build_time: 0,
        })
        .unwrap();
        let h = read_header(&bytes).unwrap();
        assert_eq!(h.payload_off as usize + h.payload_len as usize, bytes.len());
        assert_eq!(&bytes[..4], b"NVP1");
        assert_eq!(h.payload_crc, crc32(payload));
        assert_eq!(h.resource_count, 1);
        assert_eq!(payload_bytes(&bytes, &h).unwrap(), payload);
        let list = resources(&bytes, &h).unwrap();
        assert_eq!(list[0].name, "doc.md");
        assert_eq!(list[0].data, b"hello");
        assert!(verify(&bytes).unwrap().ok);
    }

    #[test]
    fn rejects_non_pe_payload() {
        assert!(matches!(
            pack(&PackOptions {
                manifest: &manifest(),
                payload: b"not a PE",
                resources: &[],
                build_time: 0,
            }),
            Err(NvpError::InvalidPayload)
        ));
    }
}
