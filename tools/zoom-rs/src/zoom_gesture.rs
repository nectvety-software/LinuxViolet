//! Multi-touch zoom gestures and the browser zoom state machine.
//!
//! ```text
//!                second finger down (SelectionCancelled)
//!   Idle ──down──▶ OneFingerDrag ──────────────────▶ Pinching
//!                     │  │                              │ release / cancel
//!                     │  │ double-tap (<300ms, <slop)   ▼
//!                     │  └──────────────▶ DoubleTapAnimating   SettlingZoom
//!                     │                        │                  │ spring +
//!                     │                        │ anim end         │ 120ms debounce
//!                     ▼                        ▼                  ▼
//!                    Idle ◀──────────────────────┴──────────────────
//! ```
//!
//! * **Pinch-to-Zoom** tracks two pointers by id (`id_0`, `id_1`):
//!   `dist = hypot(p1 - p0)`, `focal = (p0 + p1) / 2`,
//!   `raw = start_scale * dist / start_dist`, damped with rubber-band outside
//!   `[min_scale, max_scale]`, then anchored at the focal point through
//!   [`ViewportZoom::zoom_to_visual_scale_about_layout`]. The second finger
//!   down emits [`ZoomOutput::SelectionCancelled`] so the selection layer
//!   disarms its long-press timer and never opens Copy/Paste by accident.
//! * **Double-Tap** (two taps within `double_tap_ms` and `double_tap_slop`,
//!   only when the caller marks the tap as allowed — not on links, buttons or
//!   while selecting) animates with `ease_out_cubic` over ~220 ms:
//!   `<= 1.2x` → `2.0x`, `> 1.2x` → `1.0x`, anchored at the tap point.
//! * **One-finger drag** pans the page (rotation aware); when zoomed
//!   (`total_scale > 1`) dragging past an edge produces elastic overscroll
//!   that springs back in `SettlingZoom`.
//! * **SettlingZoom** springs rubber-banded scale / overscroll back to the
//!   clamped target and holds until `max(spring_ms, reraster_delay_ms)` after
//!   release; the caller then re-rasters tiles at the real resolution.

use nova_selection::{Point, TouchPhase};

use crate::tile_invalidate::RerasterTarget;
use crate::viewport_zoom::{
    damped_visual_scale, ZoomLimits, ViewportZoom, DOUBLE_TAP_RESET_THRESHOLD, DOUBLE_TAP_ZOOM,
    RUBBER_BAND_FACTOR,
};

/// Two taps closer than this (between tap-ups) form a double-tap.
pub const DOUBLE_TAP_MS: u64 = 300;
/// Maximum movement (screen px) between the two taps.
pub const DOUBLE_TAP_SLOP: f32 = 24.0;
/// Movement (screen px) before a single press becomes a drag / scroll.
pub const SINGLE_TAP_SLOP: f32 = 12.0;
/// A press longer than this is not a tap (allows long-press selection to win).
pub const TAP_MAX_MS: u64 = 350;
/// Ease-out animation duration for double-tap zoom.
pub const DOUBLE_TAP_ANIM_MS: u64 = 220;
/// Spring-back animation duration for rubber-band / overscroll settle.
pub const SETTLE_MS: u64 = 180;
/// Debounce before tiles are re-rastered after zoom stops.
pub const RERASTER_DELAY_MS: u64 = 120;

/// Tunable parameters. Defaults match the specification table:
///
/// | parameter | default |
/// |---|---|
/// | `min_scale` | 0.5 |
/// | `max_scale` | 4.0 |
/// | `double_tap_ms` | 300 |
/// | `double_tap_slop` | 24 px |
/// | `reraster_delay_ms` | 120 |
/// | `rubber_band_factor` | 0.35 |
/// | `double_tap_zoom` | 2.0 |
/// | `double_tap_reset_threshold` | 1.2 |
/// | `double_tap_anim_ms` | 220 |
/// | `settle_ms` | 180 |
/// | `single_tap_slop` | 12 px |
/// | `tap_max_ms` | 350 |
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ZoomConfig {
    pub min_scale: f32,
    pub max_scale: f32,
    pub double_tap_ms: u64,
    pub double_tap_slop: f32,
    pub double_tap_zoom: f32,
    pub double_tap_reset_threshold: f32,
    pub double_tap_anim_ms: u64,
    pub reraster_delay_ms: u64,
    pub rubber_band_factor: f32,
    pub settle_ms: u64,
    pub single_tap_slop: f32,
    pub tap_max_ms: u64,
}

