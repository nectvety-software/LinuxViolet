//! Document selection state: anchor/focus range, word boundaries, per-line
//! highlight rectangles (multi-box), draggable handles with swap-safe
//! crossing, and edge auto-scroll.

use crate::dom::{
    Document, EditKind, NodeId, TextData, TextPosition, TextRange,
};
use crate::geom::{Point, Rect};
use crate::hittest::hit_test_document;
use crate::viewport::Viewport;

/// Which endpoint of the selection a handle controls (in visual order, so
/// Start is always the earlier endpoint and End the later one).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HandleKind {
    Start,
    End,
}

/// Handle geometry constants in screen pixels (never scaled by page zoom).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HandleSpec {
    pub radius: f32,
    /// Length of the stem between the text edge and the knob.
    pub stem: f32,
    /// Extra touch padding around the knob.
    pub touch_pad: f32,
}

impl Default for HandleSpec {
    fn default() -> Self {
        HandleSpec { radius: 18.0, stem: 22.0, touch_pad: 18.0 }
    }
}

/// Screen-space geometry of one handle.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HandleGeometry {
    pub kind: HandleKind,
    /// Point on the text edge the handle belongs to.
    pub anchor: Point,
    /// Center of the draggable knob.
    pub center: Point,
    pub radius: f32,
    pub stem: f32,
}

/// One highlight box for a single line box (already clipped to the visible
/// viewport of its frame and the content window).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct HighlightRect {
    pub node: NodeId,
    pub line: usize,
    pub frame: crate::dom::FrameId,
    /// Top-level document visual coordinates before viewport scroll/zoom.
    pub doc_rect: Rect,
    /// Screen-space rectangle, clipped to `clip`.
    pub rect: Rect,
    /// Screen-space clip rectangle used (content window ∩ frame viewport).
    pub clip: Rect,
}

/// Selection anchor/focus pair. `anchor` is where the gesture started and
/// `focus` is the moving end; `DocumentSelectionState::normalized` orders
/// them into `start..end` for highlighting and copying.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SelectionRange {
    pub anchor: TextPosition,
    pub focus: TextPosition,
}

impl SelectionRange {
    pub fn new(anchor: TextPosition, focus: TextPosition) -> Self {
        SelectionRange { anchor, focus }
    }

    pub fn normalized(&self) -> (TextPosition, TextPosition) {
        if self.anchor <= self.focus {
            (self.anchor, self.focus)
        } else {
            (self.focus, self.anchor)
        }
    }
}

/// Auto-scroll tuning: edge band height (screen px), start/peak speed.
pub const AUTO_SCROLL_EDGE: f32 = 64.0;
pub const AUTO_SCROLL_MIN: f32 = 60.0;
pub const AUTO_SCROLL_MAX: f32 = 1400.0;

/// Unicode-aware word characters: letters/digits/underscore plus combining
/// marks (so decomposed Vietnamese diacritics stay inside the word).
pub fn is_word_char(c: char) -> bool {
    c.is_alphanumeric()
        || c == '_'
        || matches!(
            c as u32,
            0x0300..=0x036F
                | 0x1AB0..=0x1AFF
                | 0x1DC0..=0x1DFF
                | 0x20D0..=0x20FF
                | 0xFE20..=0xFE2F
        )
}

/// Byte bounds of the word touching `byte_offset` inside `text`, or `None`
/// when the offset sits on whitespace/punctuation only.
pub fn word_bounds(text: &str, byte_offset: usize) -> Option<(usize, usize)> {
    let mut off = byte_offset.min(text.len());
    while off > 0 && !text.is_char_boundary(off) {
        off -= 1;
    }
    // Grow from the character at the offset. Whitespace/punctuation selects
    // nothing; only an offset at the very end of the text falls back to the
    // last character so pressing past the last glyph still picks its word.
    let chars: Vec<(usize, char)> = text.char_indices().collect();
    let idx_at = chars.iter().position(|(i, _)| *i >= off).unwrap_or(chars.len());
    let seed = if idx_at < chars.len() {
        if is_word_char(chars[idx_at].1) {
            idx_at
        } else {
            return None;
        }
    } else if idx_at > 0 && is_word_char(chars[idx_at - 1].1) {
        idx_at - 1
    } else {
        return None;
    };
    // Combining marks next to a base char stay inside the word.
    let mut lo = seed;
    while lo > 0 && is_word_char(chars[lo - 1].1) {
        lo -= 1;
    }
    let mut hi = seed + 1;
    while hi < chars.len() && is_word_char(chars[hi].1) {
        hi += 1;
    }
    let start = chars[lo].0;
    let end = if hi < chars.len() { chars[hi].0 } else { text.len() };
    if end > start {
        Some((start, end))
    } else {
        None
    }
}

