//! # nova-zoom — website zoom for the LinuxViolet browser
//!
//! Separate, testable implementation of the browser zoom subsystem:
//!
//! ```text
//! TouchEvent(pointer id) ─▶ ZoomGesture ──▶ ViewportZoom ──▶ Viewport (effective)
//!      │                     pinch / pan /      page_zoom * visual_scale
//!      │                     double-tap        + scroll + rotation
//!      ▼                                            │
//! SelectionController ◀── SelectionCancelled    hit-test / selection / overlays
//!      ▲                                            │
//!      └──────── ZoomController ──▶ TileInvalidator ◀┘
//!                    (tiles re-rastered at real resolution after zoom settles)
//! ```
//!
//! * [`viewport_zoom`] — `ViewportZoom` (`visual_scale`, `page_zoom`,
//!   `scroll`, `overscroll`), `screen_to_doc` / `doc_to_screen`, focal-point
//!   anchoring, `clamp_scroll`, rotation re-clamping, page-zoom helpers,
//!   `<meta name="viewport">` policy & Force Enable Zoom, per-domain page zoom
//!   memory.
//! * [`zoom_gesture`] — multi-touch pinch (`id_0`, `id_1`), focal point,
//!   rubber-band, `DoubleTapDetector`, the
//!   `Idle → OneFingerDrag → Pinching → SettlingZoom → DoubleTapAnimating`
//!   state machine, elastic pan, selection long-press cancellation.
//! * [`tile_invalidate`] — marks visible tiles for re-raster once zoom stops
//!   (debounced by `reraster_delay_ms`), tile grid math and generations.
//! * [`ZoomController`] — wires zoom gestures to `nova-selection`
//!   (`SelectionController`, `Document`), tile invalidation and zoom controls.
//!
//! See `docs/BROWSER_ZOOM.md` for the architecture, default parameters table,
//! test matrix and Gecko adapter notes.

pub mod gecko;
pub mod tile_invalidate;
pub mod viewport_zoom;
pub mod zoom_gesture;

pub use gecko::{
    js_apply_page_zoom, js_force_enable_zoom, js_read_zoom_state, js_reset_page_zoom,
    js_scroll_to, GeckoZoomState,
};

pub use tile_invalidate::{
    tile_doc_rect, tiles_for_doc_rect, RerasterReason, RerasterRequest, RerasterTarget, TileConfig,
    TileId, TileInvalidator, RERASTER_DELAY_MS, TILE_SIZE_PX,
};
pub use viewport_zoom::{
    damped_visual_scale, next_page_zoom, rubber_band, MetaViewportPolicy, PageZoomMemory,
    ViewportZoom, VisualViewportInfo, ZoomCommand, ZoomLimits, DOUBLE_TAP_RESET_THRESHOLD,
    DOUBLE_TAP_ZOOM, MAX_VISUAL_SCALE, MIN_VISUAL_SCALE, PAGE_ZOOM_LEVELS, RUBBER_BAND_FACTOR,
};
pub use zoom_gesture::{
    ease_out_cubic, DoubleTapDetector, TouchContext, ZoomConfig, ZoomGesture, ZoomOutput,
    ZoomState, ZoomTouch, DOUBLE_TAP_ANIM_MS, DOUBLE_TAP_MS, DOUBLE_TAP_SLOP, RERASTER_DELAY_MS as
    GESTURE_RERASTER_DELAY_MS, SETTLE_MS, SINGLE_TAP_SLOP, TAP_MAX_MS,
};

use nova_selection::{
    hit_test_document, Document, HitTestKind, Point, Rect, Rotation, SelectionController, Size,
    TouchInput, TouchPhase, Viewport,
};

/// Facade for one web view: owns the zoom state, the gesture recognizer, tile
/// invalidation and page-zoom preferences, and coordinates them with the
/// `nova-selection` controller so both layers share one coordinate transform.
pub struct ZoomController {
    pub zoom: ViewportZoom,
    pub gesture: ZoomGesture,
    pub tiles: TileInvalidator,
    pub limits: ZoomLimits,
    pub force_enable_zoom: bool,
    /// Per-domain layout page zoom memory (`enabled` controls persistence).
    pub memory: PageZoomMemory,
}

impl ZoomController {
    pub fn new(content: Rect, content_size: Size) -> Self {
        Self::with_config(content, content_size, ZoomConfig::default())
    }

