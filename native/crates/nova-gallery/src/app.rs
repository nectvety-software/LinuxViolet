//! Vòng lặp ứng dụng + điều hướng Photon (dùng chung `Geometry` với renderer).

use std::path::Path;

use crate::editor::{self, CropRatio, EditorState, EditorTool, FilterPreset, Stroke};
use crate::ffi::{self, kb_code, DecodedImage, Frame, NV_EV_DRAG, NV_EV_DROP, NV_EV_GESTURE, NV_EV_KEY,
                 NV_EV_PINCH, NV_EV_TAP, NV_GESTURE_BACK, NV_GESTURE_HOME, NV_GESTURE_NOTIF,
                 NV_GESTURE_PAGE_NEXT, NV_GESTURE_PAGE_PREV, NV_GESTURE_RECENTS,
                 NV_GESTURE_SCROLL_DOWN, NV_GESTURE_SCROLL_UP};
use crate::layout::{gutter, Geometry, Rect};
use crate::library::Library;
use crate::model::{FilterMode, MediaKind, Photo, SortMode, View};
use crate::render::{
    self, draw, kb_top, search_bar, search_clear_rect, search_grid_top, search_view_bottom,
    viewer_play_rect, EditedCache, StitchDir, ThumbCache, UiState,
};
use crate::theme::*;

pub struct App {
    pub lib: Library,
    pub ui: UiState,
    pub cache: ThumbCache,
    pub edited: EditedCache,
    pub geo: Geometry,
    last_tap_ms: i64,
    last_tap_pos: (i32, i32),
    drag_start: Option<(i32, i32)>,
    drawing: bool,
    /// Bấm xoá lần 1 đặt `(photo_id, thởi_điểm_ms)` chờ bấm lần 2 trong 3 s.
    pending_delete: Option<(u64, i64)>,
}

impl App {
    pub fn new(root: Option<&str>) -> Self {
        let mut lib = match root {
            Some(r) => {
                let mut l = Library::default();
                if cfg!(test) {
                    // Cô lập hoàn toàn test khỏi /opt/state/gallery thật trên host.
                    let base = Path::new(r).join(".gallery-test-state");
                    l.state_dir = base.join("state");
                    l.trash_dir = base.join("trash");
                    l.scan_dir(Path::new(r), 0);
                } else {
                    l.scan_dir(Path::new(r), 0);
                }
                l.sort(SortMode::Newest);
                l
            }
            None => Library::scan(),
        };
        if !cfg!(test) {
            lib.load_state();
        }
        let mut ui = UiState::default();
        ui.onboarding_done = lib.photos.len() > 0
            || std::path::Path::new("/opt/state/gallery/oobe_done").exists();
        if !ui.onboarding_done {
            ui.view = View::Onboarding;
        }
        let geo = Geometry::new(1080, 2340, lib.settings.columns);
        App {
            lib, ui,
            cache: ThumbCache::new(),
            edited: EditedCache::new(),
            geo,
            last_tap_ms: 0,
            last_tap_pos: (-999, -999),
            drag_start: None,
            drawing: false,
            pending_delete: None,
        }
    }

    pub fn sync_geo(&mut self, w: i32, h: i32) {
        self.geo = Geometry::new(w, h, self.lib.settings.columns);
    }

