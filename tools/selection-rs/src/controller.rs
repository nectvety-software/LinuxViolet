//! High-level controller wiring gestures, document selection, the overlay
//! and the clipboard together. The browser UI (or benchmark harness) owns
//! one `SelectionController` per web view and forwards touch events, ticks
//! and toolbar taps to it.

use crate::clipboard::{
    ClipboardError, ClipboardProvider, ClipboardService, PasteOutcome,
};
use crate::dom::{Document, TextRange};
use crate::gesture::{ContextMenu, GestureConfig, GestureOutput, GestureRecognizer, TouchInput};
use crate::geom::{Point, Rect};
use crate::hittest::hit_test_document;
use crate::overlay::{build_overlay, toolbar_action_at, OverlayParams, SelectionOverlay};
use crate::selection::DocumentSelectionState;
use crate::toolbar::{ToolbarAction, ToolbarSpec};
use crate::viewport::Viewport;

/// Toolbar stays hidden this long after the last scroll movement.
pub const SCROLL_IDLE_MS: u64 = 180;

/// What a toolbar button tap did.
#[derive(Clone, Debug, PartialEq)]
pub enum ToolbarOutcome {
    Copied(Option<String>),
    Cut(Option<String>),
    Pasted(Option<PasteOutcome>),
    SelectedAll(bool),
}

pub struct SelectionController {
    pub sel: DocumentSelectionState,
    pub gesture: GestureRecognizer,
    /// Active link/image context menu (long-press on link or image).
    pub context: Option<ContextMenu>,
    pub params: OverlayParams,
    last_tick_ms: u64,
    last_touch_screen: Option<Point>,
    last_scroll_ms: Option<u64>,
}

impl Default for SelectionController {
    fn default() -> Self {
        Self::new()
    }
}

impl SelectionController {
    pub fn new() -> Self {
        SelectionController {
            sel: DocumentSelectionState::new(),
            gesture: GestureRecognizer::new(),
            context: None,
            params: OverlayParams::default(),
            last_tick_ms: 0,
            last_touch_screen: None,
            last_scroll_ms: None,
        }
    }

    pub fn with_config(cfg: GestureConfig, params: OverlayParams) -> Self {
        let mut c = Self::new();
        c.gesture = GestureRecognizer::with_config(cfg, params.handle);
        c.params = params;
        c
    }

    fn note_outputs(&mut self, out: Vec<GestureOutput>) -> Vec<GestureOutput> {
        for o in &out {
            match o {
                GestureOutput::ContextMenuRequested { menu, .. } => {
                    self.context = Some(menu.clone());
                    self.sel.clear();
                }
                GestureOutput::LongPressCancelled => {
                    self.context = None;
                }
                _ => {}
            }
        }
        out
    }

    fn apply_scroll_delta(&mut self, viewport: &mut Viewport, d: Point, now_ms: u64) {
        if d.x == 0.0 && d.y == 0.0 {
            return;
        }
        viewport.scroll.x = (viewport.scroll.x + d.x).max(0.0);
        viewport.scroll.y = (viewport.scroll.y + d.y).max(0.0);
        self.last_scroll_ms = Some(now_ms);
    }

    /// Notify the controller that the page scrolled by `(dx, dy)` CSS px
    /// (finger scroll, fling or scrollbar). Hides the toolbar until scrolling
    /// stops.
    pub fn on_scroll(&mut self, viewport: &mut Viewport, dx: f32, dy: f32, now_ms: u64) {
        viewport.scroll.x = (viewport.scroll.x + dx).max(0.0);
        viewport.scroll.y = (viewport.scroll.y + dy).max(0.0);
        self.last_scroll_ms = Some(now_ms);
        self.sel.stop_auto_scroll();
    }

