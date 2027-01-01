//! Tile / layer re-raster bookkeeping for zoom.
//!
//! While the user is pinching (`Pinching`) or a double-tap animation is
//! running (`DoubleTapAnimating`) the compositor keeps reusing the textures it
//! already has and only updates the GPU transform — this is what keeps the
//! gesture at 60 FPS. Only when the zoom stops (`SettlingZoom` finished /
//! double-tap animation ended) are the visible tiles marked for a redraw at
//! the real resolution (`total_scale = page_zoom * visual_scale`), so crisp
//! text/vectors come back after `reraster_delay_ms` (~120 ms, debounced so a
//! quick follow-up pinch cancels the pending pass).
//!
//! Tiles are indexed on a grid anchored at the document origin. A tile covers
//! `tile_size_px` screen pixels, which is `tile_size_px / scale` document CSS
//! pixels at the target scale.

use nova_selection::{Rect, Size};
use crate::viewport_zoom::ViewportZoom;

/// Default tile edge in screen/layout pixels.
pub const TILE_SIZE_PX: f32 = 256.0;
/// Default debounce between zoom stop and tile re-raster.
pub const RERASTER_DELAY_MS: u64 = 120;

/// Why tiles are being re-rasterised (useful for tracing / prioritisation).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RerasterReason {
    /// Pinch released and zoom settled.
    ZoomSettled,
    /// Double-tap zoom animation finished.
    DoubleTapSettled,
    /// Explicit scale change (e.g. snapshot after programmatic zoom).
    ScaleChanged,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TileConfig {
    /// Tile edge length in screen pixels (at the target scale).
    pub tile_size_px: f32,
    /// Delay after zoom stops before re-raster is requested.
    pub reraster_delay_ms: u64,
    /// Maximum tiles per request (the rest are clipped, region still covers
    /// at least `max_tiles` tiles from the top-left of the visible area).
    pub max_tiles: usize,
}

impl Default for TileConfig {
    fn default() -> Self {
        TileConfig {
            tile_size_px: TILE_SIZE_PX,
            reraster_delay_ms: RERASTER_DELAY_MS,
            max_tiles: 64,
        }
    }
}

/// Tile index on the document-anchored grid.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub struct TileId {
    pub col: u32,
    pub row: u32,
}

/// Target scale + visible document region captured when zoom stops.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct RerasterTarget {
    /// Effective scale the tiles must be rasterised at.
    pub scale: f32,
    /// Visible document CSS rectangle (expanded to whole tiles by the grid).
    pub doc_rect: Rect,
}

impl RerasterTarget {
    pub fn from_zoom(zoom: &ViewportZoom) -> Self {
        RerasterTarget {
            scale: zoom.total_scale(),
            doc_rect: zoom.visible_doc_rect(),
        }
    }

    /// Snapshot for a zoom state that is still animating towards its final
    /// values (`visual_scale` + `scroll`), e.g. while a spring settle runs.
    pub fn from_zoom_state(zoom: &ViewportZoom, visual_scale: f32, scroll: nova_selection::Point) -> Self {
        let mut snapshot = *zoom;
        snapshot.visual_scale = visual_scale.max(0.05);
        snapshot.scroll = snapshot.clamp_scroll(scroll);
        snapshot.overscroll = nova_selection::Point::ZERO;
        RerasterTarget {
            scale: snapshot.total_scale(),
            doc_rect: snapshot.visible_doc_rect(),
        }
    }
}

/// A re-raster request emitted once the debounce delay elapsed.
#[derive(Clone, Debug, PartialEq)]
pub struct RerasterRequest {
    /// Monotonic generation; newer requests supersede older in-flight ones.
    pub generation: u64,
    pub reason: RerasterReason,
    /// Real resolution to rasterise at (effective scale).
    pub scale: f32,
    /// Visible document region in CSS px.
    pub doc_rect: Rect,
    /// Tiles to redraw at real resolution.
    pub tiles: Vec<TileId>,
    /// Document CSS rect covered by a single tile at `scale`.
    pub tile_doc_size: Size,
}

impl RerasterRequest {
    /// Document CSS rectangle of `tile` for this request.
    pub fn tile_doc_rect(&self, tile: TileId) -> Rect {
        Rect::new(
            tile.col as f32 * self.tile_doc_size.w,
            tile.row as f32 * self.tile_doc_size.h,
            self.tile_doc_size.w,
            self.tile_doc_size.h,
        )
    }

    /// Union of all requested tiles in document CSS px.
    pub fn covered_doc_rect(&self) -> Option<Rect> {
        let mut it = self.tiles.iter();
        let first = *it.next()?;
        let mut r = self.tile_doc_rect(first);
        for t in it {
            r = r.union(self.tile_doc_rect(*t));
        }
        Some(r)
    }

    /// True when the request covers the whole `doc_rect` it was built from.
    pub fn covers_visible(&self) -> bool {
        match self.covered_doc_rect() {
            Some(c) => {
                let r = self.doc_rect;
                c.x <= r.x + 0.01
                    && c.y <= r.y + 0.01
                    && c.right() >= r.right() - 0.01
                    && c.bottom() >= r.bottom() - 0.01
            }
            None => self.doc_rect.is_empty(),
        }
    }
}

/// Document CSS rect of one tile at `scale`.
pub fn tile_doc_rect(tile: TileId, scale: f32, tile_size_px: f32) -> Rect {
    let ts = tile_size_px / scale.max(0.05);
    Rect::new(tile.col as f32 * ts, tile.row as f32 * ts, ts, ts)
}

