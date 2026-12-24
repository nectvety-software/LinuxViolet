//! Minimal flat-JSON helper for gallery settings (no external crates).
//!
//! Hỗ trợ object một cấp với giá trị `string | bool | integer`, đủ cho file
//! cài đặt của app và không kéo serde vào bản musl tĩnh.

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FlatJson {
    pub entries: Vec<(String, String)>,
}

impl FlatJson {
    pub fn parse(s: &str) -> Self {
        let mut out = FlatJson::default();
        let b = s.trim().as_bytes();
        if b.len() < 2 || b[0] != b'{' {
            return out;
        }
        let mut i = 1;
        while i < b.len() {
            while i < b.len() && (b[i].is_ascii_whitespace() || b[i] == b',') {
                i += 1;
            }
            if i >= b.len() || b[i] == b'}' {
                break;
            }
            let key = match parse_string(s, &mut i) {
                Some(k) => k,
                None => break,
            };
            while i < b.len() && b[i].is_ascii_whitespace() {
                i += 1;
            }
            if i >= b.len() || b[i] != b':' {
                break;
            }
            i += 1;
            while i < b.len() && b[i].is_ascii_whitespace() {
                i += 1;
            }
            let val = if i < b.len() && b[i] == b'"' {
                parse_string(s, &mut i).unwrap_or_default()
            } else {
                let start = i;
                while i < b.len() && b[i] != b',' && b[i] != b'}' && !b[i].is_ascii_whitespace() {
                    i += 1;
                }
                s[start..i].to_string()
            };
            out.entries.push((key, val));
        }
        out
    }

    pub fn get(&self, key: &str) -> Option<&str> {
        self.entries
            .iter()
            .find(|(k, _)| k == key)
            .map(|(_, v)| v.as_str())
    }

    pub fn get_bool(&self, key: &str, default: bool) -> bool {
        match self.get(key) {
            Some("true") => true,
            Some("false") => false,
            _ => default,
        }
    }

    pub fn get_i32(&self, key: &str, default: i32) -> i32 {
        self.get(key).and_then(|v| v.parse().ok()).unwrap_or(default)
    }

    pub fn set(&mut self, key: &str, value: impl Into<String>) {
        let value = value.into();
        if let Some(e) = self.entries.iter_mut().find(|(k, _)| k == key) {
            e.1 = value;
        } else {
            self.entries.push((key.to_string(), value));
        }
    }

    pub fn to_string_escaped(&self) -> String {
        let mut out = String::from("{");
        for (i, (k, v)) in self.entries.iter().enumerate() {
            if i > 0 {
                out.push(',');
            }
            out.push('"');
            push_escaped(&mut out, k);
            out.push_str("\":\"");
            push_escaped(&mut out, v);
            out.push('"');
        }
        out.push('}');
        out
    }
}

fn parse_string(s: &str, i: &mut usize) -> Option<String> {
    let b = s.as_bytes();
    if *i >= b.len() || b[*i] != b'"' {
        return None;
    }
    *i += 1;
    let mut out = String::new();
    while *i < b.len() {
        let c = b[*i];
        *i += 1;
        if c == b'"' {
            return Some(out);
        }
        if c == b'\\' && *i < b.len() {
            let e = b[*i];
            *i += 1;
            match e {
                b'n' => out.push('\n'),
                b't' => out.push('\t'),
                b'r' => out.push('\r'),
                b'"' => out.push('"'),
                b'\\' => out.push('\\'),
                _ => out.push(e as char),
            }
        } else if c >= 0x80 {
            // Copy full UTF-8 codepoint without splitting.
            let start = *i - 1;
            let len = utf8_len(c);
            let end = (start + len).min(b.len());
            out.push_str(&s[start..end]);
            *i = end;
        } else {
            out.push(c as char);
        }
    }
    None
}

fn utf8_len(first: u8) -> usize {
    if first >= 0xF0 { 4 } else if first >= 0xE0 { 3 } else if first >= 0xC0 { 2 } else { 1 }
}

fn push_escaped(out: &mut String, s: &str) {
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            _ => out.push(c),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn roundtrip_settings() {
        let src = r#"{"theme":"dark","columns":4,"dateHeaders":true,"deletion":"recycle"}"#;
        let j = FlatJson::parse(src);
        assert_eq!(j.get("theme"), Some("dark"));
        assert_eq!(j.get_i32("columns", 3), 4);
        assert!(j.get_bool("dateHeaders", false));
        assert_eq!(j.get("deletion"), Some("recycle"));
        let out = j.to_string_escaped();
        assert_eq!(FlatJson::parse(&out), j);
    }

    #[test]
    fn handles_utf8_and_garbage() {
        let j = FlatJson::parse(r#"{"name":"Ảnh đẹp \"A\"","haptics":false}"#);
        assert_eq!(j.get("name"), Some("Ảnh đẹp \"A\""));
        assert!(!j.get_bool("haptics", true));
        assert_eq!(FlatJson::parse("not json").get("theme"), None);
    }
}
