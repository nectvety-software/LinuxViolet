//! Text shaping with the bundled DejaVu fonts: measuring, line breaking and
//! anti-aliased glyph blitting into a tiny-skia pixmap. The fonts are
//! embedded so the headless renderer works on a device with no fontconfig.

use std::sync::OnceLock;

use ab_glyph::{Font, FontArc, PxScale, ScaleFont, point};
use tiny_skia::Pixmap;

static FONTS: OnceLock<Fonts> = OnceLock::new();

pub struct Fonts {
    regular: FontArc,
    bold: FontArc,
}

pub fn fonts() -> &'static Fonts {
    FONTS.get_or_init(Fonts::load)
}

impl Fonts {
    fn load() -> Self {
        let regular = FontArc::try_from_slice(include_bytes!("../../assets/DejaVuSans.ttf"))
            .expect("bundled DejaVuSans.ttf");
        let bold = FontArc::try_from_slice(include_bytes!("../../assets/DejaVuSans-Bold.ttf"))
            .expect("bundled DejaVuSans-Bold.ttf");
        Self { regular, bold }
    }

    fn face(&self, bold: bool) -> &FontArc {
        if bold {
            &self.bold
        } else {
            &self.regular
        }
    }

    /// Advance width of a single line.
    pub fn width(&self, text: &str, size_px: f32, bold: bool) -> f32 {
        let font = self.face(bold).as_scaled(PxScale::from(size_px));
        text.chars().map(|c| font.h_advance(font.scaled_glyph(c).id)).sum()
    }

    pub fn ascent(&self, size_px: f32, bold: bool) -> f32 {
        self.face(bold).as_scaled(PxScale::from(size_px)).ascent()
    }

    pub fn descent(&self, size_px: f32, bold: bool) -> f32 {
        self.face(bold).as_scaled(PxScale::from(size_px)).descent()
    }

    /// Greedy word wrap for a paragraph at `max_w` pixels.
    pub fn wrap(&self, text: &str, size_px: f32, bold: bool, max_w: f32) -> Vec<String> {
        let max_w = max_w.max(1.0);
        let mut lines = Vec::new();
        for paragraph in text.split('\n') {
            let mut line = String::new();
            for word in paragraph.split_whitespace() {
                let candidate = if line.is_empty() {
                    word.to_string()
                } else {
                    format!("{line} {word}")
                };
                if self.width(&candidate, size_px, bold) <= max_w || line.is_empty() {
                    line = candidate;
                    continue;
                }
                lines.push(std::mem::take(&mut line));
                line = word.to_string();
            }
            lines.push(line);
        }
        if lines.is_empty() {
            lines.push(String::new());
        }
        lines
    }

    /// Draw one line with its baseline at `baseline_y`. Returns the advance.
    pub fn draw_line(
        &self,
        pixmap: &mut Pixmap,
        x: f32,
        baseline_y: f32,
        text: &str,
        size_px: f32,
        color: [u8; 4],
        bold: bool,
    ) -> f32 {
        let font = self.face(bold).as_scaled(PxScale::from(size_px));
        let mut caret = x;
        for ch in text.chars() {
            let mut glyph = font.scaled_glyph(ch);
            glyph.position = point(caret, baseline_y);
            let advance = font.h_advance(glyph.id);
            if let Some(outlined) = font.outline_glyph(glyph) {
                let bounds = outlined.px_bounds();
                outlined.draw(|gx, gy, coverage| {
                    let px = bounds.min.x as i32 + gx as i32;
                    let py = bounds.min.y as i32 + gy as i32;
                    blend(pixmap, px, py, color, coverage);
                });
            }
            caret += advance;
        }
        caret - x
    }
}

fn blend(pixmap: &mut Pixmap, x: i32, y: i32, src: [u8; 4], coverage: f32) {
    if x < 0 || y < 0 {
        return;
    }
    let (x, y) = (x as u32, y as u32);
    if x >= pixmap.width() || y >= pixmap.height() {
        return;
    }
    let a_src = (src[3] as f32 / 255.0) * coverage.clamp(0.0, 1.0);
    if a_src <= 0.0 {
        return;
    }
    let idx = ((y * pixmap.width() + x) * 4) as usize;
    let data = pixmap.data_mut();
    for i in 0..3 {
        let dst = data[idx + i] as f32;
        let out = src[i] as f32 * a_src + dst * (1.0 - a_src);
        data[idx + i] = out.round().clamp(0.0, 255.0) as u8;
    }
    let dst_a = data[idx + 3] as f32;
    data[idx + 3] = (255.0 * a_src + dst_a * (1.0 - a_src)).round().clamp(0.0, 255.0) as u8;
}
