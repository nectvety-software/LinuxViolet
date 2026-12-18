/* qeaf_visual_feedback.h - touch visual feedback for QEAF buttons.
 *
 * Five effects, all deterministic integer animation on the ABI v6 call table:
 *
 *   - scale down / bounce: 0.93 on press over 80 ms, springy return on release;
 *   - ripple / ink wave: a translucent circle from the touch point, clipped to
 *     the button's rounded rectangle;
 *   - highlight / overlay dim: a 15% white or black wash while held;
 *   - state morph: base <-> active colour, icon turn and bounce on toggle;
 *   - elevation / shadow shift: the button sinks one level while pressed.
 *
 * Everything is caller-driven: the app owns the state, passes now_ms, and
 * paints with the helpers here (there is no animation callback in the ABI).
 * The library never reads the framebuffer; it blends against the colours the
 * caller says are underneath, because blit_pixels is write-only.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_VISUAL_FEEDBACK_H
#define VQEAF_QEAF_VISUAL_FEEDBACK_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_api.h"

/* Q8 scale: 256 == 1.0. */
#define QEAF_VF_ONE 256
#define QEAF_VF_PRESS_SCALE 238     /* ~0.93 */
#define QEAF_VF_PRESS_MS 80u
#define QEAF_VF_RELEASE_MS 220u
#define QEAF_VF_RIPPLE_MS 360u
#define QEAF_VF_HIGHLIGHT_MS 60u
#define QEAF_VF_HIGHLIGHT_OUT_MS 120u
#define QEAF_VF_HIGHLIGHT_MAX 38u  /* 15% of 255 */
#define QEAF_VF_MORPH_MS 160u
#define QEAF_VF_RIPPLE_ALPHA 72u
#define QEAF_VF_GLOW_MS 180u
#define QEAF_VF_GLOW_RADIUS 44
#define QEAF_VF_GLOW_ALPHA 48u
#define QEAF_VF_SHIMMER_MS 300u
#define QEAF_VF_RIM_MS 120u
#define QEAF_VF_RIM_ALPHA 112u
#define QEAF_VF_TILT_MAX 6
#define QEAF_VF_MAGNETIC_MAX 4
#define QEAF_VF_JELLY_MS 260u
#define QEAF_VF_ICON_MS 220u
#define QEAF_VF_SPINNER_MS 900u
#define QEAF_VF_CHECK_MS 200u
#define QEAF_VF_HOLD_MS 400u

#define QEAF_VF_ICON_NONE 0u
#define QEAF_VF_ICON_WIFI 1u
#define QEAF_VF_ICON_SHAKE 2u
#define QEAF_VF_ICON_HALO 3u

#define QEAF_VF_TASK_IDLE 0u
#define QEAF_VF_TASK_LOADING 1u
#define QEAF_VF_TASK_DONE 2u

typedef struct {
    int32_t x, y, w, h;
    int32_t radius;
    uint16_t base;      /* background when inactive */
    uint16_t active;    /* background when toggled on */
    uint16_t ink;       /* ripple / highlight colour */
    uint16_t shadow;    /* shadow colour */
    uint8_t elevation;  /* rest elevation, 0..3 */
} qeaf_vf_style_t;

typedef struct {
    int32_t touch_x, touch_y;
    int32_t move_x, move_y;
    int32_t drag_x, drag_y;
    uint32_t down_ms;
    uint32_t up_ms;
    uint32_t morph_ms;
    uint32_t shimmer_ms;
    uint32_t icon_ms;
    uint32_t task_ms;
    uint32_t task_done_ms;
    uint16_t up_scale;
    uint8_t down;
    uint8_t toggled;
    uint8_t morph_on;
    uint8_t ripple_on;
    uint8_t shimmer_on;
    uint8_t icon_kind;
    uint8_t task;
    uint8_t enabled;
} qeaf_vf_state_t;

