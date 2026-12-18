/* Pop-up notifications library for the QEAF native API.
 *
 * Header-only on purpose: a .qen module is freestanding, so every helper is a
 * pure inline wrapper around the QEAF call table with no libc, no allocator
 * and no widget tree. This is the C counterpart of the Rust
 * `popup_notify.rs` source shipped in the same .vqe package.
 *
 * A qeaf_pn_center_t owns up to QEAF_PN_MAX_NOTICES pop-up cards. Each card
 * slides in from the top or bottom edge, holds for its duration (0 = sticky
 * until dismissed / tapped), draws a countdown bar and slides out. Four kinds
 * are colour-coded: info, success, warning and error.
 *
 * The canvas is RGB565 with no alpha channel, so every tint is an explicit
 * integer blend against the surface painted underneath.
 *
 * Text is drawn through qeaf_pn_text_t. Passing NULL falls back to the
 * runtime's fixed 8x8 face via draw_text_ex; an app that wants a real
 * typeface supplies its own hook drawing glyphs from Google Fonts (for
 * example Roboto baked offline, or VQGraphies' Montserrat). The library
 * embeds no font of its own.
 *
 * ABI note: only ABI v6 drawing calls are used (fill_rounded_rect,
 * draw_elevation, measure_text, draw_text_ex), so the library works on ABI
 * v6..v9. Animation is caller-driven: pass the frame delta to
 * qeaf_pn_tick() from on_tick (ABI v7+) or from an input-driven loop.
 */
#ifndef VQEAF_QEAF_POPUP_NOTIFY_H
#define VQEAF_QEAF_POPUP_NOTIFY_H

#include "qeaf_api.h"

#define QEAF_PN_CANVAS_W 720
#define QEAF_PN_CANVAS_H 1560

#define QEAF_PN_MAX_NOTICES 4u
#define QEAF_PN_MAX_LINES 4u
/* Content bytes copied into the inline buffers (NUL added on top). */
#define QEAF_PN_TITLE_MAX 64u
#define QEAF_PN_BODY_MAX 200u

#define QEAF_PN_ENTER_MS 220u
#define QEAF_PN_EXIT_MS 180u
#define QEAF_PN_DEFAULT_DURATION_MS 2800u

/* RGB565 from 8-bit channels (same maths as QEAF_MD_RGB565). */
#define QEAF_PN_RGB565(r, g, b) \
    ((uint16_t)(((((uint16_t)(r) * 31u / 255u) & 0x1Fu) << 11) | \
                ((((uint16_t)(g) * 63u / 255u) & 0x3Fu) << 5) | \
                (((uint16_t)(b) * 31u / 255u) & 0x1Fu)))

/* Palette mirrored from qeaf_material.h plus the tonal notification cards. */
#define QEAF_PN_PRIMARY           QEAF_PN_RGB565(11, 87, 208)
#define QEAF_PN_ON_PRIMARY        QEAF_PN_RGB565(255, 255, 255)
#define QEAF_PN_SURFACE           QEAF_PN_RGB565(255, 255, 255)
#define QEAF_PN_SURFACE_VARIANT   QEAF_PN_RGB565(242, 246, 252)
#define QEAF_PN_BACKGROUND        QEAF_PN_RGB565(248, 250, 253)
#define QEAF_PN_ON_SURFACE        QEAF_PN_RGB565(27, 27, 31)
#define QEAF_PN_ON_VARIANT        QEAF_PN_RGB565(95, 99, 104)
#define QEAF_PN_OUTLINE           QEAF_PN_RGB565(218, 220, 224)

#define QEAF_PN_INFO_CONTAINER    QEAF_PN_RGB565(222, 235, 255)
#define QEAF_PN_INFO_CONTENT      QEAF_PN_RGB565(13, 54, 120)
#define QEAF_PN_INFO_ACCENT       QEAF_PN_RGB565(11, 87, 208)
#define QEAF_PN_SUCCESS_CONTAINER QEAF_PN_RGB565(196, 238, 208)
#define QEAF_PN_SUCCESS_CONTENT   QEAF_PN_RGB565(7, 39, 17)
#define QEAF_PN_SUCCESS_ACCENT    QEAF_PN_RGB565(20, 108, 46)
#define QEAF_PN_WARNING_CONTAINER QEAF_PN_RGB565(255, 220, 194)
#define QEAF_PN_WARNING_CONTENT   QEAF_PN_RGB565(46, 21, 0)
#define QEAF_PN_WARNING_ACCENT    QEAF_PN_RGB565(143, 76, 0)
#define QEAF_PN_ERROR_CONTAINER   QEAF_PN_RGB565(255, 218, 214)
#define QEAF_PN_ERROR_CONTENT     QEAF_PN_RGB565(65, 14, 11)
#define QEAF_PN_ERROR_ACCENT      QEAF_PN_RGB565(179, 38, 30)

