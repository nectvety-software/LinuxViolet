//! Renderer Photon cho framebuffer XRGB8888 qua C bridge.
//!
//! Mọi toạ độ lấy từ `Geometry` (chia sẻ với hit-test trong `app.rs`), mọi
//! chữ đi qua font outline TTF theo cài đặt OS (`gal_text`).

use std::collections::HashMap;

use crate::editor::{self, EditorState};
use crate::ffi::{text, text_width, DecodedImage, Frame, ALIGN_CENTER, ALIGN_LEFT, ALIGN_RIGHT};
use crate::layout::{gutter, Geometry, Rect};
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
    /// Viewer zoom (1.0..4.0) và độ dịch khi phóng to.
    pub zoom: f32,
    pub pan_x: i32,
    pub pan_y: i32,
    /// Trạng thái Editor (filter, chỉnh màu, cắt, vẽ).
    pub editor: EditorState,
    pub editor_photo_id: u64,
    /// Lưu các snapshot để Undo/Redo.
    pub undo: Vec<EditorState>,
    pub redo: Vec<EditorState>,
    /// Mở khoá ảnh `.lock` trong phiên bằng PIN của OS.
    pub pin_target: Option<u64>,
    pub pin_input: String,
    pub unlocked: Vec<u64>,
    /// Trạng thái Stitch / Collage.
    pub stitch: StitchState,
    /// Bàn phím OS cho màn Search (`nova-kb.c`).
    pub kb_open: bool,
    pub kb_shift: bool,
    pub kb_vi: bool,
    pub kb_page: i32,
    pub kb_telex: crate::ffi::KbTelex,
}

pub use crate::stitch::StitchDir;

#[derive(Clone, Debug)]
pub struct StitchState {
    pub ids: Vec<u64>,
    pub dir: StitchDir,
    pub gap: i32, // dp
    pub bg: u32,
}

impl Default for StitchState {
    fn default() -> Self {
        StitchState {
            ids: Vec::new(),
            dir: StitchDir::Horizontal,
            gap: 4,
            bg: 0x171b_10,
        }
    }
}

pub fn is_blurred(ui: &UiState, p: &Photo) -> bool {
    p.locked && !ui.unlocked.contains(&p.id)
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
            zoom: 1.0,
            pan_x: 0,
            pan_y: 0,
            editor: EditorState::default(),
            editor_photo_id: 0,
            undo: Vec::new(),
            redo: Vec::new(),
            pin_target: None,
            pin_input: String::new(),
            unlocked: Vec::new(),
            stitch: StitchState::default(),
            kb_open: false,
            kb_shift: false,
            kb_vi: true,
            kb_page: 0,
            kb_telex: crate::ffi::KbTelex::default(),
        }
    }
}

/// Cache ảnh đã qua pipeline chỉnh sửa (tránh tính lại mỗi khung hình).
pub struct EditedCache {
    key: Option<(u64, EditorState)>,
    rgba: Vec<u8>,
    w: i32,
    h: i32,
}

impl EditedCache {
    pub fn new() -> Self {
        EditedCache { key: None, rgba: Vec::new(), w: 0, h: 0 }
    }

    pub fn get(&mut self, photo_id: u64, src: &DecodedImage, ed: &EditorState) -> (&[u8], i32, i32) {
        let key = Some((photo_id, ed.clone()));
        if self.key != key {
            let (rgba, w, h) = editor::render_edited(src, ed);
            self.key = key;
            self.rgba = rgba;
            self.w = w;
            self.h = h;
        }
        (&self.rgba, self.w, self.h)
    }

    pub fn bytes(&self) -> &[u8] { &self.rgba }
    pub fn dims(&self) -> (i32, i32) { (self.w, self.h) }
}

