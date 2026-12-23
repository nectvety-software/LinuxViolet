//! Visual viewport zoom & layout (page) zoom model.
//!
//! Two independent zoom layers are kept apart on purpose:
//!
//! * [`ViewportZoom::visual_scale`] — **visual viewport zoom** (`pinch_scale`).
//!   Applied by the compositor as a GPU transform on the already rasterised
//!   page; no DOM re-layout happens per frame, so a pinch stays at 60 FPS on
//!   the Adreno 612. It is anchored at the pinch / double-tap focal point.
//! * [`ViewportZoom::page_zoom`] — **layout / page zoom** (75 / 100 / 125 /
//!   150 %). The engine re-lays out the document at the new CSS viewport
//!   width ("fit width"); the caller supplies the new laid-out content size
//!   via [`ViewportZoom::set_page_zoom_anchored`].
//!
//! Both layers collapse into one effective transform:
//!
//! ```text
//! total_scale = page_zoom * visual_scale
//! screen      = layout_to_screen((doc - (scroll + overscroll)) * total_scale)
//! ```
//!
//! [`ViewportZoom::effective_viewport`] returns the `nova-selection`
//! [`Viewport`] carrying that transform, so hit-testing, link taps, scrolling,
//! selection handles / highlight rects and the floating toolbar all share the
//! exact same coordinate conversion. Callers never need their own zoom math.
//!
//! Coordinate spaces:
//!
//! * **screen space** — device pixels (`content` rect on the screen, already
//!   rotated).
//! * **visual viewport space** — CSS pixels relative to the visible
//!   top-left (`screen_to_visual` / `visual_to_screen` / `visual_to_doc`).
//! * **layout space** — unrotated content-window pixels, origin at the content
//!   rect top-left; page content is rendered into `layout_px_size()`. Focal
//!   point math (`screen_to_layout`, `zoom_to_visual_scale_about_layout`)
//!   works here so rotation never changes the anchoring formula.
//! * **document space** — unzoomed, unrotated CSS pixels of the laid-out page.

use nova_selection::{Point, Rect, Rotation, Size, Viewport};

/// Minimum visual scale (50 %): pinch-out beyond this is rubber-banded.
pub const MIN_VISUAL_SCALE: f32 = 0.5;
/// Maximum visual scale (400 %): pinch-in beyond this is rubber-banded.
pub const MAX_VISUAL_SCALE: f32 = 4.0;
/// Layout / page zoom levels (75 / 100 / 125 / 150 %).
pub const PAGE_ZOOM_LEVELS: [f32; 4] = [0.75, 1.0, 1.25, 1.5];
/// Default double-tap target visual scale.
pub const DOUBLE_TAP_ZOOM: f32 = 2.0;
/// Above this visual scale a double-tap zooms back out to 100 %.
pub const DOUBLE_TAP_RESET_THRESHOLD: f32 = 1.2;
/// Rubber-band stiffness used for scale overshoot and edge overscroll.
pub const RUBBER_BAND_FACTOR: f32 = 0.35;
/// Smallest scale fed to the transform; keeps divisions finite.
pub const MIN_SAFE_SCALE: f32 = 0.05;


fn sign_of(v: f32) -> f32 {
    if v > 0.0 {
        1.0
    } else if v < 0.0 {
        -1.0
    } else {
        0.0
    }
}

/// Rubber-band resistance for pulling a value `overshoot` past a bound.
///
/// `dimension` is the viewport dimension the pull saturates against and
/// `factor` (0..1, default [`RUBBER_BAND_FACTOR`]) sets the initial stiffness.
/// The result is monotonic, starts at `overshoot * factor` for tiny pulls and
/// approaches `dimension` asymptotically — it never allows unbounded travel.
pub fn rubber_band(overshoot: f32, dimension: f32, factor: f32) -> f32 {
    if !overshoot.is_finite() || overshoot <= 0.0 || dimension <= 0.0 {
        return 0.0;
    }
    let c = if factor.is_finite() { factor.max(0.0) } else { 0.0 };
    if c <= 0.0 {
        return 0.0;
    }
    let denom = dimension + overshoot * c;
    if denom <= 0.0 {
        0.0
    } else {
        (overshoot * dimension * c) / denom
    }
}