/* ---------------------------------------------------------------- colour */

static inline int32_t qeaf_pn_expand5(uint16_t value)
{
    int32_t v = (int32_t)value;
    return (v << 3) | (v >> 2);
}

static inline int32_t qeaf_pn_expand6(uint16_t value)
{
    int32_t v = (int32_t)value;
    return (v << 2) | (v >> 4);
}

/* Linear blend a -> b by num/den (integer maths, no floats). */
static inline uint16_t qeaf_pn_blend(uint16_t a, uint16_t b, uint32_t num, uint32_t den)
{
    int32_t ar, ag, ab, br, bg, bb;
    if(den == 0u) return a;
    if(num > den) num = den;
    ar = qeaf_pn_expand5((a >> 11) & 0x1Fu);
    ag = qeaf_pn_expand6((a >> 5) & 0x3Fu);
    ab = qeaf_pn_expand5(a & 0x1Fu);
    br = qeaf_pn_expand5((b >> 11) & 0x1Fu);
    bg = qeaf_pn_expand6((b >> 5) & 0x3Fu);
    bb = qeaf_pn_expand5(b & 0x1Fu);
    ar += (br - ar) * (int32_t)num / (int32_t)den;
    ag += (bg - ag) * (int32_t)num / (int32_t)den;
    ab += (bb - ab) * (int32_t)num / (int32_t)den;
    return QEAF_PN_RGB565(ar, ag, ab);
}

/* Cubic ease-out on a 0..=255 progress value. */
static inline uint8_t qeaf_pn_ease_out(uint8_t t)
{
    int32_t v = (int32_t)t;
    int32_t inv = 255 - v;
    return (uint8_t)(255 - inv * inv * inv / (255 * 255));
}

/* Quadratic ease-in on a 0..=255 progress value. */
static inline uint8_t qeaf_pn_ease_in(uint8_t t)
{
    int32_t v = (int32_t)t;
    return (uint8_t)(v * v / 255);
}

/* 0..=255 progress of elapsed/total milliseconds (255 when total is 0). */
static inline uint8_t qeaf_pn_progress(uint32_t ms, uint32_t total)
{
    uint64_t value;
    if(total == 0u) return 255u;
    if(ms > total) ms = total;
    value = (uint64_t)ms * 255u / (uint64_t)total;
    return (uint8_t)(value > 255u ? 255u : value);
}

/* ----------------------------------------------------------------- kinds */

typedef enum {
    QEAF_PN_INFO = 0,
    QEAF_PN_SUCCESS = 1,
    QEAF_PN_WARNING = 2,
    QEAF_PN_ERROR = 3
} qeaf_pn_kind_t;

static inline uint16_t qeaf_pn_kind_container(qeaf_pn_kind_t kind)
{
    switch(kind) {
    case QEAF_PN_SUCCESS: return QEAF_PN_SUCCESS_CONTAINER;
    case QEAF_PN_WARNING: return QEAF_PN_WARNING_CONTAINER;
    case QEAF_PN_ERROR: return QEAF_PN_ERROR_CONTAINER;
    default: return QEAF_PN_INFO_CONTAINER;
    }
}

static inline uint16_t qeaf_pn_kind_content(qeaf_pn_kind_t kind)
{
    switch(kind) {
    case QEAF_PN_SUCCESS: return QEAF_PN_SUCCESS_CONTENT;
    case QEAF_PN_WARNING: return QEAF_PN_WARNING_CONTENT;
    case QEAF_PN_ERROR: return QEAF_PN_ERROR_CONTENT;
    default: return QEAF_PN_INFO_CONTENT;
    }
}

static inline uint16_t qeaf_pn_kind_accent(qeaf_pn_kind_t kind)
{
    switch(kind) {
    case QEAF_PN_SUCCESS: return QEAF_PN_SUCCESS_ACCENT;
    case QEAF_PN_WARNING: return QEAF_PN_WARNING_ACCENT;
    case QEAF_PN_ERROR: return QEAF_PN_ERROR_ACCENT;
    default: return QEAF_PN_INFO_ACCENT;
    }
}

/* -------------------------------------------------------------- graphics */

