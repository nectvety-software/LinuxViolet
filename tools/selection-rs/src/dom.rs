//! Lightweight document/layout model used by the selection subsystem.
//!
//! A real browser engine owns the DOM; the selection layer only needs a flat,
//! deterministic snapshot of the parts that matter for hit-testing and
//! highlighting: element boxes with their selection-related computed flags
//! (`editable`, `user-select: none`, link href, image src), text nodes split
//! into line boxes, and nested frames (iframes) with their own scroll and
//! scale transform. Adapters for Gecko (L1/L2) or the C benchmark browser
//! populate this model from their own tree.

use crate::geom::{Affine, Point, Rect, Size};

pub type NodeId = u32;
pub type FrameId = u32;

/// Sentinel node id used when a hit-test found nothing.
pub const NO_NODE: NodeId = u32::MAX;

/// Kind of editable host a text node belongs to.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EditKind {
    /// Single-line `<input>`.
    Input,
    /// Multi-line `<textarea>`.
    Textarea,
    /// `contenteditable` element.
    ContentEditable,
}

impl EditKind {
    /// Only single-line inputs collapse pasted line breaks.
    pub fn is_multiline(self) -> bool {
        !matches!(self, EditKind::Input)
    }
}

/// Position inside a text node. `offset` is a UTF-8 byte offset that is
/// always kept on a char boundary.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct TextPosition {
    pub node: NodeId,
    pub offset: usize,
}

impl TextPosition {
    pub const fn new(node: NodeId, offset: usize) -> Self {
        TextPosition { node, offset }
    }
}

/// Ordered text range `[start, end)`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct TextRange {
    pub start: TextPosition,
    pub end: TextPosition,
}

impl TextRange {
    pub fn new(a: TextPosition, b: TextPosition) -> Self {
        if a <= b {
            TextRange { start: a, end: b }
        } else {
            TextRange { start: b, end: a }
        }
    }

    pub fn is_empty(&self) -> bool {
        self.start == self.end
    }
}

/// One laid-out line of a text node. `[start, end)` is a byte range of the
/// node text; `rect` is in the node's frame-local CSS pixels.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct LineBox {
    pub rect: Rect,
    pub start: usize,
    pub end: usize,
    /// Width of one character in CSS px. When 0 the line width is divided
    /// evenly across its characters.
    pub char_w: f32,
}

impl LineBox {
    pub fn new(rect: Rect, start: usize, end: usize, char_w: f32) -> Self {
        LineBox { rect, start, end, char_w }
    }

    pub fn char_count(&self, text: &str) -> usize {
        let s = self.start.min(text.len());
        let e = self.end.min(text.len()).max(s);
        text[s..e].chars().count()
    }

    pub fn char_width(&self, text: &str) -> f32 {
        let n = self.char_count(text);
        if self.char_w > 0.0 {
            self.char_w
        } else if n > 0 {
            self.rect.w / n as f32
        } else {
            0.0
        }
    }

    /// Byte offset of the character boundary nearest to `x`, clamped to the
    /// line's `[start, end]` range.
    pub fn byte_of_x(&self, text: &str, x: f32) -> usize {
        let s = self.start.min(text.len());
        let e = self.end.min(text.len()).max(s);
        let n = text[s..e].chars().count();
        if n == 0 {
            return s;
        }
        let cw = self.char_width(text);
        if cw <= 0.0 {
            return s;
        }
        // Character containing x (floor), clamped to the line; x at or past
        // the right edge resolves to the line end.
        let idx = ((x - self.rect.x) / cw).floor();
        let idx = idx.clamp(0.0, n as f32) as usize;
        let off = s + text[s..e]
            .char_indices()
            .nth(idx.min(n - 1))
            .map(|(i, _)| i)
            .unwrap_or(e - s);
        if idx >= n {
            e
        } else {
            off
        }
    }

    pub fn x_of_char(&self, text: &str, char_idx: usize) -> f32 {
        let n = self.char_count(text);
        let cw = self.char_width(text);
        self.rect.x + cw * char_idx.min(n) as f32
    }
}

/// Text node payload plus its line layout.
#[derive(Clone, Debug, PartialEq)]
pub struct TextData {
    pub text: String,
    pub lines: Vec<LineBox>,
}

impl TextData {
    pub fn new(text: impl Into<String>, lines: Vec<LineBox>) -> Self {
        TextData { text: text.into(), lines }
    }