impl Default for ZoomConfig {
    fn default() -> Self {
        ZoomConfig {
            min_scale: 0.5,
            max_scale: 4.0,
            double_tap_ms: DOUBLE_TAP_MS,
            double_tap_slop: DOUBLE_TAP_SLOP,
            double_tap_zoom: DOUBLE_TAP_ZOOM,
            double_tap_reset_threshold: DOUBLE_TAP_RESET_THRESHOLD,
            double_tap_anim_ms: DOUBLE_TAP_ANIM_MS,
            reraster_delay_ms: RERASTER_DELAY_MS,
            rubber_band_factor: RUBBER_BAND_FACTOR,
            settle_ms: SETTLE_MS,
            single_tap_slop: SINGLE_TAP_SLOP,
            tap_max_ms: TAP_MAX_MS,
        }
    }
}

impl ZoomConfig {
    pub fn normalized(mut self) -> Self {
        if !self.min_scale.is_finite() || self.min_scale <= 0.0 {
            self.min_scale = 0.5;
        }
        if !self.max_scale.is_finite() || self.max_scale < self.min_scale {
            self.max_scale = self.min_scale.max(4.0);
        }
        if !self.double_tap_zoom.is_finite() || self.double_tap_zoom <= 0.0 {
            self.double_tap_zoom = 2.0;
        }
        if !self.double_tap_slop.is_finite() || self.double_tap_slop <= 0.0 {
            self.double_tap_slop = DOUBLE_TAP_SLOP;
        }
        if !self.single_tap_slop.is_finite() || self.single_tap_slop <= 0.0 {
            self.single_tap_slop = SINGLE_TAP_SLOP;
        }
        if !self.rubber_band_factor.is_finite() || self.rubber_band_factor < 0.0 {
            self.rubber_band_factor = RUBBER_BAND_FACTOR;
        }
        self
    }

    /// Visual scale bounds as a [`ZoomLimits`] value.
    pub fn limits(&self) -> ZoomLimits {
        let mut l = ZoomLimits::default();
        l.min_scale = self.min_scale;
        l.max_scale = self.max_scale;
        l
    }
}

/// Pointer event addressed by its touch id (multi-touch aware, unlike the
/// single-pointer `nova-selection` [`nova_selection::TouchInput`]).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ZoomTouch {
    pub pointer_id: u32,
    pub phase: TouchPhase,
    pub screen: Point,
    pub time_ms: u64,
}

impl ZoomTouch {
    pub fn down(pointer_id: u32, screen: Point, time_ms: u64) -> Self {
        ZoomTouch { pointer_id, phase: TouchPhase::Down, screen, time_ms }
    }
    pub fn mv(pointer_id: u32, screen: Point, time_ms: u64) -> Self {
        ZoomTouch { pointer_id, phase: TouchPhase::Move, screen, time_ms }
    }
    pub fn up(pointer_id: u32, screen: Point, time_ms: u64) -> Self {
        ZoomTouch { pointer_id, phase: TouchPhase::Up, screen, time_ms }
    }
    pub fn cancel(pointer_id: u32, screen: Point, time_ms: u64) -> Self {
        ZoomTouch { pointer_id, phase: TouchPhase::Cancel, screen, time_ms }
    }
}

/// Per-event context computed by the integration layer (usually
/// `ZoomController::on_touch` from the selection state and hit-test).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TouchContext {
    /// The tap is in the content area and not on a link, button, editable or
    /// active selection: it may count toward a double-tap zoom.
    pub tap_allowed: bool,
    /// A single-finger drag may pan/scroll the page (false while dragging a
    /// selection handle or extending a text selection).
    pub pan_allowed: bool,
}