/// True when a text node contributes to selections/copy: not hidden and not
/// inside a `user-select: none` subtree (unless it belongs to an editable).
fn is_selectable_text(doc: &Document, id: NodeId) -> bool {
    let Some(n) = doc.nodes().get(id as usize) else { return false };
    if n.hidden || n.text().is_none() {
        return false;
    }
    doc.editable_host(id).is_some() || !doc.is_user_select_none(id)
}

/// Resolve a raw position to a real text node + char-boundary offset. Element
/// positions on an editable host are redirected to its first text child.
fn resolve_position(doc: &Document, pos: TextPosition) -> Option<TextPosition> {
    let node = doc.nodes().get(pos.node as usize)?;
    if let Some(t) = node.text() {
        return Some(TextPosition::new(pos.node, t.clamp_byte(pos.offset)));
    }
    if let Some(e) = node.element() {
        if e.editable.is_some() {
            if let Some(child) = doc.first_text_child(pos.node) {
                let t = doc.text(child)?;
                return Some(TextPosition::new(child, t.clamp_byte(pos.offset)));
            }
        }
    }
    None
}

/// Word range around `pos` (clamped to a text node).
pub fn word_range_at(doc: &Document, pos: TextPosition) -> Option<TextRange> {
    let p = resolve_position(doc, pos)?;
    let t = doc.text(p.node)?;
    let (a, b) = word_bounds(&t.text, p.offset)?;
    Some(TextRange::new(TextPosition::new(p.node, a), TextPosition::new(p.node, b)))
}

/// Selection state for one document. Independent of rendering: the
/// compositor/overlay layer asks for `highlight_rects`/`handles` and draws.
#[derive(Clone, Debug, Default)]
pub struct DocumentSelectionState {
    anchor: Option<TextPosition>,
    focus: Option<TextPosition>,
    dragging: Option<HandleKind>,
    /// True while a handle or post-long-press drag is active (toolbar hidden).
    pub dragging_active: bool,
    last_pointer: Option<Point>,
    /// Current auto-scroll velocity in screen px/s (positive = down).
    pub auto_scroll_velocity: f32,
}

impl DocumentSelectionState {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn anchor(&self) -> Option<TextPosition> {
        self.anchor
    }

    pub fn focus(&self) -> Option<TextPosition> {
        self.focus
    }

    pub fn dragging_handle(&self) -> Option<HandleKind> {
        self.dragging
    }

    /// Raw anchor/focus pair when both are set (even when collapsed).
    pub fn range(&self) -> Option<SelectionRange> {
        Some(SelectionRange::new(self.anchor?, self.focus?))
    }

    pub fn clear(&mut self) {
        self.anchor = None;
        self.focus = None;
        self.dragging = None;
        self.dragging_active = false;
        self.last_pointer = None;
        self.auto_scroll_velocity = 0.0;
    }

    pub fn set_range(&mut self, anchor: TextPosition, focus: TextPosition) {
        self.anchor = Some(anchor);
        self.focus = Some(focus);
        self.dragging = None;
        self.dragging_active = false;
        self.auto_scroll_velocity = 0.0;
    }

    pub fn set_caret(&mut self, pos: TextPosition) {
        self.anchor = Some(pos);
        self.focus = Some(pos);
        self.dragging = None;
        self.dragging_active = false;
        self.auto_scroll_velocity = 0.0;
    }

    pub fn caret(&self) -> Option<TextPosition> {
        self.focus.or(self.anchor)
    }

