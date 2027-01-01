//! Browser session: open tabs, the active tab and navigation helpers.
//! The engine is not visible from here — callers get URLs and documents.

use super::tab::Tab;

pub struct Session {
    pub tabs: Vec<Tab>,
    pub active: usize,
}

impl Session {
    pub fn new() -> Self {
        Self { tabs: vec![Tab::new()], active: 0 }
    }

    pub fn active_tab(&self) -> &Tab {
        &self.tabs[self.active.min(self.tabs.len() - 1)]
    }

    pub fn active_tab_mut(&mut self) -> &mut Tab {
        let i = self.active.min(self.tabs.len() - 1);
        &mut self.tabs[i]
    }

    pub fn open_tab(&mut self, url: Option<&str>) -> usize {
        let mut tab = Tab::new();
        if let Some(u) = url {
            tab.navigate(u);
        }
        self.tabs.push(tab);
        self.active = self.tabs.len() - 1;
        self.active
    }

    pub fn close_tab(&mut self, idx: usize) {
        if self.tabs.len() <= 1 || idx >= self.tabs.len() {
            return;
        }
        self.tabs.remove(idx);
        self.active = self.active.min(self.tabs.len() - 1);
    }

    pub fn select_tab(&mut self, idx: usize) {
        if idx < self.tabs.len() {
            self.active = idx;
        }
    }
}

impl Default for Session {
    fn default() -> Self {
        Self::new()
    }
}