/// Scale bounds in effect for a page.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ZoomLimits {
    pub min_scale: f32,
    pub max_scale: f32,
    pub min_page_zoom: f32,
    pub max_page_zoom: f32,
}

impl Default for ZoomLimits {
    fn default() -> Self {
        ZoomLimits {
            min_scale: MIN_VISUAL_SCALE,
            max_scale: MAX_VISUAL_SCALE,
            min_page_zoom: PAGE_ZOOM_LEVELS[0],
            max_page_zoom: PAGE_ZOOM_LEVELS[3],
        }
    }
}

impl ZoomLimits {
    pub fn new(min_scale: f32, max_scale: f32) -> Self {
        let mut l = ZoomLimits::default();
        if min_scale.is_finite() && min_scale > 0.0 {
            l.min_scale = min_scale;
        }
        if max_scale.is_finite() && max_scale >= l.min_scale {
            l.max_scale = max_scale;
        }
        l
    }

    pub fn clamp_visual(&self, scale: f32) -> f32 {
        if !scale.is_finite() {
            self.min_scale
        } else {
            scale.clamp(self.min_scale, self.max_scale)
        }
    }

    pub fn clamp_page(&self, zoom: f32) -> f32 {
        if !zoom.is_finite() {
            1.0
        } else {
            zoom.clamp(self.min_page_zoom, self.max_page_zoom)
        }
    }

    /// False when the page forbids user zoom (`min_scale == max_scale`), e.g.
    /// `user-scalable=no` without Force Enable Zoom.
    pub fn allows_user_zoom(&self) -> bool {
        self.max_scale - self.min_scale > 1e-4
    }
}

/// Apply elastic resistance when `raw` leaves `[min_scale, max_scale]`.
/// Inside the bounds the raw value is returned unchanged.
pub fn damped_visual_scale(raw: f32, limits: &ZoomLimits, factor: f32) -> f32 {
    if !raw.is_finite() || raw <= 0.0 {
        return limits.min_scale;
    }
    if raw > limits.max_scale {
        limits.max_scale + rubber_band(raw - limits.max_scale, limits.max_scale, factor)
    } else if raw < limits.min_scale {
        (limits.min_scale - rubber_band(limits.min_scale - raw, limits.min_scale, factor))
            .max(MIN_SAFE_SCALE)
    } else {
        raw
    }
}

/// Step page zoom to the next / previous level in [`PAGE_ZOOM_LEVELS`].
pub fn next_page_zoom(current: f32, zoom_in: bool) -> f32 {
    let last = PAGE_ZOOM_LEVELS.len() - 1;
    let idx = PAGE_ZOOM_LEVELS
        .iter()
        .position(|&z| (z - current).abs() < 0.005);
    match idx {
        Some(i) if zoom_in => PAGE_ZOOM_LEVELS[(i + 1).min(last)],
        Some(i) => PAGE_ZOOM_LEVELS[i.saturating_sub(1)],
        None if zoom_in => *PAGE_ZOOM_LEVELS
            .iter()
            .find(|&&z| z > current + 0.005)
            .unwrap_or(&PAGE_ZOOM_LEVELS[last]),
        None => *PAGE_ZOOM_LEVELS
            .iter()
            .rev()
            .find(|&&z| z < current - 0.005)
            .unwrap_or(&PAGE_ZOOM_LEVELS[0]),
    }
}

/// Zoom control commands (buttons / `Ctrl +`, `Ctrl -`, `Ctrl 0`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ZoomCommand {
    ZoomIn,
    ZoomOut,
    Reset,
}

/// Signals carried by `<meta name="viewport" content="...">`.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct MetaViewportPolicy {
    pub user_scalable: bool,
    pub initial_scale: f32,
    pub minimum_scale: Option<f32>,
    pub maximum_scale: Option<f32>,
}

impl Default for MetaViewportPolicy {
    fn default() -> Self {
        MetaViewportPolicy {
            user_scalable: true,
            initial_scale: 1.0,
            minimum_scale: None,
            maximum_scale: None,
        }
    }
}

