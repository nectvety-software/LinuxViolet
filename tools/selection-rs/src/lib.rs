//! # nova-selection — long-press text selection & clipboard bridge
//!
//! Standalone Rust module for the LinuxViolet browser layer. It implements
//! the selection pipeline:
//!
//! ```text
//! TouchEvent ─▶ GestureRecognizer ─▶ hit_test_document ─▶ DocumentSelectionState
//!                                         (DOM / iframe)        │
//!                                                               ├─▶ HighlightRects / Handles
//!                                                               ├─▶ ToolbarAnchor + actions
//!                                                               └─▶ ClipboardService
//!                                                                      (ClipboardProvider)
//! ```
//!
//! * Engine / model side: [`Document`], [`hit_test_document`],
//!   [`DocumentSelectionState`] (`anchor`/`focus`, normalized `start..end`).
//! * Overlay / compositor side: [`build_overlay`], [`SelectionOverlay`],
//!   [`ToolbarAnchor`], [`place_toolbar`].
//! * Input: [`GestureRecognizer`] (350–500 ms long-press timer cancelled by
//!   touch slop, target resolution, context menus, handle drags).
//! * Clipboard: [`ClipboardProvider`] trait, [`MemoryClipboard`],
//!   [`OsClipboard`] (compatible with `nova-clipboard.c`), [`ClipboardService`]
//!   with single-use user-gesture grants for page scripts.
//! * Facade: [`SelectionController`] wires everything together; see
//!   `docs/BROWSER_SELECTION.md` for the architecture and the L1/L2 adapter.

pub mod clipboard;
pub mod controller;
pub mod dom;
pub mod gesture;
pub mod ffi;
pub mod gecko;
pub mod geom;
pub mod hittest;
pub mod overlay;
pub mod selection;
pub mod toolbar;
pub mod viewport;

pub use clipboard::{
    copy_selection_text, cut_selection, os_clipboard_service, paste_text_into, sanitize_paste,
    truncate_utf8, ClipboardError, ClipboardProvider, ClipboardService, MemoryClipboard,
    OsClipboard, PasteError, PasteGrant, PasteOutcome, CLIPBOARD_HISTORY_MAX, CLIPBOARD_TEXT_MAX,
    PASTE_GRANT_TTL_MS,
};
pub use controller::{SelectionController, ToolbarOutcome, SCROLL_IDLE_MS};
pub use dom::{
    Document, EditKind, ElementData, Frame, FrameId, ImageRef, LineBox, Node, NodeId, NodeKind,
    TextData, TextPosition, TextRange, NO_NODE,
};
pub use gesture::{
    ContextMenu, GestureConfig, GestureOutput, GestureRecognizer, HapticKind, TouchInput,
    TouchPhase, LONG_PRESS_MAX_MS, LONG_PRESS_MIN_MS,
};
pub use gecko::{
    js_delete_selection, js_hit_test, js_replace_selection, js_select_all, js_select_extend,
    js_select_word, js_selection_info, page_css_point_to_doc, page_css_rect_to_screen,
    parse_hit, parse_replace_result, parse_selection_info, screen_to_page_css, GeckoEditable,
    GeckoHit, GeckoRect, GeckoSelectionInfo, GeckoTarget,
};
pub use geom::{Affine, Point, Rect, Size};
pub use hittest::{hit_test_document, HitTestKind, HitTestResult};
pub use overlay::{
    build_overlay, selection_bbox, toolbar_action_at, OverlayParams, SelectionOverlay,
};
pub use selection::{
    is_word_char, word_bounds, word_range_at, DocumentSelectionState, HandleGeometry, HandleKind,
    HandleSpec, HighlightRect, SelectionRange, AUTO_SCROLL_EDGE, AUTO_SCROLL_MAX,
    AUTO_SCROLL_MIN,
};
pub use toolbar::{
    place_toolbar, ToolbarAction, ToolbarActions, ToolbarAnchor, ToolbarPlacement, ToolbarSpec,
};
pub use viewport::{Rotation, Viewport};
