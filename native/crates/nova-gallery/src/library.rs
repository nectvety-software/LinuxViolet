//! Thư viện ảnh: quét đĩa, nhóm theo ngày, tìm kiếm đồng nghĩa, album,
//! yêu thích, thùng rác và cài đặt bền vững.

use std::fs;
use std::path::{Path, PathBuf};

use crate::json::FlatJson;
use crate::model::{
    has_lock_flag, Album, Filter, FilterMode, Photo, RecycleItem, Settings, SortMode, SYNONYMS,
};

/// Quét toàn bộ bộ nhớ thiết bị nơi ảnh có thể nằm (DCIM, /opt/storage,
/// thẻ nhớ, thư mục tải xuống/ảnh/state). Có thể override bằng GALLERY_ROOTS
/// (phân cách ':' ) cho host preview / test.
pub const ROOTS: &[&str] = &[
    "/opt/state/DCIM",
    "/opt/state",
    "/opt/storage",
    "/opt/Pictures",
    "/opt/DCIM",
    "/mnt/sdcard",
    "/sdcard",
];

/// Thư mục không phải nội dung người dùng, bỏ qua khi quét sâu /opt/state.
const SKIP_DIRS: &[&str] = &[
    "debug", "cache", ".cache", "novabrowser-gecko", "geckoroot",
    "ffmpeg", "llama", "model", "modem", "vendor", "backups",
];

pub const STATE_DIR: &str = "/opt/state/gallery";
pub const DEFAULT_TRASH_DIR: &str = "/opt/state/gallery/trash";

#[derive(Clone, Debug)]
pub struct Library {
    pub photos: Vec<Photo>,
    pub favorites: Vec<u64>,
    pub recycle: Vec<RecycleItem>,
    pub settings: Settings,
    pub trash_dir: PathBuf,
    pub state_dir: PathBuf,
}

impl Default for Library {
    fn default() -> Self {
        Library {
            photos: Vec::new(),
            favorites: Vec::new(),
            recycle: Vec::new(),
            settings: Settings::default(),
            trash_dir: PathBuf::from(DEFAULT_TRASH_DIR),
            state_dir: PathBuf::from(STATE_DIR),
        }
    }
}

impl Library {
    /// Quét toàn bộ ảnh trên thiết bị (hoặc GALLERY_ROOTS khi chạy host).
    pub fn scan() -> Self {
        let mut lib = Library::default();
        let roots: Vec<String> = match std::env::var("GALLERY_ROOTS") {
            Ok(s) if !s.trim().is_empty() => s.split(':').map(|x| x.trim().to_string()).collect(),
            _ => ROOTS.iter().map(|s| (*s).to_string()).collect(),
        };
        for root in &roots {
            lib.scan_dir(Path::new(root), 0);
        }
        lib.sort(SortMode::Newest);
        lib.load_state();
        lib
    }

    /// Cập nhật lại cờ `.lock` cho mọi ảnh đã quét mà không phải decode lại.
    pub fn refresh_locks(&mut self) {
        for p in &mut self.photos {
            p.locked = has_lock_flag(&p.path);
        }
    }

    /// Quét một thư mục tuỳ ý (dùng cho host test và GALLERY_ROOTS).
    pub fn scan_dir(&mut self, dir: &Path, depth: usize) {
        if depth > 5 {
            return;
        }
        let Ok(rd) = fs::read_dir(dir) else { return };
        for entry in rd.flatten() {
            let Ok(meta) = entry.metadata() else { continue };
            let path = entry.path();
            if meta.is_dir() {
                let name = entry.file_name().to_string_lossy().into_owned();
                // Không bao giờ quét lại thùng rác / thư mục trạng thái của app.
                if path.starts_with(STATE_DIR)
                    || (!self.trash_dir.as_os_str().is_empty() && path.starts_with(&self.trash_dir))
                    || (!self.state_dir.as_os_str().is_empty() && path.starts_with(&self.state_dir))
                {
                    continue;
                }
                if !name.starts_with('.') && !SKIP_DIRS.contains(&name.as_str()) {
                    self.scan_dir(&path, depth + 1);
                }
                continue;
            }
            if !meta.is_file() {
                continue;
            }
            let mtime = meta
                .modified()
                .ok()
                .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
                .map(|d| d.as_secs() as i64)
                .unwrap_or(0);
            if let Some(p) = Photo::from_path(path, meta.len(), mtime) {
                if !self.photos.iter().any(|q| q.id == p.id) {
                    self.photos.push(p);
                }
            }
        }
    }

