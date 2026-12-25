//! FFI vào C bridge (`bridge/gallery_bridge.c`): DRM/fb, input, font outline
//! TTF theo cài đặt OS và decode ảnh stb_image.

use std::ffi::{c_char, c_void, CString};

#[repr(C)]
#[derive(Clone, Copy, Default, Debug)]
pub struct GalFb {
    pub mem: *mut c_void,
    pub w: i32,
    pub h: i32,
    pub stride: i32,
}

extern "C" {
    pub fn gal_fb(out: *mut GalFb);
    pub fn gal_init() -> i32;
    pub fn gal_release();
    pub fn gal_present();
    pub fn gal_poll(x: *mut i32, y: *mut i32) -> i32;
    pub fn gal_wait(ms: i32) -> i32;
    pub fn gal_gesture_kind() -> i32;
    pub fn gal_text(
        fb: *mut u32, w: i32, h: i32, stride: i32,
        text: *const c_char, x: i32, y: i32, px: i32,
        rgb: u32, align: i32, max_w: i32,
    );
    pub fn gal_text_width(text: *const c_char, px: i32) -> i32;
    pub fn gal_image_load(path: *const c_char, w: *mut i32, h: *mut i32) -> *mut u8;
    pub fn gal_image_free(px: *mut u8);
    pub fn gal_image_save_png(path: *const c_char, rgba: *const u8, w: i32, h: i32) -> i32;
    pub fn nv_pinch_dist2() -> i32;
    pub fn nv_pinch_base_dist2() -> i32;
    pub fn gal_status_height() -> i32;
    pub fn gal_draw_statusbar(fg: u32, dim: u32);
    pub fn gal_suspend_app(dest: *const c_char);
    pub fn gal_kb_geom(page: i32, bottom_px: i32, top_y: *mut i32, kb_h: *mut i32);
    pub fn gal_kb_draw(page: i32, bottom_px: i32, shift: i32, vi: i32);
    pub fn gal_kb_hit(page: i32, bottom_px: i32, x: i32, y: i32, code: *mut i32, ch: *mut i32) -> i32;
    pub fn gal_kb_telex_key(t: *mut KbTelex, text: *mut c_char, len: *mut i32, cap: i32, c: c_char);
    pub fn gal_kb_telex_backspace(t: *mut KbTelex, text: *mut c_char, len: *mut i32, cap: i32);
    pub fn gal_kb_telex_end(t: *mut KbTelex);
    pub fn gal_play_video(path: *const c_char) -> i32;
}

/// ABI khớp `struct kb_telex` trong `nova-kb.h`.
#[repr(C)]
#[derive(Clone)]
pub struct KbTelex {
    pub active: i32,
    pub start: i32,
    pub raw: [u8; 48],
}

impl std::fmt::Debug for KbTelex {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("KbTelex").field("active", &self.active).finish()
    }
}

impl Default for KbTelex {
    fn default() -> Self {
        KbTelex { active: 0, start: 0, raw: [0u8; 48] }
    }
}

/// Mã phím của `nova-kb.h` (`enum { K_CHAR, K_SHIFT, ... }`).
pub mod kb_code {
    pub const CHAR: i32 = 0;
    pub const SHIFT: i32 = 1;
    pub const BACK: i32 = 2;
    pub const PAGE: i32 = 3;
    pub const GLOBE: i32 = 4;
    pub const SPACE: i32 = 5;
    pub const ENTER: i32 = 6;
    pub const EMOJI: i32 = 7;
    pub const LANG: i32 = 8;
}

/// Khoảng cách đáy bàn phím tới mép dưới màn hình (px), tránh dải Home/Recents.
pub const KB_BOTTOM_PX: i32 = 171;

pub fn kb_geom(page: i32) -> (i32, i32) {
    let mut y = 0;
    let mut h = 0;
    unsafe { gal_kb_geom(page, KB_BOTTOM_PX, &mut y, &mut h) };
    // Trước khi nv_ui_init chạy (unit test host), nv_fb()->h = 0 nên kb_layout
    // tính y âm; fallback về khung 1080×2340 để kiểm thử xác định.
    if y <= 0 {
        y = 2340 - KB_BOTTOM_PX - h.max(0);
    }
    (y, h)
}

