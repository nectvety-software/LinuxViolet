//! Integration tests for `nova-selection`: long-press selection, target
//! resolution, iframe/zoom/rotation transforms, handle dragging with
//! crossing, auto-scroll, toolbar anchoring and clipboard flows.

use nova_selection::*;

const OFF_Y: f32 = 228.0; // content window top offset (below status + top bars)

fn vp() -> Viewport {
    Viewport::new(Rect::new(0.0, OFF_Y, 1080.0, 1812.0))
}

/// Screen point for a document point in the default viewport (scroll 0, zoom 1).
fn scr(doc_x: f32, doc_y: f32) -> Point {
    Point::new(doc_x, doc_y + OFF_Y)
}

fn approx(a: f32, b: f32) -> bool {
    (a - b).abs() < 0.05
}

fn approx_rect(r: Rect, x: f32, y: f32, w: f32, h: f32) -> bool {
    approx(r.x, x) && approx(r.y, y) && approx(r.w, w) && approx(r.h, h)
}

fn approx_point(p: Point, x: f32, y: f32) -> bool {
    approx(p.x, x) && approx(p.y, y)
}

/// Build the standard page used by the basic selection tests.
/// "Xin chào thế giới Việt Nam" at (40, 300), 30 px/char, 60 px line height.
fn basic_doc() -> (Document, NodeId) {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let text = "Xin chào thế giới Việt Nam";
    let node = doc.add_text(
        Some(body),
        0,
        TextData::wrapped(text, Point::new(40.0, 300.0), 900.0, 60.0, 30.0),
    );
    (doc, node)
}

/// Long-press at `screen` and complete the release at the same point.
fn long_press_and_release(
    ctl: &mut SelectionController,
    doc: &Document,
    vp: &mut Viewport,
    screen: Point,
    t0: u64,
) -> Vec<GestureOutput> {
    let mut out = Vec::new();
    out.extend(ctl.on_touch(doc, vp, TouchInput::down(screen, t0)));
    out.extend(ctl.on_tick(doc, vp, t0 + 420));
    out.extend(ctl.on_touch(doc, vp, TouchInput::up(screen, t0 + 450)));
    out
}

// ---------------------------------------------------------------------------
// 1. Word boundaries and long-press selection on a normal page
// ---------------------------------------------------------------------------

#[test]
fn word_bounds_vietnamese_and_combining_marks() {
    let text = "Xin chào thế giới";
    assert_eq!(word_bounds(text, 5), Some((4, 9)));
    assert_eq!(&text[4..9], "chào");
    assert_eq!(word_bounds(text, 0), Some((0, 3)));
    assert_eq!(word_bounds(text, 3), None); // whitespace selects nothing
    assert_eq!(word_bounds(text, 8), Some((4, 9))); // 'o' of "chào"
    assert_eq!(word_bounds(text, 9), None); // space between "chào" and "thế"
    assert_eq!(word_bounds(text, 10), Some((10, 15))); // "thế" (ế is 3 bytes)
    assert_eq!(&text[10..15], "thế");
    assert_eq!(word_bounds(text, 16), Some((16, 22))); // "giới"
    // Pure whitespace / punctuation selects nothing.
    assert_eq!(word_bounds("a  b", 2), None);
    assert_eq!(word_bounds("   ", 1), None);
    assert_eq!(word_bounds("...", 1), None);
    // Decomposed Vietnamese: combining marks stay inside the word.
    let decomposed = "Tie\u{0302}\u{0301}ng";
    assert_eq!(word_bounds(decomposed, 2), Some((0, decomposed.len())));
    assert_eq!(
        word_bounds("Tiếng Việt", 2),
        Some((0, "Tiếng".len()))
    );
}

#[test]
fn hit_test_plain_text_returns_position_and_word() {
    let (doc, node) = basic_doc();
    let v = vp();
    // char 5 = 'h' of "chào" -> x in [190,220)
    let hit = hit_test_document(&doc, &v, scr(200.0, 330.0));
    assert!(hit.is_text(), "expected text hit, got {:?}", hit.kind);
    assert_eq!(hit.node, node);
    assert_eq!(hit.frame, 0);
    assert!(approx_point(hit.doc_point, 200.0, 330.0));
    assert_eq!(hit.kind, HitTestKind::Text { position: TextPosition::new(node, 5) });
    assert_eq!(
        hit.word,
        Some(TextRange::new(TextPosition::new(node, 4), TextPosition::new(node, 9)))
    );
    // Outside any line box -> None.
    let miss = hit_test_document(&doc, &v, scr(500.0, 900.0));
    assert_eq!(miss.kind, HitTestKind::None);
    assert_eq!(miss.node, NO_NODE);
    assert!(!miss.is_text() && !miss.is_editable() && !miss.is_link());
}

