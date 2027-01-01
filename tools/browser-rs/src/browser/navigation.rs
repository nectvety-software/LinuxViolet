//! URL normalisation for the address bar: bare hosts get https://,
//! search terms become a DuckDuckGo query, and anything else must parse as a
//! real URL.

use url::Url;

pub fn normalize(input: &str) -> String {
    let s = input.trim();
    if s.is_empty() {
        return "about:blank".to_string();
    }
    if s.starts_with("http://") || s.starts_with("https://") || s.starts_with("file://") {
        return s.to_string();
    }
    if s.contains(' ') || !s.contains('.') {
        return format!("https://duckduckgo.com/html/?q={}", urlencode(s));
    }
    match Url::parse(&format!("https://{s}")) {
        Ok(_) => format!("https://{s}"),
        Err(_) => format!("https://duckduckgo.com/html/?q={}", urlencode(s)),
    }
}

pub fn urlencode(s: &str) -> String {
    let mut out = String::new();
    for b in s.bytes() {
        match b {
            b'A'..=b'Z' | b'a'..=b'z' | b'0'..=b'9' | b'-' | b'_' | b'.' | b'~' => {
                out.push(b as char)
            }
            _ => out.push_str(&format!("%{b:02X}")),
        }
    }
    out
}
