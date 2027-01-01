/* NovaGesture Core - navigation gesture recognition for NovaLinux.
 *
 * The engine is fed with touch samples (begin / move / end) and returns one
 * navigation action per touch sequence. It owns the activation zones, the
 * state machine and the arbitration between home, recents, back, top-edge
 * and app switching; apps keep getting normal touch events when the touch
 * does not start inside an activation zone.
 */
#ifndef NOVA_GESTURE_H
#define NOVA_GESTURE_H

#define NOVA_GESTURE_COMPONENT_VERSION "0.1.0"

#include <stdint.h>

enum {
    NG_NONE = 0,
    NG_HOME,
    NG_RECENTS,
    NG_BACK,
    NG_NOTIF,
    NG_APP_SWITCH,
    NG_CANCEL,
    NG_PREV_APP,   /* bottom bar swipe right: previous/newer recent app */
    NG_NEXT_APP    /* bottom bar swipe left: next/older recent app */
};

/* Recognized state of the current touch (exposed for animations). */
enum {
    NG_IDLE = 0,
    NG_TOUCH_STARTED,
    NG_TRACKING,
    NG_EDGE_DETECTED,
    NG_SWIPE_DETECTED,
    NG_HOLD_DETECTED,
    NG_GESTURE_COMMITTED,
    NG_GESTURE_CANCELLED
};

/* Which edge owns the current touch. */
enum { NG_ZONE_NONE = 0, NG_ZONE_BOTTOM, NG_ZONE_LEFT, NG_ZONE_RIGHT, NG_ZONE_TOP };

/* Gesture geometry thresholds. Values are in dp of the short edge:
 * unit = min(screen_w, screen_h) / 360, so on 1080x2340 unit = 3 px.
 * They are recomputed from the live logical screen on every rotation and
 * clamped to sensible fractions of that screen (see ng_* getters):
 *   edge_width           = 30 dp (~90 px)  left/right Back zones
 *   top_height           = 50 dp (~150 px) top Control Center pull zone
 *   bottom_height        = 57 dp (~171 px) bottom Home/Recents zone
 *   swipe_threshold side = 73 dp (~219 px) Back commit distance
 *   swipe_threshold top  = 80 dp (~240 px) Control Center commit distance
 *   swipe_threshold bot  = 87 dp (~261 px) Home/Recents commit distance
 *   recent_hold_ms       = 350 ms hold (stationary) after bottom threshold
 *   hold_move_slop       = 3 dp movement tolerance that resets the hold timer
 * Side edge swipes always map to Back; the bottom edge converts a quick
 * upward swipe into Home, a held swipe into Recent Apps and a horizontal
 * swipe along the bar into Prev/Next recent app (Home Indicator library). */
enum {
    NG_EDGE_DP = 30,
    NG_TOP_DP = 50,
    NG_BOTTOM_DP = 57,
    NG_COMMIT_SIDE_DP = 73,
    NG_COMMIT_TOP_DP = 80,
    NG_COMMIT_BOTTOM_DP = 87,
    NG_RECENT_HOLD_MS = 350,
    NG_HOLD_MOVE_DP = 12   /* see NV_HI_HOLD_SLOP_DP: panel jitter */
};

struct ng_config {
    int enabled;      /* master switch */
    int home;         /* bottom swipe up */
    int recents;      /* bottom swipe up and hold ~350 ms */
    int back;         /* side edge swipe (left/right) */
    int app_switch;   /* legacy gesture.conf field; side hold now stays Back */
    int left_edge;
    int right_edge;
    int top_edge;
    int edge_w;       /* side activation width in px, 0 = auto */
    int top_h;        /* top activation height in px, 0 = auto */
    int commit_px;    /* distance that confirms a gesture, 0 = auto */
    int hold_ms;      /* hold time that turns home into recents */
};

void ng_config_defaults(struct ng_config *c);
/* Reads /opt/state/gesture.conf over the defaults; returns 1 when a file
 * was found. Missing keys keep their default. */
int  ng_config_load(struct ng_config *c);
int  ng_config_save(const struct ng_config *c);

/* Screen geometry; call again on rotation. Rotated logical sw/sh swap the
 * edge axes; changing the size resets any in-flight gesture state. */
void ng_set_screen(int w, int h);
int  ng_edge_width(void);
int  ng_top_height(void);
int  ng_bottom_height(void);
int  ng_commit_distance(int zone);
int  ng_hold_ms(void);

/* Touch samples. t_ms is a monotonic millisecond clock; fingers is the
 * number of contacts (only single-finger navigation is recognized). */
void ng_begin(int x, int y, long long t_ms, int fingers);
void ng_move(int x, int y, long long t_ms);
int  ng_end(int x, int y, long long t_ms);
/* Query without ending the touch (live UI: peeking recents, app preview). */
int  ng_peek(long long t_ms);

int  ng_state(void);
int  ng_zone(void);
/* 0..100 progress of the committed direction, for pull animations. */
int  ng_progress(void);
/* 0..100 pull progress of a side swipe (back / app switch preview). */
int  ng_side_progress(void);
int  ng_holding(long long t_ms);

/* Multi-finger contact cancels navigation (pinch keeps working). */
void ng_set_multitouch(int multi);
void ng_cancel(void);
/* Re-read /opt/state/gesture.conf after the settings change. */
void ng_reload_config(void);

#endif
