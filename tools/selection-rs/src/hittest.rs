//! Document hit-testing: maps a screen point to a text position and resolves
//! the target kind (text node, editable host, link, image or a
//! `user-select: none` region), honouring page scroll/zoom, rotation and
//! nested iframes with their own scroll/transform.

use crate::dom::{
    Document, EditKind, ElementData, FrameId, ImageRef, NodeId, NodeKind, TextData, TextPosition,
    TextRange, NO_NODE,
};
use crate::geom::Point;
use crate::selection::word_range_at;
use crate::viewport::Viewport;

#[derive(Clone, Debug, PartialEq)]
pub enum HitTestKind {
    /// Plain selectable text node.
    Text { position: TextPosition },
    /// Text inside `<input>`, `<textarea>` or `contenteditable`.
    Editable { position: TextPosition, kind: EditKind },
    /// `<a href>` (text and/or image inside it). `position` is the text
    /// position under the finger when the link wraps text, so the context
    /// menu can switch to selecting that text.
    Link {
        href: String,
        text: Option<TextPosition>,
        image: Option<ImageRef>,
    },
    /// `<img>` (not inside a link).
    Image(ImageRef),
    /// Region with `user-select: none` (selection suppressed).
    UserSelectNone,
    /// Nothing selectable under the point.
    None,
}

/// Result of `hit_test_document`.
#[derive(Clone, Debug, PartialEq)]
pub struct HitTestResult {
    pub kind: HitTestKind,
    /// Deepest node hit (text node, image, editable host or link), or
    /// `NO_NODE` when nothing was hit.
    pub node: NodeId,
    pub frame: FrameId,
    /// Point in top-level document visual coordinates.
    pub doc_point: Point,
    /// Point in the hit node's frame-local CSS coordinates.
    pub local_point: Point,
    /// Original screen point.
    pub screen_point: Point,
    /// Word range around the text position (Text / Editable / Link text).
    pub word: Option<TextRange>,
}

impl HitTestResult {
    pub fn none(screen: Point, doc: Point) -> Self {
        HitTestResult {
            kind: HitTestKind::None,
            node: NO_NODE,
            frame: 0,
            doc_point: doc,
            local_point: doc,
            screen_point: screen,
            word: None,
        }
    }

    /// Text position under the point (plain text or editable text only).
    pub fn text_position(&self) -> Option<TextPosition> {
        match &self.kind {
            HitTestKind::Text { position } => Some(*position),
            HitTestKind::Editable { position, .. } => Some(*position),
            _ => None,
        }
    }

    /// Any text position, including link text (used while dragging a handle).
    pub fn position(&self) -> Option<TextPosition> {
        match &self.kind {
            HitTestKind::Text { position } => Some(*position),
            HitTestKind::Editable { position, .. } => Some(*position),
            HitTestKind::Link { text: Some(pos), .. } => Some(*pos),
            _ => None,
        }
    }

    pub fn is_text(&self) -> bool {
        matches!(self.kind, HitTestKind::Text { .. })
    }

    pub fn is_editable(&self) -> bool {
        matches!(self.kind, HitTestKind::Editable { .. })
    }

    pub fn is_link(&self) -> bool {
        matches!(self.kind, HitTestKind::Link { .. })
    }

    pub fn is_image(&self) -> bool {
        matches!(self.kind, HitTestKind::Image(_))
    }

    pub fn is_user_select_none(&self) -> bool {
        matches!(self.kind, HitTestKind::UserSelectNone)
    }
}

/// True when the point (in top-level doc coordinates) is visible inside
/// `frame` and all of its ancestors.
fn frame_visible_at(frames: &[crate::dom::Frame], frame: FrameId, doc_point: Point) -> bool {
    let mut cur = Some(frame);
    while let Some(fid) = cur {
        let f = &frames[fid as usize];
        // The root frame is the document itself; its viewport is the
        // browser content window handled by `Viewport`, not a clip box.
        if f.parent.is_some() {
            let local = f.to_top_inv.apply(doc_point);
            if !f.contains_local(local) {
                return false;
            }
        }
        cur = f.parent;
    }
    true
}

