//! Clipboard bridge: `ClipboardProvider` abstraction, an in-memory provider
//! for tests, a file-backed provider compatible with the NovaLinux OS
//! clipboard (`nova-clipboard.c`, `/opt/state/clipboard.d`), paste
//! sanitisation and a `ClipboardService` that gates page-script access to the
//! clipboard behind a single-use user-gesture grant.

use std::fmt;
use std::fs;
use std::path::{Path, PathBuf};

use crate::dom::{Document, TextPosition};
use crate::selection::DocumentSelectionState;

/// Maximum stored text payload (same cap as `NV_CLIP_TEXT_MAX`).
pub const CLIPBOARD_TEXT_MAX: usize = 256 * 1024;
/// Maximum history entries kept on disk (`NV_CLIP_MAX`).
pub const CLIPBOARD_HISTORY_MAX: usize = 24;
/// Maximum bytes copied to the legacy single-file clipboard.
pub const CLIPBOARD_LEGACY_MAX: usize = 65536;
/// How long a page-script paste grant stays valid.
pub const PASTE_GRANT_TTL_MS: u64 = 5_000;

/// Entry kinds of the OS clipboard store (`NV_CLIP_*`).
pub const CLIP_KIND_TEXT: u8 = 1;
pub const CLIP_KIND_FILE: u8 = 2;
pub const CLIP_KIND_IMAGE: u8 = 3;
pub const CLIP_KIND_URI: u8 = 4;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ClipboardError {
    /// Page script tried to use the clipboard without a valid user grant.
    Denied,
    /// Clipboard has no text / text is empty.
    Empty,
    /// Cut/Paste requested outside an editable host.
    NotEditable,
    Io(String),
}

impl fmt::Display for ClipboardError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            ClipboardError::Denied => write!(f, "clipboard access denied"),
            ClipboardError::Empty => write!(f, "clipboard is empty"),
            ClipboardError::NotEditable => write!(f, "target is not editable"),
            ClipboardError::Io(e) => write!(f, "clipboard i/o error: {}", e),
        }
    }
}

impl std::error::Error for ClipboardError {}

/// Storage backend for clipboard text. The browser UI uses `OsClipboard`
/// (`nova-clipboard` format); tests use `MemoryClipboard`.
pub trait ClipboardProvider {
    /// Latest plain text (`text/plain;charset=utf-8`), or `None` when the
    /// clipboard holds no text.
    fn read_text(&mut self) -> Option<String>;
    /// Store plain text as the newest clipboard entry.
    fn write_text(&mut self, text: &str) -> Result<(), ClipboardError>;
    /// Whether text is available without exposing the payload to callers
    /// that only need to enable/disable the Paste button.
    fn has_text(&mut self) -> bool {
        self.read_text().map(|t| !t.is_empty()).unwrap_or(false)
    }
}

/// Truncate `s` to at most `max_bytes` without splitting a UTF-8 character.
pub fn truncate_utf8(s: &str, max_bytes: usize) -> &str {
    if s.len() <= max_bytes {
        return s;
    }
    let mut end = max_bytes;
    while end > 0 && !s.is_char_boundary(end) {
        end -= 1;
    }
    &s[..end]
}

/// Clean clipboard text before inserting it into an editable field.
/// Normalises CR/CRLF to LF, drops control characters and zero-width
/// spaces, turns tabs into spaces (keeping Vietnamese diacritics intact) and
/// collapses line breaks to spaces for single-line `<input>`.
pub fn sanitize_paste(text: &str, multiline: bool) -> String {
    let mut norm = String::with_capacity(text.len());
    let mut last_was_cr = false;
    for ch in text.chars() {
        match ch {
            '\r' => {
                norm.push('\n');
                last_was_cr = true;
            }
            '\n' => {
                if last_was_cr {
                    // CRLF: the CR already produced the newline.
                    last_was_cr = false;
                    continue;
                }
                norm.push('\n');
            }
            '\t' => {
                norm.push(' ');
                last_was_cr = false;
            }
            '\u{200B}' | '\u{200C}' | '\u{FEFF}' => {
                last_was_cr = false;
            }
            c if c.is_control() => {
                last_was_cr = false;
            }
            c => {
                norm.push(c);
                last_was_cr = false;
            }
        }
    }
    if multiline {
        norm
    } else {
        let mut out = String::with_capacity(norm.len());
        for ch in norm.chars() {
            out.push(if ch == '\n' { ' ' } else { ch });
        }
        out.trim().to_string()
    }
}

