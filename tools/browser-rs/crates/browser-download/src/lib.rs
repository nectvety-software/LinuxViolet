//! Download manager state for Nova Browser.
//!
//! UI- and engine-independent: the browser feeds Chrome DevTools download
//! events (`Page.downloadWillBegin` / `Page.downloadProgress`) and folder
//! scans into this library, and the UI reads progress/status back out.
//! Cancelling is performed by the caller through `Browser.cancelDownload`;
//! the library only owns the visible state machine.

/// State of one download.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DownloadState {
    InProgress,
    Completed,
    Canceled,
    Failed,
}

impl DownloadState {
    pub fn is_active(self) -> bool {
        matches!(self, DownloadState::InProgress)
    }

    pub fn from_cdp(state: &str) -> DownloadState {
        match state {
            "completed" => DownloadState::Completed,
            "canceled" => DownloadState::Canceled,
            "failed" => DownloadState::Failed,
            _ => DownloadState::InProgress,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            DownloadState::InProgress => "Đang tải",
            DownloadState::Completed => "Hoàn tất",
            DownloadState::Canceled => "Đã huỷ",
            DownloadState::Failed => "Lỗi",
        }
    }
}

/// One download row.
#[derive(Clone, Debug)]
pub struct Download {
    pub guid: String,
    pub url: String,
    pub filename: String,
    pub path: String,
    pub tab: u64,
    pub received_bytes: u64,
    pub total_bytes: u64,
    pub state: DownloadState,
}

impl Download {
    /// 0..1 progress; 0 while the total size is unknown.
    pub fn fraction(&self) -> f32 {
        if self.total_bytes > 0 {
            (self.received_bytes as f32 / self.total_bytes as f32).clamp(0.0, 1.0)
        } else {
            0.0
        }
    }

    pub fn percent(&self) -> u32 {
        (self.fraction() * 100.0).round() as u32
    }

    /// Path to open/delete, falling back to the configured download folder.
    pub fn resolved_path(&self, dir: &str) -> String {
        if !self.path.is_empty() {
            self.path.clone()
        } else {
            format!("{}/{}", dir.trim_end_matches('/'), self.filename)
        }
    }
}

/// Collection of all known downloads, newest first.
#[derive(Default)]
pub struct DownloadManager {
    items: Vec<Download>,
}

impl DownloadManager {
    pub fn new() -> Self {
        DownloadManager { items: Vec::new() }
    }

    pub fn items(&self) -> &[Download] {
        &self.items
    }

    pub fn len(&self) -> usize {
        self.items.len()
    }

    pub fn is_empty(&self) -> bool {
        self.items.is_empty()
    }

    pub fn active_count(&self) -> usize {
        self.items.iter().filter(|d| d.state.is_active()).count()
    }

    pub fn has_active(&self) -> bool {
        self.items.iter().any(|d| d.state.is_active())
    }

    /// Active downloads first (so they stay visible at the top), then the
    /// finished/cancelled ones in newest-first order.
    pub fn ordered_indices(&self) -> Vec<usize> {
        let mut v: Vec<usize> = self
            .items
            .iter()
            .enumerate()
            .filter(|(_, d)| d.state.is_active())
            .map(|(i, _)| i)
            .collect();
        v.extend(
            self.items
                .iter()
                .enumerate()
                .filter(|(_, d)| !d.state.is_active())
                .map(|(i, _)| i),
        );
        v
    }

    pub fn get(&self, idx: usize) -> Option<&Download> {
        self.items.get(idx)
    }

    pub fn find_guid(&self, guid: &str) -> Option<&Download> {
        self.items.iter().find(|d| d.guid == guid)
    }

    /// Chromium announced a download.
    pub fn begin(&mut self, tab: u64, guid: &str, url: &str, filename: &str) {
        if let Some(d) = self.items.iter_mut().find(|d| d.guid == guid) {
            d.tab = tab;
            if !url.is_empty() {
                d.url = url.to_string();
            }
            if !filename.is_empty() {
                d.filename = filename.to_string();
            }
            // Duplicate `downloadWillBegin` from the Page + Browser event
            // streams must not rewind a row that already progressed/finished.
            return;
        }
        self.items.insert(
            0,
            Download {
                guid: guid.to_string(),
                url: url.to_string(),
                filename: filename.to_string(),
                path: String::new(),
                tab,
                received_bytes: 0,
                total_bytes: 0,
                state: DownloadState::InProgress,
            },
        );
    }

    /// Chromium reported progress/state for `guid`.
    pub fn progress(
        &mut self,
        guid: &str,
        total: u64,
        received: u64,
        state: &str,
    ) -> Option<DownloadState> {
        let d = self.items.iter_mut().find(|d| d.guid == guid)?;
        d.total_bytes = total;
        d.received_bytes = received;
        d.state = DownloadState::from_cdp(state);
        Some(d.state)
    }