#[test]
fn long_press_selects_word_with_haptic_and_toolbar() {
    let (mut doc, node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let p = scr(200.0, 330.0);

    // Finger down arms the long-press timer (350..=500 ms).
    let out = ctl.on_touch(&doc, &mut v, TouchInput::down(p, 1000));
    assert!(matches!(out[0], GestureOutput::LongPressPending { deadline_ms } if deadline_ms == 1420));
    assert!(!ctl.sel.has_selection(&doc));

    // Before the deadline nothing happens.
    assert!(ctl.on_tick(&doc, &mut v, 1419).is_empty());
    assert!(!ctl.sel.has_selection(&doc));

    // At the deadline: word selected + light haptic, toolbar still hidden.
    let out = ctl.on_tick(&doc, &mut v, 1420);
    assert!(out.contains(&GestureOutput::Haptic { kind: HapticKind::Light }));
    assert!(out.contains(&GestureOutput::SelectionChanged { toolbar_visible: false }));
    assert_eq!(ctl.sel.selected_text(&doc), "chào");
    assert_eq!(
        ctl.sel.normalized(&doc),
        Some((TextPosition::new(node, 4), TextPosition::new(node, 9)))
    );
    assert!(ctl.sel.dragging_active);
    assert!(!ctl.toolbar_visible(&doc, 1420));

    // Release: toolbar becomes visible.
    let out = ctl.on_touch(&doc, &mut v, TouchInput::up(p, 1450));
    assert!(out.contains(&GestureOutput::SelectionChanged { toolbar_visible: true }));
    assert!(!out.iter().any(|o| matches!(o, GestureOutput::Tap { .. })));
    assert!(ctl.toolbar_visible(&doc, 1460));

    let overlay = ctl.overlay(&doc, &v, false, 1460);
    assert_eq!(overlay.highlights.len(), 1);
    let hl = overlay.highlights[0];
    assert_eq!(hl.node, node);
    assert_eq!(hl.line, 0);
    assert!(approx_rect(hl.rect, 160.0, 528.0, 120.0, 60.0), "rect={:?}", hl.rect);
    let (sh, eh) = overlay.handles.expect("handles");
    assert!(approx_point(sh.anchor, 160.0, 588.0));
    assert!(approx_point(eh.anchor, 280.0, 588.0));
    assert!(approx_point(sh.center, 160.0, 588.0 + 22.0 + 18.0));
    assert!(approx_point(eh.center, 280.0, 588.0 + 22.0 + 18.0));

    // Non-editable selection: Copy + Select All (2 buttons), no Cut/Paste.
    assert!(overlay.toolbar_actions.copy);
    assert!(!overlay.toolbar_actions.cut);
    assert!(!overlay.toolbar_actions.paste);
    assert!(overlay.toolbar_actions.select_all);
    let tb = overlay.toolbar.expect("toolbar");
    // Above the selection: y = 528 - 34 - 96 = 398, centered on x=220 -> x=62.
    assert_eq!(tb.placement, ToolbarPlacement::Above);
    assert!(approx_rect(tb.rect, 62.0, 398.0, 316.0, 96.0), "tb={:?}", tb.rect);
    assert!(approx(tb.arrow_x, 220.0));
    assert!(approx(tb.anchor_y, 528.0));

    // Copy through the controller writes the clipboard.
    let mut clip = ClipboardService::new(MemoryClipboard::new());
    let res = ctl.run_action(ToolbarAction::Copy, &mut doc, &mut clip, 1500).unwrap();
    match res {
        ToolbarOutcome::Copied(Some(t)) => assert_eq!(t, "chào"),
        other => panic!("unexpected {:?}", other),
    }
    assert_eq!(clip.provider().peek(), Some("chào"));
}

#[test]
fn long_press_config_clamped_to_spec_range() {
    assert_eq!(GestureConfig { long_press_ms: 100, slop: 10.0 }.normalized().long_press_ms, 350);
    assert_eq!(GestureConfig { long_press_ms: 900, slop: 10.0 }.normalized().long_press_ms, 500);
    assert_eq!(GestureConfig { long_press_ms: 420, slop: 10.0 }.normalized().long_press_ms, 420);
    assert_eq!(LONG_PRESS_MIN_MS, 350);
    assert_eq!(LONG_PRESS_MAX_MS, 500);
}

// ---------------------------------------------------------------------------
// 2. Touch slop, taps, cancellation, long-press without ticks
// ---------------------------------------------------------------------------

#[test]
fn touch_slop_cancels_long_press_timer() {
    let (doc, node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let p = scr(200.0, 330.0);

    ctl.on_touch(&doc, &mut v, TouchInput::down(p, 0));
    // Small jitter inside slop keeps the timer armed.
    let out = ctl.on_touch(&doc, &mut v, TouchInput::mv(Point::new(p.x + 4.0, p.y + 3.0), 100));
    assert!(out.is_empty());
    assert_eq!(ctl.gesture.pending_deadline(), Some(420));

    // Moving past slop cancels the timer.
    let out = ctl.on_touch(&doc, &mut v, TouchInput::mv(Point::new(p.x + 30.0, p.y), 120));
    assert!(out.contains(&GestureOutput::LongPressCancelled));
    assert!(ctl.gesture.pending_deadline().is_none());
    assert!(!ctl.sel.has_selection(&doc));

    // Ticks after cancellation do nothing; release is not a tap.
    assert!(ctl.on_tick(&doc, &mut v, 600).is_empty());
    let out = ctl.on_touch(&doc, &mut v, TouchInput::up(Point::new(p.x + 30.0, p.y), 650));
    assert!(!out.iter().any(|o| matches!(o, GestureOutput::Tap { .. })));
    assert!(!ctl.sel.has_selection(&doc));

    // Fresh gesture: a plain tap emits Tap and never a selection.
    let out = ctl.on_touch(&doc, &mut v, TouchInput::down(scr(400.0, 330.0), 1000));
    assert!(matches!(out[0], GestureOutput::LongPressPending { .. }));
    let out = ctl.on_touch(&doc, &mut v, TouchInput::up(scr(400.0, 330.0), 1090));
    assert!(matches!(out.as_slice(), [GestureOutput::Tap { .. }]));
    assert!(!ctl.sel.has_selection(&doc));
    let _ = node;
}

#[test]
fn long_press_without_tick_fires_on_release_and_swallows_click() {
    let (doc, _node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let p = scr(200.0, 330.0);
    ctl.on_touch(&doc, &mut v, TouchInput::down(p, 0));
    let out = ctl.on_touch(&doc, &mut v, TouchInput::up(p, 430));
    assert!(!out.iter().any(|o| matches!(o, GestureOutput::Tap { .. })));
    assert!(out.iter().any(|o| matches!(o, GestureOutput::SelectionChanged { .. })));
    assert_eq!(ctl.sel.selected_text(&doc), "chào");
    assert!(ctl.toolbar_visible(&doc, 430));
}

#[test]
fn long_press_on_whitespace_selects_nothing_and_swallows_click() {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let text = "a  b";
    let node = doc.add_text(
        Some(body),
        0,
        TextData::single_line(text, Rect::new(40.0, 300.0, 120.0, 60.0), 30.0),
    );
    let mut v = vp();
    let mut ctl = SelectionController::new();
    // char 2 is the second space -> no word
    let p = scr(40.0 + 2.0 * 30.0 + 15.0, 330.0);
    let out = long_press_and_release(&mut ctl, &doc, &mut v, p, 0);
    assert!(!out.iter().any(|o| matches!(o, GestureOutput::Tap { .. })));
    assert!(!out.iter().any(|o| matches!(o, GestureOutput::Haptic { .. })));
    assert!(!ctl.sel.has_selection(&doc));
    assert!(ctl.overlay(&doc, &v, false, 500).highlights.is_empty());
    let _ = node;
}

// ---------------------------------------------------------------------------
// 3. Editable targets (input / textarea / contenteditable)
// ---------------------------------------------------------------------------

fn textarea_doc() -> (Document, NodeId, NodeId) {
    let mut doc = Document::new();
    let host = doc.add_element(None, 0, ElementData::textarea(Rect::new(40.0, 400.0, 900.0, 400.0)));
    let child = doc.add_text(
        Some(host),
        0,
        TextData::single_line("Xin chào thế giới", Rect::new(60.0, 420.0, 510.0, 60.0), 30.0),
    );
    (doc, host, child)
}

#[test]
fn hit_test_distinguishes_editable_targets() {
    let (doc, host, child) = textarea_doc();
    let v = vp();
    let hit = hit_test_document(&doc, &v, scr(220.0, 450.0));
    assert_eq!(
        hit.kind,
        HitTestKind::Editable { position: TextPosition::new(child, 5), kind: EditKind::Textarea }
    );
    assert!(hit.is_editable());
    assert_eq!(hit.node, child);
    assert_eq!(
        hit.word,
        Some(TextRange::new(TextPosition::new(child, 4), TextPosition::new(child, 9)))
    );

    // Empty area of the textarea below its text: still editable, caret at end
    // (byte length of "Xin chào thế giới" is 22, ế/ớ are 3 bytes each).
    let hit2 = hit_test_document(&doc, &v, scr(500.0, 700.0));
    assert_eq!(
        hit2.kind,
        HitTestKind::Editable { position: TextPosition::new(child, 22), kind: EditKind::Textarea }
    );
    assert_eq!(hit2.node, host);

    // Input and contenteditable kinds.
    let mut d2 = Document::new();
    let inp = d2.add_element(None, 0, ElementData::input(Rect::new(40.0, 400.0, 800.0, 80.0)));
    let inp_t = d2.add_text(
        Some(inp),
        0,
        TextData::single_line("abc", Rect::new(50.0, 410.0, 90.0, 50.0), 30.0),
    );
    let h = hit_test_document(&d2, &v, scr(65.0, 430.0));
    assert_eq!(
        h.kind,
        HitTestKind::Editable { position: TextPosition::new(inp_t, 0), kind: EditKind::Input }
    );

    let mut d3 = Document::new();
    let ce = d3.add_element(
        None,
        0,
        ElementData::contenteditable(Rect::new(40.0, 400.0, 800.0, 300.0)),
    );
    let ce_t = d3.add_text(
        Some(ce),
        0,
        TextData::single_line("soạn thảo", Rect::new(50.0, 410.0, 180.0, 50.0), 20.0),
    );
    let h3 = hit_test_document(&d3, &v, scr(55.0, 430.0));
    assert_eq!(
        h3.kind,
        HitTestKind::Editable {
            position: TextPosition::new(ce_t, 0),
            kind: EditKind::ContentEditable
        }
    );
}

// ---------------------------------------------------------------------------
// 4. Link / image / user-select:none targets and context menus
// ---------------------------------------------------------------------------

fn link_doc() -> (Document, NodeId, NodeId, NodeId, NodeId) {
    let mut doc = Document::new();
    let link = doc.add_element(
        None,
        0,
        ElementData::link("a", "https://example.com/bai-viet").with_box(Rect::new(40.0, 500.0, 400.0, 60.0)),
    );
    let text = doc.add_text(
        Some(link),
        0,
        TextData::single_line("Liên kết mẫu", Rect::new(50.0, 505.0, 240.0, 45.0), 20.0),
    );
    let img = doc.add_element(
        None,
        0,
        ElementData::image("https://example.com/anh.png", "Ảnh mẫu", Rect::new(40.0, 700.0, 200.0, 120.0)),
    );
    let link_img = doc.add_element(
        None,
        0,
        ElementData::link("a", "https://example.com/xem-anh").with_box(Rect::new(40.0, 900.0, 220.0, 130.0)),
    );
    let img2 = doc.add_element(
        Some(link_img),
        0,
        ElementData::image("https://example.com/anh2.png", "Ảnh trong liên kết", Rect::new(40.0, 900.0, 220.0, 130.0)),
    );
    (doc, link, text, img, img2)
}

#[test]
fn hit_test_link_image_and_link_wrapping_image() {
    let (doc, link, text, img, img2) = link_doc();
    let v = vp();

    // Text inside the link: Link with text position + word.
    let h = hit_test_document(&doc, &v, scr(80.0, 520.0));
    match &h.kind {
        HitTestKind::Link { href, text: Some(pos), image } => {
            assert_eq!(href, "https://example.com/bai-viet");
            assert_eq!(*pos, TextPosition::new(text, 1));
            assert!(image.is_none());
        }
        other => panic!("expected link text hit, got {:?}", other),
    }
    assert!(h.is_link());
    assert_eq!(h.node, text);
    assert_eq!(
        h.word,
        Some(TextRange::new(TextPosition::new(text, 0), TextPosition::new(text, 5)))
    );

    // Link padding area (box hit, no text line): Link with text: None.
    let h = hit_test_document(&doc, &v, scr(430.0, 530.0));
    assert_eq!(
        h.kind,
        HitTestKind::Link { href: "https://example.com/bai-viet".into(), text: None, image: None }
    );
    assert_eq!(h.node, link);

    // Standalone image.
    let h = hit_test_document(&doc, &v, scr(100.0, 760.0));
    assert_eq!(
        h.kind,
        HitTestKind::Image(ImageRef {
            node: img,
            src: "https://example.com/anh.png".into(),
            alt: "Ảnh mẫu".into()
        })
    );
    assert!(h.is_image());
    assert_eq!(h.node, img);

    // Image inside a link: Link with image info, no text.
    let h = hit_test_document(&doc, &v, scr(100.0, 950.0));
    match &h.kind {
        HitTestKind::Link { href, text: None, image: Some(im) } => {
            assert_eq!(href, "https://example.com/xem-anh");
            assert_eq!(im.node, img2);
            assert_eq!(im.src, "https://example.com/anh2.png");
            assert_eq!(im.alt, "Ảnh trong liên kết");
        }
        other => panic!("expected link+image, got {:?}", other),
    }
}

#[test]
fn long_press_link_opens_context_menu_and_can_switch_to_text_selection() {
    let (doc, _link, text, _img, _img2) = link_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let p = scr(80.0, 520.0);

    let out = ctl.on_touch(&doc, &mut v, TouchInput::down(p, 0));
    assert!(matches!(out[0], GestureOutput::LongPressPending { .. }));
    let out = ctl.on_tick(&doc, &mut v, 420);
    assert_eq!(out.len(), 1);
    match &out[0] {
        GestureOutput::ContextMenuRequested { menu, screen, .. } => {
            assert!(approx_point(*screen, 80.0, 748.0));
            assert_eq!(menu.href(), Some("https://example.com/bai-viet"));
            assert!(menu.can_select_text());
            assert_eq!(menu.text_position(), Some(TextPosition::new(text, 1)));
            assert!(menu.image_ref().is_none());
        }
        other => panic!("expected context menu, got {:?}", other),
    }
    assert!(ctl.context.is_some());
    assert!(!ctl.sel.has_selection(&doc));
    // Releasing the finger over the link must not navigate (no Tap).
    let out = ctl.on_touch(&doc, &mut v, TouchInput::up(p, 500));
    assert!(out.is_empty());
    // Toolbar must stay hidden while the context menu is open.
    assert!(!ctl.toolbar_visible(&doc, 500));

    // Choose "Chọn văn bản": selects the word under the original press.
    let range = ctl.select_text_from_context(&doc).expect("word range");
    assert_eq!(range.start, TextPosition::new(text, 0));
    assert_eq!(range.end, TextPosition::new(text, 5));
    assert_eq!(ctl.sel.selected_text(&doc), "Liên");
    assert!(ctl.context.is_none());
    assert!(ctl.toolbar_visible(&doc, 520));

    // Dismiss then long-press on link padding: no text to select.
    let p2 = scr(430.0, 530.0);
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, p2, 1000);
    assert!(ctl.context.as_ref().map(|m| !m.can_select_text()).unwrap_or(false));
    assert!(ctl.select_text_from_context(&doc).is_none());
    assert!(ctl.context.is_none());
}

#[test]
fn long_press_image_and_link_image_context_menus() {
    let (doc, _link, _text, img, img2) = link_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();

    // Standalone image.
    let p = scr(100.0, 760.0);
    let out = ctl.on_touch(&doc, &mut v, TouchInput::down(p, 0));
    assert!(matches!(out[0], GestureOutput::LongPressPending { .. }));
    let out = ctl.on_tick(&doc, &mut v, 420);
    match &out[0] {
        GestureOutput::ContextMenuRequested { menu, .. } => {
            assert_eq!(menu.href(), None);
            assert!(!menu.can_select_text());
            let im = menu.image_ref().expect("image ref");
            assert_eq!(im.node, img);
            assert_eq!(im.src, "https://example.com/anh.png");
            assert_eq!(im.alt, "Ảnh mẫu");
        }
        other => panic!("expected image menu, got {:?}", other),
    }
    assert!(ctl.sel.selected_text(&doc).is_empty());
    ctl.dismiss_context();

    // Image inside link -> link menu with image payload.
    let p = scr(100.0, 950.0);
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, p, 1000);
    let menu = ctl.context.clone().expect("menu");
    assert_eq!(menu.href(), Some("https://example.com/xem-anh"));
    let im = menu.image_ref().expect("image");
    assert_eq!(im.node, img2);
    assert!(!menu.can_select_text());
}

#[test]
fn user_select_none_is_distinguished_and_not_selectable() {
    let mut doc = Document::new();
    let host = doc.add_element(
        None,
        0,
        ElementData::new("div")
            .with_box(Rect::new(40.0, 1100.0, 400.0, 80.0))
            .non_selectable(),
    );
    let text = "Không chọn được";
    doc.add_text(
        Some(host),
        0,
        TextData::single_line(text, Rect::new(50.0, 1105.0, 300.0, 40.0), 20.0),
    );
    let v = vp();
    let p = scr(80.0, 1120.0);
    let hit = hit_test_document(&doc, &v, p);
    assert!(hit.is_user_select_none());
    assert_eq!(hit.kind, HitTestKind::UserSelectNone);
    assert!(hit.word.is_none());
    assert!(hit.position().is_none());

    let mut v2 = v;
    let mut ctl = SelectionController::new();
    let out = long_press_and_release(&mut ctl, &doc, &mut v2, p, 0);
    assert!(!out.iter().any(|o| matches!(o, GestureOutput::Haptic { .. })));
    assert!(!out.iter().any(|o| matches!(o, GestureOutput::Tap { .. })));
    assert!(ctl.context.is_none());
    assert!(!ctl.sel.has_selection(&doc));
    assert!(ctl.overlay(&doc, &v2, false, 500).highlights.is_empty());
}

// ---------------------------------------------------------------------------
// 5. Iframes: scroll + transform, nested iframes
// ---------------------------------------------------------------------------

fn iframe_doc() -> (Document, FrameId, NodeId, FrameId, NodeId) {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    doc.add_text(
        Some(body),
        0,
        TextData::single_line("Nội dung chính", Rect::new(40.0, 200.0, 420.0, 60.0), 30.0),
    );
    // iframe box (100, 600) 600x400, internal scroll (50, 100), CSS scale 1.5.
    let f1 = doc.add_frame(0, Rect::new(100.0, 600.0, 600.0, 400.0), Point::new(50.0, 100.0), 1.5);
    let fb = doc.add_element(None, f1, ElementData::new("body"));
    let t1 = doc.add_text(
        Some(fb),
        f1,
        TextData::single_line("Trang trong iframe", Rect::new(20.0, 120.0, 425.0, 40.0), 25.0),
    );
    // Nested iframe inside f1: local box (100,100) 300x200, scroll (10,20), scale 1.
    let f2 = doc.add_frame(f1, Rect::new(100.0, 100.0, 300.0, 200.0), Point::new(10.0, 20.0), 1.0);
    let t2 = doc.add_text(
        None,
        f2,
        TextData::single_line("nested text", Rect::new(15.0, 25.0, 220.0, 30.0), 20.0),
    );
    (doc, f1, t1, f2, t2)
}

#[test]
fn hit_test_inside_iframe_with_scroll_and_transform() {
    let (doc, f1, t1, _f2, _t2) = iframe_doc();
    let v = vp();
    // local point (175, 140) on char 6 ('t' of "trong"):
    // doc = (100 + (175-50)*1.5, 600 + (140-100)*1.5) = (287.5, 660)
    let screen = scr(287.5, 660.0);
    let hit = hit_test_document(&doc, &v, screen);
    assert_eq!(
        hit.kind,
        HitTestKind::Text { position: TextPosition::new(t1, 6) }
    );
    assert_eq!(hit.frame, f1);
    assert_eq!(hit.node, t1);
    assert!(approx_point(hit.local_point, 175.0, 140.0));
    assert!(approx_point(hit.doc_point, 287.5, 660.0));
    assert_eq!(
        hit.word,
        Some(TextRange::new(TextPosition::new(t1, 6), TextPosition::new(t1, 11)))
    );

    // Root text outside the iframe still resolves on frame 0.
    let hit_root = hit_test_document(&doc, &v, scr(100.0, 230.0));
    assert!(hit_root.is_text());
    assert_eq!(hit_root.frame, 0);
    assert_eq!(hit_root.position(), Some(TextPosition::new(1, 4))); // 'i' in "Nội" (ộ is 3 bytes)

    // Empty area inside the iframe falls back to the parent chain and hits nothing.
    let hit_empty = hit_test_document(&doc, &v, scr(600.0, 900.0));
    assert_eq!(hit_empty.kind, HitTestKind::None);
}

#[test]
fn long_press_in_iframe_highlights_with_transform() {
    let (doc, _f1, t1, _f2, _t2) = iframe_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let screen = scr(287.5, 660.0);
    let out = ctl.on_touch(&doc, &mut v, TouchInput::down(screen, 0));
    assert!(matches!(out[0], GestureOutput::LongPressPending { .. }));
    let out = ctl.on_tick(&doc, &mut v, 420);
    assert!(out.contains(&GestureOutput::Haptic { kind: HapticKind::Light }));
    assert_eq!(ctl.sel.selected_text(&doc), "trong");
    ctl.on_touch(&doc, &mut v, TouchInput::up(screen, 450));

    let overlay = ctl.overlay(&doc, &v, false, 460);
    assert_eq!(overlay.highlights.len(), 1);
    let hl = overlay.highlights[0];
    assert_eq!(hl.node, t1);
    assert_eq!(hl.frame, 1);
    // local (170,120)-(295,160) -> doc (280,630)-(467.5,690) -> screen +228
    assert!(approx_rect(hl.doc_rect, 280.0, 630.0, 187.5, 60.0), "doc={:?}", hl.doc_rect);
    assert!(approx_rect(hl.rect, 280.0, 858.0, 187.5, 60.0), "rect={:?}", hl.rect);
    // Clip is the iframe viewport projected into screen coordinates.
    assert!(approx_rect(hl.clip, 100.0, 828.0, 900.0, 600.0), "clip={:?}", hl.clip);
}

#[test]
fn iframe_scroll_change_recomputes_hit_testing() {
    let (mut doc, f1, t1, _f2, _t2) = iframe_doc();
    let v = vp();
    // Scroll the iframe right by 200 CSS px: the old screen point now maps to
    // a different character inside the scrolled frame (local x = 125 + 200 =
    // 325 -> char 14 'r' of "iframe").
    doc.set_frame_scroll(f1, Point::new(250.0, 100.0));
    let old_screen = scr(287.5, 660.0);
    let hit_old = hit_test_document(&doc, &v, old_screen);
    assert_eq!(hit_old.kind, HitTestKind::Text { position: TextPosition::new(t1, 14) });
    assert_eq!(
        hit_old.word,
        Some(TextRange::new(TextPosition::new(t1, 12), TextPosition::new(t1, 18)))
    );

    // Char 12 ('i' of "iframe"): local (20+12*25+5=325, 140) -> doc:
    // x = 100 + (325-250)*1.5 = 212.5, y = 600 + (140-100)*1.5 = 660
    let hit_new = hit_test_document(&doc, &v, scr(212.5, 660.0));
    assert_eq!(hit_new.kind, HitTestKind::Text { position: TextPosition::new(t1, 12) });
    assert_eq!(
        hit_new.word,
        Some(TextRange::new(TextPosition::new(t1, 12), TextPosition::new(t1, 18)))
    );
    assert!(approx_point(hit_new.local_point, 325.0, 140.0));
}

#[test]
fn nested_iframe_hit_test_and_selection() {
    let (doc, f1, _t1, f2, t2) = iframe_doc();
    let v = vp();
    // f2 local (20,30) -> f1 local (110,110) -> top (190, 615) -> screen (190, 843)
    let screen = scr(190.0, 615.0);
    let hit = hit_test_document(&doc, &v, screen);
    assert!(hit.is_text());
    assert_eq!(hit.frame, f2);
    assert_eq!(hit.node, t2);
    assert_eq!(hit.position(), Some(TextPosition::new(t2, 0)));
    assert!(approx_point(hit.local_point, 20.0, 30.0));
    assert_eq!(
        hit.word,
        Some(TextRange::new(TextPosition::new(t2, 0), TextPosition::new(t2, 6)))
    );
    let _ = f1;

    let mut v2 = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v2, screen, 0);
    assert_eq!(ctl.sel.selected_text(&doc), "nested");
    let overlay = ctl.overlay(&doc, &v2, false, 500);
    assert_eq!(overlay.highlights.len(), 1);
    let hl = overlay.highlights[0];
    assert_eq!(hl.frame, f2);
    // local (15,25,120,30) -> top (180, 610, 130*?, ...): f2 scale 1 in f1, f1 scale 1.5
    // x: 100 + (100 + (15-10) - 50)*1.5 = 100 + 55*1.5 = 182.5
    // y: 600 + (100 + (25-20) - 100)*1.5 = 600 + 5*1.5 = 607.5
    assert!(approx_rect(hl.doc_rect, 182.5, 607.5, 180.0, 45.0), "doc={:?}", hl.doc_rect);
    assert!(approx_rect(hl.rect, 182.5, 835.5, 180.0, 45.0), "rect={:?}", hl.rect);
}