    /// One line box covering the whole text at `char_w` per character.
    pub fn single_line(text: impl Into<String>, rect: Rect, char_w: f32) -> Self {
        let text = text.into();
        let len = text.len();
        let line = LineBox { rect, start: 0, end: len, char_w };
        TextData { text, lines: vec![line] }
    }

    /// Simple character-wrap layout starting at `origin`; each line is at
    /// most `width` wide and `line_h` tall. Good enough for tests and the
    /// benchmark browser, which lays out text sequentially.
    pub fn wrapped(
        text: impl Into<String>,
        origin: Point,
        width: f32,
        line_h: f32,
        char_w: f32,
    ) -> Self {
        let text = text.into();
        if text.is_empty() {
            let rect = Rect::new(origin.x, origin.y, 0.0, line_h);
            return TextData { text, lines: vec![LineBox { rect, start: 0, end: 0, char_w }] };
        }
        let cw = if char_w > 0.0 { char_w } else { 1.0 };
        let per_line = ((width / cw).floor() as usize).max(1);
        let mut lines = Vec::new();
        let mut count = 0usize;
        let mut line_start = 0usize;
        let mut y = origin.y;
        for (i, _) in text.char_indices() {
            if count == per_line {
                lines.push(LineBox {
                    rect: Rect::new(origin.x, y, per_line as f32 * cw, line_h),
                    start: line_start,
                    end: i,
                    char_w: cw,
                });
                y += line_h;
                line_start = i;
                count = 0;
            }
            count += 1;
        }
        let end = text.len();
        lines.push(LineBox {
            rect: Rect::new(origin.x, y, count as f32 * cw, line_h),
            start: line_start,
            end,
            char_w: cw,
        });
        TextData { text, lines }
    }

    /// Clamp a byte offset to `text.len()` and move it down to a char boundary.
    pub fn clamp_byte(&self, byte: usize) -> usize {
        let mut b = byte.min(self.text.len());
        while b > 0 && !self.text.is_char_boundary(b) {
            b -= 1;
        }
        b
    }

    pub fn char_index_at_byte(&self, byte: usize) -> usize {
        let b = self.clamp_byte(byte);
        self.text[..b].chars().count()
    }

    pub fn byte_at_char(&self, char_idx: usize) -> usize {
        let n = self.text.chars().count();
        if char_idx >= n {
            self.text.len()
        } else {
            self.text
                .char_indices()
                .nth(char_idx)
                .map(|(i, _)| i)
                .unwrap_or(self.text.len())
        }
    }

    /// Hit-test a frame-local point against this node's line boxes.
    pub fn position_at(&self, node: NodeId, local: Point) -> Option<TextPosition> {
        for line in &self.lines {
            if local.y >= line.rect.y
                && local.y < line.rect.bottom()
                && local.x >= line.rect.x - 2.0
                && local.x <= line.rect.right() + 2.0
            {
                let off = line.byte_of_x(&self.text, local.x);
                return Some(TextPosition::new(node, off));
            }
        }
        None
    }

    /// Best-effort line update after an in-place text edit: keeps line byte
    /// ranges inside the new text length so offsets stay valid.
    fn fix_lines_after_edit(&mut self) {
        let len = self.text.len();
        for line in &mut self.lines {
            if line.start > len {
                line.start = len;
            }
            if line.end > len {
                line.end = len;
            }
            if line.end < line.start {
                line.end = line.start;
            }
        }
        if let Some(last) = self.lines.last_mut() {
            if last.end < len {
                last.end = len;
            }
        }
    }
}

/// Image reference carried by hit-test results and context menus.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ImageRef {
    pub node: NodeId,
    pub src: String,
    pub alt: String,
}

/// Element payload: tag + computed selection-relevant flags.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ElementData {
    pub tag: String,
    pub href: Option<String>,
    pub src: Option<String>,
    pub alt: String,
    pub editable: Option<EditKind>,
    pub user_select_none: bool,
    /// Border box in the element's frame-local coordinates.
    pub box_rect: Option<Rect>,
}

impl ElementData {
    pub fn new(tag: &str) -> Self {
        ElementData { tag: tag.to_string(), ..Default::default() }
    }

    pub fn link(tag: &str, href: &str) -> Self {
        ElementData { href: Some(href.to_string()), ..ElementData::new(tag) }
    }

