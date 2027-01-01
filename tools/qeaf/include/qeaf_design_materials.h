/* Design Materials - UI tokens and component primitives for QEAF native apps.
 *
 * Derived from the reference sheets in the design-materials collection:
 * typography hierarchy, button types/states/sizes, FAB sizes, search bar,
 * bottom navigation (including a raised center FAB), chat list rows, radio
 * buttons, toggles, segmented controls, progress styles, snackbars/toasts,
 * destructive confirmation dialogs, chips/badges, pagination and soft
 * neumorphic surfaces.
 *
 * Header-only C11, freestanding: every helper is a pure inline wrapper around
 * qeaf_app_api_v6 fill_rounded_rect / draw_elevation / measure_text /
 * draw_text_ex, with no libc, allocator, float or widget tree. The canvas is
 * RGB565 with no alpha channel, so translucent layers are integer blends
 * against the surface painted underneath.
 *
 * Font rule (2026-12-20): this library never embeds or draws a pixel font.
 * Text is drawn through qeaf_dm_text_t supplied by the app (for example the
 * outline font library org.vqeafengine.fonts or VQGraphies); when no hook is
 * supplied it falls back to the runtime draw_text_ex. Scale type sizes with
 * qeaf_dm_type_scaled(qeaf_font_scale_percent(api)) so the UI follows the
 * LinuxViolet OS font-size setting.
 *
 * The Rust counterpart lives in src/design_materials.rs of the same .vqe
 * package. Only ABI v6 drawing calls are used, so the library runs on ABI
 * v6..v10.
 */
#ifndef VQEAF_QEAF_DESIGN_MATERIALS_H
#define VQEAF_QEAF_DESIGN_MATERIALS_H

#include "qeaf_api.h"
#include "qeaf_responsive.h"

#define QEAF_DESIGN_MATERIALS_VERSION 1u
#define QEAF_DM_CANVAS_W 720
#define QEAF_DM_CANVAS_H 1560
#define QEAF_DM_TOUCH_MIN 88          /* 44 dp at the 2x QEAF canvas */
#define QEAF_DM_DP(n) ((int32_t)(n) * 2)

#define QEAF_DM_RGB565(r, g, b) \
    ((uint16_t)(((((uint16_t)(r) * 31u / 255u) & 0x1Fu) << 11) | \
                ((((uint16_t)(g) * 63u / 255u) & 0x3Fu) << 5) | \
                (((uint16_t)(b) * 31u / 255u) & 0x1Fu)))

/* 4/8 spacing scale from the reference style guides. */
#define QEAF_DM_SPACE_1 4
#define QEAF_DM_SPACE_2 8
#define QEAF_DM_SPACE_3 12
#define QEAF_DM_SPACE_4 16
#define QEAF_DM_SPACE_5 24
#define QEAF_DM_SPACE_6 32
#define QEAF_DM_SPACE_7 48
#define QEAF_DM_SPACE_8 64

#define QEAF_DM_RADIUS_SM 12
#define QEAF_DM_RADIUS_MD 20
#define QEAF_DM_RADIUS_LG 32
#define QEAF_DM_RADIUS_PILL 999

/* Type scale: display/headline/subhead/body/buttons/captions from the
 * "Bad vs Good Typography" and component sheets, doubled for the 720 canvas. */
typedef struct {
    uint32_t display;   /* 64 px */
    uint32_t headline;  /* 48 px */
    uint32_t title;     /* 32 px */
    uint32_t body;      /* 28 px */
    uint32_t label;     /* 32 px, button text */
    uint32_t caption;   /* 24 px, nav labels / timestamps */
    uint32_t micro;     /* 20 px, badges / chips */
} qeaf_dm_type_t;

static inline qeaf_dm_type_t qeaf_dm_type_default(void)
{
    qeaf_dm_type_t t;
    t.display = 64u;
    t.headline = 48u;
    t.title = 32u;
    t.body = 28u;
    t.label = 32u;
    t.caption = 24u;
    t.micro = 20u;
    return t;
}

static inline uint32_t qeaf_dm_scale_px(uint32_t base, int32_t percent)
{
    int32_t v;
    if(percent < 50) percent = 50;
    if(percent > 200) percent = 200;
    v = (int32_t)(((int64_t)base * percent + 50) / 100);
    if(v < 1) v = 1;
    return (uint32_t)v;
}

/* Applies the LinuxViolet OS font-scale percentage (85..150 for QEAF) to the
 * whole type ramp. Read qeaf_font_scale_percent(api) once at app startup. */
static inline qeaf_dm_type_t qeaf_dm_type_scaled(int32_t percent)
{
    qeaf_dm_type_t t = qeaf_dm_type_default();
    t.display = qeaf_dm_scale_px(t.display, percent);
    t.headline = qeaf_dm_scale_px(t.headline, percent);
    t.title = qeaf_dm_scale_px(t.title, percent);
    t.body = qeaf_dm_scale_px(t.body, percent);
    t.label = qeaf_dm_scale_px(t.label, percent);
    t.caption = qeaf_dm_scale_px(t.caption, percent);
    t.micro = qeaf_dm_scale_px(t.micro, percent);
    return t;
}

typedef struct {
    uint16_t background;
    uint16_t surface;
    uint16_t surface_alt;
    uint16_t surface_inverse;
    uint16_t text;
    uint16_t text_muted;
    uint16_t text_inverse;
    uint16_t outline;
    uint16_t primary;
    uint16_t on_primary;
    uint16_t primary_soft;
    uint16_t primary_dark;
    uint16_t info;
    uint16_t info_soft;
    uint16_t success;
    uint16_t success_soft;
    uint16_t warning;
    uint16_t warning_soft;
    uint16_t error;
    uint16_t error_soft;
    uint16_t highlight;
    uint16_t shadow;
    uint8_t dark;
} qeaf_dm_theme_t;

static inline qeaf_dm_theme_t qeaf_dm_theme_light(void)
{
    qeaf_dm_theme_t t;
    t.background = QEAF_DM_RGB565(247, 248, 252);
    t.surface = QEAF_DM_RGB565(255, 255, 255);
    t.surface_alt = QEAF_DM_RGB565(241, 243, 248);
    t.surface_inverse = QEAF_DM_RGB565(28, 29, 33);
    t.text = QEAF_DM_RGB565(20, 22, 26);
    t.text_muted = QEAF_DM_RGB565(95, 102, 115);
    t.text_inverse = QEAF_DM_RGB565(255, 255, 255);
    t.outline = QEAF_DM_RGB565(217, 222, 232);
    t.primary = QEAF_DM_RGB565(92, 43, 224);
    t.on_primary = QEAF_DM_RGB565(255, 255, 255);
    t.primary_soft = QEAF_DM_RGB565(237, 230, 255);
    t.primary_dark = QEAF_DM_RGB565(69, 27, 184);
    t.info = QEAF_DM_RGB565(37, 99, 235);
    t.info_soft = QEAF_DM_RGB565(219, 234, 254);
    t.success = QEAF_DM_RGB565(22, 163, 74);
    t.success_soft = QEAF_DM_RGB565(220, 252, 231);
    t.warning = QEAF_DM_RGB565(202, 138, 4);
    t.warning_soft = QEAF_DM_RGB565(254, 243, 199);
    t.error = QEAF_DM_RGB565(220, 38, 38);
    t.error_soft = QEAF_DM_RGB565(254, 226, 226);
    t.highlight = QEAF_DM_RGB565(255, 255, 255);
    t.shadow = QEAF_DM_RGB565(201, 206, 216);
    t.dark = 0;
    return t;
}

static inline qeaf_dm_theme_t qeaf_dm_theme_dark(void)
{
    qeaf_dm_theme_t t;
    t.background = QEAF_DM_RGB565(16, 17, 20);
    t.surface = QEAF_DM_RGB565(27, 28, 32);
    t.surface_alt = QEAF_DM_RGB565(38, 40, 46);
    t.surface_inverse = QEAF_DM_RGB565(245, 246, 250);
    t.text = QEAF_DM_RGB565(244, 246, 250);
    t.text_muted = QEAF_DM_RGB565(167, 172, 184);
    t.text_inverse = QEAF_DM_RGB565(20, 22, 26);
    t.outline = QEAF_DM_RGB565(58, 61, 70);
    t.primary = QEAF_DM_RGB565(155, 135, 255);
    t.on_primary = QEAF_DM_RGB565(20, 15, 40);
    t.primary_soft = QEAF_DM_RGB565(46, 37, 88);
    t.primary_dark = QEAF_DM_RGB565(120, 99, 232);
    t.info = QEAF_DM_RGB565(96, 165, 250);
    t.info_soft = QEAF_DM_RGB565(30, 58, 108);
    t.success = QEAF_DM_RGB565(74, 222, 128);
    t.success_soft = QEAF_DM_RGB565(22, 74, 44);
    t.warning = QEAF_DM_RGB565(251, 191, 36);
    t.warning_soft = QEAF_DM_RGB565(84, 62, 14);
    t.error = QEAF_DM_RGB565(248, 113, 113);
    t.error_soft = QEAF_DM_RGB565(94, 30, 30);
    t.highlight = QEAF_DM_RGB565(52, 55, 63);
    t.shadow = QEAF_DM_RGB565(8, 9, 11);
    t.dark = 1;
    return t;
}

/* Neutral soft/neumorphic palette from the Neumorphism and style-guide sheets. */
static inline qeaf_dm_theme_t qeaf_dm_theme_neutral(void)
{
    qeaf_dm_theme_t t;
    t.background = QEAF_DM_RGB565(233, 235, 239);
    t.surface = QEAF_DM_RGB565(238, 240, 244);
    t.surface_alt = QEAF_DM_RGB565(226, 229, 234);
    t.surface_inverse = QEAF_DM_RGB565(24, 25, 29);
    t.text = QEAF_DM_RGB565(29, 31, 35);
    t.text_muted = QEAF_DM_RGB565(107, 114, 128);
    t.text_inverse = QEAF_DM_RGB565(255, 255, 255);
    t.outline = QEAF_DM_RGB565(210, 214, 221);
    t.primary = QEAF_DM_RGB565(92, 43, 224);
    t.on_primary = QEAF_DM_RGB565(255, 255, 255);
    t.primary_soft = QEAF_DM_RGB565(237, 230, 255);
    t.primary_dark = QEAF_DM_RGB565(69, 27, 184);
    t.info = QEAF_DM_RGB565(37, 99, 235);
    t.info_soft = QEAF_DM_RGB565(219, 234, 254);
    t.success = QEAF_DM_RGB565(22, 163, 74);
    t.success_soft = QEAF_DM_RGB565(220, 252, 231);
    t.warning = QEAF_DM_RGB565(202, 138, 4);
    t.warning_soft = QEAF_DM_RGB565(254, 243, 199);
    t.error = QEAF_DM_RGB565(220, 38, 38);
    t.error_soft = QEAF_DM_RGB565(254, 226, 226);
    t.highlight = QEAF_DM_RGB565(255, 255, 255);
    t.shadow = QEAF_DM_RGB565(195, 200, 209);
    t.dark = 0;
    return t;
}

/* ------------------------------------------------------------ colour utils */

static inline int32_t qeaf_dm_clamp(int32_t v, int32_t lo, int32_t hi)
{
    if(v < lo) return lo;
    if(v > hi) return hi;
    return v;
}

static inline int32_t qeaf_dm_expand5(uint16_t v)
{
    int32_t x = (int32_t)v;
    return (x << 3) | (x >> 2);
}

static inline int32_t qeaf_dm_expand6(uint16_t v)
{
    int32_t x = (int32_t)v;
    return (x << 2) | (x >> 4);
}

static inline uint16_t qeaf_dm_blend(uint16_t a, uint16_t b, uint32_t num, uint32_t den)
{
    int32_t ar, ag, ab, br, bg, bb;
    if(den == 0u) return a;
    if(num > den) num = den;
    ar = qeaf_dm_expand5((a >> 11) & 0x1Fu);
    ag = qeaf_dm_expand6((a >> 5) & 0x3Fu);
    ab = qeaf_dm_expand5(a & 0x1Fu);
    br = qeaf_dm_expand5((b >> 11) & 0x1Fu);
    bg = qeaf_dm_expand6((b >> 5) & 0x3Fu);
    bb = qeaf_dm_expand5(b & 0x1Fu);
    ar += (br - ar) * (int32_t)num / (int32_t)den;
    ag += (bg - ag) * (int32_t)num / (int32_t)den;
    ab += (bb - ab) * (int32_t)num / (int32_t)den;
    return QEAF_DM_RGB565(qeaf_dm_clamp(ar, 0, 255), qeaf_dm_clamp(ag, 0, 255),
                          qeaf_dm_clamp(ab, 0, 255));
}

static inline uint16_t qeaf_dm_darken(uint16_t c, uint32_t pct)
{
    return qeaf_dm_blend(c, 0x0000, pct, 100u);
}

