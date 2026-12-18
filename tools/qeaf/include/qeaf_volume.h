/* System volume HUD model for the QEAF native API.
 *
 * Header-only C11 port of LinuxViolet's OS volume overlay (tools/ui-kit/
 * nova-ui.c: nv_volume_* and rootfs-overlay/usr/bin/volume-set). Kept from
 * the original:
 *
 * - three streams: media (0), ring/call (1) and alarm (2), each 0..100;
 * - persisted state keys under /opt/state: volume, volume_call, volume_alarm,
 *   volume_muted, dnd, volume_prev, volume_call_prev, plus call_active;
 * - defaults: media 50, alarm 50, call falls back to media;
 * - volume keys 114 (down) / 115 (up): +/-10 per press, 400 ms hold delay,
 *   then 80 ms repeats; press applies to hardware, repeats persist only and
 *   the release applies once; while a call is live the keys drive the call
 *   stream, otherwise the focused stream when expanded, else media;
 * - mute saves the previous media/call levels in volume_prev /
 *   volume_call_prev, zeroes both streams and restores them on unmute;
 * - do-not-disturb saves the call level in volume_call_prev, zeroes the call
 *   stream and restores it when turned off;
 * - HUD timers: collapsed 1600 ms, expanded 4000 ms after every change,
 *   tick() returns 1 when the app should redraw;
 * - HUD geometry and hit-testing: collapsed pill (56x212 u) with a 48x48 u
 *   round mute button below, expanded panel (300x232 u) with three 30x156 u
 *   bars and a 52 u tall mute / do-not-disturb button row;
 * - collapsed shows a speaker cap, a vertical fill track with the stream
 *   glyph, a "..." expand affordance and the mute button; expanded shows the
 *   three bars, focus ring, mute and do-not-disturb buttons with the labels
 *   "Im lặng" and "Không làm phiền".
 *
 * Replaced: reading/writing files and forking /usr/bin/volume-set are host
 * hooks (qeaf_vol_host_t); painting goes through a renderer vtable
 * (qeaf_vol_renderer_t) so the app chooses its canvas/text backend. The
 * library embeds no font: labels are UTF-8 strings passed to the renderer's
 * text hook, which should draw a real typeface from Google Fonts (VQEAFEngine
 * ships Roboto, OFL). Geometry is in canvas pixels; u = min(w, h) / 360
 * (at least 1), matching nova-ui's vol_unit().
 *
 * The Rust counterpart lives in src/volume.rs of the same .vqe package.
 */
#ifndef VQEAF_QEAF_VOLUME_H
#define VQEAF_QEAF_VOLUME_H

#include <stdint.h>
#include <stddef.h>

/* ---------------------------------------------------------------- streams */

#define QEAF_VOL_STREAM_MEDIA 0
#define QEAF_VOL_STREAM_CALL 1
#define QEAF_VOL_STREAM_ALARM 2
#define QEAF_VOL_STREAM_COUNT 3

/* ---------------------------------------------------------------- limits */

#define QEAF_VOL_LEVEL_MIN 0
#define QEAF_VOL_LEVEL_MAX 100
#define QEAF_VOL_DEFAULT_LEVEL 50
#define QEAF_VOL_KEY_STEP 10

#define QEAF_VOL_HOLD_DELAY_MS 400u
#define QEAF_VOL_HOLD_REPEAT_MS 80u
#define QEAF_VOL_HIDE_MS 1600u
#define QEAF_VOL_HIDE_EXPANDED_MS 4000u

/* Linux input event codes (KEY_VOLUMEDOWN / KEY_VOLUMEUP). */
#define QEAF_VOL_KEY_VOLUME_DOWN 114
#define QEAF_VOL_KEY_VOLUME_UP 115

/* Label font sizes in pixels (nova-ui scale 2 = 16 * 2, dots = 16 * (u-1)). */
#define QEAF_VOL_LABEL_SIZE 32u
#define QEAF_VOL_DOTS_SIZE 16u
#define QEAF_VOL_LABEL_BOX 32

/* ------------------------------------------------------------ state keys */

#define QEAF_VOL_STATE_VOLUME 0      /* /opt/state/volume */
#define QEAF_VOL_STATE_VOLUME_CALL 1 /* /opt/state/volume_call */
#define QEAF_VOL_STATE_VOLUME_ALARM 2 /* /opt/state/volume_alarm */
#define QEAF_VOL_STATE_MUTED 3       /* /opt/state/volume_muted */
#define QEAF_VOL_STATE_DND 4         /* /opt/state/dnd */
#define QEAF_VOL_STATE_PREV_MEDIA 5  /* /opt/state/volume_prev */
#define QEAF_VOL_STATE_PREV_CALL 6   /* /opt/state/volume_call_prev */
#define QEAF_VOL_STATE_COUNT 7

/* --------------------------------------------------------------- palette */

/* RGB565 from 8-bit channels (same maths as QEAF_MD_RGB565). */
#define QEAF_VOL_RGB565(r, g, b) \
    ((uint16_t)(((((uint16_t)(r) * 31u / 255u) & 0x1Fu) << 11) | \
                ((((uint16_t)(g) * 63u / 255u) & 0x3Fu) << 5) | \
                (((uint16_t)(b) * 31u / 255u) & 0x1Fu)))

/* Nova dark theme (tools/ui-kit/nova-ui.c theme_dark). */
#define QEAF_VOL_PANEL QEAF_VOL_RGB565(23, 28, 34)
#define QEAF_VOL_PANEL2 QEAF_VOL_RGB565(32, 38, 46)
#define QEAF_VOL_BORDER QEAF_VOL_RGB565(44, 53, 63)
#define QEAF_VOL_DIVIDER QEAF_VOL_RGB565(35, 43, 52)
#define QEAF_VOL_TEXT QEAF_VOL_RGB565(242, 245, 247)
#define QEAF_VOL_DIM QEAF_VOL_RGB565(167, 179, 190)
#define QEAF_VOL_ACCENT QEAF_VOL_RGB565(43, 176, 149)
#define QEAF_VOL_ACCENT_SOFT QEAF_VOL_RGB565(20, 53, 47)
#define QEAF_VOL_ON_ACCENT QEAF_VOL_RGB565(3, 32, 25)