#[test]
fn iframe_selection_clipped_to_frame_viewport() {
    let (doc, _f1, _t1, _f2, _t2) = iframe_doc();
    // Select part of root text and part of iframe text through a cross-node range
    // (doc order: root text node 1, then iframe text node 3, then nested text 5).
    let mut sel = DocumentSelectionState::new();
    sel.set_range(TextPosition::new(1, 0), TextPosition::new(3, 12));
    let v = vp();
    let rects = sel.highlight_rects(&doc, &v);
    // Start node rect + first iframe line clipped to the iframe clip rect.
    assert!(rects.len() >= 2, "rects={:?}", rects);
    let iframe_rect = rects.iter().find(|r| r.node == 3).expect("iframe rect");
    assert!(iframe_rect.rect.x >= 100.0 - 0.01);
    assert!(iframe_rect.rect.y >= 828.0 - 0.01);
    assert!(iframe_rect.rect.bottom() <= 1428.0 + 0.01);
    // Multi-node selection text joins fragments with a newline.
    let text = sel.selected_text(&doc);
    assert!(text.starts_with("Nội dung chính\n"), "text={:?}", text);
}

// ---------------------------------------------------------------------------
// 6. Drag handles, crossing swap, dragging to the end
// ---------------------------------------------------------------------------