static inline uint16_t qeaf_dm_lighten(uint16_t c, uint32_t pct)
{
    return qeaf_dm_blend(c, 0xFFFF, pct, 100u);
}

/* --------------------------------------------------------------- primitives */

static inline void qeaf_dm_rect(const qeaf_app_api_v6 *api,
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

static inline void qeaf_dm_circle(const qeaf_app_api_v6 *api,
                                  int32_t cx, int32_t cy, int32_t r, uint16_t colour)
{
    if(r <= 0) return;
    qeaf_dm_rect(api, cx - r, cy - r, r * 2, r * 2, r, colour);
}

static inline void qeaf_dm_ring(const qeaf_app_api_v6 *api,
                                int32_t cx, int32_t cy, int32_t r,
                                int32_t thickness, uint16_t colour, uint16_t under)
{
    if(api == NULL || r <= 1 || thickness <= 0) return;
    qeaf_dm_circle(api, cx, cy, r, colour);
    if(r - thickness > 0) qeaf_dm_circle(api, cx, cy, r - thickness, under);
}

static inline void qeaf_dm_line(const qeaf_app_api_v6 *api,
                                int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                int32_t thickness, uint16_t colour)
{
    int32_t dx, dy, dist, steps, r, i;
    if(api == NULL) return;
    dx = x1 - x0;
    dy = y1 - y0;
    if(dx < 0) dx = -dx;
    if(dy < 0) dy = -dy;
    dist = dx > dy ? dx : dy;
    r = thickness / 2;
    if(r < 1) r = 1;
    if(dist == 0) {
        qeaf_dm_circle(api, x0, y0, r, colour);
        return;
    }
    steps = dist / 2;
    if(steps < 1) steps = 1;
    for(i = 0; i <= steps; i++) {
        int32_t x = x0 + (x1 - x0) * i / steps;
        int32_t y = y0 + (y1 - y0) * i / steps;
        qeaf_dm_circle(api, x, y, r, colour);
    }
}

static inline void qeaf_dm_elevation(const qeaf_app_api_v6 *api,
                                     int32_t x, int32_t y, int32_t w, int32_t h,
                                     int32_t radius, uint32_t level)
{
    if(api == NULL || api->draw_elevation == NULL) return;
    if(level == 0u) return;
    (void)api->draw_elevation(x, y, w, h, radius, level);
}

static inline int32_t qeaf_dm_hit_rect(qeaf_rect_t r, int32_t x, int32_t y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/* Expand a small control to the minimum 44 dp touch target while keeping its
 * visual centre. */
static inline int32_t qeaf_dm_hit_target(qeaf_rect_t r, int32_t x, int32_t y,
                                         int32_t min_touch)
{
    int32_t cx, cy, hw, hh;
    if(min_touch < 1) min_touch = 1;
    if(r.w >= min_touch && r.h >= min_touch) return qeaf_dm_hit_rect(r, x, y);
    cx = r.x + r.w / 2;
    cy = r.y + r.h / 2;
    hw = (r.w > min_touch ? r.w : min_touch) / 2;
    hh = (r.h > min_touch ? r.h : min_touch) / 2;
    return x >= cx - hw && x <= cx + hw && y >= cy - hh && y <= cy + hh;
}

/* --------------------------------------------------------------- text hook */

/* App-supplied outline text renderer. Return 0 on success. `draw` paints the
 * line box starting at (x, y) using the org.vqeafengine.fonts metrics:
 * baseline = round(1.19 * size_px), cap height = round(0.70 * size_px) and
 * line height = round(1.50 * size_px). `measure` returns the advance width.
 * When a callback is NULL the library degrades to the runtime's ABI v6 text
 * call (the technical 8x8 fallback). Centering helpers below use the visual
 * cap-height box, so labels sit optically in the middle of buttons, chips,
 * navigation items and dialogs. */
typedef struct {
    void *ctx;
    int (*draw)(void *ctx, int32_t x, int32_t y, const char *text,
                uint32_t size_px, int bold, uint16_t fg, uint16_t bg);
    int32_t (*measure)(void *ctx, const char *text, uint32_t size_px, int bold);
} qeaf_dm_text_t;

static inline uint32_t qeaf_dm_strlen(const char *s)
{
    uint32_t n = 0u;
    if(s == NULL) return 0u;
    while(s[n] != '\0') n++;
    return n;
}

static inline int32_t qeaf_dm_text_line_height(uint32_t size_px)
{
    return (int32_t)((size_px * 150u + 50u) / 100u);
}

static inline int32_t qeaf_dm_text_baseline(uint32_t size_px)
{
    return (int32_t)((size_px * 119u + 50u) / 100u);
}

static inline int32_t qeaf_dm_text_cap_height(uint32_t size_px)
{
    return (int32_t)((size_px * 70u + 50u) / 100u);
}

/* Top y to pass to the text renderer so the visual cap-height box is centred
 * on `center_y`. Outline hooks follow the font metrics above; the runtime 8x8
 * fallback draws a size_px-tall cell starting at y. */
static inline int32_t qeaf_dm_text_top_center(const qeaf_dm_text_t *hook,
                                              uint32_t size_px,
                                              int32_t center_y)
{
    if(hook != NULL && hook->draw != NULL)
        return center_y - qeaf_dm_text_baseline(size_px) +
               qeaf_dm_text_cap_height(size_px) / 2;
    return center_y - (int32_t)size_px / 2;
}

static inline int32_t qeaf_dm_text_width(const qeaf_app_api_v6 *api,
                                         const qeaf_dm_text_t *hook,
                                         const char *text, uint32_t size_px,
                                         int bold)
{
    qeaf_text_metrics_t metrics;
    if(text == NULL || text[0] == '\0') return 0;
    if(hook != NULL && hook->measure != NULL)
        return hook->measure(hook->ctx, text, size_px, bold);
    if(api != NULL && api->measure_text != NULL) {
        metrics.width = 0;
        metrics.height = 0;
        metrics.advance = 0;
        if(api->measure_text(text, size_px, &metrics) == 0)
            return metrics.width;
    }
    return (int32_t)(qeaf_dm_strlen(text) * (size_px / 2u));
}

static inline void qeaf_dm_text_draw(const qeaf_app_api_v6 *api,
                                     const qeaf_dm_text_t *hook,
                                     int32_t x, int32_t y, const char *text,
                                     uint32_t size_px, int bold,
                                     uint16_t fg, uint16_t bg)
{
    if(text == NULL || text[0] == '\0') return;
    if(hook != NULL && hook->draw != NULL) {
        (void)hook->draw(hook->ctx, x, y, text, size_px, bold, fg, bg);
        return;
    }
    if(api != NULL && api->draw_text_ex != NULL) {
        uint32_t weight = bold ? QEAF_TEXT_WEIGHT_BOLD : QEAF_TEXT_WEIGHT_REGULAR;
        (void)api->draw_text_ex(x, y, text, size_px, weight, fg, bg);
    }
}

static inline void qeaf_dm_text_center(const qeaf_app_api_v6 *api,
                                       const qeaf_dm_text_t *hook,
                                       int32_t x, int32_t y, int32_t w, int32_t h,
                                       const char *text, uint32_t size_px,
                                       int bold, uint16_t fg, uint16_t bg)
{
    int32_t tw, tx, ty;
    if(text == NULL || text[0] == '\0') return;
    tw = qeaf_dm_text_width(api, hook, text, size_px, bold);
    tx = x + (w - tw) / 2;
    ty = qeaf_dm_text_top_center(hook, size_px, y + h / 2);
    qeaf_dm_text_draw(api, hook, tx, ty, text, size_px, bold, fg, bg);
}

static inline void qeaf_dm_text_left_center(const qeaf_app_api_v6 *api,
                                            const qeaf_dm_text_t *hook,
                                            int32_t x, int32_t y, int32_t h,
                                            const char *text, uint32_t size_px,
                                            int bold, uint16_t fg, uint16_t bg)
{
    if(text == NULL || text[0] == '\0') return;
    qeaf_dm_text_draw(api, hook, x, qeaf_dm_text_top_center(hook, size_px, y + h / 2),
                      text, size_px, bold, fg, bg);
}

/* ----------------------------------------------------------------- icons */

typedef enum {
    QEAF_DM_ICON_NONE = 0,
    QEAF_DM_ICON_PLUS,
    QEAF_DM_ICON_MINUS,
    QEAF_DM_ICON_CHECK,
    QEAF_DM_ICON_CLOSE,
    QEAF_DM_ICON_ARROW_RIGHT,
    QEAF_DM_ICON_ARROW_LEFT,
    QEAF_DM_ICON_CHEVRON_DOWN,
    QEAF_DM_ICON_CHEVRON_RIGHT,
    QEAF_DM_ICON_SEARCH,
    QEAF_DM_ICON_MENU,
    QEAF_DM_ICON_GRID,
    QEAF_DM_ICON_MORE,
    QEAF_DM_ICON_INFO,
    QEAF_DM_ICON_WARNING,
    QEAF_DM_ICON_ERROR,
    QEAF_DM_ICON_SUCCESS,
    QEAF_DM_ICON_MIC,
    QEAF_DM_ICON_HOME,
    QEAF_DM_ICON_USER,
    QEAF_DM_ICON_PLAY,
    QEAF_DM_ICON_REFRESH
} qeaf_dm_icon_t;

static inline void qeaf_dm_draw_icon(const qeaf_app_api_v6 *api,
                                     qeaf_dm_icon_t icon, int32_t cx, int32_t cy,
                                     int32_t size, uint16_t colour, uint16_t bg)
{
    int32_t half, t, r;
    if(api == NULL || size <= 0) return;
    if(size < 12) size = 12;
    half = size / 2;
    t = size / 8;
    if(t < 2) t = 2;
    r = size / 4;
    switch(icon) {
    case QEAF_DM_ICON_PLUS:
        qeaf_dm_rect(api, cx - half, cy - t / 2, size, t, t / 2, colour);
        qeaf_dm_rect(api, cx - t / 2, cy - half, t, size, t / 2, colour);
        break;
    case QEAF_DM_ICON_MINUS:
        qeaf_dm_rect(api, cx - half, cy - t / 2, size, t, t / 2, colour);
        break;
    case QEAF_DM_ICON_CHECK:
        qeaf_dm_line(api, cx - half, cy, cx - half / 4, cy + half / 2, t, colour);
        qeaf_dm_line(api, cx - half / 4, cy + half / 2, cx + half, cy - half / 2, t, colour);
        break;
    case QEAF_DM_ICON_CLOSE:
        qeaf_dm_line(api, cx - half, cy - half, cx + half, cy + half, t, colour);
        qeaf_dm_line(api, cx + half, cy - half, cx - half, cy + half, t, colour);
        break;
    case QEAF_DM_ICON_ARROW_RIGHT:
        qeaf_dm_line(api, cx - half, cy, cx + half, cy, t, colour);
        qeaf_dm_line(api, cx + half / 2, cy - half / 2, cx + half, cy, t, colour);
        qeaf_dm_line(api, cx + half / 2, cy + half / 2, cx + half, cy, t, colour);
        break;
    case QEAF_DM_ICON_ARROW_LEFT:
        qeaf_dm_line(api, cx + half, cy, cx - half, cy, t, colour);
        qeaf_dm_line(api, cx - half / 2, cy - half / 2, cx - half, cy, t, colour);
        qeaf_dm_line(api, cx - half / 2, cy + half / 2, cx - half, cy, t, colour);
        break;
    case QEAF_DM_ICON_CHEVRON_DOWN:
        qeaf_dm_line(api, cx - half / 2, cy - half / 4, cx, cy + half / 4, t, colour);
        qeaf_dm_line(api, cx + half / 2, cy - half / 4, cx, cy + half / 4, t, colour);
        break;
    case QEAF_DM_ICON_CHEVRON_RIGHT:
        qeaf_dm_line(api, cx - half / 4, cy - half / 2, cx + half / 4, cy, t, colour);
        qeaf_dm_line(api, cx - half / 4, cy + half / 2, cx + half / 4, cy, t, colour);
        break;
    case QEAF_DM_ICON_SEARCH:
        qeaf_dm_ring(api, cx - t / 2, cy - t / 2, r, t, colour, bg);
        qeaf_dm_line(api, cx + r / 2 - t / 2, cy + r / 2 - t / 2,
                     cx + half, cy + half, t, colour);
        break;
    case QEAF_DM_ICON_MENU:
        qeaf_dm_rect(api, cx - half, cy - half, size, t, t / 2, colour);
        qeaf_dm_rect(api, cx - half, cy - t / 2, size, t, t / 2, colour);
        qeaf_dm_rect(api, cx - half, cy + half - t, size, t, t / 2, colour);
        break;
    case QEAF_DM_ICON_GRID:
        r = size / 5;
        if(r < 2) r = 2;
        qeaf_dm_rect(api, cx - half, cy - half, size / 2 - 2, size / 2 - 2, r, colour);
        qeaf_dm_rect(api, cx + 2, cy - half, size / 2 - 2, size / 2 - 2, r, colour);
        qeaf_dm_rect(api, cx - half, cy + 2, size / 2 - 2, size / 2 - 2, r, colour);
        qeaf_dm_rect(api, cx + 2, cy + 2, size / 2 - 2, size / 2 - 2, r, colour);
        break;
    case QEAF_DM_ICON_MORE:
        r = size / 10;
        if(r < 2) r = 2;
        qeaf_dm_circle(api, cx, cy - half / 2, r, colour);
        qeaf_dm_circle(api, cx, cy, r, colour);
        qeaf_dm_circle(api, cx, cy + half / 2, r, colour);
        break;
    case QEAF_DM_ICON_INFO:
    case QEAF_DM_ICON_WARNING:
    case QEAF_DM_ICON_ERROR:
    case QEAF_DM_ICON_SUCCESS:
        qeaf_dm_circle(api, cx, cy, half, colour);
        if(icon == QEAF_DM_ICON_SUCCESS) {
            qeaf_dm_line(api, cx - half / 2, cy, cx - half / 8, cy + half / 3, t, bg);
            qeaf_dm_line(api, cx - half / 8, cy + half / 3, cx + half / 2, cy - half / 3, t, bg);
        } else if(icon == QEAF_DM_ICON_ERROR) {
            qeaf_dm_line(api, cx - half / 3, cy - half / 3, cx + half / 3, cy + half / 3, t, bg);
            qeaf_dm_line(api, cx + half / 3, cy - half / 3, cx - half / 3, cy + half / 3, t, bg);
        } else if(icon == QEAF_DM_ICON_WARNING) {
            qeaf_dm_line(api, cx, cy - half / 2, cx, cy + half / 8, t, bg);
            qeaf_dm_circle(api, cx, cy + half / 2, t / 2 + 1, bg);
        } else {
            qeaf_dm_circle(api, cx, cy - half / 2, t / 2 + 1, bg);
            qeaf_dm_line(api, cx, cy - half / 8, cx, cy + half / 2, t, bg);
        }
        break;
    case QEAF_DM_ICON_MIC:
        qeaf_dm_rect(api, cx - size / 6, cy - half, size / 3, size / 2, size / 6, colour);
        qeaf_dm_ring(api, cx, cy + size / 12, size / 3, t, colour, bg);
        qeaf_dm_line(api, cx, cy + size / 3, cx, cy + half, t, colour);
        qeaf_dm_line(api, cx - size / 6, cy + half, cx + size / 6, cy + half, t, colour);
        break;
    case QEAF_DM_ICON_HOME:
        qeaf_dm_rect(api, cx - half, cy - half, size, size, size / 8, colour);
        qeaf_dm_rect(api, cx - size / 6, cy + size / 8, size / 3, size / 3, size / 12, bg);
        break;
    case QEAF_DM_ICON_USER:
        qeaf_dm_circle(api, cx, cy - half / 2, size / 4, colour);
        qeaf_dm_rect(api, cx - half, cy + size / 6, size, size / 3, size / 3, colour);
        break;
    case QEAF_DM_ICON_PLAY:
        qeaf_dm_line(api, cx - half / 2, cy - half, cx + half / 2, cy, t, colour);
        qeaf_dm_line(api, cx + half / 2, cy, cx - half / 2, cy + half, t, colour);
        qeaf_dm_line(api, cx - half / 2, cy + half, cx - half / 2, cy - half, t, colour);
        break;
    case QEAF_DM_ICON_REFRESH:
        qeaf_dm_ring(api, cx, cy, half, t, colour, bg);
        qeaf_dm_rect(api, cx + half / 4, cy - half, t * 2, half, 0, bg);
        qeaf_dm_line(api, cx + half / 2, cy - half, cx + half, cy - half / 2, t, colour);
        break;
    default:
        qeaf_dm_circle(api, cx, cy, t / 2 + 1, colour);
        break;
    }
}

/* ----------------------------------------------------------------- buttons */

typedef enum {
    QEAF_DM_BTN_FILLED = 0,
    QEAF_DM_BTN_TONAL,
    QEAF_DM_BTN_OUTLINED,
    QEAF_DM_BTN_TEXT,
    QEAF_DM_BTN_ELEVATED,
    QEAF_DM_BTN_DESTRUCTIVE,
    QEAF_DM_BTN_INVERSE
} qeaf_dm_button_style_t;

typedef enum {
    QEAF_DM_BTN_SMALL = 0,
    QEAF_DM_BTN_MEDIUM,
    QEAF_DM_BTN_LARGE
} qeaf_dm_button_size_t;

typedef enum {
    QEAF_DM_STATE_DEFAULT = 0,
    QEAF_DM_STATE_HOVER,
    QEAF_DM_STATE_PRESSED,
    QEAF_DM_STATE_DISABLED
} qeaf_dm_state_t;

typedef struct {
    int32_t height;
    int32_t pad_x;
    int32_t gap;
    int32_t icon;
    int32_t radius;
    uint32_t text_px;
} qeaf_dm_button_metrics_t;

/* Reference "Buttons Types" heights 32/44/52 dp -> 64/88/104 px, with the
 * 16/24/32 dp horizontal padding and 16/20/24 dp icon sizes from the sheet. */
static inline qeaf_dm_button_metrics_t qeaf_dm_button_metrics(qeaf_dm_button_size_t size)
{
    qeaf_dm_button_metrics_t m;
    if(size == QEAF_DM_BTN_SMALL) {
        m.height = 64; m.pad_x = 32; m.gap = 8; m.icon = 32;
        m.radius = 32; m.text_px = 24u;
    } else if(size == QEAF_DM_BTN_LARGE) {
        m.height = 104; m.pad_x = 64; m.gap = 16; m.icon = 48;
        m.radius = 52; m.text_px = 32u;
    } else {
        m.height = 88; m.pad_x = 48; m.gap = 16; m.icon = 40;
        m.radius = 44; m.text_px = 32u;
    }
    return m;
}

static inline int32_t qeaf_dm_button_width(const qeaf_dm_button_metrics_t *m,
                                           int32_t label_w, int has_icon)
{
    int32_t w;
    if(m == NULL) return 0;
    if(label_w <= 0) return m->height;
    w = m->pad_x * 2 + label_w;
    if(has_icon) w += m->icon + m->gap;
    if(w < m->height) w = m->height;
    return w;
}

static inline void qeaf_dm_button_colors(const qeaf_dm_theme_t *theme,
                                         qeaf_dm_button_style_t style,
                                         qeaf_dm_state_t state,
                                         uint16_t backdrop,
                                         uint16_t *bg, uint16_t *fg,
                                         uint16_t *border, int *has_border)
{
    uint16_t base, text;
    int border_on = 0;
    if(theme == NULL) return;
    switch(style) {
    case QEAF_DM_BTN_TONAL:
        base = theme->primary_soft; text = theme->primary; break;
    case QEAF_DM_BTN_OUTLINED:
        base = backdrop; text = theme->primary; border_on = 1; break;
    case QEAF_DM_BTN_TEXT:
        base = backdrop; text = theme->primary; break;
    case QEAF_DM_BTN_ELEVATED:
        base = theme->surface; text = theme->text; break;
    case QEAF_DM_BTN_DESTRUCTIVE:
        base = theme->error; text = theme->on_primary; break;
    case QEAF_DM_BTN_INVERSE:
        base = theme->surface_inverse; text = theme->text_inverse; break;
    case QEAF_DM_BTN_FILLED:
    default:
        base = theme->primary; text = theme->on_primary; break;
    }
    if(state == QEAF_DM_STATE_DISABLED) {
        if(style == QEAF_DM_BTN_OUTLINED || style == QEAF_DM_BTN_TEXT) {
            base = backdrop; text = theme->text_muted;
        } else {
            base = theme->surface_alt; text = theme->text_muted;
        }
    } else if(state == QEAF_DM_STATE_HOVER) {
        if(style == QEAF_DM_BTN_FILLED || style == QEAF_DM_BTN_DESTRUCTIVE)
            base = qeaf_dm_blend(base, theme->on_primary, 10u, 100u);
        else if(style == QEAF_DM_BTN_TEXT || style == QEAF_DM_BTN_OUTLINED)
            base = theme->primary_soft;
        else if(style == QEAF_DM_BTN_TONAL)
            base = qeaf_dm_blend(base, theme->primary, 8u, 100u);
        else
            base = qeaf_dm_blend(base, theme->text, 6u, 100u);
    } else if(state == QEAF_DM_STATE_PRESSED) {
        if(style == QEAF_DM_BTN_FILLED || style == QEAF_DM_BTN_DESTRUCTIVE)
            base = style == QEAF_DM_BTN_DESTRUCTIVE ? qeaf_dm_darken(base, 16u)
                                                    : theme->primary_dark;
        else if(style == QEAF_DM_BTN_TEXT || style == QEAF_DM_BTN_OUTLINED)
            base = qeaf_dm_blend(theme->primary_soft, theme->primary, 14u, 100u);
        else if(style == QEAF_DM_BTN_TONAL)
            base = qeaf_dm_blend(base, theme->primary, 16u, 100u);
        else
            base = qeaf_dm_blend(base, theme->text, 12u, 100u);
    }
    if(bg != NULL) *bg = base;
    if(fg != NULL) *fg = text;
    if(border != NULL) *border = border_on ? theme->outline : base;
    if(has_border != NULL) *has_border = border_on;
}

/* Draws a full button with explicit metrics (used by the responsive helper).
 * `backdrop` is the surface behind it (needed for outlined/text states and
 * pill cut-outs); `icon` may be QEAF_DM_ICON_NONE. */
static inline void qeaf_dm_draw_button_metrics(const qeaf_app_api_v6 *api,
                                               const qeaf_dm_theme_t *theme,
                                               qeaf_rect_t rect,
                                               qeaf_dm_button_style_t style,
                                               qeaf_dm_state_t state,
                                               const char *label,
                                               qeaf_dm_icon_t icon,
                                               const qeaf_dm_button_metrics_t *metrics,
                                               uint16_t backdrop,
                                               const qeaf_dm_text_t *hook)
{
    qeaf_dm_button_metrics_t m;
    uint16_t bg, fg, border;
    int has_border = 0;
    int32_t label_w = 0, content_w, tx, ty, cy;
    int has_icon = icon != QEAF_DM_ICON_NONE;
    int has_label;
    if(theme == NULL || api == NULL || metrics == NULL) return;
    if(rect.w <= 0 || rect.h <= 0) return;
    m = *metrics;
    if(rect.h < m.height) rect.h = m.height;
    if(rect.w < rect.h) rect.w = rect.h;
    qeaf_dm_button_colors(theme, style, state, backdrop, &bg, &fg, &border, &has_border);
    has_label = label != NULL && label[0] != '\0';
    if(has_label)
        label_w = qeaf_dm_text_width(api, hook, label, m.text_px, 1);
    if(state != QEAF_DM_STATE_DISABLED &&
       (style == QEAF_DM_BTN_FILLED || style == QEAF_DM_BTN_ELEVATED ||
        style == QEAF_DM_BTN_DESTRUCTIVE) && !has_border) {
        uint32_t level = state == QEAF_DM_STATE_PRESSED ? QEAF_ELEVATION_LOW
                                                       : QEAF_ELEVATION_MEDIUM;
        if(style == QEAF_DM_BTN_ELEVATED) level = QEAF_ELEVATION_LOW;
        qeaf_dm_elevation(api, rect.x, rect.y, rect.w, rect.h, m.radius, level);
    }
    if(has_border) {
        qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, m.radius, border);
        qeaf_dm_rect(api, rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4,
                     m.radius > 2 ? m.radius - 2 : 0, bg);
    } else if(style != QEAF_DM_BTN_TEXT || state != QEAF_DM_STATE_DEFAULT) {
        qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, m.radius, bg);
    }
    content_w = label_w;
    if(has_icon) content_w += (has_label ? m.gap : 0) + m.icon;
    tx = rect.x + (rect.w - content_w) / 2;
    cy = rect.y + rect.h / 2;
    if(has_icon) {
        qeaf_dm_draw_icon(api, icon, tx + m.icon / 2, cy, m.icon, fg, bg);
        tx += m.icon + (has_label ? m.gap : 0);
    }
    if(has_label) {
        ty = qeaf_dm_text_top_center(hook, m.text_px, cy);
        qeaf_dm_text_draw(api, hook, tx, ty, label, m.text_px, 1, fg, bg);
    }
}