    pub fn show(&mut self, v: View) {
        if self.ui.view != v {
            self.ui.stack.push(self.ui.view);
        }
        if v != View::Search {
            self.ui.kb_open = false;
        }
        self.ui.view = v;
        self.ui.scroll = 0;
        if v == View::Viewer || v == View::Video {
            self.ui.zoom = 1.0;
            self.ui.pan_x = 0;
            self.ui.pan_y = 0;
        }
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

    fn push_undo(&mut self) {
        self.ui.undo.push(self.ui.editor.clone());
        if self.ui.undo.len() > 24 { self.ui.undo.remove(0); }
        self.ui.redo.clear();
    }

    pub fn tap(&mut self, x: i32, y: i32) {
        if self.ui.pin_target.is_some() {
            self.pin_tap(x, y);
            return;
        }
        let g = self.geo;
        if self.ui.view == View::Stitch {
            self.stitch_tap(x, y);
            return;
        }
        if self.ui.view == View::Editor {
            self.editor_tap(x, y);
            return;
        }
        if self.ui.view == View::Onboarding {
            let btn = Rect { x: g.margin, y: g.h - SAFE_GESTURE_PX - 70 * g.u, w: g.w - 2 * g.margin, h: 56 * g.u };
            if btn.contains(x, y) {
                self.ui.onboarding_done = true;
                self.ui.view = View::Photos;
                self.cache.clear();
                let dir = std::path::Path::new(crate::library::STATE_DIR);
                let _ = std::fs::create_dir_all(dir);
                let _ = std::fs::write(dir.join("oobe_done"), b"1\n");
            }
            return;
        }
        // Bàn phím OS mở trên màn Search: bắt sự kiện trong vùng phím trước dock.
        if self.ui.view == View::Search && self.ui.kb_open {
            let kt = kb_top();
            if y >= kt - dp(4, g.u) {
                self.search_key_tap(x, y);
                return;
            }
        }
        // Chỉ bắt hit-test dock ở các màn có vẽ dock. Viewer/Video dùng chung toạ
        // độ vùng dưới với dock vô hình nếu kiểm tra mù sẽ nuốt nút Share/Edit/Play/Delete.
        let dock_visible = !matches!(
            self.ui.view,
            View::Onboarding | View::Viewer | View::Video | View::Editor | View::Stitch
        );
        if let Some(i) = if dock_visible { g.dock_tab_at(x, y) } else { None } {
            let v = match i { 0 => View::Photos, 1 => View::Albums, 2 => View::Collections, _ => View::Search };
            self.show(v);
            if v == View::Search {
                self.ui.kb_open = true;
                self.ui.kb_shift = false;
            }
            return;
        }
        if y < g.status_h || y > g.h - SAFE_GESTURE_PX {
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
                    let r = Rect {
                        x: g.margin + (i as i32 % 2) * (cw + gap),
                        y: g.content().y + dp(8, g.u) + (i as i32 / 2) * (ch + gap + dp(26, g.u)) - self.ui.scroll,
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
                let row = |i: i32| Rect { x: g.margin, y: y0 + i * dp(64, g.u), w: g.w - 2 * g.margin, h: dp(54, g.u) };
                let rect = |i: i32| Rect { x: g.margin, y: uy + dp(30, g.u) + i * dp(64, g.u), w: g.w - 2 * g.margin, h: dp(54, g.u) };
                if rect(0).contains(x, y) { self.show(View::Stitch); }
                else if rect(1).contains(x, y) { self.show(View::Recycle); }
                else if rect(2).contains(x, y) { self.show(View::Settings); }
                else if row(1).contains(x, y) { self.show(View::Albums); }
                else if row(2).contains(x, y) {
                    self.ui.filter_mode = FilterMode::Videos;
                    self.show(View::Photos);
                } else if row(3).contains(x, y) {
                    self.ui.filter_mode = FilterMode::Favorites;
                    self.show(View::Photos);
                } else if row(0).contains(x, y) {
                    self.toast("Face grouping is not enabled yet");
                }
            }
            View::Search => {
                let bar = search_bar(&g);
                if bar.contains(x, y) {
                    if !self.ui.query.is_empty() && search_clear_rect(&g).contains(x, y) {
                        self.ui.query.clear();
                        ffi::kb_telex_end(&mut self.ui.kb_telex);
                        self.ui.scroll = 0;
                    } else {
                        self.ui.kb_open = true;
                    }
                    return;
                }
                self.tap_tile(x, y);
            }
            View::Viewer | View::Video => self.viewer_tap(x, y),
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
                let back = Rect { x: gutter(g.u), y: g.status_h + dp(10, g.u), w: g.icon_btn, h: g.icon_btn };
                if back.contains(x, y) { self.back(); return; }
                let rows = ["date_headers", "columns", "haptics", "confirm_delete", "semantic_search"];
                let mut cy = g.content().y + dp(12, g.u) + dp(28, g.u);
                for (i, name) in rows.iter().enumerate() {
                    if i == 2 { cy += dp(28, g.u) + dp(62, g.u); } // section gap
                    let r = Rect { x: g.margin, y: cy, w: g.w - 2 * g.margin, h: dp(54, g.u) };
                    if r.contains(x, y) {
                        match *name {
                            "date_headers" => self.lib.settings.date_headers = !self.lib.settings.date_headers,
                            "columns" => self.lib.settings.columns = if self.lib.settings.columns == 4 { 3 } else { 4 },
                            "haptics" => self.lib.settings.haptics = !self.lib.settings.haptics,
                            "confirm_delete" => self.lib.settings.confirm_delete = !self.lib.settings.confirm_delete,
                            _ => self.lib.settings.semantic_search = !self.lib.settings.semantic_search,
                        }
                        let _ = self.lib.save_state();
                        return;
                    }
                    cy += dp(62, g.u);
                }
            }
            _ => {}
        }
    }

    fn viewer_tap(&mut self, x: i32, y: i32) {
        let g = self.geo;
        let list = self.visible_photos();
        let cur = self.ui.cursor.min(list.len().saturating_sub(1));
        let Some(p) = list.get(cur) else { self.back(); return };
        let pid = p.id;
        let name = p.name.clone();
        let size = crate::model::human_size(p.size);
        let locked = p.locked;

        let is_video = p.kind == MediaKind::Video;
        if is_video {
            let pr = viewer_play_rect(&g);
            if pr.contains(x, y) {
                self.play_current_video();
                return;
            }
        }

        // Nút zoom +/- (góc trên phải của action-bar) — chỉ áp dụng cho ảnh.
        let zv = dp(34, g.u);
        let zo = Rect { x: g.w - gutter(g.u) - 2 * zv - dp(8, g.u), y: g.action_bar().y - zv - dp(10, g.u), w: zv, h: zv };
        let zi = Rect { x: zo.x + zv + dp(8, g.u), y: zo.y, w: zv, h: zv };
        if !is_video && zo.contains(x, y) { self.ui.zoom = (self.ui.zoom * 1.4).min(4.0); return; }
        if !is_video && zi.contains(x, y) { self.ui.zoom = (self.ui.zoom / 1.4).max(1.0); return; }

        // Top bar: back + more.
        let top_y = g.status_h + dp(8, g.u);
        if (Rect { x: gutter(g.u), y: top_y, w: g.icon_btn, h: g.icon_btn }).contains(x, y) {
            self.back(); return;
        }
        if (Rect { x: g.w - gutter(g.u) - g.icon_btn, y: top_y, w: g.icon_btn, h: g.icon_btn }).contains(x, y) {
            self.toast(if locked { "Passcode protected" } else { "Photo options" }); return;
        }

        // Action-bar 5 nút: Share / Favorite / Edit (hoặc Play video) / Info / Delete.
        let ab = g.action_bar();
        if (Rect { x: ab.x, y: ab.y, w: ab.w, h: ab.h }).contains(x, y) {
            let slot = (x - g.action_bar().x) / (g.action_bar().w / 5).max(1);
            if slot != 4 { self.pending_delete = None; }
            match slot {
                0 => self.toast("Share unavailable"),
                1 => {
                    if self.lib.toggle_favorite(pid) { self.toast("Added to favorites"); }
                    else { self.toast("Removed from favorites"); }
                    let _ = self.lib.save_state();
                }
                2 if is_video => {
                    self.play_current_video();
                }
                2 => {
                    if crate::render::is_blurred(&self.ui, p) {
                        self.ui.pin_target = Some(pid);
                        self.ui.pin_input.clear();
                        return;
                    }
                    self.ui.editor = EditorState::default();
                    self.ui.editor_photo_id = pid;
                    self.ui.undo.clear();
                    self.ui.redo.clear();
                    self.show(View::Editor);
                }
                3 => self.toast(format!("{} · {} · {}", name, size, if locked { "locked" } else { "ok" })),
                _ => {
                    let to_recycle = self.lib.settings.deletion == "recycle";
                    if self.lib.settings.confirm_delete {
                        let now = now_ms();
                        let confirmed = matches!(self.pending_delete, Some((id, t)) if id == pid && now - t < 3000);
                        if !confirmed {
                            self.pending_delete = Some((pid, now));
                            let msg = if to_recycle {
                                "Tap Delete again to move to Recycle Bin"
                            } else {
                                "Tap Delete again to delete permanently"
                            };
                            self.toast(msg);
                            return;
                        }
                    }
                    self.pending_delete = None;
                    let trash_dir = self.lib.trash_dir.clone();
                    self.lib.delete_in(&[pid], to_recycle, &trash_dir);
                    let _ = self.lib.save_state();
                    self.cache.clear();
                    self.back();
                }
            }
            return;
        }
        self.pending_delete = None;

        // Double-tap để bật/tắt zoom 2.2x.
        let now = now_ms();
        if now - self.last_tap_ms < 320
            && (x - self.last_tap_pos.0).abs() < dp(40, g.u)
            && (y - self.last_tap_pos.1).abs() < dp(40, g.u)
        {
            self.ui.zoom = if self.ui.zoom > 1.5 { 1.0 } else { 2.2 };
            self.ui.pan_x = 0;
            self.ui.pan_y = 0;
            self.last_tap_ms = 0;
            return;
        }
        self.last_tap_ms = now;
        self.last_tap_pos = (x, y);

        if self.ui.zoom > 1.05 { return; }
        if x < g.w / 3 && self.ui.cursor > 0 { self.ui.cursor -= 1; }
        else if x > g.w * 2 / 3 && self.ui.cursor + 1 < list.len() { self.ui.cursor += 1; }
        else { self.back(); }
    }

