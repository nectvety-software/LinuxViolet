/* NovaLinux scrolling engine (org.novalinux.scrolling)
 *
 * Shared touch/gesture + physics + frame-pacing + viewport-culling library
 * for scrollable OS surfaces and apps.  It owns:
 *   - touch slop and axis lock (a tap stays a tap; a swipe locks one axis);
 *   - per-event delta accumulation with clamped [min_offset,max_offset];
 *   - immediate fling cancellation when a new touch goes down;
 *   - velocity sampling from recent movement, exponential fling deceleration
 *     and optional elastic overscroll/bounce;
 *   - nested scroll chains (child consumes until its edge, remainder to parent);
 *   - content/viewport metrics updates with an anchor so layout changes or
 *     rotation keep the reference item in place;
 *   - visible-range calculation for item/view recycling and viewport culling;
 *   - a small VSync frame pacer for 60/120 Hz UI loops.
 *
 * The engine is pure C (no DRM/UI dependency) so shell, C apps, the QEAF
 * runtime and Rust front-ends can all link the same static archive.
 */
#ifndef NOVA_SCROLL_H
#define NOVA_SCROLL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_SCROLL_COMPONENT_VERSION "0.1.0"

/* Axis configuration.  AUTO chooses the dominant axis when touch slop is
 * crossed; VERTICAL/HORIZONTAL reject gestures whose dominant axis differs. */
enum {
    NV_SCROLL_AXIS_AUTO = 0,
    NV_SCROLL_AXIS_VERTICAL = 1,
    NV_SCROLL_AXIS_HORIZONTAL = 2
};

enum {
    NV_SCROLL_STATE_IDLE = 0,
    NV_SCROLL_STATE_DOWN,
    NV_SCROLL_STATE_DRAGGING,
    NV_SCROLL_STATE_FLING,
    NV_SCROLL_STATE_BOUNCE,
    NV_SCROLL_STATE_REJECTED
};

/* nv_scroll_claim()/touch_down() touch routing result:
 * NONE = point is outside the configured viewport rect,
 * ACCEPTED = scrollable content owns the touch,
 * REJECTED = point is in a system edge guard (leave it for system gestures). */
enum {
    NV_SCROLL_CLAIM_NONE = 0,
    NV_SCROLL_CLAIM_ACCEPTED = 1,
    NV_SCROLL_CLAIM_REJECTED = 2
};

typedef struct nv_scroll_config {
    int axis;                  /* NV_SCROLL_AXIS_* */
    int touch_slop;            /* px before a drag is recognized (default 24) */
    int min_offset;            /* logical scroll range lower bound (default 0) */
    int max_offset;            /* upper bound (set by set_metrics/set_range) */
    int viewport;              /* viewport extent along the axis (px) */
    int content;               /* total content extent along the axis (px) */
    int friction_x1000;        /* exponential friction per second x1000 (4.2) */
    int min_fling_velocity;    /* px/s needed to start a fling (default 400) */
    int max_fling_velocity;    /* px/s velocity clamp (default 12000) */
    int stop_velocity;         /* px/s below which fling stops (default 40) */
    int bounce;                /* 1 = elastic overscroll + settle, 0 = clamp */
    int bounce_omega_x1000;    /* bounce spring omega per second x1000 (18) */
    int bounce_scale;          /* % of release velocity transferred to bounce */
    int max_overscroll;        /* px; 0 = auto (viewport/3) */
    int refresh_hz;            /* frame pacing target, e.g. 60 or 120 */
    int max_frame_dt_ms;       /* clamp a stalled frame's dt (default 50) */
    /* System gesture edge guards, relative to the viewport rect (px). */
    int guard_left, guard_right, guard_top, guard_bottom;
    /* Optional touch ownership rectangle; w/h <= 0 disables both the rect
     * check and edge guards. */
    int viewport_x, viewport_y, viewport_w, viewport_h;
} nv_scroll_config_t;

typedef struct nv_scroll_sample {
    int64_t t_ms;
    int value;
} nv_scroll_sample_t;

/* Public state container; fields are managed by the functions below. */
typedef struct nv_scroll {
    nv_scroll_config_t cfg;
    int offset;                /* logical offset, always clamped to bounds */
    int frac_q8;               /* sub-pixel remainder of the fling */
    int overscroll;            /* elastic visual excess (signed px) */
    int raw_overscroll;        /* un-rubber-banded drag excess */
    int velocity;              /* px/s: fling velocity or bounce spring speed */
    int state;                 /* NV_SCROLL_STATE_* */
    int axis_locked;           /* 0 none, 1 vertical, 2 horizontal */
    int touch_active;
    int touch_x, touch_y;      /* down position (top scroller) */
    int last_pos;              /* last coordinate on the locked axis */
    int rejected;              /* axis-lock rejected this touch */
    int64_t last_move_ms;
    int have_move_ms;
    nv_scroll_sample_t samples[8];
    int sample_count;
    int64_t bounce_elapsed_ms;
    int bounce_x0, bounce_v0;
    int anchor_valid;
    int64_t anchor_screen;
    struct nv_scroll *parent;  /* nested scroll parent (optional) */
} nv_scroll_t;