/* Draws a full button using the compact/M3 metric ramp for `size`. */
static inline void qeaf_dm_draw_button(const qeaf_app_api_v6 *api,
                                       const qeaf_dm_theme_t *theme,
                                       qeaf_rect_t rect,
                                       qeaf_dm_button_style_t style,
                                       qeaf_dm_state_t state,
                                       const char *label,
                                       qeaf_dm_icon_t icon,
                                       qeaf_dm_button_size_t size,
                                       uint16_t backdrop,
                                       const qeaf_dm_text_t *hook)
{
    qeaf_dm_button_metrics_t m = qeaf_dm_button_metrics(size);
    qeaf_dm_draw_button_metrics(api, theme, rect, style, state, label, icon,
                                &m, backdrop, hook);
}

/* Icon-only square button using the same styles and sizes. */
static inline void qeaf_dm_draw_icon_button(const qeaf_app_api_v6 *api,
                                            const qeaf_dm_theme_t *theme,
                                            qeaf_rect_t rect,
                                            qeaf_dm_button_style_t style,
                                            qeaf_dm_state_t state,
                                            qeaf_dm_icon_t icon,
                                            qeaf_dm_button_size_t size,
                                            uint16_t backdrop,
                                            const qeaf_dm_text_t *hook)
{
    qeaf_dm_draw_button(api, theme, rect, style, state, NULL, icon, size,
                        backdrop, hook);
}