/* ---- integer maths ----------------------------------------------------- */
static inline uint16_t qeaf_vf_mix565(uint16_t a, uint16_t b, uint32_t amount)
{
    if(amount == 0u) return a;
    if(amount >= 256u) return b;
    int32_t ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
    int32_t br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
    int32_t r = ar + (br - ar) * (int32_t)amount / 256;
    int32_t g = ag + (bg - ag) * (int32_t)amount / 256;
    int32_t bl = ab + (bb - ab) * (int32_t)amount / 256;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

/* Floor integer square root, bit by bit (no libm). */
static inline uint32_t qeaf_vf_isqrt(uint32_t value)
{
    uint32_t root = 0;
    uint32_t bit = 1u << 30;
    while(bit > value) bit >>= 2;
    while(bit != 0u) {
        if(value >= root + bit) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

/* Quadratic ease-out in Q8: 0 -> 0, 256 -> 256, fast start. */
static inline uint32_t qeaf_vf_ease_out(uint32_t p)
{
    if(p >= 256u) return 256u;
    return (2u * 256u - p) * p / 256u;
}

static inline int32_t qeaf_vf_abs32(int32_t v)
{
    return v < 0 ? -v : v;
}

/* Shrinks a rect around its centre. */
static inline void qeaf_vf_scaled_rect(int32_t x, int32_t y, int32_t w,
                                        int32_t h, uint32_t scale_q8,
                                        int32_t *out_x, int32_t *out_y,
                                        int32_t *out_w, int32_t *out_h)
{
    int32_t nw = (int32_t)((int64_t)w * scale_q8 / QEAF_VF_ONE);
    int32_t nh = (int32_t)((int64_t)h * scale_q8 / QEAF_VF_ONE);
    if(nw < 1) nw = 1;
    if(nh < 1) nh = 1;
    if(out_x != NULL) *out_x = x + (w - nw) / 2;
    if(out_y != NULL) *out_y = y + (h - nh) / 2;
    if(out_w != NULL) *out_w = nw;
    if(out_h != NULL) *out_h = nh;
}

/* Non-uniform variant used by squash & stretch. */
static inline void qeaf_vf_scaled_rect_xy(int32_t x, int32_t y, int32_t w,
                                         int32_t h, uint32_t scale_x,
                                         uint32_t scale_y, int32_t *out_x,
                                         int32_t *out_y, int32_t *out_w,
                                         int32_t *out_h)
{
    int32_t nw = (int32_t)((int64_t)w * scale_x / QEAF_VF_ONE);
    int32_t nh = (int32_t)((int64_t)h * scale_y / QEAF_VF_ONE);
    if(nw < 1) nw = 1;
    if(nh < 1) nh = 1;
    if(out_x != NULL) *out_x = x + (w - nw) / 2;
    if(out_y != NULL) *out_y = y + (h - nh) / 2;
    if(out_w != NULL) *out_w = nw;
    if(out_h != NULL) *out_h = nh;
}

static inline int32_t qeaf_vf_scale_i32(int32_t value, uint32_t scale_q8)
{
    return (int32_t)((int64_t)value * scale_q8 / QEAF_VF_ONE);
}

static inline qeaf_vf_style_t qeaf_vf_style(int32_t x, int32_t y, int32_t w,
                                           int32_t h, int32_t radius,
                                           uint16_t base, uint16_t active,
                                           uint16_t ink, uint16_t shadow,
                                           uint8_t elevation)
{
    qeaf_vf_style_t style;
    style.x = x;
    style.y = y;
    style.w = w;
    style.h = h;
    style.radius = radius;
    style.base = base;
    style.active = active;
    style.ink = ink;
    style.shadow = shadow;
    style.elevation = elevation > 3u ? 3u : elevation;
    return style;
}

static inline void qeaf_vf_init(qeaf_vf_state_t *state)
{
    if(state == NULL) return;
    for(size_t i = 0; i < sizeof(*state); i++) ((uint8_t *)state)[i] = 0;
    state->enabled = 1;
    state->up_scale = QEAF_VF_ONE;
}

/* ---- animation clock --------------------------------------------------- */
/* Press: 256 -> 238 with a quadratic ease-out. */
static inline uint32_t qeaf_vf_press_scale(uint32_t held_ms)
{
    if(held_ms >= QEAF_VF_PRESS_MS) return QEAF_VF_PRESS_SCALE;
    uint32_t p = held_ms * 256u / QEAF_VF_PRESS_MS;
    uint32_t ease = qeaf_vf_ease_out(p);
    return 256u - (uint32_t)(256 - QEAF_VF_PRESS_SCALE) * ease / 256u;
}

/* 256 at rest; dips on press; overshoots slightly then settles on release. */
static inline uint32_t qeaf_vf_scale_q8(const qeaf_vf_state_t *state,
                                        uint32_t now_ms)
{
    if(state == NULL) return QEAF_VF_ONE;
    if(state->down) return qeaf_vf_press_scale(now_ms - state->down_ms);
    uint32_t t = now_ms - state->up_ms;
    if(t >= QEAF_VF_RELEASE_MS) return QEAF_VF_ONE;
    uint32_t p = t * 256u / QEAF_VF_RELEASE_MS;
    int32_t base = (int32_t)state->up_scale +
                   ((QEAF_VF_ONE - (int32_t)state->up_scale) * (int32_t)p) / 256;
    int32_t bump = (int32_t)(12u * p * (256u - p) / 16384u);
    return (uint32_t)(base + bump);
}

static inline void qeaf_vf_down(qeaf_vf_state_t *state, int32_t x, int32_t y,
                                uint32_t now_ms)
{
    if(state == NULL || !state->enabled) return;
    state->down = 1;
    state->down_ms = now_ms;
    state->touch_x = x;
    state->touch_y = y;
    state->move_x = x;
    state->move_y = y;
    state->drag_x = 0;
    state->drag_y = 0;
    state->ripple_on = 1;
    state->up_scale = QEAF_VF_ONE;
}

/* Finger moved while held: feeds tilt, glow follow and the magnetic icon. */
static inline void qeaf_vf_move(qeaf_vf_state_t *state, int32_t x, int32_t y)
{
    if(state == NULL || !state->down) return;
    state->move_x = x;
    state->move_y = y;
    state->drag_x = x - state->touch_x;
    state->drag_y = y - state->touch_y;
}

static inline void qeaf_vf_up(qeaf_vf_state_t *state, uint32_t now_ms)
{
    if(state == NULL || !state->down) return;
    state->up_scale = (uint16_t)qeaf_vf_scale_q8(state, now_ms);
    state->down = 0;
    state->up_ms = now_ms;
}

static inline int qeaf_vf_pressed(const qeaf_vf_state_t *state)
{
    return state != NULL && state->down != 0;
}

/* ---- state morph ------------------------------------------------------- */
static inline void qeaf_vf_toggle(qeaf_vf_state_t *state, uint32_t now_ms)
{
    if(state == NULL || !state->enabled) return;
    state->toggled = state->toggled ? 0u : 1u;
    state->morph_on = 1;
    state->morph_ms = now_ms;
    state->shimmer_on = 1;
    state->shimmer_ms = now_ms;
}

/* 0..256 morph progress; 256 when no morph has run or it finished. */
static inline uint32_t qeaf_vf_morph(const qeaf_vf_state_t *state,
                                    uint32_t now_ms)
{
    if(state == NULL || !state->morph_on) return 256u;
    uint32_t t = now_ms - state->morph_ms;
    if(t >= QEAF_VF_MORPH_MS) return 256u;
    return t * 256u / QEAF_VF_MORPH_MS;
}

static inline uint16_t qeaf_vf_surface_color(const qeaf_vf_style_t *style,
                                            int toggled, uint32_t morph)
{
    if(style == NULL) return 0;
    return toggled ? qeaf_vf_mix565(style->base, style->active, morph)
                   : qeaf_vf_mix565(style->active, style->base, morph);
}

/* Icon turns a quarter circle while morphing, and bounces in the middle. */
static inline uint32_t qeaf_vf_icon_turn(const qeaf_vf_state_t *state,
                                        uint32_t now_ms)
{
    if(state == NULL || !state->morph_on) return 0;
    uint32_t p = qeaf_vf_morph(state, now_ms);
    return state->toggled ? p : 256u - p;
}

static inline uint32_t qeaf_vf_icon_scale_q8(const qeaf_vf_state_t *state,
                                            uint32_t now_ms)
{
    uint32_t p = qeaf_vf_morph(state, now_ms);
    if(p >= 256u) return 256u;
    return 256u + 40u * p * (256u - p) / 16384u;
}

/* ---- highlight --------------------------------------------------------- */
static inline uint8_t qeaf_vf_highlight_alpha(const qeaf_vf_state_t *state,
                                             uint32_t now_ms)
{
    if(state == NULL) return 0;
    if(state->down) {
        uint32_t t = now_ms - state->down_ms;
        if(t >= QEAF_VF_HIGHLIGHT_MS) return (uint8_t)QEAF_VF_HIGHLIGHT_MAX;
        return (uint8_t)(QEAF_VF_HIGHLIGHT_MAX * t / QEAF_VF_HIGHLIGHT_MS);
    }
    uint32_t t = now_ms - state->up_ms;
    if(t >= QEAF_VF_HIGHLIGHT_OUT_MS) return 0;
    return (uint8_t)(QEAF_VF_HIGHLIGHT_MAX *
                     (QEAF_VF_HIGHLIGHT_OUT_MS - t) / QEAF_VF_HIGHLIGHT_OUT_MS);
}

static inline uint8_t qeaf_vf_elevation(const qeaf_vf_state_t *state,
                                        const qeaf_vf_style_t *style)
{
    if(style == NULL) return 0;
    if(state != NULL && state->down && style->elevation > 0u)
        return (uint8_t)(style->elevation - 1u);
    return style->elevation;
}

/* ---- ripple ------------------------------------------------------------ */
static inline int32_t qeaf_vf_ripple_max_radius(const qeaf_vf_style_t *style,
                                               int32_t ox, int32_t oy)
{
    int32_t dx, dy;
    if(style == NULL) return 0;
    dx = qeaf_vf_abs32(ox - style->x);
    if(qeaf_vf_abs32(ox - (style->x + style->w)) > dx)
        dx = qeaf_vf_abs32(ox - (style->x + style->w));
    dy = qeaf_vf_abs32(oy - style->y);
    if(qeaf_vf_abs32(oy - (style->y + style->h)) > dy)
        dy = qeaf_vf_abs32(oy - (style->y + style->h));
    return (int32_t)qeaf_vf_isqrt((uint32_t)(dx * dx + dy * dy));
}

static inline int32_t qeaf_vf_ripple_radius(const qeaf_vf_state_t *state,
                                           uint32_t now_ms,
                                           int32_t max_radius)
{
    if(state == NULL || !state->ripple_on) return 0;
    uint32_t t = now_ms - state->down_ms;
    if(t >= QEAF_VF_RIPPLE_MS) return max_radius;
    uint32_t p = t * 256u / QEAF_VF_RIPPLE_MS;
    return (int32_t)((int64_t)max_radius * qeaf_vf_ease_out(p) / 256);
}

static inline uint8_t qeaf_vf_ripple_alpha(const qeaf_vf_state_t *state,
                                          uint32_t now_ms)
{
    if(state == NULL || !state->ripple_on) return 0;
    uint32_t t = now_ms - state->down_ms;
    if(t >= QEAF_VF_RIPPLE_MS) return 0;
    uint32_t p = t * 256u / QEAF_VF_RIPPLE_MS;
    return (uint8_t)(QEAF_VF_RIPPLE_ALPHA * (256u - p) / 256u);
}

/* ---- premium micro-interactions ---------------------------------------- */
static inline int32_t qeaf_vf_clamp32(int32_t v, int32_t lo, int32_t hi)
{
    if(v < lo) return lo;
    if(v > hi) return hi;
    return v;
}

/* Press tilt toward the finger, in pixels of bias (2-4 degrees visually). */
static inline int32_t qeaf_vf_tilt_x(const qeaf_vf_state_t *state,
                                    const qeaf_vf_style_t *style)
{
    if(state == NULL || style == NULL || !state->down) return 0;
    int32_t half = style->w / 2 + 1;
    return qeaf_vf_clamp32(state->drag_x * QEAF_VF_TILT_MAX / half,
                           -QEAF_VF_TILT_MAX, QEAF_VF_TILT_MAX);
}

static inline int32_t qeaf_vf_tilt_y(const qeaf_vf_state_t *state,
                                    const qeaf_vf_style_t *style)
{
    if(state == NULL || style == NULL || !state->down) return 0;
    int32_t half = style->h / 2 + 1;
    return qeaf_vf_clamp32(state->drag_y * QEAF_VF_TILT_MAX / half,
                           -QEAF_VF_TILT_MAX, QEAF_VF_TILT_MAX);
}

/* Icon parallax: the glyph follows the finger, the surface does not. */
static inline int32_t qeaf_vf_icon_dx(const qeaf_vf_state_t *state,
                                     const qeaf_vf_style_t *style)
{
    if(state == NULL || style == NULL || !state->down) return 0;
    int32_t half = style->w / 2 + 1;
    return qeaf_vf_clamp32(state->drag_x * QEAF_VF_MAGNETIC_MAX / half,
                           -QEAF_VF_MAGNETIC_MAX, QEAF_VF_MAGNETIC_MAX);
}

static inline int32_t qeaf_vf_icon_dy(const qeaf_vf_state_t *state,
                                     const qeaf_vf_style_t *style)
{
    if(state == NULL || style == NULL || !state->down) return 0;
    int32_t half = style->h / 2 + 1;
    return qeaf_vf_clamp32(state->drag_y * QEAF_VF_MAGNETIC_MAX / half,
                           -QEAF_VF_MAGNETIC_MAX, QEAF_VF_MAGNETIC_MAX);
}

/* Glow centre follows the finger but stays far enough inside the button that
 * the radial blob never needs clipping. */
static inline int32_t qeaf_vf_glow_x(const qeaf_vf_state_t *state,
                                    const qeaf_vf_style_t *style)
{
    if(style == NULL) return 0;
    int32_t radius = QEAF_VF_GLOW_RADIUS;
    if(radius > style->w / 2) radius = style->w / 2;
    int32_t x = state != NULL && state->down ? state->move_x
              : state != NULL ? state->touch_x : style->x + style->w / 2;
    if(x < style->x + radius) x = style->x + radius;
    if(x > style->x + style->w - radius) x = style->x + style->w - radius;
    return x;
}

static inline int32_t qeaf_vf_glow_y(const qeaf_vf_state_t *state,
                                    const qeaf_vf_style_t *style)
{
    if(style == NULL) return 0;
    int32_t radius = QEAF_VF_GLOW_RADIUS;
    if(radius > style->h / 2) radius = style->h / 2;
    int32_t y = state != NULL && state->down ? state->move_y
              : state != NULL ? state->touch_y : style->y + style->h / 2;
    if(y < style->y + radius) y = style->y + radius;
    if(y > style->y + style->h - radius) y = style->y + style->h - radius;
    return y;
}

static inline uint8_t qeaf_vf_glow_alpha(const qeaf_vf_state_t *state,
                                        uint32_t now_ms)
{
    if(state == NULL) return 0;
    uint32_t t = state->down ? now_ms - state->down_ms
                            : now_ms - state->up_ms;
    if(t >= QEAF_VF_GLOW_MS) return 0;
    return (uint8_t)(QEAF_VF_GLOW_ALPHA * (QEAF_VF_GLOW_MS - t) /
                     QEAF_VF_GLOW_MS);
}

/* Sheen sweep progress 0..256 (256 = not running), started by toggle(). */
static inline uint32_t qeaf_vf_shimmer_progress(const qeaf_vf_state_t *state,
                                               uint32_t now_ms)
{
    if(state == NULL || !state->shimmer_on) return 256u;
    uint32_t t = now_ms - state->shimmer_ms;
    if(t >= QEAF_VF_SHIMMER_MS) return 256u;
    return t * 256u / QEAF_VF_SHIMMER_MS;
}

static inline int32_t qeaf_vf_shimmer_x(const qeaf_vf_style_t *style,
                                       uint32_t progress)
{
    if(style == NULL) return 0;
    if(progress >= 256u) return style->x + style->w;
    int32_t travel = style->w + style->w / 2;
    return style->x - style->w / 4 +
           (int32_t)((int64_t)travel * (int32_t)progress / 256);
}

static inline uint8_t qeaf_vf_rim_alpha(const qeaf_vf_state_t *state,
                                       uint32_t now_ms)
{
    if(state == NULL) return 0;
    if(state->down) {
        uint32_t t = now_ms - state->down_ms;
        if(t >= QEAF_VF_RIM_MS) return (uint8_t)QEAF_VF_RIM_ALPHA;
        return (uint8_t)(QEAF_VF_RIM_ALPHA * t / QEAF_VF_RIM_MS);
    }
    uint32_t t = now_ms - state->up_ms;
    if(t >= QEAF_VF_RIM_MS) return 0;
    return (uint8_t)(QEAF_VF_RIM_ALPHA * (QEAF_VF_RIM_MS - t) /
                     QEAF_VF_RIM_MS);
}

/* Squash and stretch after release: x widens, y narrows, area kept. */
static inline uint32_t qeaf_vf_jelly_x_q8(const qeaf_vf_state_t *state,
                                         uint32_t now_ms)
{
    if(state == NULL || state->down) return 256u;
    uint32_t t = now_ms - state->up_ms;
    if(t >= QEAF_VF_JELLY_MS) return 256u;
    uint32_t p = t * 256u / QEAF_VF_JELLY_MS;
    uint32_t triangle = p < 128u ? p : 256u - p;
    return 256u + 10u * triangle / 128u;
}

static inline uint32_t qeaf_vf_jelly_y_q8(const qeaf_vf_state_t *state,
                                         uint32_t now_ms)
{
    return 512u - qeaf_vf_jelly_x_q8(state, now_ms);
}

static inline void qeaf_vf_icon_begin(qeaf_vf_state_t *state, uint32_t now_ms,
                                     uint8_t kind)
{
    if(state == NULL) return;
    state->icon_kind = kind;
    state->icon_ms = now_ms;
}

static inline uint32_t qeaf_vf_icon_progress(const qeaf_vf_state_t *state,
                                            uint32_t now_ms)
{
    if(state == NULL || state->icon_kind == QEAF_VF_ICON_NONE) return 256u;
    uint32_t t = now_ms - state->icon_ms;
    if(t >= QEAF_VF_ICON_MS) return 256u;
    return t * 256u / QEAF_VF_ICON_MS;
}

/* Wi-Fi bars light up bottom-to-top: 1 -> 3. */
static inline int32_t qeaf_vf_icon_wifi_bars(const qeaf_vf_state_t *state,
                                            uint32_t now_ms)
{
    if(state == NULL || state->icon_kind != QEAF_VF_ICON_WIFI) return 3;
    uint32_t p = qeaf_vf_icon_progress(state, now_ms);
    return 1 + (int32_t)(p * 2u / 256u);
}

/* Short alternating shake with decay, for Bluetooth/rotate or a denied action. */
static inline int32_t qeaf_vf_icon_shake_x(const qeaf_vf_state_t *state,
                                          uint32_t now_ms)
{
    if(state == NULL || state->icon_kind != QEAF_VF_ICON_SHAKE) return 0;
    uint32_t p = qeaf_vf_icon_progress(state, now_ms);
    if(p >= 256u) return 0;
    int32_t phase = (int32_t)(p / 32u);
    int32_t amplitude = 1 + 4 * (int32_t)(256u - p) / 256;
    return phase % 2 == 0 ? -amplitude : amplitude;
}

/* Torch halo fading around the bulb. */
static inline uint8_t qeaf_vf_icon_halo_alpha(const qeaf_vf_state_t *state,
                                             uint32_t now_ms)
{
    if(state == NULL || state->icon_kind != QEAF_VF_ICON_HALO) return 0;
    uint32_t p = qeaf_vf_icon_progress(state, now_ms);
    return (uint8_t)(70u * (256u - p) / 256u);
}

/* ---- task morph: spinner -> tick -------------------------------------- */
static inline void qeaf_vf_task_begin(qeaf_vf_state_t *state, uint32_t now_ms)
{
    if(state == NULL) return;
    state->task = QEAF_VF_TASK_LOADING;
    state->task_ms = now_ms;
    state->task_done_ms = 0;
    state->shimmer_on = 0;
}

static inline void qeaf_vf_task_complete(qeaf_vf_state_t *state, uint32_t now_ms)
{
    if(state == NULL || state->task != QEAF_VF_TASK_LOADING) return;
    state->task = QEAF_VF_TASK_DONE;
    state->task_done_ms = now_ms;
}

/* 0..1023 turn, looping while the task is loading. */
static inline uint32_t qeaf_vf_spinner_turn(const qeaf_vf_state_t *state,
                                           uint32_t now_ms)
{
    if(state == NULL || state->task != QEAF_VF_TASK_LOADING) return 0;
    uint32_t elapsed = (now_ms - state->task_ms) % QEAF_VF_SPINNER_MS;
    return elapsed * 1024u / QEAF_VF_SPINNER_MS;
}

/* Check mark bounce after completion. */
static inline uint32_t qeaf_vf_check_scale_q8(const qeaf_vf_state_t *state,
                                             uint32_t now_ms)
{
    if(state == NULL || state->task != QEAF_VF_TASK_DONE) return 256u;
    uint32_t t = now_ms - state->task_done_ms;
    if(t >= QEAF_VF_CHECK_MS) return 256u;
    uint32_t p = t * 256u / QEAF_VF_CHECK_MS;
    return 256u + 40u * p * (256u - p) / 16384u;
}

/* Long-press ring progress: fills over `hold_ms` (350-450 ms in the UI). */
static inline uint32_t qeaf_vf_hold_progress(const qeaf_vf_state_t *state,
                                            uint32_t now_ms, uint32_t hold_ms)
{
    if(state == NULL || !state->down || hold_ms == 0u) return 0;
    uint32_t t = now_ms - state->down_ms;
    if(t >= hold_ms) return 256u;
    return t * 256u / hold_ms;
}

/* ---- drawing ----------------------------------------------------------- */
static inline void qeaf_vf_fill(const qeaf_app_api_v6 *api, int32_t x, int32_t y,
                               int32_t w, int32_t h, int32_t radius,
                               uint16_t color)
{
    if(api == NULL || api->fill_rounded_rect == NULL || w <= 0 || h <= 0) return;
    (void)api->fill_rounded_rect(x, y, w, h, radius, color);
}

/* Soft shadow by stacking offset rounded rects; the farthest layer first. */
static inline void qeaf_vf_draw_shadow(const qeaf_app_api_v6 *api,
                                      const qeaf_vf_style_t *style,
                                      int32_t x, int32_t y, int32_t w,
                                      int32_t h, uint8_t elevation,
                                      uint16_t bg)
{
    if(api == NULL || style == NULL) return;
    for(int32_t layer = elevation; layer > 0; layer--) {
        uint8_t alpha = (uint8_t)(20 + layer * 8);
        uint16_t color = qeaf_vf_mix565(bg, style->shadow, alpha);
        qeaf_vf_fill(api, x + layer, y + layer * 2, w, h, style->radius, color);
    }
}

static inline void qeaf_vf_draw_highlight(const qeaf_app_api_v6 *api,
                                         const qeaf_vf_style_t *style,
                                         int32_t x, int32_t y, int32_t w,
                                         int32_t h, uint16_t base,
                                         uint8_t alpha)
{
    if(api == NULL || style == NULL || alpha == 0u) return;
    uint16_t color = qeaf_vf_mix565(base, style->ink,
                                   (uint32_t)alpha * 256u / 255u);
    qeaf_vf_fill(api, x, y, w, h, style->radius, color);
}

/* Row spans of a circle intersected with the rounded button. */
static inline void qeaf_vf_draw_ripple(const qeaf_app_api_v6 *api,
                                      int32_t x, int32_t y, int32_t w,
                                      int32_t h, int32_t radius, int32_t cx,
                                      int32_t cy, int32_t ripple_radius,
                                      uint16_t base, uint16_t ink,
                                      uint8_t alpha)
{
    if(api == NULL || api->fill_rounded_rect == NULL || ripple_radius <= 0 ||
       alpha == 0u || w <= 0 || h <= 0) return;
    uint16_t color = qeaf_vf_mix565(base, ink, (uint32_t)alpha * 256u / 255u);
    int64_t r2 = (int64_t)ripple_radius * ripple_radius;
    for(int32_t row = 0; row < h; row++) {
        int32_t left = 0, right = 0;
        if(qeaf_rounded_rect_row(x, y, w, h, radius, y + row, &left, &right) != 0)
            continue;
        int32_t dy = y + row - cy;
        int64_t inner = r2 - (int64_t)dy * dy;
        if(inner <= 0) continue;
        int32_t half = (int32_t)qeaf_vf_isqrt((uint32_t)inner);
        int32_t xs = cx - half;
        int32_t xe = cx + half;
        if(xs < left) xs = left;
        if(xe > right) xe = right;
        if(xs >= xe) continue;
        (void)api->fill_rounded_rect(xs, y + row, xe - xs, 1, 0, color);
    }
}

/* Radial glow: concentric discs from low to high alpha; the centre is clamped
 * inside the button so no clipping is needed. */
static inline void qeaf_vf_draw_glow(const qeaf_app_api_v6 *api, int32_t cx,
                                    int32_t cy, int32_t radius, uint16_t base,
                                    uint16_t ink, uint8_t alpha)
{
    if(api == NULL || radius <= 4 || alpha == 0u) return;
    for(int32_t r = radius; r >= 4; r -= 4) {
        uint32_t a = (uint32_t)alpha * (uint32_t)(radius - r + 4) /
                     (uint32_t)radius;
        qeaf_vf_fill(api, cx - r, cy - r, r * 2, r * 2, r,
                     qeaf_vf_mix565(base, ink, a));
    }
}

/* Diagonal sheen band, one row at a time, clipped to the rounded surface. */
static inline void qeaf_vf_draw_shimmer(const qeaf_app_api_v6 *api,
                                       const qeaf_vf_style_t *style, int32_t x,
                                       int32_t y, int32_t w, int32_t h,
                                       uint16_t base, uint32_t progress)
{
    if(api == NULL || api->fill_rounded_rect == NULL || style == NULL ||
       progress >= 256u) return;
    int32_t band = qeaf_vf_shimmer_x(style, progress);
    uint16_t color = qeaf_vf_mix565(base, style->ink, 56u);
    for(int32_t row = 0; row < h; row++) {
        int32_t left = 0, right = 0;
        if(qeaf_rounded_rect_row(x, y, w, h, style->radius, y + row,
                                 &left, &right) != 0) continue;
        int32_t xs = band + row * 2;
        int32_t xe = xs + 26;
        if(xs < left) xs = left;
        if(xe > right) xe = right;
        if(xs >= xe) continue;
        (void)api->fill_rounded_rect(xs, y + row, xe - xs, 1, 0, color);
    }
}

/* 1 px rim light on the four straight edges of the rounded rect. */
static inline void qeaf_vf_draw_rim(const qeaf_app_api_v6 *api,
                                   const qeaf_vf_style_t *style, int32_t x,
                                   int32_t y, int32_t w, int32_t h,
                                   uint16_t base, uint8_t alpha)
{
    if(api == NULL || style == NULL || alpha == 0u || w < 4 || h < 4) return;
    uint16_t color = qeaf_vf_mix565(base, style->ink,
                                   (uint32_t)alpha * 256u / 255u);
    int32_t r = style->radius;
    if(r > w / 2) r = w / 2;
    if(r > h / 2) r = h / 2;
    qeaf_vf_fill(api, x + r, y, w - 2 * r, 1, 0, color);
    qeaf_vf_fill(api, x + r, y + h - 1, w - 2 * r, 1, 0, color);
    qeaf_vf_fill(api, x, y + r, 1, h - 2 * r, 0, color);
    qeaf_vf_fill(api, x + w - 1, y + r, 1, h - 2 * r, 0, color);
}

/* Eight fading dots on a circle; `turn` is 0..1023. */
static inline void qeaf_vf_draw_spinner(const qeaf_app_api_v6 *api, int32_t cx,
                                       int32_t cy, int32_t radius,
                                       uint16_t color, uint16_t bg,
                                       uint32_t turn)
{
    static const int8_t dot_x[8] = { 0, 3, 4, 3, 0, -3, -4, -3 };
    static const int8_t dot_y[8] = { -4, -3, 0, 3, 4, 3, 0, -3 };
    if(api == NULL || radius < 4) return;
    int32_t head = (int32_t)(turn / 128u) % 8;
    int32_t size = radius / 5 + 1;
    for(int32_t i = 0; i < 8; i++) {
        int32_t dist = (head + 8 - i) % 8;
        uint32_t alpha = 255u - (uint32_t)dist * 28u;
        int32_t px = cx + dot_x[i] * radius / 4;
        int32_t py = cy + dot_y[i] * radius / 4;
        qeaf_vf_fill(api, px - size / 2, py - size / 2, size, size, size / 2,
                     qeaf_vf_mix565(bg, color, alpha));
    }
}

/* Check mark as a staircase of small squares along the two strokes. */
static inline void qeaf_vf_draw_check(const qeaf_app_api_v6 *api, int32_t cx,
                                     int32_t cy, uint16_t color,
                                     uint32_t scale_q8)
{
    if(api == NULL) return;
    int32_t size = qeaf_vf_scale_i32(4, scale_q8);
    if(size < 2) size = 2;
    for(int32_t t = 0; t <= 8; t++) {
        int32_t x = qeaf_vf_scale_i32(-10 + 7 * t / 8, scale_q8);
        int32_t y = qeaf_vf_scale_i32(7 * t / 8, scale_q8);
        qeaf_vf_fill(api, cx + x, cy + y, size, size, size / 2, color);
    }
    for(int32_t t = 0; t <= 18; t++) {
        int32_t x = qeaf_vf_scale_i32(-3 + 13 * t / 18, scale_q8);
        int32_t y = qeaf_vf_scale_i32(7 - 15 * t / 18, scale_q8);
        qeaf_vf_fill(api, cx + x, cy + y, size, size, size / 2, color);
    }
}

/* Hold-to-open ring, clockwise from the top edge. Progress is 0..256. */
static inline void qeaf_vf_draw_progress_ring(const qeaf_app_api_v6 *api,
                                              int32_t x, int32_t y, int32_t w,
                                              int32_t h, int32_t thickness,
                                              uint16_t color, uint32_t progress)
{
    if(api == NULL || thickness <= 0 || w <= thickness || h <= thickness ||
       progress == 0u) return;
    int32_t total = 2 * (w + h);
    int32_t filled = (int32_t)((int64_t)total * (int32_t)progress / 256);
    int32_t seg;
    seg = filled < w ? filled : w;
    qeaf_vf_fill(api, x, y, seg, thickness, thickness / 2, color);
    filled -= seg;
    if(filled > 0) {
        seg = filled < h ? filled : h;
        qeaf_vf_fill(api, x + w - thickness, y, thickness, seg,
                     thickness / 2, color);
        filled -= seg;
    }
    if(filled > 0) {
        seg = filled < w ? filled : w;
        qeaf_vf_fill(api, x + w - seg, y + h - thickness, seg, thickness,
                     thickness / 2, color);
        filled -= seg;
    }
    if(filled > 0) {
        seg = filled < h ? filled : h;
        qeaf_vf_fill(api, x, y + h - seg, thickness, seg, thickness / 2, color);
    }
}

/* Paints shadow, surface, glow, sheen, highlight, ripple and rim in one call. `bg` is the colour
 * behind the button (for the shadow), because the framebuffer is write-only. */
static inline int qeaf_vf_paint(const qeaf_app_api_v6 *api,
                               const qeaf_vf_state_t *state,
                               const qeaf_vf_style_t *style, uint16_t bg,
                               uint32_t now_ms)
{
    int32_t x, y, w, h;
    if(api == NULL || state == NULL || style == NULL || style->w <= 0 ||
       style->h <= 0) return -1;
    uint32_t scale = qeaf_vf_scale_q8(state, now_ms);
    uint32_t scale_x = scale * qeaf_vf_jelly_x_q8(state, now_ms) / QEAF_VF_ONE;
    uint32_t scale_y = scale * qeaf_vf_jelly_y_q8(state, now_ms) / QEAF_VF_ONE;
    qeaf_vf_scaled_rect_xy(style->x, style->y, style->w, style->h, scale_x,
                          scale_y, &x, &y, &w, &h);
    x += qeaf_vf_tilt_x(state, style) / 3;
    y += qeaf_vf_tilt_y(state, style) / 3;
    uint32_t morph = qeaf_vf_morph(state, now_ms);
    uint16_t base = qeaf_vf_surface_color(style, state->toggled, morph);
    uint8_t elevation = qeaf_vf_elevation(state, style);

    qeaf_vf_draw_shadow(api, style, x, y, w, h, elevation, bg);
    qeaf_vf_fill(api, x, y, w, h, style->radius, base);

    uint8_t glow = qeaf_vf_glow_alpha(state, now_ms);
    if(glow > 0u) {
        int32_t gx = x + (qeaf_vf_glow_x(state, style) - style->x) * w / style->w;
        int32_t gy = y + (qeaf_vf_glow_y(state, style) - style->y) * h / style->h;
        int32_t radius = QEAF_VF_GLOW_RADIUS;
        if(radius > w / 2) radius = w / 2;
        if(radius > h / 2) radius = h / 2;
        qeaf_vf_draw_glow(api, gx, gy, radius, base, style->ink, glow);
    }
    qeaf_vf_draw_shimmer(api, style, x, y, w, h, base,
                        qeaf_vf_shimmer_progress(state, now_ms));
    qeaf_vf_draw_highlight(api, style, x, y, w, h, base,
                           qeaf_vf_highlight_alpha(state, now_ms));
    if(state->ripple_on) {
        int32_t max_radius =
            qeaf_vf_ripple_max_radius(style, state->touch_x, state->touch_y);
        int32_t ripple = qeaf_vf_ripple_radius(state, now_ms, max_radius);
        uint8_t alpha = qeaf_vf_ripple_alpha(state, now_ms);
        int32_t cx = x + (state->touch_x - style->x) * w / style->w;
        int32_t cy = y + (state->touch_y - style->y) * h / style->h;
        qeaf_vf_draw_ripple(api, x, y, w, h, style->radius, cx, cy, ripple,
                            base, style->ink, alpha);
    }
    qeaf_vf_draw_rim(api, style, x, y, w, h, base,
                     qeaf_vf_rim_alpha(state, now_ms));
    return 0;
}

/* ---- one-control integration helper ------------------------------------
 * Apps that only want "feedback on the thing I touched" keep one of these,
 * call qeaf_vf_touch_begin() with the hit rect on press, qeaf_vf_touch_end()
 * on release, and qeaf_vf_touch_paint() at the end of their draw. No changes
 * to the app's own button painting are needed: the overlay draws glow, sheen,
 * highlight, ripple and rim on top. */
typedef struct {
    qeaf_vf_state_t state;
    qeaf_vf_style_t style;
    uint32_t now;
    uint8_t active;
} qeaf_vf_touch_t;

static inline int qeaf_vf_animating(const qeaf_vf_state_t *state, uint32_t now_ms)
{
    if(state == NULL) return 0;
    if(state->down) return 1;
    if(now_ms - state->up_ms < QEAF_VF_RELEASE_MS) return 1;
    if(now_ms - state->down_ms < QEAF_VF_RIPPLE_MS) return 1;
    if(state->shimmer_on && now_ms - state->shimmer_ms < QEAF_VF_SHIMMER_MS)
        return 1;
    if(state->task == QEAF_VF_TASK_LOADING) return 1;
    if(state->icon_kind != QEAF_VF_ICON_NONE &&
       now_ms - state->icon_ms < QEAF_VF_ICON_MS) return 1;
    return 0;
}

static inline void qeaf_vf_touch_begin(qeaf_vf_touch_t *touch, int32_t x,
                                       int32_t y, int32_t w, int32_t h,
                                       int32_t radius, uint16_t base,
                                       uint32_t now_ms)
{
    if(touch == NULL) return;
    touch->style = qeaf_vf_style(x, y, w, h, radius, base, base, 0xFFFFu,
                                0x0000u, 1);
    touch->now = now_ms;
    touch->active = 1;
    qeaf_vf_down(&touch->state, x + w / 2, y + h / 2, now_ms);
}

static inline void qeaf_vf_touch_end(qeaf_vf_touch_t *touch, uint32_t now_ms)
{
    if(touch == NULL || !touch->active) return;
    touch->now = now_ms;
    qeaf_vf_up(&touch->state, now_ms);
}

/* Ends without animation, for apps that repaint only on input. */
static inline void qeaf_vf_touch_cancel(qeaf_vf_touch_t *touch)
{
    if(touch != NULL) touch->active = 0;
}

static inline void qeaf_vf_touch_update(qeaf_vf_touch_t *touch, uint32_t now_ms)
{
    if(touch != NULL) touch->now = now_ms;
}

static inline int qeaf_vf_touch_animating(const qeaf_vf_touch_t *touch)
{
    return touch != NULL && touch->active &&
           qeaf_vf_animating(&touch->state, touch->now);
}

static inline void qeaf_vf_touch_paint(const qeaf_app_api_v6 *api,
                                       const qeaf_vf_touch_t *touch)
{
    if(api == NULL || touch == NULL || !touch->active) return;
    const qeaf_vf_style_t *style = &touch->style;
    const qeaf_vf_state_t *state = &touch->state;
    uint32_t now = touch->now;
    int32_t x = style->x, y = style->y, w = style->w, h = style->h;

    uint8_t glow = qeaf_vf_glow_alpha(state, now);
    if(glow > 0u) {
        int32_t radius = QEAF_VF_GLOW_RADIUS;
        if(radius > w / 2) radius = w / 2;
        if(radius > h / 2) radius = h / 2;
        qeaf_vf_draw_glow(api, qeaf_vf_glow_x(state, style),
                          qeaf_vf_glow_y(state, style), radius, style->base,
                          style->ink, glow);
    }
    qeaf_vf_draw_shimmer(api, style, x, y, w, h, style->base,
                        qeaf_vf_shimmer_progress(state, now));
    qeaf_vf_draw_highlight(api, style, x, y, w, h, style->base,
                           qeaf_vf_highlight_alpha(state, now));
    if(state->ripple_on) {
        int32_t max_radius =
            qeaf_vf_ripple_max_radius(style, state->touch_x, state->touch_y);
        qeaf_vf_draw_ripple(api, x, y, w, h, style->radius, state->touch_x,
                            state->touch_y,
                            qeaf_vf_ripple_radius(state, now, max_radius),
                            style->base, style->ink,
                            qeaf_vf_ripple_alpha(state, now));
    }
    qeaf_vf_draw_rim(api, style, x, y, w, h, style->base,
                     qeaf_vf_rim_alpha(state, now));
}

/* Static pressed state for ABI v6 apps with no on_tick: the user sees the
 * highlight and rim immediately, without an animation clock. */
static inline void qeaf_vf_touch_paint_static(const qeaf_app_api_v6 *api,
                                              const qeaf_vf_touch_t *touch)
{
    if(api == NULL || touch == NULL || !touch->active) return;
    const qeaf_vf_style_t *style = &touch->style;
    qeaf_vf_draw_highlight(api, style, style->x, style->y, style->w, style->h,
                           style->base, QEAF_VF_HIGHLIGHT_MAX);
    qeaf_vf_draw_rim(api, style, style->x, style->y, style->w, style->h,
                     style->base, QEAF_VF_RIM_ALPHA);
}

#endif /* VQEAF_QEAF_VISUAL_FEEDBACK_H */
