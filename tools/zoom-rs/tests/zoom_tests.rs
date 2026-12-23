//! Integration tests for `nova-zoom`:
//! 1. pinch at the bottom-right corner keeps content under the fingers
//! 2. pinch while selecting cancels the long-press timer (no Copy/Paste menu)
//! 3. double-tap 1.0x -> 2.0x, double-tap again -> 1.0x
//! 4. selection + handle drag at 200 % highlights the exact text line
//! 5. rotation at 150 % re-clamps without black gaps / out-of-bounds scroll
//! plus panning, elastic overscroll, rubber-band spring back, tile
//! invalidation debounce, page-zoom controls, per-domain memory, meta
//! viewport / Force Enable Zoom and coordinate-space equivalence.

use nova_selection::*;
use nova_zoom::*;

const OFF_Y: f32 = 228.0;

fn content() -> Rect {
    Rect::new(0.0, OFF_Y, 1080.0, 1812.0)
}

fn approx(a: f32, b: f32) -> bool {
    (a - b).abs() < 0.05
}

fn approx_f(a: f32, b: f32, tol: f32) -> bool {
    (a - b).abs() <= tol
}

fn approx_point(p: Point, x: f32, y: f32) -> bool {
    approx(p.x, x) && approx(p.y, y)
}

fn approx_point_val(a: Point, b: Point) -> bool {
    approx(a.x, b.x) && approx(a.y, b.y)
}

fn approx_rect(r: Rect, x: f32, y: f32, w: f32, h: f32) -> bool {
    approx(r.x, x) && approx(r.y, y) && approx(r.w, w) && approx(r.h, h)
}

fn approx_rect_val(a: Rect, b: Rect) -> bool {
    approx(a.x, b.x) && approx(a.y, b.y) && approx(a.w, b.w) && approx(a.h, b.h)
}

/// Basic page: "Xin chào thế giới" at doc (60, 300), 30 px/char, 60 px lines.
fn single_line_doc() -> (Document, NodeId) {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let node = doc.add_text(
        Some(body),
        0,
        TextData::wrapped("Xin chào thế giới", Point::new(60.0, 300.0), 900.0, 60.0, 30.0),
    );
    (doc, node)
}

fn basic_doc() -> (Document, NodeId) {
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    let node = doc.add_text(
        Some(body),
        0,
        TextData::wrapped(
            "Xin chào thế giới Việt Nam",
            Point::new(40.0, 300.0),
            900.0,
            60.0,
            30.0,
        ),
    );
    (doc, node)
}

fn state_changes(out: &[ZoomOutput]) -> Vec<ZoomState> {
    out.iter()
        .filter_map(|o| match o {
            ZoomOutput::StateChanged(s) => Some(*s),
            _ => None,
        })
        .collect()
}

fn reraster_requests(out: &[ZoomOutput]) -> Vec<RerasterRequest> {
    out.iter()
        .filter_map(|o| match o {
            ZoomOutput::Reraster(r) => Some(r.clone()),
            _ => None,
        })
        .collect()
}

fn tap(
    ctl: &mut ZoomController,
    sel: &mut SelectionController,
    doc: &Document,
    pointer: u32,
    p: Point,
    down_t: u64,
    up_t: u64,
) -> Vec<ZoomOutput> {
    let mut out = ctl.on_touch(sel, doc, ZoomTouch::down(pointer, p, down_t));
    out.extend(ctl.on_touch(sel, doc, ZoomTouch::up(pointer, p, up_t)));
    out
}

// ===========================================================================
// 1. Pinch-to-Zoom: focal point anchoring at the bottom-right corner
// ===========================================================================

#[test]
fn pinch_two_fingers_at_bottom_right_keeps_content_under_fingers() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    ctl.zoom.scroll = Point::new(1000.0, 3000.0);

    // Focal midpoint near the bottom-right of the content window.
    let focal = Point::new(1000.0, 1980.0);
    let before_doc = ctl.zoom.screen_to_doc(focal);
    // layout focal = (1000, 1980 - 228 = 1752); doc = scroll + layout
    assert!(approx_point(before_doc, 2000.0, 4752.0), "before={:?}", before_doc);

    // id_0 lands, then id_1 -> Pinching + SelectionCancelled.
    let out0 = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(950.0, 1980.0), 0));
    assert_eq!(state_changes(&out0), vec![ZoomState::OneFingerDrag]);
    let out1 = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(1050.0, 1980.0), 10));
    assert_eq!(state_changes(&out1), vec![ZoomState::Pinching]);
    assert!(out1.iter().any(|o| matches!(o, ZoomOutput::SelectionCancelled)));
    assert_eq!(ctl.gesture.tracked_pointer_ids(), vec![0, 1]);
    assert_eq!(ctl.state(), ZoomState::Pinching);

    // Spread fingers to double the distance around the same midpoint.
    let mv0 = ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(900.0, 1980.0), 30));
    let mv1 = ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(1100.0, 1980.0), 40));
    assert!(mv0.iter().any(|o| matches!(o, ZoomOutput::ZoomChanged { .. })));
    assert!(mv1.iter().any(|o| matches!(o, ZoomOutput::ZoomChanged { focal_layout: Some(f), .. } if approx_point(*f, 1000.0, 1752.0))));

    assert!(approx(ctl.zoom.visual_scale, 2.0), "scale={}", ctl.zoom.visual_scale);
    // new_scroll = doc_focal - focal_layout / new_scale
    assert!(approx_point(ctl.zoom.scroll, 1500.0, 3876.0), "scroll={:?}", ctl.zoom.scroll);

    // The document point under the midpoint did not move.
    let after_doc = ctl.zoom.screen_to_doc(focal);
    assert!(approx_point_val(after_doc, before_doc), "after={:?}", after_doc);
    // Document pixels per screen pixel halved: 1 screen px now covers 0.5 doc
    // CSS px (scale 2 => 30 px chars on screen become 60 px).
    assert!(approx(ctl.zoom.total_scale(), 2.0));
    assert!(approx_point_val(
        ctl.zoom.doc_to_screen(Point::new(2000.0, 4752.0)),
        focal
    ));

    // Extra (third) finger is ignored for pinch math.
    let out2 = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(2, Point::new(300.0, 400.0), 45));
    assert!(out2.is_empty());
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(2, Point::new(200.0, 300.0), 46));
    assert!(approx(ctl.zoom.visual_scale, 2.0));

    // Release: SettlingZoom, no overshoot -> stays at 2.0, tile re-raster at
    // release + 120 ms, then Idle.
    let up = ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(900.0, 1980.0), 100));
    assert!(state_changes(&up).contains(&ZoomState::SettlingZoom));
    assert!(up.iter().any(|o| matches!(o, ZoomOutput::SettleStarted { reraster_at_ms: 220, target } if approx(target.scale, 2.0))));
    assert_eq!(ctl.state(), ZoomState::SettlingZoom);

    let mid = ctl.on_tick(&mut sel, &doc, 160);
    assert!(reraster_requests(&mid).is_empty());
    assert_eq!(ctl.state(), ZoomState::SettlingZoom);

    let done = ctl.on_tick(&mut sel, &doc, 220);
    assert_eq!(state_changes(&done), vec![ZoomState::Idle]);
    assert!(done.iter().any(|o| matches!(o, ZoomOutput::ZoomSettled { reraster: false })));
    let reqs = reraster_requests(&done);
    assert_eq!(reqs.len(), 1);
    let req = &reqs[0];
    assert_eq!(req.generation, 1);
    assert_eq!(req.reason, RerasterReason::ZoomSettled);
    assert!(approx(req.scale, 2.0));
    assert!(approx_rect_val(req.doc_rect, ctl.zoom.visible_doc_rect()));
    assert!(req.covers_visible());
    assert!(!req.tiles.is_empty());

    // Still anchored after settling.
    assert!(approx(ctl.zoom.visual_scale, 2.0));
    assert!(approx_point(ctl.zoom.scroll, 1500.0, 3876.0));
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), before_doc));
}

/// The content under the fingers must stay anchored; this test uses a pinch
/// near the very bottom-right corner while scrolled to the bottom edge.
#[test]
fn pinch_at_bottom_right_edge_when_scrolled_to_end_stays_anchored() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    // Bottom-right corner of the scroll range at 1x.
    let mut z = ViewportZoom::new(content(), Size::new(4000.0, 8000.0));
    let max = z.max_scroll();
    assert!(approx_point(max, 2920.0, 6188.0));
    z.scroll = max;
    let focal = Point::new(1060.0, 2020.0);
    let before = z.screen_to_doc(focal);
    // layout focal = (1060, 1792) -> doc = (3980, 7980)
    assert!(approx_point(before, 3980.0, 7980.0), "before={:?}", before);

    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    ctl.zoom = z;
    let p0 = Point::new(1010.0, 2020.0);
    let p1 = Point::new(1110.0, 2020.0); // p1 outside content is fine for raw math
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, p0, 0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, p1, 10));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(960.0, 2020.0), 20));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(1160.0, 2020.0), 30));
    assert!(approx(ctl.zoom.visual_scale, 2.0));
    // bottom-right content point still under the midpoint
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), before));
    assert!(approx(ctl.zoom.scroll.x, 3450.0));
    assert!(approx(ctl.zoom.scroll.y, 7084.0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(960.0, 2020.0), 100));
    let _ = ctl.on_tick(&mut sel, &doc, 220);
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), before));
}