pub fn kb_draw(page: i32, shift: bool, vi: bool) {
    unsafe { gal_kb_draw(page, KB_BOTTOM_PX, shift as i32, vi as i32) };
}

pub fn kb_hit(page: i32, x: i32, y: i32) -> Option<(i32, char)> {
    let mut code = 0;
    let mut ch = 0;
    let ok = unsafe { gal_kb_hit(page, KB_BOTTOM_PX, x, y, &mut code, &mut ch) };
    if ok == 0 {
        None
    } else {
        Some((code, ch as u8 as char))
    }
}

fn query_to_buf(q: &str) -> (Vec<u8>, i32) {
    let mut buf = vec![0u8; 256];
    let b = q.as_bytes();
    let n = b.len().min(255);
    buf[..n].copy_from_slice(&b[..n]);
    (buf, n as i32)
}

pub fn kb_telex_key(t: &mut KbTelex, query: &mut String, c: char) {
    if !c.is_ascii() {
        return;
    }
    let (mut buf, mut len) = query_to_buf(query);
    unsafe { gal_kb_telex_key(t, buf.as_mut_ptr() as *mut c_char, &mut len, 255, c as c_char) };
    *query = String::from_utf8_lossy(&buf[..(len.max(0) as usize).min(255)]).into_owned();
}

pub fn kb_telex_backspace(t: &mut KbTelex, query: &mut String) {
    let (mut buf, mut len) = query_to_buf(query);
    unsafe { gal_kb_telex_backspace(t, buf.as_mut_ptr() as *mut c_char, &mut len, 255) };
    *query = String::from_utf8_lossy(&buf[..(len.max(0) as usize).min(255)]).into_owned();
}

pub fn kb_telex_end(t: &mut KbTelex) {
    unsafe { gal_kb_telex_end(t) };
}

/// Mở trình phát video của OS. Trả 0 (chạy xong, Gallery giữ màn hình),
/// 1 (bàn phím/shell đã tiếp quản sau resume), hoặc <0 nếu không có player.
pub fn play_video(path: &std::path::Path) -> i32 {
    let Ok(cs) = CString::new(path.to_string_lossy().as_bytes()) else { return -1 };
    unsafe { gal_play_video(cs.as_ptr()) }
}

pub fn status_height() -> i32 {
    unsafe { gal_status_height() }.max(72)
}

pub fn draw_statusbar() {
    unsafe { gal_draw_statusbar(0xf5f1_ec, 0xb6ac_a3) };
}

pub fn suspend_app(dest: &str) {
    let Ok(cs) = CString::new(dest) else { return };
    unsafe { gal_suspend_app(cs.as_ptr()) };
}

pub fn save_png(path: &std::path::Path, rgba: &[u8], w: i32, h: i32) -> bool {
    let Ok(cs) = CString::new(path.to_string_lossy().as_bytes()) else { return false };
    unsafe { gal_image_save_png(cs.as_ptr(), rgba.as_ptr(), w, h) != 0 }
}

pub const NV_EV_TAP: i32 = 1;
pub const NV_EV_GESTURE: i32 = 3;
pub const NV_EV_LONG: i32 = 4;
pub const NV_EV_DRAG: i32 = 5;
pub const NV_EV_DROP: i32 = 6;
pub const NV_EV_PINCH: i32 = 8;
pub const NV_EV_KEY: i32 = 2;

pub const NV_GESTURE_BACK: i32 = 1;
pub const NV_GESTURE_HOME: i32 = 2;
pub const NV_GESTURE_RECENTS: i32 = 3;
pub const NV_GESTURE_NOTIF: i32 = 4;
pub const NV_GESTURE_PAGE_NEXT: i32 = 5;
pub const NV_GESTURE_PAGE_PREV: i32 = 6;
pub const NV_GESTURE_SCROLL_UP: i32 = 7;
pub const NV_GESTURE_SCROLL_DOWN: i32 = 8;

