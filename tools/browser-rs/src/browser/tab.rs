//! A single tab: its navigation history, current document and title.

use crate::engine::html::Document;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HistoryEntry {
    pub url: String,
    pub title: String,
}

pub struct Tab {
    pub entries: Vec<HistoryEntry>,
    pub index: usize,
    pub loading: bool,
    pub title: String,
    pub document: Option<Document>,
}

impl Tab {
    pub fn new() -> Self {
        Self { entries: Vec::new(), index: 0, loading: false, title: String::new(), document: None }
    }

    pub fn url(&self) -> Option<&str> {
        self.entries.get(self.index).map(|e| e.url.as_str())
    }

    pub fn navigate(&mut self, url: impl Into<String>) {
        let url = url.into();
        // Drop the forward entries, like a real browser.
        self.entries.truncate(self.index + 1);
        self.entries.push(HistoryEntry { url, title: String::new() });
        self.index = self.entries.len().saturating_sub(1);
    }

    pub fn can_go_back(&self) -> bool {
        self.index > 0
    }

    pub fn can_go_forward(&self) -> bool {
        self.index + 1 < self.entries.len()
    }

    pub fn back(&mut self) -> Option<&str> {
        if !self.can_go_back() {
            return None;
        }
        self.index -= 1;
        self.url()
    }

    pub fn forward(&mut self) -> Option<&str> {
        if !self.can_go_forward() {
            return None;
        }
        self.index += 1;
        self.url()
    }

    pub fn set_document(&mut self, doc: Document) {
        if let Some(title) = doc.title() {
            self.title = title.clone();
            if let Some(e) = self.entries.get_mut(self.index) {
                e.title = title;
            }
        } else {
            self.title = self.url().unwrap_or("").to_string();
        }
        self.document = Some(doc);
    }
}

impl Default for Tab {
    fn default() -> Self {
        Self::new()
    }
}