// ===========================================================================
// 2. Pinch while selecting cancels long-press, no Copy/Paste menu
// ===========================================================================

#[test]
fn pinch_while_selecting_cancels_long_press_without_copy_paste_menu() {
    let (doc, _node) = basic_doc();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(2000.0, 4000.0));
    let p = Point::new(200.0, 558.0); // "chào" on screen at 1x

    // First finger down arms the selection long-press timer (1000 + 420).
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, p, 1000));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::StateChanged(ZoomState::OneFingerDrag))));
    assert_eq!(sel.gesture.pending_deadline(), Some(1420));
    assert!(!sel.sel.has_selection(&doc));

    // Before the deadline nothing is selected.
    let _ = ctl.on_tick(&mut sel, &doc, 1300);
    assert!(!sel.sel.has_selection(&doc));

    // Second finger lands before 1420 -> Pinching, long-press timer cancelled.
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(340.0, 558.0), 1350));
    assert!(state_changes(&out).contains(&ZoomState::Pinching));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::SelectionCancelled)));
    assert_eq!(ctl.state(), ZoomState::Pinching);
    assert_eq!(sel.gesture.pending_deadline(), None);
    assert!(sel.gesture.is_idle());
    assert!(!sel.gesture.is_pressing());

    // Drive ticks past the original deadline: no selection, no context menu,
    // no toolbar, no haptic.
    let out = ctl.on_tick(&mut sel, &doc, 1500);
    assert!(!out.iter().any(|o| matches!(o, ZoomOutput::Reraster(_))));
    assert!(!sel.sel.has_selection(&doc));
    assert!(sel.context.is_none());
    let vp = ctl.effective_viewport();
    assert!(!sel.toolbar_visible(&doc, 1600));
    let overlay = sel.overlay(&doc, &vp, true, 1600);
    assert!(overlay.highlights.is_empty());
    assert!(overlay.toolbar.is_none());
    assert!(overlay.handles.is_none());

    // A pinch still works and produces zoom (not a selection).
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(160.0, 558.0), 1560));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(380.0, 558.0), 1570));
    assert!(ctl.zoom.visual_scale > 1.0, "scale={}", ctl.zoom.visual_scale);

    // Release and settle: still no menu / selection.
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(160.0, 558.0), 1600));
    let _ = ctl.on_tick(&mut sel, &doc, 1800);
    assert!(sel.context.is_none());
    assert!(!sel.sel.has_selection(&doc));
    assert!(sel.gesture.is_idle());
    let vp = ctl.effective_viewport();
    let overlay = sel.overlay(&doc, &vp, true, 1800);
    assert!(overlay.highlights.is_empty());
    assert!(overlay.toolbar.is_none());
}

#[test]
fn pinch_during_handle_drag_cancels_drag_without_menu() {
    let (doc, _node) = basic_doc();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(2000.0, 4000.0));
    let p = Point::new(200.0, 558.0);

    // Long-press select "chào" through the zoom controller.
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, p, 1000));
    let _ = ctl.on_tick(&mut sel, &doc, 1420);
    assert_eq!(sel.sel.selected_text(&doc), "chào");
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, p, 1450));
    assert!(sel.toolbar_visible(&doc, 1500));

    // Start dragging the End handle.
    let vp = ctl.effective_viewport();
    let (_sh, eh) = sel.sel.handles(&doc, &vp, &HandleSpec::default()).expect("handles");
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, eh.center, 2000));
    assert!(sel.gesture.is_dragging_handle());
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(eh.center.x + 60.0, eh.center.y), 2020));
    assert_eq!(sel.sel.dragging_handle(), Some(HandleKind::End));

    // Second finger lands mid-drag -> pinch starts, handle drag cancelled.
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(2, Point::new(600.0, 900.0), 2040));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::SelectionCancelled)));
    assert_eq!(ctl.state(), ZoomState::Pinching);
    assert!(!sel.gesture.is_dragging_handle());
    assert!(!sel.gesture.is_dragging());
    assert_eq!(sel.sel.dragging_handle(), None);
    assert!(sel.context.is_none());

    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(1, Point::new(eh.center.x + 60.0, eh.center.y), 2060));
    let _ = ctl.on_tick(&mut sel, &doc, 2200);
    assert!(sel.context.is_none());
    let vp = ctl.effective_viewport();
    assert!(sel.overlay(&doc, &vp, true, 2300).toolbar.is_some()); // existing selection kept, toolbar back after settle
}

// ===========================================================================
// 3. Double-Tap to Zoom
// ===========================================================================

#[test]
fn double_tap_zooms_to_2x_and_tap_again_returns_to_1x() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    let focal = Point::new(500.0, 800.0);
    let doc_before = ctl.zoom.screen_to_doc(focal);
    // layout focal = (500, 572)
    assert!(approx_point(doc_before, 500.0, 572.0));

    // Single tap does not zoom.
    let out = tap(&mut ctl, &mut sel, &doc, 1, focal, 500, 550);
    assert!(!out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { .. })));
    let _ = ctl.on_tick(&mut sel, &doc, 650);
    assert!(approx(ctl.zoom.visual_scale, 1.0));
    assert_eq!(ctl.state(), ZoomState::Idle);

    // Tap 1: down 1000 / up 1050. Tap 2: down 1150 / up 1200 (150 ms apart).
    let _ = tap(&mut ctl, &mut sel, &doc, 1, focal, 1000, 1050);
    assert!(approx(ctl.zoom.visual_scale, 1.0));
    let mut out = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, focal, 1150));
    out.extend(ctl.on_touch(&mut sel, &doc, ZoomTouch::up(1, focal, 1200)));
    let changes = state_changes(&out);
    assert!(changes.contains(&ZoomState::OneFingerDrag));
    assert!(changes.contains(&ZoomState::DoubleTapAnimating), "changes={:?}", changes);
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { target_scale, screen } if approx(*target_scale, 2.0) && approx_point(*screen, 500.0, 800.0))));
    assert_eq!(ctl.state(), ZoomState::DoubleTapAnimating);

    // Halfway through the 220 ms ease-out animation (start 1200).
    let mid = ctl.on_tick(&mut sel, &doc, 1310);
    assert!(mid.iter().any(|o| matches!(o, ZoomOutput::ZoomChanged { .. })));
    let s_mid = ctl.zoom.visual_scale;
    assert!(s_mid > 1.5 && s_mid < 2.0, "s_mid={}", s_mid);
    assert!(approx_f(s_mid, 1.0 + (2.0 - 1.0) * ease_out_cubic(0.5), 0.02));
    // Focal point stays anchored throughout the animation.
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), doc_before));

    // Animation end at 1420: visual scale exactly 2.0, scroll anchored.
    let end = ctl.on_tick(&mut sel, &doc, 1420);
    assert!(approx(ctl.zoom.visual_scale, 2.0), "scale={}", ctl.zoom.visual_scale);
    assert_eq!(state_changes(&end), vec![ZoomState::Idle]);
    assert!(end.iter().any(|o| matches!(o, ZoomOutput::ZoomSettled { reraster: true })));
    assert!(reraster_requests(&end).is_empty());
    // scroll = doc_focal - focal/2 = (250, 286)
    assert!(approx_point(ctl.zoom.scroll, 250.0, 286.0), "scroll={:?}", ctl.zoom.scroll);
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), doc_before));

    // Tile re-raster is requested 120 ms after the animation stops.
    let tick_early = ctl.on_tick(&mut sel, &doc, 1539);
    assert!(reraster_requests(&tick_early).is_empty());
    let done = ctl.on_tick(&mut sel, &doc, 1540);
    let reqs = reraster_requests(&done);
    assert_eq!(reqs.len(), 1);
    assert_eq!(reqs[0].reason, RerasterReason::DoubleTapSettled);
    assert!(approx(reqs[0].scale, 2.0));
    assert!(reqs[0].covers_visible());

    // Double-tap again while > 1.2x -> animate back to 1.0x.
    let _ = tap(&mut ctl, &mut sel, &doc, 2, focal, 2000, 2050);
    let mut out = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(2, focal, 2150));
    out.extend(ctl.on_touch(&mut sel, &doc, ZoomTouch::up(2, focal, 2200)));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { target_scale, .. } if approx(*target_scale, 1.0))));
    assert_eq!(ctl.state(), ZoomState::DoubleTapAnimating);
    let end2 = ctl.on_tick(&mut sel, &doc, 2420);
    assert!(approx(ctl.zoom.visual_scale, 1.0), "scale={}", ctl.zoom.visual_scale);
    assert!(approx_point(ctl.zoom.scroll, 0.0, 0.0));
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), doc_before));
    assert_eq!(state_changes(&end2), vec![ZoomState::Idle]);
    let done2 = ctl.on_tick(&mut sel, &doc, 2540);
    let reqs2 = reraster_requests(&done2);
    assert_eq!(reqs2.len(), 1);
    assert!(approx(reqs2[0].scale, 1.0));
    assert_eq!(reqs2[0].generation, 2);

    // Taps too far apart (> 300 ms) do not zoom.
    let _ = tap(&mut ctl, &mut sel, &doc, 3, focal, 3000, 3000 + 50);
    let out = tap(&mut ctl, &mut sel, &doc, 3, focal, 3400, 3450);
    assert!(!out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { .. })));
    assert!(approx(ctl.zoom.visual_scale, 1.0));
    let _ = ctl.on_tick(&mut sel, &doc, 4000);

    // Taps too far apart in space (> double_tap_slop) do not zoom.
    let _ = tap(&mut ctl, &mut sel, &doc, 4, focal, 5000, 5050);
    let out = tap(&mut ctl, &mut sel, &doc, 4, Point::new(focal.x + 30.0, focal.y), 5150, 5200);
    assert!(!out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { .. })));
    assert!(approx(ctl.zoom.visual_scale, 1.0));
}