pub const ALIGN_LEFT: i32 = 0;
pub const ALIGN_CENTER: i32 = 1;
pub const ALIGN_RIGHT: i32 = 2;

pub fn text(s: &str, fb: &mut Frame, x: i32, y: i32, px: i32, rgb: u32, align: i32, max_w: i32) {
    let Ok(cs) = CString::new(s) else { return };
    unsafe {
        gal_text(
            fb.px.as_mut_ptr(), fb.w, fb.h, fb.stride,
            cs.as_ptr(), x, y, px, rgb, align, max_w,
        );
    }
}

pub fn text_width(s: &str, px: i32) -> i32 {
    let Ok(cs) = CString::new(s) else { return 0 };
    unsafe { gal_text_width(cs.as_ptr(), px) }
}

/// Ảnh đã decode RGBA8888, giải phóng bằng `Drop`.
pub struct DecodedImage {
    pub px: *mut u8,
    pub w: i32,
    pub h: i32,
}

impl DecodedImage {
    pub fn load(path: &std::path::Path) -> Option<Self> {
        let cs = CString::new(path.to_string_lossy().as_bytes()).ok()?;
        let mut w = 0;
        let mut h = 0;
        let px = unsafe { gal_image_load(cs.as_ptr(), &mut w, &mut h) };
        if px.is_null() || w <= 0 || h <= 0 {
            if !px.is_null() {
                unsafe { gal_image_free(px) };
            }
            return None;
        }
        Some(DecodedImage { px, w, h })
    }
}

impl Drop for DecodedImage {
    fn drop(&mut self) {
        if !self.px.is_null() {
            unsafe { gal_image_free(self.px) };
        }
    }
}

/// Khung hình XRGB8888 trỏ trực tiếp vào fb của DRM/host shim.
pub struct Frame {
    pub px: &'static mut [u32],
    pub w: i32,
    pub h: i32,
    pub stride: i32,
}

impl Frame {
    pub unsafe fn from_fb(f: GalFb) -> Option<Self> {
        if f.mem.is_null() || f.w <= 0 || f.h <= 0 || f.stride < f.w {
            return None;
        }
        let len = (f.stride as usize) * (f.h as usize);
        Some(Frame {
            px: std::slice::from_raw_parts_mut(f.mem as *mut u32, len),
            w: f.w,
            h: f.h,
            stride: f.stride,
        })
    }

    pub fn put(&mut self, x: i32, y: i32, c: u32) {
        if x < 0 || y < 0 || x >= self.w || y >= self.h {
            return;
        }
        self.px[(y as usize) * (self.stride as usize) + (x as usize)] = 0xff00_0000 | (c & 0x00ff_ffff);
    }

    pub fn fill(&mut self, x: i32, y: i32, w: i32, h: i32, c: u32) {
        let x0 = x.max(0);
        let y0 = y.max(0);
        let x1 = (x + w).min(self.w);
        let y1 = (y + h).min(self.h);
        let v = 0xff00_0000 | (c & 0x00ff_ffff);
        for py in y0..y1 {
            let off = (py as usize) * (self.stride as usize);
            for px in x0..x1 {
                self.px[off + (px as usize)] = v;
            }
        }
    }

    pub fn round_rect(&mut self, x: i32, y: i32, w: i32, h: i32, r: i32, c: u32) {
        let r = r.max(0).min(w / 2).min(h / 2);
        for py in y.max(0)..(y + h).min(self.h) {
            let dy = if py < y + r {
                y + r - py
            } else if py >= y + h - r {
                py - (y + h - r - 1)
            } else {
                0
            };
            let inset = if dy > 0 && r > 0 {
                let lim = (r * r - dy * dy).max(0) as i32;
                let mut k = 0;
                while k < r && (r - k) * (r - k) > lim {
                    k += 1;
                }
                k
            } else {
                0
            };
            self.fill(x + inset, py, w - 2 * inset, 1, c);
        }
    }

