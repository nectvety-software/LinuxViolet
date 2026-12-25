//! Renderer Photon cho framebuffer XRGB8888 qua C bridge.
//!
//! Mọi toạ độ lấy từ `Geometry` (chia sẻ với hit-test trong `app.rs`), mọi
//! chữ đi qua font outline TTF theo cài đặt OS (`gal_text`).

use std::collections::HashMap;

use crate::ffi::{text, text_width, DecodedImage, Frame, ALIGN_CENTER, ALIGN_LEFT, ALIGN_RIGHT};
use crate::layout::{Geometry, Rect};
use crate::library::Library;
use crate::model::{Album, FilterMode, Photo, View};
use crate::theme::*;

pub struct ThumbCache {
    map: HashMap<u64, Option<DecodedImage>>,
    full: Option<(u64, DecodedImage)>,
}

impl ThumbCache {
    pub fn new() -> Self {
        ThumbCache { map: HashMap::new(), full: None }
    }

    pub fn get(&mut self, photo: &Photo) -> Option<&DecodedImage> {
        if self.map.len() > 48 {
            self.map.clear();
        }
        if !self.map.contains_key(&photo.id) {
            self.map.insert(photo.id, DecodedImage::load(&photo.path));
        }
        self.map.get(&photo.id).and_then(|o| o.as_ref())
    }

    pub fn set_full(&mut self, photo: &Photo) -> Option<&DecodedImage> {
        if self.full.as_ref().map(|(id, _)| *id) != Some(photo.id) {
            self.full = None;
            self.full = DecodedImage::load(&photo.path).map(|img| (photo.id, img));
        }
        self.full.as_ref().map(|(_, img)| img)
    }

    pub fn clear(&mut self) {
        self.map.clear();
        self.full = None;
    }
}

#[derive(Clone, Debug)]
pub struct UiState {
    pub view: View,
    pub stack: Vec<View>,
    pub scroll: i32,
    pub filter_mode: FilterMode,
    pub query: String,
    pub cursor: usize,
    pub album_id: String,
    pub selection: Vec<u64>,
    pub toast: String,
    pub toast_until: i64,
    pub onboarding_done: bool,
}

impl Default for UiState {
    fn default() -> Self {
        UiState {
            view: View::Photos,
            stack: Vec::new(),
            scroll: 0,
            filter_mode: FilterMode::All,
            query: String::new(),
            cursor: 0,
            album_id: String::new(),
            selection: Vec::new(),
            toast: String::new(),
            toast_until: 0,
            onboarding_done: true,
        }
    }
}

pub fn draw(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    frame.fill(0, 0, frame.w, frame.h, BG);
    let saved_h = frame.h;
    let clip_content = !matches!(ui.view, View::Onboarding | View::Viewer | View::Video);
    if clip_content {
        frame.h = g.dock_y; // không vẽ ảnh/content đè lên dock hay dải cử chỉ
    }
    match ui.view {
        View::Onboarding => draw_onboarding(frame, g),
        View::Photos | View::Album | View::Select | View::Recycle | View::Settings => {
            draw_header(frame, g, title(ui.view), true);
            match ui.view {
                View::Settings => draw_settings(frame, g, lib),
                View::Recycle => draw_recycle(frame, g, lib, ui),
                _ => draw_grid(frame, g, lib, ui, cache),
            }
        }
        View::Albums => {
            draw_header(frame, g, "Albums", true);
            draw_albums(frame, g, lib, ui, cache);
        }
        View::Collections => {
            draw_header(frame, g, "Collections", true);
            draw_collections(frame, g, lib);
        }
        View::Search => {
            let y = SAFE_STATUS_PX + dp(10, g.u);
            text("Search", frame, g.margin, y, 28 * g.u, INK_TITLE, ALIGN_LEFT, g.w - 2 * g.margin);
            draw_search(frame, g, lib, ui, cache);
        }
        View::Viewer | View::Video => draw_viewer(frame, g, lib, ui, cache),
        View::Editor | View::Stitch => {
            draw_header(frame, g, "Editor", false);
        }
    }
    frame.h = saved_h;
    if clip_content {
        draw_dock(frame, g, ui.view);
    }
    if !ui.toast.is_empty() && now_ms() < ui.toast_until {
        let tw = text_width(&ui.toast, 12 * g.u) + 30 * g.u;
        let r = Rect { x: (g.w - tw) / 2, y: g.dock_y - 48 * g.u, w: tw, h: 38 * g.u };
        frame.round_rect(r.x, r.y, r.w, r.h, 19 * g.u, SURFACE);
        text(&ui.toast, frame, r.x + 15 * g.u, r.y + 9 * g.u, 12 * g.u, INK, ALIGN_LEFT, r.w);
    }
}