#[test]
fn double_tap_detector_boundaries_and_veto() {
    let mut det = DoubleTapDetector::new(DOUBLE_TAP_MS, DOUBLE_TAP_SLOP);
    let p = Point::new(100.0, 100.0);
    // First tap is stored, not returned.
    assert_eq!(det.on_tap(p, 1000, true), None);
    assert_eq!(det.last_tap(), Some((p, 1000)));
    // Exactly 300 ms later, 0 px away -> double-tap.
    assert_eq!(det.on_tap(Point::new(100.0 + DOUBLE_TAP_SLOP, 100.0), 1300, true), Some(Point::new(124.0, 100.0)));
    assert_eq!(det.last_tap(), None); // consumed
    // 301 ms -> too late.
    assert_eq!(det.on_tap(p, 2000, true), None);
    assert_eq!(det.on_tap(p, 2301, true), None);
    assert_eq!(det.last_tap(), Some((p, 2301)));
    // Vetoed tap clears the pending tap (tap on link / button / selection).
    assert_eq!(det.on_tap(p, 2400, false), None);
    assert_eq!(det.last_tap(), None);
    assert_eq!(det.on_tap(p, 2450, true), None);
    assert_eq!(det.last_tap(), Some((p, 2450)));
}

#[test]
fn double_tap_is_vetoed_on_controls_and_while_selecting() {
    // Direct gesture: tap_allowed = false never produces a double-tap.
    let mut g = ZoomGesture::new();
    let mut z = ViewportZoom::new(content(), Size::new(4000.0, 8000.0));
    let p = Point::new(500.0, 800.0);
    for (down_t, up_t) in [(1000u64, 1050u64), (1150, 1200)] {
        let _ = g.on_touch(&mut z, ZoomTouch::down(0, p, down_t), TouchContext::no_tap());
        let out = g.on_touch(&mut z, ZoomTouch::up(0, p, up_t), TouchContext::no_tap());
        assert!(!out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { .. })));
    }
    assert_eq!(g.state(), ZoomState::Idle);
    assert!(approx(z.visual_scale, 1.0));

    // Controller: an editable <input> vetoes double-tap; empty content allows it.
    let mut doc = Document::new();
    let body = doc.add_element(None, 0, ElementData::new("body"));
    doc.add_element(
        Some(body),
        0,
        ElementData::input(Rect::new(100.0, 100.0, 400.0, 80.0)),
    );
    let sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    assert!(!ctl.tap_allows_double_tap(&sel, &doc, Point::new(200.0, 100.0 + OFF_Y + 20.0)));
    assert!(ctl.tap_allows_double_tap(&sel, &doc, Point::new(800.0, 1600.0)));

    // Selecting mode: with an active text selection, double-tap must not zoom.
    let (text_doc, _node) = basic_doc();
    let mut sel2 = SelectionController::new();
    let p_word = Point::new(200.0, 558.0);
    ctl.on_touch(&mut sel2, &text_doc, ZoomTouch::down(0, p_word, 1000));
    let _ = ctl.on_tick(&mut sel2, &text_doc, 1420);
    ctl.on_touch(&mut sel2, &text_doc, ZoomTouch::up(0, p_word, 1450));
    assert!(sel2.sel.has_selection(&text_doc));
    let empty_spot = Point::new(800.0, 1600.0);
    assert!(!ctl.tap_allows_double_tap(&sel2, &text_doc, empty_spot));
    let _ = tap(&mut ctl, &mut sel2, &text_doc, 5, empty_spot, 2000, 2050);
    let out = tap(&mut ctl, &mut sel2, &text_doc, 5, empty_spot, 2150, 2200);
    assert!(!out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { .. })));
    assert!(approx(ctl.zoom.visual_scale, 1.0));
}

#[test]
fn double_tap_fit_width_helper() {
    let limits = ZoomLimits::default();
    let z = ViewportZoom::new(content(), Size::new(1600.0, 3000.0));
    // 1080 px layout width; a 540 px paragraph fills it at visual scale 2.
    assert!(approx(z.fit_width_visual_scale(540.0, &limits), 2.0));
    // Very narrow paragraph clamps to max_scale.
    assert!(approx(z.fit_width_visual_scale(100.0, &limits), 4.0));
    // Wide paragraph clamps to min_scale.
    assert!(approx(z.fit_width_visual_scale(5000.0, &limits), 0.5));
    // With page_zoom 1.5, visual scale is relative to page zoom.
    let z15 = ViewportZoom::new(content(), Size::new(1600.0, 3000.0)).with_page_zoom(1.5);
    // layout_w 1080 / (360 * 1.5) = 2.0
    assert!(approx(z15.fit_width_visual_scale(360.0, &limits), 2.0));
}

// ===========================================================================
// 4. Selection at 200 %: long-press + handle drag highlights exact line
// ===========================================================================