    fn editor_tap(&mut self, x: i32, y: i32) {
        let g = self.geo;
        let u = g.u;
        let top_y = g.status_h + dp(6, u);
        if (Rect { x: gutter(u), y: top_y, w: g.icon_btn, h: g.icon_btn }).contains(x, y) {
            self.back(); return;
        }
        let save = Rect { x: g.w - gutter(u) - dp(68, u), y: top_y, w: dp(68, u), h: g.icon_btn };
        if save.contains(x, y) { self.save_editor(); return; }

        let mut rx = save.x - dp(8, u);
        let undo = Rect { x: rx - 2 * g.icon_btn, y: top_y, w: g.icon_btn, h: g.icon_btn };
        let redo = Rect { x: rx - g.icon_btn, y: top_y, w: g.icon_btn, h: g.icon_btn };
        rx -= 2 * g.icon_btn + dp(8, u);
        let flip = Rect { x: rx - 2 * g.icon_btn, y: top_y, w: g.icon_btn, h: g.icon_btn };
        let compare = Rect { x: rx - g.icon_btn, y: top_y, w: g.icon_btn, h: g.icon_btn };

        if undo.contains(x, y) {
            if let Some(prev) = self.ui.undo.pop() {
                self.ui.redo.push(self.ui.editor.clone());
                self.ui.editor = prev;
            }
            return;
        }
        if redo.contains(x, y) {
            if let Some(next) = self.ui.redo.pop() {
                self.ui.undo.push(self.ui.editor.clone());
                self.ui.editor = next;
            }
            return;
        }
        if flip.contains(x, y) {
            self.push_undo();
            self.ui.editor.flip_h = !self.ui.editor.flip_h;
            return;
        }
        if compare.contains(x, y) {
            self.ui.editor.compare = !self.ui.editor.compare;
            return;
        }

        let panel_y = g.h - SAFE_GESTURE_PX - dp(58, u) - dp(104, u);
        if y < panel_y { return; }

        // Contextual row.
        let row_y = panel_y + dp(10, u);
        match self.ui.editor.tool {
            EditorTool::Filters => {
                let fw = (g.w - 2 * g.margin - dp(8, u) * 4) / 5;
                for (i, f) in FilterPreset::ALL.iter().enumerate() {
                    let r = Rect { x: g.margin + i as i32 * (fw + dp(8, u)), y: row_y, w: fw, h: dp(46, u) };
                    if r.contains(x, y) {
                        self.push_undo();
                        self.ui.editor.filter = *f;
                        return;
                    }
                }
            }
            EditorTool::Crop => {
                let cw = (g.w - 2 * g.margin - dp(8, u) * 3) / 4;
                for (i, c) in CropRatio::ALL.iter().enumerate() {
                    let r = Rect { x: g.margin + i as i32 * (cw + dp(8, u)), y: row_y, w: cw, h: dp(46, u) };
                    if r.contains(x, y) {
                        self.push_undo();
                        self.ui.editor.crop = *c;
                        return;
                    }
                }
            }
            EditorTool::Markup => {
                for i in 0..4 {
                    let cx = g.margin + dp(18, u) + i as i32 * dp(52, u);
                    let cy = row_y + dp(23, u);
                    if (x - cx) * (x - cx) + (y - cy) * (y - cy) <= (dp(20, u)).pow(2) {
                        self.ui.editor.brush = i;
                        return;
                    }
                }
                let clr = Rect { x: g.w - g.margin - dp(68, u), y: row_y, w: dp(68, u), h: dp(46, u) };
                if clr.contains(x, y) {
                    self.push_undo();
                    self.ui.editor.strokes.clear();
                    return;
                }
            }
            EditorTool::Adjust => {
                let bx = g.margin + dp(150, u);
                let bw = g.w - 2 * g.margin - dp(210, u);
                let rows = [
                    ("brightness", 60i32, 160i32),
                    ("contrast", 60, 160),
                    ("saturation", 0, 200),
                ];
                for (i, (name, lo, hi)) in rows.iter().enumerate() {
                    let ry = row_y + (i as i32) * dp(38, u);
                    if y >= ry && y < ry + dp(34, u) {
                        let pct = ((x - bx) as f32 / bw as f32).clamp(0.0, 1.0);
                        let val = lo + (pct * (hi - lo) as f32).round() as i32;
                        self.push_undo();
                        match *name {
                            "brightness" => self.ui.editor.brightness = val,
                            "contrast" => self.ui.editor.contrast = val,
                            _ => self.ui.editor.saturation = val,
                        }
                        return;
                    }
                }
            }
        }

        // Tool strip (4 tab).
        let tools_y = g.h - SAFE_GESTURE_PX - dp(58, u);
        if y >= tools_y {
            let tw = (g.w - 2 * g.margin) / 4;
            let idx = (x - g.margin) / tw;
            if idx >= 0 && (idx as usize) < EditorTool::ALL.len() {
                self.ui.editor.tool = EditorTool::ALL[idx as usize];
            }
        }
    }

