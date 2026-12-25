//! Bộ sửa ảnh Photon: filter màu, chỉnh sáng/tương phản/bão hoà, cắt tỉ lệ,
//! lật ngang và vẽ nét tay (markup). Thuần Rust, không crate ngoài.

use crate::ffi::DecodedImage;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FilterPreset {
    Original,
    Vivid,
    Warm,
    Cool,
    Bw,
}

impl FilterPreset {
    pub const ALL: [FilterPreset; 5] = [
        FilterPreset::Original,
        FilterPreset::Vivid,
        FilterPreset::Warm,
        FilterPreset::Cool,
        FilterPreset::Bw,
    ];

    pub fn label(self) -> &'static str {
        match self {
            FilterPreset::Original => "Original",
            FilterPreset::Vivid => "Vivid",
            FilterPreset::Warm => "Warm",
            FilterPreset::Cool => "Cool",
            FilterPreset::Bw => "B&W",
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CropRatio {
    Original,
    Square,
    Portrait45,
    Wide169,
}

impl CropRatio {
    pub const ALL: [CropRatio; 4] = [
        CropRatio::Original,
        CropRatio::Square,
        CropRatio::Portrait45,
        CropRatio::Wide169,
    ];

    pub fn label(self) -> &'static str {
        match self {
            CropRatio::Original => "Original",
            CropRatio::Square => "1:1",
            CropRatio::Portrait45 => "4:5",
            CropRatio::Wide169 => "16:9",
        }
    }

    pub fn ratio(self) -> Option<f32> {
        match self {
            CropRatio::Original => None,
            CropRatio::Square => Some(1.0),
            CropRatio::Portrait45 => Some(4.0 / 5.0),
            CropRatio::Wide169 => Some(16.0 / 9.0),
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EditorTool {
    Filters,
    Adjust,
    Crop,
    Markup,
}

impl EditorTool {
    pub const ALL: [EditorTool; 4] = [
        EditorTool::Crop,
        EditorTool::Adjust,
        EditorTool::Filters,
        EditorTool::Markup,
    ];

    pub fn label(self) -> &'static str {
        match self {
            EditorTool::Crop => "Crop",
            EditorTool::Adjust => "Adjust",
            EditorTool::Filters => "Filters",
            EditorTool::Markup => "Markup",
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Stroke {
    pub color: u32,
    pub width: i32,
    /// Toạ độ chu hoá 0..1000 theo chiều ảnh gốc để không lệch khi zoom.
    pub points: Vec<(i32, i32)>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct EditorState {
    pub filter: FilterPreset,
    pub brightness: i32, // 60..160
    pub contrast: i32,   // 60..160
    pub saturation: i32, // 0..200
    pub crop: CropRatio,
    pub flip_h: bool,
    pub tool: EditorTool,
    pub brush: usize,
    pub strokes: Vec<Stroke>,
    pub compare: bool,
}

impl Default for EditorState {
    fn default() -> Self {
        EditorState {
            filter: FilterPreset::Original,
            brightness: 100,
            contrast: 100,
            saturation: 100,
            crop: CropRatio::Original,
            flip_h: false,
            tool: EditorTool::Filters,
            brush: 0,
            strokes: Vec::new(),
            compare: false,
        }
    }
}

impl EditorState {
    pub fn is_default(&self) -> bool {
        self.filter == FilterPreset::Original
            && self.brightness == 100
            && self.contrast == 100
            && self.saturation == 100
            && self.crop == CropRatio::Original
            && !self.flip_h
            && self.strokes.is_empty()
    }

    pub fn brush_colors() -> [u32; 4] {
        [0xf3a7_c7, 0xa9d1_f0, 0xf4d0_6f, 0xf5f1_ec]
    }

    pub fn brush_color(&self) -> u32 {
        Self::brush_colors()[self.brush.min(3)]
    }

    /// Vùng cắt tâm theo tỉ lệ (toạ độ ảnh gốc).
    pub fn crop_box(&self, w: i32, h: i32) -> (i32, i32, i32, i32) {
        let Some(r) = self.crop.ratio() else { return (0, 0, w, h) };
        let cur = w as f32 / h.max(1) as f32;
        if cur > r {
            let nw = (h as f32 * r).round() as i32;
            ((w - nw) / 2, 0, nw, h)
        } else {
            let nh = (w as f32 / r).round() as i32;
            (0, (h - nh) / 2, w, nh)
        }
    }
}

/// Áp dụng toàn bộ pipeline chỉnh sửa, trả RGBA8888 + kích thước mới.
pub fn render_edited(src: &DecodedImage, ed: &EditorState) -> (Vec<u8>, i32, i32) {
    let (cx, cy, cw, ch) = ed.crop_box(src.w, src.h);
    let input = unsafe {
        std::slice::from_raw_parts(src.px, (src.w as usize) * (src.h as usize) * 4)
    };
    let mut out = vec![0u8; (cw as usize) * (ch as usize) * 4];

    let bright = ed.brightness as f32 / 100.0;
    let contrast = ed.contrast as f32 / 100.0;
    let sat = ed.saturation as f32 / 100.0;

    for y in 0..ch {
        for x in 0..cw {
            let sx = if ed.flip_h { src.w - 1 - (cx + x) } else { cx + x };
            let sy = cy + y;
            let si = (sy as usize * src.w as usize + sx as usize) * 4;
            let di = (y as usize * cw as usize + x as usize) * 4;
            let mut r = input[si] as f32 / 255.0;
            let mut g = input[si + 1] as f32 / 255.0;
            let mut b = input[si + 2] as f32 / 255.0;

            // Filter preset (phản ánh CSS filter của Photon).
            match ed.filter {
                FilterPreset::Original => {}
                FilterPreset::Vivid => {
                    let l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                    r = l + (r - l) * 1.5;
                    g = l + (g - l) * 1.5;
                    b = l + (b - l) * 1.5;
                    r = (r - 0.5) * 1.1 + 0.5;
                    g = (g - 0.5) * 1.1 + 0.5;
                    b = (b - 0.5) * 1.1 + 0.5;
                }
                FilterPreset::Warm => {
                    // sepia(.22) + saturation(1.3) + hue-rotate(-8deg)
                    let sr = 0.393 * r + 0.769 * g + 0.189 * b;
                    let sg = 0.349 * r + 0.686 * g + 0.168 * b;
                    let sb = 0.272 * r + 0.534 * g + 0.131 * b;
                    r = r * 0.78 + sr * 0.22;
                    g = g * 0.78 + sg * 0.22;
                    b = b * 0.78 + sb * 0.22;
                    let l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                    r = l + (r - l) * 1.25;
                    g = l + (g - l) * 1.25;
                    b = l + (b - l) * 1.25;
                    r *= 1.04;
                    b *= 0.94;
                }
                FilterPreset::Cool => {
                    let l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                    r = l + (r - l) * 1.05;
                    g = l + (g - l) * 1.05;
                    b = l + (b - l) * 1.05;
                    r *= 0.96;
                    b *= 1.07;
                }
                FilterPreset::Bw => {
                    let l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                    r = (l - 0.5) * 1.08 + 0.5;
                    g = r;
                    b = r;
                }
            }

            // Brightness / Contrast / Saturation (thứ tự như CSS filter).
            r *= bright;
            g *= bright;
            b *= bright;
            r = (r - 0.5) * contrast + 0.5;
            g = (g - 0.5) * contrast + 0.5;
            b = (b - 0.5) * contrast + 0.5;
            let l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            r = l + (r - l) * sat;
            g = l + (g - l) * sat;
            b = l + (b - l) * sat;

            out[di] = (r.clamp(0.0, 1.0) * 255.0) as u8;
            out[di + 1] = (g.clamp(0.0, 1.0) * 255.0) as u8;
            out[di + 2] = (b.clamp(0.0, 1.0) * 255.0) as u8;
            out[di + 3] = 255;
        }
    }
    draw_strokes(&mut out, cw, ch, ed);
    (out, cw, ch)
}

fn draw_strokes(buf: &mut [u8], w: i32, h: i32, ed: &EditorState) {
    let (cx, cy, cw, ch) = ed.crop_box(w, h);
    let _ = (cx, cy, cw, ch);
    for s in &ed.strokes {
        let cr = (s.color >> 16) & 0xff;
        let cg = (s.color >> 8) & 0xff;
        let cb = s.color & 0xff;
        let rad = (s.width.max(2) / 2).max(1);
        for pair in s.points.windows(2) {
            let x0 = pair[0].0 as f32 * w as f32 / 1000.0;
            let y0 = pair[0].1 as f32 * h as f32 / 1000.0;
            let x1 = pair[1].0 as f32 * w as f32 / 1000.0;
            let y1 = pair[1].1 as f32 * h as f32 / 1000.0;
            let steps = ((x1 - x0).abs() + (y1 - y0).abs()).ceil() as i32 + 1;
            for k in 0..=steps.max(1) {
                let t = k as f32 / steps.max(1) as f32;
                let px = (x0 + (x1 - x0) * t).round() as i32;
                let py = (y0 + (y1 - y0) * t).round() as i32;
                for dy in -rad..=rad {
                    for dx in -rad..=rad {
                        if dx * dx + dy * dy > rad * rad {
                            continue;
                        }
                        let x = px + dx;
                        let y = py + dy;
                        if x < 0 || y < 0 || x >= w || y >= h {
                            continue;
                        }
                        let i = (y as usize * w as usize + x as usize) * 4;
                        buf[i] = cr as u8;
                        buf[i + 1] = cg as u8;
                        buf[i + 2] = cb as u8;
                        buf[i + 3] = 255;
                    }
                }
            }
        }
    }
}

/// Fit ảnh vào `dst` giữ tỉ lệ (không cắt).
pub fn fit_rect_into(img_w: i32, img_h: i32, dst: crate::layout::Rect) -> crate::layout::Rect {
    let scale = (dst.w as f32 / img_w.max(1) as f32).min(dst.h as f32 / img_h.max(1) as f32);
    let w = (img_w as f32 * scale) as i32;
    let h = (img_h as f32 * scale) as i32;
    crate::layout::Rect { x: dst.x + (dst.w - w) / 2, y: dst.y + (dst.h - h) / 2, w, h }
}

/// RGBA8888 -> `Frame` nhanh (dùng cho preview editor).
pub fn blit_rgba(frame: &mut crate::ffi::Frame, buf: &[u8], w: i32, h: i32, dst: crate::layout::Rect) {
    let (ox, oy, ow, oh) = crate::layout::Geometry::cover(w, h, dst);
    for py in oy.max(0)..(oy + oh).min(frame.h) {
        let sy = ((py - oy) as i64 * h as i64 / oh as i64).clamp(0, h as i64 - 1) as usize;
        for px in ox.max(0)..(ox + ow).min(frame.w) {
            let sx = ((px - ox) as i64 * w as i64 / ow as i64).clamp(0, w as i64 - 1) as usize;
            let i = (sy * w as usize + sx) * 4;
            frame.px[(py as usize) * (frame.stride as usize) + (px as usize)] =
                0xff00_0000 | ((buf[i] as u32) << 16) | ((buf[i + 1] as u32) << 8) | (buf[i + 2] as u32);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn crop_boxes() {
        let ed = EditorState::default();
        assert_eq!(ed.crop_box(4000, 3000), (0, 0, 4000, 3000));
        let mut sq = ed.clone();
        sq.crop = CropRatio::Square;
        assert_eq!(sq.crop_box(4000, 3000), (500, 0, 3000, 3000));
        let mut wide = ed.clone();
        wide.crop = CropRatio::Wide169;
        let (_, _, cw, ch) = wide.crop_box(4000, 3000);
        assert!(cw as f32 / ch as f32 > 1.7);
    }

    #[test]
    fn filters_change_pixels() {
        let dir = std::env::temp_dir().join(format!("nova_editor_{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("in.png");
        let mut img = vec![0u8; 4 * 4 * 4];
        for p in img.chunks_exact_mut(4) {
            p[0] = 200; p[1] = 100; p[2] = 50; p[3] = 255;
        }
        assert!(crate::ffi::save_png(&path, &img, 4, 4));
        let d = DecodedImage::load(&path).unwrap();
        let mut ed = EditorState::default();
        let (base, _, _) = render_edited(&d, &ed);
        ed.filter = FilterPreset::Bw;
        let (bw, _, _) = render_edited(&d, &ed);
        assert_eq!(bw[0], bw[1]);
        assert_eq!(bw[1], bw[2]);
        assert_ne!(base[0], base[2]);
        ed.filter = FilterPreset::Original;
        ed.strokes.push(Stroke { color: 0xff0000, width: 10, points: vec![(100, 100), (900, 900)] });
        let (marked, _, _) = render_edited(&d, &ed);
        assert_eq!(marked[0], 0xff);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