#[test]
fn selection_at_200_percent_long_press_and_handle_drag_highlights_exact_line() {
    let (doc, node) = single_line_doc();
    let zoom = ViewportZoom::new(content(), Size::new(1600.0, 3000.0))
        .with_visual_scale(2.0)
        .with_scroll(40.0, 200.0);
    let mut vp = zoom.effective_viewport();
    assert!(approx(vp.page_scale, 2.0));

    let mut sel = SelectionController::new();

    // Long-press on "chào": doc center (255, 330) -> screen (430, 488).
    let press = zoom.doc_to_screen(Point::new(255.0, 330.0));
    assert!(approx_point(press, 430.0, 488.0), "press={:?}", press);
    sel.on_touch(&doc, &mut vp, TouchInput::down(press, 1000));
    let out = sel.on_tick(&doc, &mut vp, 1420);
    assert!(out.iter().any(|o| matches!(o, GestureOutput::Haptic { .. })));
    assert_eq!(sel.sel.selected_text(&doc), "chào");
    let out = sel.on_touch(&doc, &mut vp, TouchInput::up(press, 1450));
    assert!(out.iter().any(|o| matches!(o, GestureOutput::SelectionChanged { toolbar_visible: true })));
    assert!(sel.toolbar_visible(&doc, 1460));

    // Highlight must be the line fragment transformed by the 200 % viewport:
    // doc (180, 300, 120, 60) -> screen (280, 428, 240, 120).
    let expected_doc = Rect::new(180.0, 300.0, 120.0, 60.0);
    let expected_screen = Rect::new(280.0, 428.0, 240.0, 120.0);
    assert!(approx_rect_val(zoom.doc_to_screen_rect(expected_doc), expected_screen));
    let overlay = sel.overlay(&doc, &vp, false, 1460);
    assert_eq!(overlay.highlights.len(), 1);
    let hl = overlay.highlights[0];
    assert_eq!(hl.node, node);
    assert_eq!(hl.line, 0);
    assert!(approx_rect_val(hl.doc_rect, expected_doc), "doc_rect={:?}", hl.doc_rect);
    assert!(approx_rect_val(hl.rect, expected_screen), "rect={:?}", hl.rect);
    // Sanity: 100 % mapping differs (zoom is really applied everywhere).
    let vp100 = ViewportZoom::new(content(), Size::new(1600.0, 3000.0)).effective_viewport();
    assert!(!approx_rect_val(hl.rect, vp100.doc_to_screen_rect(expected_doc)));

    let (sh, eh) = overlay.handles.expect("handles");
    assert_eq!(sh.kind, HandleKind::Start);
    assert_eq!(eh.kind, HandleKind::End);
    assert!(approx_point(sh.anchor, 280.0, 548.0));
    assert!(approx_point(eh.anchor, 520.0, 548.0));
    // Knobs sit below the (zoomed) text line, still inside the content rect.
    assert!(approx_point(eh.center, 520.0, 588.0));
    assert!(vp.content.contains_inclusive(sh.center));
    assert!(vp.content.contains_inclusive(eh.center));

    // Grab the End handle and drag it to the end of the line (char 17).
    let out = sel.on_touch(&doc, &mut vp, TouchInput::down(eh.center, 2000));
    assert_eq!(out, vec![GestureOutput::SelectionChanged { toolbar_visible: false }]);
    assert!(sel.gesture.is_dragging_handle());
    assert_eq!(sel.sel.dragging_handle(), Some(HandleKind::End));
    assert!(!sel.toolbar_visible(&doc, 2010));

    let target_doc_x = 60.0 + 17.0 * 30.0; // 570
    let target_screen = zoom.doc_to_screen(Point::new(target_doc_x, 330.0));
    assert!(approx_point(target_screen, 1060.0, 488.0), "target={:?}", target_screen);
    let out = sel.on_touch(&doc, &mut vp, TouchInput::mv(target_screen, 2020));
    assert!(out.iter().any(|o| matches!(o, GestureOutput::SelectionChanged { toolbar_visible: false })));
    assert_eq!(sel.sel.selected_text(&doc), "chào thế giới");

    // The extended highlight matches the exact line span at 200 %:
    // doc (180, 300, 390, 60) -> screen (280, 428, 780, 120).
    let expected_doc2 = Rect::new(180.0, 300.0, 390.0, 60.0);
    let expected_screen2 = Rect::new(280.0, 428.0, 780.0, 120.0);
    let overlay = sel.overlay(&doc, &vp, false, 2030);
    assert_eq!(overlay.highlights.len(), 1);
    let hl2 = overlay.highlights[0];
    assert!(approx_rect_val(hl2.doc_rect, expected_doc2), "doc_rect={:?}", hl2.doc_rect);
    assert!(approx_rect_val(hl2.rect, expected_screen2), "rect={:?}", hl2.rect);
    assert!(approx_rect_val(hl2.rect, zoom.doc_to_screen_rect(expected_doc2)));
    // Character width in screen px = 30 * 2 = 60; line height = 60 * 2 = 120.
    assert!(approx(hl2.rect.h, 60.0 * 2.0));
    let (sh2, eh2) = overlay.handles.expect("handles");
    assert!(approx_point(sh2.anchor, 280.0, 548.0));
    assert!(approx_point(eh2.anchor, 1060.0, 548.0));
    assert!(approx_point(eh2.center, 1060.0, 588.0));

    // Release: toolbar returns and is placed in zoomed screen coordinates,
    // fully inside the content window.
    let out = sel.on_touch(&doc, &mut vp, TouchInput::up(target_screen, 2060));
    assert!(out.iter().any(|o| matches!(o, GestureOutput::DragEnded)));
    assert!(out.iter().any(|o| matches!(o, GestureOutput::SelectionChanged { toolbar_visible: true })));
    assert!(sel.toolbar_visible(&doc, 2200));
    let overlay = sel.overlay(&doc, &vp, false, 2200);
    let tb = overlay.toolbar.expect("toolbar");
    assert!(overlay.toolbar_actions.copy && overlay.toolbar_actions.select_all);
    assert!(overlay.toolbar_actions.count() >= 2);
    assert!(tb.rect.x >= vp.content.x - 0.01 && tb.rect.right() <= vp.content.right() + 0.01);
    assert!(tb.rect.y >= vp.content.y - 0.01 && tb.rect.bottom() <= vp.content.bottom() + 0.01);
    // Toolbar sits above the selection bbox (y=428) at screen scale.
    assert!(tb.rect.bottom() <= expected_screen2.y + 0.01);
    // Hit-testing the toolbar button works in screen space as well.
    let list = overlay.toolbar_actions.list();
    assert!(!list.is_empty());
    let spec = OverlayParams::default().toolbar;
    let first_btn = Point::new(tb.rect.x + spec.pad_x + spec.item_w * 0.5, tb.rect.y + tb.rect.h * 0.5);
    let hit = sel.hit_toolbar(&doc, &vp, false, 2200, first_btn);
    assert_eq!(hit, Some(list[0]));
}

// ===========================================================================
// 5. Rotation at 150 %: re-clamp, no black gaps, no out-of-bounds scroll
// ===========================================================================

#[test]
fn rotation_at_150_percent_reclamps_without_gaps_or_out_of_bounds() {
    let limits = ZoomLimits::default();
    let mut z = ViewportZoom::new(Rect::new(0.0, 0.0, 720.0, 1560.0), Size::new(1600.0, 3000.0))
        .with_page_zoom(1.5)
        .with_scroll(1000.0, 1800.0);
    assert!(approx(z.total_scale(), 1.5));
    assert!(approx_point(z.scroll, 1000.0, 1800.0));
    assert!(approx_point(z.max_scroll(), 1120.0, 1960.0));

    // Portrait centre doc point = (1000 + 240, 1800 + 520) = (1240, 2320).
    let center_before = z.screen_to_doc(z.content.center());
    assert!(approx_point(center_before, 1240.0, 2320.0));

    // Rotate to landscape (90 deg).
    z.set_rotation(Rotation::Deg90, &limits);
    assert_eq!(z.rotation, Rotation::Deg90);
    // landscape layout 1560x720 -> viewport css 1040x480 -> max scroll (560, 2520)
    let max = z.max_scroll();
    assert!(approx_point(max, 560.0, 2520.0), "max={:?}", max);
    assert!(z.scroll.x >= -0.001 && z.scroll.x <= max.x + 0.001);
    assert!(z.scroll.y >= -0.001 && z.scroll.y <= max.y + 0.001);
    // raw scroll = anchor - layout_center/1.5 = (720, 2080) -> x clamped to 560
    assert!(approx_point(z.scroll, 560.0, 2080.0), "scroll={:?}", z.scroll);

    // No black gaps: visible doc rect inside the content and flush at the
    // clamped edge; it exactly covers the 1040x480 landscape viewport.
    let vis = z.visible_doc_rect();
    assert!(vis.x >= -0.01 && vis.y >= -0.01, "vis={:?}", vis);
    assert!(vis.right() <= 1600.0 + 0.05 && vis.bottom() <= 3000.0 + 0.05, "vis={:?}", vis);
    let vs = z.viewport_css_size();
    assert!(approx(vs.w, 1040.0) && approx(vs.h, 480.0));
    assert!(approx(vis.w, 1040.0) && approx(vis.h, 480.0));
    assert!(approx(vis.right(), 1600.0), "vis={:?}", vis);
    // Y anchor preserved: doc centre y stays under the screen centre y.
    let center_after = z.screen_to_doc(z.content.center());
    assert!(approx(center_after.y, 2320.0), "center={:?}", center_after);
    assert!(approx(center_after.x, 560.0 + 520.0));

    // Rotate back to portrait.
    z.set_rotation(Rotation::Deg0, &limits);
    assert_eq!(z.rotation, Rotation::Deg0);
    let max2 = z.max_scroll();
    assert!(approx_point(max2, 1120.0, 1960.0));
    // anchor doc now (1080, 2320) -> raw scroll (840, 1800), within bounds.
    assert!(approx_point(z.scroll, 840.0, 1800.0), "scroll={:?}", z.scroll);
    let vis2 = z.visible_doc_rect();
    assert!(vis2.x >= -0.01 && vis2.y >= -0.01);
    assert!(vis2.right() <= 1600.0 + 0.05 && vis2.bottom() <= 3000.0 + 0.05);
    assert!(z.scroll.x >= 0.0 && z.scroll.x <= max2.x + 0.001);
    assert!(z.scroll.y >= 0.0 && z.scroll.y <= max2.y + 0.001);

    // The effective viewport (used by selection/overlays) matches the zoom
    // transform in both orientations.
    let vp = z.effective_viewport();
    for p in [Point::new(900.0, 2000.0), Point::new(1599.0, 2999.0), Point::new(0.0, 0.0)] {
        assert!(approx_point_val(z.doc_to_screen(p), vp.doc_to_screen(p)));
        assert!(approx_point_val(z.screen_to_doc(z.doc_to_screen(p)), p));
    }
}

