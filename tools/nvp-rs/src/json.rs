//! Tiny dependency-free JSON reader/compact-writer.
//!
//! NVP manifests are small objects.  We only need two things: validate the
//! object and reproduce the compact, UTF-8 output of Python's `json.dumps(
//! ..., ensure_ascii=False, separators=(",", ":"))` so the Rust packer writes
//! exactly the same bytes as `tools/nvp.py`.

#[derive(Debug, Clone, PartialEq)]
pub enum Value {
    Null,
    Bool(bool),
    Number(String),
    String(String),
    Array(Vec<Value>),
    Object(Vec<(String, Value)>),
}

pub fn parse(input: &[u8]) -> Result<Value, String> {
    let mut p = Parser { b: input, i: 0 };
    p.ws();
    let value = p.value(0)?;
    p.ws();
    if p.i != p.b.len() {
        return Err(format!("trailing JSON data at byte {}", p.i));
    }
    Ok(value)
}

struct Parser<'a> {
    b: &'a [u8],
    i: usize,
}

impl<'a> Parser<'a> {
    fn peek(&self) -> Option<u8> {
        self.b.get(self.i).copied()
    }

    fn bump(&mut self) -> Option<u8> {
        let c = self.peek()?;
        self.i += 1;
        Some(c)
    }

    fn ws(&mut self) {
        while matches!(
            self.peek(),
            Some(b' ') | Some(b'\t') | Some(b'\n') | Some(b'\r')
        ) {
            self.i += 1;
        }
    }

    fn expect(&mut self, want: u8) -> Result<(), String> {
        if self.bump() == Some(want) {
            Ok(())
        } else {
            Err(format!("expected '{}' at byte {}", want as char, self.i))
        }
    }

    fn value(&mut self, depth: usize) -> Result<Value, String> {
        if depth > 128 {
            return Err("JSON nesting is too deep".into());
        }
        self.ws();
        match self.peek() {
            Some(b'{') => self.object(depth),
            Some(b'[') => self.array(depth),
            Some(b'"') => Ok(Value::String(self.string()?)),
            Some(b't') => {
                self.literal(b"true")?;
                Ok(Value::Bool(true))
            }
            Some(b'f') => {
                self.literal(b"false")?;
                Ok(Value::Bool(false))
            }
            Some(b'n') => {
                self.literal(b"null")?;
                Ok(Value::Null)
            }
            Some(b'-' | b'0'..=b'9') => self.number(),
            other => Err(format!(
                "unexpected JSON byte {:?} at byte {}",
                other, self.i
            )),
        }
    }

    fn literal(&mut self, word: &[u8]) -> Result<(), String> {
        if self.b.get(self.i..self.i + word.len()) == Some(word) {
            self.i += word.len();
            Ok(())
        } else {
            Err(format!("invalid JSON literal at byte {}", self.i))
        }
    }

    fn number(&mut self) -> Result<Value, String> {
        let start = self.i;
        while matches!(
            self.peek(),
            Some(b'-' | b'+' | b'.' | b'e' | b'E' | b'0'..=b'9')
        ) {
            self.i += 1;
        }
        let raw = std::str::from_utf8(&self.b[start..self.i])
            .map_err(|_| "invalid UTF-8 in JSON number".to_string())?;
        if raw.parse::<f64>().is_err() {
            return Err(format!("invalid JSON number '{}'", raw));
        }
        Ok(Value::Number(raw.to_string()))
    }

    fn object(&mut self, depth: usize) -> Result<Value, String> {
        self.expect(b'{')?;
        self.ws();
        let mut out = Vec::new();
        if self.peek() == Some(b'}') {
            self.i += 1;
            return Ok(Value::Object(out));
        }
        loop {
            self.ws();
            if self.peek() != Some(b'"') {
                return Err(format!("expected object key at byte {}", self.i));
            }
            let key = self.string()?;
            self.ws();
            self.expect(b':')?;
            let value = self.value(depth + 1)?;
            out.push((key, value));
            self.ws();
            match self.bump() {
                Some(b',') => continue,
                Some(b'}') => break,
                _ => return Err(format!("expected ',' or '}}' at byte {}", self.i)),
            }
        }
        Ok(Value::Object(out))
    }

    fn array(&mut self, depth: usize) -> Result<Value, String> {
        self.expect(b'[')?;
        self.ws();
        let mut out = Vec::new();
        if self.peek() == Some(b']') {
            self.i += 1;
            return Ok(Value::Array(out));
        }
        loop {
            out.push(self.value(depth + 1)?);
            self.ws();
            match self.bump() {
                Some(b',') => continue,
                Some(b']') => break,
                _ => return Err(format!("expected ',' or ']' at byte {}", self.i)),
            }
        }
        Ok(Value::Array(out))
    }

    fn hex4(&mut self) -> Result<u32, String> {
        let mut n = 0u32;
        for _ in 0..4 {
            let c = self.bump().ok_or("truncated \\u escape")?;
            let d = match c {
                b'0'..=b'9' => (c - b'0') as u32,
                b'a'..=b'f' => (c - b'a' + 10) as u32,
                b'A'..=b'F' => (c - b'A' + 10) as u32,
                _ => {
                    return Err(format!(
                        "invalid hex digit in \\u escape at byte {}",
                        self.i
                    ))
                }
            };
            n = n * 16 + d;
        }
        Ok(n)
    }