    fn save_editor(&mut self) {
        let list = self.visible_photos();
        let cur = self.ui.cursor.min(list.len().saturating_sub(1));
        let Some(p) = list.get(cur) else { return };
        let Some(img) = self.cache.get(p) else { return };
        let (rgba, w, h) = editor::render_edited(img, &self.ui.editor);
        let path = Path::new("/opt/storage/Pictures")
            .join(format!("Edited_{}.png", now_ms()));
        if ffi::save_png(&path, &rgba, w, h) {
            self.toast(format!("Saved {}", path.file_name().unwrap().to_string_lossy()));
            self.lib.scan_dir(Path::new("/opt/storage/Pictures"), 0);
            self.lib.sort(SortMode::Newest);
            self.cache.clear();
        } else {
            self.toast("Save failed");
        }
    }

    fn visible_list(&self) -> Vec<&Photo> {
        match self.ui.view {
            View::Album => self.lib.photos.iter().filter(|p| {
                let par = p.path.parent().unwrap_or(Path::new("")).to_string_lossy();
                par == self.ui.album_id
            }).collect(),
            _ => self.lib.visible(crate::model::Filter { mode: self.ui.filter_mode, sort: SortMode::Newest }),
        }
    }

    /// Bản sao sở hữu để các hàm tương tác có thể vay mutably `self.cache`.
    fn visible_photos(&self) -> Vec<Photo> {
        self.visible_list().into_iter().cloned().collect()
    }

    fn tap_tile(&mut self, x: i32, y: i32) {
        let g = self.geo;
        let is_search = self.ui.view == View::Search;
        let list = if is_search {
            self.lib.search(&self.ui.query, self.lib.settings.semantic_search)
        } else {
            self.visible_list()
        };
        let view_top = if is_search { search_grid_top(&g) } else { g.content().y };
        let view_bottom = if is_search { search_view_bottom(&g, &self.ui) } else { g.dock_y };
        if y < view_top || y > view_bottom { return; }

        let groups = self.lib.date_groups(&list);
        let show_headers = !is_search && self.lib.settings.date_headers;
        let (_s, rects) = render::grid_layout(&g, &groups, show_headers, self.ui.scroll, view_top, view_bottom);
        let Some(idx) = rects.iter().position(|r| r.contains(x, y)) else { return };

        let target = list.get(idx).map(|p| (p.id, p.kind, crate::render::is_blurred(&self.ui, p)));
        if let Some((id, kind, blurred)) = target {
            if self.ui.view == View::Select {
                if let Some(pos) = self.ui.selection.iter().position(|&v| v == id) {
                    self.ui.selection.remove(pos);
                } else {
                    self.ui.selection.push(id);
                }
            } else if blurred {
                self.ui.pin_target = Some(id);
                self.ui.pin_input.clear();
            } else {
                self.ui.cursor = idx;
                if kind == MediaKind::Video {
                    self.show(View::Video);
                } else {
                    self.show(View::Viewer);
                }
            }
        }
    }

    fn play_current_video(&mut self) {
        let list = self.visible_photos();
        let cur = self.ui.cursor.min(list.len().saturating_sub(1));
        let Some(p) = list.get(cur) else { return };
        let path = p.path.clone();
        let rc = ffi::play_video(&path);
        if rc < 0 {
            self.toast("Video player unavailable");
        } else {
            // Player chiếm DRM; khung hình của Gallery vẽ lại ngay sau khi nhận lại.
            self.ui.zoom = 1.0;
            self.ui.pan_x = 0;
            self.ui.pan_y = 0;
        }
    }

    fn search_key_tap(&mut self, x: i32, y: i32) {
        let Some((code, ch)) = ffi::kb_hit(self.ui.kb_page, x, y) else { return };
        self.apply_search_key(code, ch);
    }