#[test]
fn drag_handles_extend_and_cross_safely() {
    let (doc, node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let p = scr(200.0, 330.0); // "chào"
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, p, 0);
    assert_eq!(ctl.sel.selected_text(&doc), "chào");
    let (sh, eh) = ctl.sel.handles(&doc, &v, &HandleSpec::default()).unwrap();
    assert_eq!(sh.kind, HandleKind::Start);
    assert_eq!(eh.kind, HandleKind::End);

    // Touch down on the End handle center -> immediate handle drag (no timer).
    let out = ctl.on_touch(&doc, &mut v, TouchInput::down(eh.center, 1000));
    assert_eq!(out, vec![GestureOutput::SelectionChanged { toolbar_visible: false }]);
    assert!(ctl.gesture.is_dragging_handle());
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::End));
    assert!(!ctl.toolbar_visible(&doc, 1000));

    // Drag right to char 12 (x = 40 + 12*30 = 400): selection "chào thế"
    let out = ctl.on_touch(&doc, &mut v, TouchInput::mv(scr(400.0, 330.0), 1020));
    assert!(out.contains(&GestureOutput::SelectionChanged { toolbar_visible: false }));
    assert_eq!(ctl.sel.selected_text(&doc), "chào thế");
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::End));

    // Drag far left past the Start handle (char 0, x=40): crossing flips the
    // active endpoint to Start and the range stays normalized.
    let out = ctl.on_touch(&doc, &mut v, TouchInput::mv(scr(40.0, 330.0), 1040));
    assert!(out.contains(&GestureOutput::SelectionChanged { toolbar_visible: false }));
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::Start));
    assert_eq!(ctl.sel.selected_text(&doc), "Xin ");
    let (s, e) = ctl.sel.normalized(&doc).unwrap();
    assert_eq!(s, TextPosition::new(node, 0));
    assert_eq!(e, TextPosition::new(node, 4));
    // The finger is now at the start side, so the Start knob follows it.
    let (sh2, _eh2) = ctl.sel.handles(&doc, &v, &HandleSpec::default()).unwrap();
    assert!(approx_point(sh2.anchor, 40.0, 588.0));

    // Release ends the drag and the toolbar returns.
    let out = ctl.on_touch(&doc, &mut v, TouchInput::up(scr(40.0, 330.0), 1080));
    assert!(out.contains(&GestureOutput::DragEnded));
    assert!(out.contains(&GestureOutput::SelectionChanged { toolbar_visible: true }));
    assert!(!ctl.sel.dragging_active);
    assert_eq!(ctl.sel.dragging_handle(), None);
    assert!(ctl.toolbar_visible(&doc, 1100));
}

#[test]
fn drag_start_handle_past_end_flips_to_end_and_continues() {
    let (doc, node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(200.0, 330.0), 0);
    let (sh, _eh) = ctl.sel.handles(&doc, &v, &HandleSpec::default()).unwrap();
    // Touch the Start handle.
    ctl.on_touch(&doc, &mut v, TouchInput::down(sh.center, 1000));
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::Start));
    // Drag it past the End handle to char 12 (byte 14).
    ctl.on_touch(&doc, &mut v, TouchInput::mv(scr(400.0, 330.0), 1020));
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::End));
    assert_eq!(ctl.sel.selected_text(&doc), " thế");
    let (s, e) = ctl.sel.normalized(&doc).unwrap();
    assert_eq!(s, TextPosition::new(node, 9));
    assert_eq!(e, TextPosition::new(node, 15));
    // Highlight starts at char 8 (x = 40 + 8*30 = 280) and ends at char 12 (x=400).
    let rects = ctl.sel.highlight_rects(&doc, &v);
    assert_eq!(rects.len(), 1);
    assert!(approx_rect(rects[0].rect, 280.0, 528.0, 120.0, 60.0), "rect={:?}", rects[0].rect);
    // Keep dragging to the end of the line (char 17, x = 550).
    ctl.on_touch(&doc, &mut v, TouchInput::mv(scr(550.0, 330.0), 1040));
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::End));
    assert_eq!(ctl.sel.selected_text(&doc), " thế giới");
    ctl.on_touch(&doc, &mut v, TouchInput::up(scr(550.0, 330.0), 1080));
    assert!(!ctl.sel.dragging_active);
}

