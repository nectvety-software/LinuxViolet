//! Viewport transform: maps document (CSS px) coordinates to screen pixels.
//!
//! The transform folds together page scroll, page zoom (`page_scale`),
//! screen rotation (portrait / landscape) and the soft-keyboard inset used by
//! toolbar placement. Keeping it in one place means hit-testing, highlight
//! rectangles and handles all stay consistent when any of those change.

use crate::geom::{Affine, Point, Rect, Size};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Rotation {
    /// Natural portrait orientation.
    Deg0,
    /// Landscape, 90 degrees clockwise.
    Deg90,
    /// Upside-down portrait.
    Deg180,
    /// Landscape, 90 degrees counter-clockwise.
    Deg270,
}

impl Rotation {
    pub fn is_landscape(self) -> bool {
        matches!(self, Rotation::Deg90 | Rotation::Deg270)
    }
}

/// Screen-space viewport of the web content window.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Viewport {
    /// Screen rectangle of the content window (device pixels).
    pub content: Rect,
    /// Document-space scroll offset, in CSS pixels before zoom.
    pub scroll: Point,
    /// Page zoom: 1.0 = 100 %, 1.5 = 150 %, ...
    pub page_scale: f32,
    /// Current screen rotation.
    pub rotation: Rotation,
    /// Screen pixels at the bottom of `content` covered by the soft keyboard.
    pub ime_inset: f32,
}

impl Viewport {
    pub fn new(content: Rect) -> Self {
        Viewport {
            content,
            scroll: Point::ZERO,
            page_scale: 1.0,
            rotation: Rotation::Deg0,
            ime_inset: 0.0,
        }
    }

    pub fn with_scroll(mut self, x: f32, y: f32) -> Self {
        self.scroll = Point::new(x, y);
        self
    }

    pub fn with_scale(mut self, scale: f32) -> Self {
        self.page_scale = scale.max(0.01);
        self
    }

    pub fn with_rotation(mut self, rotation: Rotation) -> Self {
        self.rotation = rotation;
        self
    }

    pub fn with_ime_inset(mut self, inset: f32) -> Self {
        self.ime_inset = inset.max(0.0);
        self
    }

    /// Size of the unrotated layout viewport in screen pixels. For landscape
    /// rotations the page is laid out with the window dimensions swapped.
    pub fn layout_px_size(&self) -> Size {
        if self.rotation.is_landscape() {
            Size::new(self.content.h, self.content.w)
        } else {
            Size::new(self.content.w, self.content.h)
        }
    }

    /// Size of the layout viewport in CSS pixels (after zoom and rotation).
    pub fn layout_css_size(&self) -> Size {
        let s = self.page_scale;
        let px = self.layout_px_size();
        Size::new(px.w / s, px.h / s)
    }

    /// Screen rectangle usable by UI overlays (content minus the soft-keyboard
    /// inset at the bottom).
    pub fn usable_rect(&self) -> Rect {
        let h = (self.content.h - self.ime_inset).max(0.0);
        Rect::new(self.content.x, self.content.y, self.content.w, h)
    }

    /// Document CSS point -> screen point.
    pub fn doc_to_screen(&self, p: Point) -> Point {
        self.doc_to_screen_affine().apply(p)
    }

    /// Screen point -> document CSS point.
    pub fn screen_to_doc(&self, p: Point) -> Point {
        self.screen_to_doc_affine().apply(p)
    }

    /// Document CSS rectangle -> bounding screen rectangle.
    pub fn doc_to_screen_rect(&self, r: Rect) -> Rect {
        self.doc_to_screen_affine().apply_rect(r)
    }

    /// Screen rectangle -> bounding document CSS rectangle.
    pub fn screen_to_doc_rect(&self, r: Rect) -> Rect {
        self.screen_to_doc_affine().apply_rect(r)
    }

    /// The visible region of the document in document CSS pixels.
    pub fn visible_doc_rect(&self) -> Rect {
        self.screen_to_doc_rect(self.content)
    }

    /// Affine mapping document CSS coordinates to screen pixels, combining
    /// zoom, scroll, rotation and the content window origin.
    pub fn doc_to_screen_affine(&self) -> Affine {
        let s = self.page_scale;
        let c = self.content;
        let sx = self.scroll.x;
        let sy = self.scroll.y;
        match self.rotation {
            Rotation::Deg0 => Affine {
                a: s,
                b: 0.0,
                c: 0.0,
                d: s,
                e: c.x - s * sx,
                f: c.y - s * sy,
            },
            Rotation::Deg90 => Affine {
                // rx = content.w - s*(y - sy); ry = s*(x - sx)
                a: 0.0,
                b: s,
                c: -s,
                d: 0.0,
                e: c.x + c.w + s * sy,
                f: c.y - s * sx,
            },
            Rotation::Deg180 => Affine {
                // rx = content.w - s*(x - sx); ry = content.h - s*(y - sy)
                a: -s,
                b: 0.0,
                c: 0.0,
                d: -s,
                e: c.x + c.w + s * sx,
                f: c.y + c.h + s * sy,
            },
            Rotation::Deg270 => Affine {
                // rx = s*(y - sy); ry = content.h - s*(x - sx)
                a: 0.0,
                b: -s,
                c: s,
                d: 0.0,
                e: c.x - s * sy,
                f: c.y + c.h + s * sx,
            },
        }
    }

    pub fn screen_to_doc_affine(&self) -> Affine {
        self.doc_to_screen_affine()
            .inverse()
            .unwrap_or(Affine::IDENTITY)
    }
}