/* Icon-only button with explicit metrics. */
static inline void qeaf_dm_draw_icon_button_metrics(const qeaf_app_api_v6 *api,
                                                    const qeaf_dm_theme_t *theme,
                                                    qeaf_rect_t rect,
                                                    qeaf_dm_button_style_t style,
                                                    qeaf_dm_state_t state,
                                                    qeaf_dm_icon_t icon,
                                                    const qeaf_dm_button_metrics_t *metrics,
                                                    uint16_t backdrop,
                                                    const qeaf_dm_text_t *hook)
{
    qeaf_dm_draw_button_metrics(api, theme, rect, style, state, NULL, icon,
                                metrics, backdrop, hook);
}

/* ------------------------------------------------------------------- FAB */

typedef enum {
    QEAF_DM_FAB_STANDARD = 0,
    QEAF_DM_FAB_MINI,
    QEAF_DM_FAB_EXTENDED
} qeaf_dm_fab_style_t;

typedef struct {
    int32_t height;
    int32_t pad_x;
    int32_t gap;
    int32_t icon;
    int32_t radius;
    uint32_t text_px;
} qeaf_dm_fab_metrics_t;

static inline qeaf_dm_fab_metrics_t qeaf_dm_fab_metrics(qeaf_dm_fab_style_t style)
{
    qeaf_dm_fab_metrics_t m;
    if(style == QEAF_DM_FAB_MINI) {
        m.height = 80; m.pad_x = 24; m.gap = 8; m.icon = 32;
        m.radius = 40; m.text_px = 24u;
    } else if(style == QEAF_DM_FAB_EXTENDED) {
        m.height = 96; m.pad_x = 24; m.gap = 16; m.icon = 48;
        m.radius = 48; m.text_px = 28u;
    } else {
        m.height = 112; m.pad_x = 32; m.gap = 16; m.icon = 48;
        m.radius = 56; m.text_px = 28u;
    }
    return m;
}

static inline int32_t qeaf_dm_fab_width(qeaf_dm_fab_style_t style,
                                        int32_t label_w)
{
    qeaf_dm_fab_metrics_t m = qeaf_dm_fab_metrics(style);
    if(style != QEAF_DM_FAB_EXTENDED || label_w <= 0) return m.height;
    return m.pad_x + m.icon + m.gap + label_w + m.pad_x;
}

static inline void qeaf_dm_draw_fab(const qeaf_app_api_v6 *api,
                                    const qeaf_dm_theme_t *theme,
                                    qeaf_rect_t rect,
                                    qeaf_dm_fab_style_t style,
                                    qeaf_dm_icon_t icon, const char *label,
                                    const qeaf_dm_text_t *hook)
{
    qeaf_dm_fab_metrics_t m;
    int32_t label_w = 0, content_w, tx, cy;
    int has_label;
    if(api == NULL || theme == NULL || rect.w <= 0 || rect.h <= 0) return;
    m = qeaf_dm_fab_metrics(style);
    if(rect.h < m.height) rect.h = m.height;
    if(style != QEAF_DM_FAB_EXTENDED && rect.w < rect.h) rect.w = rect.h;
    has_label = style == QEAF_DM_FAB_EXTENDED && label != NULL && label[0] != '\0';
    if(has_label)
        label_w = qeaf_dm_text_width(api, hook, label, m.text_px, 1);
    qeaf_dm_elevation(api, rect.x, rect.y, rect.w, rect.h, m.radius,
                      QEAF_ELEVATION_MEDIUM);
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, m.radius, theme->primary);
    content_w = m.icon + (has_label ? m.gap + label_w : 0);
    tx = rect.x + (rect.w - content_w) / 2;
    cy = rect.y + rect.h / 2;
    qeaf_dm_draw_icon(api, icon, tx + m.icon / 2, cy, m.icon,
                      theme->on_primary, theme->primary);
    if(has_label) {
        qeaf_dm_text_draw(api, hook, tx + m.icon + m.gap,
                          qeaf_dm_text_top_center(hook, m.text_px, cy),
                          label, m.text_px, 1, theme->on_primary, theme->primary);
    }
}

/* --------------------------------------------------------------- checkbox */

static inline void qeaf_dm_draw_checkbox(const qeaf_app_api_v6 *api,
                                         const qeaf_dm_theme_t *theme,
                                         int32_t x, int32_t y, int32_t size,
                                         uint8_t checked, uint8_t disabled,
                                         const char *label, uint16_t backdrop,
                                         const qeaf_dm_text_t *hook)
{
    uint16_t box, ink, fg;
    int32_t tx;
    if(api == NULL || theme == NULL) return;
    if(size < 24) size = 24;
    if(disabled) {
        box = theme->surface_alt; ink = theme->text_muted; fg = theme->text_muted;
    } else if(checked) {
        box = theme->primary; ink = theme->on_primary; fg = theme->text;
    } else {
        box = backdrop; ink = theme->outline; fg = theme->text;
    }
    if(checked && !disabled) {
        qeaf_dm_rect(api, x, y, size, size, size / 5, box);
        qeaf_dm_draw_icon(api, QEAF_DM_ICON_CHECK, x + size / 2, y + size / 2,
                          size * 2 / 3, ink, box);
    } else {
        qeaf_dm_rect(api, x, y, size, size, size / 5, ink);
        qeaf_dm_rect(api, x + 2, y + 2, size - 4, size - 4,
                     size / 5 > 2 ? size / 5 - 2 : 0, box);
    }
    if(label != NULL && label[0] != '\0') {
        tx = x + size + QEAF_DM_SPACE_4;
        qeaf_dm_text_left_center(api, hook, tx, y, size, label,
                                 (uint32_t)(size * 7 / 10), 0, fg, backdrop);
    }
}

/* ------------------------------------------------------------------ radio */

typedef enum {
    QEAF_DM_RADIO_CLASSIC = 0,
    QEAF_DM_RADIO_BACKGROUND,
    QEAF_DM_RADIO_CONTAINED
} qeaf_dm_radio_variant_t;

/* Draws one radio option. x/y is the top-left of a 96 px tall row; `trailing`
 * (optional) is the card icon used by the contained variant. */
static inline void qeaf_dm_draw_radio(const qeaf_app_api_v6 *api,
                                      const qeaf_dm_theme_t *theme,
                                      int32_t x, int32_t y, uint8_t checked,
                                      uint8_t disabled, qeaf_dm_radio_variant_t variant,
                                      const char *label, qeaf_dm_icon_t trailing,
                                      uint16_t backdrop, const qeaf_dm_text_t *hook)
{
    int32_t d = 40, cy, tx, tw = 0, card_w, pad = QEAF_DM_SPACE_4;
    uint16_t ring_c, dot_c, fg, fill;
    if(api == NULL || theme == NULL) return;
    cy = y + 48;
    if(disabled) {
        ring_c = theme->outline; dot_c = theme->text_muted; fg = theme->text_muted;
    } else if(checked) {
        ring_c = theme->primary; dot_c = theme->primary; fg = theme->text;
    } else {
        ring_c = theme->outline; dot_c = theme->outline; fg = theme->text;
    }
    if(label != NULL && label[0] != '\0')
        tw = qeaf_dm_text_width(api, hook, label, 28u, 0);
    if(variant == QEAF_DM_RADIO_CONTAINED) {
        card_w = tw + (trailing != QEAF_DM_ICON_NONE ? 72 : 0) + 120;
        if(card_w < 240) card_w = 240;
        qeaf_dm_rect(api, x, y + 8, card_w, 80, QEAF_DM_RADIUS_MD,
                     checked && !disabled ? theme->primary : theme->outline);
        qeaf_dm_rect(api, x + 2, y + 10, card_w - 4, 76, QEAF_DM_RADIUS_MD - 2,
                     disabled ? theme->surface_alt : theme->surface);
        fill = disabled ? theme->surface_alt : theme->surface;
    } else if(variant == QEAF_DM_RADIO_BACKGROUND) {
        int32_t bgw = tw + 96;
        if(bgw < 200) bgw = 200;
        fill = disabled ? theme->surface_alt
                        : (checked ? theme->primary_soft : backdrop);
        qeaf_dm_rect(api, x, y + 12, bgw, 72, QEAF_DM_RADIUS_MD, fill);
    } else {
        fill = backdrop;
    }
    qeaf_dm_ring(api, x + pad + d / 2, cy, d / 2, 4, ring_c, fill);
    if(checked) qeaf_dm_circle(api, x + pad + d / 2, cy, d / 4, dot_c);
    tx = x + pad + d + QEAF_DM_SPACE_4;
    if(label != NULL && label[0] != '\0')
        qeaf_dm_text_left_center(api, hook, tx, cy - 24, 48, label, 28u, 0,
                                 fg, fill);
    if(variant == QEAF_DM_RADIO_CONTAINED && trailing != QEAF_DM_ICON_NONE)
        qeaf_dm_draw_icon(api, trailing, x + card_w - 48, cy, 36,
                          disabled ? theme->text_muted : theme->primary, fill);
}

/* ----------------------------------------------------------------- toggle */

typedef enum {
    QEAF_DM_TOGGLE_MATERIAL = 0,
    QEAF_DM_TOGGLE_SOFT
} qeaf_dm_toggle_style_t;

#define QEAF_DM_TOGGLE_W 104
#define QEAF_DM_TOGGLE_H 56

static inline void qeaf_dm_draw_toggle(const qeaf_app_api_v6 *api,
                                       const qeaf_dm_theme_t *theme,
                                       qeaf_rect_t rect, uint8_t on,
                                       uint8_t disabled, qeaf_dm_toggle_style_t style,
                                       uint8_t show_check,
                                       const qeaf_dm_text_t *hook)
{
    int32_t thumb, pad, tx, ty;
    uint16_t track, knob, ink;
    if(api == NULL || theme == NULL || rect.w <= 0 || rect.h <= 0) return;
    if(rect.w < rect.h * 2) rect.w = rect.h * 2;
    pad = rect.h / 7;
    thumb = rect.h - pad * 2;
    if(disabled) {
        track = theme->surface_alt; knob = theme->surface; ink = theme->text_muted;
    } else if(style == QEAF_DM_TOGGLE_SOFT) {
        track = on ? theme->primary : theme->surface_alt;
        knob = on ? theme->highlight : theme->surface;
        ink = on ? theme->on_primary : theme->text_muted;
    } else {
        track = on ? theme->primary : theme->outline;
        knob = theme->on_primary;
        ink = on ? theme->primary : theme->text_muted;
    }
    if(style == QEAF_DM_TOGGLE_SOFT) {
        qeaf_dm_rect(api, rect.x - 2, rect.y - 2, rect.w + 4, rect.h + 4,
                     rect.h / 2 + 2, theme->highlight);
        qeaf_dm_rect(api, rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4,
                     rect.h / 2, theme->shadow);
    }
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, rect.h / 2, track);
    tx = on ? rect.x + rect.w - pad - thumb : rect.x + pad;
    ty = rect.y + pad;
    if(style == QEAF_DM_TOGGLE_SOFT)
        qeaf_dm_circle(api, tx + thumb / 2 + 2, ty + thumb / 2 + 2, thumb / 2,
                       theme->shadow);
    qeaf_dm_circle(api, tx + thumb / 2, ty + thumb / 2, thumb / 2, knob);
    if(show_check && on)
        qeaf_dm_draw_icon(api, QEAF_DM_ICON_CHECK, tx + thumb / 2, ty + thumb / 2,
                          thumb / 2, ink, knob);
    (void)hook;
}

/* --------------------------------------------------------------- segmented */