#[test]
fn drag_end_handle_left_past_start_flips_to_start() {
    let (doc, node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(200.0, 330.0), 0);
    let (_sh, eh) = ctl.sel.handles(&doc, &v, &HandleSpec::default()).unwrap();
    ctl.on_touch(&doc, &mut v, TouchInput::down(eh.center, 1000));
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::End));
    // Drag to char 1 (x = 70) which is left of the Start handle (char 4).
    ctl.on_touch(&doc, &mut v, TouchInput::mv(scr(70.0, 330.0), 1020));
    assert_eq!(ctl.sel.dragging_handle(), Some(HandleKind::Start));
    assert_eq!(ctl.sel.selected_text(&doc), "in ");
    let (s, e) = ctl.sel.normalized(&doc).unwrap();
    assert_eq!(s, TextPosition::new(node, 1));
    assert_eq!(e, TextPosition::new(node, 4));
    ctl.on_touch(&doc, &mut v, TouchInput::up(scr(70.0, 330.0), 1060));
}

#[test]
fn long_press_then_drag_finger_extends_selection() {
    let (doc, node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let p = scr(200.0, 330.0);
    ctl.on_touch(&doc, &mut v, TouchInput::down(p, 0));
    ctl.on_tick(&doc, &mut v, 420);
    assert_eq!(ctl.sel.selected_text(&doc), "chào");
    // Keep the finger down and drag right to char 12 (x=400) without lifting.
    let out = ctl.on_touch(&doc, &mut v, TouchInput::mv(scr(400.0, 330.0), 460));
    assert!(out.contains(&GestureOutput::SelectionChanged { toolbar_visible: false }));
    assert_eq!(ctl.sel.selected_text(&doc), "chào thế");
    let (s, e) = ctl.sel.normalized(&doc).unwrap();
    assert_eq!(s, TextPosition::new(node, 4));
    assert_eq!(e, TextPosition::new(node, 15));
    assert!(!ctl.toolbar_visible(&doc, 460));
    ctl.on_touch(&doc, &mut v, TouchInput::up(scr(400.0, 330.0), 480));
    assert!(ctl.toolbar_visible(&doc, 500));
}

#[test]
fn handle_hit_test_uses_touch_padding_and_prefers_nearest() {
    let (doc, _node) = basic_doc();
    let v = vp();
    let mut sel = DocumentSelectionState::new();
    let p = scr(200.0, 330.0);
    sel.select_word_at(&doc, hit_test_document(&doc, &v, p).text_position().unwrap());
    let spec = HandleSpec::default();
    let (sh, eh) = sel.handles(&doc, &v, &spec).unwrap();
    // 30 px away from the End knob is still inside (18 + 18 padding).
    assert_eq!(sel.handle_at(&doc, &v, &spec, Point::new(eh.center.x + 30.0, eh.center.y)), Some(HandleKind::End));
    // 60 px away is not.
    assert_eq!(sel.handle_at(&doc, &v, &spec, Point::new(eh.center.x + 60.0, eh.center.y)), None);
    // Between the two knobs, the nearer one wins. A 60 px wide selection
    // ("Xi", chars 0..2) puts the knobs at x=40 and x=100, so their padded
    // zones (radius 18 + 18 padding) overlap around x=70.
    let mut sel2 = DocumentSelectionState::new();
    sel2.select_range(TextRange::new(TextPosition::new(1, 0), TextPosition::new(1, 2)));
    let (s2, e2) = sel2.handles(&doc, &v, &spec).unwrap();
    let mid = (s2.center.x + e2.center.x) * 0.5;
    let h = sel2.handle_at(&doc, &v, &spec, Point::new(mid - 4.0, s2.center.y)).unwrap();
    assert_eq!(h, HandleKind::Start);
    let h = sel2.handle_at(&doc, &v, &spec, Point::new(mid + 4.0, s2.center.y)).unwrap();
    assert_eq!(h, HandleKind::End);
    let _ = sh;
}

// ---------------------------------------------------------------------------
// 7. Auto-scroll at edges & toolbar hide/show while scrolling
// ---------------------------------------------------------------------------

fn long_page_doc() -> (Document, NodeId) {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let text = "dòng văn bản dài để thử cuộn trang ".repeat(80);
    let node = doc.add_text(
        Some(body),
        0,
        TextData::wrapped(&text, Point::new(40.0, 300.0), 900.0, 60.0, 30.0),
    );
    (doc, node)
}

#[test]
fn edge_drag_auto_scrolls_with_ramp_and_hides_toolbar() {
    let (doc, _node) = long_page_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    // Select "dòng" at the first line.
    let p = scr(110.0, 330.0);
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, p, 0);
    assert_eq!(ctl.sel.selected_text(&doc), "dòng");
    assert!(ctl.toolbar_visible(&doc, 460));

    let (_sh, eh) = ctl.sel.handles(&doc, &v, &HandleSpec::default()).unwrap();
    ctl.on_touch(&doc, &mut v, TouchInput::down(eh.center, 1000));
    assert!(ctl.gesture.is_dragging_handle());

    // Move the finger into the bottom edge band (usable bottom = 2040, edge 64).
    let edge_pt = Point::new(400.0, 2030.0);
    ctl.on_touch(&doc, &mut v, TouchInput::mv(edge_pt, 1020));
    let v1 = ctl.sel.auto_scroll_velocity;
    let s1 = v.scroll.y;
    assert!(v1 > 0.0, "velocity should be positive (down), got {}", v1);
    assert!(s1 > 0.0, "scroll should have advanced, got {}", s1);
    assert!(!ctl.toolbar_visible(&doc, 1020));

    // Ticks ramp the velocity up and keep scrolling.
    ctl.on_tick(&doc, &mut v, 1040);
    let v2 = ctl.sel.auto_scroll_velocity;
    let s2 = v.scroll.y;
    assert!(v2 > v1, "velocity should ramp up: {} -> {}", v1, v2);
    assert!(s2 > s1);
    ctl.on_tick(&doc, &mut v, 1060);
    let v3 = ctl.sel.auto_scroll_velocity;
    let s3 = v.scroll.y;
    assert!(v3 > v2, "velocity should keep ramping: {} -> {}", v2, v3);
    assert!(s3 > s2);
    assert!(v3 <= AUTO_SCROLL_MAX + 0.01);
    // The selection grew because the endpoint followed the text under the
    // finger while the page scrolled.
    assert!(ctl.sel.selected_text(&doc).len() > "dòng".len());

    // Finger leaves the edge band: velocity decays towards zero.
    let mid = Point::new(400.0, 1000.0);
    ctl.on_touch(&doc, &mut v, TouchInput::mv(mid, 1080));
    let v4 = ctl.sel.auto_scroll_velocity;
    assert!(v4 < v3, "velocity should decay: {} -> {}", v3, v4);
    for i in 0..40 {
        ctl.on_tick(&doc, &mut v, 1080 + (i + 1) * 20);
    }
    assert_eq!(ctl.sel.auto_scroll_velocity, 0.0);

    // Release: toolbar comes back once scrolling has been idle for 180 ms.
    // The tick loop above ends at 1080 + 40*20 = 1880 ms, well after the last
    // auto-scroll step, so the toolbar is visible right after release.
    let up_time = 1080 + 40 * 20 + 20;
    ctl.on_touch(&doc, &mut v, TouchInput::up(mid, up_time));
    assert!(!ctl.sel.dragging_active);
    assert!(ctl.toolbar_visible(&doc, up_time + SCROLL_IDLE_MS));
    let ov = ctl.overlay(&doc, &v, false, up_time + SCROLL_IDLE_MS);
    assert!(!ov.highlights.is_empty());
    assert!(ov.toolbar.is_some());
}

#[test]
fn manual_scroll_hides_toolbar_until_idle() {
    let (doc, _node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(200.0, 330.0), 0);
    assert!(ctl.toolbar_visible(&doc, 500));
    assert!(ctl.overlay(&doc, &v, false, 500).toolbar.is_some());

    ctl.on_scroll(&mut v, 0.0, 30.0, 1000);
    assert!(!ctl.toolbar_visible(&doc, 1000));
    assert!(ctl.overlay(&doc, &v, false, 1000).toolbar.is_none());
    assert!(!ctl.toolbar_visible(&doc, 1000 + SCROLL_IDLE_MS - 1));
    assert!(ctl.toolbar_visible(&doc, 1000 + SCROLL_IDLE_MS));
    let ov = ctl.overlay(&doc, &v, false, 1000 + SCROLL_IDLE_MS);
    assert!(ov.toolbar.is_some());
    // The selection highlight moved up by the scroll delta.
    assert!(approx_rect(ov.highlights[0].rect, 160.0, 498.0, 120.0, 60.0));
}

