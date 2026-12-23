/* NovaLinux Home Indicator (org.novalinux.home-indicator)
 *
 * Shared OS bottom gesture indicator + safe-area inset + input arbitration.
 * It is UI-toolkit independent (pure C): nova-ui uses it to draw the pill on
 * top of every app frame and to arbitrate bottom gestures, shell/VQE apps use
 * the same geometry for their own indicator, and native/QEAF apps use the
 * safe-area helpers to keep bottom content clear of the gesture bar.
 *
 * Gesture rules in the bottom gesture inset:
 *   - quick upward swipe past commit distance          -> HOME
 *   - upward swipe past commit + stationary hold       -> RECENTS (live via peek)
 *   - horizontal swipe along the bar (left/right)      -> NEXT_APP / PREV_APP
 * A touch that starts in the bottom inset belongs to the system candidate
 * while it moves beyond touch slop on the locked axis; callers should not
 * forward that drag to their scrolling list (nv_hi_claimed()).
 */
#ifndef NOVA_HOME_INDICATOR_H
#define NOVA_HOME_INDICATOR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NOVA_HOME_INDICATOR_COMPONENT_VERSION "0.1.0"

/* Geometry defaults in dp, based on a 360 dp short edge (unit = min(w,h)/360). */
enum {
    NV_HI_BAR_WIDTH_DP      = 134,
    NV_HI_BAR_HEIGHT_DP     = 5,
    NV_HI_BAR_BOTTOM_DP     = 8,
    NV_HI_SAFE_BOTTOM_DP    = 24,
    NV_HI_GESTURE_INSET_DP  = 57,
    NV_HI_TOUCH_SLOP_DP     = 10,
    NV_HI_COMMIT_DP         = 87,
    NV_HI_HORIZONTAL_SLOP_DP = 36,
    NV_HI_HOLD_MS           = 350,
    /* Stationary-finger tolerance. A resting finger on the violet panel still
     * reports a few pixels of jitter between samples; at 3 dp (9 px on a 1080
     * wide screen) that noise kept resetting the hold timer, so swipe-up +
     * hold turned into Home instead of Recents. A deliberate drag moves far
     * more than this inside the hold window, so Home is unaffected. */
    NV_HI_HOLD_SLOP_DP      = 12
};

enum {
    NV_HI_ACTION_NONE = 0,
    NV_HI_ACTION_HOME,
    NV_HI_ACTION_RECENTS,
    NV_HI_ACTION_PREV_APP,   /* swipe right along the bar -> newer/previous app */
    NV_HI_ACTION_NEXT_APP,   /* swipe left along the bar  -> older/next app */
    NV_HI_ACTION_CANCEL
};

enum {
    NV_HI_CLAIM_NONE = 0,
    NV_HI_CLAIM_APP,      /* point outside the bottom inset: content owns it */
    NV_HI_CLAIM_SYSTEM    /* point inside the bottom inset: system candidate */
};

enum {
    NV_HI_STATE_IDLE = 0,
    NV_HI_STATE_DOWN,
    NV_HI_STATE_VERTICAL,
    NV_HI_STATE_HORIZONTAL,
    NV_HI_STATE_HOLD
};

typedef struct nv_hi_config {
    int enabled;
    int bar_width_dp, bar_height_dp, bar_bottom_dp;
    int safe_bottom_dp;
    int gesture_inset_dp;
    int touch_slop_dp;
    int commit_dp;
    int horizontal_slop_dp;
    int hold_ms;
    int hold_slop_dp;
    /* Optional pixel overrides (0 = derive from dp * screen unit); used by
     * NovaGesture when gesture.conf overrides commit_px or hold_ms. */
    int gesture_inset_px;
    int touch_slop_px;
    int commit_px;
    int horizontal_slop_px;
} nv_hi_config_t;

typedef struct nv_hi_metrics {
    int w, h, unit;
    int bar_x, bar_y, bar_w, bar_h, bar_r;
    int safe_bottom;
    int content_bottom;
    int gesture_inset;
    int gesture_top;
    int touch_slop, commit, horizontal_slop, hold_slop;
} nv_hi_metrics_t;

/* Recent touch samples kept for the hold window: the finger counts as
 * holding when every sample of the last hold_ms fits in a small box, so a
 * resting finger's jitter cannot reset the hold clock (a deliberate drag
 * leaves the box). 48 samples cover 350 ms at 120 Hz with margin. */