/// Which clipboard operation the browser UI is performing on a document.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct PasteOutcome {
    pub inserted: String,
    pub caret: TextPosition,
    pub replaced: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PasteError {
    NotEditable,
}

/// Replace the editable selection at the caret with sanitised `text`.
pub fn paste_text_into(
    doc: &mut Document,
    sel: &mut DocumentSelectionState,
    text: &str,
) -> Result<PasteOutcome, PasteError> {
    let kind = sel.is_editable_selection(doc).ok_or(PasteError::NotEditable)?;
    let sanitized = sanitize_paste(text, kind.is_multiline());
    let (start, end, replaced) = match sel.normalized(doc) {
        Some((s, e)) => (s, e, true),
        None => {
            let caret = sel.caret().ok_or(PasteError::NotEditable)?;
            let p = doc.clamp_position(caret).ok_or(PasteError::NotEditable)?;
            (p, p, false)
        }
    };
    let new_caret = doc.replace_range(start, end, &sanitized).ok_or(PasteError::NotEditable)?;
    sel.set_caret(new_caret);
    Ok(PasteOutcome { inserted: sanitized, caret: new_caret, replaced })
}

/// Copy text of the current selection; `None` when nothing is selected.
pub fn copy_selection_text(doc: &Document, sel: &DocumentSelectionState) -> Option<String> {
    let t = sel.selected_text(doc);
    if t.is_empty() {
        None
    } else {
        Some(t)
    }
}

/// Cut the current selection. Only succeeds inside an editable host; the
/// text is removed from the document and the caret is placed where it began.
pub fn cut_selection(doc: &mut Document, sel: &mut DocumentSelectionState) -> Option<String> {
    sel.is_editable_selection(doc)?;
    let (s, e) = sel.normalized(doc)?;
    let text = sel.selected_text(doc);
    if text.is_empty() {
        return None;
    }
    let caret = doc.replace_range(s, e, "")?;
    sel.set_caret(caret);
    Some(text)
}

// ---------------- in-memory provider ----------------

#[derive(Clone, Debug, Default)]
pub struct MemoryClipboard {
    text: Option<String>,
}

impl MemoryClipboard {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn with_text(text: &str) -> Self {
        MemoryClipboard { text: Some(truncate_utf8(text, CLIPBOARD_TEXT_MAX).to_string()) }
    }

    pub fn peek(&self) -> Option<&str> {
        self.text.as_deref()
    }
}

impl ClipboardProvider for MemoryClipboard {
    fn read_text(&mut self) -> Option<String> {
        self.text.clone()
    }

    fn write_text(&mut self, text: &str) -> Result<(), ClipboardError> {
        if text.is_empty() {
            return Err(ClipboardError::Empty);
        }
        self.text = Some(truncate_utf8(text, CLIPBOARD_TEXT_MAX).to_string());
        Ok(())
    }
}

// ---------------- OS clipboard (nova-clipboard format) ----------------

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct OsClipEntry {
    pub seq: u64,
    pub kind: u8,
    pub label: String,
}

#[derive(Clone, Debug)]
pub struct OsClipboard {
    state_dir: PathBuf,
    max_bytes: usize,
}

impl Default for OsClipboard {
    fn default() -> Self {
        Self::new()
    }
}

impl OsClipboard {
    /// Uses `$NOVA_STATE_DIR` (default `/opt/state`), like `nova-clipboard.c`.
    pub fn new() -> Self {
        let dir = std::env::var("NOVA_STATE_DIR")
            .ok()
            .filter(|d| !d.is_empty())
            .unwrap_or_else(|| "/opt/state".to_string());
        OsClipboard { state_dir: PathBuf::from(dir), max_bytes: CLIPBOARD_TEXT_MAX }
    }

    pub fn with_state_dir(dir: impl Into<PathBuf>) -> Self {
        OsClipboard { state_dir: dir.into(), max_bytes: CLIPBOARD_TEXT_MAX }
    }