#[test]
fn auto_scroll_delta_scales_with_page_zoom() {
    let (doc, _node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(200.0, 330.0), 0);
    let (_sh, eh) = ctl.sel.handles(&doc, &v, &HandleSpec::default()).unwrap();
    ctl.on_touch(&doc, &mut v, TouchInput::down(eh.center, 1000));
    ctl.on_touch(&doc, &mut v, TouchInput::mv(Point::new(400.0, 2030.0), 1020));
    // Reset state and compare document-space delta at 1.0 vs 1.5 zoom.
    let mut a = DocumentSelectionState::new();
    a.set_range(TextPosition::new(1, 0), TextPosition::new(1, 3));
    a.dragging_active = true;
    let mut b = a.clone();
    let v10 = vp();
    let v15 = vp().with_scale(1.5);
    let d10 = a.auto_scroll_delta(&v10, Point::new(400.0, 2030.0), 0.05);
    let d15 = b.auto_scroll_delta(&v15, Point::new(400.0, 2030.0), 0.05);
    assert!(d10.y > 0.0);
    assert!((d10.y / d15.y - 1.5).abs() < 0.01, "d10={} d15={}", d10.y, d15.y);
    // Non-drag state never auto-scrolls.
    let mut idle = DocumentSelectionState::new();
    assert_eq!(idle.auto_scroll_delta(&v10, Point::new(400.0, 2030.0), 0.05), Point::ZERO);
}

// ---------------------------------------------------------------------------
// 8. Zoom 150 % + landscape rotation + IME inset
// ---------------------------------------------------------------------------

#[test]
fn zoom_150_landscape_rotation_hit_test_and_highlight() {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let text = doc.add_text(
        Some(body),
        0,
        TextData::single_line("Xoay ngang và zoom", Rect::new(30.0, 50.0, 510.0, 60.0), 30.0),
    );
    let v = Viewport::new(Rect::new(0.0, 132.0, 1080.0, 1000.0))
        .with_scale(1.5)
        .with_rotation(Rotation::Deg90)
        .with_scroll(20.0, 10.0)
        .with_ime_inset(300.0);

    // doc (125, 80) -> screen (1095 - 1.5*80, 1.5*125 + 102) = (975, 289.5)
    assert!(approx_point(v.doc_to_screen(Point::new(125.0, 80.0)), 975.0, 289.5));
    assert!(approx_point(v.screen_to_doc(Point::new(975.0, 289.5)), 125.0, 80.0));
    assert!(v.rotation.is_landscape());
    assert!(approx(v.layout_css_size().w, 1000.0 / 1.5));
    assert!(approx(v.layout_css_size().h, 1080.0 / 1.5));

    let hit = hit_test_document(&doc, &v, Point::new(975.0, 289.5));
    assert_eq!(hit.kind, HitTestKind::Text { position: TextPosition::new(text, 3) });
    assert!(approx_point(hit.doc_point, 125.0, 80.0));
    assert_eq!(
        hit.word,
        Some(TextRange::new(TextPosition::new(text, 0), TextPosition::new(text, 4)))
    );

    // Select "Xoay" (chars 0..4) and inspect the transformed highlight.
    let mut sel = DocumentSelectionState::new();
    sel.select_word_at(&doc, TextPosition::new(text, 3));
    let rects = sel.highlight_rects(&doc, &v);
    assert_eq!(rects.len(), 1);
    // local doc rect (30,50,120,60) -> screen (930,147,90,180)
    assert!(approx_rect(rects[0].doc_rect, 30.0, 50.0, 120.0, 60.0));
    assert!(approx_rect(rects[0].rect, 930.0, 147.0, 90.0, 180.0), "rect={:?}", rects[0].rect);

    // Toolbar: above doesn't fit (17 < inner top 144), below fits and stays
    // clear of the keyboard inset (usable bottom = 1132 - 300 = 832).
    let params = OverlayParams::default();
    let overlay = build_overlay(&doc, &sel, &v, &params, true, false);
    assert_eq!(overlay.toolbar_actions.list(), vec![ToolbarAction::Copy, ToolbarAction::SelectAll]);
    let tb = overlay.toolbar.expect("toolbar");
    assert_eq!(tb.placement, ToolbarPlacement::Below);
    assert!(approx_rect(tb.rect, 752.0, 361.0, 316.0, 96.0), "tb={:?}", tb.rect);
    assert!(approx(tb.arrow_x, 975.0));
    assert!(approx(tb.anchor_y, 327.0));
    assert!(tb.rect.bottom() <= v.usable_rect().bottom() - params.toolbar.margin + 0.01);
}

#[test]
fn rotations_roundtrip_hit_testing() {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let text = doc.add_text(
        Some(body),
        0,
        TextData::single_line("Xoay bốn hướng", Rect::new(100.0, 200.0, 420.0, 60.0), 30.0),
    );
    let doc_pt = Point::new(100.0 + 3.0 * 30.0 + 10.0, 230.0); // char 3 'y'
    for rot in [Rotation::Deg0, Rotation::Deg90, Rotation::Deg180, Rotation::Deg270] {
        let v = Viewport::new(Rect::new(0.0, 0.0, 1080.0, 2340.0))
            .with_scale(1.5)
            .with_scroll(10.0, 20.0)
            .with_rotation(rot);
        let screen = v.doc_to_screen(doc_pt);
        assert!(v.content.contains(screen), "rot {:?} screen {:?} outside content", rot, screen);
        assert!(approx_point(v.screen_to_doc(screen), doc_pt.x, doc_pt.y));
        let hit = hit_test_document(&doc, &v, screen);
        assert_eq!(
            hit.kind,
            HitTestKind::Text { position: TextPosition::new(text, 3) },
            "rotation {:?}",
            rot
        );
        assert!(approx_point(hit.doc_point, doc_pt.x, doc_pt.y));
    }
}

#[test]
fn toolbar_avoids_keyboard_inset_and_clamps_to_edges() {
    let v = Viewport::new(Rect::new(0.0, 132.0, 1080.0, 1000.0)).with_ime_inset(700.0);
    let spec = ToolbarSpec::default();
    let usable = v.usable_rect();
    assert!(approx(usable.bottom(), 432.0));

    // Selection bbox (930,147)-(1020,327) would put the toolbar at y=361..457
    // (below, overlapping the keyboard) -> clamped inside the usable area.
    let bbox = Rect::new(930.0, 147.0, 90.0, 180.0);
    let tb = place_toolbar(&v, bbox, 2, &spec).expect("anchor");
    assert_eq!(tb.placement, ToolbarPlacement::Below);
    assert!(tb.rect.bottom() <= usable.bottom() - spec.margin + 0.01, "tb={:?}", tb.rect);
    assert!(tb.rect.x >= usable.x + spec.margin - 0.01);
    assert!(tb.rect.right() <= usable.right() - spec.margin + 0.01);

    // Toolbar must never overlap the keyboard region (y >= 432).
    assert!(tb.rect.bottom() <= 432.0 + 0.01);

    // A selection near the top prefers Below (no room above the inner margin).
    let top_sel = Rect::new(100.0, 140.0, 200.0, 40.0);
    let tb_top = place_toolbar(&v, top_sel, 4, &spec).expect("anchor");
    assert_eq!(tb_top.placement, ToolbarPlacement::Below);
    assert!(approx(tb_top.rect.y, 140.0 + 40.0 + spec.gap));
    // 4 buttons width = 4*140 + 2*18 = 596, centered on x=200 -> clamped to x=12.
    assert!(approx_rect(tb_top.rect, 12.0, 214.0, 596.0, 96.0));
    assert!(approx(tb_top.arrow_x, 200.0));
    assert!(tb_top.arrow_x >= tb_top.rect.x + spec.arrow_pad);
    assert!(tb_top.arrow_x <= tb_top.rect.right() - spec.arrow_pad);

    // Selection near the left edge: toolbar clamps to x=12, stays Above
    // (300 - 34 - 96 = 170 >= inner top 144) and the arrow clamps inside.
    let left_sel = Rect::new(14.0, 300.0, 20.0, 30.0);
    let tb_left = place_toolbar(&v, left_sel, 2, &spec).expect("anchor");
    assert_eq!(tb_left.placement, ToolbarPlacement::Above);
    assert!(approx_rect(tb_left.rect, 12.0, 170.0, 316.0, 96.0), "tb={:?}", tb_left.rect);
    assert!(approx(tb_left.arrow_x, 12.0 + spec.arrow_pad));

    // Keyboard covers almost the whole content -> no room at all.
    let v2 = Viewport::new(Rect::new(0.0, 132.0, 1080.0, 1000.0)).with_ime_inset(950.0);
    assert!(place_toolbar(&v2, bbox, 2, &spec).is_none());
    // Zero actions -> no toolbar.
    assert!(place_toolbar(&v, bbox, 0, &spec).is_none());
}

