//! Minimal per-origin cookie store (name=value pairs parsed from
//! `Set-Cookie`). A full cookie jar arrives with the jar backend later.

use std::collections::HashMap;

#[derive(Default)]
pub struct CookieJar {
    by_host: HashMap<String, Vec<(String, String)>>,
}

impl CookieJar {
    pub fn set_from_header(&mut self, host: &str, header: &str) {
        let mut parts = header.split(';');
        let Some(pair) = parts.next() else { return };
        let Some((name, value)) = pair.split_once('=') else { return };
        let name = name.trim();
        if name.is_empty() {
            return;
        }
        let list = self.by_host.entry(host.to_string()).or_default();
        let value = value.trim().to_string();
        if let Some(slot) = list.iter_mut().find(|(n, _)| n == name) {
            slot.1 = value;
        } else {
            list.push((name.to_string(), value));
        }
    }

    pub fn header_for(&self, host: &str) -> Option<String> {
        let list = self.by_host.get(host)?;
        if list.is_empty() {
            return None;
        }
        Some(
            list.iter()
                .map(|(n, v)| format!("{n}={v}"))
                .collect::<Vec<_>>()
                .join("; "),
        )
    }

    pub fn get(&self, host: &str, name: &str) -> Option<&str> {
        self.by_host
            .get(host)?
            .iter()
            .find(|(n, _)| n == name)
            .map(|(_, v)| v.as_str())
    }

    pub fn clear(&mut self) {
        self.by_host.clear();
    }
}