    pub fn circle(&mut self, cx: i32, cy: i32, r: i32, c: u32) {
        for dy in -r..=r {
            let span = ((r * r - dy * dy).max(0) as f32).sqrt() as i32;
            self.fill(cx - span, cy + dy, 2 * span + 1, 1, c);
        }
    }

    /// Ảnh bị khoá bằng mật mã: lấy màu trung bình từng ô lớn rồi pha với
    /// nền tối theo theme (làm mờ mạnh, `docs/ui.md`), không lộ chi tiết.
    pub fn draw_blurred_cover(&mut self, img: &DecodedImage, dst: crate::layout::Rect, block: i32) {
        let (ox, oy, ow, oh) = crate::layout::Geometry::cover(img.w, img.h, dst);
        let src = unsafe { std::slice::from_raw_parts(img.px, (img.w as usize) * (img.h as usize) * 4) };
        let block = block.max(4);
        for by in (0..oh).step_by(block as usize) {
            let bh = block.min(oh - by);
            for bx in (0..ow).step_by(block as usize) {
                let bw = block.min(ow - bx);
                let mut sr = 0u64;
                let mut sg = 0u64;
                let mut sb = 0u64;
                let mut n = 0u64;
                for sy in 0..4 {
                    for sx in 0..4 {
                        let dx = ox + bx + sx * bw / 4;
                        let dy = oy + by + sy * bh / 4;
                        if dx < ox || dx >= ox + ow || dy < oy || dy >= oy + oh {
                            continue;
                        }
                        let ix = ((dx - ox) as i64 * img.w as i64 / ow as i64)
                            .clamp(0, img.w as i64 - 1) as usize;
                        let iy = ((dy - oy) as i64 * img.h as i64 / oh as i64)
                            .clamp(0, img.h as i64 - 1) as usize;
                        let i = (iy * img.w as usize + ix) * 4;
                        sr += src[i] as u64;
                        sg += src[i + 1] as u64;
                        sb += src[i + 2] as u64;
                        n += 1;
                    }
                }
                if n == 0 {
                    continue;
                }
                // 65% màu trung bình + 35% nền tối #1c1714
                let r = ((sr / n) * 65 + 0x1c * 35) / 100;
                let g = ((sg / n) * 65 + 0x17 * 35) / 100;
                let b = ((sb / n) * 65 + 0x14 * 35) / 100;
                let c = ((r as u32) << 16) | ((g as u32) << 8) | (b as u32);
                self.fill(ox + bx, oy + by, bw, bh, c);
            }
        }
    }

    /// Vẽ ảnh RGBA vào `dst` theo kiểu `object-fit: cover` (cắt giữa).
    pub fn draw_cover(&mut self, img: &DecodedImage, dst: crate::layout::Rect) {
        let (ox, oy, ow, oh) = crate::layout::Geometry::cover(img.w, img.h, dst);
        let src = unsafe { std::slice::from_raw_parts(img.px, (img.w as usize) * (img.h as usize) * 4) };
        /* cover() centers an image larger than dst: clip to the tile so the
         * overflow never paints over the date header or a neighbour. */
        let y0 = oy.max(dst.y).max(0);
        let y1 = (oy + oh).min(dst.y + dst.h).min(self.h);
        let x0 = ox.max(dst.x).max(0);
        let x1 = (ox + ow).min(dst.x + dst.w).min(self.w);
        for py in y0..y1 {
            let sy = ((py - oy) as i64 * img.h as i64 / oh as i64).clamp(0, img.h as i64 - 1) as usize;
            for px in x0..x1 {
                let sx = ((px - ox) as i64 * img.w as i64 / ow as i64).clamp(0, img.w as i64 - 1) as usize;
                let i = (sy * img.w as usize + sx) * 4;
                let r = src[i] as u32;
                let g = src[i + 1] as u32;
                let b = src[i + 2] as u32;
                self.px[(py as usize) * (self.stride as usize) + (px as usize)] =
                    0xff00_0000 | (r << 16) | (g << 8) | b;
            }
        }
    }
}