#[test]
fn toolbar_action_hit_testing_and_actions_matrix() {
    let (doc, _node) = basic_doc();
    let v = vp();
    let mut sel = DocumentSelectionState::new();
    sel.select_word_at(&doc, TextPosition::new(1, 1)); // "Xin"
    let params = OverlayParams::default();
    let overlay = build_overlay(&doc, &sel, &v, &params, true, false);
    let tb = overlay.toolbar.clone().expect("toolbar");
    let spec = &params.toolbar;
    // Two actions: Copy at index 0, SelectAll at index 1.
    let p0 = Point::new(tb.rect.x + spec.pad_x + spec.item_w * 0.5, tb.rect.center().y);
    let p1 = Point::new(tb.rect.x + spec.pad_x + spec.item_w * 1.5, tb.rect.center().y);
    assert_eq!(toolbar_action_at(&overlay, spec, p0), Some(ToolbarAction::Copy));
    assert_eq!(toolbar_action_at(&overlay, spec, p1), Some(ToolbarAction::SelectAll));
    assert_eq!(toolbar_action_at(&overlay, spec, Point::new(tb.rect.x - 5.0, tb.rect.center().y)), None);
    assert_eq!(toolbar_action_at(&overlay, spec, Point::new(tb.rect.center().x, tb.rect.bottom() + 4.0)), None);

    // Matrix: Copy needs selection, Cut needs editable selection, Paste needs
    // editable + clipboard, Select All always.
    let a = ToolbarActions::for_state(true, false, true);
    assert_eq!(a.list(), vec![ToolbarAction::Copy, ToolbarAction::SelectAll]);
    let a = ToolbarActions::for_state(true, true, false);
    assert_eq!(a.list(), vec![ToolbarAction::Copy, ToolbarAction::Cut, ToolbarAction::SelectAll]);
    let a = ToolbarActions::for_state(true, true, true);
    assert_eq!(
        a.list(),
        vec![ToolbarAction::Copy, ToolbarAction::Cut, ToolbarAction::Paste, ToolbarAction::SelectAll]
    );
    let a = ToolbarActions::for_state(false, true, true);
    assert_eq!(a.list(), vec![ToolbarAction::Paste, ToolbarAction::SelectAll]);
    assert_eq!(ToolbarAction::Copy.label(), "Sao chép");
    assert_eq!(ToolbarAction::Cut.label(), "Cắt");
    assert_eq!(ToolbarAction::Paste.label(), "Dán");
    assert_eq!(ToolbarAction::SelectAll.label(), "Chọn tất cả");

    // Toolbar tap on Copy through the controller copies the selection.
    let mut ctl = SelectionController::new();
    ctl.sel = sel;
    let mut clip = ClipboardService::new(MemoryClipboard::new());
    let out = ctl
        .on_toolbar_tap(&mut { doc.clone() }, &v, &mut clip, 500, p0)
        .expect("hit")
        .unwrap();
    assert!(matches!(out, ToolbarOutcome::Copied(Some(t)) if t == "Xin"));
    assert_eq!(clip.provider().peek(), Some("Xin"));
}

// ---------------------------------------------------------------------------
// 9. Copy / Cut / Paste, Vietnamese text, textarea / input
// ---------------------------------------------------------------------------

#[test]
fn editable_selection_shows_cut_and_paste_actions() {
    let (doc, _host, child) = textarea_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let p = scr(220.0, 450.0); // "chào"
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, p, 0);
    assert_eq!(ctl.sel.selected_text(&doc), "chào");
    assert_eq!(ctl.sel.is_editable_selection(&doc), Some(EditKind::Textarea));

    // Empty clipboard: Copy, Cut, Select All (no Paste).
    let ov = ctl.overlay(&doc, &v, false, 500);
    assert_eq!(
        ov.toolbar_actions.list(),
        vec![ToolbarAction::Copy, ToolbarAction::Cut, ToolbarAction::SelectAll]
    );
    // With clipboard text: all 4 buttons.
    let ov = ctl.overlay(&doc, &v, true, 500);
    assert_eq!(
        ov.toolbar_actions.list(),
        vec![ToolbarAction::Copy, ToolbarAction::Cut, ToolbarAction::Paste, ToolbarAction::SelectAll]
    );
    // 4 buttons = 4*140 + 2*18 = 596 wide; centered on x=240 -> clamped to 12;
    // above the selection: 648 - 34 - 96 = 518.
    assert!(approx_rect(ov.toolbar.as_ref().unwrap().rect, 12.0, 518.0, 596.0, 96.0), "tb={:?}", ov.toolbar.as_ref().unwrap().rect);
    let _ = child;
}

#[test]
fn cut_removes_editable_selection_and_copy_writes_clipboard() {
    let (mut doc, _host, child) = textarea_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(220.0, 450.0), 0);
    let mut clip = ClipboardService::new(MemoryClipboard::new());

    // Copy leaves the document untouched.
    let out = ctl.run_action(ToolbarAction::Copy, &mut doc, &mut clip, 500).unwrap();
    assert!(matches!(out, ToolbarOutcome::Copied(Some(_))));
    assert_eq!(doc.text(child).unwrap().text, "Xin chào thế giới");
    assert_eq!(clip.provider().peek(), Some("chào"));

    // Cut removes "chào" and stores it in the clipboard.
    let out = ctl.run_action(ToolbarAction::Cut, &mut doc, &mut clip, 600).unwrap();
    assert!(matches!(out, ToolbarOutcome::Cut(Some(ref t)) if t == "chào"));
    assert_eq!(doc.text(child).unwrap().text, "Xin  thế giới");
    assert_eq!(clip.provider().peek(), Some("chào"));
    // Selection collapses to the cut position (byte 4) and the toolbar hides.
    assert_eq!(ctl.sel.caret(), Some(TextPosition::new(child, 4)));
    assert!(!ctl.sel.has_selection(&doc));
    assert!(!ctl.toolbar_visible(&doc, 620));
}

#[test]
fn cut_on_non_editable_selection_does_nothing() {
    let (mut doc, _node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(200.0, 330.0), 0);
    let mut clip = ClipboardService::new(MemoryClipboard::with_text("giữ nguyên"));
    let out = ctl.run_action(ToolbarAction::Cut, &mut doc, &mut clip, 500).unwrap();
    assert!(matches!(out, ToolbarOutcome::Cut(None)));
    assert_eq!(doc.text(1).unwrap().text, "Xin chào thế giới Việt Nam");
    // Clipboard untouched.
    assert_eq!(clip.provider().peek(), Some("giữ nguyên"));
    let mut sel = ctl.sel.clone();
    assert_eq!(cut_selection(&mut doc, &mut sel), None);
}

#[test]
fn paste_vietnamese_multiline_into_textarea() {
    let (mut doc, _host, child) = textarea_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(220.0, 450.0), 0);
    let mut clip = ClipboardService::new(MemoryClipboard::new());
    ctl.run_action(ToolbarAction::Cut, &mut doc, &mut clip, 500).unwrap();
    assert_eq!(doc.text(child).unwrap().text, "Xin  thế giới");
    assert_eq!(ctl.sel.caret(), Some(TextPosition::new(child, 4)));

    // Copy multi-line Vietnamese text into the clipboard, then paste at the caret.
    clip.user_copy("Chào bạn\nDòng 2").unwrap();
    let out = ctl.run_action(ToolbarAction::Paste, &mut doc, &mut clip, 600).unwrap();
    match out {
        ToolbarOutcome::Pasted(Some(po)) => {
            assert_eq!(po.inserted, "Chào bạn\nDòng 2");
            assert_eq!(po.replaced, false);
        }
        other => panic!("unexpected {:?}", other),
    }
    assert_eq!(doc.text(child).unwrap().text, "Xin Chào bạn\nDòng 2 thế giới");
    assert_eq!(ctl.sel.caret(), Some(TextPosition::new(child, 4 + "Chào bạn\nDòng 2".len())));
    assert!(!ctl.sel.has_selection(&doc));

    // Pasting over a selection replaces it: bytes 4..15 cover "Chào bạn".
    let mut sel = ctl.sel.clone();
    sel.select_range(TextRange::new(TextPosition::new(child, 4), TextPosition::new(child, 15)));
    assert_eq!(sel.selected_text(&doc), "Chào bạn");
    let mut clip2 = ClipboardService::new(MemoryClipboard::with_text("Việt Nam"));
    let po = clip2.user_paste_into(&mut doc, &mut sel, 700).unwrap();
    assert_eq!(po.inserted, "Việt Nam");
    assert!(po.replaced);
    assert_eq!(doc.text(child).unwrap().text, "Xin Việt Nam\nDòng 2 thế giới");
}

#[test]
fn paste_into_single_line_input_collapses_line_breaks() {
    let mut doc = Document::new();
    let host = doc.add_element(None, 0, ElementData::input(Rect::new(40.0, 400.0, 800.0, 80.0)));
    let child = doc.add_text(
        Some(host),
        0,
        TextData::single_line("abc", Rect::new(50.0, 410.0, 90.0, 50.0), 30.0),
    );
    let mut sel = DocumentSelectionState::new();
    sel.set_caret(TextPosition::new(child, 3));
    let out = paste_text_into(&mut doc, &mut sel, "Xin chào\r\ndòng 2\u{200B}\t!").unwrap();
    assert_eq!(out.inserted, "Xin chào dòng 2 !");
    assert_eq!(doc.text(child).unwrap().text, "abcXin chào dòng 2 !");
    assert_eq!(out.caret, TextPosition::new(child, 3 + out.inserted.len()));
}

