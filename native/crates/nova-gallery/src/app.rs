//! Vòng lặp ứng dụng + điều hướng Photon (dùng chung `Geometry` với renderer).

use std::path::Path;

use crate::editor::{self, CropRatio, EditorState, EditorTool, FilterPreset, Stroke};
use crate::ffi::{self, DecodedImage, Frame, NV_EV_DRAG, NV_EV_DROP, NV_EV_GESTURE, NV_EV_PINCH, NV_EV_TAP,
                 NV_GESTURE_BACK, NV_GESTURE_HOME, NV_GESTURE_NOTIF, NV_GESTURE_SCROLL_DOWN,
                 NV_GESTURE_SCROLL_UP};
use crate::layout::{gutter, Geometry, Rect};
use crate::library::Library;
use crate::model::{FilterMode, Photo, SortMode, View};
use crate::render::{draw, EditedCache, StitchDir, ThumbCache, UiState};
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
        }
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
        if v == View::Viewer {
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
            }
            return;
        }
        if let Some(i) = g.dock_tab_at(x, y) {
            let v = match i { 0 => View::Photos, 1 => View::Albums, 2 => View::Collections, _ => View::Search };
            self.show(v);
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
                let rect = |i: i32| Rect { x: g.margin, y: uy + dp(30, g.u) + i * dp(64, g.u), w: g.w - 2 * g.margin, h: dp(54, g.u) };
                if rect(0).contains(x, y) { self.show(View::Stitch); }
                else if rect(1).contains(x, y) { self.show(View::Recycle); }
                else if rect(2).contains(x, y) { self.show(View::Settings); }
                else if y >= y0 && y < y0 + dp(260, g.u) {
                    match (y - y0) / dp(64, g.u) {
                        2 => { self.ui.filter_mode = FilterMode::Videos; self.show(View::Photos); }
                        3 => { self.ui.filter_mode = FilterMode::Favorites; self.show(View::Photos); }
                        _ => {}
                    }
                }
            }
            View::Search => {
                let bar = Rect { x: g.margin, y: g.status_h + dp(56, g.u), w: g.w - 2 * g.margin, h: dp(46, g.u) };
                if bar.contains(x, y) {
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

        // Nút zoom +/- (góc trên phải của action-bar).
        let zv = dp(34, g.u);
        let zo = Rect { x: g.w - gutter(g.u) - 2 * zv - dp(8, g.u), y: g.action_bar().y - zv - dp(10, g.u), w: zv, h: zv };
        let zi = Rect { x: zo.x + zv + dp(8, g.u), y: zo.y, w: zv, h: zv };
        if zo.contains(x, y) { self.ui.zoom = (self.ui.zoom * 1.4).min(4.0); return; }
        if zi.contains(x, y) { self.ui.zoom = (self.ui.zoom / 1.4).max(1.0); return; }

        // Top bar: back + more.
        let top_y = g.status_h + dp(8, g.u);
        if (Rect { x: gutter(g.u), y: top_y, w: g.icon_btn, h: g.icon_btn }).contains(x, y) {
            self.back(); return;
        }
        if (Rect { x: g.w - gutter(g.u) - g.icon_btn, y: top_y, w: g.icon_btn, h: g.icon_btn }).contains(x, y) {
            self.toast(if locked { "Passcode protected" } else { "Photo options" }); return;
        }

        // Action-bar 5 nút: Share / Favorite / Edit / Info / Delete.
        let ab = g.action_bar();
        if (Rect { x: ab.x, y: ab.y, w: ab.w, h: ab.h }).contains(x, y) {
            match (x - g.action_bar().x) / (g.action_bar().w / 5) {
                0 => self.toast("Share unavailable"),
                1 => {
                    if self.lib.toggle_favorite(pid) { self.toast("Added to favorites"); }
                    else { self.toast("Removed from favorites"); }
                    let _ = self.lib.save_state();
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
                    if self.lib.settings.confirm_delete {
                        self.toast("Delete: tap again to confirm");
                        return;
                    }
                    self.lib.delete(&[pid], self.lib.settings.deletion == "recycle");
                    let _ = self.lib.save_state();
                    self.cache.clear();
                    self.back();
                }
            }
            return;
        }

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
        let list = if self.ui.view == View::Search {
            self.lib.search(&self.ui.query, self.lib.settings.semantic_search)
        } else {
            self.visible_list()
        };
        let c = g.cell_size();
        let y0 = if self.ui.view == View::Search {
            g.status_h + dp(56, g.u) + dp(46, g.u) + dp(18, g.u)
        } else {
            g.content().y
        };
        let rel_y = y - y0 + self.ui.scroll;
        if rel_y < 0 { return; }
        let row = rel_y / (c + g.gap);
        let col = (x - g.margin) / (c + g.gap);
        if col < 0 || col >= g.columns as i32 { return; }
        let idx = (row as usize) * (g.columns as usize) + (col as usize);
        if let Some(p) = list.get(idx) {
            let id = p.id;
            if self.ui.view == View::Select {
                if let Some(pos) = self.ui.selection.iter().position(|&v| v == id) {
                    self.ui.selection.remove(pos);
                } else {
                    self.ui.selection.push(id);
                }
            } else if crate::render::is_blurred(&self.ui, p) {
                self.ui.pin_target = Some(id);
                self.ui.pin_input.clear();
            } else {
                self.ui.cursor = idx;
                self.show(View::Viewer);
            }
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
            let bw2 = g.w - 2 * g.margin - dp(130, u);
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
        let g = self.geo;
        match kind {
            NV_GESTURE_BACK => {
                if self.ui.stack.is_empty() && self.ui.view == View::Photos {
                    // Thoát về Home như app C (shell sẽ vẽ màn hình chính).
                    std::process::exit(0);
                }
                self.back();
            }
            NV_GESTURE_HOME => ffi::suspend_app("home"),
            NV_GESTURE_RECENTS => ffi::suspend_app("recents"),
            NV_GESTURE_NOTIF => ffi::suspend_app("control"),
            NV_GESTURE_SCROLL_UP | NV_GESTURE_SCROLL_DOWN => {
                let dir = if kind == NV_GESTURE_SCROLL_UP { 1 } else { -1 };
                let content_h = g.grid_height(self.visible_list().len(), 0);
                let max = g.max_scroll(content_h);
                self.ui.scroll = (self.ui.scroll + dir * g.content().h / 2).clamp(0, max);
            }
            _ => {
                if self.ui.view == View::Viewer {
                    if x > g.w - 120 { self.gesture(NV_GESTURE_BACK, x, y); }
                    else if x < 120 && self.ui.cursor > 0 { self.ui.cursor -= 1; }
                }
            }
        }
    }

    pub fn render(&mut self, frame: &mut Frame) {
        draw(frame, &self.geo, &self.lib, &self.ui, &mut self.cache, &mut self.edited);
    }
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
        let mut tick = 0u32;
        loop {
            ffi::gal_wait(16);
            tick = tick.wrapping_add(1);
            if tick % 30 == 0 {
                app.lib.refresh_locks();
            }
            let mut x = 0;
            let mut y = 0;
            let ev = ffi::gal_poll(&mut x, &mut y);
            if ev == NV_EV_TAP { app.tap(x, y); }
            else if ev == NV_EV_GESTURE { let k = ffi::gal_gesture_kind(); app.gesture(k, x, y); }
            else if ev == NV_EV_PINCH || ev == NV_EV_DRAG || ev == NV_EV_DROP { app.motion(ev, x, y); }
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