fn now_ms() -> i64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as i64)
        .unwrap_or(0)
}

fn title(v: View) -> &'static str {
    match v {
        View::Photos => "Photos",
        View::Album => "Album",
        View::Select => "Select",
        View::Settings => "Settings",
        View::Recycle => "Recycle Bin",
        _ => "Photos",
    }
}

fn draw_header(frame: &mut Frame, g: &Geometry, title: &str, actions: bool) {
    let y = SAFE_STATUS_PX + dp(10, g.u);
    text(title, frame, g.margin, y, 28 * g.u, INK_TITLE, ALIGN_LEFT, g.w - 2 * g.margin - 3 * g.icon_btn);
    if actions {
        draw_filter_icon(frame, g.filter_button());
        draw_settings_icon(frame, g.settings_button());
    }
}

fn draw_dock(frame: &mut Frame, g: &Geometry, current: View) {
    let d = g.dock();
    frame.round_rect(d.x, d.y, d.w, d.h, d.h / 2, 0x342b_26);
    let active = match current {
        View::Albums => Some(1),
        View::Collections => Some(2),
        View::Search => Some(3),
        View::Photos | View::Album | View::Select | View::Viewer | View::Settings | View::Recycle => Some(0),
        _ => None,
    };
    for (i, label) in DOCK_TABS.iter().enumerate() {
        let t = g.dock_tab(i);
        if active == Some(i) {
            frame.round_rect(t.x, t.y, t.w, t.h, t.h / 2, DOCK_ACTIVE);
        }
        text(label, frame, t.x, t.y + t.h / 2 - dp(6, g.u), dp(10, g.u),
             if active == Some(i) { 0xf6d3_ae } else { 0xd3c9_c0 }, ALIGN_CENTER, t.w);
    }
}

/// Biểu tượng hình học tối giản (không phải chữ, không dùng font pixel).
fn draw_filter_icon(frame: &mut Frame, r: Rect) {
    frame.round_rect(r.x, r.y, r.w, r.h, r.h / 2, 0x2b25_22);
    let cx = r.x + r.w / 2;
    for (i, off) in [-7, 0, 7].iter().enumerate() {
        let y = r.y + r.h / 2 + off * r.h / 22;
        frame.fill(cx - r.w / 4, y, r.w / 2, 2, INK);
        frame.circle(cx - r.w / 5 + (i as i32) * r.w / 5, y + 1, 4, ACCENT);
    }
}

fn draw_settings_icon(frame: &mut Frame, r: Rect) {
    frame.round_rect(r.x, r.y, r.w, r.h, r.h / 2, 0x2b25_22);
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    frame.circle(cx, cy, r.h / 4, 0x2b25_22);
    for k in 0..8 {
        let a = k as f32 * std::f32::consts::PI / 4.0;
        let x = cx + (a.cos() * (r.h / 3) as f32) as i32;
        let y = cy + (a.sin() * (r.h / 3) as f32) as i32;
        frame.circle(x, y, 3, INK);
    }
    frame.circle(cx, cy, r.h / 7, INK);
    frame.circle(cx, cy, r.h / 12, 0x2b25_22);
}

fn draw_onboarding(frame: &mut Frame, g: &Geometry) {
    frame.fill(0, 0, frame.w, frame.h, ONB_BG);
    let tile = 110 * g.u;
    let tx = (g.w - tile) / 2;
    let ty = SAFE_STATUS_PX + dp(90, g.u);
    frame.round_rect(tx, ty, tile, tile, 27 * g.u, ONB_CARD);
    frame.circle(tx + tile / 2, ty + tile / 2, tile / 4, ONB_ACCENT);
    text("Welcome to", frame, 0, ty + tile + dp(28, g.u), 12 * g.u, 0xb3d5_e0, ALIGN_CENTER, g.w);
    text("Photon Gallery", frame, 0, ty + tile + dp(48, g.u), 36 * g.u, INK_TITLE, ALIGN_CENTER, g.w);
    text("An open-source gallery to browse, organize, and search your media library.",
         frame, g.margin, ty + tile + dp(112, g.u), 14 * g.u, 0xc7d4_d8, ALIGN_CENTER, g.w - 2 * g.margin);
    let btn = Rect { x: g.margin, y: g.h - SAFE_GESTURE_PX - 70 * g.u, w: g.w - 2 * g.margin, h: 56 * g.u };
    frame.round_rect(btn.x, btn.y, btn.w, btn.h, btn.h / 2, ONB_ACCENT);
    text("Get Started", frame, btn.x, btn.y + btn.h / 2 - 8 * g.u, 17 * g.u, ACCENT_INK, ALIGN_CENTER, btn.w);
}