static inline void qeaf_dm_draw_segmented(const qeaf_app_api_v6 *api,
                                          const qeaf_dm_theme_t *theme,
                                          qeaf_rect_t rect, const char *const *labels,
                                          uint32_t count, uint32_t selected,
                                          const qeaf_dm_text_t *hook)
{
    uint32_t i;
    int32_t inner_pad = 6, sw;
    uint16_t text_c;
    if(api == NULL || theme == NULL || labels == NULL || count == 0u || rect.w <= 0) return;
    if(rect.h < 72) rect.h = 72;
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, rect.h / 2, theme->surface_alt);
    sw = (rect.w - inner_pad * 2) / (int32_t)count;
    for(i = 0u; i < count; i++) {
        int32_t sx = rect.x + inner_pad + (int32_t)i * sw;
        int sel = i == selected;
        qeaf_rect_t cell;
        cell.x = sx; cell.y = rect.y + inner_pad; cell.w = sw; cell.h = rect.h - inner_pad * 2;
        if(sel)
            qeaf_dm_rect(api, cell.x, cell.y, cell.w, cell.h, cell.h / 2,
                         theme->surface_inverse);
        text_c = sel ? theme->text_inverse : theme->text_muted;
        qeaf_dm_text_center(api, hook, cell.x, cell.y, cell.w, cell.h,
                            labels[i] != NULL ? labels[i] : "", 26u, sel,
                            text_c, sel ? theme->surface_inverse : theme->surface_alt);
    }
}

static inline int32_t qeaf_dm_segmented_hit(qeaf_rect_t rect, uint32_t count,
                                            int32_t x, int32_t y)
{
    int32_t sw;
    if(count == 0u || !qeaf_dm_hit_rect(rect, x, y)) return -1;
    sw = rect.w / (int32_t)count;
    if(sw <= 0) return -1;
    {
        int32_t idx = (x - rect.x) / sw;
        if(idx < 0) idx = 0;
        if(idx >= (int32_t)count) idx = (int32_t)count - 1;
        return idx;
    }
}

/* --------------------------------------------------------------- search bar */

typedef enum {
    QEAF_DM_SEARCH_NONE = 0,
    QEAF_DM_SEARCH_FIELD,
    QEAF_DM_SEARCH_BUTTON,
    QEAF_DM_SEARCH_MIC,
    QEAF_DM_SEARCH_AVATAR
} qeaf_dm_search_part_t;

/* Reference "Search bar size": 48 dp touch height -> 96 px, 16 dp text -> 32 px,
 * 24 dp icons -> 48 px, 32 dp avatar -> 64 px and 8/4 dp side insets. */
static inline void qeaf_dm_draw_search_bar(const qeaf_app_api_v6 *api,
                                           const qeaf_dm_theme_t *theme,
                                           qeaf_rect_t rect, const char *placeholder,
                                           uint8_t has_avatar,
                                           const qeaf_dm_text_t *hook)
{
    int32_t pad = 20, icon = 48, avatar = 64;
    int32_t mx, tx, right;
    if(api == NULL || theme == NULL || rect.w <= 0) return;
    if(rect.h < 96) rect.h = 96;
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, rect.h / 2, theme->surface);
    qeaf_dm_rect(api, rect.x, rect.y + rect.h - 2, rect.w, 2, 1, theme->outline);
    mx = rect.x + pad;
    qeaf_dm_draw_icon(api, QEAF_DM_ICON_SEARCH, mx + icon / 2, rect.y + rect.h / 2,
                      icon, theme->text_muted, theme->surface);
    tx = mx + icon + 16;
    right = rect.x + rect.w - pad - (has_avatar ? avatar + 16 : 0);
    qeaf_dm_text_left_center(api, hook, tx, rect.y, rect.h,
                             placeholder != NULL ? placeholder : "", 32u, 0,
                             theme->text_muted, theme->surface);
    if(has_avatar) {
        qeaf_dm_circle(api, rect.x + rect.w - pad - avatar / 2,
                       rect.y + rect.h / 2, avatar / 2, theme->primary_soft);
        qeaf_dm_draw_icon(api, QEAF_DM_ICON_USER,
                          rect.x + rect.w - pad - avatar / 2,
                          rect.y + rect.h / 2, 36, theme->primary,
                          theme->primary_soft);
    }
    /* Microphone ghost control, right of the field text. */
    if(right > tx) {
        int32_t mic_x = right - icon / 2;
        qeaf_dm_ring(api, mic_x, rect.y + rect.h / 2, icon / 2, 2,
                     theme->outline, theme->surface);
        qeaf_dm_draw_icon(api, QEAF_DM_ICON_MIC, mic_x, rect.y + rect.h / 2,
                          30, theme->text_muted, theme->surface);
    }
}

static inline qeaf_dm_search_part_t qeaf_dm_search_hit(qeaf_rect_t rect,
                                                       uint8_t has_avatar,
                                                       int32_t x, int32_t y)
{
    int32_t pad = 20, icon = 48, avatar = 64;
    int32_t mx, mic_cx, avatar_cx;
    if(!qeaf_dm_hit_rect(rect, x, y)) return QEAF_DM_SEARCH_NONE;
    mx = rect.x + pad;
    if(x < mx + icon + 16) return QEAF_DM_SEARCH_BUTTON;
    if(has_avatar) {
        avatar_cx = rect.x + rect.w - pad - avatar / 2;
        if(x >= avatar_cx - avatar / 2) return QEAF_DM_SEARCH_AVATAR;
    }
    mic_cx = rect.x + rect.w - pad - (has_avatar ? avatar + 16 : 0) - icon / 2;
    if(x >= mic_cx - icon / 2 && x <= mic_cx + icon / 2) return QEAF_DM_SEARCH_MIC;
    return QEAF_DM_SEARCH_FIELD;
}

/* -------------------------------------------------------------- bottom nav */

typedef struct {
    qeaf_dm_icon_t icon;
    const char *label;
    uint8_t selected;
} qeaf_dm_nav_item_t;

/* Standard nav height 56 dp -> 112 px; the 5-item center-FAB variant uses
 * 72 dp -> 144 px with a 104 px raised circular action, 48 px icons,
 * 24 px labels and a 4 px active indicator, matching Navbar Size Guidelines. */
static inline int32_t qeaf_dm_navbar_height(uint8_t center_fab)
{
    return center_fab ? 144 : 112;
}

static inline void qeaf_dm_draw_navbar(const qeaf_app_api_v6 *api,
                                       const qeaf_dm_theme_t *theme,
                                       qeaf_rect_t rect,
                                       const qeaf_dm_nav_item_t *items,
                                       uint32_t count, uint8_t center_fab,
                                       const qeaf_dm_text_t *hook)
{
    uint32_t i;
    int32_t col_w, cy;
    if(api == NULL || theme == NULL || items == NULL || count == 0u || rect.w <= 0) return;
    if(rect.h < qeaf_dm_navbar_height(center_fab)) rect.h = qeaf_dm_navbar_height(center_fab);
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, 0, theme->surface);
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, 2, 1, theme->outline);
    col_w = rect.w / (int32_t)count;
    cy = rect.y + 44;
    for(i = 0u; i < count; i++) {
        int32_t cx = rect.x + col_w * (int32_t)i + col_w / 2;
        int is_center = center_fab && count == 5u && i == 2u;
        uint16_t fg = items[i].selected ? theme->primary : theme->text_muted;
        if(is_center) {
            int32_t fab_d = 104;
            qeaf_dm_elevation(api, cx - fab_d / 2, rect.y - 20, fab_d, fab_d,
                              fab_d / 2, QEAF_ELEVATION_MEDIUM);
            qeaf_dm_circle(api, cx, rect.y + 30, fab_d / 2, theme->primary);
            qeaf_dm_draw_icon(api, items[i].icon, cx, rect.y + 30, 48,
                              theme->on_primary, theme->primary);
            continue;
        }
        if(items[i].selected)
            qeaf_dm_rect(api, cx - 28, rect.y, 56, 4, 2, theme->primary);
        qeaf_dm_draw_icon(api, items[i].icon, cx, cy, 48, fg,
                          items[i].selected ? theme->surface : theme->surface);
        if(items[i].label != NULL && items[i].label[0] != '\0')
            qeaf_dm_text_center(api, hook, cx - col_w / 2, rect.y + 72,
                                col_w, 32, items[i].label, 24u,
                                items[i].selected ? 1 : 0, fg, theme->surface);
    }
}

static inline int32_t qeaf_dm_navbar_hit(qeaf_rect_t rect, uint32_t count,
                                         uint8_t center_fab, int32_t x, int32_t y)
{
    int32_t col_w, idx;
    if(count == 0u || !qeaf_dm_hit_rect(rect, x, y)) return -1;
    col_w = rect.w / (int32_t)count;
    if(col_w <= 0) return -1;
    idx = (x - rect.x) / col_w;
    if(idx < 0) idx = 0;
    if(idx >= (int32_t)count) idx = (int32_t)count - 1;
    (void)center_fab;
    return idx;
}

/* ==========================================================================
 * Responsive layout policy (bridges qeaf_responsive.h metrics to the 720x1560
 * QEAF canvas coordinate system).
 * ========================================================================== */

#define QEAF_DM_NAV_BOTTOM 0u
#define QEAF_DM_NAV_RAIL 1u
#define QEAF_DM_CONTENT_MAX_MEDIUM 1040
#define QEAF_DM_CONTENT_MAX_EXPANDED 1240
#define QEAF_DM_NAV_RAIL_W 112
#define QEAF_DM_RESP_MODAL_MEDIUM 640
#define QEAF_DM_RESP_MODAL_EXPANDED 760

typedef struct {
    int32_t width, height;
    int32_t margin, gutter;
    qeaf_rect_t safe;      /* canvas bounds minus responsive margins */
    qeaf_rect_t content;   /* centred max-width column, nav excluded */
    uint8_t window_class;  /* QEAF_RESP_COMPACT/MEDIUM/EXPANDED */
    uint8_t orientation;   /* QEAF_RESP_PORTRAIT/LANDSCAPE/SQUARE */
    uint8_t size_class;    /* QEAF_RESP_SHORT/TALL */
    uint8_t input;         /* QEAF_RESP_INPUT_* */
    uint8_t nav_mode;      /* QEAF_DM_NAV_BOTTOM / QEAF_DM_NAV_RAIL */
} qeaf_dm_responsive_t;

/* Builds the canvas layout from the OS responsive metrics. `canvas_w` and
 * `canvas_h` are the current app canvas dimensions in canvas pixels (the
 * default is 720x1560). When `metrics` is NULL the breakpoint class is derived
 * from the canvas dimensions (compact < 900, expanded >= 1300). */
static inline qeaf_dm_responsive_t qeaf_dm_responsive_from_metrics(
    const qeaf_resp_metrics_t *metrics, int32_t canvas_w, int32_t canvas_h)
{
    qeaf_dm_responsive_t r;
    int32_t avail_x, avail_y, avail_w, avail_h, max_w;
    if(canvas_w < 0) canvas_w = 0;
    if(canvas_h < 0) canvas_h = 0;
    r.width = canvas_w;
    r.height = canvas_h;
    if(metrics != NULL) {
        r.window_class = metrics->window_class;
        r.orientation = metrics->orientation;
        r.size_class = metrics->size_class;
        r.input = metrics->input;
    } else {
        r.window_class = canvas_w < 900 ? QEAF_RESP_COMPACT
                        : (canvas_w < 1300 ? QEAF_RESP_MEDIUM : QEAF_RESP_EXPANDED);
        r.orientation = qeaf_resp_orientation(canvas_w, canvas_h);
        r.size_class = canvas_h <= 760 ? QEAF_RESP_SHORT : QEAF_RESP_TALL;
        r.input = QEAF_RESP_INPUT_TOUCH;
    }
    if(r.window_class == QEAF_RESP_EXPANDED) { r.margin = 64; r.gutter = 32; }
    else if(r.window_class == QEAF_RESP_MEDIUM) { r.margin = 48; r.gutter = 24; }
    else { r.margin = 32; r.gutter = 16; }
    r.safe.x = r.margin;
    r.safe.y = r.margin;
    r.safe.w = canvas_w - r.margin * 2;
    r.safe.h = canvas_h - r.margin * 2;
    if(r.safe.w < 0) r.safe.w = 0;
    if(r.safe.h < 0) r.safe.h = 0;
    r.nav_mode = r.window_class == QEAF_RESP_COMPACT ? QEAF_DM_NAV_BOTTOM
                                                     : QEAF_DM_NAV_RAIL;
    avail_x = r.safe.x;
    avail_y = r.safe.y;
    avail_w = r.safe.w;
    avail_h = r.safe.h;
    if(r.nav_mode == QEAF_DM_NAV_RAIL) {
        avail_x += QEAF_DM_NAV_RAIL_W + r.gutter;
        avail_w -= QEAF_DM_NAV_RAIL_W + r.gutter;
    } else {
        avail_h -= qeaf_dm_navbar_height(0) + r.gutter;
    }
    if(avail_w < 0) avail_w = 0;
    if(avail_h < 0) avail_h = 0;
    if(r.window_class == QEAF_RESP_COMPACT) max_w = avail_w;
    else if(r.window_class == QEAF_RESP_MEDIUM)
        max_w = avail_w < QEAF_DM_CONTENT_MAX_MEDIUM ? avail_w : QEAF_DM_CONTENT_MAX_MEDIUM;
    else
        max_w = avail_w < QEAF_DM_CONTENT_MAX_EXPANDED ? avail_w : QEAF_DM_CONTENT_MAX_EXPANDED;
    if(max_w < 0) max_w = 0;
    r.content.x = avail_x + (avail_w - max_w) / 2;
    r.content.y = avail_y;
    r.content.w = max_w;
    r.content.h = avail_h;
    return r;
}