#[test]
fn paste_outside_editable_is_refused() {
    let (mut doc, node) = basic_doc();
    let mut sel = DocumentSelectionState::new();
    sel.select_word_at(&doc, TextPosition::new(node, 0));
    let before = doc.text(node).unwrap().text.clone();
    assert_eq!(
        paste_text_into(&mut doc, &mut sel, "không được dán"),
        Err(PasteError::NotEditable)
    );
    assert_eq!(doc.text(node).unwrap().text, before);
    // No caret at all -> refused too.
    let mut sel2 = DocumentSelectionState::new();
    assert_eq!(paste_text_into(&mut doc, &mut sel2, "x"), Err(PasteError::NotEditable));

    // Through ClipboardService the error maps to ClipboardError::NotEditable.
    let mut clip = ClipboardService::new(MemoryClipboard::with_text("x"));
    let err = clip.user_paste_into(&mut doc, &mut sel, 100).unwrap_err();
    assert_eq!(err, ClipboardError::NotEditable);
}

#[test]
fn select_all_and_cut_everything_in_textarea() {
    let (mut doc, _host, child) = textarea_doc();
    let mut ctl = SelectionController::new();
    ctl.sel.set_caret(TextPosition::new(child, 2));
    let range = ctl.select_all(&doc).expect("select all");
    assert_eq!(range.start, TextPosition::new(child, 0));
    assert_eq!(range.end, TextPosition::new(child, 22));
    assert_eq!(ctl.sel.selected_text(&doc), "Xin chào thế giới");
    let mut clip = ClipboardService::new(MemoryClipboard::new());
    let out = ctl.run_action(ToolbarAction::SelectAll, &mut doc, &mut clip, 100).unwrap();
    assert!(matches!(out, ToolbarOutcome::SelectedAll(true)));
    let out = ctl.run_action(ToolbarAction::Cut, &mut doc, &mut clip, 200).unwrap();
    assert!(matches!(out, ToolbarOutcome::Cut(Some(ref t)) if t == "Xin chào thế giới"));
    assert_eq!(doc.text(child).unwrap().text, "");
    assert_eq!(ctl.sel.caret(), Some(TextPosition::new(child, 0)));
    assert_eq!(clip.provider().peek(), Some("Xin chào thế giới"));
    // Select all on an empty textarea selects nothing.
    assert!(ctl.select_all(&doc).is_none());
}

#[test]
fn select_all_document_skips_user_select_none_and_covers_multiple_nodes() {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let p1 = doc.add_element(Some(body), 0, ElementData::new("p"));
    doc.add_text(
        Some(p1),
        0,
        TextData::single_line("Đoạn một", Rect::new(40.0, 100.0, 160.0, 40.0), 20.0),
    );
    let hidden = doc.add_element(Some(body), 0, ElementData::new("div").non_selectable());
    doc.add_text(
        Some(hidden),
        0,
        TextData::single_line("bí mật", Rect::new(40.0, 160.0, 120.0, 40.0), 20.0),
    );
    let p2 = doc.add_element(Some(body), 0, ElementData::new("p"));
    doc.add_text(
        Some(p2),
        0,
        TextData::single_line("Đoạn hai", Rect::new(40.0, 220.0, 160.0, 40.0), 20.0),
    );
    let mut sel = DocumentSelectionState::new();
    let range = sel.select_all(&doc).expect("select all");
    assert_eq!(sel.selected_text(&doc), "Đoạn một\nĐoạn hai");
    let v = vp();
    let rects = sel.highlight_rects(&doc, &v);
    // Two nodes with one line each -> two highlight boxes, none for "bí mật".
    assert_eq!(rects.len(), 2);
    assert!(rects.iter().all(|r| r.node != 3));
    let _ = range;
}

// ---------------------------------------------------------------------------
// 10. Clipboard service security, sanitisation and OS store format
// ---------------------------------------------------------------------------

#[test]
fn script_cannot_touch_clipboard_without_user_grant() {
    let mut svc = ClipboardService::new(MemoryClipboard::with_text("bí mật"));
    // Page script with no grant: denied.
    assert_eq!(svc.script_read_text(None, 1000), Err(ClipboardError::Denied));
    // Forged grant token: denied.
    let forged = PasteGrant { token: 999, issued_ms: 0, expires_ms: 100_000 };
    assert_eq!(svc.script_read_text(Some(forged), 1000), Err(ClipboardError::Denied));
    // Page cannot write either.
    assert_eq!(svc.script_write_text("hack"), Err(ClipboardError::Denied));
    assert_eq!(svc.provider().peek(), Some("bí mật"));

    // User issues a grant from a paste gesture: one successful read, then consumed.
    let grant = svc.issue_paste_grant(2000);
    assert_eq!(grant.expires_ms, 2000 + PASTE_GRANT_TTL_MS);
    assert_eq!(svc.script_read_text(Some(grant), 2100), Ok("bí mật".to_string()));
    assert_eq!(svc.script_read_text(Some(grant), 2200), Err(ClipboardError::Denied));

    // Expired grant is rejected.
    let g2 = svc.issue_paste_grant(3000);
    assert_eq!(
        svc.script_read_text(Some(g2), 3000 + PASTE_GRANT_TTL_MS + 1),
        Err(ClipboardError::Denied)
    );

    // User paste works without any grant.
    assert_eq!(svc.user_paste_text(4000).as_deref(), Some("bí mật"));

    // Empty clipboard read via a valid grant -> Empty.
    let mut svc2 = ClipboardService::new(MemoryClipboard::new());
    let g = svc2.issue_paste_grant(10);
    assert_eq!(svc2.script_read_text(Some(g), 20), Err(ClipboardError::Empty));
}

#[test]
fn sanitize_paste_rules_preserve_vietnamese() {
    // Multi-line keeps newlines, normalises CRLF/CR, strips controls/ZWSP.
    assert_eq!(sanitize_paste("Dòng 1\r\nDòng 2\rDòng 3", true), "Dòng 1\nDòng 2\nDòng 3");
    assert_eq!(sanitize_paste("a\tb\u{0000}\u{200B}\u{FEFF}c", true), "a bc");
    assert_eq!(sanitize_paste("Tiếng Việt có dấu: ạ ư đ ễ ộ", true), "Tiếng Việt có dấu: ạ ư đ ễ ộ");
    // Single-line turns line breaks and tabs into spaces and trims.
    assert_eq!(sanitize_paste("  Xin chào\r\nthế giới\t!  ", false), "Xin chào thế giới !");
    assert_eq!(sanitize_paste("một\ndòng", false), "một dòng");
}

#[test]
fn user_copy_truncates_on_utf8_boundary_and_rejects_empty() {
    let mut svc = ClipboardService::new(MemoryClipboard::new());
    assert_eq!(svc.user_copy(""), Err(ClipboardError::Empty));
    let big = "ạ".repeat(200_000); // 600 000 bytes, 3 bytes per char
    let n = svc.user_copy(&big).unwrap();
    assert_eq!(n, CLIPBOARD_TEXT_MAX / 3 * 3);
    assert!(n <= CLIPBOARD_TEXT_MAX);
    let stored = svc.provider().peek().unwrap();
    assert_eq!(stored.len(), n);
    assert!(stored.chars().all(|c| c == 'ạ'));
    assert_eq!(truncate_utf8("aệ", 2), "a");
}

#[test]
fn memory_clipboard_provider_roundtrip() {
    let mut m = MemoryClipboard::new();
    assert!(!m.has_text());
    assert_eq!(m.read_text(), None);
    assert_eq!(m.write_text(""), Err(ClipboardError::Empty));
    m.write_text("Xin chào").unwrap();
    assert!(m.has_text());
    assert_eq!(m.read_text().as_deref(), Some("Xin chào"));
    assert_eq!(m.peek(), Some("Xin chào"));
    // Writes are capped at CLIPBOARD_TEXT_MAX.
    let huge = "x".repeat(CLIPBOARD_TEXT_MAX + 100);
    m.write_text(&huge).unwrap();
    assert_eq!(m.read_text().unwrap().len(), CLIPBOARD_TEXT_MAX);
}

#[test]
fn context_action_stack_dismiss_and_scroll_clears_state() {
    let (doc, _node) = basic_doc();
    let mut v = vp();
    let mut ctl = SelectionController::new();
    // Select, then scroll -> toolbar hidden, then dismissed.
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(200.0, 330.0), 0);
    ctl.on_scroll(&mut v, 0.0, 10.0, 300);
    assert!(!ctl.toolbar_visible(&doc, 300));
    ctl.dismiss();
    assert!(!ctl.sel.has_selection(&doc));
    assert!(ctl.context.is_none());
    assert!(ctl.gesture.is_idle());
    // Touch Cancel during a handle drag ends the drag cleanly.
    let _ = long_press_and_release(&mut ctl, &doc, &mut v, scr(200.0, 330.0), 1000);
    let (_sh, eh) = ctl.sel.handles(&doc, &v, &HandleSpec::default()).unwrap();
    ctl.on_touch(&doc, &mut v, TouchInput::down(eh.center, 2000));
    assert!(ctl.sel.dragging_active);
    let out = ctl.on_touch(&doc, &mut v, TouchInput::cancel(eh.center, 2050));
    assert!(out.iter().any(|o| matches!(o, GestureOutput::SelectionChanged { .. })));
    assert!(!ctl.sel.dragging_active);
    assert!(ctl.gesture.is_idle());
}
