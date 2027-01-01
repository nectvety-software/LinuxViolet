//! Overlay assembly for the compositor: highlight rectangles, handles and
//! the floating toolbar, computed from the document selection state.

use crate::dom::Document;
use crate::geom::{Point, Rect};
use crate::selection::{DocumentSelectionState, HandleGeometry, HandleSpec, HighlightRect};
use crate::toolbar::{place_toolbar, ToolbarAction, ToolbarActions, ToolbarAnchor, ToolbarSpec};
use crate::viewport::Viewport;

/// Geometry parameters for overlays (fixed screen-pixel sizes).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct OverlayParams {
    pub handle: HandleSpec,
    pub toolbar: ToolbarSpec,
}

impl Default for OverlayParams {
    fn default() -> Self {
        OverlayParams { handle: HandleSpec::default(), toolbar: ToolbarSpec::default() }
    }
}

/// Everything the compositor needs to draw the selection layer.
#[derive(Clone, Debug, PartialEq)]
pub struct SelectionOverlay {
    /// Multi-box highlights, one entry per selected line fragment, already
    /// clipped to the content window and frame viewports.
    pub highlights: Vec<HighlightRect>,
    pub handles: Option<(HandleGeometry, HandleGeometry)>,
    pub toolbar: Option<ToolbarAnchor>,
    /// Which toolbar buttons are currently available.
    pub toolbar_actions: ToolbarActions,
    /// Screen bounding box of the highlights (used to anchor the toolbar).
    pub selection_bbox: Option<Rect>,
}

/// Bounding box of a list of highlight rectangles.
pub fn selection_bbox(highlights: &[HighlightRect]) -> Option<Rect> {
    let mut it = highlights.iter();
    let first = it.next()?.rect;
    let mut b = first;
    for h in it {
        b = b.union(h.rect);
    }
    Some(b)
}

/// Build the overlay for drawing. `show_toolbar` is controlled by the
/// controller (hidden while pressing/dragging/auto-scrolling); `has_clipboard`
/// enables the Paste button inside editable hosts.
pub fn build_overlay(
    doc: &Document,
    sel: &DocumentSelectionState,
    viewport: &Viewport,
    params: &OverlayParams,
    show_toolbar: bool,
    has_clipboard: bool,
) -> SelectionOverlay {
    let highlights = sel.highlight_rects(doc, viewport);
    let bbox = selection_bbox(&highlights);
    let has_sel = !highlights.is_empty();
    let editable = sel.is_editable_selection(doc).is_some();
    let actions = ToolbarActions::for_state(has_sel, editable, has_clipboard);
    let handles = if has_sel {
        sel.handles(doc, viewport, &params.handle)
    } else {
        None
    };
    let toolbar = if show_toolbar && has_sel && actions.count() > 0 {
        bbox.and_then(|b| place_toolbar(viewport, b, actions.count(), &params.toolbar))
    } else {
        None
    };
    SelectionOverlay { highlights, handles, toolbar, toolbar_actions: actions, selection_bbox: bbox }
}

/// Hit-test the floating toolbar; returns the action under `screen`.
pub fn toolbar_action_at(
    overlay: &SelectionOverlay,
    spec: &ToolbarSpec,
    screen: Point,
) -> Option<ToolbarAction> {
    let a = overlay.toolbar.as_ref()?;
    if !a.rect.contains(screen) {
        return None;
    }
    let list = overlay.toolbar_actions.list();
    if list.is_empty() {
        return None;
    }
    let rel = screen.x - (a.rect.x + spec.pad_x);
    if rel < 0.0 {
        return None;
    }
    let idx = (rel / spec.item_w).floor() as usize;
    list.get(idx).copied()
}