static inline qeaf_dm_responsive_t qeaf_dm_responsive_from_canvas(
    int32_t canvas_w, int32_t canvas_h)
{
    return qeaf_dm_responsive_from_metrics(NULL, canvas_w, canvas_h);
}

static inline int32_t qeaf_dm_responsive_columns(const qeaf_dm_responsive_t *r,
                                                 int32_t min_item_w,
                                                 int32_t gap)
{
    int32_t cols;
    if(r == NULL || min_item_w <= 0 || r->content.w <= 0) return 1;
    if(gap < 0) gap = 0;
    cols = (r->content.w + gap) / (min_item_w + gap);
    if(cols < 1) cols = 1;
    if(cols > 6) cols = 6;
    return cols;
}

static inline qeaf_rect_t qeaf_dm_responsive_cell_rect(
    const qeaf_dm_responsive_t *r, int32_t index, int32_t count,
    int32_t min_item_w, int32_t gap, int32_t item_h, int32_t origin_y)
{
    qeaf_rect_t cell = { 0, 0, 0, 0 };
    int32_t cols, cell_w, col, row;
    if(r == NULL || index < 0 || index >= count || item_h <= 0) return cell;
    cols = qeaf_dm_responsive_columns(r, min_item_w, gap);
    if(gap < 0) gap = 0;
    cell_w = (r->content.w - gap * (cols - 1)) / cols;
    if(cell_w <= 0) return cell;
    col = index % cols;
    row = index / cols;
    cell.x = r->content.x + col * (cell_w + gap);
    cell.y = r->content.y + origin_y + row * (item_h + gap);
    cell.w = cell_w;
    cell.h = item_h;
    return cell;
}

/* Responsive modal: fills the content width on compact, caps at 640/760 px on
 * medium/expanded and centres inside the content column. */
static inline qeaf_rect_t qeaf_dm_responsive_dialog_rect(
    const qeaf_dm_responsive_t *r, int32_t height)
{
    qeaf_rect_t d = { 0, 0, 0, 0 };
    int32_t w;
    if(r == NULL || height <= 0) return d;
    if(r->window_class == QEAF_RESP_EXPANDED)
        w = r->content.w < QEAF_DM_RESP_MODAL_EXPANDED ? r->content.w
                                                       : QEAF_DM_RESP_MODAL_EXPANDED;
    else if(r->window_class == QEAF_RESP_MEDIUM)
        w = r->content.w < QEAF_DM_RESP_MODAL_MEDIUM ? r->content.w
                                                     : QEAF_DM_RESP_MODAL_MEDIUM;
    else
        w = r->content.w;
    if(w > r->width) w = r->width;
    if(height > r->content.h) height = r->content.h;
    d.w = w;
    d.h = height;
    d.x = r->content.x + (r->content.w - w) / 2;
    d.y = r->content.y + (r->content.h - height) / 2;
    return d;
}

static inline qeaf_rect_t qeaf_dm_responsive_nav_rect(
    const qeaf_dm_responsive_t *r)
{
    qeaf_rect_t n = { 0, 0, 0, 0 };
    if(r == NULL) return n;
    if(r->nav_mode == QEAF_DM_NAV_RAIL) {
        n.x = r->safe.x;
        n.y = r->safe.y;
        n.w = QEAF_DM_NAV_RAIL_W;
        n.h = r->safe.h;
    } else {
        n.x = 0;
        n.w = r->width;
        n.h = qeaf_dm_navbar_height(0);
        n.y = r->height - n.h;
    }
    return n;
}

/* Button metrics tuned for the responsive class: mobile uses the 48 dp
 * medium target with 20 dp padding, tablet keeps the default 44 dp ramp and
 * expanded uses the 48 dp rum with wider 24 dp padding. */
static inline qeaf_dm_button_metrics_t qeaf_dm_responsive_button_metrics(
    const qeaf_dm_responsive_t *r, qeaf_dm_button_size_t size)
{
    qeaf_dm_button_metrics_t m = qeaf_dm_button_metrics(size);
    if(r == NULL) return m;
    if(r->window_class == QEAF_RESP_COMPACT) {
        if(size == QEAF_DM_BTN_MEDIUM) {
            m.height = 96; m.pad_x = 40; m.gap = 12; m.icon = 40;
            m.radius = 48; m.text_px = 28u;
        } else if(size == QEAF_DM_BTN_LARGE) {
            m.height = 104; m.pad_x = 48; m.gap = 16; m.icon = 48;
            m.radius = 52; m.text_px = 32u;
        } else {
            m.height = 64; m.pad_x = 24; m.gap = 8; m.icon = 32;
            m.radius = 32; m.text_px = 24u;
        }
    } else if(r->window_class == QEAF_RESP_EXPANDED &&
              size == QEAF_DM_BTN_MEDIUM) {
        m.height = 96; m.pad_x = 48; m.gap = 16; m.icon = 40;
        m.radius = 48; m.text_px = 32u;
    }
    return m;
}

static inline void qeaf_dm_draw_nav_rail(const qeaf_app_api_v6 *api,
                                         const qeaf_dm_theme_t *theme,
                                         qeaf_rect_t rect,
                                         const qeaf_dm_nav_item_t *items,
                                         uint32_t count,
                                         const qeaf_dm_text_t *hook)
{
    uint32_t i;
    int32_t item_h;
    if(api == NULL || theme == NULL || items == NULL || count == 0u ||
       rect.w <= 0 || rect.h <= 0) return;
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, QEAF_DM_RADIUS_LG,
                 theme->surface);
    item_h = rect.h / (int32_t)count;
    if(item_h < 88) item_h = 88;
    for(i = 0u; i < count; i++) {
        int32_t iy = rect.y + (int32_t)i * item_h;
        int32_t cy = iy + item_h / 2;
        int32_t cx = rect.x + rect.w / 2;
        uint16_t fg = items[i].selected ? theme->primary : theme->text_muted;
        if(items[i].selected) {
            qeaf_dm_rect(api, rect.x + 10, iy + 10, rect.w - 20, item_h - 20,
                         QEAF_DM_RADIUS_MD, theme->primary_soft);
            qeaf_dm_rect(api, rect.x, iy + item_h / 2 - 20, 4, 40, 2,
                         theme->primary);
        }
        qeaf_dm_draw_icon(api, items[i].icon, cx, cy - 14, 44, fg,
                          items[i].selected ? theme->primary_soft : theme->surface);
        if(items[i].label != NULL && items[i].label[0] != '\0')
            qeaf_dm_text_center(api, hook, rect.x, cy + 22, rect.w, 28,
                                items[i].label, 20u, items[i].selected ? 1 : 0,
                                fg, items[i].selected ? theme->primary_soft
                                                      : theme->surface);
    }
}

static inline int32_t qeaf_dm_nav_rail_hit(qeaf_rect_t rect, uint32_t count,
                                           int32_t x, int32_t y)
{
    int32_t item_h, idx;
    if(count == 0u || !qeaf_dm_hit_rect(rect, x, y)) return -1;
    item_h = rect.h / (int32_t)count;
    if(item_h <= 0) return -1;
    idx = (y - rect.y) / item_h;
    if(idx < 0) idx = 0;
    if(idx >= (int32_t)count) idx = (int32_t)count - 1;
    return idx;
}

/* --------------------------------------------------------------- chat row */

static inline void qeaf_dm_draw_badge(const qeaf_app_api_v6 *api,
                                      const qeaf_dm_theme_t *theme,
                                      int32_t cx, int32_t cy, const char *label,
                                      uint32_t size_px, uint16_t background,
                                      const qeaf_dm_text_t *hook)
{
    int32_t w;
    if(api == NULL || theme == NULL) return;
    w = qeaf_dm_text_width(api, hook, label, size_px, 1) + 24;
    if(w < 40) w = 40;
    qeaf_dm_rect(api, cx - w / 2, cy - 24, w, 48, 24, theme->primary);
    if(label != NULL && label[0] != '\0')
        qeaf_dm_text_center(api, hook, cx - w / 2, cy - 24, w, 48, label,
                            size_px, 1, theme->on_primary, theme->primary);
    (void)background;
}

static inline void qeaf_dm_draw_chat_row(const qeaf_app_api_v6 *api,
                                         const qeaf_dm_theme_t *theme,
                                         qeaf_rect_t rect, const char *initial,
                                         const char *title, const char *preview,
                                         const char *time, uint32_t unread,
                                         uint8_t verified, uint16_t avatar_colour,
                                         const qeaf_dm_text_t *hook)
{
    int32_t pad = 24, avatar = 88, cy, tx, right;
    char count_buf[12];
    uint32_t n = 0u, v = unread;
    if(api == NULL || theme == NULL || rect.w <= 0) return;
    if(rect.h < 120) rect.h = 120;
    if(avatar_colour == 0u) avatar_colour = theme->primary_soft;
    cy = rect.y + 48;
    qeaf_dm_circle(api, rect.x + pad + avatar / 2, rect.y + rect.h / 2,
                   avatar / 2, avatar_colour);
    if(initial != NULL && initial[0] != '\0')
        qeaf_dm_text_center(api, hook, rect.x + pad, rect.y + rect.h / 2 - avatar / 2,
                            avatar, avatar, initial, 32u, 1, theme->primary,
                            avatar_colour);
    else
        qeaf_dm_draw_icon(api, QEAF_DM_ICON_USER, rect.x + pad + avatar / 2,
                          rect.y + rect.h / 2, 44, theme->primary, avatar_colour);
    tx = rect.x + pad + avatar + 24;
    right = rect.x + rect.w - pad;
    if(title != NULL && title[0] != '\0')
        qeaf_dm_text_draw(api, hook, tx, rect.y + 14, title, 32u, 1,
                          theme->text, theme->surface);
    if(preview != NULL && preview[0] != '\0') {
        int32_t preview_x = tx;
        if(verified) {
            qeaf_dm_draw_icon(api, QEAF_DM_ICON_CHECK, tx + 12, rect.y + 82, 24,
                              theme->info, theme->surface);
            preview_x += 36;
        }
        qeaf_dm_text_draw(api, hook, preview_x, rect.y + 58, preview, 28u, 0,
                          verified ? theme->info : theme->text_muted,
                          theme->surface);
    }
    if(time != NULL && time[0] != '\0') {
        int32_t tw = qeaf_dm_text_width(api, hook, time, 24u, 0);
        qeaf_dm_text_draw(api, hook, right - tw, rect.y + 16, time, 24u, 0,
                          theme->text_muted, theme->surface);
    }
    if(unread > 0u) {
        if(unread > 99u) v = 99u;
        count_buf[n++] = (char)('0' + (v / 10u) % 10u);
        if(v >= 10u) {
            count_buf[0] = (char)('0' + (v / 10u) % 10u);
            count_buf[1] = (char)('0' + v % 10u);
            n = 2u;
        } else {
            count_buf[0] = (char)('0' + v % 10u);
            n = 1u;
        }
        count_buf[n] = '\0';
        qeaf_dm_draw_badge(api, theme, right - 24, rect.y + rect.h - 36,
                           count_buf, 20u, theme->surface, hook);
    }
    (void)cy;
}

/* ------------------------------------------------------------------- chips */

static inline int32_t qeaf_dm_chip_width(const qeaf_app_api_v6 *api,
                                         const qeaf_dm_text_t *hook,
                                         const char *label, const char *meta)
{
    int32_t w = 32;
    w += qeaf_dm_text_width(api, hook, label, 28u, 1);
    if(meta != NULL && meta[0] != '\0')
        w += 16 + qeaf_dm_text_width(api, hook, meta, 24u, 1) + 24;
    return w;
}

static inline void qeaf_dm_draw_chip(const qeaf_app_api_v6 *api,
                                     const qeaf_dm_theme_t *theme,
                                     qeaf_rect_t rect, const char *label,
                                     const char *meta, uint8_t dark,
                                     const qeaf_dm_text_t *hook)
{
    uint16_t bg, fg, pill_bg, pill_fg;
    int32_t lw, tx, meta_w, meta_x;
    if(api == NULL || theme == NULL || rect.w <= 0) return;
    if(rect.h < 56) rect.h = 56;
    bg = dark ? theme->surface_inverse : theme->surface;
    fg = dark ? theme->text_inverse : theme->text;
    pill_bg = dark ? fg : theme->surface_alt;
    pill_fg = dark ? bg : fg;
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, rect.h / 2, bg);
    lw = qeaf_dm_text_width(api, hook, label, 28u, 1);
    meta_w = meta != NULL ? qeaf_dm_text_width(api, hook, meta, 24u, 1) + 24 : 0;
    tx = rect.x + 16;
    qeaf_dm_text_left_center(api, hook, tx, rect.y, rect.h,
                             label != NULL ? label : "", 28u, 1, fg, bg);
    if(meta != NULL && meta[0] != '\0') {
        meta_x = rect.x + rect.w - 16 - meta_w;
        qeaf_dm_rect(api, meta_x, rect.y + 8, meta_w, rect.h - 16,
                     (rect.h - 16) / 2, pill_bg);
        qeaf_dm_text_center(api, hook, meta_x, rect.y + 8, meta_w, rect.h - 16,
                            meta, 24u, 1, pill_fg, pill_bg);
    }
    (void)lw;
}

