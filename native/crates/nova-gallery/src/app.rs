//! Vòng lặp ứng dụng + điều hướng Photon (dùng chung `Geometry` với renderer).

use std::path::Path;

use crate::ffi::{self, Frame, NV_EV_GESTURE, NV_EV_TAP, NV_GESTURE_BACK, NV_GESTURE_HOME, NV_GESTURE_NOTIF, NV_GESTURE_SCROLL_DOWN, NV_GESTURE_SCROLL_UP};
use crate::layout::{Geometry, Rect};
use crate::library::Library;
use crate::model::{FilterMode, SortMode, View};
use crate::render::{draw, ThumbCache, UiState};
use crate::theme::*;

pub struct App {
    pub lib: Library,
    pub ui: UiState,
    pub cache: ThumbCache,
    pub geo: Geometry,
}

impl App {
    pub fn new(root: Option<&str>) -> Self {
        let mut lib = match root {
            Some(r) => {
                let mut l = Library::default();
                l.scan_dir(Path::new(r), 0);
                l.sort(SortMode::Newest);
                l
            }
            None => Library::scan(),
        };
        lib.load_state();
        let mut ui = UiState::default();
        ui.onboarding_done = lib.photos.len() > 0 || std::path::Path::new("/opt/state/gallery/oobe_done").exists();
        if !ui.onboarding_done {
            ui.view = View::Onboarding;
        }
        let geo = Geometry::new(1080, 2340, lib.settings.columns);
        App { lib, ui, cache: ThumbCache::new(), geo }
    }

    pub fn sync_geo(&mut self, w: i32, h: i32) {
        self.geo = Geometry::new(w, h, self.lib.settings.columns);
    }

    pub fn show(&mut self, v: View) {
        if self.ui.view != v {
            self.ui.stack.push(self.ui.view);
        }
        self.ui.view = v;
        self.ui.scroll = 0;
    }

    pub fn back(&mut self) {
        if let Some(v) = self.ui.stack.pop() {
            self.ui.view = v;
        } else if self.ui.view != View::Photos {
            self.ui.view = View::Photos;
        }
        self.ui.scroll = 0;
    }

    pub fn toast(&mut self, msg: impl Into<String>) {
        self.ui.toast = msg.into();
        self.ui.toast_until = now_ms() + 2500;
    }