    /// True when anchor and focus are set and different.
    pub fn has_endpoints(&self) -> bool {
        matches!((self.anchor, self.focus), (Some(a), Some(f)) if a != f)
    }

    /// Normalized `(start, end)` with `start < end`, clamped to the text
    /// nodes; `None` when there is no non-collapsed selection.
    pub fn normalized(&self, doc: &Document) -> Option<(TextPosition, TextPosition)> {
        let a = resolve_position(doc, self.anchor?)?;
        let f = resolve_position(doc, self.focus?)?;
        if a == f {
            return None;
        }
        if a < f {
            Some((a, f))
        } else {
            Some((f, a))
        }
    }

    pub fn has_selection(&self, doc: &Document) -> bool {
        self.normalized(doc).is_some()
    }

    /// Select the word around `pos` (long-press). Clears the selection and
    /// returns `None` when `pos` is on whitespace or not a text position.
    pub fn select_word_at(&mut self, doc: &Document, pos: TextPosition) -> Option<TextRange> {
        let r = word_range_at(doc, pos)?;
        self.anchor = Some(r.start);
        self.focus = Some(r.end);
        self.dragging = None;
        self.dragging_active = false;
        self.auto_scroll_velocity = 0.0;
        Some(r)
    }

    pub fn select_range(&mut self, range: TextRange) {
        self.anchor = Some(range.start);
        self.focus = Some(range.end);
        self.dragging = None;
        self.dragging_active = false;
        self.auto_scroll_velocity = 0.0;
    }

    /// Select every selectable text node of the document.
    pub fn select_all(&mut self, doc: &Document) -> Option<TextRange> {
        let ids: Vec<NodeId> = doc
            .text_nodes()
            .into_iter()
            .filter(|id| {
                let n = doc.node(*id);
                !n.hidden && !(doc.is_user_select_none(*id) && doc.editable_host(*id).is_none())
            })
            .collect();
        let first = *ids.first()?;
        let last = *ids.last()?;
        let first_t = doc.text(first)?;
        let last_t = doc.text(last)?;
        if ids.len() == 1 && (first_t.text.is_empty()) {
            return None;
        }
        let range = TextRange::new(
            TextPosition::new(first, 0),
            TextPosition::new(last, last_t.text.len()),
        );
        if range.is_empty() {
            return None;
        }
        self.select_range(range);
        Some(range)
    }

    /// Select all text inside one editable host (its text descendants).
    pub fn select_all_in_host(&mut self, doc: &Document, host: NodeId) -> Option<TextRange> {
        let kind = doc.node(host).element()?.editable?;
        let _ = kind;
        let mut ids = Vec::new();
        for id in doc.text_nodes() {
            let mut cur = Some(id);
            let mut inside = false;
            while let Some(c) = cur {
                if c == host {
                    inside = true;
                    break;
                }
                cur = doc.node(c).parent;
            }
            if inside && !doc.node(id).hidden {
                ids.push(id);
            }
        }
        let first = *ids.first()?;
        let last = *ids.last()?;
        let last_len = doc.text(last)?.text.len();
        let first_len = doc.text(first)?.text.len();
        if ids.len() == 1 && first_len == 0 {
            return None;
        }
        let range = TextRange::new(
            TextPosition::new(first, 0),
            TextPosition::new(last, last_len),
        );
        if range.is_empty() {
            return None;
        }
        self.select_range(range);
        Some(range)
    }

    /// Move the focus end to `pos`, keeping the anchor (drag-to-select).
    pub fn extend_to(&mut self, doc: &Document, pos: TextPosition) -> bool {
        let Some(p) = resolve_position(doc, pos) else {
            return false;
        };
        let before = (self.anchor, self.focus);
        match self.anchor {
            None => {
                self.anchor = Some(p);
                self.focus = Some(p);
            }
            Some(_) => {
                self.focus = Some(p);
            }
        }
        before != (self.anchor, self.focus)
    }