    pub fn image(src: &str, alt: &str, rect: Rect) -> Self {
        ElementData {
            tag: "img".to_string(),
            src: Some(src.to_string()),
            alt: alt.to_string(),
            box_rect: Some(rect),
            ..Default::default()
        }
    }

    pub fn input(rect: Rect) -> Self {
        ElementData { editable: Some(EditKind::Input), box_rect: Some(rect), ..ElementData::new("input") }
    }

    pub fn textarea(rect: Rect) -> Self {
        ElementData { editable: Some(EditKind::Textarea), box_rect: Some(rect), ..ElementData::new("textarea") }
    }

    pub fn contenteditable(rect: Rect) -> Self {
        ElementData {
            editable: Some(EditKind::ContentEditable),
            box_rect: Some(rect),
            ..ElementData::new("div")
        }
    }

    pub fn with_box(mut self, rect: Rect) -> Self {
        self.box_rect = Some(rect);
        self
    }

    pub fn with_href(mut self, href: &str) -> Self {
        self.href = Some(href.to_string());
        self
    }

    pub fn non_selectable(mut self) -> Self {
        self.user_select_none = true;
        self
    }

    pub fn tag(mut self, tag: &str) -> Self {
        self.tag = tag.to_string();
        self
    }
}

#[derive(Clone, Debug, PartialEq)]
pub enum NodeKind {
    Element(ElementData),
    Text(TextData),
}

#[derive(Clone, Debug, PartialEq)]
pub struct Node {
    pub parent: Option<NodeId>,
    pub frame: FrameId,
    pub kind: NodeKind,
    pub hidden: bool,
}

impl Node {
    pub fn element(&self) -> Option<&ElementData> {
        match &self.kind {
            NodeKind::Element(e) => Some(e),
            NodeKind::Text(_) => None,
        }
    }

    pub fn text(&self) -> Option<&TextData> {
        match &self.kind {
            NodeKind::Text(t) => Some(t),
            NodeKind::Element(_) => None,
        }
    }

    pub fn text_mut(&mut self) -> Option<&mut TextData> {
        match &mut self.kind {
            NodeKind::Text(t) => Some(t),
            NodeKind::Element(_) => None,
        }
    }
}

/// An iframe (or the root frame). Nested frames carry their own scroll and
/// CSS transform scale.
#[derive(Clone, Debug, PartialEq)]
pub struct Frame {
    pub parent: Option<FrameId>,
    /// Iframe box in the parent frame's local coordinates (before `scale`).
    pub rect_in_parent: Rect,
    /// Internal scroll offset in this frame's CSS pixels.
    pub scroll: Point,
    /// CSS transform scale applied to the iframe box.
    pub scale: f32,
    /// Size of the scrollable content in frame CSS pixels.
    pub content_size: Size,
    /// Local -> top-level document visual coordinates (computed).
    pub to_top: Affine,
    /// Inverse of `to_top` (computed).
    pub to_top_inv: Affine,
}

impl Frame {
    /// Visible region of this frame in its own local coordinates.
    pub fn viewport_local(&self) -> Rect {
        Rect::new(self.scroll.x, self.scroll.y, self.rect_in_parent.w, self.rect_in_parent.h)
    }

    /// True when a point in this frame's local coordinates falls inside the
    /// frame's visible viewport.
    pub fn contains_local(&self, local: Point) -> bool {
        let v = self.viewport_local().inflate(0.01);
        v.contains_inclusive(local)
    }

    /// Map a point in this frame's local coordinates to top-level document
    /// visual coordinates.
    pub fn local_to_top(&self, p: Point) -> Point {
        self.to_top.apply(p)
    }

    /// Map a top-level document visual point into this frame's local space.
    pub fn top_to_local(&self, p: Point) -> Point {
        self.to_top_inv.apply(p)
    }
}

/// Document snapshot for the selection layer.
#[derive(Clone, Debug, PartialEq)]
pub struct Document {
    nodes: Vec<Node>,
    frames: Vec<Frame>,
    pub url: String,
}

impl Default for Document {
    fn default() -> Self {
        Document::new()
    }
}

impl Document {
    pub fn new() -> Self {
        let root = Frame {
            parent: None,
            rect_in_parent: Rect::default(),
            scroll: Point::ZERO,
            scale: 1.0,
            content_size: Size::new(1080.0, 2000.0),
            to_top: Affine::IDENTITY,
            to_top_inv: Affine::IDENTITY,
        };
        Document { nodes: Vec::new(), frames: vec![root], url: String::new() }
    }