    pub fn tap(&mut self, x: i32, y: i32) {
        let g = self.geo;
        if self.ui.view == View::Onboarding {
            let btn = Rect { x: g.margin, y: g.h - SAFE_GESTURE_PX - 70 * g.u, w: g.w - 2 * g.margin, h: 56 * g.u };
            if btn.contains(x, y) {
                self.ui.onboarding_done = true;
                self.ui.view = View::Photos;
                self.cache.clear();
            }
            return;
        }
        // Dock (4 tab) — theo contract OS nằm trên vùng cử chỉ đáy.
        if let Some(i) = g.dock_tab_at(x, y) {
            let v = match i {
                0 => View::Photos,
                1 => View::Albums,
                2 => View::Collections,
                _ => View::Search,
            };
            self.show(v);
            return;
        }
        if y < SAFE_STATUS_PX || y > g.dock_y {
            return;
        }
        match self.ui.view {
            View::Photos | View::Album | View::Select => {
                if g.filter_button().contains(x, y) {
                    self.ui.filter_mode = match self.ui.filter_mode {
                        FilterMode::All => FilterMode::Favorites,
                        FilterMode::Favorites => FilterMode::Videos,
                        FilterMode::Videos => FilterMode::All,
                    };
                    self.ui.scroll = 0;
                    return;
                }
                if g.settings_button().contains(x, y) {
                    self.show(View::Settings);
                    return;
                }
                self.tap_tile(x, y);
            }
            View::Albums => {
                let albums = self.lib.albums();
                let gap = dp(10, g.u);
                let cw = (g.w - 2 * g.margin - gap) / 2;
                let ch = cw * 5 / 4;
                for (i, a) in albums.iter().enumerate() {
                    let row = i as i32 / 2;
                    let col = i as i32 % 2;
                    let r = Rect {
                        x: g.margin + col * (cw + gap),
                        y: g.content().y + dp(8, g.u) + row * (ch + gap + dp(26, g.u)) - self.ui.scroll,
                        w: cw, h: ch + dp(26, g.u),
                    };
                    if r.contains(x, y) {
                        self.ui.album_id = a.id.clone();
                        self.show(View::Album);
                        return;
                    }
                }
            }
            View::Collections => {
                let y0 = g.content().y + dp(12, g.u);
                let uy = y0 + dp(280, g.u);
                let rect = |i: i32| Rect { x: g.margin, y: uy + dp(30, g.u) + i * dp(64, g.u), w: g.w - 2 * g.margin, h: dp(54, g.u) };
                if rect(0).contains(x, y) {
                    self.show(View::Recycle);
                } else if rect(1).contains(x, y) {
                    self.show(View::Settings);
                } else if y >= y0 && y < y0 + dp(260, g.u) {
                    let row = (y - y0) / dp(64, g.u);
                    match row {
                        2 => { self.ui.filter_mode = FilterMode::Videos; self.show(View::Photos); }
                        3 => { self.ui.filter_mode = FilterMode::Favorites; self.show(View::Photos); }
                        _ => {}
                    }
                }
            }
            View::Search => {
                let bar = Rect { x: g.margin, y: SAFE_STATUS_PX + dp(56, g.u), w: g.w - 2 * g.margin, h: dp(46, g.u) };
                if bar.contains(x, y) {
                    // Không có bàn phím ảo trong Pha 2; nhấn thanh tìm kiếm
                    // chuyển qua các từ khoá mẫu để xem kết quả.
                    self.ui.query = match self.ui.query.as_str() {
                        "" => "camera".into(),
                        "camera" => "screenshot".into(),
                        _ => String::new(),
                    };
                    self.ui.scroll = 0;
                    return;
                }
                self.tap_tile(x, y);
            }
            View::Viewer | View::Video => {
                let list = self.visible_list();
                let b = Rect { x: g.margin, y: SAFE_STATUS_PX + dp(8, g.u), w: g.icon_btn, h: g.icon_btn };
                if b.contains(x, y) {
                    self.back();
                    return;
                }
                let fav = Rect { x: g.w - g.margin - g.icon_btn, y: b.y, w: g.icon_btn, h: g.icon_btn };
                if fav.contains(x, y) {
                    if let Some(p) = list.get(self.ui.cursor) {
                        let id = p.id;
                        if self.lib.toggle_favorite(id) {
                            self.toast("Added to favorites");
                        } else {
                            self.toast("Removed from favorites");
                        }
                        let _ = self.lib.save_state();
                    }
                    return;
                }
                if x < g.w / 3 && self.ui.cursor > 0 {
                    self.ui.cursor -= 1;
                } else if x > g.w * 2 / 3 && self.ui.cursor + 1 < list.len() {
                    self.ui.cursor += 1;
                } else {
                    self.back();
                }
            }
            View::Recycle => {
                let y0 = g.content().y + dp(10, g.u);
                for (i, item) in self.lib.recycle.iter().enumerate() {
                    let r = Rect { x: g.margin, y: y0 + (i as i32) * dp(66, g.u) - self.ui.scroll, w: g.w - 2 * g.margin, h: dp(56, g.u) };
                    if r.contains(x, y) {
                        let key = item.key.clone();
                        if let Some(p) = self.lib.restore_recycle(&key) {
                            self.toast(format!("Restored {}", p.name));
                            let _ = self.lib.save_state();
                        }
                        return;
                    }
                }
            }
            View::Settings => {
                let names = ["date_headers", "haptics", "confirm_delete", "semantic_search"];
                for (i, name) in names.iter().enumerate() {
                    let y = g.content().y + dp(38, g.u) + (i as i32) * dp(62, g.u);
                    let r = Rect { x: g.margin, y, w: g.w - 2 * g.margin, h: dp(54, g.u) };
                    if r.contains(x, y) {
                        match *name {
                            "date_headers" => self.lib.settings.date_headers = !self.lib.settings.date_headers,
                            "haptics" => self.lib.settings.haptics = !self.lib.settings.haptics,
                            "confirm_delete" => self.lib.settings.confirm_delete = !self.lib.settings.confirm_delete,
                            _ => self.lib.settings.semantic_search = !self.lib.settings.semantic_search,
                        }
                        let _ = self.lib.save_state();
                        return;
                    }
                }
            }
            _ => {}
        }
    }

    fn visible_list(&self) -> Vec<&crate::model::Photo> {
        match self.ui.view {
            View::Album => self.lib.photos.iter().filter(|p| {
                let par = p.path.parent().unwrap_or(Path::new("")).to_string_lossy();
                par == self.ui.album_id
            }).collect(),
            _ => self.lib.visible(crate::model::Filter { mode: self.ui.filter_mode, sort: SortMode::Newest }),
        }
    }

    fn tap_tile(&mut self, x: i32, y: i32) {
        let g = self.geo;
        let list = if self.ui.view == View::Search {
            self.lib.search(&self.ui.query, self.lib.settings.semantic_search)
        } else {
            self.visible_list()
        };
        let c = g.cell_size();
        let y0 = if self.ui.view == View::Search {
            SAFE_STATUS_PX + dp(56, g.u) + dp(46, g.u) + dp(18, g.u)
        } else {
            g.content().y
        };
        let rel_y = y - y0 + self.ui.scroll;
        if rel_y < 0 {
            return;
        }
        let row = rel_y / (c + g.gap);
        let col = (x - g.margin) / (c + g.gap);
        if col < 0 || col >= g.columns as i32 {
            return;
        }
        let idx = (row as usize) * (g.columns as usize) + (col as usize);
        if let Some(p) = list.get(idx) {
            let id = p.id;
            if self.ui.view == View::Select {
                if let Some(pos) = self.ui.selection.iter().position(|&v| v == id) {
                    self.ui.selection.remove(pos);
                } else {
                    self.ui.selection.push(id);
                }
            } else {
                self.ui.cursor = idx;
                self.show(View::Viewer);
            }
        }
    }