#[test]
fn rotation_clamps_scale_and_small_content_never_scrolls_negative() {
    let limits = ZoomLimits::default();
    // Visual scale above max before rotation gets clamped to limits.
    let mut z2 = ViewportZoom::new(Rect::new(0.0, 0.0, 720.0, 1560.0), Size::new(1600.0, 3000.0))
        .with_visual_scale(5.0);
    assert!(approx(z2.visual_scale, 5.0));
    z2.set_rotation(Rotation::Deg90, &limits);
    assert!(approx(z2.visual_scale, 4.0));

    // Content smaller than the rotated viewport: scroll must stay at 0 (no
    // negative scroll / content drifting off-screen).
    let mut z3 = ViewportZoom::new(Rect::new(0.0, 0.0, 720.0, 1560.0), Size::new(400.0, 300.0))
        .with_page_zoom(1.5)
        .with_scroll(999.0, 999.0);
    assert!(approx_point(z3.scroll, 0.0, 0.0));
    z3.set_rotation(Rotation::Deg90, &limits);
    assert!(approx_point(z3.max_scroll(), 0.0, 0.0));
    assert!(approx_point(z3.scroll, 0.0, 0.0));
    // Rotating with overscroll active clears the elastic offset.
    let mut z4 = ViewportZoom::new(Rect::new(0.0, 0.0, 720.0, 1560.0), Size::new(1600.0, 3000.0))
        .with_visual_scale(2.0)
        .with_scroll(100.0, 100.0)
        .with_overscroll(30.0, -20.0);
    z4.set_rotation(Rotation::Deg270, &limits);
    assert!(approx_point(z4.overscroll, 0.0, 0.0));
    let max = z4.max_scroll();
    assert!(z4.scroll.x >= 0.0 && z4.scroll.x <= max.x + 0.001);
    assert!(z4.scroll.y >= 0.0 && z4.scroll.y <= max.y + 0.001);
}

// ===========================================================================
// 6. Panning & clamp when zoomed, elastic overscroll
// ===========================================================================

#[test]
fn panning_clamps_to_bounds_and_elastic_overscroll_springs_back() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    ctl.zoom = ViewportZoom::new(content(), Size::new(4000.0, 8000.0))
        .with_visual_scale(2.0)
        .with_scroll(1000.0, 2000.0);
    let max = ctl.zoom.max_scroll();
    assert!(approx_point(max, 3460.0, 7094.0));

    // Drag up-left: content follows finger, scroll increases by delta/scale.
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(600.0, 1200.0), 0));
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(400.0, 1100.0), 16));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::Panned { scroll, .. } if approx_point(*scroll, 1100.0, 2050.0))));
    assert!(approx_point(ctl.zoom.scroll, 1100.0, 2050.0));
    assert!(approx_point(ctl.zoom.overscroll, 0.0, 0.0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(400.0, 1100.0), 40));
    assert_eq!(ctl.state(), ZoomState::Idle);

    // Drag past the top-left edge: scroll is clamped at 0 but the effective
    // position is rubber-banded (negative overscroll = content pulled away).
    let mut ctl2 = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    ctl2.zoom = ViewportZoom::new(content(), Size::new(4000.0, 8000.0))
        .with_visual_scale(2.0)
        .with_scroll(50.0, 50.0);
    let before_doc = ctl2.zoom.screen_to_doc(Point::new(600.0, 1200.0));
    let mut sel2 = SelectionController::new();
    ctl2.on_touch(&mut sel2, &doc, ZoomTouch::down(0, Point::new(600.0, 1200.0), 0));
    let out = ctl2.on_touch(&mut sel2, &doc, ZoomTouch::mv(0, Point::new(720.0, 1320.0), 16));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::Panned { .. })));
    assert!(approx_point(ctl2.zoom.scroll, 0.0, 0.0));
    assert!(ctl2.zoom.overscroll.x < 0.0);
    assert!(ctl2.zoom.overscroll.y < 0.0);
    // Raw overshoot would be 10 doc px each (20 screen px / 2); damped < raw.
    assert!(ctl2.zoom.overscroll.x > -10.0 && ctl2.zoom.overscroll.x < -1.0);
    assert!(ctl2.zoom.overscroll.y > -10.0 && ctl2.zoom.overscroll.y < -1.0);
    // Effective viewport includes the elastic offset (content moves with finger
    // but lags it: the doc point under the finger moved less than raw delta).
    let after_doc = ctl2.zoom.screen_to_doc(Point::new(720.0, 1320.0));
    assert!(after_doc.x > before_doc.x && after_doc.x < before_doc.x + 10.0);
    assert!(after_doc.y > before_doc.y && after_doc.y < before_doc.y + 10.0);
    assert!(ctl2.effective_viewport().scroll.x < 0.0);

    // Release: SettlingZoom springs overscroll back to 0, no tile re-raster.
    let out = ctl2.on_touch(&mut sel2, &doc, ZoomTouch::up(0, Point::new(720.0, 1320.0), 100));
    assert!(state_changes(&out).contains(&ZoomState::SettlingZoom));
    assert!(!out.iter().any(|o| matches!(o, ZoomOutput::SettleStarted { .. })));
    let mid = ctl2.on_tick(&mut sel2, &doc, 190);
    assert!(ctl2.zoom.overscroll.x < 0.0 && ctl2.zoom.overscroll.x > -50.0);
    assert!(mid.iter().any(|o| matches!(o, ZoomOutput::ZoomChanged { .. })));
    let end = ctl2.on_tick(&mut sel2, &doc, 280);
    assert!(approx_point(ctl2.zoom.overscroll, 0.0, 0.0));
    assert!(approx_point(ctl2.zoom.scroll, 0.0, 0.0));
    assert_eq!(state_changes(&end), vec![ZoomState::Idle]);
    assert!(end.iter().any(|o| matches!(o, ZoomOutput::ZoomSettled { reraster: false })));
    assert!(reraster_requests(&end).is_empty());

    // Drag past the right/bottom edge at 2x: scroll clamps at max, overscroll > 0.
    let mut ctl3 = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    ctl3.zoom = ViewportZoom::new(content(), Size::new(4000.0, 8000.0))
        .with_visual_scale(2.0)
        .with_scroll(3400.0, 7000.0);
    let mut sel3 = SelectionController::new();
    ctl3.on_touch(&mut sel3, &doc, ZoomTouch::down(0, Point::new(600.0, 1200.0), 0));
    ctl3.on_touch(&mut sel3, &doc, ZoomTouch::mv(0, Point::new(300.0, 900.0), 16));
    let max3 = ctl3.zoom.max_scroll();
    assert!(approx_point(ctl3.zoom.scroll, max3.x, max3.y));
    assert!(ctl3.zoom.overscroll.x > 0.0 && ctl3.zoom.overscroll.x < 150.0);
    assert!(ctl3.zoom.overscroll.y > 0.0 && ctl3.zoom.overscroll.y < 150.0);
    ctl3.on_touch(&mut sel3, &doc, ZoomTouch::up(0, Point::new(300.0, 900.0), 40));
    let _ = ctl3.on_tick(&mut sel3, &doc, 300);
    assert!(approx_point(ctl3.zoom.overscroll, 0.0, 0.0));
    assert!(approx_point(ctl3.zoom.scroll, max3.x, max3.y));

    // At 1x there is no elastic overscroll: hard clamp.
    let mut ctl4 = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    let mut sel4 = SelectionController::new();
    ctl4.on_touch(&mut sel4, &doc, ZoomTouch::down(0, Point::new(600.0, 1200.0), 0));
    ctl4.on_touch(&mut sel4, &doc, ZoomTouch::mv(0, Point::new(900.0, 1500.0), 16));
    assert!(approx_point(ctl4.zoom.scroll, 0.0, 0.0));
    assert!(approx_point(ctl4.zoom.overscroll, 0.0, 0.0));
    ctl4.on_touch(&mut sel4, &doc, ZoomTouch::up(0, Point::new(900.0, 1500.0), 40));
    assert_eq!(ctl4.state(), ZoomState::Idle);
}

#[test]
fn panning_respects_pan_allowed_false_during_selection() {
    let mut g = ZoomGesture::new();
    let mut z = ViewportZoom::new(content(), Size::new(4000.0, 8000.0))
        .with_visual_scale(2.0)
        .with_scroll(500.0, 500.0);
    let p0 = Point::new(500.0, 1000.0);
    g.on_touch(&mut z, ZoomTouch::down(0, p0, 0), TouchContext::content());
    // pan_allowed = false: movement marks the gesture as moved (no tap) but
    // never pans the viewport.
    let out = g.on_touch(&mut z, ZoomTouch::mv(0, Point::new(400.0, 950.0), 16), TouchContext::no_pan());
    assert!(out.is_empty());
    assert!(approx_point(z.scroll, 500.0, 500.0));
    assert!(approx_point(z.overscroll, 0.0, 0.0));
    assert!(g.has_moved());
    let out = g.on_touch(&mut z, ZoomTouch::mv(0, Point::new(350.0, 900.0), 32), TouchContext::no_pan());
    assert!(out.is_empty());
    assert!(approx_point(z.scroll, 500.0, 500.0));
    // Releasing after a vetoed pan is not a tap.
    let _ = g.on_touch(&mut z, ZoomTouch::up(0, Point::new(350.0, 900.0), 50), TouchContext::content());
    assert_eq!(g.state(), ZoomState::Idle);
    assert!(g.double_tap.last_tap().is_none());
}