impl MetaViewportPolicy {
    /// Parse the `content` attribute of a viewport meta tag, e.g.
    /// `"width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no"`.
    pub fn parse(content: &str) -> Self {
        let mut p = MetaViewportPolicy::default();
        for part in content.split(|c| c == ',' || c == ';') {
            let Some((key, value)) = part.split_once('=') else {
                continue;
            };
            let key = key.trim().to_ascii_lowercase();
            let value = value.trim().trim_matches('"').trim_matches('\'');
            match key.as_str() {
                "user-scalable" => {
                    let v = value.to_ascii_lowercase();
                    p.user_scalable = !(v == "no" || v == "0" || v == "false");
                }
                "initial-scale" => {
                    if let Ok(v) = value.parse::<f32>() {
                        if v.is_finite() && v > 0.0 {
                            p.initial_scale = v;
                        }
                    }
                }
                "minimum-scale" => {
                    if let Ok(v) = value.parse::<f32>() {
                        if v.is_finite() && v > 0.0 {
                            p.minimum_scale = Some(v);
                        }
                    }
                }
                "maximum-scale" => {
                    if let Ok(v) = value.parse::<f32>() {
                        if v.is_finite() && v > 0.0 {
                            p.maximum_scale = Some(v);
                        }
                    }
                }
                _ => {}
            }
        }
        p
    }

    /// Compute the visual scale range for this page.
    ///
    /// * `force_enable_zoom` (accessibility "Force Enable Zoom") ignores the
    ///   meta restrictions and always allows the full 0.5..=4.0 pinch range.
    /// * Otherwise `user-scalable=no` locks the page to its initial scale.
    /// * `minimum-scale` / `maximum-scale` shrink the allowed range but never
    ///   escape 0.5..=4.0.
    pub fn scale_limits(&self, force_enable_zoom: bool) -> ZoomLimits {
        let base = ZoomLimits::default();
        if force_enable_zoom {
            return base;
        }
        if !self.user_scalable {
            let s = self.initial_scale.clamp(base.min_scale, base.max_scale);
            return ZoomLimits { min_scale: s, max_scale: s, ..base };
        }
        let min = self
            .minimum_scale
            .unwrap_or(base.min_scale)
            .clamp(base.min_scale, base.max_scale);
        let max = self
            .maximum_scale
            .unwrap_or(base.max_scale)
            .clamp(base.min_scale, base.max_scale);
        ZoomLimits { min_scale: min, max_scale: max.max(min), ..base }
    }
}

/// Per-domain page zoom memory (disabled by default only if the caller sets
/// `enabled = false`; the browser enables it via Settings).
#[derive(Clone, Debug)]
pub struct PageZoomMemory {
    pub enabled: bool,
    entries: std::collections::HashMap<String, f32>,
}

impl Default for PageZoomMemory {
    fn default() -> Self {
        PageZoomMemory::new(true)
    }
}

impl PageZoomMemory {
    pub fn new(enabled: bool) -> Self {
        PageZoomMemory { enabled, entries: std::collections::HashMap::new() }
    }

    fn normalize(domain: &str) -> String {
        domain.trim().trim_end_matches('.').to_ascii_lowercase()
    }

    /// Remember the layout page zoom for `domain` (clamped to the page-zoom
    /// level range). No-op when memory is disabled.
    pub fn remember(&mut self, domain: &str, zoom: f32) {
        if !self.enabled || domain.trim().is_empty() {
            return;
        }
        let z = zoom.clamp(PAGE_ZOOM_LEVELS[0], PAGE_ZOOM_LEVELS[PAGE_ZOOM_LEVELS.len() - 1]);
        self.entries.insert(Self::normalize(domain), z);
    }

    /// Page zoom stored for `domain`, defaulting to 100 %.
    pub fn recall(&self, domain: &str) -> f32 {
        if !self.enabled {
            return 1.0;
        }
        self.entries
            .get(&Self::normalize(domain))
            .copied()
            .unwrap_or(1.0)
    }

    pub fn forget(&mut self, domain: &str) {
        self.entries.remove(&Self::normalize(domain));
    }

    pub fn clear(&mut self) {
        self.entries.clear();
    }

    pub fn len(&self) -> usize {
        self.entries.len()
    }

    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }
}

/// Snapshot of the visual viewport (mirrors the useful parts of the Web
/// `visualViewport` API).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct VisualViewportInfo {
    /// Document CSS point at the visible top-left (`scroll + overscroll`).
    pub offset: Point,
    /// Effective scale (`page_zoom * visual_scale`).
    pub scale: f32,
    pub page_zoom: f32,
    pub visual_scale: f32,
    /// Visible size in document CSS px.
    pub width: f32,
    pub height: f32,
    pub rotation: Rotation,
}