impl Default for TouchContext {
    fn default() -> Self {
        TouchContext { tap_allowed: true, pan_allowed: true }
    }
}

impl TouchContext {
    pub fn content() -> Self {
        TouchContext::default()
    }
    pub fn no_tap() -> Self {
        TouchContext { tap_allowed: false, pan_allowed: true }
    }
    pub fn no_pan() -> Self {
        TouchContext { tap_allowed: true, pan_allowed: false }
    }
}

/// Zoom gesture state machine.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ZoomState {
    Idle,
    OneFingerDrag,
    Pinching,
    SettlingZoom,
    DoubleTapAnimating,
}

/// Outputs emitted by [`ZoomGesture`] (and [`crate::ZoomController`]).
#[derive(Clone, Debug, PartialEq)]
pub enum ZoomOutput {
    /// State machine transitioned.
    StateChanged(ZoomState),
    /// Visual scale and/or scroll updated (pinch, pan, spring, double-tap).
    ZoomChanged {
        visual_scale: f32,
        scroll: Point,
        focal_layout: Option<Point>,
    },
    /// One-finger drag panned the viewport.
    Panned { scroll: Point, overscroll: Point },
    /// Second finger landed: cancel the selection long-press timer and do not
    /// open any Copy/Paste / context menu.
    SelectionCancelled,
    /// Double-tap zoom animation started towards `target_scale` at `screen`.
    DoubleTapStarted { target_scale: f32, screen: Point },
    /// Pinch released and entered `SettlingZoom`; the caller should schedule a
    /// tile re-raster at `reraster_at_ms` for `target` (final clamped state).
    SettleStarted { reraster_at_ms: u64, target: RerasterTarget },
    /// Zoom motion finished. `reraster == true` tells the caller to schedule
    /// tile invalidation (double-tap); pinch settling already scheduled it
    /// through `SettleStarted`.
    ZoomSettled { reraster: bool },
    /// Tile re-raster request (emitted by `ZoomController::poll`/`on_tick`).
    Reraster(crate::tile_invalidate::RerasterRequest),
}

/// Ease-out cubic `1 - (1 - u)^3`, used for double-tap zoom and spring settle.
pub fn ease_out_cubic(u: f32) -> f32 {
    let u = if u.is_finite() { u.clamp(0.0, 1.0) } else { 1.0 };
    1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u)
}

/// Double-tap detector: two taps within `double_tap_ms` and `double_tap_slop`
/// of each other. `allowed == false` drops any pending tap (control / link /
/// active selection), so an accidental second tap on a button never zooms.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DoubleTapDetector {
    pub double_tap_ms: u64,
    pub double_tap_slop: f32,
    last: Option<(Point, u64)>,
}

impl DoubleTapDetector {
    pub fn new(double_tap_ms: u64, double_tap_slop: f32) -> Self {
        DoubleTapDetector { double_tap_ms, double_tap_slop, last: None }
    }

    pub fn reset(&mut self) {
        self.last = None;
    }

    pub fn last_tap(&self) -> Option<(Point, u64)> {
        self.last
    }

    /// Feed a completed tap at `screen` on `time_ms`. Returns `Some(screen)`
    /// when it completes a double-tap.
    pub fn on_tap(&mut self, screen: Point, time_ms: u64, allowed: bool) -> Option<Point> {
        if !allowed {
            self.reset();
            return None;
        }
        if let Some((prev, t)) = self.last {
            let dt = time_ms.saturating_sub(t);
            if time_ms >= t
                && dt <= self.double_tap_ms
                && prev.distance(screen) <= self.double_tap_slop
            {
                self.reset();
                return Some(screen);
            }
        }
        self.last = Some((screen, time_ms));
        None
    }
}

#[derive(Clone, Copy, Debug)]
struct Pointer {
    id: u32,
    start: Point,
    last: Point,
    start_time: u64,
}