// ===========================================================================
// 7. Rubber band on scale + spring back
// ===========================================================================

#[test]
fn pinch_beyond_max_scale_is_rubber_banded_and_springs_back_on_release() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));

    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(500.0, 900.0), 10));
    // Distance 100 -> 1000 => raw 10x; damped into (4.0, 5.5).
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(-50.0, 900.0), 20));
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(950.0, 900.0), 30));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::ZoomChanged { focal_layout: Some(f), .. } if approx_point(*f, 450.0, 672.0))));
    let over = ctl.zoom.visual_scale;
    assert!(over > 4.0 && over < 5.5, "over={}", over);
    assert!(approx_f(over, 4.0 + rubber_band(6.0, 4.0, RUBBER_BAND_FACTOR), 0.02));
    // The midpoint (450, 900) -> layout (450, 672) stays anchored during overshoot.
    let focal = Point::new(450.0, 900.0);
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), Point::new(450.0, 672.0)));

    // Release at 100: SettlingZoom springs back to exactly max_scale (4.0);
    // re-raster deadline = release + max(settle_ms=180, reraster_delay=120).
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(-50.0, 900.0), 100));
    assert!(state_changes(&out).contains(&ZoomState::SettlingZoom));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::SettleStarted { reraster_at_ms: 280, target } if approx(target.scale, 4.0))));
    let mid = ctl.on_tick(&mut sel, &doc, 190);
    assert!(mid.iter().any(|o| matches!(o, ZoomOutput::ZoomChanged { .. })));
    assert!(ctl.zoom.visual_scale < over && ctl.zoom.visual_scale > 4.0);
    let done = ctl.on_tick(&mut sel, &doc, 280);
    assert!(approx(ctl.zoom.visual_scale, 4.0), "scale={}", ctl.zoom.visual_scale);
    assert_eq!(state_changes(&done), vec![ZoomState::Idle]);
    let reqs = reraster_requests(&done);
    assert_eq!(reqs.len(), 1);
    assert!(approx(reqs[0].scale, 4.0));
    // Focal anchoring at the clamped target: scroll = (450 - 450/4, 672 - 672/4)
    assert!(approx_point(ctl.zoom.scroll, 337.5, 504.0), "scroll={:?}", ctl.zoom.scroll);
    assert!(approx_point_val(ctl.zoom.screen_to_doc(focal), Point::new(450.0, 672.0)));
}

#[test]
fn pinch_below_min_scale_is_rubber_banded_and_springs_back() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    ctl.zoom.scroll = Point::new(500.0, 1000.0);
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(500.0, 1000.0), 0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(600.0, 1000.0), 10));
    // distance 100 -> 10 => raw 0.1x -> damped in (0.3, 0.5)
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(545.0, 1000.0), 20));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(555.0, 1000.0), 30));
    let under = ctl.zoom.visual_scale;
    assert!(under < 0.5 && under > 0.3, "under={}", under);
    assert!(approx_f(under, 0.5 - rubber_band(0.4, 0.5, RUBBER_BAND_FACTOR), 0.02));
    // At the new small scale the content is shorter than the viewport on x:
    // scroll clamps to 0 (content fits).
    assert!(ctl.zoom.scroll.x >= 0.0);
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(545.0, 1000.0), 100));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::SettleStarted { target, .. } if approx(target.scale, 0.5))));
    let done = ctl.on_tick(&mut sel, &doc, 280);
    assert!(approx(ctl.zoom.visual_scale, 0.5), "scale={}", ctl.zoom.visual_scale);
    assert_eq!(state_changes(&done), vec![ZoomState::Idle]);
    let reqs = reraster_requests(&done);
    assert_eq!(reqs.len(), 1);
    assert!(approx(reqs[0].scale, 0.5));
}

// ===========================================================================
// 8. Tile invalidation: no re-raster during pinch, debounced after settle
// ===========================================================================

#[test]
fn tiles_are_not_rerastered_during_pinch_and_re_raster_after_settle() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));

    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(500.0, 900.0), 10));
    for (i, x) in [(0u32, 380.0), (0, 360.0), (0, 340.0)].into_iter() {
        let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(i, Point::new(x, 900.0), 20 + x as u64 % 7));
        assert!(reraster_requests(&out).is_empty());
    }
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(700.0, 900.0), 60));
    assert!(!ctl.tiles.is_pending());
    assert_eq!(ctl.tiles.emitted(), 0);
    let tick = ctl.on_tick(&mut sel, &doc, 80);
    assert!(reraster_requests(&tick).is_empty());
    assert_eq!(ctl.tiles.emitted(), 0);

    // Release at 100 -> pending deadline 220 (no overshoot => 120 ms).
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(340.0, 900.0), 100));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::SettleStarted { reraster_at_ms: 220, .. })));
    assert!(ctl.tiles.is_pending());
    assert_eq!(ctl.tiles.pending_deadline(), Some(220));
    assert_eq!(ctl.tiles.emitted(), 0);

    // Tick 219: nothing yet.
    let t1 = ctl.on_tick(&mut sel, &doc, 219);
    assert!(reraster_requests(&t1).is_empty());
    assert_eq!(ctl.tiles.emitted(), 0);

    // Tick 220: settle finishes and one re-raster request is emitted.
    let t2 = ctl.on_tick(&mut sel, &doc, 220);
    let reqs = reraster_requests(&t2);
    assert_eq!(reqs.len(), 1);
    let req = &reqs[0];
    assert_eq!(req.generation, 1);
    assert_eq!(req.reason, RerasterReason::ZoomSettled);
    assert!(approx(req.scale, ctl.zoom.total_scale()));
    assert!(approx_rect_val(req.doc_rect, ctl.zoom.visible_doc_rect()));
    assert!(!req.tiles.is_empty());
    assert!(req.covers_visible());
    // Every tile intersects the visible doc rect (or touches its boundary).
    for t in &req.tiles {
        let tr = req.tile_doc_rect(*t);
        let expanded = req.doc_rect.inflate(0.01);
        assert!(tr.x < expanded.right() + tr.w && tr.right() > expanded.x, "tile {:?} outside {:?}", t, req.doc_rect);
        assert!(tr.y < expanded.bottom() + tr.h && tr.bottom() > expanded.y);
        assert!(approx(tr.w, ctl.tiles.cfg.tile_size_px / req.scale));
    }
    assert_eq!(ctl.tiles.pending_deadline(), None);
    assert_eq!(ctl.tiles.generation(), 1);
    // Same tick: state is Idle, no more outputs on next tick.
    assert_eq!(ctl.state(), ZoomState::Idle);
    let t3 = ctl.on_tick(&mut sel, &doc, 260);
    assert!(reraster_requests(&t3).is_empty());
}

#[test]
fn quick_repinch_cancels_pending_tile_reraster_and_bumps_generation() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    // First pinch.
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(500.0, 900.0), 10));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(350.0, 900.0), 20));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(550.0, 900.0), 20));
    assert!(approx(ctl.zoom.visual_scale, 2.0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(350.0, 900.0), 100));
    assert!(ctl.tiles.is_pending());
    // Re-pinch at t=150 before the 220 deadline: pending cancelled.
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 150));
    assert!(!ctl.tiles.is_pending());
    let t = ctl.on_tick(&mut sel, &doc, 220);
    assert!(reraster_requests(&t).is_empty());
    assert_eq!(ctl.state(), ZoomState::OneFingerDrag);

    // Continue into a second pinch ending in idle settle.
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(400.0, 900.0), 160));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 300));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(500.0, 900.0), 305));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(300.0, 900.0), 320));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(700.0, 900.0), 320));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(300.0, 900.0), 400));
    let done = ctl.on_tick(&mut sel, &doc, 580);
    let reqs = reraster_requests(&done);
    assert_eq!(reqs.len(), 1);
    assert_eq!(reqs[0].generation, 1);
    assert!(reqs[0].reason == RerasterReason::ZoomSettled);
    assert!(approx(reqs[0].scale, ctl.zoom.total_scale()));
}

