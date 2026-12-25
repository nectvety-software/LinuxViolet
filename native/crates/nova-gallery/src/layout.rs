//! Bố cục Photon trên lưới dp của NovaLinux.
//!
//! Tránh vùng cử chỉ hệ thống: thanh trạng thái đỉnh, dải Home/Recents đáy
//! và cạnh Back. Mọi toạ độ đều tính từ một `Geometry` chung cho cả vẽ và
//! hit-test (không nhân đôi toạ độ trong handler).

use crate::theme::{dp, unit, SAFE_GESTURE_PX};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Rect {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
}

impl Rect {
    pub fn contains(self, x: i32, y: i32) -> bool {
        x >= self.x && y >= self.y && x < self.x + self.w && y < self.y + self.h
    }
}

pub fn gutter(u: i32) -> i32 {
    dp(22, u)
}

#[derive(Clone, Copy, Debug)]
pub struct Geometry {
    pub w: i32,
    pub h: i32,
    pub u: i32,
    pub margin: i32,
    pub header_h: i32,
    pub status_h: i32,
    pub icon_btn: i32,
    pub dock_h: i32,
    pub dock_y: i32,
    pub dock_x: i32,
    pub dock_w: i32,
    pub gap: i32,
    pub columns: u8,
}

impl Geometry {
    pub fn new(w: i32, h: i32, columns: u8) -> Self {
        let u = unit(w.max(1) as u32, h.max(1) as u32) as i32;
        let margin = dp(16, u);
        let status_h = crate::ffi::status_height();
        let header_h = status_h + dp(56, u);
        let icon_btn = dp(15, u); // ~45 px @ u=3 (Photon .icon-btn ≈ 43px/430)
        let dock_h = dp(40, u);   // ~120 px @ u=3 (Photon .dock ≈ 47px/430)
        let dock_y = h - SAFE_GESTURE_PX - dp(18, u) - dock_h;
        let dock_x = margin;
        let dock_w = w - 2 * margin;
        Geometry {
            w,
            h,
            u,
            margin,
            header_h,
            status_h,
            icon_btn,
            dock_h,
            dock_y,
            dock_x,
            dock_w,
            gap: dp(2, u),
            columns: columns.clamp(2, 6),
        }
    }

    pub fn header(&self) -> Rect {
        Rect { x: 0, y: 0, w: self.w, h: self.header_h }
    }

    pub fn filter_button(&self) -> Rect {
        let s = self.icon_btn;
        Rect { x: self.w - self.margin - 2 * s - dp(3, self.u), y: self.status_h + dp(8, self.u), w: s, h: s }
    }

    pub fn settings_button(&self) -> Rect {
        let s = self.icon_btn;
        Rect { x: self.w - self.margin - s, y: self.status_h + dp(8, self.u), w: s, h: s }
    }

    pub fn content(&self) -> Rect {
        Rect {
            x: 0,
            y: self.header_h,
            w: self.w,
            h: (self.dock_y - self.header_h).max(0),
        }
    }

    /// Dock nổi với 4 tab (Photos / Albums / Collections / Search).
    pub fn dock(&self) -> Rect {
        Rect { x: self.dock_x, y: self.dock_y, w: self.dock_w, h: self.dock_h }
    }

    pub fn dock_tab(&self, index: usize) -> Rect {
        let n = crate::theme::DOCK_TABS.len();
        let pad = dp(3, self.u);
        let tw = (self.dock_w - 2 * pad - dp(3, self.u) * (n as i32 - 1)) / n as i32;
        Rect {
            x: self.dock_x + pad + index as i32 * (tw + dp(3, self.u)),
            y: self.dock_y + dp(3, self.u),
            w: tw,
            h: self.dock_h - 2 * dp(3, self.u),
        }
    }

    pub fn dock_tab_at(&self, x: i32, y: i32) -> Option<usize> {
        (0..crate::theme::DOCK_TABS.len()).find(|&i| self.dock_tab(i).contains(x, y))
    }

    pub fn cell_size(&self) -> i32 {
        let g = self.gap;
        let n = self.columns as i32;
        (self.w - 2 * self.margin - g * (n - 1)) / n
    }

