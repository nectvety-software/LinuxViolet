/* qeaf_download_pill.h - floating download notification (pill / toast).
 *
 * An overlay layer that reports file progress without interrupting the app or
 * game underneath. Four parts:
 *
 *   1. rendering layer: qeaf_dp_draw() paints a rounded pill through the ABI
 *      v6 call table and returns the dirty rect; nothing else is touched;
 *   2. shape/content: collapsed (name, percent, bar) or expanded (speed, ETA,
 *      total, cancel), queue of jobs, done/failed states, auto-hide;
 *   3. progress cadence: byte updates only move a target; qeaf_dp_tick()
 *      eases the shown value at most once per 16 ms and reports a redraw only
 *      when the integer percent (or visibility) changed;
 *   4. touch: qeaf_dp_touch_down/move/up() classify body / cancel, expand on
 *      tap and dismiss on a vertical swipe.
 *
 * Header-only C11, freestanding: no libc, no allocation. The app owns the
 * jobs and feeds them; the library never reads files.
 */
#ifndef VQEAF_QEAF_DOWNLOAD_PILL_H
#define VQEAF_QEAF_DOWNLOAD_PILL_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_api.h"

#define QEAF_DP_MAX_JOBS 8
#define QEAF_DP_NAME 64
#define QEAF_DP_TEXT 48
#define QEAF_DP_HEIGHT 72
#define QEAF_DP_EXPANDED_HEIGHT 132
#define QEAF_DP_RADIUS 24
#define QEAF_DP_PROGRESS_STEP_MS 16u
#define QEAF_DP_AUTOHIDE_MS 2200u
#define QEAF_DP_DISMISS_PX 48

#define QEAF_DP_QUEUED 0u
#define QEAF_DP_RUNNING 1u
#define QEAF_DP_PAUSED 2u
#define QEAF_DP_DONE 3u
#define QEAF_DP_FAILED 4u
#define QEAF_DP_CANCELLED 5u

#define QEAF_DP_HIT_NONE 0
#define QEAF_DP_HIT_BODY 1
#define QEAF_DP_HIT_CANCEL 2
#define QEAF_DP_HIT_DISMISS 3

typedef struct {
    uint32_t id;
    char name[QEAF_DP_NAME];
    uint64_t done;
    uint64_t total;      /* 0 = indeterminate */
    uint32_t speed_bps;
    uint8_t state;
} qeaf_dp_job_t;

typedef struct {
    uint16_t surface;
    uint16_t on_surface;
    uint16_t muted;
    uint16_t accent;
    uint16_t track;
    uint16_t error;
} qeaf_dp_theme_t;

typedef struct {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t anchor_top;
    qeaf_dp_job_t jobs[QEAF_DP_MAX_JOBS];
    int32_t count;
    int32_t active;
    int32_t visible;
    int32_t expanded;
    int32_t progress_q8;
    int32_t target_q8;
    int32_t shown_percent;
    uint32_t now_ms;
    uint32_t last_step_ms;
    uint32_t shown_ms;
    uint32_t done_ms;
    int32_t touched;
    int32_t touch_x;
    int32_t touch_y;
    int32_t drag_y;
    int32_t press_hit;
} qeaf_dp_pill_t;

static inline qeaf_dp_theme_t qeaf_dp_theme_dark(void)
{
    qeaf_dp_theme_t theme;
    theme.surface = 0x18E3u;
    theme.on_surface = 0xFFFFu;
    theme.muted = 0x8410u;
    theme.accent = 0x2D7Fu;
    theme.track = 0x2945u;
    theme.error = 0xF800u;
    return theme;
}

static inline qeaf_dp_theme_t qeaf_dp_theme_light(void)
{
    qeaf_dp_theme_t theme;
    theme.surface = 0xFFFFu;
    theme.on_surface = 0x18E3u;
    theme.muted = 0x8410u;
    theme.accent = 0x0A7Eu;
    theme.track = 0xE71Cu;
    theme.error = 0xB000u;
    return theme;
}