pub fn draw(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState,
            cache: &mut ThumbCache, edited: &mut EditedCache) {
    frame.fill(0, 0, frame.w, frame.h, BG);
    crate::ffi::draw_statusbar();
    let saved_h = frame.h;
    let kb_active = ui.view == View::Search && ui.kb_open;
    let clip_content = !matches!(ui.view, View::Onboarding | View::Viewer | View::Video | View::Editor);
    if clip_content {
        // Không vẽ ảnh/content đè lên dock, bàn phím hay dải cử chỉ.
        frame.h = if kb_active { kb_top().max(g.status_h) } else { g.dock_y };
    }
    match ui.view {
        View::Onboarding => draw_onboarding(frame, g),
        View::Photos | View::Album | View::Select | View::Recycle | View::Settings => {
            match ui.view {
                View::Settings => draw_settings(frame, g, lib),
                View::Recycle => {
                    draw_header(frame, g, title(ui.view), true);
                    draw_recycle(frame, g, lib, ui);
                }
                _ => {
                    draw_header(frame, g, title(ui.view), true);
                    draw_grid(frame, g, lib, ui, cache);
                }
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
            let y = g.status_h + dp(10, g.u);
            text("Search", frame, g.margin, y, 22 * g.u, INK_TITLE, ALIGN_LEFT, g.w - 2 * g.margin);
            draw_search(frame, g, lib, ui, cache);
        }
        View::Viewer | View::Video => draw_viewer(frame, g, lib, ui, cache),
        View::Editor => draw_editor(frame, g, lib, ui, cache, edited),
        View::Stitch => {
            draw_header(frame, g, "Stitch", false);
            draw_stitch(frame, g, lib, ui, cache);
        }
    }
    frame.h = saved_h;
    if clip_content && ui.view != View::Stitch && !kb_active {
        draw_dock(frame, g, ui.view);
    }
    if kb_active {
        crate::ffi::kb_draw(ui.kb_page, ui.kb_shift, ui.kb_vi);
    }
    if ui.pin_target.is_some() {
        draw_pin_overlay(frame, g, ui);
        crate::ffi::draw_statusbar();
    }
    if !ui.toast.is_empty() && now_ms() < ui.toast_until {
        let tw = text_width(&ui.toast, 12 * g.u) + 30 * g.u;
        let r = Rect { x: (g.w - tw) / 2, y: g.action_bar().y - 48 * g.u, w: tw, h: 38 * g.u };
        frame.round_rect(r.x, r.y, r.w, r.h, 19 * g.u, SURFACE);
        text(&ui.toast, frame, r.x + 15 * g.u, r.y + 9 * g.u, 12 * g.u, INK, ALIGN_LEFT, r.w);
    }
}

fn clamp_range(v: i32, lo: i32, hi: i32) -> i32 {
    if lo > hi { (lo + hi) / 2 } else { v.clamp(lo, hi) }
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
    let y = g.status_h + dp(10, g.u);
    text(title, frame, g.margin, y, 22 * g.u, INK_TITLE, ALIGN_LEFT, g.w - 2 * g.margin - 3 * g.icon_btn);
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
    let ty = g.status_h + dp(90, g.u);
    frame.round_rect(tx, ty, tile, tile, 27 * g.u, ONB_CARD);
    frame.circle(tx + tile / 2, ty + tile / 2, tile / 4, ONB_ACCENT);
    text("Welcome to", frame, 0, ty + tile + dp(28, g.u), 12 * g.u, 0xb3d5_e0, ALIGN_CENTER, g.w);
    text("Photon Gallery", frame, 0, ty + tile + dp(48, g.u), 28 * g.u, INK_TITLE, ALIGN_CENTER, g.w);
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

pub fn search_bar(g: &Geometry) -> Rect {
    Rect { x: g.margin, y: g.status_h + dp(56, g.u), w: g.w - 2 * g.margin, h: dp(46, g.u) }
}

/// Nhãn nút xoá nhanh nằm trong phần phải của thanh tìm kiếm.
pub fn search_clear_rect(g: &Geometry) -> Rect {
    let bar = search_bar(g);
    Rect { x: bar.x + bar.w - dp(76, g.u), y: bar.y, w: dp(76, g.u), h: bar.h }
}

pub fn search_grid_top(g: &Geometry) -> i32 {
    let bar = search_bar(g);
    bar.y + bar.h + dp(18, g.u)
}

pub fn kb_top() -> i32 {
    crate::ffi::kb_geom(0).0
}

pub fn search_view_bottom(g: &Geometry, ui: &UiState) -> i32 {
    if ui.kb_open { kb_top() } else { g.dock_y }
}

/// Toạ độ nền chung cho vẽ và hit-test lưới. Trả `(scroll_thực_tế, rects)` với
/// `rects[i]` là ô chữ nhật của phần tử `items[i]` theo đúng thứ tự danh sách.
/// Khớp chính xác cách chia group theo ngày (kể cả hàng cuối thiếu cột) và chiều
/// cao header ngày, tránh lỗi bấm nhầm ảnh sang dòng khác.
pub fn grid_layout(
    g: &Geometry,
    groups: &[(i64, Vec<&Photo>)],
    show_headers: bool,
    scroll: i32,
    view_top: i32,
    view_bottom: i32,
) -> (i32, Vec<Rect>) {
    let c = g.cell_size();
    let cols = g.columns.max(1) as i32;
    let header_h = if show_headers { dp(30, g.u) } else { 0 };
    let step = c + g.gap;
    let mut total_h = dp(48, g.u);
    for (_, items) in groups {
        if items.is_empty() { continue; }
        let rows = (items.len() as i32 + cols - 1) / cols;
        total_h += header_h + rows * step;
    }
    let max_scroll = (total_h - (view_bottom - view_top).max(0)).max(0);
    let s = scroll.clamp(0, max_scroll);
    let mut rects = Vec::with_capacity(groups.iter().map(|(_, v)| v.len()).sum());
    let mut y = view_top - s;
    for (_, items) in groups {
        if items.is_empty() { continue; }
        y += header_h;
        for (k, _) in items.iter().enumerate() {
            let row = k as i32 / cols;
            let col = k as i32 % cols;
            rects.push(Rect { x: g.margin + col * step, y: y + row * step, w: c, h: c });
        }
        let rows = (items.len() as i32 + cols - 1) / cols;
        y += rows * step;
    }
    (s, rects)
}

fn draw_grid(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    let list = visible_list(lib, ui);
    let groups = lib.date_groups(&list);
    let view_top = g.content().y;
    let view_bottom = g.dock_y;
    let (scroll, rects) = grid_layout(g, &groups, lib.settings.date_headers, ui.scroll, view_top, view_bottom);

    // Vẽ tiêu đề ngày tại đúng vị trí nhóm đã dùng trong grid_layout.
    if lib.settings.date_headers {
        let day_h = dp(30, g.u);
        let mut block_y = view_top - scroll;
        for (day, items) in &groups {
            if items.is_empty() { continue; }
            text(&format_day(*day), frame, g.margin, block_y + day_h / 2 - dp(6, g.u),
                 dp(12, g.u), MUTED, ALIGN_LEFT, g.w);
            let cols = g.columns.max(1) as i32;
            let rows = (items.len() as i32 + cols - 1) / cols;
            block_y += day_h + rows * (g.cell_size() + g.gap);
        }
    }

    for (i, p) in list.iter().enumerate() {
        let Some(&r) = rects.get(i) else { continue };
        if r.y + r.h < view_top || r.y > view_bottom {
            continue;
        }
        frame.round_rect(r.x, r.y, r.w, r.h, dp(3, g.u), SURFACE_SOFT);
        if let Some(img) = cache.get(p) {
            if is_blurred(ui, p) {
                frame.draw_blurred_cover(img, r, dp(8, g.u));
                draw_lock_badge(frame, r.x + r.w - dp(22, g.u), r.y + dp(8, g.u), dp(14, g.u));
            } else {
                frame.draw_cover(img, r);
            }
        }
        if p.kind == crate::model::MediaKind::Video {
            draw_video_badge(frame, r, g.u);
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
    if list.is_empty() {
        text("No photos yet", frame, 0, view_top + dp(80, g.u), dp(16, g.u), MUTED, ALIGN_CENTER, g.w);
    }
}

fn draw_video_badge(frame: &mut Frame, r: Rect, u: i32) {
    frame.circle(r.x + r.w - dp(16, u), r.y + dp(16, u), dp(10, u), 0x120e_0c);
    draw_play_triangle(frame, r.x + r.w - dp(15, u), r.y + dp(16, u), dp(5, u), INK);
}

fn draw_play_triangle(frame: &mut Frame, cx: i32, cy: i32, r: i32, col: u32) {
    let h = r.max(2);
    for dy in -h..=h {
        frame.fill(cx - h / 2, cy + dy, (h - dy.abs()).max(1), 1, col);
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
    use std::path::PathBuf;

    #[test]
    fn civil_dates() {
        assert_eq!(civil_from_days(0), (1970, 1, 1));
        assert_eq!(civil_from_days(19623), (2023, 9, 23));
        assert!(format_day(20657).contains("2026"));
    }

    #[test]
    fn grid_layout_hit_test_matches_rendered_positions_with_headers() {
        let g = Geometry::new(1080, 2340, 4);
        let mk = |name: &str, day_offset: i64| {
            Photo::from_path(
                PathBuf::from(format!("/tmp/{}", name)),
                10,
                1_700_000_000 + day_offset * 86_400,
            ).unwrap()
        };
        // 5 ảnh ngày 1 (2 hàng: 4 + 1) và 3 ảnh ngày 2 (1 hàng).
        let items: Vec<Photo> = vec![
            mk("a1.jpg", 2), mk("a2.jpg", 2), mk("a3.jpg", 2), mk("a4.jpg", 2), mk("a5.jpg", 2),
            mk("b1.jpg", 1), mk("b2.jpg", 1), mk("b3.jpg", 1),
        ];
        let lib = Library { photos: items, ..Library::default() };
        let refs: Vec<&Photo> = lib.photos.iter().collect();
        let groups = lib.date_groups(&refs);
        let view_top = g.content().y;
        let view_bottom = g.dock_y;
        let (s, rects) = grid_layout(&g, &groups, true, 0, view_top, view_bottom);
        assert_eq!(rects.len(), 8);
        // Phần tử thứ 5 (b1, index 5) nằm sau hàng cuối chỉ có 1 ô của nhóm đầu + header ngày 2.
        let expected_y = view_top - s + (dp(30, g.u) + 2 * (g.cell_size() + g.gap)) + dp(30, g.u);
        assert_eq!(rects[5].y, expected_y);
        // Điểm giữa ô rects[i] không được lệch sang ô lân cận.
        for (i, r) in rects.iter().enumerate() {
            let hits: Vec<usize> = rects.iter().enumerate()
                .filter(|(_, q)| q.contains(r.x + r.w / 2, r.y + r.h / 2))
                .map(|(j, _)| j)
                .collect();
            assert_eq!(hits, vec![i], "cell center must map uniquely to index {}", i);
        }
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
    for (i, name) in ["Stitch & Collage", "Recycle Bin", "Settings"].iter().enumerate() {
        let y = uy + dp(30, g.u) + (i as i32) * dp(64, g.u);
        frame.round_rect(g.margin, y, g.w - 2 * g.margin, dp(54, g.u), dp(14, g.u), SURFACE);
        text(name, frame, g.margin + dp(16, g.u), y + dp(14, g.u), dp(15, g.u), INK, ALIGN_LEFT, g.w - 2 * g.margin);
    }
}

fn draw_search(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    let q = if ui.query.is_empty() { "Search photos..." } else { &ui.query };
    let bar = search_bar(g);
    frame.round_rect(bar.x, bar.y, bar.w, bar.h, bar.h / 2, SURFACE);
    if ui.kb_open {
        frame.round_rect(bar.x, bar.y, bar.w, bar.h, bar.h / 2, 0x3a31_2b);
        frame.round_rect(bar.x + dp(1, g.u), bar.y + dp(1, g.u), bar.w - dp(2, g.u), bar.h - dp(2, g.u), bar.h / 2, SURFACE);
    }
    let right_reserve = if ui.query.is_empty() { dp(18, g.u) } else { dp(82, g.u) };
    text(q, frame, bar.x + dp(18, g.u), bar.y + dp(12, g.u), dp(14, g.u),
         if ui.query.is_empty() { MUTED } else { INK }, ALIGN_LEFT, bar.w - right_reserve);
    if !ui.query.is_empty() {
        let cr = search_clear_rect(g);
        text("Clear", frame, cr.x, bar.y + dp(13, g.u), dp(12, g.u),
             ACCENT, ALIGN_CENTER, cr.w);
    }
    let results = lib.search(&ui.query, lib.settings.semantic_search);
    let groups = lib.date_groups(&results);
    let view_top = search_grid_top(g);
    let view_bottom = search_view_bottom(g, ui);
    let (_s, rects) = grid_layout(g, &groups, false, ui.scroll, view_top, view_bottom);
    for (i, p) in results.iter().enumerate() {
        let Some(&r) = rects.get(i) else { continue };
        if r.y + r.h < view_top || r.y > view_bottom { continue; }
        frame.round_rect(r.x, r.y, r.w, r.h, dp(3, g.u), SURFACE_SOFT);
        if let Some(img) = cache.get(p) {
            if is_blurred(ui, p) {
                frame.draw_blurred_cover(img, r, dp(8, g.u));
                draw_lock_badge(frame, r.x + r.w - dp(22, g.u), r.y + dp(8, g.u), dp(14, g.u));
            } else {
                frame.draw_cover(img, r);
            }
        }
        if p.kind == crate::model::MediaKind::Video {
            draw_video_badge(frame, r, g.u);
        }
    }
    if results.is_empty() {
        text("No matching photos", frame, 0, view_top + dp(60, g.u), dp(14, g.u), MUTED, ALIGN_CENTER, g.w);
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

    // Ảnh (có zoom/pan hoặc làm mờ nếu có .lock).
    if let Some(img) = cache.set_full(p) {
        let mut r = g.viewer_rect(img.w, img.h);
        if ui.zoom > 1.01 {
            let scale = ui.zoom;
            let nw = (r.w as f32 * scale) as i32;
            let nh = (r.h as f32 * scale) as i32;
            r = Rect {
                x: r.x + (r.w - nw) / 2 + ui.pan_x,
                y: r.y + (r.h - nh) / 2 + ui.pan_y,
                w: nw,
                h: nh,
            };
            // Giới hạn pan trong vùng stage để không trượt ảnh ra khỏi màn hình.
            let st = g.stage();
            let max_pan_x = ((nw - st.w) / 2).max(0);
            let max_pan_y = ((nh - st.h) / 2).max(0);
            r.x = clamp_range(r.x, st.x - max_pan_x, st.x + st.w - nw + max_pan_x);
            r.y = clamp_range(r.y, st.y - max_pan_y, st.y + st.h - nh + max_pan_y);
        }
        if is_blurred(ui, p) {
            frame.draw_blurred_cover(img, r, dp(12, g.u));
            let badge = dp(26, g.u);
            draw_lock_badge(frame, g.w / 2 - badge / 2, g.h / 2 - badge, badge);
            text("Locked by passcode", frame, 0, g.h / 2 + dp(18, g.u),
                 dp(13, g.u), INK, ALIGN_CENTER, g.w);
        } else if ui.zoom > 1.01 {
            frame.draw_cover(img, r);
        } else {
            frame.draw_cover(img, r);
        }
    }

    // Viewer top (Photon .viewer-top): Back + file-chip + More.
    let y = g.status_h + dp(8, g.u);
    let b = draw_circle_button(frame, g, gutter(g.u), y, false);
    draw_back_arrow(frame, g, b);
    let chip = Rect { x: b.x + b.w + dp(10, g.u), y, w: g.w - 2 * (b.x + b.w + dp(10, g.u)), h: b.h };
    frame.round_rect(chip.x, chip.y, chip.w, chip.h, chip.h / 2, 0x2b25_22);
    let top_label = if is_blurred(ui, p) { "Locked photo" } else { &p.name };
    text(top_label, frame, chip.x + dp(14, g.u), chip.y + dp(6, g.u), dp(11, g.u), INK, ALIGN_LEFT, chip.w - dp(28, g.u));
    text(&format!("{} · {}/{}", crate::model::human_size(p.size), cur + 1, list.len()),
         frame, chip.x + dp(14, g.u), chip.y + dp(22, g.u), dp(9, g.u), MUTED, ALIGN_LEFT, chip.w - dp(28, g.u));
    let more = draw_circle_button(frame, g, g.w - gutter(g.u) - g.icon_btn, y, false);
    draw_more_icon(frame, g, more);

    // Chỉ số zoom (hiện khi phóng to).
    if ui.zoom > 1.01 {
        let z = format!("{:.1}×", ui.zoom);
        let zr = Rect { x: g.w / 2 - dp(40, g.u), y: y + g.icon_btn + dp(10, g.u), w: dp(80, g.u), h: dp(30, g.u) };
        frame.round_rect(zr.x, zr.y, zr.w, zr.h, zr.h / 2, SURFACE);
        text(&z, frame, zr.x, zr.y + dp(7, g.u), dp(11, g.u), ACCENT, ALIGN_CENTER, zr.w);
    }

    // Photon .action-bar: Share / Favorite / Edit / Info / Delete.
    let bar = g.action_bar();
    frame.round_rect(bar.x, bar.y, bar.w, bar.h, bar.h / 2, 0x2821_1d);
    for i in 0..5 {
        let r = g.action_button(i, 5);
        if i == 1 && lib.is_favorite(p.id) {
            frame.circle(r.x + r.w / 2, r.y + r.h / 2, r.w / 2 - dp(2, g.u), 0x5a2d_3a);
        }
        match i {
            0 => draw_share_icon(frame, g, r),
            1 => draw_heart(frame, r.x + r.w / 2 - dp(8, g.u), r.y + r.h / 2 - dp(7, g.u), dp(8, g.u),
                            if lib.is_favorite(p.id) { 0xf3a7_c7 } else { INK }),
            2 if p.kind == crate::model::MediaKind::Video => {
                draw_play_triangle(frame, r.x + r.w / 2, r.y + r.h / 2, r.w / 4, INK);
            }
            2 => draw_edit_icon(frame, g, r),
            3 => draw_info_icon(frame, g, r),
            _ => draw_trash_icon(frame, g, r),
        }
    }
    if p.kind == crate::model::MediaKind::Video {
        let pr = viewer_play_rect(g);
        frame.circle(pr.x + pr.w / 2, pr.y + pr.h / 2, pr.w / 2, 0x342b_26);
        frame.circle(pr.x + pr.w / 2, pr.y + pr.h / 2, pr.w / 2 - dp(3, g.u), DOCK_ACTIVE);
        draw_play_triangle(frame, pr.x + pr.w / 2, pr.y + pr.h / 2, pr.w / 5, ACCENT_INK);
        text("Play video", frame, 0, pr.y + pr.h + dp(12, g.u), dp(14, g.u), INK, ALIGN_CENTER, g.w);
    }
    // Nút zoom +/- nhỏ gọn ở góc trên phải của action-bar (phóng to/thu nhỏ).
    let zv = dp(34, g.u);
    let zo = Rect { x: g.w - gutter(g.u) - 2 * zv - dp(8, g.u), y: bar.y - zv - dp(10, g.u), w: zv, h: zv };
    let zi = Rect { x: zo.x + zv + dp(8, g.u), y: zo.y, w: zv, h: zv };
    for (r, sym) in [(zo, "+"), (zi, "-")] {
        frame.circle(r.x + r.w / 2, r.y + r.h / 2, r.w / 2, SURFACE);
        text(sym, frame, r.x, r.y + dp(3, g.u), dp(16, g.u), INK, ALIGN_CENTER, r.w);
    }
}

/// Nút Play lớn ở giữa stage khi xem video (`draw_viewer` và `viewer_tap` cùng dùng).
pub fn viewer_play_rect(g: &Geometry) -> Rect {
    let s = dp(100, g.u);
    Rect { x: g.w / 2 - s / 2, y: g.stage().y + g.stage().h / 2 - s / 2, w: s, h: s }
}

fn draw_circle_button(frame: &mut Frame, g: &Geometry, x: i32, y: i32, active: bool) -> Rect {
    let r = Rect { x, y, w: g.icon_btn, h: g.icon_btn };
    frame.circle(r.x + r.w / 2, r.y + r.h / 2, r.w / 2,
                 if active { DOCK_ACTIVE } else { 0x2b25_22 });
    r
}

fn draw_back_arrow(frame: &mut Frame, g: &Geometry, r: Rect) {
    let u = g.u;
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    let t = dp(2, u).max(2);
    let half = r.w / 3;
    frame.fill(cx - half, cy - t / 2, half * 2, t, INK);
    let n = (half / t.max(1)).max(3);
    for k in 0..=n {
        let d = k * half / n;
        frame.fill(cx - half + d, cy - half + d, t, t, INK);
        frame.fill(cx - half + d, cy + half - d - t, t, t, INK);
    }
}

fn draw_more_icon(frame: &mut Frame, g: &Geometry, r: Rect) {
    let u = g.u;
    let cx = r.x + r.w / 2;
    for i in -1..=1 {
        frame.circle(cx, r.y + r.h / 2 + i * dp(9, u), dp(2, u), INK);
    }
}

fn draw_undo_icon(frame: &mut Frame, g: &Geometry, r: Rect, enabled: bool) {
    let u = g.u;
    let c = if enabled { INK } else { MUTED_DIM };
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    let rad = r.w / 5;
    frame.fill(cx - rad, cy + dp(2, u), rad * 2, dp(2, u).max(2), c);
    for k in 0..6 {
        let a = std::f32::consts::PI * (1.1 + 0.28 * k as f32);
        frame.circle(cx + (a.cos() * rad as f32) as i32,
                     cy + (a.sin() * rad as f32) as i32, dp(2, u), c);
    }
    frame.fill(cx - rad - dp(2, u), cy, dp(4, u), dp(5, u), c);
}

fn draw_redo_icon(frame: &mut Frame, g: &Geometry, r: Rect, enabled: bool) {
    let u = g.u;
    let c = if enabled { INK } else { MUTED_DIM };
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    let rad = r.w / 5;
    frame.fill(cx - rad, cy + dp(2, u), rad * 2, dp(2, u).max(2), c);
    for k in 0..6 {
        let a = std::f32::consts::PI * (-0.1 - 0.28 * k as f32);
        frame.circle(cx + (a.cos() * rad as f32) as i32,
                     cy + (a.sin() * rad as f32) as i32, dp(2, u), c);
    }
    frame.fill(cx + rad - dp(2, u), cy, dp(4, u), dp(5, u), c);
}

fn draw_flip_icon(frame: &mut Frame, g: &Geometry, r: Rect, active: bool) {
    let u = g.u;
    let c = if active { INK } else { INK };
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    let d = r.w / 5;
    frame.fill(cx - d, cy - dp(6, u), 2 * d, dp(2, u).max(2), c);
    frame.fill(cx - d, cy + dp(6, u), 2 * d, dp(2, u).max(2), c);
    frame.fill(cx + d - dp(3, u), cy - dp(8, u), dp(4, u), dp(6, u), c);
    frame.fill(cx - d - dp(1, u), cy + dp(4, u), dp(4, u), dp(6, u), c);
    frame.fill(cx, cy - dp(4, u), dp(1, u).max(1), dp(8, u), MUTED_DIM);
}

fn draw_compare_icon(frame: &mut Frame, g: &Geometry, r: Rect, active: bool) {
    let u = g.u;
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    let rad = r.w / 4;
    frame.circle(cx, cy, rad, if active { ACCENT } else { INK });
    frame.circle(cx, cy, rad - dp(2, u), 0x2b25_22);
    frame.fill(cx, cy - rad + dp(2, u), dp(2, u).max(1), 2 * (rad - dp(2, u)),
               if active { ACCENT } else { INK });
}

fn draw_share_icon(frame: &mut Frame, g: &Geometry, r: Rect) {
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    let d = dp(7, g.u);
    frame.circle(cx - d, cy, dp(3, g.u), INK);
    frame.circle(cx + d, cy - d, dp(3, g.u), INK);
    frame.circle(cx + d, cy + d, dp(3, g.u), INK);
    frame.fill(cx - d, cy - dp(1, g.u), 2 * d, dp(2, g.u), INK);
    frame.fill(cx, cy - d, dp(2, g.u), 2 * d, INK);
}

fn draw_edit_icon(frame: &mut Frame, g: &Geometry, r: Rect) {
    let x = r.x + r.w / 3;
    let y = r.y + r.h / 3;
    frame.fill(x, y, r.w / 3, dp(3, g.u), INK);
    frame.fill(x, y + dp(8, g.u), r.w / 3, dp(3, g.u), INK);
    frame.circle(x + dp(4, g.u), y + dp(1, g.u), dp(4, g.u), ACCENT);
    frame.circle(x + r.w / 3 - dp(4, g.u), y + dp(9, g.u), dp(4, g.u), ACCENT);
}

fn draw_info_icon(frame: &mut Frame, g: &Geometry, r: Rect) {
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    frame.circle(cx, cy, dp(10, g.u), INK);
    frame.circle(cx, cy, dp(8, g.u), 0x2821_1d);
    frame.fill(cx - dp(1, g.u), cy - dp(5, g.u), dp(2, g.u), dp(2, g.u), INK);
    frame.fill(cx - dp(1, g.u), cy - dp(1, g.u), dp(2, g.u), dp(7, g.u), INK);
}

fn draw_trash_icon(frame: &mut Frame, g: &Geometry, r: Rect) {
    let u = g.u;
    let cx = r.x + r.w / 2;
    let cy = r.y + r.h / 2;
    let t = dp(2, u).max(2);
    frame.fill(cx - dp(9, u), cy - dp(8, u), dp(18, u), t, INK);
    frame.fill(cx - dp(2, u), cy - dp(11, u), dp(4, u), dp(3, u), INK);
    frame.fill(cx - dp(7, u), cy - dp(6, u), t, dp(14, u), INK);
    frame.fill(cx + dp(7, u) - t, cy - dp(6, u), t, dp(14, u), INK);
    frame.fill(cx - dp(7, u), cy + dp(8, u) - t, dp(14, u), t, INK);
    frame.fill(cx - dp(3, u), cy - dp(3, u), t, dp(8, u), INK);
    frame.fill(cx + dp(3, u) - t, cy - dp(3, u), t, dp(8, u), INK);
}

/// Photon Editor: top-bar (Back / Compare / Flip / Undo / Redo / Save),
/// stage với lưới crop, bottom tool strip + panel theo tool đang chọn.
fn draw_editor(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState,
               cache: &mut ThumbCache, edited: &mut EditedCache) {
    frame.fill(0, 0, frame.w, frame.h, BG_DEEP);
    let u = g.u;
    let top_y = g.status_h + dp(6, u);

    // Top bar
    let back = draw_circle_button(frame, g, gutter(u), top_y, false);
    draw_back_arrow(frame, g, back);
    let mut x = g.w - gutter(u);
    let save = Rect { x: x - dp(68, u), y: top_y, w: dp(68, u), h: g.icon_btn };
    frame.round_rect(save.x, save.y, save.w, save.h, save.h / 2, ACCENT);
    text("Save", frame, save.x, save.y - dp(2, u), dp(12, u), ACCENT_INK, ALIGN_CENTER, save.w);
    x = save.x - dp(8, u);
    let mut seg = |n: usize| -> Vec<Rect> {
        let mut v = Vec::new();
        for i in (0..n).rev() {
            let r = Rect { x: x - (i as i32 + 1) * g.icon_btn, y: top_y, w: g.icon_btn, h: g.icon_btn };
            v.push(r);
        }
        x -= n as i32 * g.icon_btn + dp(8, u);
        v
    };
    let ur = seg(2); // undo / redo
    for (i, r) in ur.iter().enumerate() {
        frame.circle(r.x + r.w / 2, r.y + r.h / 2, r.w / 2, 0x2b25_22);
        if i == 0 { draw_undo_icon(frame, g, *r, !ui.undo.is_empty()); }
        else { draw_redo_icon(frame, g, *r, !ui.redo.is_empty()); }
    }
    let fr = seg(2); // flip / compare
    for (i, r) in fr.iter().enumerate() {
        frame.circle(r.x + r.w / 2, r.y + r.h / 2, r.w / 2,
                     if (i == 0 && ui.editor.flip_h) || (i == 1 && ui.editor.compare) { DOCK_ACTIVE } else { 0x2b25_22 });
        if i == 0 { draw_flip_icon(frame, g, *r, ui.editor.flip_h); }
        else { draw_compare_icon(frame, g, *r, ui.editor.compare); }
    }

    // Stage + ảnh đã xử lý
    let stage = Rect { x: dp(10, u), y: top_y + g.icon_btn + dp(10, u), w: g.w - dp(20, u),
                       h: editor_bottom_top(g) - top_y - g.icon_btn - dp(24, u) };
    frame.round_rect(stage.x, stage.y, stage.w, stage.h, dp(12, u), 0x171310);
    let list = visible_list(lib, ui);
    let photo = list.get(ui.cursor.min(list.len().saturating_sub(1)));
    let mut cropped: Option<Rect> = None;
    if let (Some(p), Some(img)) = (photo, photo.and_then(|p| cache.get(p))) {
        let (rgba, ew, eh) = edited.get(p.id, img, &ui.editor);
        let fit = fit_rect(ew, eh, stage);
        if ui.editor.compare {
            frame.draw_cover(img, fit);
            text("Original", frame, fit.x + dp(10, u), fit.y + dp(10, u), dp(10, u), INK, ALIGN_LEFT, fit.w);
        } else {
            editor::blit_rgba(frame, rgba, ew, eh, fit);
        }
        cropped = Some(fit);
    }
    // Lưới crop 3x3 khi chọn工具 Crop.
    if ui.editor.tool == editor::EditorTool::Crop {
        if let Some(r) = cropped {
            for k in 1..3 {
                frame.fill(r.x + r.w * k / 3, r.y, dp(1, u), r.h, 0x88ff_ff);
                frame.fill(r.x, r.y + r.h * k / 3, r.w, dp(1, u), 0x88ff_ff);
            }
        }
    }

    // Bottom panel (Photon .editor-bottom): contextual + 4 tools.
    let panel_y = editor_bottom_top(g);
    frame.fill(0, panel_y, frame.w, frame.h - panel_y, 0x1d18_15);
    let strip_h = dp(58, u);
    let tools_y = frame.h - SAFE_GESTURE_PX - strip_h;
    let n = editor::EditorTool::ALL.len();
    let tw = (g.w - 2 * g.margin) / n as i32;
    for (i, tool) in editor::EditorTool::ALL.iter().enumerate() {
        let r = Rect { x: g.margin + i as i32 * tw, y: tools_y, w: tw, h: strip_h };
        if *tool == ui.editor.tool {
            frame.round_rect(r.x + dp(4, u), r.y + dp(4, u), r.w - dp(8, u), r.h - dp(8, u), dp(12, u), SURFACE);
        }
        text(tool.label(), frame, r.x, r.y + dp(18, u), dp(11, u),
             if *tool == ui.editor.tool { ACCENT } else { MUTED }, ALIGN_CENTER, r.w);
    }

    // Contextual row (Filters / Adjust / Crop / Markup).
    let row_y = panel_y + dp(10, u);
    match ui.editor.tool {
        editor::EditorTool::Filters => {
            let fw = (g.w - 2 * g.margin - dp(8, u) * 4) / 5;
            for (i, f) in editor::FilterPreset::ALL.iter().enumerate() {
                let r = Rect { x: g.margin + i as i32 * (fw + dp(8, u)), y: row_y, w: fw, h: dp(46, u) };
                frame.round_rect(r.x, r.y, r.w, r.h, dp(10, u),
                                 if *f == ui.editor.filter { 0x3d35_2f } else { SURFACE });
                text(f.label(), frame, r.x, r.y + dp(13, u), dp(10, u),
                     if *f == ui.editor.filter { ACCENT } else { INK }, ALIGN_CENTER, r.w);
            }
        }
        editor::EditorTool::Adjust => {
            let rows = [("Brightness", ui.editor.brightness, 60, 160),
                        ("Contrast", ui.editor.contrast, 60, 160),
                        ("Saturation", ui.editor.saturation, 0, 200)];
            for (i, (label, val, lo, hi)) in rows.iter().enumerate() {
                let ry = row_y + (i as i32) * dp(38, u);
                text(label, frame, g.margin, ry + dp(8, u), dp(11, u), INK, ALIGN_LEFT, dp(140, u));
                let bx = g.margin + dp(150, u);
                let bw = g.w - 2 * g.margin - dp(210, u);
                frame.round_rect(bx, ry + dp(14, u), bw, dp(8, u), dp(4, u), 0x4b42_3c);
                let pct = (*val - lo) as f32 / (hi - lo) as f32;
                frame.round_rect(bx, ry + dp(14, u), (bw as f32 * pct) as i32, dp(8, u), dp(4, u), ACCENT);
                frame.circle(bx + (bw as f32 * pct) as i32, ry + dp(18, u), dp(9, u), INK);
                text(&format!("{}", val), frame, g.w - g.margin - dp(50, u), ry + dp(8, u), dp(11, u),
                     MUTED, ALIGN_RIGHT, dp(50, u));
            }
        }
        editor::EditorTool::Crop => {
            let cw = (g.w - 2 * g.margin - dp(8, u) * 3) / 4;
            for (i, c) in editor::CropRatio::ALL.iter().enumerate() {
                let r = Rect { x: g.margin + i as i32 * (cw + dp(8, u)), y: row_y, w: cw, h: dp(46, u) };
                frame.round_rect(r.x, r.y, r.w, r.h, dp(10, u),
                                 if *c == ui.editor.crop { 0x3d35_2f } else { SURFACE });
                text(c.label(), frame, r.x, r.y + dp(13, u), dp(10, u),
                     if *c == ui.editor.crop { ACCENT } else { INK }, ALIGN_CENTER, r.w);
            }
        }
        editor::EditorTool::Markup => {
            for (i, col) in editor::EditorState::brush_colors().iter().enumerate() {
                let cx = g.margin + dp(18, u) + (i as i32) * dp(52, u);
                frame.circle(cx, row_y + dp(23, u), dp(14, u), *col);
                if i == ui.editor.brush {
                    frame.circle(cx, row_y + dp(23, u), dp(18, u), ACCENT);
                    frame.circle(cx, row_y + dp(23, u), dp(14, u), *col);
                }
            }
            let clr = Rect { x: g.w - g.margin - dp(68, u), y: row_y, w: dp(68, u), h: dp(46, u) };
            frame.round_rect(clr.x, clr.y, clr.w, clr.h, dp(10, u), SURFACE);
            text("Clear", frame, clr.x, clr.y + dp(13, u), dp(10, u), INK, ALIGN_CENTER, clr.w);
        }
    }
}

fn editor_bottom_top(g: &Geometry) -> i32 {
    g.h - SAFE_GESTURE_PX - dp(58, g.u) - dp(104, g.u)
}

fn fit_rect(img_w: i32, img_h: i32, stage: Rect) -> Rect {
    let scale = (stage.w as f32 / img_w.max(1) as f32).min(stage.h as f32 / img_h.max(1) as f32);
    let w = (img_w as f32 * scale) as i32;
    let h = (img_h as f32 * scale) as i32;
    Rect { x: stage.x + (stage.w - w) / 2, y: stage.y + (stage.h - h) / 2, w, h }
}

fn draw_settings(frame: &mut Frame, g: &Geometry, lib: &Library) {
    let u = g.u;
    let y = g.status_h + dp(10, u);
    let back = draw_circle_button(frame, g, gutter(u), y, false);
    draw_back_arrow(frame, g, back);
    text("Settings", frame, back.x + back.w + dp(12, u), y + dp(8, u), 22 * u, INK_TITLE, ALIGN_LEFT, g.w);

    let mut cy = g.content().y + dp(12, u);
    let sections: [(&str, &[(&str, bool)]); 2] = [
        ("Appearance & Interface", &[
            ("Date headers", lib.settings.date_headers),
            ("Columns", lib.settings.columns == 4),
        ]),
        ("General & Search", &[
            ("Haptics", lib.settings.haptics),
            ("Confirm delete", lib.settings.confirm_delete),
            ("Semantic search", lib.settings.semantic_search),
        ]),
    ];
    for (label, rows) in sections {
        text(label, frame, g.margin, cy, dp(12, u), 0xdfa8_63, ALIGN_LEFT, g.w - 2 * g.margin);
        cy += dp(28, u);
        for (name, on) in rows {
            frame.round_rect(g.margin, cy, g.w - 2 * g.margin, dp(54, u), dp(14, u), SURFACE);
            text(name, frame, g.margin + dp(14, u), cy + dp(16, u), dp(14, u), INK,
                 ALIGN_LEFT, g.w - 2 * g.margin - dp(80, u));
            let sw = Rect { x: g.w - g.margin - dp(54, u), y: cy + dp(13, u), w: dp(42, u), h: dp(28, u) };
            frame.round_rect(sw.x, sw.y, sw.w, sw.h, sw.h / 2, if *on { 0x7ba9_b7 } else { 0x4b42_3c });
            frame.circle(sw.x + if *on { sw.w - sw.h / 2 } else { sw.h / 2 }, sw.y + sw.h / 2,
                         sw.h / 2 - dp(2, u), INK);
            cy += dp(62, u);
        }
    }
    text(&format!("Deletion: {}  ·  Font scale follows OS", lib.settings.deletion),
         frame, g.margin, cy + dp(12, u), dp(11, u), MUTED, ALIGN_LEFT, g.w - 2 * g.margin);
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

/// Lớp phủ nhập PIN mở khoá ảnh `.lock` (dùng hash PIN của OS).
fn draw_pin_overlay(frame: &mut Frame, g: &Geometry, ui: &UiState) {
    let u = g.u;
    frame.fill(0, 0, frame.w, frame.h, 0x0000_00);
    let need = crate::sha256::os_pin_len();
    let title = if crate::sha256::os_pin_hash().is_some() {
        "Enter passcode to unlock"
    } else {
        "Set a device passcode to unlock"
    };
    text(title, frame, 0, g.status_h + dp(60, u), dp(13, u), INK, ALIGN_CENTER, g.w);
    // Dấu chấm PIN
    let dot_r = dp(8, u);
    let step = dp(30, u);
    let x0 = g.w / 2 - (need as i32 - 1) * step / 2;
    let y = g.status_h + dp(150, u);
    for i in 0..need {
        frame.circle(x0 + i as i32 * step, y, dot_r,
                     if i < ui.pin_input.len() { ACCENT } else { 0x4b42_3c });
    }
    // Bàn phím số 3×4 (Photon dark sheet)
    let bw = dp(74, u);
    let bh = dp(74, u);
    let gx = dp(14, u);
    let gy = dp(14, u);
    let grid_w = 3 * bw + 2 * gx;
    let gx0 = (g.w - grid_w) / 2;
    let gy0 = g.status_h + dp(230, u);
    let labels = ["1", "2", "3", "4", "5", "6", "7", "8", "9", "C", "0", "⌫"];
    for (i, lab) in labels.iter().enumerate() {
        let col = i % 3;
        let row = i / 3;
        let r = Rect { x: gx0 + col as i32 * (bw + gx), y: gy0 + row as i32 * (bh + gy), w: bw, h: bh };
        frame.circle(r.x + r.w / 2, r.y + r.h / 2, bw / 2, SURFACE);
        let disp = match *lab { "⌫" => "<", "C" => "X", _ => *lab };
        text(disp, frame, r.x, r.y + bh / 2 - dp(12, u), dp(22, u), INK, ALIGN_CENTER, r.w);
    }
    // Cancel
    let cancel = Rect { x: gx0, y: gy0 + 4 * (bh + gy) + dp(18, u), w: grid_w, h: dp(46, u) };
    frame.round_rect(cancel.x, cancel.y, cancel.w, cancel.h, cancel.h / 2, SURFACE);
    text("Cancel", frame, cancel.x, cancel.y + dp(12, u), dp(13, u), MUTED, ALIGN_CENTER, cancel.w);
}

/// Photon `view-stitch`: chọn ảnh, hướng ngang/dọc, khoảng cách, màu nền, Export.
fn draw_stitch(frame: &mut Frame, g: &Geometry, lib: &Library, ui: &UiState, cache: &mut ThumbCache) {
    let u = g.u;
    let st = &ui.stitch;
    let list: Vec<&Photo> = lib.photos.iter().filter(|p| st.ids.contains(&p.id)).collect();
    let y0 = g.status_h + dp(70, u);

    // Preview ghép
    let stage = Rect { x: g.margin, y: y0, w: g.w - 2 * g.margin, h: dp(330, u) };
    frame.round_rect(stage.x, stage.y, stage.w, stage.h, dp(14, u), st.bg);
    let imgs: Vec<DecodedImage> = list.iter()
        .filter_map(|p| DecodedImage::load(&p.path)).collect();
    let refs: Vec<&DecodedImage> = imgs.iter().collect();
    let cell = if st.dir == StitchDir::Horizontal { stage.h } else { stage.w };
    if let Some((rgba, ew, eh)) = crate::stitch::compose(&refs, st.dir, st.gap * u, st.bg, cell) {
        let fit = crate::editor::fit_rect_into(ew, eh, stage);
        crate::editor::blit_rgba(frame, &rgba, ew, eh, fit);
    }
    text(&format!("Stitch {} photos", list.len()), frame, g.margin, y0 + stage.h + dp(14, u),
         dp(12, u), INK, ALIGN_LEFT, g.w - 2 * g.margin);

    // Direction segmented
    let cy = y0 + stage.h + dp(48, u);
    let bw = (g.w - 2 * g.margin - dp(10, u)) / 2;
    for (i, label) in ["Horizontal", "Vertical"].iter().enumerate() {
        let r = Rect { x: g.margin + i as i32 * (bw + dp(10, u)), y: cy, w: bw, h: dp(44, u) };
        let active = (i == 0) == (st.dir == StitchDir::Horizontal);
        frame.round_rect(r.x, r.y, r.w, r.h, dp(12, u), if active { ACCENT } else { SURFACE });
        text(label, frame, r.x, r.y + dp(12, u), dp(12, u),
             if active { ACCENT_INK } else { INK }, ALIGN_CENTER, r.w);
    }
    // Gap
    let gy = cy + dp(60, u);
    text("Gap", frame, g.margin, gy + dp(10, u), dp(12, u), INK, ALIGN_LEFT, dp(60, u));
    let bx = g.margin + dp(60, u);
    let bw2 = g.w - 2 * g.margin - dp(130, u);
    frame.round_rect(bx, gy + dp(16, u), bw2, dp(8, u), dp(4, u), 0x4b42_3c);
    frame.circle(bx + st.gap * dp(4, u), gy + dp(20, u), dp(9, u), ACCENT);
    text(&format!("{}dp", st.gap), frame, g.w - g.margin - dp(60, u), gy + dp(10, u),
         dp(11, u), MUTED, ALIGN_RIGHT, dp(60, u));
    // Background swatches
    let sy = gy + dp(52, u);
    let sw = dp(36, u);
    for (i, col) in crate::stitch::BACKGROUNDS.iter().enumerate() {
        let x = g.margin + (i as i32) * (sw + dp(12, u));
        frame.round_rect(x, sy, sw, sw, dp(8, u), *col);
        if *col == st.bg {
            frame.round_rect(x - dp(3, u), sy - dp(3, u), sw + dp(6, u), sw + dp(6, u), dp(10, u), ACCENT);
            frame.round_rect(x, sy, sw, sw, dp(8, u), *col);
        }
    }
    // Chọn ảnh (thumbnail strip) + Export
    let py = sy + dp(58, u);
    let tw = (g.w - 2 * g.margin - 3 * dp(8, u)) / 4;
    for (i, p) in lib.photos.iter().take(8).enumerate() {
        let r = Rect {
            x: g.margin + (i as i32 % 4) * (tw + dp(8, u)),
            y: py + (i as i32 / 4) * (tw + dp(8, u)),
            w: tw, h: tw,
        };
        if r.y + r.h > g.h - SAFE_GESTURE_PX { break; }
        frame.round_rect(r.x, r.y, r.w, r.h, dp(4, u), SURFACE_SOFT);
        if let Some(img) = cache.get(p) { frame.draw_cover(img, r); }
        if st.ids.contains(&p.id) {
            frame.round_rect(r.x, r.y, r.w, dp(6, u), 0, ACCENT);
        }
    }
    let ex = Rect { x: g.w - g.margin - dp(100, u), y: g.h - SAFE_GESTURE_PX - dp(54, u),
                    w: dp(100, u), h: dp(44, u) };
    frame.round_rect(ex.x, ex.y, ex.w, ex.h, ex.h / 2, ACCENT);
    text("Export", frame, ex.x, ex.y + dp(12, u), dp(12, u), ACCENT_INK, ALIGN_CENTER, ex.w);
}