/* Labels drawn by the renderer's text hook. */
#define QEAF_VOL_LABEL_MUTE "Im lặng"
#define QEAF_VOL_LABEL_DND "Không làm phiền"
#define QEAF_VOL_LABEL_MORE "..."

/* ----------------------------------------------------------------- types */

typedef struct {
    int32_t x, y, w, h;
} qeaf_vol_rect_t;

/* Host hooks. Every pointer may be NULL: the library then keeps the state in
 * memory and never touches hardware. */
typedef struct {
    void *user;
    /* Read a persisted key (QEAF_VOL_STATE_*); return fallback when absent. */
    int32_t (*read_state)(void *user, int32_t key, int32_t fallback);
    /* Persist a key. */
    void (*write_state)(void *user, int32_t key, int32_t value);
    /* Apply a stream level, e.g. run `volume-set [call|alarm] N`. */
    void (*apply)(void *user, int32_t stream, int32_t level);
    /* Return 1 while a voice call is live (/opt/state/call_active). */
    int32_t (*call_active)(void *user);
    /* Monotonic milliseconds (ABI v7 now_ms or an on_tick counter). */
    uint32_t (*now_ms)(void *user);
} qeaf_vol_host_t;

/* Drawing adapter supplied by the app (QEAF canvas, VQGraphies, mock).
 * `rect` draws a filled rounded rectangle (radius clamped to half the smaller
 * side); `text` draws at the top-left of the line box in pixel size; the
 * optional `text_width` measures advance width (0 when NULL). */
typedef struct {
    void *user;
    void (*rect)(void *user, int32_t x, int32_t y, int32_t w, int32_t h,
                 int32_t radius, uint16_t colour);
    void (*text)(void *user, int32_t x, int32_t y, const char *text,
                 uint32_t size, uint16_t colour);
    int32_t (*text_width)(void *user, const char *text, uint32_t size);
} qeaf_vol_renderer_t;

typedef struct {
    qeaf_vol_host_t host;
    int32_t level[QEAF_VOL_STREAM_COUNT]; /* cached levels, -1 = unknown */
    int32_t state[QEAF_VOL_STATE_COUNT];  /* in-memory fallback, -1 = unset */
    int32_t focus;                         /* focused stream, default media */
    int32_t hold_key;                      /* held key (114/115) or 0 */
    int32_t hold_stream;                   /* stream the held key drives */
    uint32_t next_repeat_ms;
    uint32_t hide_at_ms;
    uint32_t clock_ms;                     /* logical clock without now_ms */
    uint8_t expanded;
    uint8_t changed;
    uint8_t dragging;
    uint8_t shown;
    uint8_t initialized;
} qeaf_vol_t;

/* ---------------------------------------------------------------- helpers */

static inline int32_t qeaf_vol_clamp(int32_t level)
{
    return level < 0 ? 0 : level > 100 ? 100 : level;
}

static inline const char *qeaf_vol_state_name(int32_t key)
{
    switch (key) {
    case QEAF_VOL_STATE_VOLUME: return "volume";
    case QEAF_VOL_STATE_VOLUME_CALL: return "volume_call";
    case QEAF_VOL_STATE_VOLUME_ALARM: return "volume_alarm";
    case QEAF_VOL_STATE_MUTED: return "volume_muted";
    case QEAF_VOL_STATE_DND: return "dnd";
    case QEAF_VOL_STATE_PREV_MEDIA: return "volume_prev";
    case QEAF_VOL_STATE_PREV_CALL: return "volume_call_prev";
    default: return "";
    }
}

static inline const char *qeaf_vol_stream_name(int32_t stream)
{
    if (stream == QEAF_VOL_STREAM_CALL) return "call";
    if (stream == QEAF_VOL_STREAM_ALARM) return "alarm";
    return "media";
}

static inline int32_t qeaf_vol_stream_key(int32_t stream)
{
    if (stream == QEAF_VOL_STREAM_CALL) return QEAF_VOL_STATE_VOLUME_CALL;
    if (stream == QEAF_VOL_STREAM_ALARM) return QEAF_VOL_STATE_VOLUME_ALARM;
    return QEAF_VOL_STATE_VOLUME;
}

static inline void qeaf_vol_init(qeaf_vol_t *v, const qeaf_vol_host_t *host)
{
    unsigned char *bytes;
    if (v == NULL) return;
    bytes = (unsigned char *)v;
    for (size_t i = 0; i < sizeof(*v); i++) bytes[i] = 0;
    v->focus = QEAF_VOL_STREAM_MEDIA;
    for (int32_t i = 0; i < QEAF_VOL_STREAM_COUNT; i++) v->level[i] = -1;
    for (int32_t i = 0; i < QEAF_VOL_STATE_COUNT; i++) v->state[i] = -1;
    if (host != NULL) v->host = *host;
    v->initialized = 1;
}

/* Clock used when host.now_ms is NULL: set it from on_tick or an input loop. */
static inline void qeaf_vol_set_clock(qeaf_vol_t *v, uint32_t now_ms)
{
    if (v != NULL) v->clock_ms = now_ms;
}

static inline uint32_t qeaf_vol_now(qeaf_vol_t *v)
{
    if (v->host.now_ms != NULL) return v->host.now_ms(v->host.user);
    return v->clock_ms;
}

