/* Material 3 button effects library for the QEAF native API.
 *
 * Header-only on purpose: a .qen module is freestanding, so every helper is a
 * pure inline wrapper around the QEAF call table with no libc, no allocator
 * and no widget tree. This is the C counterpart of the Rust `effects.rs`
 * source shipped in the same .vqe package.
 *
 * Effects:
 *   - Material 3 state layer: 8 % hover, 12 % press / toggle;
 *   - water-drop ripple: a ring plus a shrinking head growing from the touch
 *     point while the finger is down;
 *   - splash: a fast ring with three satellite droplets on release;
 *   - elevation response and a 2 px press inset.
 *
 * The canvas is RGB565 with no alpha channel, so every translucent layer is
 * an explicit integer blend against the surface painted underneath it.
 *
 * Text is drawn through qeaf_bx_text_t. Passing NULL uses the built-in QEAF
 * 8x8 face via draw_text_ex; an app that links a real font (for example
 * VQGraphies with its embedded Montserrat from Google Fonts) supplies its own
 * callback instead.
 *
 * ABI note: only v6 drawing calls are used, so the library works on ABI
 * v6..v9. Animation is caller-driven: pass the frame delta to
 * qeaf_bx_button_tick() from on_tick (ABI v7+) or from an input-driven loop.
 */
#ifndef VQEAF_QEAF_BUTTON_EFFECTS_H
#define VQEAF_QEAF_BUTTON_EFFECTS_H

#include "qeaf_api.h"

#define QEAF_BX_CANVAS_W 720
#define QEAF_BX_CANVAS_H 1560

/* RGB565 from 8-bit channels (same maths as QEAF_MD_RGB565). */
#define QEAF_BX_RGB565(r, g, b) \
    ((uint16_t)(((((uint16_t)(r) * 31u / 255u) & 0x1Fu) << 11) | \
                ((((uint16_t)(g) * 63u / 255u) & 0x3Fu) << 5) | \
                (((uint16_t)(b) * 31u / 255u) & 0x1Fu)))

/* Palette mirrored from qeaf_material.h. */
#define QEAF_BX_PRIMARY           QEAF_BX_RGB565(11, 87, 208)
#define QEAF_BX_ON_PRIMARY        QEAF_BX_RGB565(255, 255, 255)
#define QEAF_BX_PRIMARY_CONTAINER QEAF_BX_RGB565(222, 235, 255)
#define QEAF_BX_ON_PRIMARY_CONTAINER QEAF_BX_RGB565(13, 54, 120)
#define QEAF_BX_SURFACE           QEAF_BX_RGB565(255, 255, 255)
#define QEAF_BX_SURFACE_VARIANT   QEAF_BX_RGB565(242, 246, 252)
#define QEAF_BX_BACKGROUND        QEAF_BX_RGB565(248, 250, 253)
#define QEAF_BX_ON_SURFACE        QEAF_BX_RGB565(27, 27, 31)
#define QEAF_BX_ON_VARIANT        QEAF_BX_RGB565(95, 99, 104)
#define QEAF_BX_OUTLINE           QEAF_BX_RGB565(218, 220, 224)

/* --------------------------------------------------------------- colour */

static inline int32_t qeaf_bx_expand5(uint16_t value)
{
    int32_t v = (int32_t)value;
    return (v << 3) | (v >> 2);
}

static inline int32_t qeaf_bx_expand6(uint16_t value)
{
    int32_t v = (int32_t)value;
    return (v << 2) | (v >> 4);
}

/* Linear blend a -> b by num/den (integer maths, no floats). */
static inline uint16_t qeaf_bx_blend(uint16_t a, uint16_t b, uint32_t num, uint32_t den)
{
    int32_t ar, ag, ab, br, bg, bb;
    if(den == 0u) return a;
    if(num > den) num = den;
    ar = qeaf_bx_expand5((a >> 11) & 0x1Fu);
    ag = qeaf_bx_expand6((a >> 5) & 0x3Fu);
    ab = qeaf_bx_expand5(a & 0x1Fu);
    br = qeaf_bx_expand5((b >> 11) & 0x1Fu);
    bg = qeaf_bx_expand6((b >> 5) & 0x3Fu);
    bb = qeaf_bx_expand5(b & 0x1Fu);
    ar += (br - ar) * (int32_t)num / (int32_t)den;
    ag += (bg - ag) * (int32_t)num / (int32_t)den;
    ab += (bb - ab) * (int32_t)num / (int32_t)den;
    return QEAF_BX_RGB565(ar, ag, ab);
}