/* VSync-style frame pacer for a 60/120 Hz draw loop. */
typedef struct nv_scroll_pacer {
    int refresh_hz;
    int64_t next_us;
} nv_scroll_pacer_t;

void nv_scroll_config_default(nv_scroll_config_t *cfg);
void nv_scroll_init(nv_scroll_t *sc, const nv_scroll_config_t *cfg);

/* Metrics / range.  set_metrics recomputes max_offset = min_offset +
 * max(0, content - viewport) and clamps the logical offset. */
void nv_scroll_set_metrics(nv_scroll_t *sc, int viewport, int content);
void nv_scroll_set_range(nv_scroll_t *sc, int min_offset, int max_offset);
void nv_scroll_set_parent(nv_scroll_t *sc, nv_scroll_t *parent);
void nv_scroll_set_guard(nv_scroll_t *sc, int left, int right, int top,
                         int bottom);
void nv_scroll_set_viewport_rect(nv_scroll_t *sc, int x, int y, int w, int h);
void nv_scroll_set_refresh_hz(nv_scroll_t *sc, int hz);
int  nv_scroll_frame_interval_us(const nv_scroll_t *sc);

/* Touch arbitration/input.  Pass monotonic timestamps in milliseconds.
 * touch_down cancels any active fling/bounce immediately and preserves the
 * current offset.  Return 1 when the touch is accepted. */
int  nv_scroll_claim(const nv_scroll_t *sc, int x, int y);
int  nv_scroll_touch_down(nv_scroll_t *sc, int x, int y, int64_t t_ms);
int  nv_scroll_touch_move(nv_scroll_t *sc, int x, int y, int64_t t_ms);
int  nv_scroll_touch_up(nv_scroll_t *sc, int x, int y, int64_t t_ms);
void nv_scroll_touch_cancel(nv_scroll_t *sc);
int  nv_scroll_cancel_motion(nv_scroll_t *sc);

/* Advance physics by dt_ms; clamp dt to max_frame_dt_ms.  Returns 1 while
 * an animation is active or when this tick changed the visual position, so
 * callers know whether to repaint. */
int  nv_scroll_tick(nv_scroll_t *sc, int dt_ms);

/* Immediate programmatic scrolling (cancels fling/bounce). */
int  nv_scroll_scroll_to(nv_scroll_t *sc, int offset);
int  nv_scroll_set_offset(nv_scroll_t *sc, int offset);
int  nv_scroll_scroll_by(nv_scroll_t *sc, int delta);

/* Queries. */
int  nv_scroll_offset(const nv_scroll_t *sc);
int  nv_scroll_visual_offset(const nv_scroll_t *sc);
int  nv_scroll_overscroll(const nv_scroll_t *sc);
int  nv_scroll_velocity(const nv_scroll_t *sc);
int  nv_scroll_state(const nv_scroll_t *sc);
int  nv_scroll_axis_locked(const nv_scroll_t *sc);
int  nv_scroll_is_touching(const nv_scroll_t *sc);
int  nv_scroll_is_dragging(const nv_scroll_t *sc);
int  nv_scroll_is_scrolling(const nv_scroll_t *sc);
int  nv_scroll_is_animating(const nv_scroll_t *sc);
int  nv_scroll_work_allowed(const nv_scroll_t *sc);
int  nv_scroll_touch_rejected(const nv_scroll_t *sc);
int  nv_scroll_max_offset(const nv_scroll_t *sc);

/* Content changes / rotation: save an anchor content coordinate at the
 * current visual position, then update metrics and restore the anchor at
 * new_anchor_content_pos.  If no anchor was saved, resize clamps offset. */
void nv_scroll_anchor_save(nv_scroll_t *sc, int anchor_content_pos);
int  nv_scroll_reflow(nv_scroll_t *sc, int viewport, int content,
                      int new_anchor_content_pos);
int  nv_scroll_resize(nv_scroll_t *sc, int viewport, int content);

/* Viewport culling / view recycling helpers.  `last` is exclusive. */
int  nv_scroll_visible_range_uniform(const nv_scroll_t *sc, int item_extent,
                                     int spacing, int count, int overscan,
                                     int *first, int *last);
int  nv_scroll_visible_range_var(const nv_scroll_t *sc,
                                 const int *item_extents, int count,
                                 int spacing, int overscan, int *first,
                                 int *last);
int  nv_scroll_recycled_slot(int index, int pool_capacity);

/* Frame pacer (now_us and returned wait are microseconds). */
void nv_scroll_pacer_init(nv_scroll_pacer_t *p, int refresh_hz, int64_t now_us);
int  nv_scroll_pacer_wait_us(const nv_scroll_pacer_t *p, int64_t now_us);
void nv_scroll_pacer_advance(nv_scroll_pacer_t *p, int64_t now_us);

#ifdef __cplusplus
}
#endif

#endif