    /// Plain text covered by the selection. Multi-node selections join node
    /// fragments with `\n`.
    pub fn selected_text(&self, doc: &Document) -> String {
        let Some((s, e)) = self.normalized(doc) else {
            return String::new();
        };
        let mut out = String::new();
        let mut first = true;
        let last_id = e.node.min(doc.nodes().len().saturating_sub(1) as NodeId);
        for id in s.node..=last_id {
            let Some(n) = doc.nodes().get(id as usize) else { continue };
            if !is_selectable_text(doc, id) {
                continue;
            }
            let Some(t) = n.text() else { continue };
            let from = if id == s.node { s.offset.min(t.text.len()) } else { 0 };
            let to = if id == e.node { e.offset.min(t.text.len()) } else { t.text.len() };
            if to <= from {
                continue;
            }
            if !first {
                out.push('\n');
            }
            out.push_str(&t.text[from..to]);
            first = false;
        }
        out
    }

    /// Edit kind when the selection (or collapsed caret) sits inside a single
    /// editable host; `None` for non-editable text.
    pub fn is_editable_selection(&self, doc: &Document) -> Option<EditKind> {
        let (na, nb) = match self.normalized(doc) {
            Some((s, e)) => (s.node, e.node),
            None => {
                let p = resolve_position(doc, self.caret()?)?;
                (p.node, p.node)
            }
        };
        let (ha, ka) = doc.editable_host(na)?;
        let (hb, kb) = doc.editable_host(nb)?;
        if ha == hb && ka == kb {
            Some(ka)
        } else {
            None
        }
    }

    // ---------------- highlight rectangles ----------------

    /// Multi-box highlight rectangles: one per line box intersecting the
    /// selection, in screen coordinates and clipped to each frame viewport
    /// and the content window.
    pub fn highlight_rects(&self, doc: &Document, viewport: &Viewport) -> Vec<HighlightRect> {
        let Some((s, e)) = self.normalized(doc) else {
            return Vec::new();
        };
        let doc_to_screen = viewport.doc_to_screen_affine();
        let content = viewport.content;
        let mut out = Vec::new();
        let max_id = doc.nodes().len().saturating_sub(1) as NodeId;
        for id in s.node..=e.node.min(max_id) {
            let Some(n) = doc.nodes().get(id as usize) else { continue };
            if !is_selectable_text(doc, id) {
                continue;
            }
            let Some(t) = n.text() else { continue };
            let start_off = if id == s.node { s.offset.min(t.text.len()) } else { 0 };
            let end_off = if id == e.node { e.offset.min(t.text.len()) } else { t.text.len() };
            if end_off <= start_off {
                continue;
            }
            let frame = doc.frame(n.frame);
            // Root frame: clip is the content window; iframes: clip is the
            // iframe viewport projected into screen space, intersected with
            // the content window.
            let clip = if frame.parent.is_none() {
                content
            } else {
                let frame_clip_doc = frame.to_top.apply_rect(frame.viewport_local());
                let frame_clip_screen = doc_to_screen.apply_rect(frame_clip_doc);
                match frame_clip_screen.intersect(content) {
                    Some(c) => c,
                    None => continue,
                }
            };
            collect_node_rects(
                &mut out,
                id,
                n.frame,
                t,
                &t.text,
                start_off,
                end_off,
                id < e.node,
                doc.frame(n.frame),
                doc_to_screen,
                clip,
            );
        }
        out
    }

    // ---------------- handles ----------------

    /// Screen geometry of the start and end handles.
    pub fn handles(
        &self,
        doc: &Document,
        viewport: &Viewport,
        spec: &HandleSpec,
    ) -> Option<(HandleGeometry, HandleGeometry)> {
        let rects = self.highlight_rects(doc, viewport);
        let first = rects.first()?;
        let last = rects.last()?;
        let usable = viewport.usable_rect();
        let inset = spec.radius + 2.0;
        let clamp_center = |p: Point| -> Point {
            let min_x = (usable.x + inset).min(usable.right());
            let max_x = (usable.right() - inset).max(min_x);
            let min_y = (usable.y + inset).min(usable.bottom());
            let max_y = (usable.bottom() - inset).max(min_y);
            Point::new(p.x.clamp(min_x, max_x), p.y.clamp(min_y, max_y))
        };
        let sa = Point::new(first.rect.x, first.rect.bottom());
        let ea = Point::new(last.rect.right(), last.rect.bottom());
        let sc = clamp_center(Point::new(sa.x, sa.y + spec.stem + spec.radius));
        let ec = clamp_center(Point::new(ea.x, ea.y + spec.stem + spec.radius));
        Some((
            HandleGeometry { kind: HandleKind::Start, anchor: sa, center: sc, radius: spec.radius, stem: spec.stem },
            HandleGeometry {
                kind: HandleKind::End,
                anchor: ea,
                center: ec,
                radius: spec.radius,
                stem: spec.stem,
            },
        ))
    }