#define NV_HI_HIST 48

typedef struct nv_hi_sample {
    int x, y;
    long long t;
} nv_hi_sample_t;

typedef struct nv_hi_gesture {
    nv_hi_config_t cfg;
    int w, h;
    int active;
    int sx, sy, cx, cy;
    long long t0, tlast, last_move_ms, cross_ms;
    int last_mx, last_my;
    int cross_x, cross_y;   /* finger position when it crossed commit */
    int axis;            /* 0 locking, 1 vertical, 2 horizontal */
    int claimed;         /* system owns the gesture */
    int crossed;         /* vertical distance passed commit */
    int horizontal_dir;  /* -1 next (left), +1 prev (right) */
    int hold_fired;
    int state;           /* NV_HI_STATE_* */
    int progress;        /* 0..100 */
    nv_hi_sample_t hist[NV_HI_HIST];
    int hist_n, hist_i;
} nv_hi_gesture_t;

void nv_hi_config_default(nv_hi_config_t *cfg);
int  nv_hi_scale_dp(int dp, int w, int h);

/* Compute all pixel geometry for the current logical screen. */
void nv_hi_metrics(const nv_hi_config_t *cfg, int w, int h, nv_hi_metrics_t *m);

/* Safe-area helpers (default config convenience wrappers included). */
int  nv_hi_safe_bottom_px(const nv_hi_config_t *cfg, int w, int h);
int  nv_hi_content_bottom(const nv_hi_config_t *cfg, int w, int h);
int  nv_hi_gesture_inset_px(const nv_hi_config_t *cfg, int w, int h);
int  nv_hi_default_safe_bottom(int w, int h);
int  nv_hi_default_content_bottom(int w, int h);
int  nv_hi_default_gesture_inset(int w, int h);
int  nv_hi_in_gesture_zone(const nv_hi_config_t *cfg, int x, int y, int w, int h);
int  nv_hi_in_bar_rect(const nv_hi_config_t *cfg, int x, int y, int w, int h);

/* Visual overlay.  Draws the bottom pill directly into the logical canvas;
 * auto_contrast samples the background and picks a dark pill on light
 * content or a light pill on dark content. Returns 0 when drawn, -1 when
 * disabled or no memory. */
int  nv_hi_draw_xrgb(uint32_t *pixels, int w, int h, int stride_px,
                     const nv_hi_config_t *cfg, int auto_contrast);
int  nv_hi_draw_rgb565(uint16_t *pixels, int w, int h, int stride_px,
                       const nv_hi_config_t *cfg, int auto_contrast);
int  nv_hi_draw_fb(void *mem, int w, int h, int stride_bytes, int rgb565,
                   const nv_hi_config_t *cfg);

/* Input arbitration.  Pass the logical screen size to touch_down; the
 * gesture keeps it for the rest of the touch.  touch_move returns 1 when
 * the system has claimed the drag (caller should suppress list scrolling
 * and drag dispatch). */
void nv_hi_gesture_init(nv_hi_gesture_t *g, const nv_hi_config_t *cfg);
int  nv_hi_touch_down(nv_hi_gesture_t *g, int x, int y, long long t_ms,
                      int w, int h);
int  nv_hi_touch_move(nv_hi_gesture_t *g, int x, int y, long long t_ms);
int  nv_hi_touch_up(nv_hi_gesture_t *g, int x, int y, long long t_ms);
int  nv_hi_peek(nv_hi_gesture_t *g, long long t_ms);
void nv_hi_cancel(nv_hi_gesture_t *g);
int  nv_hi_claimed(const nv_hi_gesture_t *g);
int  nv_hi_blocks_content(const nv_hi_gesture_t *g);
int  nv_hi_axis(const nv_hi_gesture_t *g);
int  nv_hi_progress(const nv_hi_gesture_t *g);
int  nv_hi_state(const nv_hi_gesture_t *g);
int  nv_hi_is_active(const nv_hi_gesture_t *g);
int  nv_hi_crossed(const nv_hi_gesture_t *g);
int  nv_hi_holding(const nv_hi_gesture_t *g, long long t_ms);
int  nv_hi_action_is_app_switch(int action);

#ifdef __cplusplus
}
#endif

#endif