    fn string(&mut self) -> Result<String, String> {
        self.expect(b'"')?;
        let mut out = Vec::new();
        loop {
            let c = self.bump().ok_or("unterminated JSON string")?;
            match c {
                b'"' => break,
                b'\\' => {
                    let e = self.bump().ok_or("truncated JSON escape")?;
                    match e {
                        b'"' => out.push(b'"'),
                        b'\\' => out.push(b'\\'),
                        b'/' => out.push(b'/'),
                        b'b' => out.push(0x08),
                        b'f' => out.push(0x0c),
                        b'n' => out.push(b'\n'),
                        b'r' => out.push(b'\r'),
                        b't' => out.push(b'\t'),
                        b'u' => {
                            let mut cp = self.hex4()?;
                            if (0xD800..=0xDBFF).contains(&cp) {
                                if self.bump() != Some(b'\\') || self.bump() != Some(b'u') {
                                    return Err("missing low surrogate".into());
                                }
                                let lo = self.hex4()?;
                                if !(0xDC00..=0xDFFF).contains(&lo) {
                                    return Err("invalid low surrogate".into());
                                }
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else if (0xDC00..=0xDFFF).contains(&cp) {
                                return Err("unpaired low surrogate".into());
                            }
                            let ch = char::from_u32(cp).ok_or("invalid Unicode code point")?;
                            let mut buf = [0u8; 4];
                            out.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
                        }
                        _ => return Err(format!("invalid JSON escape '\\{}'", e as char)),
                    }
                }
                0..=0x1f => return Err("control byte inside JSON string".into()),
                _ => out.push(c),
            }
        }
        String::from_utf8(out).map_err(|_| "invalid UTF-8 in JSON string".into())
    }
}

pub fn to_compact(value: &Value, out: &mut String) {
    match value {
        Value::Null => out.push_str("null"),
        Value::Bool(true) => out.push_str("true"),
        Value::Bool(false) => out.push_str("false"),
        Value::Number(n) => out.push_str(n),
        Value::String(s) => write_string(s, out),
        Value::Array(items) => {
            out.push('[');
            for (i, item) in items.iter().enumerate() {
                if i != 0 {
                    out.push(',');
                }
                to_compact(item, out);
            }
            out.push(']');
        }
        Value::Object(fields) => {
            out.push('{');
            for (i, (key, value)) in fields.iter().enumerate() {
                if i != 0 {
                    out.push(',');
                }
                write_string(key, out);
                out.push(':');
                to_compact(value, out);
            }
            out.push('}');
        }
    }
}

/// Pretty-print with two-space indentation, matching `json.dumps(indent=2)`.
pub fn to_pretty(value: &Value, out: &mut String, indent: usize) {
    fn inner(value: &Value, out: &mut String, indent: usize, level: usize) {
        match value {
            Value::Array(items) if items.is_empty() => out.push_str("[]"),
            Value::Array(items) => {
                out.push_str("[\n");
                for (i, item) in items.iter().enumerate() {
                    out.push_str(&" ".repeat(indent * (level + 1)));
                    inner(item, out, indent, level + 1);
                    if i + 1 != items.len() {
                        out.push(',');
                    }
                    out.push('\n');
                }
                out.push_str(&" ".repeat(indent * level));
                out.push(']');
            }
            Value::Object(fields) if fields.is_empty() => out.push_str("{}"),
            Value::Object(fields) => {
                out.push_str("{\n");
                for (i, (key, value)) in fields.iter().enumerate() {
                    out.push_str(&" ".repeat(indent * (level + 1)));
                    write_string(key, out);
                    out.push_str(": ");
                    inner(value, out, indent, level + 1);
                    if i + 1 != fields.len() {
                        out.push(',');
                    }
                    out.push('\n');
                }
                out.push_str(&" ".repeat(indent * level));
                out.push('}');
            }
            simple => to_compact(simple, out),
        }
    }
    inner(value, out, indent, 0);
}

fn write_string(s: &str, out: &mut String) {
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\u{08}' => out.push_str("\\b"),
            '\u{0c}' => out.push_str("\\f"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if c < '\u{20}' => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

/// Parse a manifest, require the same keys as `tools/nvp.py`, and return the
/// compact UTF-8 bytes that go into the package.
pub fn compact_manifest(input: &[u8]) -> Result<Vec<u8>, String> {
    let value = parse(input)?;
    let fields = match value {
        Value::Object(fields) => fields,
        _ => return Err("manifest must be a JSON object".into()),
    };
    for key in ["id", "name", "version"] {
        match fields.iter().find(|(k, _)| k == key) {
            Some((_, Value::String(s))) if !s.is_empty() => {}
            Some(_) => return Err(format!("manifest field '{}' must be a string", key)),
            None => return Err(format!("manifest is missing '{}'", key)),
        }
    }
    let mut out = String::with_capacity(input.len());
    to_compact(&Value::Object(fields), &mut out);
    Ok(out.into_bytes())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn compacts_and_requires_fields() {
        let src = br#"{"id": "x", "name": "X", "version": "1.0"}"#;
        assert_eq!(
            compact_manifest(src).unwrap(),
            br#"{"id":"x","name":"X","version":"1.0"}"#
        );
        assert!(compact_manifest(br#"{"id":"x"}"#).is_err());
    }

    #[test]
    fn round_trips_unicode_and_escapes() {
        let src = "{\"id\":\"x\",\"name\":\"中 文\\n行\",\"version\":\"1\"}".as_bytes();
        let out = compact_manifest(src).unwrap();
        let parsed = parse(&out).unwrap();
        match parsed {
            Value::Object(f) => {
                assert_eq!(f[1].1, Value::String("中 文\n行".into()));
            }
            _ => panic!(),
        }
    }
}
