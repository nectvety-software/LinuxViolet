/* Host unit tests for the NovaLinux scrolling engine.
 *   gcc -O1 -Wall -Wextra -o /tmp/test_scroll \
 *       tools/ui-kit/test_scroll.c tools/ui-kit/nova-scroll.c
 *   /tmp/test_scroll
 */
#include "nova-scroll.h"

#include <stdio.h>
#include <string.h>

static int fails;

#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s\n", msg); fails++; } \
    else printf("ok:   %s\n", msg); \
} while (0)

static void setup(nv_scroll_t *sc, int viewport, int content)
{
    nv_scroll_config_t c;
    nv_scroll_config_default(&c);
    c.viewport = viewport;
    c.content = content;
    c.max_offset = content - viewport;
    nv_scroll_init(sc, &c);
    nv_scroll_set_metrics(sc, viewport, content);
}

static int scroll_by_touch(nv_scroll_t *sc, int x0, int y0, int x1, int y1,
                           int steps, int64_t t0, int dur)
{
    nv_scroll_touch_down(sc, x0, y0, t0);
    for (int i = 1; i <= steps; i++) {
        int x = x0 + (x1 - x0) * i / steps;
        int y = y0 + (y1 - y0) * i / steps;
        nv_scroll_touch_move(sc, x, y, t0 + (int64_t)dur * i / steps);
    }
    return nv_scroll_touch_up(sc, x1, y1, t0 + dur);
}

static void run_until_idle(nv_scroll_t *sc, int dt_ms)
{
    int guard = 0;
    while (nv_scroll_is_animating(sc) && guard++ < 10000)
        nv_scroll_tick(sc, dt_ms);
}