    pub fn with_config(content: Rect, content_size: Size, cfg: ZoomConfig) -> Self {
        let cfg = cfg.normalized();
        let limits = cfg.limits();
        let zoom = ViewportZoom::new(content, content_size);
        let gesture = ZoomGesture::with_config(cfg, limits);
        let mut tile_cfg = TileConfig::default();
        tile_cfg.reraster_delay_ms = cfg.reraster_delay_ms;
        let tiles = TileInvalidator::with_config(tile_cfg);
        ZoomController {
            zoom,
            gesture,
            tiles,
            limits,
            force_enable_zoom: false,
            memory: PageZoomMemory::default(),
        }
    }

    /// Effective transform for hit-testing, selection and overlays.
    pub fn effective_viewport(&self) -> Viewport {
        self.zoom.effective_viewport()
    }

    pub fn state(&self) -> ZoomState {
        self.gesture.state()
    }

    /// Replace the visual scale limits (also synced into the gesture layer).
    pub fn set_limits(&mut self, limits: ZoomLimits) {
        self.limits = limits;
        self.gesture.limits = limits;
        self.zoom.visual_scale = limits.clamp_visual(self.zoom.visual_scale);
        self.zoom.page_zoom = limits.clamp_page(self.zoom.page_zoom);
        self.zoom.overscroll = Point::ZERO;
        self.zoom.scroll = self.zoom.clamp_scroll(self.zoom.scroll);
    }

    /// Apply a parsed `<meta name="viewport">` policy. When Force Enable Zoom
    /// is on the meta restrictions are ignored (accessibility override).
    pub fn apply_meta_viewport(&mut self, policy: &MetaViewportPolicy) {
        let limits = policy.scale_limits(self.force_enable_zoom);
        self.set_limits(limits);
        self.zoom.visual_scale = self.zoom.visual_scale.clamp(
            limits.min_scale.min(limits.max_scale),
            limits.max_scale,
        );
        if !limits.allows_user_zoom() {
            self.zoom.visual_scale = limits.min_scale;
            self.zoom.overscroll = Point::ZERO;
            self.zoom.scroll = self.zoom.clamp_scroll(self.zoom.scroll);
        }
    }

    pub fn set_force_enable_zoom(&mut self, force: bool, policy: &MetaViewportPolicy) {
        self.force_enable_zoom = force;
        self.apply_meta_viewport(policy);
    }

    /// Rotate the content window (portrait <-> landscape). Zoom stays within
    /// limits and scroll is re-clamped so the content never drifts out of the
    /// viewport; pending tile re-rasters are cancelled until the next settle.
    pub fn set_rotation(&mut self, rotation: Rotation) {
        self.zoom.set_rotation(rotation, &self.limits);
        self.tiles.cancel();
    }

    /// Whether a tap at `screen` may count toward a double-tap zoom: inside
    /// the content area, not on a link/image/editable/user-select:none target
    /// and not while a selection / context menu is active.
    pub fn tap_allows_double_tap(
        &self,
        sel: &SelectionController,
        doc: &Document,
        screen: Point,
    ) -> bool {
        if !self.zoom.content.contains_inclusive(screen) {
            return false;
        }
        if sel.sel.has_selection(doc) || sel.context.is_some() {
            return false;
        }
        if sel.gesture.is_dragging() || sel.gesture.is_dragging_handle() {
            return false;
        }
        let vp = self.zoom.effective_viewport();
        let hit = hit_test_document(doc, &vp, screen);
        matches!(hit.kind, HitTestKind::Text { .. } | HitTestKind::None)
    }

    fn touch_context(
        &self,
        sel: &SelectionController,
        doc: &Document,
        touch: &ZoomTouch,
    ) -> TouchContext {
        TouchContext {
            tap_allowed: self.tap_allows_double_tap(sel, doc, touch.screen),
            pan_allowed: !sel.gesture.is_dragging(),
        }
    }