    fn apply_search_key(&mut self, code: i32, ch: char) {
        match code {
            kb_code::CHAR => {
                if self.ui.kb_vi && ch.is_ascii_alphabetic() {
                    ffi::kb_telex_key(&mut self.ui.kb_telex, &mut self.ui.query, ch);
                } else {
                    let out = if self.ui.kb_shift && ch.is_ascii_lowercase() {
                        ch.to_ascii_uppercase()
                    } else {
                        ch
                    };
                    if self.ui.query.len() < 120 { self.ui.query.push(out); }
                }
                self.ui.scroll = 0;
            }
            kb_code::SPACE => {
                ffi::kb_telex_end(&mut self.ui.kb_telex);
                if self.ui.query.len() < 120 { self.ui.query.push(' '); }
                self.ui.scroll = 0;
            }
            kb_code::BACK => {
                if self.ui.kb_vi && self.ui.kb_telex.active != 0 {
                    ffi::kb_telex_backspace(&mut self.ui.kb_telex, &mut self.ui.query);
                } else {
                    self.ui.query.pop();
                    ffi::kb_telex_end(&mut self.ui.kb_telex);
                }
                self.ui.scroll = 0;
            }
            kb_code::SHIFT => {
                if self.ui.kb_page != 0 {
                    // Hàng số dùng vị trí phím Shift cho nút "ABC".
                    self.ui.kb_page = 0;
                    self.ui.kb_shift = false;
                } else {
                    self.ui.kb_shift = !self.ui.kb_shift;
                }
            }
            kb_code::PAGE => {
                self.ui.kb_page = 1 - self.ui.kb_page;
                self.ui.kb_shift = false;
            }
            kb_code::LANG | kb_code::GLOBE => {
                self.ui.kb_vi = !self.ui.kb_vi;
                if !self.ui.kb_vi { ffi::kb_telex_end(&mut self.ui.kb_telex); }
            }
            kb_code::ENTER => {
                ffi::kb_telex_end(&mut self.ui.kb_telex);
                self.ui.kb_open = false;
            }
            _ => {}
        }
    }

    /// Phím cứng / bàn phím rờ ngoài: `code` là Linux input keycode (`ev.code`).
    pub fn handle_key(&mut self, code: i32) {
        if self.ui.pin_target.is_some() {
            if code == 14 {
                self.ui.pin_input.pop();
            } else if code == 1 {
                self.ui.pin_target = None;
                self.ui.pin_input.clear();
            }
            return;
        }
        match self.ui.view {
            View::Search => match code {
                14 => self.apply_search_key(kb_code::BACK, '\0'),     // KEY_BACKSPACE
                28 => self.apply_search_key(kb_code::ENTER, '\0'),     // KEY_ENTER
                1 => {                                                // KEY_ESC
                    if self.ui.kb_open { self.ui.kb_open = false; } else { self.back(); }
                }
                57 => self.apply_search_key(kb_code::SPACE, ' '),      // KEY_SPACE
                _ => {
                    if let Some(c) = evdev_char(code) {
                        self.apply_search_key(kb_code::CHAR, c);
                    }
                }
            },
            View::Viewer | View::Video => match code {
                105 => self.step_cursor(-1),                          // KEY_LEFT
                106 => self.step_cursor(1),                           // KEY_RIGHT
                1 => self.back(),                                     // KEY_ESC
                _ => {}
            },
            _ => {
                if code == 1 { self.back(); }
            }
        }
    }

    fn step_cursor(&mut self, delta: isize) {
        let len = self.visible_list().len();
        if len == 0 { return; }
        let cur = self.ui.cursor.min(len - 1) as isize;
        let next = (cur + delta).rem_euclid(len as isize) as usize;
        self.ui.cursor = next;
        if self.ui.view == View::Video {
            let first_kind = self.visible_list().get(next).map(|p| p.kind);
            if first_kind != Some(MediaKind::Video) { self.ui.view = View::Viewer; }
        }
    }

    fn pin_tap(&mut self, x: i32, y: i32) {
        let g = self.geo;
        let u = g.u;
        let need = crate::sha256::os_pin_len();
        let bw = dp(74, u);
        let bh = dp(74, u);
        let gx = dp(14, u);
        let gy = dp(14, u);
        let gx0 = (g.w - (3 * bw + 2 * gx)) / 2;
        let gy0 = g.status_h + dp(230, u);
        let labels = ["1", "2", "3", "4", "5", "6", "7", "8", "9", "C", "0", "<"];
        for (i, lab) in labels.iter().enumerate() {
            let r = Rect { x: gx0 + (i % 3) as i32 * (bw + gx), y: gy0 + (i / 3) as i32 * (bh + gy), w: bw, h: bh };
            if !r.contains(x, y) { continue; }
            match *lab {
                "<" => { self.ui.pin_input.pop(); }
                "C" => { self.ui.pin_input.clear(); }
                d => {
                    if self.ui.pin_input.len() < need {
                        self.ui.pin_input.push_str(d);
                    }
                    if self.ui.pin_input.len() == need {
                        let pin = self.ui.pin_input.clone();
                        let ok = match crate::sha256::os_pin_hash() {
                            Some(hash) => crate::sha256::sha256_hex(&pin) == hash,
                            None => true, // chưa đặt mật mã máy: cho mở trong phiên
                        };
                        if ok {
                            if let Some(id) = self.ui.pin_target {
                                if !self.ui.unlocked.contains(&id) { self.ui.unlocked.push(id); }
                            }
                            self.ui.pin_target = None;
                            self.ui.pin_input.clear();
                            self.toast("Photo unlocked");
                        } else {
                            self.ui.pin_input.clear();
                            self.toast("Incorrect passcode");
                        }
                    }
                }
            }
            return;
        }
        let cancel = Rect { x: gx0, y: gy0 + 4 * (bh + gy) + dp(18, u),
                            w: 3 * bw + 2 * gx, h: dp(46, u) };
        if cancel.contains(x, y) {
            self.ui.pin_target = None;
            self.ui.pin_input.clear();
        }
    }