/// Pick the deepest visible frame under the point and return the chain from
/// that frame up to the root.
fn frame_chain(doc: &Document, doc_point: Point) -> Vec<FrameId> {
    let frames = doc.frames();
    let mut start: FrameId = 0;
    for fid in (1..frames.len()).rev() {
        if frame_visible_at(frames, fid as FrameId, doc_point) {
            start = fid as FrameId;
            break;
        }
    }
    let mut chain = Vec::new();
    let mut cur = Some(start);
    while let Some(f) = cur {
        chain.push(f);
        cur = frames[f as usize].parent;
    }
    chain
}

fn hit_text_in_frame(
    doc: &Document,
    viewport: &Viewport,
    frame: FrameId,
    local: Point,
    doc_point: Point,
    screen: Point,
    node_id: NodeId,
    text: &TextData,
    pos: TextPosition,
) -> HitTestResult {
    let word = word_range_at(doc, pos);
    let kind = if let Some((_, href)) = doc.link_of(node_id) {
        HitTestKind::Link { href, text: Some(pos), image: None }
    } else if let Some((_, kind)) = doc.editable_host(node_id) {
        HitTestKind::Editable { position: pos, kind }
    } else if doc.is_user_select_none(node_id) {
        HitTestKind::UserSelectNone
    } else {
        HitTestKind::Text { position: pos }
    };
    let word = match kind {
        HitTestKind::UserSelectNone => None,
        _ => word,
    };
    let _ = (viewport, screen, text);
    HitTestResult {
        kind,
        node: node_id,
        frame,
        doc_point,
        local_point: local,
        screen_point: screen,
        word,
    }
}

fn hit_element(
    doc: &Document,
    frame: FrameId,
    local: Point,
    doc_point: Point,
    screen: Point,
    node_id: NodeId,
    e: &ElementData,
) -> Option<HitTestResult> {
    let rect = e.box_rect?;
    if !rect.contains(local) {
        return None;
    }
    let mk = |kind: HitTestKind, word: Option<TextRange>| {
        Some(HitTestResult {
            kind,
            node: node_id,
            frame,
            doc_point,
            local_point: local,
            screen_point: screen,
            word,
        })
    };
    // Image (possibly wrapped in a link).
    if let Some(src) = &e.src {
        let img = ImageRef { node: node_id, src: src.clone(), alt: e.alt.clone() };
        if let Some((_, href)) = doc.link_of(node_id) {
            return mk(HitTestKind::Link { href, text: None, image: Some(img) }, None);
        }
        return mk(HitTestKind::Image(img), None);
    }
    // Link box (padding/background area of <a>).
    if let Some(href) = &e.href {
        if !href.is_empty() {
            return mk(HitTestKind::Link { href: href.clone(), text: None, image: None }, None);
        }
    }
    // Editable host hit outside its text lines (e.g. empty textarea area).
    if let Some(kind) = e.editable {
        let pos = match doc.first_text_child(node_id) {
            Some(child) => {
                let len = doc.text(child).map(|t| t.text.len()).unwrap_or(0);
                TextPosition::new(child, len)
            }
            None => TextPosition::new(node_id, 0),
        };
        let word = word_range_at(doc, pos);
        return mk(HitTestKind::Editable { position: pos, kind }, word);
    }
    if e.user_select_none {
        return mk(HitTestKind::UserSelectNone, None);
    }
    None
}

/// Hit-test the document at a screen point.
pub fn hit_test_document(doc: &Document, viewport: &Viewport, screen_point: Point) -> HitTestResult {
    let doc_point = viewport.screen_to_doc(screen_point);
    let chain = frame_chain(doc, doc_point);
    let nodes = doc.nodes();
    for frame_id in chain {
        let frame = doc.frame(frame_id);
        let local = frame.to_top_inv.apply(doc_point);
        for (idx, n) in nodes.iter().enumerate().rev() {
            if n.frame != frame_id || n.hidden {
                continue;
            }
            let node_id = idx as NodeId;
            match &n.kind {
                NodeKind::Text(t) => {
                    if let Some(pos) = t.position_at(node_id, local) {
                        return hit_text_in_frame(
                            doc, viewport, frame_id, local, doc_point, screen_point, node_id, t,
                            pos,
                        );
                    }
                }
                NodeKind::Element(e) => {
                    if let Some(res) =
                        hit_element(doc, frame_id, local, doc_point, screen_point, node_id, e)
                    {
                        return res;
                    }
                }
            }
        }
    }
    HitTestResult::none(screen_point, doc_point)
}