static inline int32_t qeaf_bx_lerp(int32_t a, int32_t b, int32_t t, int32_t max)
{
    if(max <= 0) return a;
    return a + (b - a) * t / max;
}

/* Cubic ease-out on a 0..=255 progress value. */
static inline uint8_t qeaf_bx_ease_out(uint8_t t)
{
    int32_t v = (int32_t)t;
    int32_t inv = 255 - v;
    return (uint8_t)(255 - inv * inv * inv / (255 * 255));
}

/* Quadratic fade-out: opaque at 0, gone at 255. */
static inline uint8_t qeaf_bx_fade(uint8_t t)
{
    int32_t inv = 255 - (int32_t)t;
    return (uint8_t)(inv * inv / 255);
}

static inline uint32_t qeaf_bx_isqrt(uint32_t value)
{
    uint32_t n = value, res = 0u, bit = 1u << 30;
    while(bit > n) bit >>= 2;
    while(bit != 0u) {
        if(n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

/* ------------------------------------------------------------- graphics */

static inline void qeaf_bx_rect(const qeaf_app_api_v6 *api,
                                int32_t x, int32_t y, int32_t w, int32_t h,
                                int32_t radius, uint16_t colour)
{
    if(api == NULL || api->fill_rounded_rect == NULL) return;
    if(w <= 0 || h <= 0) return;
    if(radius > w / 2) radius = w / 2;
    if(radius > h / 2) radius = h / 2;
    if(radius < 0) radius = 0;
    (void)api->fill_rounded_rect(x, y, w, h, radius, colour);
}

static inline void qeaf_bx_circle(const qeaf_app_api_v6 *api,
                                  int32_t cx, int32_t cy, int32_t radius,
                                  uint16_t colour)
{
    if(radius <= 0) return;
    qeaf_bx_rect(api, cx - radius, cy - radius, radius * 2, radius * 2,
                 radius, colour);
}

/* Ring: an outer disc with the inner disc punched out by overdrawing the
 * colour underneath. `under` must be the surface behind the ring. */
static inline void qeaf_bx_ring(const qeaf_app_api_v6 *api,
                                int32_t cx, int32_t cy, int32_t radius,
                                int32_t thickness, uint16_t colour,
                                uint16_t under)
{
    if(radius <= 1 || thickness <= 0) return;
    qeaf_bx_circle(api, cx, cy, radius, colour);
    if(radius - thickness > 0)
        qeaf_bx_circle(api, cx, cy, radius - thickness, under);
}

static inline void qeaf_bx_pill(const qeaf_app_api_v6 *api, qeaf_rect_t r,
                                uint16_t colour)
{
    qeaf_bx_rect(api, r.x, r.y, r.w, r.h, r.h / 2, colour);
}

static inline int32_t qeaf_bx_text_width(const qeaf_app_api_v6 *api,
                                         const char *text, uint32_t size_px)
{
    qeaf_text_metrics_t metrics;
    if(api == NULL || api->measure_text == NULL || text == NULL) return 0;
    metrics.width = 0;
    metrics.height = 0;
    metrics.advance = 0;
    if(api->measure_text(text, size_px, &metrics) != 0) return 0;
    return metrics.width;
}

/* Text renderer hook. Return 0 on success, like draw_text_ex. */
typedef int (*qeaf_bx_text_fn)(void *ctx, int32_t x, int32_t y,
                              const char *text, uint32_t size_px, int bold,
                              uint16_t fg, uint16_t bg);

typedef struct {
    qeaf_bx_text_fn draw;
    void *ctx;
} qeaf_bx_text_t;

/* ----------------------------------------------------------------- drops */

typedef enum {
    QEAF_BX_RIPPLE = 0,
    QEAF_BX_SPLASH = 1
} qeaf_bx_drop_kind_t;

#define QEAF_BX_RIPPLE_LIFETIME_MS 520u
#define QEAF_BX_SPLASH_LIFETIME_MS 420u
#define QEAF_BX_STATE_ANIM_MS     120u
#define QEAF_BX_MAX_DROPS        8u

typedef struct {
    qeaf_bx_drop_kind_t kind;
    int32_t x;
    int32_t y;
    uint32_t age_ms;
} qeaf_bx_drop_t;

static inline qeaf_bx_drop_t qeaf_bx_drop_make(qeaf_bx_drop_kind_t kind,
                                               int32_t x, int32_t y)
{
    qeaf_bx_drop_t drop;
    drop.kind = kind;
    drop.x = x;
    drop.y = y;
    drop.age_ms = 0;
    return drop;
}

/* Builder for static gallery previews. */
static inline qeaf_bx_drop_t qeaf_bx_drop_at(qeaf_bx_drop_kind_t kind,
                                             int32_t x, int32_t y,
                                             uint32_t age_ms)
{
    qeaf_bx_drop_t drop = qeaf_bx_drop_make(kind, x, y);
    drop.age_ms = age_ms;
    return drop;
}

static inline uint32_t qeaf_bx_drop_lifetime(const qeaf_bx_drop_t *drop)
{
    return drop->kind == QEAF_BX_SPLASH ? QEAF_BX_SPLASH_LIFETIME_MS
                                       : QEAF_BX_RIPPLE_LIFETIME_MS;
}

static inline int qeaf_bx_drop_alive(const qeaf_bx_drop_t *drop)
{
    return drop->age_ms < qeaf_bx_drop_lifetime(drop);
}

/* 0..=255 progress through the drop lifetime. */
static inline uint8_t qeaf_bx_drop_phase(const qeaf_bx_drop_t *drop)
{
    uint32_t lifetime = qeaf_bx_drop_lifetime(drop);
    uint32_t value;
    if(lifetime == 0u) return 255;
    value = drop->age_ms * 255u / lifetime;
    return (uint8_t)(value > 255u ? 255u : value);
}

/* Advances the drop; returns 0 once it has expired. */
static inline int qeaf_bx_drop_advance(qeaf_bx_drop_t *drop, uint32_t dt_ms)
{
    if(drop->age_ms > 0xFFFFFFFFu - dt_ms)
        drop->age_ms = 0xFFFFFFFFu;
    else
        drop->age_ms += dt_ms;
    return qeaf_bx_drop_alive(drop);
}

/* Largest ring radius that still fits inside `bounds` around (x, y). */
static inline int32_t qeaf_bx_max_radius(qeaf_rect_t bounds, int32_t x, int32_t y)
{
    int32_t margin = 8;
    int32_t left = x - bounds.x - margin;
    int32_t right = bounds.x + bounds.w - x - margin;
    int32_t top = y - bounds.y - margin;
    int32_t bottom = bounds.y + bounds.h - y - margin;
    int32_t radius = left < right ? left : right;
    if(top < radius) radius = top;
    if(bottom < radius) radius = bottom;
    return radius < 0 ? 0 : radius;
}

/* Paints one drop. `base` is the current button colour under it and `on` is
 * the content colour used for the water tint. */
static inline void qeaf_bx_draw_drop(const qeaf_app_api_v6 *api,
                                     const qeaf_bx_drop_t *drop,
                                     qeaf_rect_t bounds,
                                     uint16_t base, uint16_t on)
{
    uint8_t phase = qeaf_bx_drop_phase(drop);
    int32_t max_r = qeaf_bx_max_radius(bounds, drop->x, drop->y);
    uint32_t fade_alpha;
    if(max_r < 10) return;
    fade_alpha = (uint32_t)qeaf_bx_fade(phase) * 200u / 255u;
    if(drop->kind == QEAF_BX_RIPPLE) {
        int32_t grow_t = (int32_t)phase * 255 / 200;
        uint8_t grow;
        int32_t radius, trail_r, head_r;
        if(grow_t > 255) grow_t = 255;
        grow = qeaf_bx_ease_out((uint8_t)grow_t);
        radius = qeaf_bx_lerp(10, max_r, (int32_t)grow, 255);
        trail_r = radius * 3 / 5;
        qeaf_bx_ring(api, drop->x, drop->y, trail_r, 2,
                     qeaf_bx_blend(base, on, fade_alpha * 2u / 3u, 255u), base);
        qeaf_bx_ring(api, drop->x, drop->y, radius, 4,
                     qeaf_bx_blend(base, on, fade_alpha, 255u), base);
        head_r = 6 + qeaf_bx_lerp(10, 0, (int32_t)phase, 255);
        qeaf_bx_circle(api, drop->x, drop->y, head_r,
                       qeaf_bx_blend(base, on, fade_alpha * 3u / 4u, 255u));
    } else {
        uint8_t grow = qeaf_bx_ease_out(phase);
        int32_t radius = qeaf_bx_lerp(8, max_r, (int32_t)grow, 255);
        int32_t alpha = (255 - (int32_t)phase) * 200 / 255;
        uint16_t colour = qeaf_bx_blend(base, on, (uint32_t)alpha, 255u);
        int32_t satellite = 5 - 3 * (int32_t)phase / 255;
        int32_t dist;
        qeaf_bx_ring(api, drop->x, drop->y, radius, 3, colour, base);
        dist = radius;
        qeaf_bx_circle(api, drop->x + dist, drop->y, satellite, colour);
        qeaf_bx_circle(api, drop->x - dist / 2, drop->y + dist * 3 / 4,
                       satellite, colour);
        qeaf_bx_circle(api, drop->x - dist / 2, drop->y - dist * 3 / 4,
                       satellite, colour);
    }
}

/* ---------------------------------------------------------------- button */

typedef enum {
    QEAF_BX_FILLED = 0,
    QEAF_BX_TONAL = 1,
    QEAF_BX_OUTLINED = 2,
    QEAF_BX_TEXT = 3
} qeaf_bx_style_t;

typedef struct {
    qeaf_rect_t rect;
    uint8_t pressed;
    uint8_t hovered;
    uint8_t toggled;
    int32_t press_x;
    int32_t press_y;
    uint8_t state_pct;
    qeaf_bx_drop_t drops[QEAF_BX_MAX_DROPS];
    uint32_t drop_count;
} qeaf_bx_button_t;

static inline void qeaf_bx_button_init(qeaf_bx_button_t *button,
                                       int32_t x, int32_t y,
                                       int32_t w, int32_t h)
{
    uint32_t i;
    button->rect.x = x;
    button->rect.y = y;
    button->rect.w = w;
    button->rect.h = h;
    button->pressed = 0;
    button->hovered = 0;
    button->toggled = 0;
    button->press_x = x + w / 2;
    button->press_y = y + h / 2;
    button->state_pct = 0;
    button->drop_count = 0;
    for(i = 0; i < QEAF_BX_MAX_DROPS; i++)
        button->drops[i] = qeaf_bx_drop_make(QEAF_BX_RIPPLE, 0, 0);
}

static inline int qeaf_bx_button_hit(const qeaf_bx_button_t *button,
                                     int32_t x, int32_t y)
{
    return x >= button->rect.x && x < button->rect.x + button->rect.w &&
           y >= button->rect.y && y < button->rect.y + button->rect.h;
}

static inline void qeaf_bx_button_push(qeaf_bx_button_t *button,
                                      qeaf_bx_drop_t drop)
{
    if(button->drop_count < QEAF_BX_MAX_DROPS) {
        button->drops[button->drop_count] = drop;
        button->drop_count++;
    } else {
        /* Full: recycle the oldest slot. */
        button->drops[0] = drop;
    }
}

/* Finger down: starts a ripple at the touch point. */
static inline void qeaf_bx_button_down(qeaf_bx_button_t *button,
                                       int32_t x, int32_t y)
{
    button->pressed = 1;
    button->press_x = x;
    button->press_y = y;
    qeaf_bx_button_push(button, qeaf_bx_drop_make(QEAF_BX_RIPPLE, x, y));
}

/* Finger up: ends the ripple with a splash. Returns 1 when the release
 * happened inside the button (a click). */
static inline int qeaf_bx_button_up(qeaf_bx_button_t *button,
                                    int32_t x, int32_t y)
{
    if(!button->pressed) return 0;
    button->pressed = 0;
    qeaf_bx_button_push(button, qeaf_bx_drop_make(QEAF_BX_SPLASH, x, y));
    return qeaf_bx_button_hit(button, x, y);
}

/* Emulated hover: desktop previews and post-release touch positions. */
static inline void qeaf_bx_button_hover(qeaf_bx_button_t *button,
                                        int32_t x, int32_t y)
{
    button->hovered = (uint8_t)qeaf_bx_button_hit(button, x, y);
}

static inline void qeaf_bx_button_clear_hover(qeaf_bx_button_t *button)
{
    button->hovered = 0;
}

static inline uint8_t qeaf_bx_button_target_state(const qeaf_bx_button_t *button)
{
    if(button->pressed) return 12;
    if(button->toggled) return 12;
    if(button->hovered) return 8;
    return 0;
}

/* Jumps the state layer to its target, for static gallery previews. */
static inline void qeaf_bx_button_settle(qeaf_bx_button_t *button)
{
    button->state_pct = qeaf_bx_button_target_state(button);
}

/* Advances animations and drops by dt_ms. */
static inline void qeaf_bx_button_tick(qeaf_bx_button_t *button, uint32_t dt_ms)
{
    int32_t target = (int32_t)qeaf_bx_button_target_state(button);
    int32_t current = (int32_t)button->state_pct;
    int32_t step = (int32_t)QEAF_BX_STATE_ANIM_MS;
    uint32_t span = dt_ms < (uint32_t)step ? dt_ms : (uint32_t)step;
    int32_t delta = (target - current) * (int32_t)span / step;
    int32_t next;
    uint32_t read, write;

    if(delta >= 1 || delta <= -1) {
        next = current + delta;
    } else if(target != current) {
        next = current + (target > current ? 1 : -1);
    } else {
        next = target;
    }
    if(next < 0) next = 0;
    if(next > 12) next = 12;
    button->state_pct = (uint8_t)next;

    write = 0;
    for(read = 0; read < button->drop_count; read++) {
        qeaf_bx_drop_t drop = button->drops[read];
        if(qeaf_bx_drop_advance(&drop, dt_ms)) {
            button->drops[write] = drop;
            write++;
        }
    }
    button->drop_count = write;
}

static inline uint32_t qeaf_bx_style_elevation(qeaf_bx_style_t style)
{
    return style == QEAF_BX_FILLED ? 1u : 0u;
}

static inline uint16_t qeaf_bx_style_container(qeaf_bx_style_t style)
{
    switch(style) {
    case QEAF_BX_FILLED: return QEAF_BX_PRIMARY;
    case QEAF_BX_TONAL: return QEAF_BX_PRIMARY_CONTAINER;
    default: return 0;
    }
}

static inline uint16_t qeaf_bx_style_content(qeaf_bx_style_t style)
{
    switch(style) {
    case QEAF_BX_FILLED: return QEAF_BX_ON_PRIMARY;
    case QEAF_BX_TONAL: return QEAF_BX_ON_PRIMARY_CONTAINER;
    default: return QEAF_BX_PRIMARY;
    }
}

/* Draws a full Material button with its state layer and water effects.
 *
 * `backdrop` is the colour behind the button, needed for styles without a
 * container so the label background stays seamless. `text` may be NULL for
 * the built-in 8x8 face. */
static inline void qeaf_bx_draw_button(const qeaf_app_api_v6 *api,
                                       const qeaf_bx_button_t *button,
                                       qeaf_bx_style_t style,
                                       const char *label,
                                       uint32_t text_size,
                                       uint16_t backdrop,
                                       const qeaf_bx_text_t *text)
{
    qeaf_rect_t rect = button->rect;
    int32_t radius;
    uint16_t content = qeaf_bx_style_content(style);
    uint16_t container = qeaf_bx_style_container(style);
    uint16_t base;
    uint32_t elevation;
    uint32_t i;
    int32_t label_w, scale;

    if(api == NULL) return;
    if(button->pressed) {
        rect.x += 2;
        rect.y += 2;
        rect.w -= 4;
        rect.h -= 4;
    }
    radius = rect.h / 2;
    if(container == 0) container = backdrop;
    base = qeaf_bx_blend(container, content, button->state_pct, 100);

    elevation = qeaf_bx_style_elevation(style);
    if(button->hovered && !button->pressed) elevation++;
    if(button->pressed && elevation > 0) elevation--;
    if(elevation > 0 && api->draw_elevation != NULL)
        (void)api->draw_elevation(rect.x, rect.y, rect.w, rect.h, radius,
                                 elevation);

    if(qeaf_bx_style_container(style) != 0 || button->state_pct > 0)
        qeaf_bx_pill(api, rect, base);

    for(i = 0; i < button->drop_count; i++)
        qeaf_bx_draw_drop(api, &button->drops[i], rect, base, content);

    if(style == QEAF_BX_OUTLINED) {
        qeaf_rect_t inner;
        inner.x = rect.x + 2;
        inner.y = rect.y + 2;
        inner.w = rect.w - 4;
        inner.h = rect.h - 4;
        qeaf_bx_pill(api, rect, QEAF_BX_OUTLINE);
        qeaf_bx_pill(api, inner, base);
        /* Re-draw drops clipped to the inner pill so the border stays
         * clean. */
        for(i = 0; i < button->drop_count; i++)
            qeaf_bx_draw_drop(api, &button->drops[i], inner, base, content);
    }

    if(label == NULL || label[0] == 0) return;
    label_w = qeaf_bx_text_width(api, label, text_size);
    scale = (int32_t)(text_size / 8u);
    if(scale < 1) scale = 1;
    {
        int32_t tx = rect.x + (rect.w - label_w) / 2;
        int32_t ty = rect.y + (rect.h - scale * 8) / 2;
        int bold = 1;
        if(text != NULL && text->draw != NULL) {
            (void)text->draw(text->ctx, tx, ty, label, text_size, bold,
                             content, base);
        } else if(api->draw_text_ex != NULL) {
            (void)api->draw_text_ex(tx, ty, label, text_size,
                                    QEAF_TEXT_WEIGHT_BOLD, content, base);
        }
    }
}

#endif /* VQEAF_QEAF_BUTTON_EFFECTS_H */