    pub fn with_max_bytes(mut self, max: usize) -> Self {
        self.max_bytes = max.max(1);
        self
    }

    pub fn state_dir(&self) -> &Path {
        &self.state_dir
    }

    fn clip_dir(&self) -> PathBuf {
        self.state_dir.join("clipboard.d")
    }

    fn index_path(&self) -> PathBuf {
        self.clip_dir().join("index")
    }

    fn legacy_path(&self) -> PathBuf {
        self.state_dir.join("clipboard")
    }

    fn payload_path(&self, seq: u64) -> PathBuf {
        self.clip_dir().join(format!("{}.txt", seq))
    }

    fn ensure_dir(&self) -> Result<(), ClipboardError> {
        fs::create_dir_all(self.clip_dir()).map_err(|e| ClipboardError::Io(e.to_string()))
    }

    /// Entries sorted newest first (highest seq first).
    pub fn entries(&self) -> Vec<OsClipEntry> {
        let txt = match fs::read_to_string(self.index_path()) {
            Ok(t) => t,
            Err(_) => return Vec::new(),
        };
        let mut out = Vec::new();
        for line in txt.lines() {
            let mut parts = line.splitn(3, '\t');
            let (Some(seq_s), Some(kind_s), Some(label)) = (parts.next(), parts.next(), parts.next())
            else {
                continue;
            };
            let Ok(seq) = seq_s.trim().parse::<u64>() else { continue };
            let Ok(kind) = kind_s.trim().parse::<u8>() else { continue };
            if seq == 0 || !(CLIP_KIND_TEXT..=CLIP_KIND_URI).contains(&kind) {
                continue;
            }
            out.push(OsClipEntry { seq, kind, label: label.trim_end_matches('\r').to_string() });
        }
        out.sort_by(|a, b| b.seq.cmp(&a.seq));
        out
    }

    fn read_payload(&self, seq: u64) -> Option<Vec<u8>> {
        let data = fs::read(self.payload_path(seq)).ok()?;
        Some(data)
    }

    fn write_index(&self, entries: &[OsClipEntry]) -> Result<(), ClipboardError> {
        let idx = self.index_path();
        let tmp = self.clip_dir().join("index.tmp");
        let mut buf = String::new();
        // Stored oldest-first like the C implementation.
        for e in entries.iter().rev() {
            buf.push_str(&format!("{}\t{}\t{}\n", e.seq, e.kind, e.label));
        }
        fs::write(&tmp, buf).map_err(|e| ClipboardError::Io(e.to_string()))?;
        fs::rename(&tmp, &idx).map_err(|e| ClipboardError::Io(e.to_string()))
    }

    fn sync_legacy(&self) {
        let entries = self.entries();
        let mut data = Vec::new();
        if let Some(newest) = entries.first() {
            if let Some(payload) = self.read_payload(newest.seq) {
                let cap = if newest.kind == CLIP_KIND_TEXT {
                    CLIPBOARD_LEGACY_MAX
                } else {
                    8192
                };
                let n = payload.len().min(cap);
                data.extend_from_slice(&payload[..n]);
            }
        }
        let _ = fs::write(self.legacy_path(), data);
    }

    fn label_for(text: &str) -> String {
        let first_line = text.split(['\n', '\r']).next().unwrap_or("");
        let cleaned: String = first_line
            .chars()
            .map(|c| if c == '\t' || c == '\n' || c == '\r' { ' ' } else { c })
            .collect();
        let t = truncate_utf8(cleaned.trim_end(), 159);
        if t.is_empty() {
            "(trống)".to_string()
        } else {
            t.to_string()
        }
    }

    fn migrate_legacy_if_needed(&mut self) {
        if !self.entries().is_empty() {
            return;
        }
        let Ok(raw) = fs::read(self.legacy_path()) else { return };
        let mut text = String::from_utf8_lossy(&raw[..raw.len().min(CLIPBOARD_LEGACY_MAX)]).to_string();
        while text.ends_with('\n') || text.ends_with('\r') {
            text.pop();
        }
        if !text.is_empty() {
            let _ = self.write_text(&text);
        }
    }
}