    pub fn with_url(mut self, url: &str) -> Self {
        self.url = url.to_string();
        self
    }

    pub fn nodes(&self) -> &[Node] {
        &self.nodes
    }

    pub fn node(&self, id: NodeId) -> &Node {
        &self.nodes[id as usize]
    }

    pub fn node_mut(&mut self, id: NodeId) -> &mut Node {
        &mut self.nodes[id as usize]
    }

    pub fn text(&self, id: NodeId) -> Option<&TextData> {
        self.nodes.get(id as usize).and_then(|n| n.text())
    }

    pub fn frame(&self, id: FrameId) -> &Frame {
        &self.frames[id as usize]
    }

    pub fn frames(&self) -> &[Frame] {
        &self.frames
    }

    pub fn set_root_viewport_size(&mut self, w: f32, h: f32) {
        self.frames[0].rect_in_parent = Rect::new(0.0, 0.0, w, h);
        self.frames[0].content_size = Size::new(w, h);
    }

    /// Add an iframe. `rect_in_parent` is its viewport box in the parent's
    /// local coordinates, `scroll` its internal scroll, `scale` its CSS
    /// transform scale.
    pub fn add_frame(
        &mut self,
        parent: FrameId,
        rect_in_parent: Rect,
        scroll: Point,
        scale: f32,
    ) -> FrameId {
        let id = self.frames.len() as FrameId;
        self.frames.push(Frame {
            parent: Some(parent),
            rect_in_parent,
            scroll,
            scale: if scale > 0.0 { scale } else { 1.0 },
            content_size: Size::new(rect_in_parent.w, rect_in_parent.h),
            to_top: Affine::IDENTITY,
            to_top_inv: Affine::IDENTITY,
        });
        self.recompute_transforms();
        id
    }

    pub fn set_frame_scroll(&mut self, frame: FrameId, scroll: Point) {
        if let Some(f) = self.frames.get_mut(frame as usize) {
            f.scroll = scroll;
        }
        self.recompute_transforms();
    }

    pub fn set_frame_scale(&mut self, frame: FrameId, scale: f32) {
        if let Some(f) = self.frames.get_mut(frame as usize) {
            f.scale = if scale > 0.0 { scale } else { 1.0 };
        }
        self.recompute_transforms();
    }

    /// Recompute cached local->top transforms for every frame (parents must
    /// have smaller ids than their children, guaranteed by `add_frame`).
    pub fn recompute_transforms(&mut self) {
        for i in 0..self.frames.len() {
            if self.frames[i].parent.is_none() {
                self.frames[i].to_top = Affine::IDENTITY;
                self.frames[i].to_top_inv = Affine::IDENTITY;
                continue;
            }
            let parent = self.frames[i].parent.unwrap() as usize;
            let rect = self.frames[i].rect_in_parent;
            let scroll = self.frames[i].scroll;
            let scale = self.frames[i].scale;
            let p = self.frames[parent].to_top;
            let local_to_parent = Affine::translate(rect.x, rect.y)
                .mul(Affine::scale(scale))
                .mul(Affine::translate(-scroll.x, -scroll.y));
            let t = p.mul(local_to_parent);
            self.frames[i].to_top = t;
            self.frames[i].to_top_inv = t.inverse().unwrap_or(Affine::IDENTITY);
        }
    }

    pub fn add_element(
        &mut self,
        parent: Option<NodeId>,
        frame: FrameId,
        data: ElementData,
    ) -> NodeId {
        let id = self.nodes.len() as NodeId;
        self.nodes.push(Node {
            parent,
            frame,
            kind: NodeKind::Element(data),
            hidden: false,
        });
        id
    }

    pub fn add_text(&mut self, parent: Option<NodeId>, frame: FrameId, text: TextData) -> NodeId {
        let id = self.nodes.len() as NodeId;
        self.nodes.push(Node {
            parent,
            frame,
            kind: NodeKind::Text(text),
            hidden: false,
        });
        id
    }

    /// Nearest ancestor (including `node`) that is an editable host.
    pub fn editable_host(&self, node: NodeId) -> Option<(NodeId, EditKind)> {
        let mut cur = Some(node);
        while let Some(id) = cur {
            let n = self.nodes.get(id as usize)?;
            if let NodeKind::Element(e) = &n.kind {
                if let Some(kind) = e.editable {
                    return Some((id, kind));
                }
            }
            cur = n.parent;
        }
        None
    }