    pub fn gesture(&mut self, kind: i32, x: i32, y: i32) {
        let g = self.geo;
        match kind {
            NV_GESTURE_BACK => self.back(),
            NV_GESTURE_HOME => {
                self.ui.view = View::Photos;
                self.ui.scroll = 0;
                self.ui.stack.clear();
            }
            NV_GESTURE_NOTIF => {}
            NV_GESTURE_SCROLL_UP | NV_GESTURE_SCROLL_DOWN => {
                let dir = if kind == NV_GESTURE_SCROLL_UP { 1 } else { -1 };
                let content_h = g.grid_height(self.visible_list().len(), 0);
                let max = g.max_scroll(content_h);
                self.ui.scroll = (self.ui.scroll + dir * g.content().h / 2).clamp(0, max);
            }
            _ => {
                // Vuốt ngang trên mép phải trong Viewer =Back, trái = ảnh trước.
                if self.ui.view == View::Viewer {
                    if x > g.w - 120 {
                        self.gesture(NV_GESTURE_BACK, x, y);
                    } else if x < 120 && self.ui.cursor > 0 {
                        self.ui.cursor -= 1;
                    }
                }
            }
        }
    }

    pub fn render(&mut self, frame: &mut Frame) {
        draw(frame, &self.geo, &self.lib, &self.ui, &mut self.cache);
    }
}

fn now_ms() -> i64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn dock_navigation_and_filter() {
        let dir = std::env::temp_dir().join(format!("nova_gallery_app_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("IMG_1.JPG"), b"x").unwrap();
        let mut app = App::new(dir.to_str());
        assert_eq!(app.ui.view, View::Photos);
        let g = app.geo;
        let tab = g.dock_tab(1);
        app.tap(tab.x + 5, tab.y + 5);
        assert_eq!(app.ui.view, View::Albums);
        let tab = g.dock_tab(0);
        app.tap(tab.x + 5, tab.y + 5);
        assert_eq!(app.ui.view, View::Photos);
        let f = g.filter_button();
        app.tap(f.x + 5, f.y + 5);
        assert_eq!(app.ui.filter_mode, FilterMode::Favorites);
        let _ = fs::remove_dir_all(&dir);
    }
}

/// Chạy vòng lặp trên máy hoặc render một khung hình preview trên host.
pub fn run() -> i32 {
    let root = std::env::var("GALLERY_ROOT").ok();
    let mut app = App::new(root.as_deref());
    if let Ok(v) = std::env::var("GALLERY_VIEW") {
        app.ui.onboarding_done = true;
        app.ui.view = View::from_str(&v);
        if v == "search" {
            app.ui.query = std::env::var("GALLERY_QUERY").unwrap_or_else(|_| "camera".into());
        }
    }
    unsafe {
        if ffi::gal_init() != 0 {
            eprintln!("novagallery: cannot initialize display");
            return 1;
        }
        let mut f = ffi::GalFb::default();
        ffi::gal_fb(&mut f);
        let Some(mut frame) = Frame::from_fb(f) else {
            eprintln!("novagallery: invalid framebuffer mem={:p} {}x{} stride={}", f.mem, f.w, f.h, f.stride);
            return 1;
        };
        app.sync_geo(frame.w, frame.h);
        app.render(&mut frame);
        ffi::gal_present();

        if std::env::var("GALLERY_SHOT").is_ok() {
            // host_shim::nv_present() ghi PPM rồi exit(0).
            return 0;
        }
        let mut tick = 0u32;
        loop {
            ffi::gal_wait(16);
            tick = tick.wrapping_add(1);
            if tick % 30 == 0 {
                // Cờ .lock có thể được thêm/xoá từ ngoài app; cập nhật trực tiếp.
                app.lib.refresh_locks();
            }
            let mut x = 0;
            let mut y = 0;
            let ev = ffi::gal_poll(&mut x, &mut y);
            if ev == NV_EV_TAP {
                app.tap(x, y);
            } else if ev == NV_EV_GESTURE {
                let k = ffi::gal_gesture_kind();
                app.gesture(k, x, y);
            }
            ffi::gal_fb(&mut f);
            if let Some(mut fr) = Frame::from_fb(f) {
                app.sync_geo(fr.w, fr.h);
                app.render(&mut fr);
                ffi::gal_present();
            }
        }
    }
}