#[test]
fn tile_grid_math_and_caps() {
    // scale 2, tile 256 screen px => 128 doc px per tile.
    let r = Rect::new(0.0, 0.0, 1080.0 / 2.0, 1812.0 / 2.0); // 540 x 906 doc px
    let tiles = tiles_for_doc_rect(r, 2.0, 256.0, 64);
    // cols 0..=4 (512..640 covers 540), rows 0..=7 (896..1024 covers 906) => 40
    assert_eq!(tiles.len(), 5 * 8);
    assert_eq!(tiles[0], TileId { col: 0, row: 0 });
    assert!(tiles.contains(&TileId { col: 4, row: 7 }));
    assert!(!tiles.contains(&TileId { col: 5, row: 0 }));
    let tr = tile_doc_rect(TileId { col: 4, row: 7 }, 2.0, 256.0);
    assert!(approx_rect(tr, 512.0, 896.0, 128.0, 128.0));

    // Exact boundary: a rect 0..256 docs at scale 1 (256 px tiles) is 1 tile.
    let one = tiles_for_doc_rect(Rect::new(0.0, 0.0, 256.0, 256.0), 1.0, 256.0, 64);
    assert_eq!(one, vec![TileId { col: 0, row: 0 }]);
    // Starting mid-tile: doc 128..384 -> cols 0..=1.
    let two = tiles_for_doc_rect(Rect::new(128.0, 128.0, 256.0, 256.0), 1.0, 256.0, 64);
    assert_eq!(two, vec![TileId { col: 0, row: 0 }, TileId { col: 1, row: 0 }, TileId { col: 0, row: 1 }, TileId { col: 1, row: 1 }]);
    // max_tiles caps the list.
    let capped = tiles_for_doc_rect(r, 2.0, 256.0, 6);
    assert_eq!(capped.len(), 6);
    // Empty rect => no tiles.
    assert!(tiles_for_doc_rect(Rect::new(0.0, 0.0, 0.0, 10.0), 1.0, 256.0, 8).is_empty());
}

// ===========================================================================
// 9. Zoom controls, page zoom, per-domain memory, meta viewport
// ===========================================================================

#[test]
fn zoom_commands_step_page_zoom_and_remember_per_domain() {
    let mut ctl = ZoomController::new(content(), Size::new(1080.0, 5000.0));
    // Fit-to-width reflow: layout viewport CSS width = 1080 / page_zoom.
    let size_for = |z: f32| Size::new(1080.0 / z, 5000.0);
    ctl.zoom.scroll = Point::new(0.0, 1000.0);

    assert!(approx(ctl.zoom.page_zoom, 1.0));
    let z = ctl.apply_zoom_command(ZoomCommand::ZoomIn, Some("example.com"), size_for);
    assert!(approx(z, 1.25));
    assert!(approx(ctl.zoom.page_zoom, 1.25));
    assert!(approx(ctl.zoom.visual_scale, 1.0));
    assert!(approx(ctl.zoom.content_size.w, 864.0) && approx(ctl.zoom.content_size.h, 5000.0));
    assert!(approx(ctl.zoom.max_scroll().x, 0.0)); // fits width
    assert!(approx(ctl.memory.recall("example.com"), 1.25));

    assert!(approx(ctl.apply_zoom_command(ZoomCommand::ZoomIn, Some("example.com"), size_for), 1.5));
    assert!(approx(ctl.zoom.content_size.w, 720.0)); // 1080 / 1.5
    assert!(approx(ctl.zoom.max_scroll().x, 0.0));
    // Already at max level: stays 150 %.
    assert!(approx(ctl.apply_zoom_command(ZoomCommand::ZoomIn, Some("example.com"), size_for), 1.5));

    // Zoom out down to the minimum level (75 %).
    assert!(approx(ctl.apply_zoom_command(ZoomCommand::ZoomOut, Some("example.com"), size_for), 1.25));
    assert!(approx(ctl.apply_zoom_command(ZoomCommand::ZoomOut, Some("example.com"), size_for), 1.0));
    assert!(approx(ctl.apply_zoom_command(ZoomCommand::ZoomOut, Some("example.com"), size_for), 0.75));
    assert!(approx(ctl.apply_zoom_command(ZoomCommand::ZoomOut, Some("example.com"), size_for), 0.75));
    assert!(approx(ctl.zoom.content_size.w, 1440.0)); // 1080 / 0.75
    assert!(approx(ctl.memory.recall("example.com"), 0.75));

    // Reset (100 %).
    assert!(approx(ctl.apply_zoom_command(ZoomCommand::Reset, Some("example.com"), size_for), 1.0));
    assert!(approx(ctl.zoom.page_zoom, 1.0));
    assert!(approx(ctl.zoom.visual_scale, 1.0));

    // Domain normalisation: case-insensitive, trailing dot ignored.
    ctl.apply_zoom_command(ZoomCommand::ZoomIn, Some("Example.COM."), size_for);
    assert!(approx(ctl.memory.recall("example.com"), 1.25));
    assert!(approx(ctl.memory.recall("EXAMPLE.com"), 1.25));
    assert_eq!(ctl.memory.len(), 1);

    // Restoring on navigation to the domain.
    let mut fresh = ZoomController::new(content(), Size::new(1080.0, 5000.0));
    assert!(approx(fresh.restore_page_zoom("example.com", size_for), 1.0));
    // Share memory with the fresh controller (as the browser profile would).
    fresh.memory = ctl.memory.clone();
    assert!(approx(fresh.restore_page_zoom("example.com", size_for), 1.25));
    assert!(approx(fresh.zoom.page_zoom, 1.25));
    assert!(approx(fresh.zoom.content_size.w, 864.0));
    // Unknown domain defaults to 100 %.
    assert!(approx(fresh.restore_page_zoom("other.org", size_for), 1.0));

    // Disabled memory remembers/restores nothing.
    fresh.memory.enabled = false;
    fresh.memory.remember("other.org", 1.5);
    assert!(approx(fresh.memory.recall("other.org"), 1.0));
    assert!(approx(fresh.restore_page_zoom("example.com", size_for), 1.0));
    assert!(approx(fresh.zoom.page_zoom, 1.0));

    // next_page_zoom from an off-level value snaps to the neighbouring level.
    assert!(approx(next_page_zoom(1.1, true), 1.25));
    assert!(approx(next_page_zoom(1.1, false), 1.0));
    assert!(approx(next_page_zoom(0.5, false), 0.75));
    assert!(approx(next_page_zoom(2.0, true), 1.5));
}

#[test]
fn meta_viewport_policy_and_force_enable_zoom() {
    let no = MetaViewportPolicy::parse(
        "width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no",
    );
    assert!(!no.user_scalable);
    assert!(approx(no.initial_scale, 1.0));
    assert_eq!(no.maximum_scale, Some(1.0));
    let locked = no.scale_limits(false);
    assert!(approx(locked.min_scale, 1.0) && approx(locked.max_scale, 1.0));
    assert!(!locked.allows_user_zoom());
    // Force Enable Zoom overrides the meta restriction completely.
    let forced = no.scale_limits(true);
    assert!(approx(forced.min_scale, 0.5) && approx(forced.max_scale, 4.0));
    assert!(forced.allows_user_zoom());

    let ranged = MetaViewportPolicy::parse("width=device-width; initial-scale=1.2; minimum-scale=0.8; maximum-scale=2.0");
    assert!(ranged.user_scalable);
    assert!(approx(ranged.initial_scale, 1.2));
    let l = ranged.scale_limits(false);
    assert!(approx(l.min_scale, 0.8) && approx(l.max_scale, 2.0));
    // Values outside the hardware range are clamped into 0.5..=4.0.
    let extreme = MetaViewportPolicy::parse("minimum-scale=0.1, maximum-scale=12");
    let l2 = extreme.scale_limits(false);
    assert!(approx(l2.min_scale, 0.5) && approx(l2.max_scale, 4.0));
    // user-scalable=yes with quotes / uppercase.
    let yes = MetaViewportPolicy::parse("USER-SCALABLE=\" YES \", maximum-scale = 3");
    assert!(yes.user_scalable);
    assert_eq!(yes.maximum_scale, Some(3.0));

    // Controller: locked page ignores pinch and double-tap.
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    ctl.apply_meta_viewport(&no);
    assert!(!ctl.limits.allows_user_zoom());
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 0));
    let out = ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(500.0, 900.0), 10));
    assert!(out.iter().any(|o| matches!(o, ZoomOutput::SelectionCancelled)));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(200.0, 900.0), 20));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(700.0, 900.0), 20));
    assert!(approx(ctl.zoom.visual_scale, 1.0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(200.0, 900.0), 40));
    let _ = ctl.on_tick(&mut sel, &doc, 200);
    let p = Point::new(500.0, 800.0);
    let _ = tap(&mut ctl, &mut sel, &doc, 2, p, 300, 350);
    let out = tap(&mut ctl, &mut sel, &doc, 2, p, 400, 450);
    assert!(!out.iter().any(|o| matches!(o, ZoomOutput::DoubleTapStarted { .. })));
    assert!(approx(ctl.zoom.visual_scale, 1.0));

    // Force Enable Zoom (accessibility): both pinch and double-tap work now.
    ctl.set_force_enable_zoom(true, &no);
    assert!(ctl.limits.allows_user_zoom());
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 1000));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(500.0, 900.0), 1010));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(350.0, 900.0), 1020));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(550.0, 900.0), 1020));
    assert!(approx(ctl.zoom.visual_scale, 2.0));
    ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(350.0, 900.0), 1100));
    let _ = ctl.on_tick(&mut sel, &doc, 1300);
    assert!(approx(ctl.zoom.visual_scale, 2.0));
}