    /// Forward one multi-touch pointer event through the zoom layer and,
    /// when the gesture is a single-finger interaction, through the selection
    /// controller using the effective (zoomed) viewport.
    pub fn on_touch(
        &mut self,
        sel: &mut SelectionController,
        doc: &Document,
        touch: ZoomTouch,
    ) -> Vec<ZoomOutput> {
        let prev_state = self.gesture.state();
        if touch.phase == TouchPhase::Down {
            // New interaction: a pending re-raster would be stale.
            self.tiles.cancel();
        }
        let ctx = self.touch_context(sel, doc, &touch);
        let out = self.gesture.on_touch(&mut self.zoom, touch, ctx);
        let new_state = self.gesture.state();

        let selection_cancelled = out
            .iter()
            .any(|o| matches!(o, ZoomOutput::SelectionCancelled));
        if selection_cancelled {
            // Second finger landed: disarm the long-press timer / end any
            // selection drag, without opening a menu or clearing selection.
            let mut vp = self.zoom.effective_viewport();
            sel.on_touch(
                doc,
                &mut vp,
                TouchInput::cancel(touch.screen, touch.time_ms),
            );
        } else {
            let forward = new_state != ZoomState::Pinching
                && (prev_state == ZoomState::OneFingerDrag
                    || prev_state == ZoomState::Idle
                    || (touch.phase == TouchPhase::Down
                        && new_state == ZoomState::OneFingerDrag));
            if forward {
                let mut vp = self.zoom.effective_viewport();
                sel.on_touch(
                    doc,
                    &mut vp,
                    TouchInput {
                        phase: touch.phase,
                        screen: touch.screen,
                        time_ms: touch.time_ms,
                    },
                );
            }
        }

        for o in &out {
            match o {
                ZoomOutput::SettleStarted { reraster_at_ms, target } => {
                    self.tiles
                        .schedule_at(*target, *reraster_at_ms, RerasterReason::ZoomSettled);
                }
                ZoomOutput::ZoomSettled { reraster: true } => {
                    self.tiles
                        .schedule(&self.zoom, touch.time_ms, RerasterReason::DoubleTapSettled);
                }
                _ => {}
            }
        }
        out
    }

    /// Drive selection timers, zoom animations and tile invalidation.
    pub fn on_tick(
        &mut self,
        sel: &mut SelectionController,
        doc: &Document,
        now_ms: u64,
    ) -> Vec<ZoomOutput> {
        {
            let mut vp = self.zoom.effective_viewport();
            sel.on_tick(doc, &mut vp, now_ms);
        }
        let g = self.gesture.on_tick(&mut self.zoom, now_ms);
        for o in &g {
            if let ZoomOutput::ZoomSettled { reraster: true } = o {
                self.tiles
                    .schedule(&self.zoom, now_ms, RerasterReason::DoubleTapSettled);
            }
        }
        let mut out: Vec<ZoomOutput> = g;
        if let Some(req) = self.tiles.poll(now_ms) {
            out.push(ZoomOutput::Reraster(req));
        }
        out
    }

    // ---- page zoom controls ------------------------------------------------

    /// Apply a layout / page zoom change (engine re-laid out the document to
    /// `new_content_size`), resetting visual zoom to 100 % around
    /// `anchor_screen`.
    pub fn set_page_zoom(&mut self, new_page_zoom: f32, new_content_size: Size, anchor_screen: Point) {
        self.zoom.visual_scale = 1.0;
        self.zoom
            .set_page_zoom_anchored(new_page_zoom, new_content_size, anchor_screen);
        self.gesture.double_tap.reset();
        self.tiles.cancel();
    }

    /// Execute Zoom + / Zoom − / Reset (100 %). `content_size_for` returns
    /// the document CSS size after re-layout at the given page zoom. The new
    /// page zoom is remembered per `domain` when memory is enabled.
    pub fn apply_zoom_command<F: Fn(f32) -> Size>(
        &mut self,
        cmd: ZoomCommand,
        domain: Option<&str>,
        content_size_for: F,
    ) -> f32 {
        let anchor = self.zoom.content.center();
        let new_zoom = match cmd {
            ZoomCommand::ZoomIn => next_page_zoom(self.zoom.page_zoom, true),
            ZoomCommand::ZoomOut => next_page_zoom(self.zoom.page_zoom, false),
            ZoomCommand::Reset => 1.0,
        };
        let size = content_size_for(new_zoom);
        self.set_page_zoom(new_zoom, size, anchor);
        if let Some(d) = domain {
            if self.memory.enabled {
                self.memory.remember(d, new_zoom);
            }
        }
        new_zoom
    }

    /// Restore the remembered page zoom for `domain` (100 % when none or when
    /// memory is disabled).
    pub fn restore_page_zoom<F: Fn(f32) -> Size>(
        &mut self,
        domain: &str,
        content_size_for: F,
    ) -> f32 {
        let z = if self.memory.enabled {
            self.memory.recall(domain)
        } else {
            1.0
        };
        let anchor = self.zoom.content.center();
        let size = content_size_for(z);
        self.set_page_zoom(z, size, anchor);
        z
    }
}