    /// Forward one touch event. Returns recognizer outputs (tap, context
    /// menu, selection changes, haptic).
    pub fn on_touch(
        &mut self,
        doc: &Document,
        viewport: &mut Viewport,
        input: TouchInput,
    ) -> Vec<GestureOutput> {
        if input.phase == crate::gesture::TouchPhase::Down {
            self.context = None;
            self.last_tick_ms = input.time_ms;
        }
        let mut out = self.gesture.on_touch(doc, viewport, &mut self.sel, input);
        self.last_touch_screen = Some(input.screen);

        // Edge auto-scroll while dragging a handle or extending a word.
        if self.gesture.is_dragging() && self.sel.dragging_active {
            let dt = input.time_ms.saturating_sub(self.last_tick_ms) as f32 / 1000.0;
            self.last_tick_ms = input.time_ms;
            if input.phase == crate::gesture::TouchPhase::Move && dt > 0.0 {
                let delta = self.sel.auto_scroll_delta(viewport, input.screen, dt);
                if delta.x != 0.0 || delta.y != 0.0 {
                    self.apply_scroll_delta(viewport, delta, input.time_ms);
                    if self.gesture.is_dragging_handle() {
                        if self.sel.drag_handle_to(doc, viewport, input.screen) {
                            out.push(GestureOutput::SelectionChanged { toolbar_visible: false });
                        }
                    } else if let Some(pos) = hit_test_document(doc, viewport, input.screen).position()
                    {
                        if self.sel.extend_to(doc, pos) {
                            out.push(GestureOutput::SelectionChanged { toolbar_visible: false });
                        }
                    }
                }
            }
        }
        if !self.gesture.is_dragging() {
            self.sel.stop_auto_scroll();
        }
        self.note_outputs(out)
    }

    /// Drive timers (long-press deadline, auto-scroll during drag). Call
    /// often (e.g. every frame or at least every 16–50 ms while touching).
    pub fn on_tick(
        &mut self,
        doc: &Document,
        viewport: &mut Viewport,
        now_ms: u64,
    ) -> Vec<GestureOutput> {
        let mut out = self.gesture.on_tick(doc, viewport, &mut self.sel, now_ms);
        if self.gesture.is_dragging() && self.sel.dragging_active {
            let dt = now_ms.saturating_sub(self.last_tick_ms) as f32 / 1000.0;
            self.last_tick_ms = now_ms;
            if dt > 0.0 {
                let ptr = self.last_touch_screen.unwrap_or_else(|| viewport.content.center());
                let delta = self.sel.auto_scroll_delta(viewport, ptr, dt);
                if delta.x != 0.0 || delta.y != 0.0 {
                    self.apply_scroll_delta(viewport, delta, now_ms);
                    let mut changed = false;
                    if self.gesture.is_dragging_handle() {
                        changed = self.sel.drag_handle_to(doc, viewport, ptr);
                    } else if let Some(pos) = hit_test_document(doc, viewport, ptr).position() {
                        changed = self.sel.extend_to(doc, pos);
                    }
                    if changed {
                        out.push(GestureOutput::SelectionChanged { toolbar_visible: false });
                    }
                }
            }
        } else {
            self.sel.stop_auto_scroll();
        }
        self.note_outputs(out)
    }

    /// Dismiss the active context menu without choosing an option.
    pub fn dismiss_context(&mut self) {
        self.context = None;
    }

    /// Clear selection and context menu.
    pub fn dismiss(&mut self) {
        self.context = None;
        self.sel.clear();
        self.gesture.reset();
        self.last_scroll_ms = None;
    }

    /// Choose "Chọn văn bản" in a link context menu: select the word under
    /// the original long-press. Returns the selected range.
    pub fn select_text_from_context(&mut self, doc: &Document) -> Option<TextRange> {
        let menu = self.context.take()?;
        self.gesture.select_text_from_context(doc, &mut self.sel, &menu)
    }