impl ClipboardProvider for OsClipboard {
    fn read_text(&mut self) -> Option<String> {
        self.migrate_legacy_if_needed();
        for e in self.entries() {
            if e.kind != CLIP_KIND_TEXT {
                continue;
            }
            if let Some(bytes) = self.read_payload(e.seq) {
                let n = bytes.len().min(self.max_bytes);
                return Some(String::from_utf8_lossy(&bytes[..n]).to_string());
            }
        }
        // Legacy single-file clipboard fallback.
        let raw = fs::read(self.legacy_path()).ok()?;
        let mut text = String::from_utf8_lossy(&raw[..raw.len().min(self.max_bytes)]).to_string();
        while text.ends_with('\n') || text.ends_with('\r') {
            text.pop();
        }
        if text.is_empty() {
            None
        } else {
            Some(text)
        }
    }

    fn write_text(&mut self, text: &str) -> Result<(), ClipboardError> {
        if text.is_empty() {
            return Err(ClipboardError::Empty);
        }
        let stored = truncate_utf8(text, self.max_bytes);
        self.ensure_dir()?;
        let mut entries = self.entries();
        // De-duplicate: an exact payload match is removed so the new entry
        // moves to the front instead of duplicating.
        let mut dup_seq = None;
        for e in &entries {
            if e.kind != CLIP_KIND_TEXT {
                continue;
            }
            if let Some(bytes) = self.read_payload(e.seq) {
                if bytes.as_slice() == stored.as_bytes() {
                    dup_seq = Some(e.seq);
                    break;
                }
            }
        }
        if let Some(seq) = dup_seq {
            let _ = fs::remove_file(self.payload_path(seq));
            entries.retain(|e| e.seq != seq);
        }
        let seq = entries.iter().map(|e| e.seq).max().unwrap_or(0) + 1;
        let payload = self.payload_path(seq);
        let tmp = self.clip_dir().join(format!("{}.txt.tmp", seq));
        fs::write(&tmp, stored.as_bytes()).map_err(|e| ClipboardError::Io(e.to_string()))?;
        fs::rename(&tmp, &payload).map_err(|e| ClipboardError::Io(e.to_string()))?;
        entries.push(OsClipEntry { seq, kind: CLIP_KIND_TEXT, label: Self::label_for(stored) });
        entries.sort_by(|a, b| b.seq.cmp(&a.seq));
        while entries.len() > CLIPBOARD_HISTORY_MAX {
            if let Some(old) = entries.pop() {
                let _ = fs::remove_file(self.payload_path(old.seq));
            }
        }
        self.write_index(&entries)?;
        self.sync_legacy();
        Ok(())
    }
}

// ---------------- clipboard service with security gate ----------------

/// Single-use permission for page script to read the clipboard, issued only
/// from a real user paste gesture.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PasteGrant {
    pub token: u64,
    pub issued_ms: u64,
    pub expires_ms: u64,
}

impl PasteGrant {
    pub fn is_expired(&self, now_ms: u64) -> bool {
        now_ms > self.expires_ms
    }
}

#[derive(Clone, Copy, Debug)]
struct GrantState {
    grant: PasteGrant,
    consumed: bool,
}

/// Browser-side clipboard facade. All page-script access goes through
/// `script_read_text`/`script_write_text`; without a live user-gesture grant
/// page scripts are denied, while browser UI actions (`user_*`) are allowed.
pub struct ClipboardService<P: ClipboardProvider> {
    provider: P,
    grants: Vec<GrantState>,
    next_token: u64,
}

impl<P: ClipboardProvider> ClipboardService<P> {
    pub fn new(provider: P) -> Self {
        ClipboardService { provider, grants: Vec::new(), next_token: 1 }
    }

    pub fn into_inner(self) -> P {
        self.provider
    }

    pub fn provider(&self) -> &P {
        &self.provider
    }

    pub fn provider_mut(&mut self) -> &mut P {
        &mut self.provider
    }

    /// Enable/disable the Paste toolbar button without exposing the text.
    pub fn has_text(&mut self) -> bool {
        self.provider.has_text()
    }