/* ---------------------------------------------------------------- progress */

static inline void qeaf_dm_draw_linear_progress(const qeaf_app_api_v6 *api,
                                                const qeaf_dm_theme_t *theme,
                                                qeaf_rect_t rect, uint32_t percent,
                                                uint8_t show_label,
                                                const qeaf_dm_text_t *hook)
{
    int32_t track_h, fill_w;
    char buf[8];
    uint32_t p = percent > 100u ? 100u : percent;
    if(api == NULL || theme == NULL || rect.w <= 0) return;
    track_h = rect.h > 16 ? 16 : rect.h;
    if(track_h < 8) track_h = 8;
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, track_h, track_h / 2, theme->primary_soft);
    fill_w = rect.w * (int32_t)p / 100;
    if(fill_w > 0) qeaf_dm_rect(api, rect.x, rect.y, fill_w, track_h, track_h / 2,
                                theme->primary);
    if(show_label) {
        buf[0] = (char)('0' + (p / 100u) % 10u);
        if(p >= 100u) { buf[0] = '1'; buf[1] = '0'; buf[2] = '0'; buf[3] = '%'; buf[4] = 0; }
        else if(p >= 10u) { buf[0] = (char)('0' + (p / 10u) % 10u); buf[1] = (char)('0' + p % 10u); buf[2] = '%'; buf[3] = 0; }
        else { buf[0] = (char)('0' + p % 10u); buf[1] = '%'; buf[2] = 0; }
        qeaf_dm_text_center(api, hook, rect.x, rect.y + track_h + 8, rect.w, 28,
                            buf, 24u, 1, theme->primary, theme->background);
    }
}

static inline void qeaf_dm_draw_slider(const qeaf_app_api_v6 *api,
                                       const qeaf_dm_theme_t *theme,
                                       qeaf_rect_t rect, uint32_t percent,
                                       uint8_t show_tooltip,
                                       const qeaf_dm_text_t *hook)
{
    int32_t track_h = 16, knob = 36, fill_w, kx;
    uint32_t p = percent > 100u ? 100u : percent;
    if(api == NULL || theme == NULL || rect.w <= 0) return;
    kx = rect.x + rect.w * (int32_t)p / 100;
    fill_w = kx - rect.x;
    qeaf_dm_rect(api, rect.x, rect.y + (rect.h - track_h) / 2, rect.w, track_h,
                 track_h / 2, theme->primary_soft);
    if(fill_w > 0) qeaf_dm_rect(api, rect.x, rect.y + (rect.h - track_h) / 2,
                                fill_w, track_h, track_h / 2, theme->primary);
    qeaf_dm_circle(api, kx, rect.y + rect.h / 2, knob / 2, theme->surface);
    qeaf_dm_ring(api, kx, rect.y + rect.h / 2, knob / 2, 6, theme->primary, theme->surface);
    if(show_tooltip) {
        char buf[8];
        buf[0] = (char)('0' + (p / 100u) % 10u);
        if(p >= 100u) { buf[0]='1'; buf[1]='0'; buf[2]='0'; buf[3]='%'; buf[4]=0; }
        else if(p >= 10u) { buf[0]=(char)('0'+(p/10u)%10u); buf[1]=(char)('0'+p%10u); buf[2]='%'; buf[3]=0; }
        else { buf[0]=(char)('0'+p%10u); buf[1]='%'; buf[2]=0; }
        qeaf_dm_rect(api, kx - 44, rect.y - 44, 88, 40, 12, theme->surface_inverse);
        qeaf_dm_text_center(api, hook, kx - 44, rect.y - 44, 88, 40, buf, 24u, 1,
                            theme->text_inverse, theme->surface_inverse);
    }
}

static inline void qeaf_dm_draw_segmented_progress(const qeaf_app_api_v6 *api,
                                                   const qeaf_dm_theme_t *theme,
                                                   qeaf_rect_t rect,
                                                   uint32_t active, uint32_t total)
{
    uint32_t i;
    int32_t gap = 12, seg_w;
    if(api == NULL || theme == NULL || total == 0u || rect.w <= 0) return;
    seg_w = (rect.w - gap * ((int32_t)total - 1)) / (int32_t)total;
    if(seg_w < 4) seg_w = 4;
    for(i = 0u; i < total; i++) {
        uint16_t c = i < active ? theme->primary : theme->primary_soft;
        qeaf_dm_rect(api, rect.x + ((int32_t)seg_w + gap) * (int32_t)i,
                     rect.y, seg_w, rect.h, rect.h / 2, c);
    }
}

/* 16 points around the unit circle (scaled by 1000), clockwise from 12
 * o'clock. Arc and dot progress helpers use this table instead of floats. */
static const int16_t qeaf_dm_unit_x[16] = {
    0, 383, 707, 924, 1000, 924, 707, 383,
    0, -383, -707, -924, -1000, -924, -707, -383
};
static const int16_t qeaf_dm_unit_y[16] = {
    -1000, -924, -707, -383, 0, 383, 707, 924,
    1000, 924, 707, 383, 0, -383, -707, -924
};

static inline void qeaf_dm_draw_ring_progress(const qeaf_app_api_v6 *api,
                                              const qeaf_dm_theme_t *theme,
                                              int32_t cx, int32_t cy, int32_t radius,
                                              int32_t thickness, uint32_t percent,
                                              const char *label, uint16_t backdrop,
                                              const qeaf_dm_text_t *hook)
{
    uint32_t p = percent > 100u ? 100u : percent;
    int32_t steps = (int32_t)((p * 16u + 99u) / 100u), i;
    int32_t rr, half_t;
    if(api == NULL || theme == NULL || radius <= thickness) return;
    qeaf_dm_ring(api, cx, cy, radius, thickness, theme->primary_soft, backdrop);
    rr = radius - thickness / 2;
    half_t = thickness / 2;
    if(half_t < 1) half_t = 1;
    if(p >= 100u) {
        for(i = 0; i < 16; i++) {
            int32_t j = (i + 1) & 15;
            qeaf_dm_line(api, cx + qeaf_dm_unit_x[i] * rr / 1000,
                         cy + qeaf_dm_unit_y[i] * rr / 1000,
                         cx + qeaf_dm_unit_x[j] * rr / 1000,
                         cy + qeaf_dm_unit_y[j] * rr / 1000,
                         thickness, theme->primary);
        }
    } else if(steps > 0) {
        for(i = 0; i < steps; i++) {
            int32_t j = i + 1;
            qeaf_dm_line(api, cx + qeaf_dm_unit_x[i] * rr / 1000,
                         cy + qeaf_dm_unit_y[i] * rr / 1000,
                         cx + qeaf_dm_unit_x[j] * rr / 1000,
                         cy + qeaf_dm_unit_y[j] * rr / 1000,
                         thickness, theme->primary);
        }
        qeaf_dm_circle(api, cx + qeaf_dm_unit_x[steps] * rr / 1000,
                       cy + qeaf_dm_unit_y[steps] * rr / 1000, half_t,
                       theme->primary);
    }
    if(label != NULL && label[0] != '\0')
        qeaf_dm_text_center(api, hook, cx - radius, cy - radius, radius * 2,
                            radius * 2, label, 28u, 1, theme->text, backdrop);
}

static inline void qeaf_dm_draw_dots_progress(const qeaf_app_api_v6 *api,
                                              const qeaf_dm_theme_t *theme,
                                              int32_t cx, int32_t cy, int32_t radius,
                                              uint32_t count, uint32_t active,
                                              const char *label, uint16_t backdrop,
                                              const qeaf_dm_text_t *hook)
{
    uint32_t i;
    if(api == NULL || theme == NULL || count == 0u) return;
    for(i = 0u; i < count; i++) {
        uint32_t idx = (i * 16u / count) & 15u;
        int32_t x = cx + qeaf_dm_unit_x[idx] * radius / 1000;
        int32_t y = cy + qeaf_dm_unit_y[idx] * radius / 1000;
        qeaf_dm_circle(api, x, y, i == active ? 10 : 6,
                       i == active ? theme->primary : theme->outline);
    }
    if(label != NULL && label[0] != '\0')
        qeaf_dm_text_center(api, hook, cx - radius, cy - 20, radius * 2, 40,
                            label, 24u, 1, theme->text, backdrop);
}

static inline void qeaf_dm_draw_stepper(const qeaf_app_api_v6 *api,
                                        const qeaf_dm_theme_t *theme,
                                        qeaf_rect_t rect, uint32_t current,
                                        uint32_t count, const char *const *labels,
                                        const qeaf_dm_text_t *hook)
{
    uint32_t i;
    int32_t step_w, cy, d = 56;
    if(api == NULL || theme == NULL || count == 0u || rect.w <= 0) return;
    step_w = rect.w / (int32_t)count;
    cy = rect.y + 40;
    for(i = 0u; i + 1u < count; i++) {
        int32_t x0 = rect.x + step_w * (int32_t)i + step_w / 2;
        int32_t x1 = rect.x + step_w * (int32_t)(i + 1u) + step_w / 2;
        qeaf_dm_rect(api, x0, cy - 2, x1 - x0, 4, 2,
                     i < current ? theme->primary : theme->outline);
    }
    for(i = 0u; i < count; i++) {
        int32_t cx = rect.x + step_w * (int32_t)i + step_w / 2;
        char buf[4];
        if(i < current) {
            qeaf_dm_circle(api, cx, cy, d / 2, theme->primary_soft);
            qeaf_dm_draw_icon(api, QEAF_DM_ICON_CHECK, cx, cy, 32, theme->primary,
                              theme->primary_soft);
        } else if(i == current) {
            qeaf_dm_circle(api, cx, cy, d / 2, theme->primary);
            buf[0] = (char)('1' + (i < 9u ? i : 8u));
            buf[1] = '\0';
            qeaf_dm_text_center(api, hook, cx - d / 2, cy - d / 2, d, d, buf,
                                28u, 1, theme->on_primary, theme->primary);
        } else {
            qeaf_dm_circle(api, cx, cy, d / 2, theme->surface_alt);
            buf[0] = (char)('1' + (i < 9u ? i : 8u));
            buf[1] = '\0';
            qeaf_dm_text_center(api, hook, cx - d / 2, cy - d / 2, d, d, buf,
                                28u, 0, theme->text_muted, theme->surface_alt);
        }
        if(labels != NULL && labels[i] != NULL)
            qeaf_dm_text_center(api, hook, cx - step_w / 2, cy + d / 2 + 8,
                                step_w, 32, labels[i], 24u, i == current,
                                i == current ? theme->primary : theme->text_muted,
                                theme->background);
    }
}

static inline void qeaf_dm_draw_inline_progress(const qeaf_app_api_v6 *api,
                                                const qeaf_dm_theme_t *theme,
                                                qeaf_rect_t rect, uint32_t percent,
                                                const char *status, const char *eta,
                                                const qeaf_dm_text_t *hook)
{
    uint32_t p = percent > 100u ? 100u : percent;
    int32_t bar_h = 8, fill_w;
    if(api == NULL || theme == NULL || rect.w <= 0) return;
    if(rect.h < 96) rect.h = 96;
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, QEAF_DM_RADIUS_MD,
                 theme->surface_alt);
    if(status != NULL)
        qeaf_dm_text_left_center(api, hook, rect.x + 20, rect.y, rect.h,
                                 status, 24u, 0, theme->text, theme->surface_alt);
    if(eta != NULL) {
        int32_t tw = qeaf_dm_text_width(api, hook, eta, 24u, 0);
        qeaf_dm_text_left_center(api, hook, rect.x + rect.w - 20 - tw, rect.y,
                                 rect.h, eta, 24u, 0, theme->text_muted,
                                 theme->surface_alt);
    }
    qeaf_dm_rect(api, rect.x + 20, rect.y + rect.h - 20, rect.w - 40, bar_h,
                 bar_h / 2, theme->outline);
    fill_w = (rect.w - 40) * (int32_t)p / 100;
    if(fill_w > 0) qeaf_dm_rect(api, rect.x + 20, rect.y + rect.h - 20,
                                fill_w, bar_h, bar_h / 2, theme->primary);
}

/* --------------------------------------------------------------- snackbars */

typedef enum {
    QEAF_DM_SNACK_INFO = 0,
    QEAF_DM_SNACK_SUCCESS,
    QEAF_DM_SNACK_WARNING,
    QEAF_DM_SNACK_ERROR,
    QEAF_DM_SNACK_ACTION,
    QEAF_DM_SNACK_TIMEOUT
} qeaf_dm_snack_kind_t;