static inline int32_t qeaf_vol_mem_read(qeaf_vol_t *v, int32_t key, int32_t fallback)
{
    if (v->host.read_state != NULL)
        return v->host.read_state(v->host.user, key, fallback);
    if (key >= 0 && key < QEAF_VOL_STATE_COUNT && v->state[key] >= 0)
        return v->state[key];
    return fallback;
}

static inline void qeaf_vol_mem_write(qeaf_vol_t *v, int32_t key, int32_t value)
{
    if (key < 0 || key >= QEAF_VOL_STATE_COUNT) return;
    v->state[key] = value;
    if (v->host.write_state != NULL)
        v->host.write_state(v->host.user, key, value);
}

static inline int32_t qeaf_vol_call_active(qeaf_vol_t *v)
{
    if (v->host.call_active == NULL) return 0;
    return v->host.call_active(v->host.user) != 0;
}

/* ---------------------------------------------------------------- levels */

static inline int32_t qeaf_vol_level(qeaf_vol_t *v)
{
    int32_t raw = qeaf_vol_mem_read(v, QEAF_VOL_STATE_VOLUME, -1);
    if (raw >= 0) return raw > 100 ? 100 : raw;
    if (v->level[QEAF_VOL_STREAM_MEDIA] < 0) return QEAF_VOL_DEFAULT_LEVEL;
    return qeaf_vol_clamp(v->level[QEAF_VOL_STREAM_MEDIA]);
}

static inline int32_t qeaf_vol_call_level(qeaf_vol_t *v)
{
    int32_t raw = qeaf_vol_mem_read(v, QEAF_VOL_STATE_VOLUME_CALL, -1);
    if (raw >= 0) return raw > 100 ? 100 : raw;
    if (v->level[QEAF_VOL_STREAM_CALL] < 0) return qeaf_vol_level(v);
    return qeaf_vol_clamp(v->level[QEAF_VOL_STREAM_CALL]);
}

static inline int32_t qeaf_vol_alarm_level(qeaf_vol_t *v)
{
    int32_t raw = qeaf_vol_mem_read(v, QEAF_VOL_STATE_VOLUME_ALARM, -1);
    if (raw >= 0) return raw > 100 ? 100 : raw;
    if (v->level[QEAF_VOL_STREAM_ALARM] < 0) return QEAF_VOL_DEFAULT_LEVEL;
    return qeaf_vol_clamp(v->level[QEAF_VOL_STREAM_ALARM]);
}

static inline int32_t qeaf_vol_stream_level(qeaf_vol_t *v, int32_t stream)
{
    if (stream == QEAF_VOL_STREAM_CALL) return qeaf_vol_call_level(v);
    if (stream == QEAF_VOL_STREAM_ALARM) return qeaf_vol_alarm_level(v);
    return qeaf_vol_level(v);
}

static inline int32_t qeaf_vol_muted(qeaf_vol_t *v)
{
    return qeaf_vol_mem_read(v, QEAF_VOL_STATE_MUTED, 0) != 0;
}

static inline int32_t qeaf_vol_dnd(qeaf_vol_t *v)
{
    return qeaf_vol_mem_read(v, QEAF_VOL_STATE_DND, 0) != 0;
}

/* --------------------------------------------------------------- mutations */

static inline void qeaf_vol_apply(qeaf_vol_t *v, int32_t stream, int32_t level)
{
    if (v->host.apply != NULL)
        v->host.apply(v->host.user, stream, level);
}

/* Persist one stream level and extend the HUD timers. Applying to hardware
 * forks volume-set on the OS, so hold repeats and slider drags persist with
 * apply = 0 and apply once on release. */
static inline void qeaf_vol_set_stream(qeaf_vol_t *v, int32_t stream,
                                       int32_t level, int32_t apply)
{
    if (stream < 0 || stream >= QEAF_VOL_STREAM_COUNT)
        stream = QEAF_VOL_STREAM_MEDIA;
    level = qeaf_vol_clamp(level);
    qeaf_vol_mem_write(v, qeaf_vol_stream_key(stream), level);
    v->level[stream] = level;
    v->focus = stream;
    v->hide_at_ms = qeaf_vol_now(v) +
                    (v->expanded ? QEAF_VOL_HIDE_EXPANDED_MS : QEAF_VOL_HIDE_MS);
    v->shown = 1;
    v->changed = 1;
    if (apply) qeaf_vol_apply(v, stream, level);
}

static inline int32_t qeaf_vol_move_stream(qeaf_vol_t *v, int32_t stream,
                                           int32_t delta, int32_t apply)
{
    qeaf_vol_set_stream(v, stream, qeaf_vol_stream_level(v, stream) + delta, apply);
    return qeaf_vol_stream_level(v, stream);
}

static inline int32_t qeaf_vol_step(qeaf_vol_t *v, int32_t delta)
{
    return qeaf_vol_move_stream(v, QEAF_VOL_STREAM_MEDIA, delta, 1);
}

/* Volume key press / release. While a call is live the keys drive the call
 * stream; otherwise the focused stream when the panel is expanded, else
 * media. */
static inline void qeaf_vol_key(qeaf_vol_t *v, int32_t code, int32_t down)
{
    if (code != QEAF_VOL_KEY_VOLUME_DOWN && code != QEAF_VOL_KEY_VOLUME_UP)
        return;
    if (down) {
        int32_t stream = qeaf_vol_call_active(v) ? QEAF_VOL_STREAM_CALL
                       : v->expanded ? v->focus : QEAF_VOL_STREAM_MEDIA;
        v->hold_stream = stream;
        qeaf_vol_move_stream(v, stream,
                             code == QEAF_VOL_KEY_VOLUME_UP
                                 ? QEAF_VOL_KEY_STEP : -QEAF_VOL_KEY_STEP, 1);
        v->hold_key = code;
        v->next_repeat_ms = qeaf_vol_now(v) + QEAF_VOL_HOLD_DELAY_MS;
    } else {
        if (v->hold_key)
            qeaf_vol_apply(v, v->hold_stream,
                           qeaf_vol_stream_level(v, v->hold_stream));
        v->hold_key = 0;
    }
}