    fn stitch_tap(&mut self, x: i32, y: i32) {
        let g = self.geo;
        let u = g.u;
        let y0 = g.status_h + dp(70, u);
        let st = &mut self.ui.stitch;
        if (Rect { x: gutter(u), y: g.status_h + dp(10, u), w: g.icon_btn, h: g.icon_btn }).contains(x, y) {
            self.back(); return;
        }
        let cy = y0 + dp(330, u) + dp(48, u);
        let bw = (g.w - 2 * g.margin - dp(10, u)) / 2;
        if y >= cy && y < cy + dp(44, u) {
            st.dir = if x < g.margin + bw { StitchDir::Horizontal } else { StitchDir::Vertical };
            return;
        }
        let gy = cy + dp(60, u);
        if y >= gy && y < gy + dp(36, u) {
            let bx = g.margin + dp(60, u);
            st.gap = (((x - bx).max(0) / dp(4, u)).min(24)).max(0);
            return;
        }
        let sy = gy + dp(52, u);
        if y >= sy && y < sy + dp(36, u) {
            let i = (x - g.margin) / (dp(36, u) + dp(12, u));
            if i >= 0 && (i as usize) < crate::stitch::BACKGROUNDS.len() {
                st.bg = crate::stitch::BACKGROUNDS[i as usize];
            }
            return;
        }
        let py = sy + dp(58, u);
        let tw = (g.w - 2 * g.margin - 3 * dp(8, u)) / 4;
        if y >= py && y < g.h - SAFE_GESTURE_PX {
            let col = (x - g.margin) / (tw + dp(8, u));
            let row = (y - py) / (tw + dp(8, u));
            if col >= 0 && col < 4 && row >= 0 {
                let idx = (row as usize) * 4 + col as usize;
                let photos: Vec<u64> = self.lib.photos.iter().take(8).map(|p| p.id).collect();
                if let Some(&id) = photos.get(idx) {
                    if let Some(pos) = st.ids.iter().position(|&v| v == id) { st.ids.remove(pos); }
                    else { st.ids.push(id); }
                    if st.ids.len() > 4 { st.ids.remove(0); }
                }
                return;
            }
        }
        let ex = Rect { x: g.w - g.margin - dp(100, u), y: g.h - SAFE_GESTURE_PX - dp(54, u),
                        w: dp(100, u), h: dp(44, u) };
        if ex.contains(x, y) {
            self.save_stitch();
        }
    }

    fn save_stitch(&mut self) {
        let ids = self.ui.stitch.ids.clone();
        if ids.len() < 2 { self.toast("Pick at least 2 photos"); return; }
        let st = self.ui.stitch.clone();
        let photos: Vec<Photo> = self.lib.photos.iter().filter(|p| ids.contains(&p.id)).cloned().collect();
        let imgs: Vec<DecodedImage> = photos.iter().filter_map(|p| DecodedImage::load(&p.path)).collect();
        let refs: Vec<&DecodedImage> = imgs.iter().collect();
        let cell = if st.dir == StitchDir::Horizontal { dp(330, self.geo.u) } else { self.geo.w - 2 * self.geo.margin };
        let Some((rgba, w, h)) = crate::stitch::compose(&refs, st.dir, st.gap * self.geo.u, st.bg, cell) else {
            self.toast("Stitch failed"); return;
        };
        let path = Path::new("/opt/storage/Pictures").join(format!("Stitch_{}.png", now_ms()));
        if ffi::save_png(&path, &rgba, w, h) {
            self.toast("Stitch exported");
            self.lib.scan_dir(Path::new("/opt/storage/Pictures"), 0);
            self.lib.sort(SortMode::Newest);
            self.cache.clear();
        } else {
            self.toast("Export failed");
        }
    }

    /// Nhận sự kiện kéo/zoom từ nv_poll (pinch, pan, vẽ).
    pub fn motion(&mut self, ev: i32, x: i32, y: i32) {
        let g = self.geo;
        if ev == NV_EV_PINCH {
            let base = unsafe { ffi::nv_pinch_base_dist2() };
            let dist = unsafe { ffi::nv_pinch_dist2() };
            if base > 0 && dist > 0 {
                let z = (dist as f32 / base as f32).sqrt().clamp(1.0, 4.0);
                self.ui.zoom = z;
                if z <= 1.01 { self.ui.pan_x = 0; self.ui.pan_y = 0; }
            }
            return;
        }
        if self.ui.view == View::Editor && self.ui.editor.tool == EditorTool::Markup {
            if ev == NV_EV_DRAG {
                let list = self.visible_photos();
                let Some(p) = list.get(self.ui.cursor.min(list.len().saturating_sub(1))) else { return };
                let Some(img) = self.cache.get(p) else { return };
                let (_, ew, eh) = editor::render_edited(img, &self.ui.editor);
                let stage = Rect { x: dp(10, self.geo.u), y: g.status_h + dp(6, self.geo.u) + self.geo.icon_btn + dp(10, self.geo.u),
                                   w: self.geo.w - dp(20, self.geo.u),
                                   h: self.geo.h - SAFE_GESTURE_PX - dp(58, self.geo.u) - dp(104, self.geo.u)
                                       - g.status_h - dp(6, self.geo.u) - self.geo.icon_btn - dp(24, self.geo.u) };
                let fit = fit_rect(ew, eh, stage);
                if !fit.contains(x, y) { return; }
                let nx = ((x - fit.x) as i64 * 1000 / fit.w.max(1) as i64).clamp(0, 1000) as i32;
                let ny = ((y - fit.y) as i64 * 1000 / fit.h.max(1) as i64).clamp(0, 1000) as i32;
                if !self.drawing {
                    self.push_undo();
                    self.ui.editor.strokes.push(Stroke {
                        color: self.ui.editor.brush_color(),
                        width: dp(5, self.geo.u),
                        points: Vec::new(),
                    });
                    self.drawing = true;
                }
                if let Some(s) = self.ui.editor.strokes.last_mut() {
                    s.points.push((nx, ny));
                }
            } else if ev == NV_EV_DROP {
                self.drawing = false;
            }
            return;
        }
        if self.ui.view == View::Viewer && self.ui.zoom > 1.05 && ev == NV_EV_DRAG {
            if let Some((sx, sy)) = self.drag_start {
                self.ui.pan_x += x - sx;
                self.ui.pan_y += y - sy;
            }
            self.drag_start = Some((x, y));
        } else if ev == NV_EV_DROP {
            self.drag_start = None;
            self.drawing = false;
        }
    }

