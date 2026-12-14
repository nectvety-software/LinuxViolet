//! Browser model: search engines, URL resolution and persistent storage.

use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

pub const STATE_DIR: &str = "/opt/state/nova-browser";

pub const ENGINES: [(&str, &str); 4] = [
    ("Google", "https://www.google.com/search?q="),
    ("Bing", "https://www.bing.com/search?q="),
    ("DuckDuckGo", "https://duckduckgo.com/html/?q="),
    ("Brave", "https://search.brave.com/search?q="),
];

#[derive(Clone, Copy, PartialEq)]
pub enum ThemeMode {
    System,
    Light,
    Dark,
}

impl ThemeMode {
    pub fn label(self) -> &'static str {
        match self {
            ThemeMode::System => "Theo hệ thống",
            ThemeMode::Light => "Sáng",
            ThemeMode::Dark => "Tối",
        }
    }
}

#[derive(Clone)]
pub struct Shortcut {
    pub title: String,
    pub url: String,
    pub color: u32,
}

#[derive(Clone)]
pub struct Bookmark {
    pub title: String,
    pub url: String,
}

#[derive(Clone)]
pub struct HistoryEntry {
    pub title: String,
    pub url: String,
    pub ts: u64,
}

pub struct Session {
    pub urls: Vec<String>,
    pub active: usize,
}

pub struct Store {
    dir: PathBuf,
    pub engine: usize,
    pub theme: ThemeMode,
    pub suggest: bool,
    pub desktop: bool,
    /// Where Chromium writes downloads; "/opt/state/Downloads" when unset.
    pub dl_dir: String,
    pub shortcuts: Vec<Shortcut>,
    pub bookmarks: Vec<Bookmark>,
    pub history: Vec<HistoryEntry>,
    pub session: Session,
}

/// Download folders the settings screen can cycle through (all inside the
/// userdata mount, which is bound into the Chromium chroot).
pub const DL_DIRS: [(&str, &str); 2] = [
    ("App data", "/opt/state/nova-browser/Downloads"),
    ("Chung", "/opt/state/Downloads"),
];

fn clean(s: &str) -> String {
    s.replace(['\t', '\n', '\r'], " ").trim().to_string()
}

fn sanitize_url(s: &str) -> String {
    let c = clean(s);
    if c.chars().any(|ch| ch == '\t') { String::new() } else { c }
}

pub fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs()).unwrap_or(0)
}

pub fn is_url_like(s: &str) -> bool {
    let t = s.trim();
    if t.is_empty() || t.contains(' ') { return false; }
    t.starts_with("http://")
        || t.starts_with("https://")
        || t.starts_with("about:")
        || t.starts_with("file://")
        || t.contains('.')
        || t.starts_with("localhost")
}

pub fn to_target(s: &str, engine: usize) -> String {
    let t = s.trim();
    if is_url_like(t) {
        if t.starts_with("http://")
            || t.starts_with("https://")
            || t.starts_with("about:")
            || t.starts_with("file://")
        {
            t.to_string()
        } else {
            format!("https://{}", t)
        }
    } else {
        format!("{}{}", ENGINES[engine.min(ENGINES.len() - 1)].1, url_encode(t))
    }
}

pub fn url_encode(s: &str) -> String {
    let mut out = String::with_capacity(s.len() * 3);
    for b in s.bytes() {
        let keep = b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~');
        if keep {
            out.push(b as char);
        } else if b == b' ' {
            out.push('+');
        } else {
            out.push_str(&format!("%{:02X}", b));
        }
    }
    out
}

pub fn default_shortcuts() -> Vec<Shortcut> {
    vec![
        Shortcut { title: "Google".into(), url: "https://www.google.com/".into(), color: 0x4285f4 },
        Shortcut { title: "YouTube".into(), url: "https://m.youtube.com/".into(), color: 0xef4444 },
        Shortcut { title: "Facebook".into(), url: "https://m.facebook.com/".into(), color: 0x1877f2 },
        Shortcut { title: "GitHub".into(), url: "https://github.com/".into(), color: 0x24292f },
        Shortcut { title: "Wikipedia".into(), url: "https://vi.wikipedia.org/".into(), color: 0x5b5f66 },
        Shortcut { title: "Shopee".into(), url: "https://shopee.vn/".into(), color: 0xee4d2d },
    ]
}

fn read_lines(path: &Path) -> Vec<String> {
    fs::read_to_string(path)
        .map(|s| s.lines().map(|l| l.to_string()).collect())
        .unwrap_or_default()
}

fn write_atomic(path: &Path, body: &str) {
    let tmp = path.with_extension("tmp");
    if let Ok(mut f) = fs::File::create(&tmp) {
        let _ = f.write_all(body.as_bytes());
        let _ = f.sync_all();
    }
    let _ = fs::rename(&tmp, path);
}