/// Tiles overlapping `doc_rect` at `scale`, top-left to bottom-right.
pub fn tiles_for_doc_rect(
    doc_rect: Rect,
    scale: f32,
    tile_size_px: f32,
    max_tiles: usize,
) -> Vec<TileId> {
    if doc_rect.is_empty() || max_tiles == 0 {
        return Vec::new();
    }
    let s = if scale.is_finite() { scale.max(0.05) } else { 1.0 };
    let ts = (if tile_size_px.is_finite() { tile_size_px } else { TILE_SIZE_PX }).max(1.0) / s;
    let x0 = doc_rect.x.max(0.0);
    let y0 = doc_rect.y.max(0.0);
    let x1 = doc_rect.right().max(x0);
    let y1 = doc_rect.bottom().max(y0);
    // Half-open tile range; a rect ending exactly on a tile boundary does not
    // pull in the next tile.
    let c0 = (x0 / ts).floor() as i64;
    let r0 = (y0 / ts).floor() as i64;
    let c1 = (((x1 - 0.001).max(x0)) / ts).floor() as i64;
    let r1 = (((y1 - 0.001).max(y0)) / ts).floor() as i64;
    let mut out = Vec::new();
    for row in r0..=r1.max(r0) {
        for col in c0..=c1.max(c0) {
            if col < 0 || row < 0 {
                continue;
            }
            if out.len() >= max_tiles {
                return out;
            }
            out.push(TileId { col: col as u32, row: row as u32 });
        }
        if out.len() >= max_tiles {
            break;
        }
    }
    out
}

#[derive(Clone, Copy, Debug, PartialEq)]
struct PendingReraster {
    target: RerasterTarget,
    ready_ms: u64,
    reason: RerasterReason,
}

/// Debounced tile invalidator. One pending request at a time; scheduling a new
/// one replaces the old target and deadline. Call [`TileInvalidator::cancel`]
/// when a new gesture starts and [`TileInvalidator::poll`] every tick/frame.
#[derive(Clone, Debug)]
pub struct TileInvalidator {
    pub cfg: TileConfig,
    pending: Option<PendingReraster>,
    generation: u64,
    emitted: u64,
}

impl Default for TileInvalidator {
    fn default() -> Self {
        TileInvalidator::new()
    }
}

impl TileInvalidator {
    pub fn new() -> Self {
        TileInvalidator::with_config(TileConfig::default())
    }

    pub fn with_config(cfg: TileConfig) -> Self {
        let mut cfg = cfg;
        if !cfg.tile_size_px.is_finite() || cfg.tile_size_px < 1.0 {
            cfg.tile_size_px = TILE_SIZE_PX;
        }
        if cfg.max_tiles == 0 {
            cfg.max_tiles = 1;
        }
        TileInvalidator { cfg, pending: None, generation: 0, emitted: 0 }
    }

    /// Drop a pending re-raster (new zoom gesture started before the redraw).
    pub fn cancel(&mut self) {
        self.pending = None;
    }

    pub fn is_pending(&self) -> bool {
        self.pending.is_some()
    }

    pub fn pending_deadline(&self) -> Option<u64> {
        self.pending.map(|p| p.ready_ms)
    }

    /// Number of requests emitted so far.
    pub fn emitted(&self) -> u64 {
        self.emitted
    }

    /// Generation of the last emitted request.
    pub fn generation(&self) -> u64 {
        self.generation
    }

    /// Schedule a re-raster for an explicit target at an absolute time.
    pub fn schedule_at(&mut self, target: RerasterTarget, ready_ms: u64, reason: RerasterReason) {
        self.pending = Some(PendingReraster { target, ready_ms, reason });
    }

    /// Schedule a re-raster of the current `zoom` state `delay_ms` from now.
    /// Returns the absolute ready time.
    pub fn schedule_with_delay(
        &mut self,
        zoom: &ViewportZoom,
        now_ms: u64,
        delay_ms: u64,
        reason: RerasterReason,
    ) -> u64 {
        let ready = now_ms.saturating_add(delay_ms);
        self.schedule_at(RerasterTarget::from_zoom(zoom), ready, reason);
        ready
    }

    /// Schedule using the configured `reraster_delay_ms`.
    pub fn schedule(&mut self, zoom: &ViewportZoom, now_ms: u64, reason: RerasterReason) -> u64 {
        let delay = self.cfg.reraster_delay_ms;
        self.schedule_with_delay(zoom, now_ms, delay, reason)
    }

    /// Emit a [`RerasterRequest`] once the deadline has arrived.
    pub fn poll(&mut self, now_ms: u64) -> Option<RerasterRequest> {
        let pending = self.pending?;
        if now_ms < pending.ready_ms {
            return None;
        }
        self.pending = None;
        self.generation += 1;
        self.emitted += 1;
        let scale = pending.target.scale.max(0.05);
        let tiles = tiles_for_doc_rect(
            pending.target.doc_rect,
            scale,
            self.cfg.tile_size_px,
            self.cfg.max_tiles,
        );
        let ts = self.cfg.tile_size_px / scale;
        Some(RerasterRequest {
            generation: self.generation,
            reason: pending.reason,
            scale,
            doc_rect: pending.target.doc_rect,
            tiles,
            tile_doc_size: Size::new(ts, ts),
        })
    }
}