    pub fn gesture(&mut self, kind: i32, x: i32, y: i32) {
        let _ = (x, y);
        let g = self.geo;
        match kind {
            NV_GESTURE_BACK => {
                if self.ui.pin_target.is_some() {
                    self.ui.pin_target = None;
                    self.ui.pin_input.clear();
                    return;
                }
                if self.ui.view == View::Search && self.ui.kb_open {
                    ffi::kb_telex_end(&mut self.ui.kb_telex);
                    self.ui.kb_open = false;
                    return;
                }
                if self.ui.stack.is_empty() && self.ui.view == View::Photos {
                    // Thoát về Home như app C (shell sẽ vẽ màn hình chính).
                    std::process::exit(0);
                }
                self.back();
            }
            NV_GESTURE_HOME => ffi::suspend_app("home"),
            NV_GESTURE_RECENTS => ffi::suspend_app("recents"),
            NV_GESTURE_NOTIF => ffi::suspend_app("control"),
            NV_GESTURE_PAGE_NEXT | NV_GESTURE_PAGE_PREV => {
                if matches!(self.ui.view, View::Viewer | View::Video) {
                    self.step_cursor(if kind == NV_GESTURE_PAGE_NEXT { 1 } else { -1 });
                }
            }
            NV_GESTURE_SCROLL_UP | NV_GESTURE_SCROLL_DOWN => {
                let dir = if kind == NV_GESTURE_SCROLL_UP { 1 } else { -1 };
                let step = g.content().h / 2;
                if self.ui.view == View::Search {
                    let list = self.lib.search(&self.ui.query, self.lib.settings.semantic_search);
                    let groups = self.lib.date_groups(&list);
                    let vt = search_grid_top(&g);
                    let vb = search_view_bottom(&g, &self.ui);
                    let (_, rects) = render::grid_layout(&g, &groups, false, 0, vt, vb);
                    let last_bottom = rects.last().map(|r| r.y + r.h).unwrap_or(vt);
                    let content_h = (last_bottom - vt).max(0) + dp(48, g.u);
                    let max = (content_h - (vb - vt).max(0)).max(0);
                    self.ui.scroll = (self.ui.scroll + dir * step).clamp(0, max);
                } else {
                    let content_h = g.grid_height(self.visible_list().len(), 0);
                    let max = g.max_scroll(content_h);
                    self.ui.scroll = (self.ui.scroll + dir * step).clamp(0, max);
                }
            }
            _ => {}
        }
    }

    pub fn render(&mut self, frame: &mut Frame) {
        draw(frame, &self.geo, &self.lib, &self.ui, &mut self.cache, &mut self.edited);
    }
}

/// Ánh xạ Linux input keycode bàn phím QWERTY (evdev) sang ký tự ASCII thường.
fn evdev_char(code: i32) -> Option<char> {
    const ROW_Q: &[u8] = b"qwertyuiop";
    const ROW_A: &[u8] = b"asdfghjkl";
    const ROW_Z: &[u8] = b"zxcvbnm";
    const DIGITS: &[u8] = b"1234567890";
    let ch = match code {
        2..=11 => DIGITS.get((code - 2) as usize),
        16..=25 => ROW_Q.get((code - 16) as usize),
        30..=38 => ROW_A.get((code - 30) as usize),
        44..=50 => ROW_Z.get((code - 44) as usize),
        _ => None,
    };
    ch.map(|&c| c as char)
}

fn fit_rect(img_w: i32, img_h: i32, stage: Rect) -> Rect {
    let scale = (stage.w as f32 / img_w.max(1) as f32).min(stage.h as f32 / img_h.max(1) as f32);
    let w = (img_w as f32 * scale) as i32;
    let h = (img_h as f32 * scale) as i32;
    Rect { x: stage.x + (stage.w - w) / 2, y: stage.y + (stage.h - h) / 2, w, h }
}

fn now_ms() -> i64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or(0)
}