/// Complete zoom state of one web view.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ViewportZoom {
    /// Screen rectangle of the web content window (device pixels).
    pub content: Rect,
    /// Current screen rotation (portrait / landscape).
    pub rotation: Rotation,
    /// Screen pixels at the bottom of `content` covered by the soft keyboard.
    pub ime_inset: f32,
    /// Layout / page zoom: 0.75, 1.0, 1.25, 1.5 … (engine re-layout).
    pub page_zoom: f32,
    /// Visual viewport zoom applied on top of `page_zoom` (GPU transform).
    pub visual_scale: f32,
    /// Logical document-space scroll offset (doc CSS px), always clamped to
    /// `[0, max_scroll]`.
    pub scroll: Point,
    /// Elastic overscroll offset (doc CSS px) while dragging past an edge at
    /// a zoomed scale; zero at rest and settled back to zero on release.
    pub overscroll: Point,
    /// Laid-out document size in document CSS px at the current `page_zoom`.
    pub content_size: Size,
}

impl ViewportZoom {
    pub fn new(content: Rect, content_size: Size) -> Self {
        ViewportZoom {
            content,
            rotation: Rotation::Deg0,
            ime_inset: 0.0,
            page_zoom: 1.0,
            visual_scale: 1.0,
            scroll: Point::ZERO,
            overscroll: Point::ZERO,
            content_size,
        }
    }

    pub fn with_content_size(mut self, size: Size) -> Self {
        self.content_size = size;
        self.scroll = self.clamp_scroll(self.scroll);
        self
    }

    pub fn with_rotation(mut self, rotation: Rotation) -> Self {
        self.rotation = rotation;
        self.overscroll = Point::ZERO;
        self.scroll = self.clamp_scroll(self.scroll);
        self
    }

    pub fn with_ime_inset(mut self, inset: f32) -> Self {
        self.ime_inset = inset.max(0.0);
        self
    }

    pub fn with_page_zoom(mut self, page_zoom: f32) -> Self {
        self.page_zoom = if page_zoom.is_finite() {
            page_zoom.max(MIN_SAFE_SCALE)
        } else {
            1.0
        };
        self.overscroll = Point::ZERO;
        self.scroll = self.clamp_scroll(self.scroll);
        self
    }

    pub fn with_visual_scale(mut self, visual_scale: f32) -> Self {
        self.visual_scale = if visual_scale.is_finite() {
            visual_scale.max(MIN_SAFE_SCALE)
        } else {
            1.0
        };
        self.overscroll = Point::ZERO;
        self.scroll = self.clamp_scroll(self.scroll);
        self
    }

    pub fn with_scroll(mut self, x: f32, y: f32) -> Self {
        self.overscroll = Point::ZERO;
        self.scroll = self.clamp_scroll(Point::new(x, y));
        self
    }

    pub fn with_overscroll(mut self, x: f32, y: f32) -> Self {
        self.overscroll = Point::new(x, y);
        self
    }

    /// Effective scale mapping document CSS px to layout / screen pixels.
    pub fn total_scale(&self) -> f32 {
        (self.page_zoom * self.visual_scale).max(MIN_SAFE_SCALE)
    }

    /// Size of the unrotated layout viewport in screen pixels (landscape
    /// swaps width and height).
    pub fn layout_px_size(&self) -> Size {
        if self.rotation.is_landscape() {
            Size::new(self.content.h, self.content.w)
        } else {
            Size::new(self.content.w, self.content.h)
        }
    }

    /// Visible document area in document CSS px at the current scale.
    pub fn viewport_css_size(&self) -> Size {
        let px = self.layout_px_size();
        let s = self.total_scale();
        Size::new(px.w / s, px.h / s)
    }

    /// Logical + elastic scroll offset in document CSS px.
    pub fn effective_scroll(&self) -> Point {
        Point::new(self.scroll.x + self.overscroll.x, self.scroll.y + self.overscroll.y)
    }

    /// Maximum scroll offset at the current scale.
    pub fn max_scroll(&self) -> Point {
        self.max_scroll_for(self.visual_scale)
    }