typedef enum {
    QEAF_DM_SNACK_TONAL = 0,
    QEAF_DM_SNACK_FILLED,
    QEAF_DM_SNACK_OUTLINED
} qeaf_dm_snack_variant_t;

static inline void qeaf_dm_draw_snackbar(const qeaf_app_api_v6 *api,
                                         const qeaf_dm_theme_t *theme,
                                         qeaf_rect_t rect, qeaf_dm_snack_kind_t kind,
                                         qeaf_dm_snack_variant_t variant,
                                         const char *message, const char *action,
                                         const qeaf_dm_text_t *hook)
{
    uint16_t bg, fg, accent, icon_bg;
    qeaf_dm_icon_t icon;
    int32_t icon_sz = 40, tx, action_w = 0;
    if(api == NULL || theme == NULL || rect.w <= 0) return;
    if(rect.h < 96) rect.h = 96;
    switch(kind) {
    case QEAF_DM_SNACK_SUCCESS:
        bg = theme->success_soft; fg = theme->success; accent = theme->success;
        icon = QEAF_DM_ICON_SUCCESS; icon_bg = theme->success; break;
    case QEAF_DM_SNACK_WARNING:
        bg = theme->warning_soft; fg = theme->warning; accent = theme->warning;
        icon = QEAF_DM_ICON_WARNING; icon_bg = theme->warning; break;
    case QEAF_DM_SNACK_ERROR:
        bg = theme->error_soft; fg = theme->error; accent = theme->error;
        icon = QEAF_DM_ICON_ERROR; icon_bg = theme->error; break;
    case QEAF_DM_SNACK_ACTION:
        bg = theme->primary_soft; fg = theme->primary; accent = theme->primary;
        icon = QEAF_DM_ICON_PLUS; icon_bg = theme->primary; break;
    case QEAF_DM_SNACK_TIMEOUT:
        bg = theme->surface_alt; fg = theme->text_muted; accent = theme->text_muted;
        icon = QEAF_DM_ICON_REFRESH; icon_bg = theme->text_muted; break;
    case QEAF_DM_SNACK_INFO:
    default:
        bg = theme->info_soft; fg = theme->info; accent = theme->info;
        icon = QEAF_DM_ICON_INFO; icon_bg = theme->info; break;
    }
    if(variant == QEAF_DM_SNACK_FILLED) {
        bg = accent; fg = theme->on_primary; icon_bg = theme->on_primary;
    }
    if(variant == QEAF_DM_SNACK_OUTLINED) {
        qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, rect.h / 3, theme->outline);
        qeaf_dm_rect(api, rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4,
                     rect.h / 3 > 2 ? rect.h / 3 - 2 : 0, theme->surface);
    } else {
        qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, rect.h / 3, bg);
    }
    qeaf_dm_draw_icon(api, icon, rect.x + 48, rect.y + rect.h / 2, icon_sz,
                      variant == QEAF_DM_SNACK_FILLED ? theme->on_primary : icon_bg,
                      variant == QEAF_DM_SNACK_OUTLINED ? theme->surface : bg);
    tx = rect.x + 88;
    if(action != NULL && action[0] != '\0') {
        action_w = qeaf_dm_text_width(api, hook, action, 26u, 1) + 40;
        qeaf_dm_rect(api, rect.x + rect.w - 16 - action_w, rect.y + 20,
                     action_w, rect.h - 40, (rect.h - 40) / 2,
                     variant == QEAF_DM_SNACK_FILLED ? theme->on_primary : accent);
        qeaf_dm_text_center(api, hook, rect.x + rect.w - 16 - action_w,
                            rect.y + 20, action_w, rect.h - 40, action, 26u, 1,
                            variant == QEAF_DM_SNACK_FILLED ? accent : theme->on_primary,
                            variant == QEAF_DM_SNACK_FILLED ? theme->on_primary : accent);
    }
    if(message != NULL)
        qeaf_dm_text_left_center(api, hook, tx, rect.y, rect.h, message, 26u, 0,
                                 variant == QEAF_DM_SNACK_FILLED ? theme->on_primary : fg,
                                 variant == QEAF_DM_SNACK_OUTLINED ? theme->surface : bg);
}

/* ------------------------------------------------------------------ dialog */

typedef struct {
    const char *title;
    const char *message;
    const char *cancel_label;
    const char *confirm_label;
    uint8_t destructive;
    qeaf_dm_icon_t icon;
} qeaf_dm_dialog_t;

typedef enum {
    QEAF_DM_DIALOG_NONE = 0,
    QEAF_DM_DIALOG_CANCEL,
    QEAF_DM_DIALOG_CONFIRM
} qeaf_dm_dialog_action_t;

static inline void qeaf_dm_dialog_button_rects(qeaf_rect_t dialog,
                                               qeaf_rect_t *cancel,
                                               qeaf_rect_t *confirm)
{
    int32_t pad = 32, gap = 24, bw, bh = 84, by;
    bw = (dialog.w - pad * 2 - gap) / 2;
    by = dialog.y + dialog.h - pad - bh;
    if(cancel != NULL) { cancel->x = dialog.x + pad; cancel->y = by; cancel->w = bw; cancel->h = bh; }
    if(confirm != NULL) { confirm->x = dialog.x + pad + bw + gap; confirm->y = by; confirm->w = bw; confirm->h = bh; }
}

static inline void qeaf_dm_draw_dialog(const qeaf_app_api_v6 *api,
                                       const qeaf_dm_theme_t *theme,
                                       qeaf_rect_t rect, const qeaf_dm_dialog_t *dialog,
                                       const qeaf_dm_text_t *hook)
{
    qeaf_rect_t cancel, confirm;
    uint16_t accent;
    if(api == NULL || theme == NULL || dialog == NULL || rect.w <= 0 || rect.h <= 0) return;
    accent = dialog->destructive ? theme->error : theme->primary;
    qeaf_dm_elevation(api, rect.x, rect.y, rect.w, rect.h, QEAF_DM_RADIUS_LG,
                      QEAF_ELEVATION_HIGH);
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, QEAF_DM_RADIUS_LG, theme->surface);
    if(dialog->icon != QEAF_DM_ICON_NONE)
        qeaf_dm_draw_icon(api, dialog->icon, rect.x + rect.w / 2, rect.y + 88, 64,
                          accent, theme->surface);
    if(dialog->title != NULL)
        qeaf_dm_text_center(api, hook, rect.x + 24, rect.y + 140, rect.w - 48, 56,
                            dialog->title, 36u, 1, theme->text, theme->surface);
    if(dialog->message != NULL)
        qeaf_dm_text_center(api, hook, rect.x + 24, rect.y + 208, rect.w - 48, 80,
                            dialog->message, 28u, 0, theme->text_muted, theme->surface);
    qeaf_dm_dialog_button_rects(rect, &cancel, &confirm);
    qeaf_dm_rect(api, cancel.x, cancel.y, cancel.w, cancel.h, cancel.h / 2,
                 theme->surface_alt);
    qeaf_dm_text_center(api, hook, cancel.x, cancel.y, cancel.w, cancel.h,
                        dialog->cancel_label != NULL ? dialog->cancel_label : "Cancel",
                        28u, 1, theme->text, theme->surface_alt);
    qeaf_dm_rect(api, confirm.x, confirm.y, confirm.w, confirm.h, confirm.h / 2,
                 accent);
    qeaf_dm_text_center(api, hook, confirm.x, confirm.y, confirm.w, confirm.h,
                        dialog->confirm_label != NULL ? dialog->confirm_label : "OK",
                        28u, 1, theme->on_primary, accent);
}

static inline qeaf_dm_dialog_action_t qeaf_dm_dialog_hit(qeaf_rect_t rect,
                                                         int32_t x, int32_t y)
{
    qeaf_rect_t cancel, confirm;
    qeaf_dm_dialog_button_rects(rect, &cancel, &confirm);
    if(qeaf_dm_hit_rect(confirm, x, y)) return QEAF_DM_DIALOG_CONFIRM;
    if(qeaf_dm_hit_rect(cancel, x, y)) return QEAF_DM_DIALOG_CANCEL;
    return QEAF_DM_DIALOG_NONE;
}

/* --------------------------------------------------------- soft / neumorph */

/* Soft raised surface: highlight rim + shadow rim behind the card, then the
 * card itself. The canvas has no blur/alpha, so the effect is two layered
 * rounded rects (the style-guide "shadow levels" simplified to 2 px rims). */
static inline void qeaf_dm_draw_soft_card(const qeaf_app_api_v6 *api,
                                          const qeaf_dm_theme_t *theme,
                                          qeaf_rect_t rect, int32_t radius,
                                          uint8_t pressed, uint8_t disabled)
{
    uint16_t surface;
    if(api == NULL || theme == NULL || rect.w <= 0 || rect.h <= 0) return;
    if(radius <= 0) radius = QEAF_DM_RADIUS_LG;
    if(disabled) {
        qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, radius, theme->surface_alt);
        return;
    }
    surface = theme->surface;
    if(pressed) {
        qeaf_dm_rect(api, rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4,
                     radius, surface);
        qeaf_dm_rect(api, rect.x + 4, rect.y + 4, rect.w - 8, rect.h - 8,
                     radius > 4 ? radius - 4 : 0, theme->surface_alt);
        return;
    }
    qeaf_dm_rect(api, rect.x - 2, rect.y - 2, rect.w + 4, rect.h + 4, radius + 2,
                 theme->highlight);
    qeaf_dm_rect(api, rect.x + 4, rect.y + 4, rect.w, rect.h, radius, theme->shadow);
    qeaf_dm_rect(api, rect.x, rect.y, rect.w, rect.h, radius, surface);
}

/* -------------------------------------------------------------- pagination */

/* Compact pagination bar modelled on the reference table sheet: Prev / active
 * page pill / Next, an ellipsis when pages > 3, and a rows-per-page pill. */
static inline void qeaf_dm_draw_pagination(const qeaf_app_api_v6 *api,
                                           const qeaf_dm_theme_t *theme,
                                           qeaf_rect_t rect, uint32_t page,
                                           uint32_t pages, uint32_t rows_per_page,
                                           const qeaf_dm_text_t *hook)
{
    int32_t h = 56, y, btn_w = 88, mid;
    char num[8], rows[16];
    uint32_t n = 0u, r = rows_per_page;
    if(api == NULL || theme == NULL || rect.w <= 0 || pages == 0u) return;
    if(page < 1u) page = 1u;
    if(page > pages) page = pages;
    y = rect.y;
    qeaf_dm_rect(api, rect.x, y, rect.w, h, h / 2, theme->surface_alt);
    qeaf_dm_rect(api, rect.x, y, btn_w, h, h / 2, theme->surface);
    qeaf_dm_text_center(api, hook, rect.x, y, btn_w, h, "< Prev", 24u, 0,
                        theme->text, theme->surface);
    qeaf_dm_rect(api, rect.x + rect.w - btn_w, y, btn_w, h, h / 2, theme->surface);
    qeaf_dm_text_center(api, hook, rect.x + rect.w - btn_w, y, btn_w, h, "Next >",
                        24u, 0, theme->text, theme->surface);
    num[n++] = (char)('0' + (page / 100u) % 10u);
    if(page >= 100u) { num[0]=(char)('0'+(page/100u)%10u); num[1]=(char)('0'+(page/10u)%10u); num[2]=(char)('0'+page%10u); num[3]=0; n=3u; }
    else if(page >= 10u) { num[0]=(char)('0'+(page/10u)%10u); num[1]=(char)('0'+page%10u); num[2]=0; n=2u; }
    else { num[0]=(char)('0'+page%10u); num[1]=0; n=1u; }
    (void)n;
    mid = rect.x + btn_w + (rect.w - btn_w * 2) / 2;
    qeaf_dm_rect(api, mid - 36, y + 4, 72, h - 8, (h - 8) / 2, theme->surface_inverse);
    qeaf_dm_text_center(api, hook, mid - 36, y + 4, 72, h - 8, num, 26u, 1,
                        theme->text_inverse, theme->surface_inverse);
    if(rows_per_page > 0u) {
        uint32_t k = 0u;
        rows[k++] = (char)('0' + (r / 100u) % 10u);
        if(r >= 100u) { rows[0]=(char)('0'+(r/100u)%10u); rows[1]=(char)('0'+(r/10u)%10u); rows[2]=(char)('0'+r%10u); k=3u; }
        else if(r >= 10u) { rows[0]=(char)('0'+(r/10u)%10u); rows[1]=(char)('0'+r%10u); k=2u; }
        else { rows[0]=(char)('0'+r%10u); k=1u; }
        rows[k++] = ' '; rows[k++] = 'r'; rows[k++] = 'o'; rows[k++] = 'w'; rows[k++] = 's'; rows[k] = 0;
        qeaf_dm_text_center(api, hook, rect.x, y + h + 8, 160, 48, rows, 24u, 0,
                            theme->text_muted, theme->background);
    }
}

#endif /* VQEAF_QEAF_DESIGN_MATERIALS_H */