/* Call every frame. Returns 1 when the HUD changed (the app should redraw):
 * a hold repeat happened, the expanded panel timed out, or something else
 * marked the state dirty. */
static inline int32_t qeaf_vol_tick(qeaf_vol_t *v)
{
    uint32_t now = qeaf_vol_now(v);
    if (v->hold_key && now >= v->next_repeat_ms) {
        qeaf_vol_move_stream(v, v->hold_stream,
                             v->hold_key == QEAF_VOL_KEY_VOLUME_UP
                                 ? QEAF_VOL_KEY_STEP : -QEAF_VOL_KEY_STEP, 0);
        v->next_repeat_ms = now + QEAF_VOL_HOLD_REPEAT_MS;
        return 1;
    }
    if (v->expanded && now > v->hide_at_ms) {
        v->expanded = 0;
        v->changed = 1;
    }
    if (v->changed) {
        v->changed = 0;
        return 1;
    }
    return 0;
}

static inline int32_t qeaf_vol_holding(const qeaf_vol_t *v)
{
    return v->hold_key != 0;
}

static inline int32_t qeaf_vol_active(qeaf_vol_t *v)
{
    return v->shown && qeaf_vol_now(v) <= v->hide_at_ms;
}

static inline int32_t qeaf_vol_expanded(const qeaf_vol_t *v)
{
    return v->expanded != 0;
}

static inline int32_t qeaf_vol_focus(const qeaf_vol_t *v)
{
    return v->focus;
}

static inline int32_t qeaf_vol_dragging(const qeaf_vol_t *v)
{
    return v->dragging != 0;
}

/* Mute keeps the previous media/call levels to restore on unmute. */
static inline void qeaf_vol_toggle_mute(qeaf_vol_t *v)
{
    if (!qeaf_vol_muted(v)) {
        int32_t ml = qeaf_vol_level(v);
        int32_t cl = qeaf_vol_call_level(v);
        if (ml > 0) qeaf_vol_mem_write(v, QEAF_VOL_STATE_PREV_MEDIA, ml);
        if (cl > 0) qeaf_vol_mem_write(v, QEAF_VOL_STATE_PREV_CALL, cl);
        qeaf_vol_mem_write(v, QEAF_VOL_STATE_MUTED, 1);
        qeaf_vol_set_stream(v, QEAF_VOL_STREAM_MEDIA, 0, 0);
        qeaf_vol_set_stream(v, QEAF_VOL_STREAM_CALL, 0, 0);
        qeaf_vol_apply(v, QEAF_VOL_STREAM_MEDIA, 0);
        qeaf_vol_apply(v, QEAF_VOL_STREAM_CALL, 0);
    } else {
        int32_t pm = qeaf_vol_mem_read(v, QEAF_VOL_STATE_PREV_MEDIA, -1);
        int32_t pc = qeaf_vol_mem_read(v, QEAF_VOL_STATE_PREV_CALL, -1);
        qeaf_vol_mem_write(v, QEAF_VOL_STATE_MUTED, 0);
        qeaf_vol_set_stream(v, QEAF_VOL_STREAM_MEDIA,
                            pm >= 0 ? pm : QEAF_VOL_DEFAULT_LEVEL, 1);
        qeaf_vol_set_stream(v, QEAF_VOL_STREAM_CALL,
                            pc >= 0 ? pc : qeaf_vol_level(v), 1);
    }
    v->changed = 1;
    v->hide_at_ms = qeaf_vol_now(v) +
                    (v->expanded ? QEAF_VOL_HIDE_EXPANDED_MS : QEAF_VOL_HIDE_MS);
    v->shown = 1;
}

/* Do-not-disturb saves the call level in volume_call_prev, zeroes the call
 * stream and restores it when turned off. */
static inline void qeaf_vol_toggle_dnd(qeaf_vol_t *v)
{
    if (!qeaf_vol_dnd(v)) {
        int32_t cl = qeaf_vol_call_level(v);
        if (cl > 0) qeaf_vol_mem_write(v, QEAF_VOL_STATE_PREV_CALL, cl);
        qeaf_vol_mem_write(v, QEAF_VOL_STATE_DND, 1);
        qeaf_vol_set_stream(v, QEAF_VOL_STREAM_CALL, 0, 1);
    } else {
        int32_t pc = qeaf_vol_mem_read(v, QEAF_VOL_STATE_PREV_CALL, -1);
        qeaf_vol_mem_write(v, QEAF_VOL_STATE_DND, 0);
        qeaf_vol_set_stream(v, QEAF_VOL_STREAM_CALL,
                            pc >= 0 ? pc : qeaf_vol_level(v), 1);
    }
    v->changed = 1;
    v->hide_at_ms = qeaf_vol_now(v) + QEAF_VOL_HIDE_EXPANDED_MS;
    v->shown = 1;
}

/* Open the expanded panel programmatically (the pill tap reaches the same
 * state). */
static inline void qeaf_vol_expand(qeaf_vol_t *v)
{
    v->expanded = 1;
    v->hide_at_ms = qeaf_vol_now(v) + QEAF_VOL_HIDE_EXPANDED_MS;
    v->shown = 1;
    v->changed = 1;
}

/* --------------------------------------------------------------- geometry */

static inline int32_t qeaf_vol_unit(int32_t canvas_w, int32_t canvas_h)
{
    int32_t s = canvas_w < canvas_h ? canvas_w : canvas_h;
    int32_t u = s / 360;
    return u < 1 ? 1 : u;
}