impl Pointer {
    fn new(id: u32, screen: Point, time_ms: u64) -> Self {
        Pointer { id, start: screen, last: screen, start_time: time_ms }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
struct SettleAnim {
    start_ms: u64,
    dur_ms: u64,
    from_visual: f32,
    to_visual: f32,
    from_scroll: Point,
    to_scroll: Point,
    from_overscroll: Point,
    to_overscroll: Point,
    target_zoom: ViewportZoom,
}

#[derive(Clone, Copy, Debug, PartialEq)]
struct DoubleTapAnim {
    start_ms: u64,
    dur_ms: u64,
    from_visual: f32,
    to_visual: f32,
    focal_layout: Point,
    doc_focal: Point,
}

fn mid(a: Point, b: Point) -> Point {
    Point::new((a.x + b.x) * 0.5, (a.y + b.y) * 0.5)
}

fn sub(a: Point, b: Point) -> Point {
    Point::new(a.x - b.x, a.y - b.y)
}

fn lerp(a: f32, b: f32, t: f32) -> f32 {
    a + (b - a) * t
}

/// Multi-touch pinch / pan / double-tap zoom recognizer.
#[derive(Clone, Debug)]
pub struct ZoomGesture {
    pub cfg: ZoomConfig,
    pub limits: ZoomLimits,
    pub double_tap: DoubleTapDetector,
    state: ZoomState,
    pointers: [Option<Pointer>; 2],
    moved: bool,
    pinch_start_dist: f32,
    pinch_start_visual: f32,
    /// Document point under the initial pinch midpoint; kept pinned under the
    /// moving midpoint while the scale changes (start-anchored so sequential
    /// pointer events cannot accumulate drift).
    pinch_doc_focal: Point,
    last_focal_layout: Point,
    settle: Option<SettleAnim>,
    settle_deadline: u64,
    anim: Option<DoubleTapAnim>,
}

impl Default for ZoomGesture {
    fn default() -> Self {
        let cfg = ZoomConfig::default();
        let limits = cfg.limits();
        ZoomGesture::with_config(cfg, limits)
    }
}

impl ZoomGesture {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn with_config(cfg: ZoomConfig, limits: ZoomLimits) -> Self {
        let cfg = cfg.normalized();
        let mut limits = limits;
        limits.min_scale = limits.min_scale.max(0.05);
        limits.max_scale = limits.max_scale.max(limits.min_scale);
        let double_tap = DoubleTapDetector::new(cfg.double_tap_ms, cfg.double_tap_slop);
        ZoomGesture {
            cfg,
            limits,
            double_tap,
            state: ZoomState::Idle,
            pointers: [None, None],
            moved: false,
            pinch_start_dist: 1.0,
            pinch_start_visual: 1.0,
            pinch_doc_focal: Point::ZERO,
            last_focal_layout: Point::ZERO,
            settle: None,
            settle_deadline: 0,
            anim: None,
        }
    }

    pub fn state(&self) -> ZoomState {
        self.state
    }

    /// Number of tracked pointers currently down (0, 1 or 2).
    pub fn active_pointers(&self) -> usize {
        self.pointers.iter().filter(|p| p.is_some()).count()
    }

    pub fn tracked_pointer_ids(&self) -> Vec<u32> {
        self.pointers.iter().filter_map(|p| p.map(|p| p.id)).collect()
    }

    pub fn is_idle(&self) -> bool {
        self.state == ZoomState::Idle
    }

    pub fn is_pinching(&self) -> bool {
        self.state == ZoomState::Pinching
    }

    pub fn is_animating(&self) -> bool {
        matches!(self.state, ZoomState::SettlingZoom | ZoomState::DoubleTapAnimating)
    }

    /// True while the current pointer sequence has moved far enough to be a
    /// drag instead of a tap (the selection layer uses this to cancel taps).
    pub fn has_moved(&self) -> bool {
        self.moved
    }

    fn set_state(&mut self, state: ZoomState, out: &mut Vec<ZoomOutput>) {
        if self.state != state {
            self.state = state;
            out.push(ZoomOutput::StateChanged(state));
        }
    }

    fn slot_of(&self, id: u32) -> Option<usize> {
        for (i, slot) in self.pointers.iter().enumerate() {
            if let Some(p) = slot {
                if p.id == id {
                    return Some(i);
                }
            }
        }
        None
    }

    /// Feed one pointer event.
    pub fn on_touch(
        &mut self,
        zoom: &mut ViewportZoom,
        input: ZoomTouch,
        ctx: TouchContext,
    ) -> Vec<ZoomOutput> {
        match input.phase {
            TouchPhase::Down => self.on_down(zoom, input, ctx),
            TouchPhase::Move => self.on_move(zoom, input, ctx),
            TouchPhase::Up => self.on_up(zoom, input, ctx),
            TouchPhase::Cancel => self.on_cancel(zoom, input),
        }
    }

    /// Advance animations and timers. Call every frame or at least every
    /// 16–50 ms while gestures / settles are active.
    pub fn on_tick(&mut self, zoom: &mut ViewportZoom, now_ms: u64) -> Vec<ZoomOutput> {
        let mut out = Vec::new();
        match self.state {
            ZoomState::SettlingZoom => {
                if let Some(anim) = self.settle {
                    let elapsed = now_ms.saturating_sub(anim.start_ms) as f32;
                    let u = (elapsed / anim.dur_ms.max(1) as f32).clamp(0.0, 1.0);
                    let e = ease_out_cubic(u);
                    zoom.visual_scale = lerp(anim.from_visual, anim.to_visual, e);
                    zoom.scroll = Point::new(
                        lerp(anim.from_scroll.x, anim.to_scroll.x, e),
                        lerp(anim.from_scroll.y, anim.to_scroll.y, e),
                    );
                    zoom.overscroll = Point::new(
                        lerp(anim.from_overscroll.x, anim.to_overscroll.x, e),
                        lerp(anim.from_overscroll.y, anim.to_overscroll.y, e),
                    );
                    if u >= 1.0 {
                        *zoom = anim.target_zoom;
                        self.settle = None;
                    }
                    out.push(ZoomOutput::ZoomChanged {
                        visual_scale: zoom.visual_scale,
                        scroll: zoom.scroll,
                        focal_layout: None,
                    });
                }
                if now_ms >= self.settle_deadline {
                    if let Some(anim) = self.settle.take() {
                        *zoom = anim.target_zoom;
                    }
                    self.settle_deadline = 0;
                    self.set_state(ZoomState::Idle, &mut out);
                    out.push(ZoomOutput::ZoomSettled { reraster: false });
                }
            }
            ZoomState::DoubleTapAnimating => {
                let Some(anim) = self.anim else {
                    self.set_state(ZoomState::Idle, &mut out);
                    return out;
                };
                let elapsed = now_ms.saturating_sub(anim.start_ms) as f32;
                let u = (elapsed / anim.dur_ms.max(1) as f32).clamp(0.0, 1.0);
                let e = ease_out_cubic(u);
                let s = lerp(anim.from_visual, anim.to_visual, e);
                zoom.zoom_to_visual_scale_about_layout(anim.focal_layout, anim.doc_focal, s);
                out.push(ZoomOutput::ZoomChanged {
                    visual_scale: zoom.visual_scale,
                    scroll: zoom.scroll,
                    focal_layout: Some(anim.focal_layout),
                });
                if u >= 1.0 {
                    zoom.zoom_to_visual_scale_about_layout(
                        anim.focal_layout,
                        anim.doc_focal,
                        anim.to_visual,
                    );
                    self.anim = None;
                    self.set_state(ZoomState::Idle, &mut out);
                    out.push(ZoomOutput::ZoomSettled { reraster: true });
                }
            }
            _ => {}
        }
        out
    }

    fn on_down(
        &mut self,
        zoom: &mut ViewportZoom,
        input: ZoomTouch,
        _ctx: TouchContext,
    ) -> Vec<ZoomOutput> {
        let mut out = Vec::new();
        // A new touch interrupts any settle / double-tap animation: snap to
        // the final values so the new gesture starts from a stable state.
        if self.is_animating() {
            let before = *zoom;
            if let Some(anim) = self.settle.take() {
                *zoom = anim.target_zoom;
            }
            if let Some(anim) = self.anim.take() {
                zoom.zoom_to_visual_scale_about_layout(
                    anim.focal_layout,
                    anim.doc_focal,
                    anim.to_visual,
                );
            }
            self.settle_deadline = 0;
            if *zoom != before {
                out.push(ZoomOutput::ZoomChanged {
                    visual_scale: zoom.visual_scale,
                    scroll: zoom.scroll,
                    focal_layout: None,
                });
            }
        }

        if self.state == ZoomState::Pinching {
            // Third finger: ignored for pinch math (two tracked pointers).
            return out;
        }

        if self.pointers[0].is_none() {
            self.pointers[0] = Some(Pointer::new(input.pointer_id, input.screen, input.time_ms));
            self.pointers[1] = None;
            self.moved = false;
            self.last_focal_layout = Point::ZERO;
            self.set_state(ZoomState::OneFingerDrag, &mut out);
            return out;
        }

        // Duplicate id (should not happen) or second finger.
        if self.pointers[0].map(|p| p.id) == Some(input.pointer_id) {
            return out;
        }
        if self.pointers[1].is_none() {
            let p0 = match self.pointers[0] {
                Some(p) => p,
                None => return out,
            };
            self.pointers[1] =
                Some(Pointer::new(input.pointer_id, input.screen, input.time_ms));
            let dist = p0.last.distance(input.screen);
            self.pinch_start_dist = if dist > 1.0 { dist } else { 1.0 };
            self.pinch_start_visual = zoom.visual_scale;
            self.last_focal_layout = zoom.screen_to_layout(mid(p0.last, input.screen));
            self.pinch_doc_focal = zoom.doc_focal_from_layout(self.last_focal_layout);
            self.moved = true;
            self.double_tap.reset();
            self.set_state(ZoomState::Pinching, &mut out);
            out.push(ZoomOutput::SelectionCancelled);
        }
        out
    }

    fn on_move(
        &mut self,
        zoom: &mut ViewportZoom,
        input: ZoomTouch,
        ctx: TouchContext,
    ) -> Vec<ZoomOutput> {
        let mut out = Vec::new();
        match self.state {
            ZoomState::Pinching => {
                let Some(slot) = self.slot_of(input.pointer_id) else {
                    return out;
                };
                if let Some(p) = self.pointers[slot].as_mut() {
                    p.last = input.screen;
                }
                if !self.limits.allows_user_zoom() {
                    return out;
                }
                let (Some(p0), Some(p1)) = (self.pointers[0], self.pointers[1]) else {
                    return out;
                };
                let dist = p0.last.distance(p1.last);
                let focal = mid(p0.last, p1.last);
                let focal_layout = zoom.screen_to_layout(focal);
                let raw = self.pinch_start_visual * (dist / self.pinch_start_dist);
                let visual = damped_visual_scale(raw, &self.limits, self.cfg.rubber_band_factor);
                zoom.zoom_to_visual_scale_about_layout(
                    focal_layout,
                    self.pinch_doc_focal,
                    visual,
                );
                self.last_focal_layout = focal_layout;
                out.push(ZoomOutput::ZoomChanged {
                    visual_scale: zoom.visual_scale,
                    scroll: zoom.scroll,
                    focal_layout: Some(focal_layout),
                });
            }
            ZoomState::OneFingerDrag => {
                let Some(p) = self.pointers[0].as_mut() else {
                    return out;
                };
                if p.id != input.pointer_id {
                    return out;
                }
                let prev = p.last;
                let start = p.start;
                p.last = input.screen;

                if !self.moved {
                    let dist_from_start = input.screen.distance(start);
                    if dist_from_start <= self.cfg.single_tap_slop {
                        return out;
                    }
                    self.moved = true;
                    self.double_tap.reset();
                    if ctx.pan_allowed {
                        let delta = sub(input.screen, start);
                        let before_scroll = zoom.scroll;
                        let before_over = zoom.overscroll;
                        let elastic = zoom.total_scale() > 1.0001;
                        zoom.pan_by_screen(delta, elastic, self.cfg.rubber_band_factor);
                        if before_scroll != zoom.scroll || before_over != zoom.overscroll {
                            out.push(ZoomOutput::Panned {
                                scroll: zoom.scroll,
                                overscroll: zoom.overscroll,
                            });
                        }
                    }
                } else if ctx.pan_allowed {
                    let delta = sub(input.screen, prev);
                    if delta.x != 0.0 || delta.y != 0.0 {
                        let before_scroll = zoom.scroll;
                        let before_over = zoom.overscroll;
                        let elastic = zoom.total_scale() > 1.0001;
                        zoom.pan_by_screen(delta, elastic, self.cfg.rubber_band_factor);
                        if before_scroll != zoom.scroll || before_over != zoom.overscroll {
                            out.push(ZoomOutput::Panned {
                                scroll: zoom.scroll,
                                overscroll: zoom.overscroll,
                            });
                        }
                    }
                }
            }
            _ => {}
        }
        out
    }

    fn on_up(
        &mut self,
        zoom: &mut ViewportZoom,
        input: ZoomTouch,
        ctx: TouchContext,
    ) -> Vec<ZoomOutput> {
        let mut out = Vec::new();
        match self.state {
            ZoomState::Pinching => {
                if self.slot_of(input.pointer_id).is_none() {
                    return out;
                }
                self.pointers[0] = None;
                self.pointers[1] = None;
                self.end_pinch(zoom, input.time_ms, &mut out);
            }
            ZoomState::OneFingerDrag => {
                let Some(p) = self.pointers[0] else {
                    return out;
                };
                if p.id != input.pointer_id {
                    return out;
                }
                self.pointers[0] = None;
                let dur = input.time_ms.saturating_sub(p.start_time);
                let moved = self.moved
                    || input.screen.distance(p.start) > self.cfg.single_tap_slop;
                if !moved && dur <= self.cfg.tap_max_ms {
                    if let Some(screen) = self.double_tap.on_tap(
                        input.screen,
                        input.time_ms,
                        ctx.tap_allowed,
                    ) {
                        let target = if zoom.visual_scale
                            <= self.cfg.double_tap_reset_threshold
                        {
                            self.cfg.double_tap_zoom
                        } else {
                            1.0
                        };
                        self.begin_double_tap(zoom, screen, target, input.time_ms, &mut out);
                        return out;
                    }
                    self.set_state(ZoomState::Idle, &mut out);
                    return out;
                }
                // Not a tap (drag / long press): clear any pending first tap.
                self.double_tap.reset();
                if zoom.overscroll.x != 0.0 || zoom.overscroll.y != 0.0 {
                    self.start_scroll_settle(zoom, input.time_ms, &mut out);
                } else {
                    self.set_state(ZoomState::Idle, &mut out);
                }
            }
            ZoomState::Idle | ZoomState::SettlingZoom | ZoomState::DoubleTapAnimating => {}
        }
        out
    }

    fn end_pinch(&mut self, zoom: &mut ViewportZoom, now_ms: u64, out: &mut Vec<ZoomOutput>) {
        let clamped_visual = self.limits.clamp_visual(zoom.visual_scale);
        let focal = self.last_focal_layout;
        let doc_focal = self.pinch_doc_focal;
        let mut target = *zoom;
        target.visual_scale = clamped_visual;
        target.overscroll = Point::ZERO;
        let total = target.total_scale();
        let raw = Point::new(
            doc_focal.x - focal.x / total,
            doc_focal.y - focal.y / total,
        );
        target.scroll = target.clamp_scroll(raw);

        let needs_anim = (target.visual_scale - zoom.visual_scale).abs() > 1e-4
            || (target.scroll.x - zoom.scroll.x).abs() > 1e-3
            || (target.scroll.y - zoom.scroll.y).abs() > 1e-3
            || zoom.overscroll.x.abs() > 1e-4
            || zoom.overscroll.y.abs() > 1e-4;
        let anim_ms = if needs_anim { self.cfg.settle_ms } else { 0 };
        let reraster_at = now_ms.saturating_add(anim_ms.max(self.cfg.reraster_delay_ms));

        self.settle = if needs_anim {
            Some(SettleAnim {
                start_ms: now_ms,
                dur_ms: anim_ms.max(1),
                from_visual: zoom.visual_scale,
                to_visual: target.visual_scale,
                from_scroll: zoom.scroll,
                to_scroll: target.scroll,
                from_overscroll: zoom.overscroll,
                to_overscroll: Point::ZERO,
                target_zoom: target,
            })
        } else {
            *zoom = target;
            None
        };
        self.settle_deadline = reraster_at;
        self.anim = None;
        self.set_state(ZoomState::SettlingZoom, out);
        out.push(ZoomOutput::SettleStarted {
            reraster_at_ms: reraster_at,
            target: RerasterTarget::from_zoom(&target),
        });
    }

    fn start_scroll_settle(&mut self, zoom: &mut ViewportZoom, now_ms: u64, out: &mut Vec<ZoomOutput>) {
        let target_scroll = zoom.clamp_scroll(zoom.scroll);
        let mut target = *zoom;
        target.scroll = target_scroll;
        target.overscroll = Point::ZERO;
        let dur = self.cfg.settle_ms.max(1);
        self.settle = Some(SettleAnim {
            start_ms: now_ms,
            dur_ms: dur,
            from_visual: zoom.visual_scale,
            to_visual: zoom.visual_scale,
            from_scroll: zoom.scroll,
            to_scroll: target_scroll,
            from_overscroll: zoom.overscroll,
            to_overscroll: Point::ZERO,
            target_zoom: target,
        });
        self.settle_deadline = now_ms.saturating_add(dur);
        self.set_state(ZoomState::SettlingZoom, out);
    }

    fn begin_double_tap(
        &mut self,
        zoom: &mut ViewportZoom,
        screen: Point,
        target_visual: f32,
        now_ms: u64,
        out: &mut Vec<ZoomOutput>,
    ) {
        let target = self.limits.clamp_visual(target_visual);
        if !self.limits.allows_user_zoom()
            || (target - zoom.visual_scale).abs() < 1e-4
        {
            self.set_state(ZoomState::Idle, out);
            return;
        }
        let focal_layout = zoom.screen_to_layout(screen);
        let doc_focal = zoom.doc_focal_from_layout(focal_layout);
        self.anim = Some(DoubleTapAnim {
            start_ms: now_ms,
            dur_ms: self.cfg.double_tap_anim_ms.max(1),
            from_visual: zoom.visual_scale,
            to_visual: target,
            focal_layout,
            doc_focal,
        });
        self.settle = None;
        self.settle_deadline = 0;
        self.set_state(ZoomState::DoubleTapAnimating, out);
        out.push(ZoomOutput::DoubleTapStarted { target_scale: target, screen });
    }

    /// Public helper: run a double-tap zoom animation to an explicit visual
    /// scale (e.g. a fitted paragraph width from
    /// [`ViewportZoom::fit_width_visual_scale`]). Only call while idle.
    pub fn animate_double_tap_to(
        &mut self,
        zoom: &mut ViewportZoom,
        screen: Point,
        target_visual: f32,
        now_ms: u64,
    ) -> Vec<ZoomOutput> {
        let mut out = Vec::new();
        self.begin_double_tap(zoom, screen, target_visual, now_ms, &mut out);
        out
    }

    fn on_cancel(&mut self, zoom: &mut ViewportZoom, input: ZoomTouch) -> Vec<ZoomOutput> {
        let mut out = Vec::new();
        match self.state {
            ZoomState::Pinching => {
                if self.slot_of(input.pointer_id).is_none() {
                    return out;
                }
                self.pointers[0] = None;
                self.pointers[1] = None;
                self.end_pinch(zoom, input.time_ms, &mut out);
            }
            ZoomState::OneFingerDrag => {
                if self.pointers[0].map(|p| p.id) != Some(input.pointer_id) {
                    return out;
                }
                self.pointers[0] = None;
                self.double_tap.reset();
                if zoom.overscroll.x != 0.0 || zoom.overscroll.y != 0.0 {
                    self.start_scroll_settle(zoom, input.time_ms, &mut out);
                } else {
                    self.set_state(ZoomState::Idle, &mut out);
                }
            }
            _ => {}
        }
        out
    }
}