    /// Maximum scroll offset if `visual_scale` were in effect.
    pub fn max_scroll_for(&self, visual_scale: f32) -> Point {
        let total = (self.page_zoom * visual_scale.max(MIN_SAFE_SCALE)).max(MIN_SAFE_SCALE);
        let px = self.layout_px_size();
        let vis_w = px.w / total;
        let vis_h = px.h / total;
        Point::new(
            (self.content_size.w - vis_w).max(0.0),
            (self.content_size.h - vis_h).max(0.0),
        )
    }

    /// Clamp a document-space scroll offset into the valid range: on each
    /// axis `[0, max(0, content * scale - viewport)]`.
    pub fn clamp_scroll(&self, p: Point) -> Point {
        let max = self.max_scroll();
        let x = if p.x.is_finite() { p.x.clamp(0.0, max.x) } else { 0.0 };
        let y = if p.y.is_finite() { p.y.clamp(0.0, max.y) } else { 0.0 };
        Point::new(x, y)
    }

    /// Effective transform consumed by hit-testing, selection, overlays and
    /// the renderer. Always go through this for `screen <-> doc` conversions.
    pub fn effective_viewport(&self) -> Viewport {
        Viewport::new(self.content)
            .with_rotation(self.rotation)
            .with_ime_inset(self.ime_inset)
            .with_scale(self.total_scale())
            .with_scroll(
                self.scroll.x + self.overscroll.x,
                self.scroll.y + self.overscroll.y,
            )
    }

    pub fn visual_viewport_info(&self) -> VisualViewportInfo {
        let vs = self.viewport_css_size();
        VisualViewportInfo {
            offset: self.effective_scroll(),
            scale: self.total_scale(),
            page_zoom: self.page_zoom,
            visual_scale: self.visual_scale,
            width: vs.w,
            height: vs.h,
            rotation: self.rotation,
        }
    }

    // ---- layout <-> screen (rotation + content origin only) ---------------

    /// Unrotated content-window px -> screen px.
    pub fn layout_to_screen(&self, l: Point) -> Point {
        let c = self.content;
        match self.rotation {
            Rotation::Deg0 => Point::new(c.x + l.x, c.y + l.y),
            Rotation::Deg90 => Point::new(c.x + c.w - l.y, c.y + l.x),
            Rotation::Deg180 => Point::new(c.x + c.w - l.x, c.y + c.h - l.y),
            Rotation::Deg270 => Point::new(c.x + l.y, c.y + c.h - l.x),
        }
    }

    /// Screen px -> unrotated content-window px.
    pub fn screen_to_layout(&self, s: Point) -> Point {
        let c = self.content;
        match self.rotation {
            Rotation::Deg0 => Point::new(s.x - c.x, s.y - c.y),
            Rotation::Deg90 => Point::new(s.y - c.y, c.x + c.w - s.x),
            Rotation::Deg180 => Point::new(c.x + c.w - s.x, c.y + c.h - s.y),
            Rotation::Deg270 => Point::new(c.y + c.h - s.y, s.x - c.x),
        }
    }

    /// Screen-space delta -> layout-space delta (rotation only).
    pub fn screen_delta_to_layout_delta(&self, d: Point) -> Point {
        match self.rotation {
            Rotation::Deg0 => d,
            Rotation::Deg90 => Point::new(d.y, -d.x),
            Rotation::Deg180 => Point::new(-d.x, -d.y),
            Rotation::Deg270 => Point::new(-d.y, d.x),
        }
    }

    // ---- document <-> layout / screen --------------------------------------

    pub fn doc_to_screen(&self, p: Point) -> Point {
        let eff = self.effective_scroll();
        let s = self.total_scale();
        self.layout_to_screen(Point::new((p.x - eff.x) * s, (p.y - eff.y) * s))
    }

    pub fn screen_to_doc(&self, p: Point) -> Point {
        let eff = self.effective_scroll();
        let s = self.total_scale();
        let l = self.screen_to_layout(p);
        Point::new(l.x / s + eff.x, l.y / s + eff.y)
    }

    /// Document CSS rectangle -> bounding screen rectangle (rotation aware).
    pub fn doc_to_screen_rect(&self, r: Rect) -> Rect {
        self.effective_viewport().doc_to_screen_rect(r)
    }

    /// Screen rectangle -> bounding document CSS rectangle.
    pub fn screen_to_doc_rect(&self, r: Rect) -> Rect {
        self.effective_viewport().screen_to_doc_rect(r)
    }

