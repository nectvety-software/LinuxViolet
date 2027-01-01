//! Floating selection toolbar: available actions and screen-space anchoring
//! that avoids screen edges and the soft-keyboard inset.

use crate::geom::{Point, Rect};
use crate::viewport::Viewport;

/// Actions offered by the floating toolbar.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ToolbarAction {
    Copy,
    Cut,
    Paste,
    SelectAll,
}

impl ToolbarAction {
    pub const ALL: [ToolbarAction; 4] = [
        ToolbarAction::Copy,
        ToolbarAction::Cut,
        ToolbarAction::Paste,
        ToolbarAction::SelectAll,
    ];

    pub fn label(self) -> &'static str {
        match self {
            ToolbarAction::Copy => "Sao chép",
            ToolbarAction::Cut => "Cắt",
            ToolbarAction::Paste => "Dán",
            ToolbarAction::SelectAll => "Chọn tất cả",
        }
    }
}

/// Which actions are enabled for the current selection/editing context.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct ToolbarActions {
    pub copy: bool,
    pub cut: bool,
    pub paste: bool,
    pub select_all: bool,
}

impl ToolbarActions {
    /// Copy needs a selection; Cut needs an editable selection; Paste needs
    /// an editable caret/selection plus text on the clipboard; Select All is
    /// always available.
    pub fn for_state(has_selection: bool, editable: bool, has_clipboard: bool) -> Self {
        ToolbarActions {
            copy: has_selection,
            cut: has_selection && editable,
            paste: editable && has_clipboard,
            select_all: true,
        }
    }

    pub fn list(&self) -> Vec<ToolbarAction> {
        let mut v = Vec::new();
        for a in ToolbarAction::ALL {
            let on = match a {
                ToolbarAction::Copy => self.copy,
                ToolbarAction::Cut => self.cut,
                ToolbarAction::Paste => self.paste,
                ToolbarAction::SelectAll => self.select_all,
            };
            if on {
                v.push(a);
            }
        }
        v
    }

    pub fn count(&self) -> usize {
        self.list().len()
    }

    pub fn allows(&self, action: ToolbarAction) -> bool {
        match action {
            ToolbarAction::Copy => self.copy,
            ToolbarAction::Cut => self.cut,
            ToolbarAction::Paste => self.paste,
            ToolbarAction::SelectAll => self.select_all,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ToolbarPlacement {
    Above,
    Below,
}

/// Where the floating toolbar should be drawn on screen.
#[derive(Clone, Debug, PartialEq)]
pub struct ToolbarAnchor {
    /// Screen-space rect of the toolbar after clamping.
    pub rect: Rect,
    /// Screen x the toolbar arrow points at (selection midpoint, clamped
    /// inside the toolbar).
    pub arrow_x: f32,
    pub placement: ToolbarPlacement,
    /// Screen y of the selection edge the toolbar is anchored to.
    pub anchor_y: f32,
}

impl ToolbarAnchor {
    pub fn arrow_tip(&self) -> Point {
        let y = match self.placement {
            ToolbarPlacement::Above => self.rect.bottom(),
            ToolbarPlacement::Below => self.rect.y,
        };
        Point::new(self.arrow_x, y)
    }
}

/// Metrics of the floating toolbar in screen pixels.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ToolbarSpec {
    pub item_w: f32,
    pub height: f32,
    pub pad_x: f32,
    /// Clearance between the selection and the toolbar (also keeps the
    /// toolbar off the handles).
    pub gap: f32,
    /// Minimum distance from the usable viewport edges.
    pub margin: f32,
    pub min_width: f32,
    /// Horizontal padding kept between the arrow and the toolbar ends.
    pub arrow_pad: f32,
}

impl Default for ToolbarSpec {
    fn default() -> Self {
        ToolbarSpec {
            item_w: 140.0,
            height: 96.0,
            pad_x: 18.0,
            gap: 34.0,
            margin: 12.0,
            min_width: 160.0,
            arrow_pad: 28.0,
        }
    }
}

impl ToolbarSpec {
    pub fn width_for(&self, n_items: usize) -> f32 {
        (n_items as f32 * self.item_w + 2.0 * self.pad_x).max(self.min_width)
    }
}

/// Anchor a floating toolbar near `selection_bbox` (screen coordinates).
/// Prefers above the selection, falls back below, clamps horizontally and
/// vertically inside the usable area (content window minus keyboard inset).
pub fn place_toolbar(
    viewport: &Viewport,
    selection_bbox: Rect,
    n_items: usize,
    spec: &ToolbarSpec,
) -> Option<ToolbarAnchor> {
    if n_items == 0 || spec.height <= 0.0 {
        return None;
    }
    let usable = viewport.usable_rect();
    let w = spec.width_for(n_items);
    let h = spec.height;
    let inner_x = usable.x + spec.margin;
    let inner_y = usable.y + spec.margin;
    let inner_w = usable.w - 2.0 * spec.margin;
    let inner_h = usable.h - 2.0 * spec.margin;
    if inner_w < w || inner_h < h {
        return None;
    }
    let inner_right = inner_x + inner_w;
    let inner_bottom = inner_y + inner_h;

    let above_y = selection_bbox.y - spec.gap - h;
    let below_y = selection_bbox.bottom() + spec.gap;
    let (placement, mut y) = if above_y >= inner_y {
        (ToolbarPlacement::Above, above_y)
    } else if below_y + h <= inner_bottom {
        (ToolbarPlacement::Below, below_y)
    } else {
        let room_above = selection_bbox.y - inner_y;
        let room_below = inner_bottom - selection_bbox.bottom();
        if room_above >= room_below {
            (ToolbarPlacement::Above, above_y)
        } else {
            (ToolbarPlacement::Below, below_y)
        }
    };
    y = y.clamp(inner_y, inner_bottom - h);
    let center_x = selection_bbox.center().x;
    let x = (center_x - w * 0.5).clamp(inner_x, inner_right - w);
    let arrow_x = center_x.clamp(x + spec.arrow_pad, x + w - spec.arrow_pad);
    let anchor_y = match placement {
        ToolbarPlacement::Above => selection_bbox.y,
        ToolbarPlacement::Below => selection_bbox.bottom(),
    };
    Some(ToolbarAnchor { rect: Rect::new(x, y, w, h), arrow_x, placement, anchor_y })
}
