//! RGB565 canvas and tiny drawing primitives for the native UI.

use crate::font8x8::FONT8X8;

pub const fn rgb(r: u8, g: u8, b: u8) -> u16 {
    (((r as u16) >> 3) << 11) | (((g as u16) >> 2) << 5) | ((b as u16) >> 3)
}

pub struct Canvas {
    pub w: usize,
    pub h: usize,
    pub px: Vec<u16>,
}

pub fn isqrt(value: u32) -> u32 {
    let mut root = 0u32;
    let mut bit = 1u32 << 30;
    let mut v = value;
    while bit > v {
        bit >>= 2;
    }
    while bit != 0 {
        if v >= root + bit {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    root
}

/// Row span of a rounded rect (same rule as qeaf_rounded_rect_row).
pub fn rounded_row(
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    mut radius: i32,
    py: i32,
) -> Option<(i32, i32)> {
    if w <= 0 || h <= 0 || py < y || py >= y + h {
        return None;
    }
    if radius < 0 {
        radius = 0;
    }
    if radius > w / 2 {
        radius = w / 2;
    }
    if radius > h / 2 {
        radius = h / 2;
    }
    let mut dy = 0;
    if py < y + radius {
        dy = y + radius - py;
    } else if py >= y + h - radius {
        dy = py - (y + h - radius - 1);
    }
    let mut inset = 0;
    if dy > 0 && radius > 0 {
        let limit = ((radius * radius - dy * dy).max(0)) as u32;
        while inset < radius {
            let dx = radius - inset;
            if (dx * dx) as u32 <= limit {
                break;
            }
            inset += 1;
        }
    }
    let left = x + inset;
    let right = x + w - inset;
    if left < right {
        Some((left, right))
    } else {
        None
    }
}

impl Canvas {
    pub fn new(w: usize, h: usize, bg: u16) -> Self {
        Canvas { w, h, px: vec![bg; w * h] }
    }

    pub fn clear(&mut self, color: u16) {
        self.px.fill(color);
    }

    pub fn put(&mut self, x: i32, y: i32, color: u16) {
        if x < 0 || y < 0 || x as usize >= self.w || y as usize >= self.h {
            return;
        }
        self.px[y as usize * self.w + x as usize] = color;
    }

    pub fn fill_rect(&mut self, x: i32, y: i32, w: i32, h: i32, color: u16) {
        for py in y.max(0)..(y + h).min(self.h as i32) {
            for px in x.max(0)..(x + w).min(self.w as i32) {
                self.put(px, py, color);
            }
        }
    }

    pub fn rounded_rect(&mut self, x: i32, y: i32, w: i32, h: i32, r: i32, color: u16) {
        for py in y.max(0)..(y + h).min(self.h as i32) {
            if let Some((l, rr)) = rounded_row(x, y, w, h, r, py) {
                for px in l.max(0)..rr.min(self.w as i32) {
                    self.put(px, py, color);
                }
            }
        }
    }

    pub fn outline(&mut self, x: i32, y: i32, w: i32, h: i32, r: i32, t: i32, color: u16) {
        for py in y..y + h {
            if let Some((l, rr)) = rounded_row(x, y, w, h, r, py) {
                let edge = py < y + t || py >= y + h - t;
                if edge {
                    for px in l..rr {
                        self.put(px, py, color);
                    }
                } else {
                    for px in l..l + t {
                        self.put(px, py, color);
                    }
                    for px in rr - t..rr {
                        self.put(px, py, color);
                    }
                }
            }
        }
    }

    pub fn glyph(&mut self, x: i32, y: i32, scale: i32, color: u16, ch: char) {
        let cp = ch as u32;
        if !(32..127).contains(&cp) {
            // Keep a placeholder for non-ASCII: the 8x8 font is ASCII only.
            self.glyph(x, y, scale, color, '?');
            return;
        }
        let g = &FONT8X8[(cp - 32) as usize];
        for (row, bits) in g.iter().enumerate() {
            for col in 0..8 {
                if bits & (0x80 >> col) != 0 {
                    self.fill_rect(
                        x + col * scale,
                        y + row as i32 * scale,
                        scale,
                        scale,
                        color,
                    );
                }
            }
        }
    }

    pub fn text(&mut self, x: i32, y: i32, scale: i32, color: u16, text: &str) {
        let mut cx = x;
        for ch in text.chars() {
            self.glyph(cx, y, scale, color, ch);
            cx += 8 * scale;
        }
    }

    pub fn text_width(scale: i32, text: &str) -> i32 {
        text.chars().count() as i32 * 8 * scale
    }

    pub fn text_centered(&mut self, cx: i32, y: i32, scale: i32, color: u16, text: &str) {
        let w = Self::text_width(scale, text);
        self.text(cx - w / 2, y, scale, color, text);
    }

    /// Binary PPM (P6) for host previews.
    pub fn to_ppm(&self) -> Vec<u8> {
        let mut out = format!("P6\n{} {}\n255\n", self.w, self.h).into_bytes();
        for v in &self.px {
            let r = ((v >> 11) & 0x1F) as u8;
            let g = ((v >> 5) & 0x3F) as u8;
            let b = (v & 0x1F) as u8;
            out.push((r << 3) | (r >> 2));
            out.push((g << 2) | (g >> 4));
            out.push((b << 3) | (b >> 2));
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn draws_inside_bounds_only() {
        let mut c = Canvas::new(20, 10, 0);
        c.fill_rect(-5, -5, 10, 10, 1);
        c.rounded_rect(15, 5, 10, 10, 4, 2);
        c.text(18, 8, 1, 3, "AB");
        assert_eq!(c.px[0], 1);
        assert_eq!(c.px[20 * 5 + 19], 2);
    }

    #[test]
    fn rounded_corners_are_inset() {
        let mut c = Canvas::new(20, 20, 0);
        c.rounded_rect(0, 0, 20, 20, 8, 1);
        assert_eq!(c.px[0], 0);
        assert_eq!(c.px[10], 1);
        assert_eq!(c.px[10 * 20 + 10], 1);
    }

    #[test]
    fn text_metrics_match_drawing() {
        let mut c = Canvas::new(64, 16, 0);
        c.text(0, 0, 1, 1, "A");
        assert_eq!(Canvas::text_width(1, "A"), 8);
        assert!(c.px[..8].iter().any(|v| *v == 1));
    }

    #[test]
    fn ppm_header() {
        let c = Canvas::new(2, 1, rgb(255, 0, 0));
        let ppm = c.to_ppm();
        assert!(ppm.starts_with(b"P6\n2 1\n255\n"));
        assert_eq!(ppm.len(), 11 + 6);
    }
}