impl Store {
    pub fn load() -> Store {
        let dir = PathBuf::from(STATE_DIR);
        let _ = fs::create_dir_all(&dir);

        let mut engine = 0usize;
        let mut theme = ThemeMode::System;
        let mut suggest = true;
        let mut desktop = false;
        let mut dl_dir = String::new();
        for l in read_lines(&dir.join("settings")) {
            if let Some(v) = l.strip_prefix("engine=") { engine = v.parse().unwrap_or(0) }
            if let Some(v) = l.strip_prefix("theme=") {
                theme = match v { "1" => ThemeMode::Light, "2" => ThemeMode::Dark, _ => ThemeMode::System }
            }
            if let Some(v) = l.strip_prefix("suggest=") { suggest = v != "0" }
            if let Some(v) = l.strip_prefix("desktop=") { desktop = v == "1" }
            if let Some(v) = l.strip_prefix("download_dir=") { dl_dir = v.to_string() }
        }
        if dl_dir.is_empty() { dl_dir = DL_DIRS[0].1.to_string() }

        let mut shortcuts = Vec::new();
        for l in read_lines(&dir.join("shortcuts")) {
            let p: Vec<&str> = l.split('\t').collect();
            if p.len() >= 3 {
                let color = u32::from_str_radix(p[2].trim(), 16).unwrap_or(0x4285f4);
                shortcuts.push(Shortcut { title: clean(p[1]), url: p[0].trim().into(), color });
            }
        }
        if shortcuts.is_empty() { shortcuts = default_shortcuts() }

        let mut bookmarks = Vec::new();
        for l in read_lines(&dir.join("bookmarks")) {
            let p: Vec<&str> = l.split('\t').collect();
            if p.len() >= 2 && is_url_like(p[0]) {
                bookmarks.push(Bookmark { url: p[0].trim().into(), title: clean(p[1]) });
            }
        }

        let mut history = Vec::new();
        for l in read_lines(&dir.join("history")) {
            let p: Vec<&str> = l.split('\t').collect();
            if p.len() >= 3 && is_url_like(p[0]) {
                history.push(HistoryEntry {
                    url: p[0].trim().into(),
                    title: clean(p[1]),
                    ts: p[2].trim().parse().unwrap_or(0),
                });
            }
        }

        let mut session = Session { urls: Vec::new(), active: 0 };
        let mut idx = 0usize;
        for l in read_lines(&dir.join("session")) {
            if let Some(v) = l.strip_prefix("active=") { session.active = v.parse().unwrap_or(0) }
            else if l.starts_with("url=") {
                let u = sanitize_url(&l[4..]);
                if !u.is_empty() { session.urls.push(u) }
                idx += 1;
            }
        }
        if idx == 0 { session.urls.push("about:blank".into()) }
        if session.active >= session.urls.len() { session.active = session.urls.len() - 1 }

        Store { dir, engine, theme, suggest, desktop, dl_dir, shortcuts, bookmarks, history, session }
    }

    pub fn save_settings(&self) {
        let theme = match self.theme { ThemeMode::System => 0, ThemeMode::Light => 1, ThemeMode::Dark => 2 };
        let body = format!(
            "engine={}\ntheme={}\nsuggest={}\ndesktop={}\ndownload_dir={}\n",
            self.engine,
            theme,
            if self.suggest { 1 } else { 0 },
            if self.desktop { 1 } else { 0 },
            self.dl_dir
        );
        write_atomic(&self.dir.join("settings"), &body);
        let mut sc = String::new();
        for s in &self.shortcuts {
            sc.push_str(&format!("{}\t{}\t{:06x}\n", s.url, s.title, s.color));
        }
        write_atomic(&self.dir.join("shortcuts"), &sc);
    }

    pub fn save_bookmarks(&self) {
        let mut b = String::new();
        for m in &self.bookmarks {
            b.push_str(&format!("{}\t{}\n", m.url, m.title));
        }
        write_atomic(&self.dir.join("bookmarks"), &b);
    }

    pub fn save_history(&self) {
        let mut h = String::new();
        for e in &self.history {
            h.push_str(&format!("{}\t{}\t{}\n", e.url, e.title, e.ts));
        }
        write_atomic(&self.dir.join("history"), &h);
    }

    pub fn save_session(&self) {
        let mut s = format!("active={}\n", self.session.active);
        for u in &self.session.urls {
            s.push_str(&format!("url={}\n", u));
        }
        write_atomic(&self.dir.join("session"), &s);
    }

    pub fn history_add(&mut self, url: &str, title: &str) {
        if !is_url_like(url) || url.starts_with("about:") { return }
        let title = if title.trim().is_empty() { url.to_string() } else { clean(title) };
        if let Some(last) = self.history.last() {
            if last.url == url {
                if let Some(l) = self.history.last_mut() { l.title = title; l.ts = now() }
                return;
            }
        }
        if self.history.len() >= 500 { self.history.remove(0); }
        self.history.push(HistoryEntry { url: url.to_string(), title, ts: now() });
    }

    pub fn bookmark_find(&self, url: &str) -> Option<usize> {
        self.bookmarks.iter().position(|b| b.url == url)
    }

    pub fn set_title(&mut self, url: &str, title: &str) {
        let title = clean(title);
        if title.is_empty() { return }
        if let Some(last) = self.history.last_mut() {
            if last.url == url { last.title = title }
        }
    }
}

pub fn suggestions(store: &Store, q: &str) -> Vec<(String, String, bool)> {
    // (title, url, from_bookmark)
    let ql = q.to_lowercase();
    let mut out = Vec::new();
    if ql.is_empty() { return out }
    for b in &store.bookmarks {
        if out.len() >= 3 { break }
        if b.title.to_lowercase().contains(&ql) || b.url.to_lowercase().contains(&ql) {
            out.push((b.title.clone(), b.url.clone(), true));
        }
    }
    for h in store.history.iter().rev() {
        if out.len() >= 5 { break }
        if h.title.to_lowercase().contains(&ql) || h.url.to_lowercase().contains(&ql) {
            if !out.iter().any(|(_, u, _)| u == &h.url) {
                out.push((h.title.clone(), h.url.clone(), false));
            }
        }
    }
    out
}