    /// Ô ảnh thứ `slot` (tính từ đầu vùng cuộn content).
    pub fn tile(&self, slot: usize, scroll_y: i32) -> Rect {
        let n = self.columns as i32;
        let c = self.cell_size();
        let row = slot as i32 / n;
        let col = slot as i32 % n;
        Rect {
            x: self.margin + col * (c + self.gap),
            y: self.content().y + row * (c + self.gap) - scroll_y,
            w: c,
            h: c,
        }
    }

    /// Chiều cao phần nội dung lưới cho `count` ảnh + `groups` tiêu đề ngày.
    pub fn grid_height(&self, count: usize, groups: usize) -> i32 {
        let n = self.columns as i32;
        let rows = (count as i32 + n - 1) / n;
        let c = self.cell_size();
        let day_h = dp(30, self.u);
        let tail = dp(48, self.u);
        rows * (c + self.gap) + groups as i32 * day_h + tail
    }

    pub fn max_scroll(&self, content_h: i32) -> i32 {
        (content_h - self.content().h).max(0)
    }

    /// Thanh action-bar 5 nút của Viewer/Editor (phía trên dải cử chỉ).
    pub fn action_bar(&self) -> Rect {
        Rect {
            x: gutter(self.u),
            y: self.h - SAFE_GESTURE_PX - dp(68, self.u),
            w: self.w - 2 * gutter(self.u),
            h: dp(56, self.u),
        }
    }

    pub fn action_button(&self, i: usize, n: usize) -> Rect {
        let b = self.action_bar();
        let step = b.w / n.max(1) as i32;
        let s = dp(42, self.u);
        Rect {
            x: b.x + i as i32 * step + (step - s) / 2,
            y: b.y + (b.h - s) / 2,
            w: s,
            h: s,
        }
    }

    /// Khu vực hiển thị ảnh của Viewer (giữa topbar và action-bar).
    pub fn stage(&self) -> Rect {
        Rect {
            x: dp(6, self.u),
            y: self.status_h + dp(60, self.u),
            w: self.w - dp(12, self.u),
            h: self.action_bar().y - self.status_h - dp(72, self.u),
        }
    }

    /// Ảnh full-screen: fit trong vùng an toàn (không đè status bar / gesture).
    pub fn viewer_rect(&self, img_w: i32, img_h: i32) -> Rect {
        let area = self.stage();
        if img_w <= 0 || img_h <= 0 {
            return area;
        }
        let scale = (area.w as f32 / img_w as f32).min(area.h as f32 / img_h as f32);
        let w = (img_w as f32 * scale) as i32;
        let h = (img_h as f32 * scale) as i32;
        Rect { x: area.x + (area.w - w) / 2, y: area.y + (area.h - h) / 2, w, h }
    }

    /// Ảnh thumbnail cover (cắt giữa theo tỉ lệ như `object-fit: cover`).
    pub fn cover(src_w: i32, src_h: i32, dst: Rect) -> (i32, i32, i32, i32) {
        if src_w <= 0 || src_h <= 0 {
            return (dst.x, dst.y, dst.w, dst.h);
        }
        let scale = (dst.w as f32 / src_w as f32).max(dst.h as f32 / src_h as f32);
        let w = (src_w as f32 * scale) as i32;
        let h = (src_h as f32 * scale) as i32;
        (dst.x + (dst.w - w) / 2, dst.y + (dst.h - h) / 2, w, h)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn geometry_respects_safe_areas() {
        let g = Geometry::new(1080, 2340, 4);
        assert_eq!(g.u, 3);
        assert_eq!(g.cell_size(), (1080 - 96 - 18) / 4);
        assert_eq!(g.tile(0, 0).x, g.margin);
        assert_eq!(g.tile(1, 0).x, g.margin + g.cell_size() + g.gap);
        assert_eq!(g.tile(4, 0).y, g.tile(0, 0).y + g.cell_size() + g.gap);
        assert!(g.dock().y + g.dock().h <= 2340 - SAFE_GESTURE_PX);
        assert!(g.header().h >= g.status_h);
        assert_eq!(g.dock_tab_at(g.dock_tab(2).x + 5, g.dock_tab(2).y + 5), Some(2));
        assert_eq!(g.dock_tab_at(10, 10), None);
    }

    #[test]
    fn viewer_fits_content() {
        let g = Geometry::new(1080, 2340, 4);
        let r = g.viewer_rect(4000, 3000);
        assert_eq!(r.w * 3, r.h * 4);
        assert!(r.y >= g.status_h);
        assert!(r.y + r.h <= g.dock_y);
    }
}