    pub fn sort(&mut self, mode: SortMode) {
        self.photos.sort_by(|a, b| b.mtime.cmp(&a.mtime).then_with(|| a.name.cmp(&b.name)));
        if mode == SortMode::Oldest {
            self.photos.reverse();
        }
    }

    pub fn visible(&self, filter: Filter) -> Vec<&Photo> {
        let mut v: Vec<&Photo> = self.photos.iter().collect();
        match filter.mode {
            FilterMode::All => {}
            FilterMode::Favorites => v.retain(|p| self.favorites.contains(&p.id)),
            FilterMode::Videos => v.retain(|p| p.kind == crate::model::MediaKind::Video),
        }
        if filter.sort == SortMode::Oldest {
            v.reverse();
        }
        v
    }

    pub fn is_favorite(&self, id: u64) -> bool {
        self.favorites.contains(&id)
    }

    pub fn toggle_favorite(&mut self, id: u64) -> bool {
        if let Some(pos) = self.favorites.iter().position(|&x| x == id) {
            self.favorites.remove(pos);
            false
        } else {
            self.favorites.push(id);
            true
        }
    }

    /// Nhóm các mục liên tiếp theo ngày (để vẽ header ngày như Photon).
    pub fn date_groups<'a>(&self, list: &[&'a Photo]) -> Vec<(i64, Vec<&'a Photo>)> {
        let mut groups: Vec<(i64, Vec<&Photo>)> = Vec::new();
        for p in list {
            let day = p.mtime.div_euclid(86400);
            if let Some(last) = groups.last_mut() {
                if last.0 == day {
                    last.1.push(p);
                    continue;
                }
            }
            groups.push((day, vec![p]));
        }
        groups
    }

    /// Album suy từ cây thư mục (DCIM/Camera, Pictures/Screenshots, ...).
    pub fn albums(&self) -> Vec<Album> {
        let mut albums: Vec<Album> = Vec::new();
        for p in &self.photos {
            let key = p.path.parent().unwrap_or(Path::new("")).to_string_lossy().into_owned();
            if let Some(a) = albums.iter_mut().find(|a| a.id == key) {
                a.ids.push(p.id);
            } else {
                albums.push(Album {
                    id: key.clone(),
                    name: if p.folder.is_empty() { "Pictures".into() } else { p.folder.clone() },
                    ids: vec![p.id],
                });
            }
        }
        albums.sort_by(|a, b| b.ids.len().cmp(&a.ids.len()).then_with(|| a.name.cmp(&b.name)));
        albums
    }

    pub fn search(&self, query: &str, semantic: bool) -> Vec<&Photo> {
        let q = query.trim().to_ascii_lowercase();
        if q.is_empty() {
            return self.photos.iter().collect();
        }
        let mut terms: Vec<String> = q.split_whitespace().map(|s| s.to_string()).collect();
        if semantic {
            for (key, syns) in SYNONYMS {
                if q.contains(key) {
                    terms.extend(syns.iter().map(|s| (*s).to_string()));
                }
            }
        }
        self.photos
            .iter()
            .filter(|p| {
                let hay = p.search_tokens().to_ascii_lowercase();
                terms.iter().any(|t| hay.contains(t))
            })
            .collect()
    }

    pub fn delete(&mut self, ids: &[u64], to_recycle: bool) -> usize {
        let dir = self.trash_dir.clone();
        self.delete_in(ids, to_recycle, &dir)
    }

    /// Xoá có kiểm soát: mặc định di chuyển tệp thật vào `trash_dir` (cùng phân
    /// vùng `/opt/state` → `rename` nguyên tử), rồi mới ghi mục thùng rác.
    /// Nếu không rename được (thẻ SD khác phân vùng, tệp test ảo...) vẫn giữ mục
    /// thùng rác trong bộ nhớ như trước để không mất tính năng khôi phục.
    pub fn delete_in(&mut self, ids: &[u64], to_recycle: bool, trash_dir: &Path) -> usize {
        let before = self.photos.len();
        let now = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs() as i64)
            .unwrap_or(0);
        let mut removed = Vec::new();
        self.photos.retain(|p| {
            if ids.contains(&p.id) {
                removed.push(p.clone());
                false
            } else {
                true
            }
        });
        if to_recycle {
            static SEQ: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
            let base = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map(|d| d.as_millis() as u64)
                .unwrap_or(0);
            if !trash_dir.as_os_str().is_empty() {
                let _ = fs::create_dir_all(trash_dir);
            }
            for (i, photo) in removed.iter().enumerate() {
                let seq = SEQ.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                let key = format!("t{}-{}-{}", base, seq, i);
                let dst = trash_dir.join(&key);
                let moved = !trash_dir.as_os_str().is_empty()
                    && photo.path.exists()
                    && fs::rename(&photo.path, &dst).is_ok();
                let mut meta_photo = photo.clone();
                if moved {
                    if let Ok(m) = fs::metadata(&dst) {
                        meta_photo.size = m.len();
                    }
                }
                self.recycle.insert(
                    0,
                    RecycleItem {
                        key,
                        photo: meta_photo,
                        deleted_at: now,
                    },
                );
            }
        } else {
            // Chỉ xoá vĩnh viễn khi đường dẫn nằm ngoài trash hoặc đúng tệp user chọn;
            // tệp trong thùng rác chỉ bị xoá bởi empty_recycle.
            for photo in &removed {
                if photo.path.exists() {
                    let _ = fs::remove_file(&photo.path);
                }
            }
        }
        self.favorites.retain(|id| !ids.contains(id));
        before - self.photos.len()
    }

    pub fn restore_recycle(&mut self, key: &str) -> Option<Photo> {
        let dir = self.trash_dir.clone();
        self.restore_recycle_in(key, &dir)
    }

    pub fn restore_recycle_in(&mut self, key: &str, trash_dir: &Path) -> Option<Photo> {
        let pos = self.recycle.iter().position(|r| r.key == key)?;
        let item = self.recycle[pos].clone();
        let trashed = trash_dir.join(&item.key);
        if trashed.is_file() {
            // Nếu tệp gốc bị lỗi khi đưa về: giữ nguyên mục trong thùng rác.
            if item.photo.path.exists() {
                return None;
            }
            if let Some(parent) = item.photo.path.parent() {
                let _ = fs::create_dir_all(parent);
            }
            if fs::rename(&trashed, &item.photo.path).is_err() {
                return None;
            }
        }
        self.recycle.remove(pos);
        let meta = fs::metadata(&item.photo.path).ok();
        let size = meta.as_ref().map(|m| m.len()).unwrap_or(item.photo.size);
        let mtime = meta
            .and_then(|m| m.modified().ok())
            .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
            .map(|d| d.as_secs() as i64)
            .unwrap_or(item.photo.mtime);
        if let Some(mut p) = Photo::from_path(item.photo.path.clone(), size, mtime) {
            p.locked = item.photo.locked;
            if !self.photos.iter().any(|q| q.id == p.id) {
                self.photos.push(p.clone());
                self.sort(self.settings_to_sort());
            }
            self.photos.iter().find(|q| q.id == p.id).cloned()
        } else {
            if !self.photos.iter().any(|q| q.id == item.photo.id) {
                self.photos.push(item.photo.clone());
            }
            Some(item.photo)
        }
    }

    fn settings_to_sort(&self) -> SortMode {
        SortMode::Newest
    }

    /// Dọn sạch thùng rác: chỉ xoá tệp nằm TRONG `trash_dir`, tuyệt đối không đụng
    /// đường dẫn ảnh gốc ngoài thư mục này.
    pub fn empty_recycle(&mut self) {
        self.empty_recycle_in(&self.trash_dir.clone());
    }

    pub fn empty_recycle_in(&mut self, trash_dir: &Path) {
        for r in &self.recycle {
            let trashed = trash_dir.join(&r.key);
            if trashed.starts_with(trash_dir) && trashed.is_file() {
                let _ = fs::remove_file(trashed);
            }
        }
        self.recycle.clear();
    }

    fn state_path(&self) -> PathBuf {
        self.state_dir.join("state.json")
    }

    pub fn load_state(&mut self) {
        let Ok(txt) = fs::read_to_string(self.state_path()) else { return };
        let j = FlatJson::parse(&txt);
        self.settings = settings_from_json(&j);
        self.favorites = parse_id_list(j.get("favorites").unwrap_or(""));
        self.recycle.clear();
        if let Some(raw) = j.get("recycle") {
            for item in raw.split(';') {
                if item.is_empty() {
                    continue;
                }
                let mut it = item.split('|');
                let (Some(key), Some(path), Some(ts)) = (it.next(), it.next(), it.next()) else {
                    continue;
                };
                let size = it.next().and_then(|s| s.parse::<u64>().ok()).unwrap_or(0);
                if let Some(p) = Photo::from_path(PathBuf::from(path), size, ts.parse().unwrap_or(0)) {
                    self.recycle.push(RecycleItem {
                        key: key.into(),
                        photo: p,
                        deleted_at: ts.parse().unwrap_or(0),
                    });
                }
            }
        }
    }

    pub fn save_state(&self) -> std::io::Result<()> {
        fs::create_dir_all(&self.state_dir)?;
        let mut j = settings_to_json(&self.settings);
        let fav = self
            .favorites
            .iter()
            .map(|x| x.to_string())
            .collect::<Vec<_>>()
            .join(",");
        j.set("favorites", fav);
        let rec = self
            .recycle
            .iter()
            .map(|r| {
                format!(
                    "{}|{}|{}|{}",
                    r.key,
                    r.photo.path.to_string_lossy(),
                    r.deleted_at,
                    r.photo.size
                )
            })
            .collect::<Vec<_>>()
            .join(";");
        j.set("recycle", rec);
        fs::write(self.state_path(), j.to_string_escaped())
    }
}