static inline void qeaf_pn_rect(const qeaf_app_api_v6 *api,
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

static inline void qeaf_pn_circle(const qeaf_app_api_v6 *api,
                                  int32_t cx, int32_t cy, int32_t radius,
                                  uint16_t colour)
{
    if(radius <= 0) return;
    qeaf_pn_rect(api, cx - radius, cy - radius, radius * 2, radius * 2,
                 radius, colour);
}

/* Thick straight segment approximated by overlapping circles. */
static inline void qeaf_pn_line(const qeaf_app_api_v6 *api,
                                int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                int32_t thickness, uint16_t colour)
{
    int32_t dx = x1 - x0, dy = y1 - y0;
    int32_t dist = dx < 0 ? -dx : dx;
    int32_t ady = dy < 0 ? -dy : dy;
    int32_t radius = thickness / 2;
    int32_t steps, i;
    if(ady > dist) dist = ady;
    if(radius < 1) radius = 1;
    if(dist <= 0) {
        qeaf_pn_circle(api, x0, y0, radius, colour);
        return;
    }
    steps = dist / 2;
    if(steps < 1) steps = 1;
    for(i = 0; i <= steps; i++) {
        int32_t x = x0 + dx * i / steps;
        int32_t y = y0 + dy * i / steps;
        qeaf_pn_circle(api, x, y, radius, colour);
    }
}

/* ------------------------------------------------------------ text hooks */

/* Text renderer hook. Return 0 on success, like draw_text_ex. */
typedef int (*qeaf_pn_text_fn)(void *ctx, int32_t x, int32_t y,
                              const char *text, uint32_t size_px, int bold,
                              uint16_t fg, uint16_t bg);
/* Returns the pixel advance width of text; bold selects the bold face. */
typedef int32_t (*qeaf_pn_measure_fn)(void *ctx, const char *text,
                                      uint32_t size_px, int bold);

typedef struct {
    qeaf_pn_text_fn draw;
    qeaf_pn_measure_fn measure;
    void *ctx;
} qeaf_pn_text_t;

static inline void qeaf_pn_draw_text(const qeaf_app_api_v6 *api,
                                     const qeaf_pn_text_t *text,
                                     int32_t x, int32_t y, const char *s,
                                     uint32_t size_px, int bold,
                                     uint16_t fg, uint16_t bg)
{
    if(s == NULL || s[0] == '\0') return;
    if(text != NULL && text->draw != NULL) {
        (void)text->draw(text->ctx, x, y, s, size_px, bold, fg, bg);
    } else if(api != NULL && api->draw_text_ex != NULL) {
        (void)api->draw_text_ex(x, y, s, size_px,
                                bold ? QEAF_TEXT_WEIGHT_BOLD
                                     : QEAF_TEXT_WEIGHT_REGULAR,
                                fg, bg);
    }
}

static inline int32_t qeaf_pn_text_width(const qeaf_app_api_v6 *api,
                                         const qeaf_pn_text_t *text,
                                         const char *s, uint32_t size_px,
                                         int bold)
{
    qeaf_text_metrics_t metrics;
    if(s == NULL || s[0] == '\0') return 0;
    if(text != NULL && text->measure != NULL)
        return text->measure(text->ctx, s, size_px, bold);
    if(api == NULL || api->measure_text == NULL) return 0;
    metrics.width = 0;
    metrics.height = 0;
    metrics.advance = 0;
    if(api->measure_text(s, size_px, &metrics) != 0) return 0;
    return metrics.width;
}

/* ---------------------------------------------------------------- config */

typedef enum {
    QEAF_PN_TOP = 0,
    QEAF_PN_BOTTOM = 1
} qeaf_pn_placement_t;

typedef struct {
    qeaf_pn_placement_t placement; /* slide/stack against top or bottom edge */
    int32_t width;                 /* card width, centred horizontally */
    int32_t margin;                /* distance from the chosen edge */
    int32_t gap;                   /* vertical gap between stacked cards */
    int32_t corner;                /* card corner radius */
    uint32_t title_size;           /* title point size */
    uint32_t body_size;            /* body point size */
    int32_t title_line_h;          /* title line box height */
    int32_t body_line_h;           /* body line height */
    uint32_t max_lines;            /* wrapped body lines, clamped to MAX_LINES */
    uint32_t shadow;               /* elevation level, 0 disables */
} qeaf_pn_config_t;

/* Defaults tuned for Roboto 24/16 (the runtime face without a text hook). */
static inline qeaf_pn_config_t qeaf_pn_config(qeaf_pn_placement_t placement)
{
    qeaf_pn_config_t cfg;
    cfg.placement = placement;
    cfg.width = 672;
    cfg.margin = 32;
    cfg.gap = 12;
    cfg.corner = 24;
    cfg.title_size = 24;
    cfg.body_size = 16;
    cfg.title_line_h = 30;
    cfg.body_line_h = 22;
    cfg.max_lines = 3;
    cfg.shadow = 3;
    return cfg;
}

/* ---------------------------------------------------------------- notices */

typedef enum {
    QEAF_PN_ENTERING = 0,
    QEAF_PN_SHOWING = 1,
    QEAF_PN_LEAVING = 2
} qeaf_pn_phase_t;

typedef struct {
    qeaf_pn_kind_t kind;
    uint32_t id;
    uint32_t duration_ms; /* visible hold time as pushed (0 = sticky) */
    uint32_t hold_ms;     /* remaining visible time */
    qeaf_pn_phase_t phase;
    uint32_t phase_ms;
    char title[QEAF_PN_TITLE_MAX + 1];
    char body[QEAF_PN_BODY_MAX + 1];
} qeaf_pn_notice_t;

typedef struct {
    qeaf_pn_notice_t notices[QEAF_PN_MAX_NOTICES];
    uint32_t count;
    uint32_t next_id;
} qeaf_pn_center_t;

static inline uint32_t qeaf_pn_notice_progress(const qeaf_pn_notice_t *notice)
{
    if(notice == NULL) return 0u;
    switch(notice->phase) {
    case QEAF_PN_ENTERING:
        return qeaf_pn_progress(notice->phase_ms, QEAF_PN_ENTER_MS);
    case QEAF_PN_LEAVING:
        return qeaf_pn_progress(notice->phase_ms, QEAF_PN_EXIT_MS);
    default:
        if(notice->duration_ms == 0u) return 255u;
        return (uint32_t)(255u -
                          qeaf_pn_progress(notice->duration_ms - notice->hold_ms,
                                           notice->duration_ms));
    }
}

/* Advances the notice; returns 0 once the exit finished. */
static inline int qeaf_pn_notice_advance(qeaf_pn_notice_t *notice, uint32_t dt_ms)
{
    uint32_t next;
    switch(notice->phase) {
    case QEAF_PN_ENTERING:
        next = notice->phase_ms > 0xFFFFFFFFu - dt_ms ? 0xFFFFFFFFu
                                                     : notice->phase_ms + dt_ms;
        notice->phase_ms = next < QEAF_PN_ENTER_MS ? next : QEAF_PN_ENTER_MS;
        if(notice->phase_ms >= QEAF_PN_ENTER_MS) {
            notice->phase = QEAF_PN_SHOWING;
            notice->phase_ms = 0u;
        }
        return 1;
    case QEAF_PN_SHOWING:
        if(notice->hold_ms > 0u) {
            notice->hold_ms = dt_ms >= notice->hold_ms ? 0u
                                                       : notice->hold_ms - dt_ms;
            if(notice->hold_ms == 0u) {
                notice->phase = QEAF_PN_LEAVING;
                notice->phase_ms = 0u;
            }
        }
        return 1;
    default:
        next = notice->phase_ms > 0xFFFFFFFFu - dt_ms ? 0xFFFFFFFFu
                                                     : notice->phase_ms + dt_ms;
        notice->phase_ms = next < QEAF_PN_EXIT_MS ? next : QEAF_PN_EXIT_MS;
        return notice->phase_ms < QEAF_PN_EXIT_MS;
    }
}

/* Copy src into dst (capacity cap content bytes, NUL added), truncating on a
 * UTF-8 code point boundary. Returns the copied length. */
static inline uint32_t qeaf_pn_copy(char *dst, uint32_t cap, const char *src)
{
    uint32_t n = 0, i;
    if(dst == NULL) return 0u;
    if(src != NULL) {
        while(n < cap && src[n] != '\0') n++;
        /* Truncated in the middle of a code point: back off to its lead. */
        if(n == cap && src[n] != '\0') {
            while(n > 0 && ((unsigned char)src[n] & 0xC0u) == 0x80u) n--;
        }
    }
    for(i = 0; i < n; i++) dst[i] = src[i];
    dst[n] = '\0';
    return n;
}

static inline void qeaf_pn_center_init(qeaf_pn_center_t *center)
{
    uint32_t i;
    if(center == NULL) return;
    center->count = 0u;
    center->next_id = 1u;
    for(i = 0; i < QEAF_PN_MAX_NOTICES; i++) {
        qeaf_pn_notice_t *n = &center->notices[i];
        n->kind = QEAF_PN_INFO;
        n->id = 0u;
        n->duration_ms = 0u;
        n->hold_ms = 0u;
        n->phase = QEAF_PN_ENTERING;
        n->phase_ms = 0u;
        n->title[0] = '\0';
        n->body[0] = '\0';
    }
}

static inline uint32_t qeaf_pn_center_count(const qeaf_pn_center_t *center)
{
    return center == NULL ? 0u : center->count;
}

/* Pushes a notice. duration_ms is the visible hold time (0 = sticky, stays
 * until dismissed). Returns the notice id (>= 1), or 0 when the stack is
 * full (QEAF_PN_MAX_NOTICES live). */
static inline uint32_t qeaf_pn_push(qeaf_pn_center_t *center,
                                    qeaf_pn_kind_t kind,
                                    const char *title, const char *body,
                                    uint32_t duration_ms)
{
    qeaf_pn_notice_t *n;
    if(center == NULL || center->count >= QEAF_PN_MAX_NOTICES) return 0u;
    n = &center->notices[center->count];
    n->kind = kind;
    n->id = center->next_id;
    center->next_id++;
    if(center->next_id == 0u) center->next_id = 1u;
    n->duration_ms = duration_ms;
    n->hold_ms = duration_ms;
    n->phase = QEAF_PN_ENTERING;
    n->phase_ms = 0u;
    (void)qeaf_pn_copy(n->title, QEAF_PN_TITLE_MAX, title);
    (void)qeaf_pn_copy(n->body, QEAF_PN_BODY_MAX, body);
    center->count++;
    return n->id;
}

/* Advances every notice by dt_ms, dropping the ones whose exit ended. */
static inline void qeaf_pn_tick(qeaf_pn_center_t *center, uint32_t dt_ms)
{
    uint32_t read, write = 0u;
    if(center == NULL) return;
    for(read = 0; read < center->count; read++) {
        qeaf_pn_notice_t notice = center->notices[read];
        if(qeaf_pn_notice_advance(&notice, dt_ms)) {
            center->notices[write] = notice;
            write++;
        }
    }
    center->count = write;
}

/* Starts the exit animation of the notice id. Returns 1 when it exists and
 * was not already leaving. */
static inline int qeaf_pn_dismiss(qeaf_pn_center_t *center, uint32_t id)
{
    uint32_t i;
    if(center == NULL) return 0;
    for(i = 0; i < center->count; i++) {
        qeaf_pn_notice_t *n = &center->notices[i];
        if(n->id == id) {
            if(n->phase == QEAF_PN_LEAVING) return 0;
            n->phase = QEAF_PN_LEAVING;
            n->phase_ms = 0u;
            return 1;
        }
    }
    return 0;
}

/* Starts the exit animation of the oldest notice that is not leaving. */
static inline int qeaf_pn_dismiss_oldest(qeaf_pn_center_t *center)
{
    uint32_t i;
    if(center == NULL) return 0;
    for(i = 0; i < center->count; i++) {
        qeaf_pn_notice_t *n = &center->notices[i];
        if(n->phase != QEAF_PN_LEAVING) {
            n->phase = QEAF_PN_LEAVING;
            n->phase_ms = 0u;
            return 1;
        }
    }
    return 0;
}

/* Starts the exit animation of every live notice. */
static inline void qeaf_pn_dismiss_all(qeaf_pn_center_t *center)
{
    uint32_t i;
    if(center == NULL) return;
    for(i = 0; i < center->count; i++) {
        qeaf_pn_notice_t *n = &center->notices[i];
        if(n->phase != QEAF_PN_LEAVING) {
            n->phase = QEAF_PN_LEAVING;
            n->phase_ms = 0u;
        }
    }
}

/* ---------------------------------------------------------------- layout */

typedef struct {
    char lines[QEAF_PN_MAX_LINES][QEAF_PN_BODY_MAX + 1];
    uint32_t count;
} qeaf_pn_wrap_t;

typedef struct {
    int32_t width;
    int32_t height;
    qeaf_pn_wrap_t wrap;
} qeaf_pn_card_t;

static inline uint32_t qeaf_pn_utf8_len(unsigned char lead)
{
    if(lead < 0x80u) return 1u;
    if((lead >> 5) == 6u) return 2u;
    if((lead >> 4) == 14u) return 3u;
    if((lead >> 3) == 30u) return 4u;
    return 1u;
}

/* Width of para[start..end] measured without modifying para. */
static inline int32_t qeaf_pn_measure_slice(const qeaf_app_api_v6 *api,
                                            const qeaf_pn_text_t *text,
                                            const char *para, uint32_t start,
                                            uint32_t end, uint32_t size_px,
                                            int bold)
{
    char buf[QEAF_PN_BODY_MAX + 1];
    uint32_t i = 0u, len = end - start;
    if(len > QEAF_PN_BODY_MAX) len = QEAF_PN_BODY_MAX;
    while(i < len) {
        buf[i] = para[start + i];
        i++;
    }
    buf[len] = '\0';
    return qeaf_pn_text_width(api, text, buf, size_px, bold);
}

static inline void qeaf_pn_set_line(qeaf_pn_wrap_t *wrap, const char *para,
                                    uint32_t start, uint32_t end)
{
    uint32_t i = 0u;
    while(start + i < end) {
        wrap->lines[wrap->count][i] = para[start + i];
        i++;
    }
    wrap->lines[wrap->count][i] = '\0';
    wrap->count++;
}

static inline int qeaf_pn_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

/* Greedy word wrap with explicit '\n' breaks. Words wider than max_width are
 * split on character boundaries; at most max_lines lines are kept. */
static inline void qeaf_pn_wrap(const qeaf_app_api_v6 *api,
                                const qeaf_pn_text_t *text,
                                qeaf_pn_wrap_t *wrap, const char *src,
                                uint32_t size_px, int32_t max_width,
                                uint32_t max_lines)
{
    uint32_t limit = max_lines > QEAF_PN_MAX_LINES ? QEAF_PN_MAX_LINES
                                                   : max_lines;
    uint32_t p = 0u;
    wrap->count = 0u;
    if(src == NULL || limit == 0u || max_width <= 0) return;
    while(src[p] != '\0' && wrap->count < limit) {
        uint32_t para_start = p;
        uint32_t para_end;
        int32_t line_start = -1;
        uint32_t line_end = 0u;
        while(src[p] != '\0' && src[p] != '\n') p++;
        para_end = p;
        if(src[p] == '\n') p++;
        {
            uint32_t pos = para_start;
            while(pos < para_end && wrap->count < limit) {
                uint32_t ws, we, wend;
                while(pos < para_end && qeaf_pn_is_space(src[pos])) pos++;
                if(pos >= para_end) break;
                ws = pos;
                while(pos < para_end && !qeaf_pn_is_space(src[pos])) pos++;
                we = pos;
                if(line_start >= 0) {
                    if(qeaf_pn_measure_slice(api, text, src,
                                             (uint32_t)line_start, we,
                                             size_px, 0) <= max_width) {
                        line_end = we;
                        continue;
                    }
                    if(line_end > (uint32_t)line_start) {
                        qeaf_pn_set_line(wrap, src, (uint32_t)line_start,
                                         line_end);
                        if(wrap->count >= limit) return;
                    }
                    line_start = -1;
                }
                if(qeaf_pn_measure_slice(api, text, src, ws, we, size_px,
                                         0) <= max_width) {
                    line_start = (int32_t)ws;
                    line_end = we;
                    continue;
                }
                /* A single word wider than the line: break it by chars. */
                wend = ws;
                while(wend < we) {
                    uint32_t fit = wend;
                    if(wrap->count >= limit) return;
                    while(fit < we) {
                        uint32_t cl = qeaf_pn_utf8_len((unsigned char)src[fit]);
                        uint32_t cend;
                        if(fit + cl > we) cl = we - fit;
                        cend = fit + cl;
                        if(qeaf_pn_measure_slice(api, text, src, wend, cend,
                                                 size_px, 0) <= max_width) {
                            fit = cend;
                        } else {
                            break;
                        }
                    }
                    if(fit == wend) {
                        uint32_t cl = qeaf_pn_utf8_len((unsigned char)src[wend]);
                        if(wend + cl > we) cl = we - wend;
                        if(cl == 0u) break;
                        fit = wend + cl;
                    }
                    if(fit >= we) {
                        line_start = (int32_t)wend;
                        line_end = we;
                        wend = we;
                    } else {
                        qeaf_pn_set_line(wrap, src, wend, fit);
                        wend = fit;
                        line_start = -1;
                    }
                }
            }
            if(line_start >= 0 && line_end > (uint32_t)line_start &&
               wrap->count < limit) {
                qeaf_pn_set_line(wrap, src, (uint32_t)line_start, line_end);
            }
        }
    }
}

static inline int32_t qeaf_pn_card_width(const qeaf_pn_config_t *cfg)
{
    int32_t w = cfg->width;
    if(w > QEAF_PN_CANVAS_W - 8) w = QEAF_PN_CANVAS_W - 8;
    if(w < 120) w = 120;
    return w;
}

static inline void qeaf_pn_measure_card(const qeaf_app_api_v6 *api,
                                        const qeaf_pn_text_t *text,
                                        const qeaf_pn_config_t *cfg,
                                        const qeaf_pn_notice_t *notice,
                                        qeaf_pn_card_t *card)
{
    int32_t width = qeaf_pn_card_width(cfg);
    int32_t x = (QEAF_PN_CANVAS_W - width) / 2;
    int32_t text_left = x + 16 + 40 + 12;
    int32_t close_x = x + width - 16 - 32;
    int32_t text_w = close_x - 8 - text_left;
    int32_t content_h, height;
    if(text_w < 40) text_w = 40;
    qeaf_pn_wrap(api, text, &card->wrap, notice->body, cfg->body_size,
                 text_w, cfg->max_lines);
    content_h = cfg->title_line_h + (int32_t)card->wrap.count * cfg->body_line_h;
    height = 32 + content_h;
    if(height < 72) height = 72;
    card->width = width;
    card->height = height;
}

static inline int qeaf_pn_rect_at(const qeaf_app_api_v6 *api,
                                  const qeaf_pn_text_t *text,
                                  const qeaf_pn_config_t *cfg,
                                  const qeaf_pn_center_t *center,
                                  uint32_t index, qeaf_rect_t *out)
{
    int32_t width, x, offset = 0, i;
    if(center == NULL || out == NULL || index >= center->count) return 0;
    width = qeaf_pn_card_width(cfg);
    x = (QEAF_PN_CANVAS_W - width) / 2;
    for(i = 0; i <= (int32_t)index; i++) {
        qeaf_pn_card_t card;
        qeaf_pn_measure_card(api, text, cfg, &center->notices[i], &card);
        if(i == (int32_t)index) {
            out->x = x;
            out->w = width;
            out->h = card.height;
            out->y = cfg->placement == QEAF_PN_TOP
                         ? cfg->margin + offset
                         : QEAF_PN_CANVAS_H - cfg->margin - card.height - offset;
        }
        offset += card.height + cfg->gap;
    }
    return 1;
}

static inline int32_t qeaf_pn_slide_offset(const qeaf_pn_notice_t *notice,
                                           const qeaf_pn_config_t *cfg,
                                           int32_t height)
{
    int32_t hidden = height + cfg->margin + 24;
    int32_t sign = cfg->placement == QEAF_PN_TOP ? -1 : 1;
    switch(notice->phase) {
    case QEAF_PN_ENTERING: {
        int32_t eased = (int32_t)qeaf_pn_ease_out(
            qeaf_pn_progress(notice->phase_ms, QEAF_PN_ENTER_MS));
        return sign * hidden * (255 - eased) / 255;
    }
    case QEAF_PN_LEAVING: {
        int32_t eased = (int32_t)qeaf_pn_ease_in(
            qeaf_pn_progress(notice->phase_ms, QEAF_PN_EXIT_MS));
        return sign * hidden * eased / 255;
    }
    default:
        return 0;
    }
}

/* ---------------------------------------------------------------- paint */

static inline void qeaf_pn_draw_icon(const qeaf_app_api_v6 *api,
                                     qeaf_pn_kind_t kind,
                                     int32_t cx, int32_t cy, uint16_t ink)
{
    switch(kind) {
    case QEAF_PN_INFO:
        qeaf_pn_circle(api, cx, cy - 8, 3, ink);
        qeaf_pn_line(api, cx, cy - 2, cx, cy + 9, 5, ink);
        break;
    case QEAF_PN_SUCCESS:
        qeaf_pn_line(api, cx - 9, cy - 1, cx - 3, cy + 6, 4, ink);
        qeaf_pn_line(api, cx - 3, cy + 6, cx + 9, cy - 7, 4, ink);
        break;
    case QEAF_PN_WARNING:
        qeaf_pn_circle(api, cx, cy + 9, 3, ink);
        qeaf_pn_line(api, cx, cy - 10, cx, cy + 3, 5, ink);
        break;
    default:
        qeaf_pn_line(api, cx - 6, cy - 6, cx + 6, cy + 6, 4, ink);
        qeaf_pn_line(api, cx + 6, cy - 6, cx - 6, cy + 6, 4, ink);
        break;
    }
}

static inline void qeaf_pn_draw_card(const qeaf_app_api_v6 *api,
                                     const qeaf_pn_text_t *text,
                                     const qeaf_pn_config_t *cfg,
                                     const qeaf_pn_notice_t *notice,
                                     int32_t x, int32_t y,
                                     const qeaf_pn_card_t *card)
{
    int32_t w = card->width, h = card->height;
    uint16_t container = qeaf_pn_kind_container(notice->kind);
    uint16_t content = qeaf_pn_kind_content(notice->kind);
    uint16_t accent = qeaf_pn_kind_accent(notice->kind);
    int32_t ix, iy, tx, by, cx, cy;
    uint32_t i;

    if(cfg->shadow > 0u && api != NULL && api->draw_elevation != NULL)
        (void)api->draw_elevation(x, y, w, h, cfg->corner, cfg->shadow);
    qeaf_pn_rect(api, x, y, w, h, cfg->corner, container);

    /* Icon badge: accent disc with a white glyph. */
    ix = x + 16 + 20;
    iy = y + (h - 40) / 2 + 20;
    qeaf_pn_circle(api, ix, iy, 20, accent);
    qeaf_pn_draw_icon(api, notice->kind, ix, iy, QEAF_PN_ON_PRIMARY);

    /* Title and wrapped body. */
    tx = x + 16 + 40 + 12;
    qeaf_pn_draw_text(api, text, tx, y + 16, notice->title, cfg->title_size,
                      1, content, container);
    by = y + 16 + cfg->title_line_h;
    for(i = 0; i < card->wrap.count; i++) {
        qeaf_pn_draw_text(api, text, tx, by, card->wrap.lines[i],
                          cfg->body_size, 0,
                          qeaf_pn_blend(container, content, 82u, 100u),
                          container);
        by += cfg->body_line_h;
    }

    /* Close button: soft tinted disc with a cross. */
    cx = x + w - 16 - 32 + 16;
    cy = y + (h - 32) / 2 + 16;
    qeaf_pn_circle(api, cx, cy, 16, qeaf_pn_blend(container, content, 10u, 100u));
    qeaf_pn_line(api, cx - 5, cy - 5, cx + 5, cy + 5, 3, content);
    qeaf_pn_line(api, cx + 5, cy - 5, cx - 5, cy + 5, 3, content);

    /* Countdown bar while holding for a finite duration. */
    if(notice->phase == QEAF_PN_SHOWING && notice->duration_ms > 0u) {
        int32_t bar_x = tx;
        int32_t bar_w = x + w - 16 - bar_x;
        int32_t bar_y = y + h - 10;
        uint32_t fill;
        qeaf_pn_rect(api, bar_x, bar_y, bar_w, 4, 2,
                     qeaf_pn_blend(container, content, 16u, 100u));
        fill = (uint32_t)((uint64_t)bar_w * notice->hold_ms /
                          notice->duration_ms);
        if(fill > 0u)
            qeaf_pn_rect(api, bar_x, bar_y, (int32_t)fill, 4, 2, accent);
    }
}

/* Handles a touch at (x, y): the top-most card under the point starts its
 * exit animation and its id is returned. Cards already leaving keep the tap
 * for themselves (returns 0 so nothing behind is dismissed). */
static inline uint32_t qeaf_pn_tap(qeaf_pn_center_t *center,
                                   const qeaf_app_api_v6 *api,
                                   const qeaf_pn_config_t *cfg,
                                   const qeaf_pn_text_t *text,
                                   int32_t x, int32_t y)
{
    uint32_t i;
    if(center == NULL || cfg == NULL) return 0u;
    i = center->count;
    while(i > 0u) {
        qeaf_rect_t r;
        i--;
        if(!qeaf_pn_rect_at(api, text, cfg, center, i, &r)) continue;
        if(x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
            uint32_t id = center->notices[i].id;
            if(qeaf_pn_dismiss(center, id)) return id;
            return 0u;
        }
    }
    return 0u;
}

/* Draws the whole stack; call after the page content so cards paint on top. */
static inline void qeaf_pn_draw(const qeaf_app_api_v6 *api,
                                const qeaf_pn_center_t *center,
                                const qeaf_pn_config_t *cfg,
                                const qeaf_pn_text_t *text)
{
    int32_t width, x, offset = 0;
    uint32_t i;
    if(api == NULL || center == NULL || cfg == NULL) return;
    width = qeaf_pn_card_width(cfg);
    x = (QEAF_PN_CANVAS_W - width) / 2;
    for(i = 0; i < center->count; i++) {
        const qeaf_pn_notice_t *notice = &center->notices[i];
        qeaf_pn_card_t card;
        int32_t y_final, dy;
        qeaf_pn_measure_card(api, text, cfg, notice, &card);
        y_final = cfg->placement == QEAF_PN_TOP
                      ? cfg->margin + offset
                      : QEAF_PN_CANVAS_H - cfg->margin - card.height - offset;
        offset += card.height + cfg->gap;
        dy = qeaf_pn_slide_offset(notice, cfg, card.height);
        qeaf_pn_draw_card(api, text, cfg, notice, x, y_final + dy, &card);
    }
}

#endif /* VQEAF_QEAF_POPUP_NOTIFY_H */