fn visible_list<'a>(lib: &'a Library, ui: &UiState) -> Vec<&'a Photo> {
    match ui.view {
        View::Album => lib.photos.iter().filter(|p| {
            let par = p.path.parent().unwrap_or(std::path::Path::new("")).to_string_lossy();
            par == ui.album_id
        }).collect(),
        View::Select => lib.visible(crate::model::Filter { mode: ui.filter_mode, sort: crate::model::SortMode::Newest }),
        _ => lib.visible(crate::model::Filter { mode: ui.filter_mode, sort: crate::model::SortMode::Newest }),
    }
}

fn draw_grid(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    let list = visible_list(lib, ui);
    let groups = lib.date_groups(&list);
    let groups_n = if lib.settings.date_headers { groups.len() } else { 0 };
    let content_h = g.grid_height(list.len(), groups_n);
    let max_scroll = g.max_scroll(content_h);
    let scroll = ui.scroll.clamp(0, max_scroll);

    let day_h = dp(30, g.u);
    let mut y_extra = 0i32;
    let mut scroll_left = scroll;
    for (day, items) in &groups {
        let header_h = if lib.settings.date_headers { day_h } else { 0 };
        let rows = (items.len() as i32 + g.columns as i32 - 1) / g.columns as i32;
        let block_h = header_h + rows * (g.cell_size() + g.gap);
        if scroll_left >= block_h {
            scroll_left -= block_h;
            continue;
        }
        let start_y = g.content().y - scroll_left + y_extra;
        if lib.settings.date_headers {
            text(&format_day(*day), frame, g.margin, start_y + day_h / 2 - dp(6, g.u),
                 dp(12, g.u), MUTED, ALIGN_LEFT, g.w);
        }
        for (k, p) in items.iter().enumerate() {
            let row = k as i32 / g.columns as i32;
            let col = k as i32 % g.columns as i32;
            let c = g.cell_size();
            let r = Rect {
                x: g.margin + col * (c + g.gap),
                y: start_y + header_h + row * (c + g.gap),
                w: c, h: c,
            };
            if r.y + r.h < g.content().y || r.y > g.dock_y {
                continue;
            }
            frame.round_rect(r.x, r.y, r.w, r.h, dp(3, g.u), SURFACE_SOFT);
            if let Some(img) = cache.get(p) {
                if p.locked {
                    frame.draw_blurred_cover(img, r, dp(8, g.u));
                    draw_lock_badge(frame, r.x + r.w - dp(22, g.u), r.y + dp(8, g.u), dp(14, g.u));
                } else {
                    frame.draw_cover(img, r);
                }
            }
            if p.kind == crate::model::MediaKind::Video {
                frame.circle(r.x + r.w - dp(16, g.u), r.y + dp(16, g.u), dp(10, g.u), 0x120e_0c);
                frame.fill(r.x + r.w - dp(18, g.u), r.y + dp(11, g.u), dp(3, g.u), dp(10, g.u), INK);
            }
            if lib.is_favorite(p.id) {
                draw_heart(frame, r.x + dp(8, g.u), r.y + r.h - dp(18, g.u), dp(10, g.u), 0xf3a7_c7);
            }
            if ui.view == View::Select {
                let sel = ui.selection.contains(&p.id);
                let cr = dp(10, g.u);
                frame.circle(r.x + r.w - cr - dp(5, g.u), r.y + cr + dp(5, g.u), cr,
                             if sel { 0xf5ca_de } else { 0x4b3e_3b });
            }
        }
        y_extra += block_h;
    }
    if list.is_empty() {
        text("No photos yet", frame, 0, g.content().y + dp(80, g.u), dp(16, g.u), MUTED, ALIGN_CENTER, g.w);
    }
}