static inline int32_t qeaf_vol_rect_in(const qeaf_vol_rect_t *r,
                                       int32_t x, int32_t y)
{
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

/* Collapsed HUD: pill and the round mute button below it. Either out pointer
 * may be NULL. */
static inline void qeaf_vol_pill_rect(int32_t canvas_w, int32_t canvas_h,
                                      qeaf_vol_rect_t *pill,
                                      qeaf_vol_rect_t *mute)
{
    int32_t u = qeaf_vol_unit(canvas_w, canvas_h);
    int32_t pw = 56 * u, ph = 212 * u;
    int32_t x = canvas_w - pw - 12 * u;
    int32_t total = ph + 14 * u + 48 * u;
    int32_t y = (canvas_h - total) / 2;
    if (y < 0) y = 0;
    if (pill != NULL) {
        pill->x = x; pill->y = y; pill->w = pw; pill->h = ph;
    }
    if (mute != NULL) {
        mute->x = x + (pw - 48 * u) / 2;
        mute->y = y + ph + 14 * u;
        mute->w = 48 * u;
        mute->h = 48 * u;
    }
}

/* Expanded HUD: card, three stream bars and the button row below the card.
 * Any out pointer may be NULL. */
static inline void qeaf_vol_panel_rect(int32_t canvas_w, int32_t canvas_h,
                                       qeaf_vol_rect_t *card,
                                       qeaf_vol_rect_t bars[QEAF_VOL_STREAM_COUNT],
                                       qeaf_vol_rect_t *btns)
{
    int32_t u = qeaf_vol_unit(canvas_w, canvas_h);
    int32_t cw = 300 * u, ch = 232 * u;
    int32_t x = canvas_w - cw - 12 * u;
    int32_t y = (canvas_h - ch - 64 * u) / 2;
    int32_t slot;
    if (y < 0) y = 0;
    if (card != NULL) {
        card->x = x; card->y = y; card->w = cw; card->h = ch;
    }
    slot = (cw - 4 * 16 * u) / 3;
    if (bars != NULL) {
        for (int32_t i = 0; i < QEAF_VOL_STREAM_COUNT; i++) {
            bars[i].w = 30 * u;
            bars[i].h = 156 * u;
            bars[i].x = x + 16 * u + i * (slot + 16 * u) +
                        (slot - bars[i].w) / 2;
            bars[i].y = y + 22 * u;
        }
    }
    if (btns != NULL) {
        btns->x = x;
        btns->y = y + ch + 12 * u;
        btns->w = cw;
        btns->h = 52 * u;
    }
}

static inline int32_t qeaf_vol_level_at(const qeaf_vol_rect_t *track, int32_t y)
{
    int32_t v;
    if (track == NULL || track->h <= 0) return 0;
    v = (track->y + track->h - y) * 100 / track->h;
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static inline int32_t qeaf_vol_hit_stream(int32_t canvas_w, int32_t canvas_h,
                                          int32_t x, int32_t y)
{
    int32_t u = qeaf_vol_unit(canvas_w, canvas_h);
    qeaf_vol_rect_t card, bars[QEAF_VOL_STREAM_COUNT], btns;
    qeaf_vol_panel_rect(canvas_w, canvas_h, &card, bars, &btns);
    for (int32_t s = 0; s < QEAF_VOL_STREAM_COUNT; s++) {
        qeaf_vol_rect_t t = bars[s];
        t.x -= 8 * u; t.w += 16 * u;
        t.y -= 6 * u; t.h += 12 * u;
        if (qeaf_vol_rect_in(&t, x, y)) return s;
    }
    return -1;
}

/* Returns 1 when the tap was consumed by the volume HUD. */
static inline int32_t qeaf_vol_tap(qeaf_vol_t *v, int32_t canvas_w,
                                   int32_t canvas_h, int32_t x, int32_t y)
{
    int32_t u;
    if (!qeaf_vol_active(v)) return 0;
    u = qeaf_vol_unit(canvas_w, canvas_h);
    if (v->expanded) {
        qeaf_vol_rect_t card, bars[QEAF_VOL_STREAM_COUNT], btns;
        int32_t s;
        qeaf_vol_panel_rect(canvas_w, canvas_h, &card, bars, &btns);
        s = qeaf_vol_hit_stream(canvas_w, canvas_h, x, y);
        if (s >= 0) {
            v->dragging = 1;
            qeaf_vol_set_stream(v, s, qeaf_vol_level_at(&bars[s], y), 1);
            return 1;
        }
        if (qeaf_vol_rect_in(&btns, x, y)) {
            if (x < btns.x + btns.w / 2) qeaf_vol_toggle_mute(v);
            else qeaf_vol_toggle_dnd(v);
            return 1;
        }
        if (qeaf_vol_rect_in(&card, x, y)) {
            v->hide_at_ms = qeaf_vol_now(v) + QEAF_VOL_HIDE_EXPANDED_MS;
            return 1;
        }
        v->expanded = 0;
        v->hide_at_ms = qeaf_vol_now(v) + QEAF_VOL_HIDE_MS;
        v->changed = 1;
        return 1;
    }
    {
        qeaf_vol_rect_t pill, mute;
        qeaf_vol_pill_rect(canvas_w, canvas_h, &pill, &mute);
        if (qeaf_vol_rect_in(&mute, x, y)) {
            qeaf_vol_toggle_mute(v);
            return 1;
        }
        if (qeaf_vol_rect_in(&pill, x, y)) {
            v->expanded = 1;
            v->hide_at_ms = qeaf_vol_now(v) + QEAF_VOL_HIDE_EXPANDED_MS;
            v->changed = 1;
            return 1;
        }
    }
    (void)u;
    return 0;
}

/* Slider drags in the expanded panel: persist now, apply on drop. */
static inline int32_t qeaf_vol_drag(qeaf_vol_t *v, int32_t canvas_w,
                                    int32_t canvas_h, int32_t x, int32_t y)
{
    qeaf_vol_rect_t card, bars[QEAF_VOL_STREAM_COUNT], btns;
    int32_t s;
    if (!v->expanded) return 0;
    qeaf_vol_panel_rect(canvas_w, canvas_h, &card, bars, &btns);
    s = qeaf_vol_hit_stream(canvas_w, canvas_h, x, y);
    if (s >= 0) {
        v->dragging = 1;
        qeaf_vol_set_stream(v, s, qeaf_vol_level_at(&bars[s], y), 0);
        return 1;
    }
    return v->dragging ? 1 : 0;
}

static inline void qeaf_vol_drop(qeaf_vol_t *v)
{
    if (v->dragging) {
        qeaf_vol_apply(v, v->focus, qeaf_vol_stream_level(v, v->focus));
        v->dragging = 0;
    }
}

/* ---------------------------------------------------------------- drawing */

static inline void qeaf_vol_fill_rect(const qeaf_vol_renderer_t *r,
                                      int32_t x, int32_t y, int32_t w,
                                      int32_t h, int32_t radius, uint16_t colour)
{
    if (r == NULL || r->rect == NULL || w <= 0 || h <= 0) return;
    if (radius < 0) radius = 0;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    r->rect(r->user, x, y, w, h, radius, colour);
}

/* Outline without alpha: outer rect in the border colour, inset fill in the
 * surface colour behind it (QEAF canvas is RGB565 with no alpha channel). */
static inline void qeaf_vol_outline_rect(const qeaf_vol_renderer_t *r,
                                         int32_t x, int32_t y, int32_t w,
                                         int32_t h, int32_t radius, int32_t t,
                                         uint16_t colour, uint16_t fill)
{
    int32_t iw, ih, ir;
    if (r == NULL || r->rect == NULL || t <= 0 || w <= 0 || h <= 0) return;
    if (radius < 0) radius = 0;
    if (radius * 2 > w) radius = w / 2;
    if (radius * 2 > h) radius = h / 2;
    qeaf_vol_fill_rect(r, x, y, w, h, radius, colour);
    iw = w - 2 * t;
    ih = h - 2 * t;
    if (iw <= 0 || ih <= 0) return;
    ir = radius - t;
    if (ir < 0) ir = 0;
    qeaf_vol_fill_rect(r, x + t, y + t, iw, ih, ir, fill);
}

static inline void qeaf_vol_disc(const qeaf_vol_renderer_t *r, int32_t cx,
                                 int32_t cy, int32_t radius, uint16_t colour)
{
    if (radius <= 0) return;
    qeaf_vol_fill_rect(r, cx - radius, cy - radius, 2 * radius, 2 * radius,
                       radius, colour);
}

/* Thick segment stamped with t x t rects along a Bresenham line, like
 * nova-ui's vol_line(). */
static inline void qeaf_vol_line(const qeaf_vol_renderer_t *r, int32_t x0,
                                 int32_t y0, int32_t x1, int32_t y1,
                                 uint16_t colour, int32_t t)
{
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int32_t sx = x0 < x1 ? 1 : -1;
    int32_t dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int32_t sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy;
    if (t < 1) t = 1;
    for (;;) {
        qeaf_vol_fill_rect(r, x0 - t / 2, y0 - t / 2, t, t, 0, colour);
        if (x0 == x1 && y0 == y1) break;
        {
            int32_t e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
}

static inline void qeaf_vol_text(const qeaf_vol_renderer_t *r, int32_t x,
                                 int32_t y, const char *text, uint32_t size,
                                 uint16_t colour)
{
    if (r == NULL || r->text == NULL || text == NULL) return;
    r->text(r->user, x, y, text, size, colour);
}

static inline int32_t qeaf_vol_text_width(const qeaf_vol_renderer_t *r,
                                          const char *text, uint32_t size)
{
    if (r == NULL || r->text_width == NULL || text == NULL) return 0;
    return r->text_width(r->user, text, size);
}

/* Tiny primitive glyphs ported from nova-ui's vol_glyph_*(). */
static inline void qeaf_vol_glyph_speaker(const qeaf_vol_renderer_t *r,
                                          int32_t cx, int32_t cy, int32_t s,
                                          uint16_t colour, int32_t muted)
{
    qeaf_vol_fill_rect(r, cx - s * 55 / 100, cy - s * 20 / 100,
                       s * 26 / 100, s * 40 / 100, s * 8 / 100, colour);
    for (int32_t i = 0; i < 10; i++) {
        int32_t yy = cy - s * 46 / 100 + i * s * 9 / 100;
        int32_t k = i < 5 ? i : 9 - i;
        int32_t wdt = s * (18 + k * 4) / 100;
        qeaf_vol_fill_rect(r, cx - s * 29 / 100, yy, wdt + 1,
                           s * 9 / 100 + 1, 0, colour);
    }
    if (muted) {
        qeaf_vol_line(r, cx + s * 34 / 100, cy - s * 48 / 100,
                      cx + s * 78 / 100, cy + s * 48 / 100, colour,
                      s * 10 / 100 + 1);
    } else {
        qeaf_vol_line(r, cx + s * 40 / 100, cy - s * 30 / 100,
                      cx + s * 62 / 100, cy, colour, s * 9 / 100 + 1);
        qeaf_vol_line(r, cx + s * 40 / 100, cy + s * 30 / 100,
                      cx + s * 62 / 100, cy, colour, s * 9 / 100 + 1);
    }
}

static inline void qeaf_vol_glyph_note(const qeaf_vol_renderer_t *r,
                                       int32_t cx, int32_t cy, int32_t s,
                                       uint16_t colour)
{
    qeaf_vol_fill_rect(r, cx + s * 8 / 100, cy - s * 56 / 100,
                       s * 15 / 100, s * 84 / 100, s * 6 / 100, colour);
    qeaf_vol_fill_rect(r, cx - s * 44 / 100, cy + s * 10 / 100,
                       s * 54 / 100, s * 36 / 100, s * 17 / 100, colour);
    qeaf_vol_line(r, cx + s * 10 / 100, cy - s * 56 / 100,
                  cx + s * 50 / 100, cy - s * 36 / 100, colour, s * 15 / 100);
}

static inline void qeaf_vol_glyph_bell(const qeaf_vol_renderer_t *r,
                                       int32_t cx, int32_t cy, int32_t s,
                                       uint16_t colour)
{
    for (int32_t i = 0; i < 8; i++) {
        int32_t yy = cy - s * 52 / 100 + i * s * 11 / 100;
        int32_t wdt = s * (30 + i * 8) / 100;
        qeaf_vol_fill_rect(r, cx - wdt / 2, yy, wdt, s * 12 / 100,
                           s * 5 / 100, colour);
    }
    qeaf_vol_fill_rect(r, cx - s * 52 / 100, cy + s * 36 / 100,
                       s * 104 / 100, s * 15 / 100, s * 7 / 100, colour);
    qeaf_vol_disc(r, cx, cy + s * 62 / 100, s * 11 / 100, colour);
}

static inline void qeaf_vol_glyph_alarm(const qeaf_vol_renderer_t *r,
                                        int32_t cx, int32_t cy, int32_t s,
                                        uint16_t colour, uint16_t face)
{
    qeaf_vol_disc(r, cx - s * 40 / 100, cy - s * 44 / 100, s * 15 / 100, colour);
    qeaf_vol_disc(r, cx + s * 40 / 100, cy - s * 44 / 100, s * 15 / 100, colour);
    qeaf_vol_disc(r, cx, cy, s * 42 / 100, colour);
    qeaf_vol_disc(r, cx, cy, s * 32 / 100, face);
    qeaf_vol_line(r, cx, cy, cx, cy - s * 22 / 100, colour, s * 8 / 100 + 1);
    qeaf_vol_line(r, cx, cy, cx + s * 16 / 100, cy + s * 10 / 100, colour,
                  s * 8 / 100 + 1);
}

static inline void qeaf_vol_glyph_moon(const qeaf_vol_renderer_t *r,
                                       int32_t cx, int32_t cy, int32_t s,
                                       uint16_t colour, uint16_t bg)
{
    qeaf_vol_disc(r, cx, cy, s * 40 / 100, colour);
    qeaf_vol_disc(r, cx + s * 18 / 100, cy - s * 10 / 100, s * 34 / 100, bg);
}

static inline void qeaf_vol_glyph_stream(const qeaf_vol_renderer_t *r,
                                         int32_t stream, int32_t cx, int32_t cy,
                                         int32_t s, uint16_t colour,
                                         uint16_t face)
{
    if (stream == QEAF_VOL_STREAM_CALL)
        qeaf_vol_glyph_bell(r, cx, cy, s, colour);
    else if (stream == QEAF_VOL_STREAM_ALARM)
        qeaf_vol_glyph_alarm(r, cx, cy, s, colour, face);
    else
        qeaf_vol_glyph_note(r, cx, cy, s, colour);
}

static inline void qeaf_vol_draw_collapsed(qeaf_vol_t *v, int32_t canvas_w,
                                           int32_t canvas_h,
                                           const qeaf_vol_renderer_t *r)
{
    int32_t u = qeaf_vol_unit(canvas_w, canvas_h);
    qeaf_vol_rect_t pill, mute;
    int32_t cx, s, lvl, capr, tw, ty0, ty1, fh, ds, dots_w;
    int32_t mcx, mcy, mr, muted, muted_ink;
    uint16_t gc;
    qeaf_vol_pill_rect(canvas_w, canvas_h, &pill, &mute);
    cx = pill.x + pill.w / 2;
    s = qeaf_vol_call_active(v) ? QEAF_VOL_STREAM_CALL : QEAF_VOL_STREAM_MEDIA;
    lvl = qeaf_vol_stream_level(v, s);

    qeaf_vol_outline_rect(r, pill.x, pill.y, pill.w, pill.h, pill.w / 2, 1,
                          QEAF_VOL_BORDER, QEAF_VOL_PANEL);

    capr = 19 * u;
    qeaf_vol_disc(r, cx, pill.y + 40 * u, capr, QEAF_VOL_ACCENT);
    qeaf_vol_glyph_speaker(r, cx, pill.y + 40 * u, 22 * u,
                           QEAF_VOL_ON_ACCENT, lvl == 0 ? 1 : 0);

    tw = 20 * u;
    ty0 = pill.y + 68 * u;
    ty1 = pill.y + pill.h - 52 * u;
    qeaf_vol_fill_rect(r, cx - tw / 2, ty0, tw, ty1 - ty0, tw / 2,
                       QEAF_VOL_PANEL2);
    fh = (ty1 - ty0) * lvl / 100;
    if (fh > 6 * u)
        qeaf_vol_fill_rect(r, cx - tw / 2, ty1 - fh, tw, fh, tw / 2,
                           QEAF_VOL_ACCENT);
    gc = fh > 44 * u ? QEAF_VOL_ON_ACCENT : QEAF_VOL_DIM;
    qeaf_vol_glyph_stream(r, s, cx, ty1 - 24 * u, 22 * u, gc, QEAF_VOL_PANEL2);

    ds = u > 1 ? u - 1 : 1;
    dots_w = qeaf_vol_text_width(r, QEAF_VOL_LABEL_MORE,
                                 (uint32_t)(QEAF_VOL_DOTS_SIZE * (uint32_t)ds));
    qeaf_vol_text(r, cx - dots_w / 2, pill.y + pill.h - 38 * u,
                  QEAF_VOL_LABEL_MORE,
                  (uint32_t)(QEAF_VOL_DOTS_SIZE * (uint32_t)ds), QEAF_VOL_DIM);

    mcx = mute.x + mute.w / 2;
    mcy = mute.y + mute.h / 2;
    mr = mute.w / 2;
    muted = qeaf_vol_muted(v);
    if (muted) {
        qeaf_vol_disc(r, mcx, mcy, mr, QEAF_VOL_ACCENT);
    } else {
        qeaf_vol_outline_rect(r, mute.x, mute.y, mute.w, mute.h, mr, 1,
                              QEAF_VOL_BORDER, QEAF_VOL_PANEL);
    }
    muted_ink = muted ? QEAF_VOL_ON_ACCENT : QEAF_VOL_TEXT;
    qeaf_vol_glyph_speaker(r, mcx, mcy, 20 * u, (uint16_t)muted_ink, 1);
}

static inline void qeaf_vol_draw_expanded(qeaf_vol_t *v, int32_t canvas_w,
                                          int32_t canvas_h,
                                          const qeaf_vol_renderer_t *r)
{
    int32_t u = qeaf_vol_unit(canvas_w, canvas_h);
    qeaf_vol_rect_t card, bars[QEAF_VOL_STREAM_COUNT], btns;
    int32_t midx, muted, dnd, ty;
    qeaf_vol_panel_rect(canvas_w, canvas_h, &card, bars, &btns);

    qeaf_vol_outline_rect(r, card.x, card.y, card.w, card.h, 28 * u, 1,
                          QEAF_VOL_BORDER, QEAF_VOL_PANEL);
    for (int32_t s = 0; s < QEAF_VOL_STREAM_COUNT; s++) {
        qeaf_vol_rect_t *t = &bars[s];
        int32_t lvl = qeaf_vol_stream_level(v, s);
        int32_t fh = t->h * lvl / 100;
        int32_t cx = t->x + t->w / 2;
        uint16_t gc = fh > 44 * u ? QEAF_VOL_ON_ACCENT : QEAF_VOL_DIM;
        uint16_t face = fh > 44 * u ? QEAF_VOL_ACCENT : QEAF_VOL_PANEL2;
        if (s == v->focus)
            qeaf_vol_outline_rect(r, t->x - 3 * u, t->y - 3 * u,
                                  t->w + 6 * u, t->h + 6 * u, t->w / 2 + 3 * u,
                                  2, QEAF_VOL_ACCENT, QEAF_VOL_PANEL);
        qeaf_vol_fill_rect(r, t->x, t->y, t->w, t->h, t->w / 2,
                           QEAF_VOL_PANEL2);
        if (fh > 4 * u)
            qeaf_vol_fill_rect(r, t->x, t->y + t->h - fh, t->w, fh, t->w / 2,
                               QEAF_VOL_ACCENT);
        qeaf_vol_glyph_stream(r, s, cx, t->y + t->h - 26 * u, 22 * u, gc, face);
    }

    qeaf_vol_outline_rect(r, btns.x, btns.y, btns.w, btns.h, btns.h / 2, 1,
                          QEAF_VOL_BORDER, QEAF_VOL_PANEL);
    midx = btns.x + btns.w / 2;
    qeaf_vol_fill_rect(r, midx, btns.y + 10 * u, 1, btns.h - 20 * u, 0,
                       QEAF_VOL_DIVIDER);
    muted = qeaf_vol_muted(v);
    dnd = qeaf_vol_dnd(v);
    if (muted)
        qeaf_vol_fill_rect(r, btns.x + 4 * u, btns.y + 4 * u,
                           btns.w / 2 - 8 * u, btns.h - 8 * u,
                           btns.h / 2 - 4 * u, QEAF_VOL_ACCENT_SOFT);
    if (dnd)
        qeaf_vol_fill_rect(r, midx + 4 * u, btns.y + 4 * u,
                           btns.w / 2 - 8 * u, btns.h - 8 * u,
                           btns.h / 2 - 4 * u, QEAF_VOL_ACCENT_SOFT);

    ty = btns.y + (btns.h - QEAF_VOL_LABEL_BOX) / 2;
    {
        const char *lab = QEAF_VOL_LABEL_MUTE;
        int32_t lw = qeaf_vol_text_width(r, lab, QEAF_VOL_LABEL_SIZE);
        int32_t cx = btns.x + btns.w / 4;
        uint16_t tc = muted ? QEAF_VOL_ACCENT : QEAF_VOL_TEXT;
        qeaf_vol_glyph_speaker(r, cx - lw / 2 - 16 * u, btns.y + btns.h / 2,
                               16 * u, tc, 1);
        qeaf_vol_text(r, cx - lw / 2 + 18 * u, ty, lab, QEAF_VOL_LABEL_SIZE, tc);
    }
    {
        const char *lab = QEAF_VOL_LABEL_DND;
        int32_t lw = qeaf_vol_text_width(r, lab, QEAF_VOL_LABEL_SIZE);
        int32_t cx = midx + btns.w / 4;
        uint16_t tc = dnd ? QEAF_VOL_ACCENT : QEAF_VOL_TEXT;
        qeaf_vol_glyph_moon(r, cx - lw / 2 - 16 * u, btns.y + btns.h / 2,
                            16 * u, tc, QEAF_VOL_PANEL);
        qeaf_vol_text(r, cx - lw / 2 + 18 * u, ty, lab, QEAF_VOL_LABEL_SIZE, tc);
    }
}

/* Draw the HUD only while it is active: expanded panel or collapsed pill. */
static inline void qeaf_vol_draw(qeaf_vol_t *v, int32_t canvas_w,
                                 int32_t canvas_h,
                                 const qeaf_vol_renderer_t *r)
{
    if (v == NULL || r == NULL || !qeaf_vol_active(v)) return;
    if (v->expanded) qeaf_vol_draw_expanded(v, canvas_w, canvas_h, r);
    else qeaf_vol_draw_collapsed(v, canvas_w, canvas_h, r);
}

#endif /* VQEAF_QEAF_VOLUME_H */