    /// The visible document region in document CSS px (includes overscroll
    /// while bouncing).
    pub fn visible_doc_rect(&self) -> Rect {
        self.effective_viewport().visible_doc_rect()
    }

    // ---- visual viewport space ---------------------------------------------

    /// Screen point -> position relative to the visual viewport's top-left,
    /// in document CSS px.
    pub fn screen_to_visual(&self, s: Point) -> Point {
        let d = self.screen_to_doc(s);
        self.doc_to_visual(d)
    }

    /// Visual viewport-relative point (CSS px) -> screen point.
    pub fn visual_to_screen(&self, v: Point) -> Point {
        let d = self.visual_to_doc(v);
        self.doc_to_screen(d)
    }

    /// Visual viewport-relative point -> document CSS point.
    pub fn visual_to_doc(&self, v: Point) -> Point {
        let eff = self.effective_scroll();
        Point::new(v.x + eff.x, v.y + eff.y)
    }

    /// Document CSS point -> visual viewport-relative point.
    pub fn doc_to_visual(&self, d: Point) -> Point {
        let eff = self.effective_scroll();
        Point::new(d.x - eff.x, d.y - eff.y)
    }

    // ---- zoom anchoring ----------------------------------------------------

    /// Document CSS point currently sitting under a layout-space focal point
    /// (`doc_focal = scroll_eff + focal_layout / total_scale`).
    pub fn doc_focal_from_layout(&self, focal_layout: Point) -> Point {
        let s = self.total_scale();
        let eff = self.effective_scroll();
        Point::new(eff.x + focal_layout.x / s, eff.y + focal_layout.y / s)
    }

    /// Set the visual scale while keeping `doc_focal` anchored under
    /// `focal_layout`:
    ///
    /// ```text
    /// new_scroll = doc_focal - focal_layout / (page_zoom * new_visual_scale)
    /// ```
    ///
    /// This is the document-space form of the spec formula
    /// `doc_focal = (scroll + focal) / old_scale`,
    /// `new_scroll = doc_focal * new_scale - focal` (with `scroll` measured in
    /// document CSS px). Scroll is clamped to the valid range and any elastic
    /// overscroll is cleared.
    pub fn zoom_to_visual_scale_about_layout(
        &mut self,
        focal_layout: Point,
        doc_focal: Point,
        new_visual_scale: f32,
    ) {
        let visual = if new_visual_scale.is_finite() {
            new_visual_scale.max(MIN_SAFE_SCALE)
        } else {
            1.0
        };
        self.visual_scale = visual;
        self.overscroll = Point::ZERO;
        let total = self.total_scale();
        let raw = Point::new(
            doc_focal.x - focal_layout.x / total,
            doc_focal.y - focal_layout.y / total,
        );
        self.scroll = self.clamp_scroll(raw);
    }

    /// Convenience wrapper for a screen-space focal point (pinch midpoint,
    /// double-tap point, zoom-button anchor): anchors the document point
    /// currently under `focal_screen`. Returns the layout-space focal point.
    pub fn zoom_to_visual_scale_about_screen(
        &mut self,
        focal_screen: Point,
        new_visual_scale: f32,
    ) -> Point {
        let focal_layout = self.screen_to_layout(focal_screen);
        let doc_focal = self.doc_focal_from_layout(focal_layout);
        self.zoom_to_visual_scale_about_layout(focal_layout, doc_focal, new_visual_scale);
        focal_layout
    }

    /// Visual scale that makes a document element `doc_width` CSS px wide fit
    /// the layout viewport width at the current `page_zoom` (used for the
    /// optional "fit paragraph / node width" double-tap mode).
    pub fn fit_width_visual_scale(&self, doc_width: f32, limits: &ZoomLimits) -> f32 {
        if !doc_width.is_finite() || doc_width <= 0.0 {
            return 1.0;
        }
        let layout_w = self.layout_px_size().w;
        let target = layout_w / (doc_width * self.page_zoom);
        limits.clamp_visual(target)
    }

    // ---- panning -----------------------------------------------------------