#[test]
fn viewport_zoom_rotation_and_page_zoom_clamp_to_config_limits() {
    let limits = ZoomLimits::new(0.75, 3.0);
    assert!(approx(limits.clamp_visual(0.2), 0.75));
    assert!(approx(limits.clamp_visual(8.0), 3.0));
    assert!(approx(damped_visual_scale(8.0, &limits, 0.35), 3.0 + rubber_band(5.0, 3.0, 0.35)));
    // Rubber band: monotonic, damped, bounded by the dimension.
    let r1 = rubber_band(10.0, 4.0, 0.35);
    let r2 = rubber_band(100.0, 4.0, 0.35);
    assert!(r1 > 0.0 && r2 > r1 && r2 < 4.0);
    assert_eq!(rubber_band(0.0, 4.0, 0.35), 0.0);
    assert_eq!(rubber_band(-5.0, 4.0, 0.35), 0.0);
    assert_eq!(rubber_band(5.0, 0.0, 0.35), 0.0);

    // ZoomConfig default parameter table.
    let cfg = ZoomConfig::default();
    assert!(approx(cfg.min_scale, 0.5));
    assert!(approx(cfg.max_scale, 4.0));
    assert_eq!(cfg.double_tap_ms, 300);
    assert!(approx(cfg.double_tap_slop, 24.0));
    assert_eq!(cfg.reraster_delay_ms, 120);
    assert!(approx(cfg.rubber_band_factor, 0.35));
    assert!(approx(cfg.double_tap_zoom, 2.0));
    assert!(approx(cfg.double_tap_reset_threshold, 1.2));
    assert_eq!(cfg.double_tap_anim_ms, 220);
    assert_eq!(cfg.settle_ms, 180);
    assert_eq!(cfg.rubber_band_factor, RUBBER_BAND_FACTOR);
    assert_eq!(RERASTER_DELAY_MS, 120);
    assert_eq!(RERASTER_DELAY_MS, GESTURE_RERASTER_DELAY_MS);
    assert_eq!(TILE_SIZE_PX, 256.0);
}

// ===========================================================================
// 10. Coordinate spaces: screen <-> visual viewport <-> document
// ===========================================================================

#[test]
fn coordinate_spaces_are_consistent_for_all_rotations_and_scales() {
    let rotations = [Rotation::Deg0, Rotation::Deg90, Rotation::Deg180, Rotation::Deg270];
    for rot in rotations {
        let z = ViewportZoom::new(Rect::new(0.0, OFF_Y, 1080.0, 1812.0), Size::new(3000.0, 6000.0))
            .with_rotation(rot)
            .with_page_zoom(1.25)
            .with_visual_scale(1.5)
            .with_scroll(500.0, 1000.0)
            .with_overscroll(10.0, -5.0);
        assert!(approx(z.total_scale(), 1.875));
        let vp = z.effective_viewport();
        assert!(approx(vp.page_scale, 1.875));
        assert!(approx(vp.scroll.x, 510.0) && approx(vp.scroll.y, 995.0));

        // doc <-> screen equals the effective Viewport transform.
        for p in [
            Point::new(0.0, 0.0),
            Point::new(500.0, 1000.0),
            Point::new(1400.0, 2200.0),
            Point::new(2999.0, 5999.0),
        ] {
            assert!(approx_point_val(z.doc_to_screen(p), vp.doc_to_screen(p)), "rot={:?} p={:?}", rot, p);
            assert!(approx_point_val(z.screen_to_doc(z.doc_to_screen(p)), p), "rot={:?} roundtrip", rot);
            assert!(approx_point_val(vp.doc_to_screen(z.screen_to_doc(vp.doc_to_screen(p))), vp.doc_to_screen(p)));
        }
        // Rects transform identically.
        let r = Rect::new(300.0, 500.0, 200.0, 120.0);
        assert!(approx_rect_val(z.doc_to_screen_rect(r), vp.doc_to_screen_rect(r)));
        assert!(approx_rect_val(z.visible_doc_rect(), vp.visible_doc_rect()));
        // visible_doc_rect is inside the content bounds.
        let vis = z.visible_doc_rect();
        assert!(vis.x >= -0.05 && vis.y >= -0.05 && vis.right() <= 3000.05 && vis.bottom() <= 6000.05, "rot={:?} vis={:?}", rot, vis);

        // layout <-> screen roundtrip.
        let lp = z.layout_px_size();
        let layout_center = Point::new(lp.w * 0.5, lp.h * 0.5);
        assert!(approx_point_val(z.screen_to_layout(z.layout_to_screen(layout_center)), layout_center));
        assert!(approx_point_val(z.layout_to_screen(z.screen_to_layout(vp.content.center())), vp.content.center()));
        // Screen centre always maps to the layout centre.
        assert!(approx_point_val(z.screen_to_layout(vp.content.center()), layout_center));

        // visual viewport chain: screen -> visual -> doc.
        let s = Point::new(200.0, 700.0);
        let vis_pt = z.screen_to_visual(s);
        assert!(approx_point_val(z.visual_to_doc(vis_pt), z.screen_to_doc(s)));
        assert!(approx_point_val(z.visual_to_screen(vis_pt), s));
        assert!(approx_point_val(z.doc_to_visual(z.screen_to_doc(s)), vis_pt));
        let info = z.visual_viewport_info();
        assert!(approx_point_val(info.offset, Point::new(510.0, 995.0)));
        assert!(approx(info.scale, 1.875));
        assert!(approx(info.page_zoom, 1.25));
        assert!(approx(info.visual_scale, 1.5));
        let vs = z.viewport_css_size();
        assert!(approx(info.width, vs.w) && approx(info.height, vs.h));

        // Focal-point zoom while rotated: the doc point under the screen
        // centre stays fixed when visual scale changes.
        let mut z2 = z;
        let focal = vp.content.center();
        let before = z2.screen_to_doc(focal);
        z2.zoom_to_visual_scale_about_screen(focal, 2.0);
        assert!(approx(z2.visual_scale, 2.0));
        let after = z2.screen_to_doc(focal);
        assert!(approx_point_val(after, before), "rot={:?} before={:?} after={:?}", rot, before, after);
    }
}

#[test]
fn state_machine_reports_expected_transitions() {
    let doc = Document::new();
    let mut sel = SelectionController::new();
    let mut ctl = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    let mut seq = Vec::new();

    // Pinch: Idle -> OneFingerDrag -> Pinching -> SettlingZoom -> Idle.
    seq.extend(state_changes(&ctl.on_touch(&mut sel, &doc, ZoomTouch::down(0, Point::new(400.0, 900.0), 0))));
    seq.extend(state_changes(&ctl.on_touch(&mut sel, &doc, ZoomTouch::down(1, Point::new(500.0, 900.0), 10))));
    seq.extend(state_changes(&ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(0, Point::new(350.0, 900.0), 20))));
    seq.extend(state_changes(&ctl.on_touch(&mut sel, &doc, ZoomTouch::mv(1, Point::new(550.0, 900.0), 20))));
    seq.extend(state_changes(&ctl.on_touch(&mut sel, &doc, ZoomTouch::up(0, Point::new(350.0, 900.0), 100))));
    seq.extend(state_changes(&ctl.on_tick(&mut sel, &doc, 220)));
    assert_eq!(
        seq,
        vec![
            ZoomState::OneFingerDrag,
            ZoomState::Pinching,
            ZoomState::SettlingZoom,
            ZoomState::Idle,
        ]
    );

    // Double-tap: ... -> DoubleTapAnimating -> Idle. Use a fresh controller so
    // the zoom is at 1.0x (double-tap at 2.0x would zoom back out to 1.0x).
    let mut ctl2 = ZoomController::new(content(), Size::new(4000.0, 8000.0));
    seq.clear();
    for (t, t2) in [(1000u64, 1050u64), (1150, 1200)].into_iter() {
        seq.extend(state_changes(&tap(&mut ctl2, &mut sel, &doc, 3, Point::new(500.0, 800.0), t, t2)));
    }
    assert_eq!(
        seq,
        vec![
            ZoomState::OneFingerDrag,
            ZoomState::Idle,
            ZoomState::OneFingerDrag,
            ZoomState::DoubleTapAnimating,
        ]
    );
    seq.clear();
    seq.extend(state_changes(&ctl2.on_tick(&mut sel, &doc, 1420)));
    assert_eq!(seq, vec![ZoomState::Idle]);
    assert!(approx(ctl2.zoom.visual_scale, 2.0));
}