int main(void)
{
    nv_scroll_t sc;

    /* --- 1. Touch slop, axis lock, tap safety ------------------------- */
    setup(&sc, 600, 2000);
    CHECK(nv_scroll_claim(&sc, 100, 100) == NV_SCROLL_CLAIM_ACCEPTED,
          "claim accepts point without viewport rect");
    CHECK(nv_scroll_touch_down(&sc, 100, 200, 0) == 1, "touch down accepted");
    CHECK(nv_scroll_offset(&sc) == 0 && nv_scroll_state(&sc) == NV_SCROLL_STATE_DOWN,
          "touch down does not scroll yet");
    nv_scroll_touch_move(&sc, 100, 190, 10);
    CHECK(nv_scroll_offset(&sc) == 0 &&
          nv_scroll_state(&sc) == NV_SCROLL_STATE_DOWN,
          "movement below touch_slop does not scroll");
    nv_scroll_touch_move(&sc, 100, 170, 20);
    CHECK(nv_scroll_state(&sc) == NV_SCROLL_STATE_DRAGGING,
          "movement past slop starts drag");
    CHECK(nv_scroll_axis_locked(&sc) == NV_SCROLL_AXIS_VERTICAL,
          "vertical scroll locks vertical axis");
    CHECK(nv_scroll_offset(&sc) == 6,
          "first drag applies only movement beyond slop (30-24=6)");
    nv_scroll_touch_move(&sc, 130, 160, 30);
    CHECK(nv_scroll_offset(&sc) == 16,
          "delta accumulates relative to previous event; horizontal jitter ignored");
    nv_scroll_touch_move(&sc, 160, 140, 40);
    CHECK(nv_scroll_axis_locked(&sc) == NV_SCROLL_AXIS_VERTICAL &&
          nv_scroll_offset(&sc) == 36,
          "locked axis does not switch on diagonal movement");
    nv_scroll_touch_up(&sc, 160, 140, 150);
    CHECK(nv_scroll_offset(&sc) == 36 && !nv_scroll_is_touching(&sc),
          "touch up preserves offset");

    /* horizontal-dominant gesture on a vertical list is rejected -> tap safe */
    setup(&sc, 600, 2000);
    CHECK(nv_scroll_touch_down(&sc, 100, 200, 0) == 1, "down before horizontal swipe");
    nv_scroll_touch_move(&sc, 180, 196, 20);
    CHECK(nv_scroll_state(&sc) == NV_SCROLL_STATE_REJECTED &&
          nv_scroll_touch_rejected(&sc) && nv_scroll_offset(&sc) == 0,
          "horizontal-dominant move rejects vertical scroller");
    nv_scroll_touch_move(&sc, 180, 120, 30);
    CHECK(nv_scroll_offset(&sc) == 0, "rejected gesture stays ignored until up");
    nv_scroll_touch_up(&sc, 180, 120, 40);
    CHECK(nv_scroll_state(&sc) == NV_SCROLL_STATE_IDLE && !nv_scroll_touch_rejected(&sc),
          "release clears rejection");

    /* AUTO axis locks the dominant axis */
    {
        nv_scroll_config_t c;
        nv_scroll_config_default(&c);
        c.axis = NV_SCROLL_AXIS_AUTO;
        c.content = 500;
        c.viewport = 100;
        c.max_offset = 400;
        nv_scroll_init(&sc, &c);
        nv_scroll_touch_down(&sc, 100, 100, 0);
        nv_scroll_touch_move(&sc, 100, 80, 10);
        nv_scroll_touch_move(&sc, 100, 60, 20);
        CHECK(nv_scroll_axis_locked(&sc) == NV_SCROLL_AXIS_VERTICAL &&
              nv_scroll_offset(&sc) == 16,
              "AUTO locks vertical on dominant vertical move");
        nv_scroll_touch_up(&sc, 100, 60, 30);

        nv_scroll_init(&sc, &c);
        nv_scroll_touch_down(&sc, 100, 100, 0);
        nv_scroll_touch_move(&sc, 60, 100, 10);
        nv_scroll_touch_move(&sc, 30, 100, 20);
        CHECK(nv_scroll_axis_locked(&sc) == NV_SCROLL_AXIS_HORIZONTAL &&
              nv_scroll_offset(&sc) == 46,
              "AUTO locks horizontal on dominant horizontal move");
        nv_scroll_touch_up(&sc, 30, 100, 30);
    }

    /* --- 2. Clamp & delta accumulation at both bounds ----------------- */
    setup(&sc, 300, 1000);
    CHECK(nv_scroll_max_offset(&sc) == 700, "max_offset = content - viewport");
    scroll_by_touch(&sc, 500, 800, 500, 0, 10, 0, 100); /* shift 700 */
    CHECK(nv_scroll_offset(&sc) <= 700 && nv_scroll_offset(&sc) >= 0,
          "drag clamp keeps offset within [min,max]");
    setup(&sc, 300, 1000);
    {
        nv_scroll_config_t c;
        nv_scroll_config_default(&c);
        c.bounce = 0;
        c.max_offset = 700;
        c.viewport = 300;
        c.content = 1000;
        nv_scroll_init(&sc, &c);
        nv_scroll_touch_down(&sc, 500, 800, 0);
        nv_scroll_touch_move(&sc, 500, 700, 10); /* 100 -> offset 76 */
        nv_scroll_touch_move(&sc, 500, -500, 20); /* +1200 clamps at 700 */
        CHECK(nv_scroll_offset(&sc) == 700 && nv_scroll_overscroll(&sc) == 0,
              "bounce=0 clamps hard at max without overscroll");
        nv_scroll_touch_up(&sc, 500, -500, 30);
        CHECK(nv_scroll_state(&sc) == NV_SCROLL_STATE_IDLE,
              "no bounce when bounce=0");
    }

    /* --- 3. Touch down during fling cancels inertia, no snapback ------- */
    setup(&sc, 300, 3000);
    nv_scroll_touch_down(&sc, 500, 800, 0);
    nv_scroll_touch_move(&sc, 500, 700, 10);
    nv_scroll_touch_move(&sc, 500, 620, 20);
    nv_scroll_touch_move(&sc, 500, 550, 30);
    nv_scroll_touch_up(&sc, 500, 550, 35);
    CHECK(nv_scroll_state(&sc) == NV_SCROLL_STATE_FLING &&
          nv_scroll_velocity(&sc) > 0, "fast drag starts fling");
    int before_catch = nv_scroll_offset(&sc);
    nv_scroll_tick(&sc, 16);
    int mid_fling = nv_scroll_offset(&sc);
    CHECK(mid_fling > before_catch, "fling advances offset");
    nv_scroll_tick(&sc, 16);
    int mid2 = nv_scroll_offset(&sc);
    CHECK(nv_scroll_touch_down(&sc, 500, 500, 100) == 1,
          "touch down accepted during fling");
    CHECK(nv_scroll_state(&sc) == NV_SCROLL_STATE_DOWN &&
          nv_scroll_velocity(&sc) == 0,
          "touch down cancels fling immediately");
    int caught = nv_scroll_offset(&sc);
    CHECK(caught == nv_scroll_offset(&sc) && caught >= mid2,
          "offset stays at caught position (no snapback)");
    CHECK(nv_scroll_tick(&sc, 16) == 0 && nv_scroll_offset(&sc) == caught,
          "no residual inertia after touch down");
    nv_scroll_touch_move(&sc, 500, 470, 110);
    nv_scroll_touch_move(&sc, 500, 440, 120);
    CHECK(nv_scroll_offset(&sc) > caught,
          "new drag starts from caught offset, follows finger");
    nv_scroll_touch_up(&sc, 500, 440, 200);

    /* --- 4. Gesture arbiter: edge guards / viewport rect --------------- */
    setup(&sc, 600, 2000);
    nv_scroll_set_viewport_rect(&sc, 0, 0, 1080, 2000);
    nv_scroll_set_guard(&sc, 90, 90, 150, 150);
    CHECK(nv_scroll_claim(&sc, 40, 800) == NV_SCROLL_CLAIM_REJECTED,
          "left system edge guard rejects scroll");
    CHECK(nv_scroll_claim(&sc, 1050, 800) == NV_SCROLL_CLAIM_REJECTED,
          "right system edge guard rejects scroll");
    CHECK(nv_scroll_claim(&sc, 540, 50) == NV_SCROLL_CLAIM_REJECTED,
          "top status/Control Center guard rejects scroll");
    CHECK(nv_scroll_claim(&sc, 540, 1960) == NV_SCROLL_CLAIM_REJECTED,
          "bottom gesture guard rejects scroll");
    CHECK(nv_scroll_claim(&sc, 540, 800) == NV_SCROLL_CLAIM_ACCEPTED,
          "middle content area accepted for scrolling");
    CHECK(nv_scroll_claim(&sc, 540, 2050) == NV_SCROLL_CLAIM_NONE,
          "point outside viewport is not claimed");
    CHECK(nv_scroll_touch_down(&sc, 40, 800, 0) == 0,
          "touch_down in guard leaves touch to system gesture");

    /* --- 5. Nested scroll: child edge hands remainder to parent -------- */
    {
        nv_scroll_t child, parent;
        nv_scroll_config_t cc, pc;
        nv_scroll_config_default(&cc);
        cc.viewport = 300;
        cc.content = 600;
        cc.max_offset = 300;
        cc.bounce = 1;
        nv_scroll_config_default(&pc);
        pc.viewport = 300;
        pc.content = 1200;
        pc.max_offset = 900;
        nv_scroll_init(&child, &cc);
        nv_scroll_set_metrics(&child, 300, 600);
        nv_scroll_init(&parent, &pc);
        nv_scroll_set_metrics(&parent, 300, 1200);
        nv_scroll_set_parent(&child, &parent);

        nv_scroll_touch_down(&child, 500, 800, 0);
        nv_scroll_touch_move(&child, 500, 700, 10); /* 76 */
        CHECK(nv_scroll_offset(&child) == 76 && nv_scroll_offset(&parent) == 0,
              "nested: child consumes while not at edge");
        nv_scroll_touch_move(&child, 500, 400, 20); /* +300 -> child max 300, excess */
        CHECK(nv_scroll_offset(&child) == 300 && nv_scroll_offset(&parent) > 0,
              "nested: child clamps at max and remainder goes to parent");
        int parent_mid = nv_scroll_offset(&parent);
        CHECK(parent_mid > 0 && nv_scroll_overscroll(&child) == 0,
              "nested: child does not overscroll while parent can consume");
        nv_scroll_touch_move(&child, 500, 300, 30);
        CHECK(nv_scroll_offset(&child) == 300 &&
              nv_scroll_offset(&parent) > parent_mid,
              "nested: continued drag moves parent");
        nv_scroll_touch_up(&child, 500, 300, 35);
        CHECK(nv_scroll_is_animating(&parent) || nv_scroll_is_animating(&child) ||
              nv_scroll_state(&parent) == NV_SCROLL_STATE_IDLE,
              "nested: release finalizes chain");
        /* clean state */
        nv_scroll_touch_cancel(&child);
    }

    /* nested reverse: parent should not move until child at edge */
    {
        nv_scroll_t child, parent;
        nv_scroll_config_t cc, pc;
        nv_scroll_config_default(&cc);
        cc.viewport = 200; cc.content = 800; cc.max_offset = 600;
        nv_scroll_config_default(&pc);
        pc.viewport = 200; pc.content = 800; pc.max_offset = 600;
        nv_scroll_init(&child, &cc);
        nv_scroll_set_metrics(&child, 200, 800);
        nv_scroll_init(&parent, &pc);
        nv_scroll_set_metrics(&parent, 200, 800);
        nv_scroll_set_parent(&child, &parent);
        nv_scroll_set_offset(&child, 100);
        nv_scroll_touch_down(&child, 500, 600, 0);
        nv_scroll_touch_move(&child, 500, 500, 10);
        CHECK(nv_scroll_offset(&parent) == 0 &&
              nv_scroll_offset(&child) > 100,
              "nested: reversed drag stays in child");
        nv_scroll_touch_cancel(&child);
    }

    /* --- 6. Frame-rate independent fling & bounce ---------------------- */
    {
        nv_scroll_t a, b;
        setup(&a, 300, 10000);
        setup(&b, 300, 10000);
        a.cfg.bounce = b.cfg.bounce = 0; /* pure deceleration comparison */
        nv_scroll_touch_down(&a, 500, 800, 0);
        nv_scroll_touch_move(&a, 500, 700, 10);
        nv_scroll_touch_move(&a, 500, 600, 20);
        nv_scroll_touch_move(&a, 500, 500, 30);
        nv_scroll_touch_up(&a, 500, 500, 35);
        int v0 = nv_scroll_velocity(&a);
        CHECK(nv_scroll_state(&a) == NV_SCROLL_STATE_FLING && v0 > 0,
              "fling velocity sampled from last movement");
        /* copy exact motion state to b */
        nv_scroll_init(&b, &a.cfg);
        nv_scroll_set_metrics(&b, 300, 10000);
        nv_scroll_set_offset(&b, nv_scroll_offset(&a));
        b.state = NV_SCROLL_STATE_FLING;
        b.velocity = a.velocity;
        b.frac_q8 = a.frac_q8;
        run_until_idle(&a, 17);
        run_until_idle(&b, 8);
        int da = nv_scroll_offset(&a) - nv_scroll_offset(&b);
        if (da < 0) da = -da;
        CHECK(da <= 2, "60Hz (17ms) and 120Hz (8ms) flings end within 2px");
        CHECK(nv_scroll_offset(&a) > 0, "fling distance positive");

        /* heavy stall frame clamped by max_frame_dt_ms */
        setup(&a, 300, 10000);
        a.state = NV_SCROLL_STATE_FLING;
        a.velocity = 3000;
        a.cfg.max_frame_dt_ms = 32;
        nv_scroll_tick(&a, 500);
        CHECK(nv_scroll_offset(&a) < 200,
              "stalled frame dt clamped to max_frame_dt_ms");
    }

    /* overscroll elastic + bounce back at top edge */
    {
        nv_scroll_t o;
        setup(&o, 300, 1000);
        nv_scroll_touch_down(&o, 500, 200, 0);
        nv_scroll_touch_move(&o, 500, 300, 10); /* pull down at min */
        nv_scroll_touch_move(&o, 500, 400, 20);
        CHECK(nv_scroll_offset(&o) == 0 && nv_scroll_overscroll(&o) < 0,
              "overscroll keeps logical offset clamped, visual negative at top");
        CHECK(nv_scroll_visual_offset(&o) < 0,
              "visual offset includes elastic overscroll");
        nv_scroll_touch_up(&o, 500, 400, 30);
        CHECK(nv_scroll_state(&o) == NV_SCROLL_STATE_BOUNCE,
              "release at overscroll starts bounce");
        run_until_idle(&o, 16);
        CHECK(nv_scroll_state(&o) == NV_SCROLL_STATE_IDLE &&
              nv_scroll_offset(&o) == 0 && nv_scroll_overscroll(&o) == 0,
              "bounce settles back to boundary");
    }

    /* fling into bottom boundary triggers bounce and settles at max */
    {
        nv_scroll_t f;
        setup(&f, 300, 800);
        nv_scroll_set_offset(&f, 350);
        f.state = NV_SCROLL_STATE_FLING;
        f.velocity = 5000;
        f.cfg.bounce = 1;
        run_until_idle(&f, 16);
        CHECK(nv_scroll_offset(&f) == 500 && nv_scroll_overscroll(&f) == 0,
              "fling hitting bottom bounces and settles at max_offset");
    }

    /* --- 7. Anchor / reflow on content changes & rotation -------------- */
    {
        nv_scroll_t r;
        setup(&r, 300, 1000);
        nv_scroll_set_offset(&r, 200);
        nv_scroll_anchor_save(&r, 500); /* 500-200 = screen 300 */
        int no = nv_scroll_reflow(&r, 300, 1200, 560);
        CHECK(no == 260 && nv_scroll_offset(&r) == 260,
              "reflow keeps anchored item at same viewport coordinate");
        CHECK(nv_scroll_visual_offset(&r) == 260, "reflow offset is clamped/clean");
        /* rotation viewport change with anchor */
        nv_scroll_anchor_save(&r, 560); /* 560-260 = 300 */
        no = nv_scroll_reflow(&r, 500, 1500, 800);
        CHECK(no == 500 && nv_scroll_offset(&r) == 500,
              "rotation reflow preserves anchor viewport offset");
        /* resize without anchor preserves top offset and clamps */
        nv_scroll_resize(&r, 300, 1200);
        CHECK(nv_scroll_offset(&r) == 500, "resize keeps valid offset");
        nv_scroll_resize(&r, 300, 700);
        CHECK(nv_scroll_offset(&r) == 400, "shrink clamps offset to new max");
        nv_scroll_resize(&r, 800, 700);
        CHECK(nv_scroll_offset(&r) == 0, "content smaller than viewport -> max 0");
    }

    /* --- 8. Viewport culling / recycled slots -------------------------- */
    {
        nv_scroll_t v;
        setup(&v, 300, 1000);
        int first = -1, last = -1;
        int n = nv_scroll_visible_range_uniform(&v, 50, 10, 100, 0,
                                                &first, &last);
        CHECK(first == 0 && last == 5 && n == 5,
              "uniform culling: viewport [0,300) sees items 0..4");
        nv_scroll_set_offset(&v, 110); /* item 0 [0,50), 1 [60,110), 2 [120,170) */
        nv_scroll_visible_range_uniform(&v, 50, 10, 100, 0, &first, &last);
        CHECK(first == 2 && last == 7,
              "uniform culling start respects spacing and item ends");
        nv_scroll_set_offset(&v, 0);
        nv_scroll_visible_range_uniform(&v, 50, 10, 100, 50, &first, &last);
        CHECK(first == 0 && last == 6,
              "overscan includes one buffered item past viewport");
        nv_scroll_set_offset(&v, 200);
        int ext[4] = {100, 200, 50, 80};
        nv_scroll_config_t vc;
        nv_scroll_config_default(&vc);
        vc.viewport = 150;
        vc.content = 470;
        nv_scroll_init(&v, &vc);
        nv_scroll_set_offset(&v, 120);
        n = nv_scroll_visible_range_var(&v, ext, 4, 10, 0, &first, &last);
        CHECK(first == 1 && last == 2 && n == 1,
              "variable culling finds the one intersecting variable-height item");
        CHECK(nv_scroll_recycled_slot(0, 4) == 0 &&
              nv_scroll_recycled_slot(5, 4) == 1 &&
              nv_scroll_recycled_slot(4, 4) == 0,
              "recycled slot wraps modulo pool capacity");
    }

    /* --- 9. Frame pacer ------------------------------------------------ */
    {
        nv_scroll_pacer_t p60, p120;
        nv_scroll_pacer_init(&p60, 60, 0);
        CHECK(nv_scroll_pacer_wait_us(&p60, 0) == 16666 ||
              nv_scroll_pacer_wait_us(&p60, 0) == 16667,
              "60 Hz pacer wait ~16.67ms");
        nv_scroll_pacer_advance(&p60, 20000);
        CHECK(nv_scroll_pacer_wait_us(&p60, 20000) == 13333 ||
              nv_scroll_pacer_wait_us(&p60, 20000) == 13332,
              "pacer advances to next frame deadline");
        nv_scroll_pacer_init(&p120, 120, 0);
        CHECK(nv_scroll_pacer_wait_us(&p120, 0) == 8333,
              "120 Hz pacer wait ~8.33ms");
        CHECK(nv_scroll_frame_interval_us(&sc) == 16666 ||
              nv_scroll_frame_interval_us(&sc) == 16667,
              "scroll frame interval follows refresh_hz");
        nv_scroll_set_refresh_hz(&sc, 120);
        CHECK(nv_scroll_frame_interval_us(&sc) == 8333,
              "refresh_hz switch updates frame interval");
    }

    /* --- 10. work_allowed / scrolling state ---------------------------- */
    {
        nv_scroll_t w;
        setup(&w, 300, 1000);
        CHECK(nv_scroll_work_allowed(&w) == 1, "idle allows background work");
        nv_scroll_touch_down(&w, 500, 800, 0);
        nv_scroll_touch_move(&w, 500, 760, 10);
        CHECK(nv_scroll_is_dragging(&w) && nv_scroll_is_scrolling(&w) &&
              !nv_scroll_work_allowed(&w),
              "dragging marks scrolling and blocks heavy work");
        w.state = NV_SCROLL_STATE_FLING;
        w.velocity = 1000;
        CHECK(nv_scroll_is_animating(&w) && !nv_scroll_work_allowed(&w),
              "fling marks animating and blocks heavy work");
        nv_scroll_cancel_motion(&w);
        CHECK(nv_scroll_state(&w) == NV_SCROLL_STATE_IDLE &&
              nv_scroll_work_allowed(&w),
              "cancel_motion returns to idle and allows work");
    }

    if (fails == 0)
        printf("SCROLL_TEST_PASS\n");
    else
        printf("SCROLL_TEST_FAIL fails=%d\n", fails);
    return fails ? 1 : 0;
}
