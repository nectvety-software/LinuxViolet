//! Touch gesture recognizer for text selection: long-press detection with a
//! 350–500 ms timer cancelled by touch slop, target resolution (text,
//! editable, link, image, `user-select: none`), context menu decisions and
//! handle dragging.

use crate::dom::{Document, ImageRef, TextPosition, TextRange};
use crate::geom::Point;
use crate::hittest::{hit_test_document, HitTestKind};
use crate::selection::{DocumentSelectionState, HandleSpec};
use crate::viewport::Viewport;

/// Long-press timer range required by the specification.
pub const LONG_PRESS_MIN_MS: u64 = 350;
pub const LONG_PRESS_MAX_MS: u64 = 500;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct GestureConfig {
    /// Long-press delay in milliseconds (clamped to 350..=500 when used).
    pub long_press_ms: u64,
    /// Movement in screen pixels that cancels the long-press timer.
    pub slop: f32,
}

impl Default for GestureConfig {
    fn default() -> Self {
        GestureConfig { long_press_ms: 420, slop: 12.0 }
    }
}

impl GestureConfig {
    pub fn normalized(mut self) -> Self {
        self.long_press_ms = self.long_press_ms.clamp(LONG_PRESS_MIN_MS, LONG_PRESS_MAX_MS);
        if self.slop <= 0.0 {
            self.slop = 12.0;
        }
        self
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HapticKind {
    /// Light tick when a word gets selected.
    Light,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TouchPhase {
    Down,
    Move,
    Up,
    Cancel,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct TouchInput {
    pub phase: TouchPhase,
    pub screen: Point,
    pub time_ms: u64,
}

impl TouchInput {
    pub fn down(screen: Point, time_ms: u64) -> Self {
        TouchInput { phase: TouchPhase::Down, screen, time_ms }
    }
    pub fn mv(screen: Point, time_ms: u64) -> Self {
        TouchInput { phase: TouchPhase::Move, screen, time_ms }
    }
    pub fn up(screen: Point, time_ms: u64) -> Self {
        TouchInput { phase: TouchPhase::Up, screen, time_ms }
    }
    pub fn cancel(screen: Point, time_ms: u64) -> Self {
        TouchInput { phase: TouchPhase::Cancel, screen, time_ms }
    }
}

/// Context menu for a long-press on a link or image. `can_select_text`
/// advertises the "Chọn văn bản" option when the press also landed on text.
#[derive(Clone, Debug, PartialEq)]
pub enum ContextMenu {
    Link {
        href: String,
        text: Option<TextPosition>,
        image: Option<ImageRef>,
        can_select_text: bool,
    },
    Image {
        image: ImageRef,
        can_select_text: bool,
    },
}

impl ContextMenu {
    pub fn link(href: String, text: Option<TextPosition>, image: Option<ImageRef>) -> Self {
        let can_select_text = text.is_some();
        ContextMenu::Link { href, text, image, can_select_text }
    }

    pub fn image(image: ImageRef) -> Self {
        ContextMenu::Image { image, can_select_text: false }
    }

    pub fn can_select_text(&self) -> bool {
        match self {
            ContextMenu::Link { can_select_text, .. } => *can_select_text,
            ContextMenu::Image { can_select_text, .. } => *can_select_text,
        }
    }

    pub fn text_position(&self) -> Option<TextPosition> {
        match self {
            ContextMenu::Link { text, .. } => *text,
            ContextMenu::Image { .. } => None,
        }
    }

    pub fn href(&self) -> Option<&str> {
        match self {
            ContextMenu::Link { href, .. } => Some(href.as_str()),
            ContextMenu::Image { .. } => None,
        }
    }

    pub fn image_ref(&self) -> Option<&ImageRef> {
        match self {
            ContextMenu::Link { image, .. } => image.as_ref(),
            ContextMenu::Image { image, .. } => Some(image),
        }
    }
}

/// Outputs emitted by the recognizer for one input/tick.
#[derive(Clone, Debug, PartialEq)]
pub enum GestureOutput {
    /// Finger is down; long-press timer armed until `deadline_ms`.
    LongPressPending { deadline_ms: u64 },
    /// Long-press on link/image: open the context menu.
    ContextMenuRequested { menu: ContextMenu, screen: Point, doc: Point },
    /// Selection range or handle position changed.
    SelectionChanged { toolbar_visible: bool },
    /// Haptic tick request (light).
    Haptic { kind: HapticKind },
    /// Short press without long-press: caller should perform a normal click.
    Tap { screen: Point, doc: Point },
    /// Finger moved past slop before the timer elapsed: caller may scroll.
    LongPressCancelled,
    /// A handle drag finished.
    DragEnded,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Mode {
    Idle,
    PressPending,
    PressingText,
    HandleDrag,
    Consumed,
    Scroll,
}

/// Gesture state machine. Feed touches with `on_touch`, drive the long-press
/// timer with `on_tick`, and render the results via `SelectionController`.
#[derive(Clone, Debug)]
pub struct GestureRecognizer {
    pub cfg: GestureConfig,
    pub handle_spec: HandleSpec,
    mode: Mode,
    down_screen: Option<Point>,
    down_time: u64,
    deadline: u64,
}

impl Default for GestureRecognizer {
    fn default() -> Self {
        Self::new()
    }
}

impl GestureRecognizer {
    pub fn new() -> Self {
        GestureRecognizer {
            cfg: GestureConfig::default().normalized(),
            handle_spec: HandleSpec::default(),
            mode: Mode::Idle,
            down_screen: None,
            down_time: 0,
            deadline: 0,
        }
    }

    pub fn with_config(cfg: GestureConfig, handle_spec: HandleSpec) -> Self {
        GestureRecognizer {
            cfg: cfg.normalized(),
            handle_spec,
            mode: Mode::Idle,
            down_screen: None,
            down_time: 0,
            deadline: 0,
        }
    }

    /// True while a finger is down for selection purposes (pending timer,
    /// post-long-press text drag or handle drag) — the toolbar stays hidden.
    pub fn is_pressing(&self) -> bool {
        matches!(self.mode, Mode::PressPending | Mode::PressingText | Mode::HandleDrag)
    }

    pub fn is_dragging(&self) -> bool {
        matches!(self.mode, Mode::PressingText | Mode::HandleDrag)
    }

    pub fn is_dragging_handle(&self) -> bool {
        self.mode == Mode::HandleDrag
    }

    pub fn is_idle(&self) -> bool {
        self.mode == Mode::Idle
    }

    /// Deadline of the armed long-press timer while pending.
    pub fn pending_deadline(&self) -> Option<u64> {
        if self.mode == Mode::PressPending {
            Some(self.deadline)
        } else {
            None
        }
    }

    pub fn reset(&mut self) {
        self.mode = Mode::Idle;
        self.down_screen = None;
        self.down_time = 0;
        self.deadline = 0;
    }

    pub fn on_touch(
        &mut self,
        doc: &Document,
        viewport: &Viewport,
        sel: &mut DocumentSelectionState,
        input: TouchInput,
    ) -> Vec<GestureOutput> {
        match input.phase {
            TouchPhase::Down => self.on_down(doc, viewport, sel, input.screen, input.time_ms),
            TouchPhase::Move => self.on_move(doc, viewport, sel, input.screen, input.time_ms),
            TouchPhase::Up => self.on_up(doc, viewport, sel, input.screen, input.time_ms),
            TouchPhase::Cancel => self.on_cancel(doc, sel),
        }
    }

    fn on_down(
        &mut self,
        doc: &Document,
        viewport: &Viewport,
        sel: &mut DocumentSelectionState,
        screen: Point,
        t: u64,
    ) -> Vec<GestureOutput> {
        // A handle under the finger starts dragging immediately.
        if sel
            .begin_handle_drag(doc, viewport, &self.handle_spec, screen)
            .is_some()
        {
            self.mode = Mode::HandleDrag;
            self.down_screen = Some(screen);
            self.down_time = t;
            self.deadline = 0;
            return vec![GestureOutput::SelectionChanged { toolbar_visible: false }];
        }
        self.mode = Mode::PressPending;
        self.down_screen = Some(screen);
        self.down_time = t;
        self.deadline = t + self.cfg.long_press_ms;
        vec![GestureOutput::LongPressPending { deadline_ms: self.deadline }]
    }

    fn on_move(
        &mut self,
        doc: &Document,
        viewport: &Viewport,
        sel: &mut DocumentSelectionState,
        screen: Point,
        _t: u64,
    ) -> Vec<GestureOutput> {
        match self.mode {
            Mode::PressPending => {
                if let Some(ds) = self.down_screen {
                    if screen.distance(ds) > self.cfg.slop {
                        self.mode = Mode::Scroll;
                        return vec![GestureOutput::LongPressCancelled];
                    }
                }
                Vec::new()
            }
            Mode::PressingText => {
                if let Some(pos) = hit_test_document(doc, viewport, screen).position() {
                    if sel.extend_to(doc, pos) {
                        return vec![GestureOutput::SelectionChanged { toolbar_visible: false }];
                    }
                }
                Vec::new()
            }
            Mode::HandleDrag => {
                sel.drag_handle_to(doc, viewport, screen);
                vec![GestureOutput::SelectionChanged { toolbar_visible: false }]
            }
            _ => Vec::new(),
        }
    }

    fn on_up(
        &mut self,
        doc: &Document,
        viewport: &Viewport,
        sel: &mut DocumentSelectionState,
        screen: Point,
        t: u64,
    ) -> Vec<GestureOutput> {
        match self.mode {
            Mode::PressPending => {
                let ds = self.down_screen.unwrap_or(screen);
                let dur = t.saturating_sub(self.down_time);
                let dist = screen.distance(ds);
                if dist > self.cfg.slop {
                    self.reset();
                    return Vec::new();
                }
                if dur >= self.cfg.long_press_ms {
                    // Robustness when ticks were delayed: fire the long press now.
                    let mut out = self.fire_long_press(doc, viewport, sel, screen, t);
                    if self.mode == Mode::PressingText {
                        self.mode = Mode::Idle;
                        self.down_screen = None;
                        sel.dragging_active = false;
                        sel.stop_auto_scroll();
                        out.push(GestureOutput::SelectionChanged {
                            toolbar_visible: sel.has_selection(doc),
                        });
                    } else {
                        self.mode = Mode::Consumed;
                        self.down_screen = None;
                    }
                    return out;
                }
                self.reset();
                let doc_pt = viewport.screen_to_doc(screen);
                vec![GestureOutput::Tap { screen, doc: doc_pt }]
            }
            Mode::PressingText => {
                self.mode = Mode::Idle;
                self.down_screen = None;
                sel.dragging_active = false;
                sel.stop_auto_scroll();
                vec![GestureOutput::SelectionChanged { toolbar_visible: sel.has_selection(doc) }]
            }
            Mode::HandleDrag => {
                self.mode = Mode::Idle;
                self.down_screen = None;
                sel.end_drag();
                vec![
                    GestureOutput::DragEnded,
                    GestureOutput::SelectionChanged { toolbar_visible: sel.has_selection(doc) },
                ]
            }
            _ => {
                self.reset();
                Vec::new()
            }
        }
    }

    fn on_cancel(
        &mut self,
        doc: &Document,
        sel: &mut DocumentSelectionState,
    ) -> Vec<GestureOutput> {
        let was_dragging = self.mode == Mode::HandleDrag || self.mode == Mode::PressingText;
        self.reset();
        if was_dragging {
            sel.end_drag();
            sel.dragging_active = false;
            return vec![GestureOutput::SelectionChanged { toolbar_visible: sel.has_selection(doc) }];
        }
        Vec::new()
    }

    /// Advance the long-press timer. Call periodically while a finger is down.
    pub fn on_tick(
        &mut self,
        doc: &Document,
        viewport: &Viewport,
        sel: &mut DocumentSelectionState,
        now_ms: u64,
    ) -> Vec<GestureOutput> {
        if self.mode == Mode::PressPending && now_ms >= self.deadline {
            let screen = self.down_screen.unwrap_or(Point::ZERO);
            return self.fire_long_press(doc, viewport, sel, screen, now_ms);
        }
        Vec::new()
    }

    fn fire_long_press(
        &mut self,
        doc: &Document,
        viewport: &Viewport,
        sel: &mut DocumentSelectionState,
        screen: Point,
        _t: u64,
    ) -> Vec<GestureOutput> {
        let doc_pt = viewport.screen_to_doc(screen);
        let hit = hit_test_document(doc, viewport, screen);
        match hit.kind {
            HitTestKind::Link { href, text, image } => {
                self.mode = Mode::Consumed;
                let menu = ContextMenu::link(href, text, image);
                vec![GestureOutput::ContextMenuRequested { menu, screen, doc: doc_pt }]
            }
            HitTestKind::Image(image) => {
                self.mode = Mode::Consumed;
                let menu = ContextMenu::image(image);
                vec![GestureOutput::ContextMenuRequested { menu, screen, doc: doc_pt }]
            }
            HitTestKind::Text { position } | HitTestKind::Editable { position, .. } => {
                self.start_word_selection(doc, sel, position)
            }
            HitTestKind::UserSelectNone | HitTestKind::None => {
                self.mode = Mode::Consumed;
                Vec::new()
            }
        }
    }

    fn start_word_selection(
        &mut self,
        doc: &Document,
        sel: &mut DocumentSelectionState,
        position: TextPosition,
    ) -> Vec<GestureOutput> {
        if sel.select_word_at(doc, position).is_some() {
            sel.dragging_active = true;
            self.mode = Mode::PressingText;
            vec![
                GestureOutput::Haptic { kind: HapticKind::Light },
                GestureOutput::SelectionChanged { toolbar_visible: false },
            ]
        } else {
            // Long-press on whitespace/punctuation: no selection, swallow click.
            sel.clear();
            self.mode = Mode::Consumed;
            vec![GestureOutput::SelectionChanged { toolbar_visible: false }]
        }
    }

    /// "Chọn văn bản" option in a link context menu: switch to selecting the
    /// word under the original long-press.
    pub fn select_text_from_context(
        &mut self,
        doc: &Document,
        sel: &mut DocumentSelectionState,
        menu: &ContextMenu,
    ) -> Option<TextRange> {
        let pos = menu.text_position()?;
        let range = sel.select_word_at(doc, pos)?;
        self.mode = Mode::Idle;
        Some(range)
    }
}
