//! Software rasterizer: paints layout boxes and their text into a tiny-skia
//! pixmap and returns the RGBA buffer. GPU backends plug in behind the same
//! trait in `graphics`.

use crate::engine::css::Align;
use crate::engine::layout::{Layout, LINE_HEIGHT_RATIO};
use crate::graphics::text::fonts;
use tiny_skia::{Color, Paint, Pixmap, Rect, Transform};

pub const DEFAULT_TEXT: [u8; 4] = [0x18, 0x18, 0x18, 0xff];

pub struct Frame {
    pub width: u32,
    pub height: u32,
    pub pixmap: Pixmap,
}

pub fn rasterize(layout: &Layout, width: u32, height: u32, bg: [u8; 4]) -> Frame {
    let mut pixmap = Pixmap::new(width, height).expect("valid pixmap size");
    pixmap.fill(Color::from_rgba8(bg[0], bg[1], bg[2], bg[3]));
    let text_engine = fonts();
    for item in &layout.items {
        if let Some(bg) = item.style.background {
            let mut paint = Paint::default();
            paint.set_color(Color::from_rgba8(bg[0], bg[1], bg[2], bg[3]));
            if let Some(rect) = Rect::from_xywh(item.x, item.y, item.w, item.h) {
                pixmap.fill_rect(rect, &paint, Transform::identity(), None);
            }
        }
        let Some(text) = item.text.as_deref() else { continue };
        let font_px = item.style.font_size_px.unwrap_or(crate::engine::layout::DEFAULT_FONT_PX);
        let bold = item.style.bold;
        let color = item.style.color.unwrap_or(DEFAULT_TEXT);
        let line_h = font_px * LINE_HEIGHT_RATIO;
        let ascent = text_engine.ascent(font_px, bold);
        let lines = text_engine.wrap(text, font_px, bold, item.w);
        for (i, line) in lines.iter().enumerate() {
            if line.is_empty() {
                continue;
            }
            let mut x = item.x;
            let line_w = text_engine.width(line, font_px, bold);
            match item.style.text_align {
                Some(Align::Center) => x += (item.w - line_w) / 2.0,
                Some(Align::Right) => x += item.w - line_w,
                _ => {}
            }
            let baseline = item.y + i as f32 * line_h + ascent;
            text_engine.draw_line(&mut pixmap, x, baseline, line, font_px, color, bold);
        }
    }
    Frame { width, height, pixmap }
}

impl Frame {
    pub fn png(&self) -> Result<Vec<u8>, String> {
        self.pixmap
            .encode_png()
            .map_err(|e| format!("png encode: {e}"))
    }

    pub fn rgba(&self) -> &[u8] {
        self.pixmap.data()
    }
}