    /// Which handle is under `screen` (touch padded), if any.
    pub fn handle_at(
        &self,
        doc: &Document,
        viewport: &Viewport,
        spec: &HandleSpec,
        screen: Point,
    ) -> Option<HandleKind> {
        let (s, e) = self.handles(doc, viewport, spec)?;
        let ds = screen.distance(s.center);
        let de = screen.distance(e.center);
        let rs = s.radius + spec.touch_pad;
        let re = e.radius + spec.touch_pad;
        match (ds <= rs, de <= re) {
            (true, true) => {
                if de <= ds {
                    Some(HandleKind::End)
                } else {
                    Some(HandleKind::Start)
                }
            }
            (true, false) => Some(HandleKind::Start),
            (false, true) => Some(HandleKind::End),
            _ => None,
        }
    }

    /// Begin dragging a handle if `screen` touches one.
    pub fn begin_handle_drag(
        &mut self,
        doc: &Document,
        viewport: &Viewport,
        spec: &HandleSpec,
        screen: Point,
    ) -> Option<HandleKind> {
        let kind = self.handle_at(doc, viewport, spec, screen)?;
        self.dragging = Some(kind);
        self.dragging_active = true;
        self.last_pointer = Some(viewport.screen_to_doc(screen));
        self.auto_scroll_velocity = 0.0;
        Some(kind)
    }

    /// Move the active handle to the text position under `screen`. Crossing
    /// the opposite handle is safe: the range stays normalized and the active
    /// endpoint flips so the knob under the finger keeps being dragged.
    pub fn drag_handle_to(&mut self, doc: &Document, viewport: &Viewport, screen: Point) -> bool {
        let doc_pt = viewport.screen_to_doc(screen);
        self.last_pointer = Some(doc_pt);
        if !self.dragging_active {
            return false;
        }
        let hit = hit_test_document(doc, viewport, screen);
        let Some(hit_pos) = hit.position() else {
            return false;
        };
        let Some(new_pos) = resolve_position(doc, hit_pos) else {
            return false;
        };
        let (Some(raw_a), Some(raw_f)) = (self.anchor, self.focus) else {
            // No previous selection: start a collapsed caret here.
            self.anchor = Some(new_pos);
            self.focus = Some(new_pos);
            return true;
        };
        let before = (raw_a, raw_f);
        let (s, e) = if raw_a <= raw_f { (raw_a, raw_f) } else { (raw_f, raw_a) };
        let start_is_anchor = raw_a <= raw_f;
        let mut a = raw_a;
        let mut f = raw_f;
        match self.dragging.unwrap_or(HandleKind::End) {
            HandleKind::Start => {
                if start_is_anchor {
                    a = new_pos;
                } else {
                    f = new_pos;
                }
                if new_pos > e {
                    self.dragging = Some(HandleKind::End);
                } else {
                    self.dragging = Some(HandleKind::Start);
                }
            }
            HandleKind::End => {
                if start_is_anchor {
                    f = new_pos;
                } else {
                    a = new_pos;
                }
                if new_pos < s {
                    self.dragging = Some(HandleKind::Start);
                } else {
                    self.dragging = Some(HandleKind::End);
                }
            }
        }
        self.anchor = Some(a);
        self.focus = Some(f);
        before != (a, f)
    }