fn parse_id_list(s: &str) -> Vec<u64> {
    s.split(',')
        .filter_map(|x| x.trim().parse().ok())
        .collect()
}

pub fn settings_from_json(j: &FlatJson) -> Settings {
    let d = Settings::default();
    Settings {
        theme: j.get("theme").unwrap_or(&d.theme).to_string(),
        date_headers: j.get_bool("dateHeaders", d.date_headers),
        columns: j.get_i32("columns", d.columns as i32).clamp(2, 6) as u8,
        album_shape: j.get("albumShape").unwrap_or(&d.album_shape).to_string(),
        dock_style: j.get("dockStyle").unwrap_or(&d.dock_style).to_string(),
        haptics: j.get_bool("haptics", d.haptics),
        autoplay: j.get_bool("autoplay", d.autoplay),
        confirm_delete: j.get_bool("confirmDelete", d.confirm_delete),
        semantic_search: j.get_bool("semanticSearch", d.semantic_search),
        ocr: j.get_bool("ocr", d.ocr),
        face_clustering: j.get_bool("faceClustering", d.face_clustering),
        strip_metadata: j.get_bool("stripMetadata", d.strip_metadata),
        deletion: j.get("deletion").unwrap_or(&d.deletion).to_string(),
    }
}

pub fn settings_to_json(s: &Settings) -> FlatJson {
    let mut j = FlatJson::default();
    j.set("theme", s.theme.clone());
    j.set("dateHeaders", s.date_headers.to_string());
    j.set("columns", s.columns.to_string());
    j.set("albumShape", s.album_shape.clone());
    j.set("dockStyle", s.dock_style.clone());
    j.set("haptics", s.haptics.to_string());
    j.set("autoplay", s.autoplay.to_string());
    j.set("confirmDelete", s.confirm_delete.to_string());
    j.set("semanticSearch", s.semantic_search.to_string());
    j.set("ocr", s.ocr.to_string());
    j.set("faceClustering", s.face_clustering.to_string());
    j.set("stripMetadata", s.strip_metadata.to_string());
    j.set("deletion", s.deletion.clone());
    j
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Write;

    struct TestDir(PathBuf);
    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn fixture(tag: &str) -> (TestDir, Library) {
        let path = std::env::temp_dir().join(format!("nova_gallery_lib_{}_{}", std::process::id(), tag));
        let _ = fs::remove_dir_all(&path);
        fs::create_dir_all(&path).unwrap();
        let dir = TestDir(path);
        let dcim = dir.0.join("DCIM");
        fs::create_dir_all(&dcim).unwrap();
        for (i, name) in ["IMG_4200.JPG", "IMG_4217.JPG", "Screenshot_01.png", "clip.mp4"]
            .iter()
            .enumerate()
        {
            let mut f = fs::File::create(dcim.join(name)).unwrap();
            f.write_all(&[0u8; 16]).unwrap();
            let t = std::time::UNIX_EPOCH + std::time::Duration::from_secs(1_700_000_000 + (i as u64) * 86400);
            fs::File::set_modified(&f, t).unwrap();
        }
        let mut lib = Library::default();
        lib.trash_dir = dir.0.join("trash");
        lib.state_dir = dir.0.join("state");
        lib.scan_dir(&dir.0, 0);
        lib.sort(SortMode::Newest);
        (dir, lib)
    }

    #[test]
    fn scans_and_groups_by_date() {
        let (_dir, lib) = fixture("scan");
        assert_eq!(lib.photos.len(), 4);
        assert_eq!(lib.visible(Filter::default()).len(), 4);
        let groups = lib.date_groups(&lib.visible(Filter::default()));
        assert_eq!(groups.len(), 4);
        assert_eq!(lib.albums().len(), 1);
        assert_eq!(lib.albums()[0].ids.len(), 4);
    }

    #[test]
    fn scan_detects_lock_sidecar_and_refresh() {
        let (_dir, mut lib) = fixture("lock");
        let img = lib.photos.iter().find(|p| p.name == "IMG_4200.JPG").unwrap().path.clone();
        assert!(lib.photos.iter().all(|p| !p.locked));
        fs::write(format!("{}.lock", img.display()), b"").unwrap();
        lib.refresh_locks();
        assert!(lib.photos.iter().find(|p| p.path == img).unwrap().locked);
        fs::remove_file(format!("{}.lock", img.display())).unwrap();
        lib.refresh_locks();
        assert!(lib.photos.iter().all(|p| !p.locked));
    }

    #[test]
    fn filter_search_favorites_recycle() {
        let (_dir, mut lib) = fixture("filter");
        let vid = lib.photos.iter().find(|p| p.name == "clip.mp4").unwrap().id;
        let img = lib.photos.iter().find(|p| p.name == "IMG_4200.JPG").unwrap().id;
        assert_eq!(lib.visible(Filter { mode: FilterMode::Videos, sort: SortMode::Newest }).len(), 1);
        assert!(lib.toggle_favorite(img));
        assert_eq!(lib.visible(Filter { mode: FilterMode::Favorites, sort: SortMode::Newest }).len(), 1);
        assert_eq!(lib.search("screen", true).len(), 1);
        assert_eq!(lib.search("camera", true).len(), 2);
        assert_eq!(lib.delete(&[vid], true), 1);
        assert_eq!(lib.photos.len(), 3);
        assert_eq!(lib.recycle.len(), 1);
        let key = lib.recycle[0].key.clone();
        assert!(lib.restore_recycle(&key).is_some());
        assert_eq!(lib.photos.len(), 4);
    }

    #[test]
    fn recycle_disk_roundtrip_across_rescan() {
        let (dir, mut lib) = fixture("disktrash");
        let dcim = dir.0.join("DCIM");
        let victim = dcim.join("IMG_4200.JPG");
        let id = lib.photos.iter().find(|p| p.path == victim).unwrap().id;
        assert_eq!(lib.delete(&[id], true), 1);
        assert!(!victim.exists(), "deleted file must move out of DCIM");

        // Quét lại từ đĩa (như mở lại app): ảnh đã xoá không xuất hiện lại.
        let mut fresh = Library::default();
        fresh.trash_dir = lib.trash_dir.clone();
        fresh.state_dir = lib.state_dir.clone();
        fresh.scan_dir(&dir.0, 0);
        fresh.load_state();
        assert!(fresh.photos.iter().all(|p| p.path != victim));

        let key = lib.recycle[0].key.clone();
        assert!(lib.restore_recycle(&key).is_some());
        assert!(victim.exists(), "restored file must be back at original path");
        assert!(lib.photos.iter().any(|p| p.path == victim));

        // Empty recycle chỉ xoá file trong thùng rác, không đụng ảnh đã khôi phục.
        lib.empty_recycle();
        assert!(victim.exists());
        assert!(lib.recycle.is_empty());
    }
}
