//! Minimal Cargo.toml reader for `[package]` and `[package.metadata.nvp]`.
//!
//! `cargo nvp build` uses these fields to synthesise a NVP manifest from the
//! crate that rustc just built.  This is deliberately dependency-free: the
//! tool must build offline with a bare Rust installation.

use std::collections::HashMap;
use std::fs;
use std::path::Path;

#[derive(Debug, Clone, Default)]
pub struct CargoPackage {
    pub name: String,
    pub version: String,
    pub description: Option<String>,
    pub license: Option<String>,
    pub homepage: Option<String>,
    pub nvp: HashMap<String, String>,
}

impl CargoPackage {
    pub fn nvp(&self, key: &str) -> Option<&str> {
        self.nvp.get(key).map(String::as_str)
    }
}

pub fn parse(path: &Path) -> Result<CargoPackage, String> {
    let text =
        fs::read_to_string(path).map_err(|e| format!("cannot read {}: {}", path.display(), e))?;
    let mut pkg = CargoPackage::default();
    let mut section = String::new();

    for raw in text.lines() {
        let line = strip_comment(raw).trim().to_string();
        if line.is_empty() {
            continue;
        }
        if line.starts_with('[') && line.ends_with(']') {
            section = line[1..line.len() - 1].trim().to_string();
            continue;
        }
        let (key, value) = match line.split_once('=') {
            Some(pair) => pair,
            None => continue,
        };
        let key = key.trim().trim_matches('"').to_string();
        let value = value.trim();
        if section != "package" && section != "package.metadata.nvp" {
            continue;
        }
        let string = parse_toml_string(value);
        match section.as_str() {
            "package" => match key.as_str() {
                "name" => pkg.name = string.unwrap_or_default(),
                "version" => pkg.version = string.unwrap_or_default(),
                "description" => pkg.description = string,
                "license" => pkg.license = string,
                "homepage" => pkg.homepage = string,
                _ => {}
            },
            "package.metadata.nvp" => {
                if let Some(s) = string {
                    pkg.nvp.insert(key, s);
                }
            }
            _ => {}
        }
    }

    if pkg.name.is_empty() {
        return Err(format!("{} has no [package] name", path.display()));
    }
    if pkg.version.is_empty() {
        pkg.version = "0.0.0".into();
    }
    Ok(pkg)
}

fn strip_comment(line: &str) -> &str {
    let bytes = line.as_bytes();
    let mut in_string = false;
    let mut escaped = false;
    for (i, &b) in bytes.iter().enumerate() {
        if escaped {
            escaped = false;
            continue;
        }
        match b {
            b'\\' if in_string => escaped = true,
            b'"' => in_string = !in_string,
            b'#' if !in_string => return &line[..i],
            _ => {}
        }
    }
    line
}

fn parse_toml_string(s: &str) -> Option<String> {
    let bytes = s.as_bytes();
    if bytes.len() < 2 || bytes[0] != b'"' || *bytes.last()? != b'"' {
        return None;
    }
    let inner = &s[1..s.len() - 1];
    let mut out = String::new();
    let mut chars = inner.chars();
    while let Some(c) = chars.next() {
        if c != '\\' {
            out.push(c);
            continue;
        }
        match chars.next()? {
            '"' => out.push('"'),
            '\\' => out.push('\\'),
            'n' => out.push('\n'),
            'r' => out.push('\r'),
            't' => out.push('\t'),
            'b' => out.push('\u{08}'),
            'f' => out.push('\u{0c}'),
            'u' | 'U' => {
                // Handled below by re-parsing the hex run from the source.
                let rest = chars.as_str();
                let take = if c == 'u' { 4 } else { 8 };
                if rest.len() < take {
                    return None;
                }
                let code = u32::from_str_radix(&rest[..take], 16).ok()?;
                out.push(char::from_u32(code)?);
                for _ in 0..take {
                    chars.next();
                }
            }
            other => out.push(other),
        }
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_package_metadata() {
        let dir = std::env::temp_dir().join(format!("nvp-toml-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let path = dir.join("Cargo.toml");
        fs::write(
            &path,
            "[package]\nname = \"demo\" # comment\nversion = \"1.2.3\"\n\
             description = \"A \\\"demo\\\" app\"\n\n\
             [package.metadata.nvp]\nid = \"demo.app\"\nname = \"Demo App\"\n",
        )
        .unwrap();
        let pkg = parse(&path).unwrap();
        assert_eq!(pkg.name, "demo");
        assert_eq!(pkg.version, "1.2.3");
        assert_eq!(pkg.description.as_deref(), Some("A \"demo\" app"));
        assert_eq!(pkg.nvp("id"), Some("demo.app"));
        assert_eq!(pkg.nvp("name"), Some("Demo App"));
        fs::remove_dir_all(dir).unwrap();
    }
}