    /// Clipboard read triggered by the user (toolbar Paste / keyboard).
    pub fn user_paste_text(&mut self, now_ms: u64) -> Option<String> {
        self.expire_grants(now_ms);
        self.provider.read_text().filter(|t| !t.is_empty())
    }

    /// Clipboard write triggered by the user (Copy / Cut). Returns the number
    /// of bytes stored.
    pub fn user_copy(&mut self, text: &str) -> Result<usize, ClipboardError> {
        self.provider.write_text(text)?;
        Ok(truncate_utf8(text, CLIPBOARD_TEXT_MAX).len())
    }

    /// Copy the current selection into the clipboard.
    pub fn user_copy_selection(
        &mut self,
        doc: &Document,
        sel: &DocumentSelectionState,
    ) -> Result<Option<String>, ClipboardError> {
        let Some(text) = copy_selection_text(doc, sel) else {
            return Ok(None);
        };
        self.user_copy(&text)?;
        Ok(Some(text))
    }

    /// Cut the current editable selection and store it in the clipboard.
    pub fn user_cut_selection(
        &mut self,
        doc: &mut Document,
        sel: &mut DocumentSelectionState,
    ) -> Result<Option<String>, ClipboardError> {
        // Refuse before mutating when the selection is outside an editable.
        if sel.is_editable_selection(doc).is_none() {
            return Ok(None);
        }
        let Some(text) = cut_selection(doc, sel) else {
            return Ok(None);
        };
        self.user_copy(&text)?;
        Ok(Some(text))
    }

    /// Paste user clipboard text into the editable caret/selection.
    pub fn user_paste_into(
        &mut self,
        doc: &mut Document,
        sel: &mut DocumentSelectionState,
        now_ms: u64,
    ) -> Result<PasteOutcome, ClipboardError> {
        let text = self.user_paste_text(now_ms).ok_or(ClipboardError::Empty)?;
        paste_text_into(doc, sel, &text).map_err(|e| match e {
            PasteError::NotEditable => ClipboardError::NotEditable,
        })
    }

    /// Issue a paste grant. Must only be called from a real user gesture
    /// handler (toolbar Paste, keyboard shortcut, context menu).
    pub fn issue_paste_grant(&mut self, now_ms: u64) -> PasteGrant {
        self.expire_grants(now_ms);
        let token = self.next_token;
        self.next_token += 1;
        let grant = PasteGrant {
            token,
            issued_ms: now_ms,
            expires_ms: now_ms + PASTE_GRANT_TTL_MS,
        };
        self.grants.push(GrantState { grant, consumed: false });
        if self.grants.len() > 16 {
            let drop = self.grants.len() - 16;
            self.grants.drain(0..drop);
        }
        grant
    }

    /// Page-script clipboard read (`navigator.clipboard.readText()`): only
    /// succeeds with a live, unconsumed grant from a user gesture. The grant
    /// is consumed on first successful read.
    pub fn script_read_text(
        &mut self,
        grant: Option<PasteGrant>,
        now_ms: u64,
    ) -> Result<String, ClipboardError> {
        let g = grant.ok_or(ClipboardError::Denied)?;
        self.expire_grants(now_ms);
        let Some(state) = self.grants.iter_mut().find(|s| s.grant.token == g.token) else {
            return Err(ClipboardError::Denied);
        };
        if state.consumed || state.grant.is_expired(now_ms) {
            return Err(ClipboardError::Denied);
        }
        state.consumed = true;
        let text = self.provider.read_text().unwrap_or_default();
        if text.is_empty() {
            Err(ClipboardError::Empty)
        } else {
            Ok(text)
        }
    }

    /// Page-script clipboard write: always denied (a page cannot overwrite
    /// the OS clipboard without an explicit user copy gesture handled by the
    /// browser UI).
    pub fn script_write_text(&mut self, _text: &str) -> Result<(), ClipboardError> {
        Err(ClipboardError::Denied)
    }

    pub fn expire_grants(&mut self, now_ms: u64) {
        self.grants.retain(|s| !s.grant.is_expired(now_ms));
    }
}

/// Convenience: a `ClipboardService` backed by the OS clipboard.
pub fn os_clipboard_service() -> ClipboardService<OsClipboard> {
    ClipboardService::new(OsClipboard::new())
}