/// Chạy vòng lặp trên máy hoặc render một khung hình preview trên host.
/// Saves the live framebuffer as PNG when /opt/state/debug/gal_shot exists,
/// so the device rendering can be inspected without a debugger. The trigger
/// file is consumed once.
fn debug_shot(frame: &Frame) {
    let trigger = std::path::Path::new("/opt/state/debug/gal_shot");
    if !trigger.exists() {
        return;
    }
    let _ = std::fs::remove_file(trigger);
    let w = frame.w as usize;
    let h = frame.h as usize;
    let stride = frame.stride as usize;
    let mut rgba = Vec::with_capacity(w * h * 4);
    for y in 0..h {
        let row = y * stride;
        for x in 0..w {
            let v = frame.px[row + x];
            rgba.push((v >> 16) as u8);
            rgba.push((v >> 8) as u8);
            rgba.push(v as u8);
            rgba.push(0xff);
        }
    }
    let _ = ffi::save_png(std::path::Path::new("/opt/state/gal-shot.png"), &rgba,
                          frame.w, frame.h);
}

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
    if let Ok(f) = std::env::var("GALLERY_FILTER") {
        app.ui.editor.filter = match f.as_str() {
            "vivid" => FilterPreset::Vivid,
            "warm" => FilterPreset::Warm,
            "cool" => FilterPreset::Cool,
            "bw" => FilterPreset::Bw,
            _ => FilterPreset::Original,
        };
    }
    if let Ok(z) = std::env::var("GALLERY_ZOOM") {
        app.ui.zoom = z.parse::<f32>().unwrap_or(1.0).clamp(1.0f32, 4.0f32);
    }
    if std::env::var("GALLERY_KB").is_ok() {
        app.ui.kb_open = true;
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
            return 0;
        }
        let mut last_lock_ms = now_ms();
        let mut last_toast_shown = false;
        loop {
            ffi::gal_wait(25);
            let mut dirty = false;
            // Xử lý gộp các sự kiện đang chờ rồi chỉ vẽ/flip một lần.
            for _ in 0..8 {
                let mut x = 0;
                let mut y = 0;
                let ev = ffi::gal_poll(&mut x, &mut y);
                if ev == 0 { break; }
                match ev {
                    NV_EV_TAP => app.tap(x, y),
                    NV_EV_GESTURE => { let k = ffi::gal_gesture_kind(); app.gesture(k, x, y); }
                    NV_EV_PINCH | NV_EV_DRAG | NV_EV_DROP => app.motion(ev, x, y),
                    NV_EV_KEY => app.handle_key(x),
                    _ => {}
                }
                dirty = true;
            }
            let now = now_ms();
            if now - last_lock_ms >= 500 {
                last_lock_ms = now;
                let before: Vec<bool> = app.lib.photos.iter().map(|p| p.locked).collect();
                app.lib.refresh_locks();
                let after: Vec<bool> = app.lib.photos.iter().map(|p| p.locked).collect();
                if before != after { dirty = true; }
            }
            let toast_shown = !app.ui.toast.is_empty() && now < app.ui.toast_until;
            if toast_shown != last_toast_shown || toast_shown {
                dirty = true;
            }
            last_toast_shown = toast_shown;
            if std::path::Path::new("/opt/state/debug/gal_shot").exists() {
                dirty = true;
            }

            if dirty {
                ffi::gal_fb(&mut f);
                if let Some(mut fr) = Frame::from_fb(f) {
                    app.sync_geo(fr.w, fr.h);
                    app.render(&mut fr);
                    ffi::gal_present();
                    debug_shot(&fr);
                }
            }
        }
    }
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

    #[test]
    fn search_keyboard_typing_clear_and_back() {
        let dir = std::env::temp_dir().join(format!("nova_gallery_search_kb_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("camera_cat.jpg"), b"x").unwrap();
        fs::write(dir.join("beach_sunset.jpg"), b"x").unwrap();

        let mut app = App::new(dir.to_str());
        app.ui.onboarding_done = true;
        app.ui.view = View::Photos;
        let g = app.geo;
        let tab = g.dock_tab(3);
        app.tap(tab.x + 5, tab.y + 5);
        assert_eq!(app.ui.view, View::Search);
        assert!(app.ui.kb_open, "entering Search via dock opens the OS keyboard");

        for ch in ['c', 'a', 't'] {
            app.apply_search_key(kb_code::CHAR, ch);
        }
        assert_eq!(app.ui.query, "cat");
        assert_eq!(app.lib.search(&app.ui.query, true).len(), 1);
        app.apply_search_key(kb_code::BACK, '\0');
        assert_eq!(app.ui.query, "ca");

        // Bấm nút Clear trên thanh tìm kiếm không bị bàn phím nuốt sự kiện.
        let cr = search_clear_rect(&app.geo);
        app.tap(cr.x + cr.w / 2, cr.y + cr.h / 2);
        assert!(app.ui.query.is_empty(), "Clear button empties query while keyboard open");
        assert!(app.ui.kb_open);

        // Cử chỉ Back đóng bàn phím trước, không pop màn hình.
        app.gesture(NV_GESTURE_BACK, 10, 10);
        assert!(!app.ui.kb_open);
        assert_eq!(app.ui.view, View::Search);

        // Bấm vào thanh tìm kiếm mở lại bàn phím (không chèn chuỗi mẫu cứng).
        let bar = search_bar(&app.geo);
        app.tap(bar.x + 20, bar.y + bar.h / 2);
        assert!(app.ui.kb_open);
        assert!(app.ui.query.is_empty());

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn viewer_delete_double_tap_confirm_moves_file() {
        let dir = std::env::temp_dir().join(format!("nova_gallery_del_conf_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let p1 = dir.join("IMG_100.jpg");
        let p2 = dir.join("IMG_101.jpg");
        fs::write(&p1, b"aaaa").unwrap();
        fs::write(&p2, b"bbbb").unwrap();

        let mut app = App::new(dir.to_str());
        app.lib.trash_dir = dir.join(".gallery-test-state/trash");
        app.ui.onboarding_done = true;
        app.ui.view = View::Photos;
        app.lib.sort(SortMode::Newest);
        app.ui.cursor = 0;
        app.show(View::Viewer);
        let target = app.visible_photos()[0].path.clone();

        let ab = app.geo.action_bar();
        let tx = ab.x + 4 * (ab.w / 5) + ab.w / 10;
        let ty = ab.y + ab.h / 2;

        app.tap(tx, ty);
        assert!(target.exists(), "first Delete tap only asks confirmation");
        assert_eq!(app.lib.photos.len(), 2);

        app.tap(tx, ty);
        assert!(!target.exists(), "second Delete tap moves file out of library");
        assert_eq!(app.lib.photos.len(), 1);
        assert_eq!(app.lib.recycle.len(), 1);
        assert_eq!(app.ui.view, View::Photos);

        // Khôi phục từ thùng rác hoạt động trên tệp thật.
        let key = app.lib.recycle[0].key.clone();
        assert!(app.lib.restore_recycle(&key).is_some());
        assert!(target.exists());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn evdev_keymap_basic() {
        assert_eq!(evdev_char(16), Some('q'));
        assert_eq!(evdev_char(30), Some('a'));
        assert_eq!(evdev_char(44), Some('z'));
        assert_eq!(evdev_char(2), Some('1'));
        assert_eq!(evdev_char(11), Some('0'));
        assert_eq!(evdev_char(999), None);
    }
}
