//! Photon Gallery data model (ported from `js/app.js` state + DEFAULT_SETTINGS).

use std::path::{Path, PathBuf};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum View {
    Onboarding,
    Photos,
    Albums,
    Collections,
    Album,
    Search,
    Viewer,
    Video,
    Select,
    Editor,
    Stitch,
    Settings,
    Recycle,
}

impl View {
    pub fn from_str(s: &str) -> Self {
        match s {
            "onboarding" => View::Onboarding,
            "albums" => View::Albums,
            "collections" => View::Collections,
            "album" => View::Album,
            "search" => View::Search,
            "viewer" => View::Viewer,
            "video" => View::Video,
            "select" => View::Select,
            "editor" => View::Editor,
            "stitch" => View::Stitch,
            "settings" => View::Settings,
            "recycle" => View::Recycle,
            _ => View::Photos,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            View::Onboarding => "onboarding",
            View::Photos => "photos",
            View::Albums => "albums",
            View::Collections => "collections",
            View::Album => "album",
            View::Search => "search",
            View::Viewer => "viewer",
            View::Video => "video",
            View::Select => "select",
            View::Editor => "editor",
            View::Stitch => "stitch",
            View::Settings => "settings",
            View::Recycle => "recycle",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum MediaKind {
    Photo,
    Video,
    Gif,
}

impl MediaKind {
    pub fn from_ext(ext: &str) -> Option<Self> {
        let e = ext.to_ascii_lowercase();
        match e.as_str() {
            "jpg" | "jpeg" | "png" | "webp" | "bmp" | "heic" | "heif" => Some(MediaKind::Photo),
            "gif" => Some(MediaKind::Gif),
            "mp4" | "mov" | "avi" | "mkv" | "3gp" | "webm" => Some(MediaKind::Video),
            _ => None,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FilterMode {
    All,
    Favorites,
    Videos,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SortMode {
    Newest,
    Oldest,
}

/// Một ảnh/-video trên đĩa. `id` ổn định theo đường dẫn (băm FNV-1a 64-bit)
/// nên favorites/recycle sống qua các lần quét lại.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Photo {
    pub id: u64,
    pub path: PathBuf,
    pub name: String,
    pub kind: MediaKind,
    pub size: u64,
    pub mtime: i64,
    /// Thư mục chứa (tên album suy ra từ cây thư mục).
    pub folder: String,
    /// Có tệp sidecar `.lock` cạnh ảnh (hình ảnh có cài đặt mật mã).
    pub locked: bool,
}

/// Cờ mật mã có sẵn: tệp `<đường dẫn ảnh>.lock` hoặc `<tên không đuôi>.lock`
/// nằm cạnh ảnh. Không đọc nội dung tệp, chỉ cần tồn tại.
pub fn has_lock_flag(path: &Path) -> bool {
    let mut sidecar = path.as_os_str().to_os_string();
    sidecar.push(".lock");
    if Path::new(&sidecar).is_file() {
        return true;
    }
    path.with_extension("lock").is_file()
}

impl Photo {
    pub fn from_path(path: PathBuf, size: u64, mtime: i64) -> Option<Self> {
        let name = path.file_name()?.to_string_lossy().into_owned();
        let ext = path.extension()?.to_string_lossy();
        let kind = MediaKind::from_ext(&ext)?;
        let folder = path
            .parent()
            .and_then(|p| p.file_name())
            .map(|s| s.to_string_lossy().into_owned())
            .unwrap_or_else(|| "Pictures".into());
        let id = fnv1a64(path.to_string_lossy().as_bytes());
        let locked = has_lock_flag(&path);
        Some(Photo { id, path, name, kind, size, mtime, folder, locked })
    }

    /// Từ khoá tìm kiếm: tên file + thư mục + loại.
    pub fn search_tokens(&self) -> String {
        let mut s = format!("{} {} {}", self.name, self.folder, self.kind.as_str());
        if self.name.to_ascii_lowercase().contains("screenshot") {
            s.push_str(" screenshot");
        }
        if self.name.to_ascii_lowercase().contains("img_") {
            s.push_str(" camera photo");
        }
        s
    }
}

impl MediaKind {
    pub fn as_str(self) -> &'static str {
        match self {
            MediaKind::Photo => "photo",
            MediaKind::Video => "video",
            MediaKind::Gif => "gif",
        }
    }
}

/// Cài đặt Photon (`DEFAULT_SETTINGS` trong app.js).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Settings {
    pub theme: String,
    pub date_headers: bool,
    pub columns: u8,
    pub album_shape: String,
    pub dock_style: String,
    pub haptics: bool,
    pub autoplay: bool,
    pub confirm_delete: bool,
    pub semantic_search: bool,
    pub ocr: bool,
    pub face_clustering: bool,
    pub strip_metadata: bool,
    pub deletion: String,
}

impl Default for Settings {
    fn default() -> Self {
        Settings {
            theme: "dark".into(),
            date_headers: true,
            columns: 4,
            album_shape: "rounded".into(),
            dock_style: "floating".into(),
            haptics: true,
            autoplay: false,
            confirm_delete: true,
            semantic_search: true,
            ocr: true,
            face_clustering: true,
            strip_metadata: false,
            deletion: "recycle".into(),
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Filter {
    pub mode: FilterMode,
    pub sort: SortMode,
}

impl Default for FilterMode {
    fn default() -> Self { FilterMode::All }
}
impl Default for SortMode {
    fn default() -> Self { SortMode::Newest }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RecycleItem {
    pub key: String,
    pub photo: Photo,
    pub deleted_at: i64,
}

#[derive(Clone, Debug)]
pub struct Album {
    pub id: String,
    pub name: String,
    pub ids: Vec<u64>,
}

pub fn fnv1a64(bytes: &[u8]) -> u64 {
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    for &b in bytes {
        h ^= b as u64;
        h = h.wrapping_mul(0x0000_0100_0000_01b3);
    }
    h
}

/// Đồng nghĩa tìm kiếm từ `SYNONYMS` trong app.js.
pub const SYNONYMS: &[(&str, &[&str])] = &[
    ("mountain", &["mountains", "hiking", "peaks"]),
    ("sea", &["water", "coast", "boats"]),
    ("ocean", &["water", "coast"]),
    ("beach", &["coast", "water"]),
    ("animal", &["wildlife", "nature"]),
    ("dog", &["wildlife"]),
    ("person", &["portrait", "people"]),
    ("people", &["portrait"]),
    ("town", &["city", "street"]),
    ("dark", &["night", "shadows"]),
    ("sunset", &["sunset", "warm", "light"]),
];

/// Định dạng thời lượng `mm:ss` / `h:mm:ss` (app.js `clock()`).
pub fn clock(seconds: u64) -> String {
    let s = seconds.max(1);
    let h = s / 3600;
    let m = (s % 3600) / 60;
    let sec = s % 60;
    if h > 0 {
        format!("{}:{:02}:{:02}", h, m, sec)
    } else {
        format!("{}:{:02}", m, sec)
    }
}

/// Định dạng kích thước tệp cho bảng Info.
pub fn human_size(bytes: u64) -> String {
    if bytes < 1024 {
        format!("{} B", bytes)
    } else if bytes < 1024 * 1024 {
        format!("{:.1} KB", bytes as f64 / 1024.0)
    } else {
        format!("{:.1} MB", bytes as f64 / (1024.0 * 1024.0))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn photo_from_path_and_id() {
        let p = Photo::from_path(PathBuf::from("/opt/state/DCIM/IMG_4200.JPG"), 1234, 100).unwrap();
        assert_eq!(p.kind, MediaKind::Photo);
        assert_eq!(p.folder, "DCIM");
        assert_eq!(p.id, fnv1a64(b"/opt/state/DCIM/IMG_4200.JPG"));
        assert!(p.search_tokens().contains("camera"));
        assert!(!p.locked);
        assert!(Photo::from_path(PathBuf::from("/tmp/notes.txt"), 1, 0).is_none());
    }

    #[test]
    fn lock_sidecar_detection() {
        let dir = std::env::temp_dir().join(format!("nova_gallery_lock_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let img = dir.join("IMG_1.JPG");
        fs::write(&img, b"x").unwrap();
        assert!(!has_lock_flag(&img));
        fs::write(dir.join("IMG_1.JPG.lock"), b"").unwrap();
        assert!(has_lock_flag(&img));
        assert!(Photo::from_path(img.clone(), 1, 0).unwrap().locked);
        fs::remove_file(dir.join("IMG_1.JPG.lock")).unwrap();
        fs::write(dir.join("IMG_1.lock"), b"").unwrap();
        assert!(has_lock_flag(&img));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn clock_and_size() {
        assert_eq!(clock(0), "0:01");
        assert_eq!(clock(75), "1:15");
        assert_eq!(clock(3661), "1:01:01");
        assert_eq!(human_size(512), "512 B");
        assert_eq!(human_size(2048), "2.0 KB");
    }

    #[test]
    fn view_roundtrip() {
        for name in ["onboarding", "photos", "albums", "collections", "search", "viewer", "settings", "recycle"] {
            assert_eq!(View::from_str(name).as_str(), name);
        }
    }
}