    /// A file finished on disk (folder scan or manual image download).
    /// Completes a matching active row when possible, otherwise adds a row.
    pub fn complete_file(&mut self, filename: &str, path: &str, size: u64) {
        if let Some(d) = self
            .items
            .iter_mut()
            .find(|d| d.state.is_active() && d.filename == filename)
        {
            d.state = DownloadState::Completed;
            d.path = path.to_string();
            if d.filename.is_empty() {
                d.filename = filename.to_string();
            }
            if size > 0 {
                d.received_bytes = size;
                if d.total_bytes < size {
                    d.total_bytes = size;
                }
            }
            return;
        }
        if let Some(d) = self.items.iter_mut().find(|d| {
            d.state == DownloadState::Completed && (d.path == path || d.filename == filename)
        }) {
            if size > 0 {
                d.received_bytes = size;
                d.total_bytes = size;
            }
            if !path.is_empty() {
                d.path = path.to_string();
            }
            return;
        }
        self.items.insert(
            0,
            Download {
                guid: format!("file:{}", path),
                url: String::new(),
                filename: filename.to_string(),
                path: path.to_string(),
                tab: 0,
                received_bytes: size,
                total_bytes: size,
                state: DownloadState::Completed,
            },
        );
    }

    /// Associate a completed row with the actual path on disk.
    pub fn set_path(&mut self, guid: &str, path: &str) {
        if let Some(d) = self.items.iter_mut().find(|d| d.guid == guid) {
            d.path = path.to_string();
        }
    }

    /// Mark an active row cancelled locally (after/when the engine cancels).
    pub fn cancel_index(&mut self, idx: usize) -> Option<(u64, String)> {
        let d = self.items.get_mut(idx)?;
        if !d.state.is_active() {
            return None;
        }
        d.state = DownloadState::Canceled;
        Some((d.tab, d.guid.clone()))
    }

    pub fn remove_index(&mut self, idx: usize) -> Option<Download> {
        if idx >= self.items.len() {
            return None;
        }
        Some(self.items.remove(idx))
    }

    pub fn remove_filename(&mut self, filename: &str) -> Option<Download> {
        let idx = self.items.iter().position(|d| d.filename == filename)?;
        Some(self.items.remove(idx))
    }

    /// Remove every finished/cancelled/failed row and return them.
    pub fn clear_finished(&mut self) -> Vec<Download> {
        let mut out = Vec::new();
        let mut keep = Vec::new();
        for d in self.items.drain(..) {
            if d.state.is_active() {
                keep.push(d);
            } else {
                out.push(d);
            }
        }
        self.items = keep;
        out
    }

    /// Remove periodic rows while keeping any active download.
    pub fn set_completed_by_guid(&mut self, guid: &str, path: &str) {
        if let Some(d) = self.items.iter_mut().find(|d| d.guid == guid) {
            d.state = DownloadState::Completed;
            if !path.is_empty() {
                d.path = path.to_string();
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn begin_progress_complete() {
        let mut m = DownloadManager::new();
        m.begin(7, "g1", "https://x/file.zip", "file.zip");
        assert_eq!(m.len(), 1);
        assert_eq!(m.active_count(), 1);
        assert_eq!(
            m.progress("g1", 1000, 250, "inProgress"),
            Some(DownloadState::InProgress)
        );
        let d = m.find_guid("g1").unwrap();
        assert_eq!(d.percent(), 25);
        assert_eq!(
            m.progress("g1", 1000, 1000, "completed"),
            Some(DownloadState::Completed)
        );
        assert_eq!(m.active_count(), 0);
    }

    #[test]
    fn duplicate_begin_updates_row() {
        let mut m = DownloadManager::new();
        m.begin(1, "g", "", "a.bin");
        m.begin(2, "g", "https://e/a", "a.bin");
        assert_eq!(m.len(), 1);
        let d = m.find_guid("g").unwrap();
        assert_eq!(d.tab, 2);
        assert_eq!(d.url, "https://e/a");
        m.progress("g", 10, 10, "completed");
        m.begin(3, "g", "https://e/a", "a.bin");
        assert_eq!(m.find_guid("g").unwrap().state, DownloadState::Completed);
    }

    #[test]
    fn folder_file_completes_active_and_dedupes() {
        let mut m = DownloadManager::new();
        m.begin(1, "g", "u", "a.pdf");
        m.complete_file("a.pdf", "/dl/a.pdf", 42);
        assert_eq!(m.len(), 1);
        let d = m.find_guid("g").unwrap();
        assert_eq!(d.state, DownloadState::Completed);
        assert_eq!(d.path, "/dl/a.pdf");
        m.complete_file("a.pdf", "/dl/a.pdf", 42);
        assert_eq!(m.len(), 1);
        m.complete_file("b.pdf", "/dl/b.pdf", 10);
        assert_eq!(m.len(), 2);
    }

    #[test]
    fn cancel_only_active() {
        let mut m = DownloadManager::new();
        m.begin(1, "g", "u", "a");
        assert_eq!(m.cancel_index(0), Some((1, "g".into())));
        assert_eq!(m.find_guid("g").unwrap().state, DownloadState::Canceled);
        assert_eq!(m.cancel_index(0), None);
    }

    #[test]
    fn clear_finished_keeps_active() {
        let mut m = DownloadManager::new();
        m.complete_file("old.txt", "/dl/old.txt", 5);
        m.begin(1, "g", "u", "new.bin");
        let removed = m.clear_finished();
        assert_eq!(removed.len(), 1);
        assert_eq!(m.len(), 1);
        assert!(m.has_active());
        assert_eq!(m.ordered_indices(), vec![0]);
    }
}