/// Chuyển số ngày từ epoch (1970-01-01) sang (năm, tháng, ngày) — thuật toán
/// civil_from_days của Hinnant, không cần thư viện lịch ngoài.
pub fn civil_from_days(z: i64) -> (i64, u32, u32) {
    let z = z + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = (z - era * 146_097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let y = yoe as i64 + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    (if m <= 2 { y + 1 } else { y }, m as u32, d as u32)
}

fn format_day(day: i64) -> String {
    let dow = (day + 4).rem_euclid(7);
    let names = ["Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư", "Thứ năm", "Thứ sáu", "Thứ bảy"];
    let (y, m, d) = civil_from_days(day);
    format!("{} · {:02}/{:02}/{}", names[dow as usize], d, m, y)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn civil_dates() {
        assert_eq!(civil_from_days(0), (1970, 1, 1));
        assert_eq!(civil_from_days(19623), (2023, 9, 23));
        assert!(format_day(20657).contains("2026"));
    }
}

/// Biểu tượng ổ khoá vẽ bằng hình học (không phải font pixel).
fn draw_lock_badge(frame: &mut Frame, x: i32, y: i32, s: i32) {
    frame.round_rect(x, y + s / 2, s, s - s / 2, s / 8, 0x120e_0c);
    // vòng cung cửa khoá
    frame.fill(x + s / 4, y + s / 8, s / 2, s / 3, 0x120e_0c);
    frame.fill(x + s / 3, y + s / 6, s / 3, s / 3, SURFACE);
    frame.circle(x + s / 2, y + s * 3 / 4, s / 10, ACCENT);
}

fn draw_heart(frame: &mut Frame, x: i32, y: i32, r: i32, col: u32) {
    frame.circle(x + r / 2, y + r / 2, r / 2, col);
    frame.circle(x + r * 3 / 2, y + r / 2, r / 2, col);
    frame.fill(x, y + r / 2, r * 2, r, col);
}

fn draw_albums(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    let albums: Vec<Album> = lib.albums();
    let cols = 2;
    let gap = dp(10, g.u);
    let cw = (g.w - 2 * g.margin - gap) / cols;
    let ch = cw * 5 / 4;
    for (i, a) in albums.iter().enumerate() {
        let row = i as i32 / cols;
        let col = i as i32 % cols;
        let x = g.margin + col * (cw + gap);
        let y = g.content().y + dp(8, g.u) + row * (ch + gap + dp(26, g.u)) - ui.scroll;
        if y + ch < g.content().y || y > g.dock_y { continue; }
        frame.round_rect(x, y, cw, ch, dp(17, g.u), SURFACE_SOFT);
        if let Some(pid) = a.ids.first() {
            if let Some(p) = lib.photos.iter().find(|p| p.id == *pid) {
                if let Some(img) = cache.get(p) {
                    frame.draw_cover(img, Rect { x, y, w: cw, h: ch });
                }
            }
        }
        frame.fill(x, y + ch - dp(40, g.u), cw, dp(40, g.u), 0x1a14_10);
        text(&a.name, frame, x + dp(10, g.u), y + ch - dp(30, g.u), dp(13, g.u), INK, ALIGN_LEFT, cw - dp(20, g.u));
        text(&format!("{} items", a.ids.len()), frame, x + dp(10, g.u), y + ch - dp(14, g.u), dp(10, g.u), MUTED, ALIGN_LEFT, cw - dp(20, g.u));
    }
    if albums.is_empty() {
        text("No albums", frame, 0, g.content().y + dp(80, g.u), dp(16, g.u), MUTED, ALIGN_CENTER, g.w);
    }
}

fn draw_collections(frame: &mut Frame, g: &Geometry, lib: &Library) {
    let y0 = g.content().y + dp(12, g.u);
    let rows = [
        ("People", 0usize), // face clustering chưa port, không báo số giả
        ("Places", lib.albums().len()),
        ("Videos", lib.visible(crate::model::Filter { mode: FilterMode::Videos, sort: crate::model::SortMode::Newest }).len()),
        ("Favorites", lib.favorites.len()),
    ];
    for (i, (name, count)) in rows.iter().enumerate() {
        let y = y0 + (i as i32) * dp(64, g.u);
        frame.round_rect(g.margin, y, g.w - 2 * g.margin, dp(54, g.u), dp(14, g.u), SURFACE);
        text(name, frame, g.margin + dp(16, g.u), y + dp(14, g.u), dp(16, g.u), INK, ALIGN_LEFT, g.w - 2 * g.margin);
        text(&format!("{}", count), frame, g.w - g.margin - dp(50, g.u), y + dp(14, g.u), dp(14, g.u), MUTED, ALIGN_RIGHT, dp(40, g.u));
    }
    let uy = y0 + dp(280, g.u);
    text("Utilities & Tools", frame, g.margin, uy, dp(14, g.u), 0xdfa8_63, ALIGN_LEFT, g.w);
    for (i, name) in ["Recycle Bin", "Settings"].iter().enumerate() {
        let y = uy + dp(30, g.u) + (i as i32) * dp(64, g.u);
        frame.round_rect(g.margin, y, g.w - 2 * g.margin, dp(54, g.u), dp(14, g.u), SURFACE);
        text(name, frame, g.margin + dp(16, g.u), y + dp(14, g.u), dp(15, g.u), INK, ALIGN_LEFT, g.w - 2 * g.margin);
    }
}

fn draw_search(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    let q = if ui.query.is_empty() { "Search photos..." } else { &ui.query };
    let bar = Rect { x: g.margin, y: SAFE_STATUS_PX + dp(56, g.u), w: g.w - 2 * g.margin, h: dp(46, g.u) };
    frame.round_rect(bar.x, bar.y, bar.w, bar.h, bar.h / 2, SURFACE);
    text(q, frame, bar.x + dp(18, g.u), bar.y + dp(12, g.u), dp(14, g.u),
         if ui.query.is_empty() { MUTED } else { INK }, ALIGN_LEFT, bar.w - dp(36, g.u));
    let results = lib.search(&ui.query, lib.settings.semantic_search);
    let groups = lib.date_groups(&results);
    let mut y = bar.y + bar.h + dp(18, g.u) - ui.scroll;
    let c = g.cell_size();
    for (_day, items) in groups {
        for (k, p) in items.iter().enumerate() {
            let col = k as i32 % g.columns as i32;
            let row = k as i32 / g.columns as i32;
            let r = Rect {
                x: g.margin + col * (c + g.gap),
                y: y + row * (c + g.gap),
                w: c, h: c,
            };
            if r.y + r.h < bar.y + bar.h || r.y > g.dock_y { continue; }
            frame.round_rect(r.x, r.y, r.w, r.h, dp(3, g.u), SURFACE_SOFT);
            if let Some(img) = cache.get(p) {
                if p.locked {
                    frame.draw_blurred_cover(img, r, dp(8, g.u));
                    draw_lock_badge(frame, r.x + r.w - dp(22, g.u), r.y + dp(8, g.u), dp(14, g.u));
                } else {
                    frame.draw_cover(img, r);
                }
            }
        }
        y += ((items.len() as i32 + g.columns as i32 - 1) / g.columns as i32) * (c + g.gap);
    }
    if results.is_empty() {
        text("No matching photos", frame, 0, bar.y + dp(100, g.u), dp(14, g.u), MUTED, ALIGN_CENTER, g.w);
    }
}

fn draw_viewer(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    let list = visible_list(lib, ui);
    let cur = ui.cursor.min(list.len().saturating_sub(1));
    let Some(p) = list.get(cur) else {
        text("No photo", frame, 0, g.h / 2, dp(16, g.u), MUTED, ALIGN_CENTER, g.w);
        return;
    };
    frame.fill(0, 0, frame.w, frame.h, BG_DEEP);
    if let Some(img) = cache.set_full(p) {
        let r = g.viewer_rect(img.w, img.h);
        if p.locked {
            frame.draw_blurred_cover(img, r, dp(12, g.u));
            let badge = dp(26, g.u);
            draw_lock_badge(frame, g.w / 2 - badge / 2, g.h / 2 - badge, badge);
            text("Locked by passcode", frame, 0, g.h / 2 + dp(18, g.u),
                 dp(13, g.u), INK, ALIGN_CENTER, g.w);
        } else {
            frame.draw_cover(img, r);
        }
    }
    // Thanh trên: Back + tên file + tim.
    let y = SAFE_STATUS_PX + dp(8, g.u);
    let b = Rect { x: g.margin, y, w: g.icon_btn, h: g.icon_btn };
    frame.round_rect(b.x, b.y, b.w, b.h, b.h / 2, 0x2b25_22);
    frame.fill(b.x + b.w / 3, b.y + b.h / 2 - 2 * g.u, b.w / 3, 4 * g.u, INK);
    frame.fill(b.x + b.w / 3, b.y + b.h / 2 - 2 * g.u, 2 * g.u, 2 * g.u, INK);
    frame.fill(b.x + b.w / 3, b.y + b.h / 2 + 2 * g.u, 2 * g.u, 2 * g.u, INK);
    let top_label = if p.locked { "Locked photo" } else { &p.name };
    text(top_label, frame, b.x + b.w + dp(8, g.u), y + dp(12, g.u), dp(12, g.u), INK, ALIGN_LEFT, g.w - 3 * g.icon_btn - 4 * g.margin);
    let fav = Rect { x: g.w - g.margin - g.icon_btn, y, w: g.icon_btn, h: g.icon_btn };
    frame.round_rect(fav.x, fav.y, fav.w, fav.h, fav.h / 2, 0x2b25_22);
    draw_heart(frame, fav.x + fav.w / 2 - dp(7, g.u), fav.y + fav.h / 2 - dp(6, g.u), dp(8, g.u),
               if lib.is_favorite(p.id) { 0xf3a7_c7 } else { MUTED });
    // Thông tin đáy (trên vùng cử chỉ).
    let info = if p.locked {
        "Passcode protected".to_string()
    } else {
        format!("{} · {}", p.name, crate::model::human_size(p.size))
    };
    text(&info, frame, g.margin, g.dock_y - dp(30, g.u), dp(11, g.u), INK, ALIGN_LEFT, g.w - 2 * g.margin);
    text(&format!("{}/{}", cur + 1, list.len()),
         frame, g.margin, g.dock_y - dp(52, g.u), dp(11, g.u), MUTED, ALIGN_LEFT, g.w - 2 * g.margin);
}

fn draw_settings(frame: &mut Frame, g: &Geometry, lib: &Library) {
    let s = &lib.settings;
    text("Library", frame, g.margin, g.content().y + dp(8, g.u), dp(12, g.u), 0xdfa8_63, ALIGN_LEFT, g.w);
    let rows = [
        ("Date headers", s.date_headers),
        ("Haptics", s.haptics),
        ("Confirm delete", s.confirm_delete),
        ("Semantic search", s.semantic_search),
    ];
    for (i, (label, on)) in rows.iter().enumerate() {
        let y = g.content().y + dp(38, g.u) + (i as i32) * dp(62, g.u);
        frame.round_rect(g.margin, y, g.w - 2 * g.margin, dp(54, g.u), dp(14, g.u), SURFACE);
        text(label, frame, g.margin + dp(14, g.u), y + dp(16, g.u), dp(14, g.u), INK, ALIGN_LEFT, g.w - 2 * g.margin - dp(80, g.u));
        let sw = Rect { x: g.w - g.margin - dp(54, g.u), y: y + dp(13, g.u), w: dp(42, g.u), h: dp(28, g.u) };
        frame.round_rect(sw.x, sw.y, sw.w, sw.h, sw.h / 2, if *on { 0x7ba9_b7 } else { 0x4b42_3c });
        frame.circle(sw.x + if *on { sw.w - sw.h / 2 } else { sw.h / 2 }, sw.y + sw.h / 2, sw.h / 2 - dp(2, g.u), INK);
    }
    text(&format!("Columns: {}  ·  Deletion: {}", s.columns, s.deletion),
         frame, g.margin, g.content().y + dp(305, g.u), dp(12, g.u), MUTED, ALIGN_LEFT, g.w - 2 * g.margin);
}

fn draw_recycle(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState) {
    let y0 = g.content().y + dp(10, g.u);
    if lib.recycle.is_empty() {
        text("Recycle bin is empty", frame, 0, y0 + dp(80, g.u), dp(15, g.u), MUTED, ALIGN_CENTER, g.w);
        return;
    }
    for (i, item) in lib.recycle.iter().enumerate() {
        let y = y0 + (i as i32) * dp(66, g.u) - ui.scroll;
        if y + dp(56, g.u) < y0 || y > g.dock_y { continue; }
        frame.round_rect(g.margin, y, g.w - 2 * g.margin, dp(56, g.u), dp(14, g.u), SURFACE);
        text(&item.photo.name, frame, g.margin + dp(14, g.u), y + dp(16, g.u), dp(13, g.u), INK, ALIGN_LEFT, g.w - 2 * g.margin - dp(110, g.u));
        text("Restore", frame, g.w - g.margin - dp(90, g.u), y + dp(16, g.u), dp(13, g.u), ACCENT, ALIGN_RIGHT, dp(80, g.u));
    }
}