    /// Nearest ancestor (including `node`) that is a link.
    pub fn link_of(&self, node: NodeId) -> Option<(NodeId, String)> {
        let mut cur = Some(node);
        while let Some(id) = cur {
            let n = self.nodes.get(id as usize)?;
            if let NodeKind::Element(e) = &n.kind {
                if let Some(href) = &e.href {
                    if !href.is_empty() {
                        return Some((id, href.clone()));
                    }
                }
            }
            cur = n.parent;
        }
        None
    }

    /// Nearest ancestor (including `node`) that is an image.
    pub fn image_of(&self, node: NodeId) -> Option<ImageRef> {
        let mut cur = Some(node);
        while let Some(id) = cur {
            let n = self.nodes.get(id as usize)?;
            if let NodeKind::Element(e) = &n.kind {
                if let Some(src) = &e.src {
                    return Some(ImageRef { node: id, src: src.clone(), alt: e.alt.clone() });
                }
            }
            cur = n.parent;
        }
        None
    }

    /// True when `node` or any ancestor carries `user-select: none`.
    pub fn is_user_select_none(&self, node: NodeId) -> bool {
        let mut cur = Some(node);
        while let Some(id) = cur {
            let Some(n) = self.nodes.get(id as usize) else { break };
            if let NodeKind::Element(e) = &n.kind {
                if e.user_select_none {
                    return true;
                }
            }
            cur = n.parent;
        }
        false
    }

    /// First direct text-node child of an element.
    pub fn first_text_child(&self, element: NodeId) -> Option<NodeId> {
        self.nodes
            .iter()
            .enumerate()
            .find(|(_, n)| n.parent == Some(element) && matches!(n.kind, NodeKind::Text(_)))
            .map(|(i, _)| i as NodeId)
    }

    /// All text nodes in document order.
    pub fn text_nodes(&self) -> Vec<NodeId> {
        self.nodes
            .iter()
            .enumerate()
            .filter(|(_, n)| matches!(n.kind, NodeKind::Text(_)))
            .map(|(i, _)| i as NodeId)
            .collect()
    }

    /// Clamp a position to an existing text node and char boundary.
    pub fn clamp_position(&self, pos: TextPosition) -> Option<TextPosition> {
        let t = self.text(pos.node)?;
        Some(TextPosition::new(pos.node, t.clamp_byte(pos.offset)))
    }

    /// Replace the text covered by `[start, end)` with `insert`. Returns the
    /// caret position right after the inserted text. Works inside one text
    /// node (textarea/input/contenteditable) and across nodes for
    /// contenteditable selections.
    pub fn replace_range(
        &mut self,
        start: TextPosition,
        end: TextPosition,
        insert: &str,
    ) -> Option<TextPosition> {
        let (s, e) = if start <= end { (start, end) } else { (end, start) };
        let s_off = self.clamp_position(s)?.offset;
        let e_off = self.clamp_position(e)?.offset;

        if s.node == e.node {
            let t = self.nodes.get_mut(s.node as usize)?.text_mut()?;
            let mut new_text = String::with_capacity(t.text.len() + insert.len());
            new_text.push_str(&t.text[..s_off]);
            new_text.push_str(insert);
            new_text.push_str(&t.text[e_off..]);
            t.text = new_text;
            t.fix_lines_after_edit();
            return Some(TextPosition::new(s.node, s_off + insert.len()));
        }

        // Cross-node: keep the head of the start node, append the inserted
        // text and the tail of the end node, clear everything in between.
        let tail_end = {
            let et = self.text(e.node)?;
            et.text[e_off..].to_string()
        };
        let first_off = {
            let st = self.nodes.get_mut(s.node as usize)?.text_mut()?;
            let head = st.text[..s_off].to_string();
            let new_text = format!("{}{}{}", head, insert, tail_end);
            st.text = new_text;
            st.fix_lines_after_edit();
            s_off + insert.len()
        };
        let end_node = e.node;
        for id in (s.node + 1)..=end_node {
            if let Some(t) = self.nodes.get_mut(id as usize).and_then(|n| n.text_mut()) {
                t.text.clear();
                t.fix_lines_after_edit();
            }
        }
        Some(TextPosition::new(s.node, first_off))
    }
}