    /// Select all: inside the focused editable host when the caret is in one,
    /// otherwise the whole document.
    pub fn select_all(&mut self, doc: &Document) -> Option<TextRange> {
        if let Some(c) = self.sel.caret() {
            if let Some((host, _)) = doc.editable_host(c.node) {
                return self.sel.select_all_in_host(doc, host);
            }
        }
        self.sel.select_all(doc)
    }

    /// Toolbar is visible when there is a selection, no finger is down, no
    /// context menu is open and scrolling has been idle for `SCROLL_IDLE_MS`.
    pub fn toolbar_visible(&self, doc: &Document, now_ms: u64) -> bool {
        if self.context.is_some()
            || self.gesture.is_pressing()
            || self.sel.dragging_active
            || self.sel.auto_scroll_velocity != 0.0
        {
            return false;
        }
        if let Some(t) = self.last_scroll_ms {
            if now_ms.saturating_sub(t) < SCROLL_IDLE_MS {
                return false;
            }
        }
        self.sel.has_selection(doc)
    }

    /// Build the compositor overlay for this frame.
    pub fn overlay(
        &self,
        doc: &Document,
        viewport: &Viewport,
        has_clipboard: bool,
        now_ms: u64,
    ) -> SelectionOverlay {
        build_overlay(
            doc,
            &self.sel,
            viewport,
            &self.params,
            self.toolbar_visible(doc, now_ms),
            has_clipboard,
        )
    }

    /// Hit-test the floating toolbar; returns the enabled action at `screen`.
    pub fn hit_toolbar(
        &self,
        doc: &Document,
        viewport: &Viewport,
        has_clipboard: bool,
        now_ms: u64,
        screen: Point,
    ) -> Option<ToolbarAction> {
        let overlay = self.overlay(doc, viewport, has_clipboard, now_ms);
        toolbar_action_at(&overlay, &self.params.toolbar, screen)
    }

    /// Handle a tap on the toolbar. Returns `None` when the tap missed the
    /// toolbar/available actions.
    pub fn on_toolbar_tap<P: ClipboardProvider>(
        &mut self,
        doc: &mut Document,
        viewport: &Viewport,
        clip: &mut ClipboardService<P>,
        now_ms: u64,
        screen: Point,
    ) -> Option<Result<ToolbarOutcome, ClipboardError>> {
        let has_clip = clip.has_text();
        let action = self.hit_toolbar(doc, viewport, has_clip, now_ms, screen)?;
        Some(self.run_action(action, doc, clip, now_ms))
    }

    /// Execute a toolbar action (or a keyboard shortcut mapped to one).
    pub fn run_action<P: ClipboardProvider>(
        &mut self,
        action: ToolbarAction,
        doc: &mut Document,
        clip: &mut ClipboardService<P>,
        now_ms: u64,
    ) -> Result<ToolbarOutcome, ClipboardError> {
        match action {
            ToolbarAction::Copy => {
                let copied = clip.user_copy_selection(doc, &self.sel)?;
                Ok(ToolbarOutcome::Copied(copied))
            }
            ToolbarAction::Cut => {
                let cut = clip.user_cut_selection(doc, &mut self.sel)?;
                Ok(ToolbarOutcome::Cut(cut))
            }
            ToolbarAction::Paste => {
                let out = clip.user_paste_into(doc, &mut self.sel, now_ms)?;
                Ok(ToolbarOutcome::Pasted(Some(out)))
            }
            ToolbarAction::SelectAll => {
                let r = self.select_all(doc);
                Ok(ToolbarOutcome::SelectedAll(r.is_some()))
            }
        }
    }

    /// Selection bounding box in screen pixels (for anchors/debug).
    pub fn selection_bbox(&self, doc: &Document, viewport: &Viewport) -> Option<Rect> {
        crate::overlay::selection_bbox(&self.sel.highlight_rects(doc, viewport))
    }

    /// Spec-defined toolbar metrics (available for the renderer).
    pub fn toolbar_spec(&self) -> &ToolbarSpec {
        &self.params.toolbar
    }
}