    /// Finish the current drag; returns the handle that was active.
    pub fn end_drag(&mut self) -> Option<HandleKind> {
        self.dragging_active = false;
        self.last_pointer = None;
        self.auto_scroll_velocity = 0.0;
        self.dragging.take()
    }

    // ---------------- auto-scroll ----------------

    /// Advance edge auto-scroll while dragging. `screen_pointer` is the
    /// finger position in screen pixels and `dt_s` the elapsed seconds.
    /// Returns the document-space scroll delta to add to `viewport.scroll`.
    /// The velocity ramps up toward the target speed for the current edge
    /// depth and decays to 0 when the finger leaves the edge band.
    pub fn auto_scroll_delta(
        &mut self,
        viewport: &Viewport,
        screen_pointer: Point,
        dt_s: f32,
    ) -> Point {
        if !self.dragging_active || dt_s <= 0.0 {
            self.auto_scroll_velocity = 0.0;
            return Point::ZERO;
        }
        let usable = viewport.usable_rect();
        let edge = AUTO_SCROLL_EDGE.min(usable.h * 0.25).max(1.0);
        let mut target = 0.0f32;
        if screen_pointer.y < usable.y + edge {
            let depth = ((usable.y + edge - screen_pointer.y) / edge).clamp(0.0, 1.0);
            target = -(AUTO_SCROLL_MIN + (AUTO_SCROLL_MAX - AUTO_SCROLL_MIN) * depth.powf(1.5));
        } else if screen_pointer.y > usable.bottom() - edge {
            let depth = ((screen_pointer.y - (usable.bottom() - edge)) / edge).clamp(0.0, 1.0);
            target = AUTO_SCROLL_MIN + (AUTO_SCROLL_MAX - AUTO_SCROLL_MIN) * depth.powf(1.5);
        }
        let k = 1.0 - (-dt_s * 12.0).exp();
        self.auto_scroll_velocity += (target - self.auto_scroll_velocity) * k;
        if self.auto_scroll_velocity.abs() < 3.0 {
            self.auto_scroll_velocity = 0.0;
        }
        let scale = viewport.page_scale.max(0.01);
        let dy_doc = self.auto_scroll_velocity * dt_s / scale;
        Point::new(0.0, dy_doc)
    }

    pub fn stop_auto_scroll(&mut self) {
        self.auto_scroll_velocity = 0.0;
    }
}

#[allow(clippy::too_many_arguments)]
fn collect_node_rects(
    out: &mut Vec<HighlightRect>,
    node: NodeId,
    frame_id: crate::dom::FrameId,
    t: &TextData,
    text: &str,
    start_off: usize,
    end_off: usize,
    continues_after_node: bool,
    frame: &crate::dom::Frame,
    doc_to_screen: crate::geom::Affine,
    clip: Rect,
) {
    for (li, line) in t.lines.iter().enumerate() {
        let ls = line.start.min(text.len());
        let le = line.end.min(text.len());
        let a = ls.max(start_off);
        let b = le.min(end_off);
        if b <= a {
            continue;
        }
        let nchars = line.char_count(text);
        if nchars == 0 {
            continue;
        }
        let cw = line.char_width(text);
        let c0 = text[ls..a].chars().count() as f32;
        let c1 = text[ls..b].chars().count() as f32;
        let x0 = line.rect.x + cw * c0;
        let mut x1 = line.rect.x + cw * c1;
        // If the selection continues after this line, paint to the line's
        // right edge so wrapped selections look continuous.
        if b >= le && (end_off > le || continues_after_node) {
            x1 = x1.max(line.rect.right());
        }
        if x1 - x0 <= 0.0 {
            continue;
        }
        let local = Rect::new(x0, line.rect.y, x1 - x0, line.rect.h);
        let doc_rect = frame.to_top.apply_rect(local);
        let screen_rect = doc_to_screen.apply_rect(doc_rect);
        if let Some(rect) = screen_rect.intersect(clip) {
            if rect.w > 0.5 && rect.h > 0.5 {
                out.push(HighlightRect {
                    node,
                    line: li,
                    frame: frame_id,
                    doc_rect,
                    rect,
                    clip,
                });
            }
        }
    }
}