/* ---- small text helpers ------------------------------------------------ */
static inline void qeaf_dp_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if(dst == NULL || cap == 0) return;
    if(src != NULL) {
        while(src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static inline char *qeaf_dp_put_str(char *p, const char *s)
{
    while(*s != '\0') *p++ = *s++;
    return p;
}

static inline char *qeaf_dp_put_int(char *p, int64_t v)
{
    char digits[24];
    int n = 0;
    uint64_t u;
    if(v < 0) {
        *p++ = '-';
        u = (uint64_t)(-(v + 1)) + 1u;
    } else {
        u = (uint64_t)v;
    }
    if(u == 0u) {
        *p++ = '0';
        return p;
    }
    while(u > 0u && n < 24) {
        digits[n++] = (char)('0' + (int)(u % 10u));
        u /= 10u;
    }
    while(n > 0) *p++ = digits[--n];
    return p;
}

static inline int qeaf_dp_text_w(const char *s, uint32_t size)
{
    int len = 0;
    uint32_t scale;
    if(s == NULL) return 0;
    while(s[len] != '\0') len++;
    scale = size / 8u;
    if(scale == 0u) scale = 1u;
    return len * (int)(8u * scale);
}

/* "12.3 MB": one decimal, binary units. */
static inline char *qeaf_dp_format_bytes(char *out, size_t cap, uint64_t bytes)
{
    char buf[32];
    char *p = buf;
    const char *unit = "B";
    uint64_t whole = bytes;
    uint64_t frac = 0;
    if(bytes >= 1024u * 1024u * 1024u) {
        whole = bytes / (1024u * 1024u * 1024u);
        frac = (bytes % (1024u * 1024u * 1024u)) * 10u / (1024u * 1024u * 1024u);
        unit = "GB";
    } else if(bytes >= 1024u * 1024u) {
        whole = bytes / (1024u * 1024u);
        frac = (bytes % (1024u * 1024u)) * 10u / (1024u * 1024u);
        unit = "MB";
    } else if(bytes >= 1024u) {
        whole = bytes / 1024u;
        frac = (bytes % 1024u) * 10u / 1024u;
        unit = "KB";
    }
    p = qeaf_dp_put_int(p, (int64_t)whole);
    if(unit[0] != 'B') {
        *p++ = '.';
        p = qeaf_dp_put_int(p, (int64_t)frac);
    }
    *p++ = ' ';
    p = qeaf_dp_put_str(p, unit);
    *p = '\0';
    qeaf_dp_copy(out, cap, buf);
    return out;
}

/* "0:42", "12:05" or "1:02:03". */
static inline char *qeaf_dp_format_eta(char *out, size_t cap, uint64_t ms)
{
    char buf[24];
    char *p = buf;
    uint64_t seconds = ms / 1000u;
    uint64_t hours = seconds / 3600u;
    uint64_t minutes = (seconds % 3600u) / 60u;
    uint64_t rest = seconds % 60u;
    if(hours > 0u) {
        p = qeaf_dp_put_int(p, (int64_t)hours);
        *p++ = ':';
        if(minutes < 10u) *p++ = '0';
    }
    p = qeaf_dp_put_int(p, (int64_t)minutes);
    *p++ = ':';
    if(rest < 10u) *p++ = '0';
    p = qeaf_dp_put_int(p, (int64_t)rest);
    *p = '\0';
    qeaf_dp_copy(out, cap, buf);
    return out;
}

/* ---- jobs -------------------------------------------------------------- */
static inline const char *qeaf_dp_state_name(uint8_t state)
{
    switch(state) {
    case QEAF_DP_RUNNING: return "running";
    case QEAF_DP_PAUSED: return "paused";
    case QEAF_DP_DONE: return "done";
    case QEAF_DP_FAILED: return "failed";
    case QEAF_DP_CANCELLED: return "cancelled";
    default: return "queued";
    }
}

static inline void qeaf_dp_init(qeaf_dp_pill_t *pill, int32_t x, int32_t y,
                                int32_t w, int32_t anchor_top)
{
    if(pill == NULL) return;
    for(size_t i = 0; i < sizeof(*pill); i++) ((uint8_t *)pill)[i] = 0;
    pill->x = x;
    pill->y = y;
    pill->w = w;
    pill->anchor_top = anchor_top;
    pill->active = -1;
    pill->shown_percent = -1;
}

static inline int32_t qeaf_dp_find(const qeaf_dp_pill_t *pill, uint32_t id)
{
    if(pill == NULL) return -1;
    for(int32_t i = 0; i < pill->count; i++)
        if(pill->jobs[i].id == id) return i;
    return -1;
}

static inline qeaf_dp_job_t *qeaf_dp_active_job(qeaf_dp_pill_t *pill)
{
    if(pill == NULL || pill->active < 0 || pill->active >= pill->count)
        return NULL;
    return &pill->jobs[pill->active];
}

static inline int32_t qeaf_dp_add_job(qeaf_dp_pill_t *pill, uint32_t id,
                                      const char *name, uint64_t total)
{
    if(pill == NULL || name == NULL) return -1;
    int32_t existing = qeaf_dp_find(pill, id);
    if(existing >= 0) return existing;
    if(pill->count >= QEAF_DP_MAX_JOBS) return -1;
    int32_t index = pill->count++;
    qeaf_dp_job_t *job = &pill->jobs[index];
    job->id = id;
    qeaf_dp_copy(job->name, sizeof(job->name), name);
    job->done = 0;
    job->total = total;
    job->speed_bps = 0;
    job->state = QEAF_DP_QUEUED;
    if(pill->active < 0) {
        pill->active = index;
        job->state = QEAF_DP_RUNNING;
        pill->visible = 1;
        pill->shown_ms = pill->now_ms;
        pill->done_ms = 0;
    }
    return index;
}

static inline int32_t qeaf_dp_update_job(qeaf_dp_pill_t *pill, uint32_t id,
                                         uint64_t done, uint32_t speed_bps)
{
    int32_t index = qeaf_dp_find(pill, id);
    if(index < 0) return -1;
    qeaf_dp_job_t *job = &pill->jobs[index];
    job->done = done;
    job->speed_bps = speed_bps;
    if(job->state == QEAF_DP_QUEUED || job->state == QEAF_DP_PAUSED)
        job->state = QEAF_DP_RUNNING;
    if(pill->active < 0) pill->active = index;
    if(index == pill->active) {
        pill->target_q8 = job->total > 0
            ? (int32_t)((uint64_t)done * 256u / job->total) : 0;
        if(pill->target_q8 > 256) pill->target_q8 = 256;
        pill->visible = 1;
    }
    return index;
}

/* ok = 1 done, 0 failed. Keeps the finished job visible until auto-hide. */
static inline int qeaf_dp_finish_job(qeaf_dp_pill_t *pill, uint32_t id, int ok)
{
    int32_t index = qeaf_dp_find(pill, id);
    if(index < 0) return -1;
    qeaf_dp_job_t *job = &pill->jobs[index];
    job->state = ok ? QEAF_DP_DONE : QEAF_DP_FAILED;
    job->speed_bps = 0;
    if(ok && job->total > 0) job->done = job->total;
    if(index == pill->active) {
        pill->target_q8 = ok ? 256 : pill->target_q8;
        pill->done_ms = pill->now_ms;
        pill->visible = 1;
    }
    return 0;
}

static inline int qeaf_dp_cancel_job(qeaf_dp_pill_t *pill, uint32_t id)
{
    int32_t index = qeaf_dp_find(pill, id);
    if(index < 0) return -1;
    pill->jobs[index].state = QEAF_DP_CANCELLED;
    pill->jobs[index].speed_bps = 0;
    if(index == pill->active) pill->done_ms = pill->now_ms;
    return 0;
}

static inline int qeaf_dp_remove_job(qeaf_dp_pill_t *pill, uint32_t id)
{
    int32_t index = qeaf_dp_find(pill, id);
    if(index < 0) return -1;
    for(int32_t i = index; i + 1 < pill->count; i++)
        pill->jobs[i] = pill->jobs[i + 1];
    pill->count--;
    if(pill->active == index) {
        pill->active = pill->count > 0
            ? (index < pill->count ? index : pill->count - 1) : -1;
        pill->done_ms = 0;
        pill->progress_q8 = 0;
        pill->target_q8 = 0;
        pill->shown_percent = -1;
    } else if(index < pill->active) {
        pill->active--;
    }
    if(pill->count == 0) pill->visible = 0;
    return 0;
}

static inline int32_t qeaf_dp_job_progress_q8(const qeaf_dp_job_t *job)
{
    if(job == NULL || job->total == 0) return 0;
    uint64_t value = job->done * 256u / job->total;
    return (int32_t)(value > 256u ? 256u : value);
}

/* Whole queue, used by a summary line. */
static inline int32_t qeaf_dp_overall_q8(const qeaf_dp_pill_t *pill)
{
    uint64_t done = 0, total = 0;
    if(pill == NULL) return 0;
    for(int32_t i = 0; i < pill->count; i++) {
        done += pill->jobs[i].done;
        total += pill->jobs[i].total;
    }
    if(total == 0) return 0;
    uint64_t value = done * 256u / total;
    return (int32_t)(value > 256u ? 256u : value);
}

static inline uint64_t qeaf_dp_eta_ms(const qeaf_dp_pill_t *pill)
{
    const qeaf_dp_job_t *job;
    if(pill == NULL || pill->active < 0 || pill->active >= pill->count)
        return 0;
    job = &pill->jobs[pill->active];
    if(job->speed_bps == 0 || job->total <= job->done) return 0;
    return (job->total - job->done) * 1000u / job->speed_bps;
}

static inline int qeaf_dp_indeterminate(const qeaf_dp_pill_t *pill)
{
    const qeaf_dp_job_t *job;
    if(pill == NULL || pill->active < 0 || pill->active >= pill->count)
        return 0;
    job = &pill->jobs[pill->active];
    return job->total == 0;
}

/* ---- progress cadence -------------------------------------------------- */
/* Eases the shown value toward the target at most once per 16 ms. Returns 1
 * only when the integer percent or the pill visibility changed, i.e. when the
 * app should repaint. Byte-level updates never force a redraw. */
static inline int qeaf_dp_tick(qeaf_dp_pill_t *pill, uint32_t now_ms)
{
    if(pill == NULL || !pill->visible) return 0;
    pill->now_ms = now_ms;
    if(pill->last_step_ms != 0 && now_ms > pill->last_step_ms &&
       now_ms - pill->last_step_ms < QEAF_DP_PROGRESS_STEP_MS) return 0;
    pill->last_step_ms = now_ms;

    int dirty = 0;
    int32_t delta = pill->target_q8 - pill->progress_q8;
    if(delta != 0) {
        int32_t step = delta / 4;
        if(step == 0) step = delta > 0 ? 1 : -1;
        pill->progress_q8 += step;
        if(pill->progress_q8 < 0) pill->progress_q8 = 0;
        if(pill->progress_q8 > 256) pill->progress_q8 = 256;
    }
    int32_t percent = pill->progress_q8 * 100 / 256;
    if(percent != pill->shown_percent) {
        pill->shown_percent = percent;
        dirty = 1;
    }

    qeaf_dp_job_t *job = qeaf_dp_active_job(pill);
    if(job != NULL && (job->state == QEAF_DP_DONE ||
                       job->state == QEAF_DP_FAILED ||
                       job->state == QEAF_DP_CANCELLED)) {
        if(pill->done_ms == 0) {
            pill->done_ms = now_ms;
        } else if(now_ms - pill->done_ms >= QEAF_DP_AUTOHIDE_MS) {
            int32_t next = -1;
            for(int32_t i = 0; i < pill->count; i++) {
                if(pill->jobs[i].state == QEAF_DP_QUEUED ||
                   pill->jobs[i].state == QEAF_DP_RUNNING) {
                    next = i;
                    break;
                }
            }
            if(next >= 0) {
                pill->active = next;
                pill->done_ms = 0;
                pill->progress_q8 = 0;
                pill->target_q8 = 0;
                pill->shown_percent = -1;
            } else {
                pill->visible = 0;
            }
            dirty = 1;
        }
    }
    return dirty;
}

/* ---- touch ------------------------------------------------------------- */
static inline int qeaf_dp_hit(const qeaf_dp_pill_t *pill, int32_t x, int32_t y)
{
    int32_t height;
    int32_t py;
    if(pill == NULL || !pill->visible) return QEAF_DP_HIT_NONE;
    height = pill->expanded ? QEAF_DP_EXPANDED_HEIGHT : QEAF_DP_HEIGHT;
    py = pill->y + pill->drag_y;
    if(x < pill->x || x >= pill->x + pill->w || y < py || y >= py + height)
        return QEAF_DP_HIT_NONE;
    if(pill->expanded) {
        int32_t bx = pill->x + pill->w - 120;
        int32_t by = py + 84;
        if(x >= bx && x < bx + 96 && y >= by && y < by + 36)
            return QEAF_DP_HIT_CANCEL;
    }
    return QEAF_DP_HIT_BODY;
}

static inline int qeaf_dp_touch_down(qeaf_dp_pill_t *pill, int32_t x, int32_t y,
                                     uint32_t now_ms)
{
    if(pill == NULL || !pill->visible) return QEAF_DP_HIT_NONE;
    pill->touched = 1;
    pill->touch_x = x;
    pill->touch_y = y;
    pill->drag_y = 0;
    pill->now_ms = now_ms;
    pill->press_hit = qeaf_dp_hit(pill, x, y);
    return pill->press_hit;
}

static inline int qeaf_dp_touch_move(qeaf_dp_pill_t *pill, int32_t x, int32_t y)
{
    if(pill == NULL || !pill->touched) return QEAF_DP_HIT_NONE;
    (void)x;
    pill->drag_y = y - pill->touch_y;
    return pill->press_hit;
}

static inline int qeaf_dp_touch_up(qeaf_dp_pill_t *pill, int32_t x, int32_t y,
                                   uint32_t now_ms)
{
    if(pill == NULL || !pill->touched) return QEAF_DP_HIT_NONE;
    pill->touched = 0;
    pill->now_ms = now_ms;
    int32_t dy = y - pill->touch_y;
    if(dy < 0) dy = -dy;
    pill->drag_y = 0;
    if(dy >= QEAF_DP_DISMISS_PX) {
        pill->visible = 0;
        return QEAF_DP_HIT_DISMISS;
    }
    int hit = qeaf_dp_hit(pill, x, y);
    if(hit == QEAF_DP_HIT_CANCEL) {
        qeaf_dp_job_t *job = qeaf_dp_active_job(pill);
        if(job != NULL) {
            job->state = QEAF_DP_CANCELLED;
            pill->done_ms = now_ms;
        }
        return QEAF_DP_HIT_CANCEL;
    }
    if(hit == QEAF_DP_HIT_BODY) {
        pill->expanded = !pill->expanded;
        return QEAF_DP_HIT_BODY;
    }
    return QEAF_DP_HIT_NONE;
}

/* ---- rendering layer --------------------------------------------------- */
typedef struct {
    int32_t x, y, w, h;
} qeaf_dp_rect_t;

static inline void qeaf_dp_text(const qeaf_app_api_v6 *api, int32_t x, int32_t y,
                                const char *s, uint32_t size, uint32_t weight,
                                uint16_t fg, uint16_t bg)
{
    if(api == NULL || api->draw_text_ex == NULL || s == NULL) return;
    (void)api->draw_text_ex(x, y, s, size, weight, fg, bg);
}

/* Truncates to `max_w` with an ellipsis. */
static inline void qeaf_dp_ellipsis(char *out, size_t cap, const char *src,
                                    int max_w, uint32_t size)
{
    size_t i = 0;
    if(out == NULL || cap == 0) return;
    if(src == NULL) {
        out[0] = '\0';
        return;
    }
    while(src[i] != '\0' && i + 4 < cap) {
        out[i] = src[i];
        out[i + 1] = '\0';
        if(qeaf_dp_text_w(out, size) > max_w) {
            out[i] = '\0';
            break;
        }
        i++;
    }
    if(src[i] != '\0' && i >= 3) {
        out[i] = '.';
        out[i + 1] = '.';
        out[i + 2] = '.';
        out[i + 3] = '\0';
    } else {
        out[i] = '\0';
    }
}

/* Paints the pill and returns the dirty rect. Does not touch anything outside
 * it, so the app can call it at the end of its frame. */
static inline qeaf_dp_rect_t qeaf_dp_draw(const qeaf_app_api_v6 *api,
                                         qeaf_dp_pill_t *pill,
                                         const qeaf_dp_theme_t *theme)
{
    qeaf_dp_rect_t rect;
    rect.x = rect.y = rect.w = rect.h = 0;
    if(api == NULL || api->fill_rounded_rect == NULL || pill == NULL ||
       theme == NULL || !pill->visible) return rect;

    qeaf_dp_job_t *job = qeaf_dp_active_job(pill);
    int32_t height = pill->expanded ? QEAF_DP_EXPANDED_HEIGHT : QEAF_DP_HEIGHT;
    int32_t y = pill->y + pill->drag_y;
    int32_t x = pill->x;
    int32_t w = pill->w;
    rect.x = x;
    rect.y = y;
    rect.w = w;
    rect.h = height;

    (void)api->fill_rounded_rect(x, y, w, height, QEAF_DP_RADIUS, theme->surface);

    uint16_t icon_color = theme->accent;
    const char *icon = "v";
    if(job != NULL) {
        if(job->state == QEAF_DP_DONE) { icon_color = theme->accent; icon = "ok"; }
        else if(job->state == QEAF_DP_FAILED) { icon_color = theme->error; icon = "!"; }
        else if(job->state == QEAF_DP_CANCELLED) { icon_color = theme->muted; icon = "x"; }
    }
    (void)api->fill_rounded_rect(x + 16, y + 16, 40, 40, 20, icon_color);
    qeaf_dp_text(api, x + 36 - qeaf_dp_text_w(icon, 16) / 2, y + 28, icon, 16, 1,
                 theme->on_surface, icon_color);

    char name[QEAF_DP_NAME];
    qeaf_dp_ellipsis(name, sizeof(name), job != NULL ? job->name : "Download",
                     w - 200, 20);
    qeaf_dp_text(api, x + 68, y + 14, name, 20, 1, theme->on_surface,
                 theme->surface);

    char percent[16];
    char *pp = percent;
    pp = qeaf_dp_put_int(pp, pill->shown_percent < 0 ? 0 : pill->shown_percent);
    *pp++ = '%';
    *pp = '\0';
    qeaf_dp_text(api, x + w - 24 - qeaf_dp_text_w(percent, 20), y + 14, percent,
                 20, 1, theme->on_surface, theme->surface);

    char line[QEAF_DP_TEXT];
    char *p = line;
    if(job != NULL) {
        char bytes[24];
        p = qeaf_dp_put_str(p, qeaf_dp_format_bytes(bytes, sizeof(bytes), job->done));
        p = qeaf_dp_put_str(p, " / ");
        p = qeaf_dp_put_str(p, qeaf_dp_format_bytes(bytes, sizeof(bytes), job->total));
        if(job->state == QEAF_DP_DONE) p = qeaf_dp_put_str(p, "  done");
        else if(job->state == QEAF_DP_FAILED) p = qeaf_dp_put_str(p, "  failed");
        else if(job->state == QEAF_DP_CANCELLED) p = qeaf_dp_put_str(p, "  cancelled");
    } else {
        p = qeaf_dp_put_str(p, "No download");
    }
    *p = '\0';
    qeaf_dp_text(api, x + 68, y + 40, line, 16, 0, theme->muted, theme->surface);

    int32_t bar_x = x + 68;
    int32_t bar_y = y + 58;
    int32_t bar_w = w - 92;
    (void)api->fill_rounded_rect(bar_x, bar_y, bar_w, 6, 3, theme->track);
    if(qeaf_dp_indeterminate(pill)) {
        int32_t segment = bar_w / 4;
        int32_t offset = (int32_t)((pill->now_ms / 4u) % (uint32_t)(bar_w > 0 ? bar_w : 1));
        if(offset + segment > bar_w) segment = bar_w - offset;
        if(segment > 0)
            (void)api->fill_rounded_rect(bar_x + offset, bar_y, segment, 6, 3,
                                        theme->accent);
    } else {
        int32_t fill = bar_w * pill->progress_q8 / 256;
        if(fill > 0)
            (void)api->fill_rounded_rect(bar_x, bar_y, fill, 6, 3, theme->accent);
    }

    if(pill->expanded) {
        char eta[24];
        char extra[QEAF_DP_TEXT];
        char *q = extra;
        q = qeaf_dp_put_str(q, "Speed ");
        q = qeaf_dp_put_str(q, qeaf_dp_format_bytes(eta, sizeof(eta),
            job != NULL ? job->speed_bps : 0));
        q = qeaf_dp_put_str(q, "/s  ETA ");
        q = qeaf_dp_put_str(q, qeaf_dp_format_eta(eta, sizeof(eta),
                                                  qeaf_dp_eta_ms(pill)));
        *q = '\0';
        qeaf_dp_text(api, x + 68, y + 76, extra, 16, 0, theme->muted,
                     theme->surface);
        (void)api->fill_rounded_rect(x + w - 120, y + 84, 96, 36, 18,
                                    theme->track);
        qeaf_dp_text(api, x + w - 120 + 48 - qeaf_dp_text_w("Cancel", 16) / 2,
                     y + 84 + 10, "Cancel", 16, 0, theme->on_surface,
                     theme->track);
    }
    return rect;
}

/* ---- ABI v10 system overlay bridge --------------------------------------
 * When the runtime exposes the v10 overlay table, the pill can live in the
 * OS-owned overlay layer (above the app, below the keyboard) instead of
 * being drawn by the app. Call qeaf_dp_overlay_sync() from on_tick and keep
 * qeaf_dp_draw() as the fallback when qeaf_dp_overlay_available() is 0. */

static inline int qeaf_dp_overlay_available(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v10 *v10 = qeaf_api_v10(api);
    return v10 != NULL && v10->overlay_show != NULL;
}

static inline uint8_t qeaf_dp_overlay_state(const qeaf_dp_job_t *job)
{
    if (job == NULL) return QEAF_OVERLAY_RUNNING;
    if (job->state == QEAF_DP_DONE) return QEAF_OVERLAY_DONE;
    if (job->state == QEAF_DP_FAILED) return QEAF_OVERLAY_FAILED;
    if (job->state == QEAF_DP_CANCELLED) return QEAF_OVERLAY_CANCELLED;
    return QEAF_OVERLAY_RUNNING;
}

static inline void qeaf_dp_overlay_info(const qeaf_dp_pill_t *pill,
                                        qeaf_overlay_info_t *info)
{
    for (size_t i = 0; i < sizeof(*info); i++) ((uint8_t *)info)[i] = 0;
    info->size = (uint32_t)sizeof(*info);
    const qeaf_dp_job_t *job = pill ? qeaf_dp_active_job((qeaf_dp_pill_t *)pill)
                                   : NULL;
    qeaf_dp_copy(info->title, QEAF_OVERLAY_TITLE_MAX,
                 job != NULL && job->name[0] ? job->name : "Download");
    char bytes[24];
    char *p = info->detail;
    p = qeaf_dp_put_str(p, qeaf_dp_format_bytes(bytes, sizeof(bytes),
        job != NULL ? job->done : 0));
    p = qeaf_dp_put_str(p, " / ");
    p = qeaf_dp_put_str(p, qeaf_dp_format_bytes(bytes, sizeof(bytes),
        job != NULL ? job->total : 0));
    *p = '\0';
    info->state = qeaf_dp_overlay_state(job);
    if (info->state == QEAF_OVERLAY_RUNNING) {
        info->progress = (job != NULL && job->total > 0)
            ? (uint32_t)(job->done * 1000u / job->total)
            : QEAF_OVERLAY_PROGRESS_INDETERMINATE;
        info->flags = QEAF_OVERLAY_CANCELLABLE;
    } else {
        info->progress = 1000u;
    }
}

static inline int qeaf_dp_overlay_show(const qeaf_app_api_v6 *api,
                                       const qeaf_dp_pill_t *pill,
                                       uint32_t *id)
{
    const qeaf_app_api_v10 *v10 = qeaf_api_v10(api);
    if (v10 == NULL || v10->overlay_show == NULL) return QEAF_OVERLAY_ERR_GENERIC;
    qeaf_overlay_info_t info;
    qeaf_dp_overlay_info(pill, &info);
    return v10->overlay_show(&info, id);
}

static inline int qeaf_dp_overlay_sync(const qeaf_app_api_v6 *api, uint32_t id,
                                       const qeaf_dp_pill_t *pill)
{
    const qeaf_app_api_v10 *v10 = qeaf_api_v10(api);
    if (v10 == NULL || v10->overlay_update == NULL) return QEAF_OVERLAY_ERR_GENERIC;
    qeaf_overlay_info_t info;
    qeaf_dp_overlay_info(pill, &info);
    return v10->overlay_update(id, &info);
}

static inline int qeaf_dp_overlay_hide(const qeaf_app_api_v6 *api, uint32_t id)
{
    const qeaf_app_api_v10 *v10 = qeaf_api_v10(api);
    if (v10 == NULL || v10->overlay_hide == NULL) return QEAF_OVERLAY_ERR_GENERIC;
    return v10->overlay_hide(id);
}

/* Reads user actions and applies them to the pill queue (cancel the active
 * job, dismiss the finished one). Returns the raw QEAF_OVERLAY_ACTION_* bits. */
static inline uint32_t qeaf_dp_overlay_poll(const qeaf_app_api_v6 *api,
                                            uint32_t id, qeaf_dp_pill_t *pill)
{
    const qeaf_app_api_v10 *v10 = qeaf_api_v10(api);
    uint32_t bits = 0;
    if (v10 == NULL || v10->overlay_poll == NULL) return 0;
    if (v10->overlay_poll(id, &bits) != 0) return 0;
    if (pill != NULL) {
        qeaf_dp_job_t *job = qeaf_dp_active_job(pill);
        if (job != NULL && (bits & QEAF_OVERLAY_ACTION_CANCEL))
            (void)qeaf_dp_cancel_job(pill, job->id);
        if (job != NULL && (bits & QEAF_OVERLAY_ACTION_DISMISS))
            (void)qeaf_dp_remove_job(pill, job->id);
    }
    return bits;
}

#endif /* VQEAF_QEAF_DOWNLOAD_PILL_H */