    /// Pan by a finger delta in screen px (content follows the finger).
    /// Rotation-aware. When `elastic` is true (zoomed in) dragging past an
    /// edge produces a damped [`ViewportZoom::overscroll`] offset that the
    /// gesture layer springs back to zero on release; otherwise the offset is
    /// clamped hard. Returns true when scroll or overscroll changed.
    pub fn pan_by_screen(&mut self, finger_delta: Point, elastic: bool, factor: f32) -> bool {
        let layout_delta = self.screen_delta_to_layout_delta(finger_delta);
        let total = self.total_scale();
        let doc_dx = -layout_delta.x / total;
        let doc_dy = -layout_delta.y / total;
        let pos = self.effective_scroll();
        let target = Point::new(pos.x + doc_dx, pos.y + doc_dy);
        let clamped = self.clamp_scroll(target);
        let mut new_over = Point::ZERO;
        if elastic {
            let raw_over_x = target.x - clamped.x;
            let raw_over_y = target.y - clamped.y;
            if raw_over_x != 0.0 || raw_over_y != 0.0 {
                let lp = self.layout_px_size();
                let damped_x = sign_of(raw_over_x)
                    * rubber_band((raw_over_x * total).abs(), lp.w, factor);
                let damped_y = sign_of(raw_over_y)
                    * rubber_band((raw_over_y * total).abs(), lp.h, factor);
                new_over = Point::new(damped_x / total, damped_y / total);
            }
        }
        let changed = self.scroll != clamped || self.overscroll != new_over;
        self.scroll = clamped;
        self.overscroll = new_over;
        changed
    }

    // ---- page zoom & reset -------------------------------------------------

    /// Change the layout / page zoom. The engine re-lays out the page, so the
    /// caller passes `new_content_size` (document CSS px after reflow). The
    /// document point under `anchor_screen` stays under that screen point
    /// unless clamping at an edge is required.
    pub fn set_page_zoom_anchored(
        &mut self,
        new_page_zoom: f32,
        new_content_size: Size,
        anchor_screen: Point,
    ) {
        let anchor_doc = self.screen_to_doc(anchor_screen);
        let anchor_layout = self.screen_to_layout(anchor_screen);
        self.page_zoom = if new_page_zoom.is_finite() {
            new_page_zoom.max(MIN_SAFE_SCALE)
        } else {
            1.0
        };
        self.content_size = new_content_size;
        self.overscroll = Point::ZERO;
        let total = self.total_scale();
        let raw = Point::new(
            anchor_doc.x - anchor_layout.x / total,
            anchor_doc.y - anchor_layout.y / total,
        );
        self.scroll = self.clamp_scroll(raw);
    }

    /// Reset both zoom layers to 100 % keeping the document point under
    /// `anchor_screen` in place (clamped to the 100 % layout).
    pub fn reset_all_anchored(&mut self, content_size_at_100: Size, anchor_screen: Point) {
        let anchor_doc = self.screen_to_doc(anchor_screen);
        let anchor_layout = self.screen_to_layout(anchor_screen);
        self.page_zoom = 1.0;
        self.visual_scale = 1.0;
        self.content_size = content_size_at_100;
        self.overscroll = Point::ZERO;
        let raw = Point::new(
            anchor_doc.x - anchor_layout.x,
            anchor_doc.y - anchor_layout.y,
        );
        self.scroll = self.clamp_scroll(raw);
    }

    // ---- rotation ----------------------------------------------------------

    /// Rotate the viewport (portrait <-> landscape). The visual scale is
    /// clamped into `limits`, elastic overscroll is cleared, and the document
    /// point under the screen centre is kept centred where the new scroll
    /// bounds allow it — scroll is then re-clamped to the rotated layout so
    /// no part of the viewport can drift out of the document.
    pub fn set_rotation(&mut self, rotation: Rotation, limits: &ZoomLimits) {
        if self.rotation == rotation {
            return;
        }
        let anchor_screen = self.content.center();
        let anchor_doc = self.screen_to_doc(anchor_screen);
        self.rotation = rotation;
        self.visual_scale = limits.clamp_visual(self.visual_scale);
        self.page_zoom = limits.clamp_page(self.page_zoom);
        self.overscroll = Point::ZERO;
        let total = self.total_scale();
        let lp = self.layout_px_size();
        let raw = Point::new(
            anchor_doc.x - (lp.w * 0.5) / total,
            anchor_doc.y - (lp.h * 0.5) / total,
        );
        self.scroll = self.clamp_scroll(raw);
    }
}
