/* NovaLinux scrolling engine — see nova-scroll.h. */
#include "nova-scroll.h"

#include <string.h>

static int clamp_i(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int abs_i(int v)
{
    return v < 0 ? -v : v;
}

static double abs_d(double v)
{
    return v < 0 ? -v : v;
}

static int dround(double v)
{
    return (int)(v >= 0.0 ? v + 0.5 : v - 0.5);
}

/* exp(-x) without pulling libm into every static/musl app.  Range reduction
 * keeps the Taylor series on [0, 0.5]. */
static double exp_neg(double x)
{
    if (x <= 0.0) return 1.0;
    if (x > 50.0) return 0.0;
    const double e_half = 0.6065306597126334;
    double scale = 1.0;
    while (x > 0.5) {
        scale *= e_half;
        x -= 0.5;
    }
    double x2 = x * x;
    double poly = 1.0 - x + x2 / 2.0 - x2 * x / 6.0 +
                  x2 * x2 / 24.0 - x2 * x2 * x / 120.0 +
                  x2 * x2 * x2 / 720.0;
    return scale * poly;
}

static int max_offset_norm(const nv_scroll_t *sc)
{
    int lo = sc->cfg.min_offset;
    int hi = sc->cfg.max_offset;
    if (hi < lo) hi = lo;
    return hi;
}

static int limit_norm(const nv_scroll_t *sc)
{
    int lim = sc->cfg.max_overscroll;
    if (lim <= 0) {
        int vp = sc->cfg.viewport;
        lim = vp > 0 ? vp / 3 : 120;
    }
    if (lim < 16) lim = 16;
    return lim;
}

/* Rubber-band mapping: starts at the finger's speed, saturates at limit. */
static int rubber_band(const nv_scroll_t *sc, int raw)
{
    if (raw == 0) return 0;
    long long lim = limit_norm(sc);
    long long a = raw < 0 ? -(long long)raw : (long long)raw;
    long long out = (long long)raw * lim / (lim + a);
    if (out == 0) out = raw > 0 ? 1 : -1;
    return (int)out;
}

void nv_scroll_config_default(nv_scroll_config_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->axis = NV_SCROLL_AXIS_VERTICAL;
    cfg->touch_slop = 24;
    cfg->min_offset = 0;
    cfg->max_offset = 0;
    cfg->viewport = 0;
    cfg->content = 0;
    cfg->friction_x1000 = 4200;
    cfg->min_fling_velocity = 400;
    cfg->max_fling_velocity = 12000;
    cfg->stop_velocity = 40;
    cfg->bounce = 1;
    cfg->bounce_omega_x1000 = 18000;
    cfg->bounce_scale = 35;
    cfg->max_overscroll = 0;
    cfg->refresh_hz = 60;
    cfg->max_frame_dt_ms = 50;
    cfg->guard_left = cfg->guard_right = 0;
    cfg->guard_top = cfg->guard_bottom = 0;
    cfg->viewport_x = cfg->viewport_y = 0;
    cfg->viewport_w = cfg->viewport_h = 0;
}

void nv_scroll_init(nv_scroll_t *sc, const nv_scroll_config_t *cfg)
{
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
    if (cfg) sc->cfg = *cfg;
    else nv_scroll_config_default(&sc->cfg);
    nv_scroll_config_t *c = &sc->cfg;
    if (c->axis < NV_SCROLL_AXIS_AUTO || c->axis > NV_SCROLL_AXIS_HORIZONTAL)
        c->axis = NV_SCROLL_AXIS_VERTICAL;
    if (c->touch_slop < 0) c->touch_slop = 0;
    if (c->friction_x1000 < 0) c->friction_x1000 = 0;
    if (c->min_fling_velocity < 0) c->min_fling_velocity = 0;
    if (c->max_fling_velocity <= 0) c->max_fling_velocity = 12000;
    if (c->max_fling_velocity < c->min_fling_velocity)
        c->max_fling_velocity = c->min_fling_velocity;
    if (c->stop_velocity < 0) c->stop_velocity = 0;
    if (c->bounce_omega_x1000 <= 0) c->bounce_omega_x1000 = 18000;
    if (c->bounce_scale < 0) c->bounce_scale = 0;
    if (c->bounce_scale > 200) c->bounce_scale = 200;
    if (c->refresh_hz < 30) c->refresh_hz = 60;
    if (c->refresh_hz > 240) c->refresh_hz = 240;
    if (c->max_frame_dt_ms < 1) c->max_frame_dt_ms = 50;
    if (c->max_frame_dt_ms > 200) c->max_frame_dt_ms = 200;
    if (c->viewport < 0) c->viewport = 0;
    if (c->content < 0) c->content = 0;
    if (c->max_offset < c->min_offset) c->max_offset = c->min_offset;
    if (c->max_offset == c->min_offset && c->content > c->viewport)
        c->max_offset = c->min_offset + c->content - c->viewport;
    sc->offset = clamp_i(0, c->min_offset, c->max_offset);
    sc->state = NV_SCROLL_STATE_IDLE;
    sc->last_pos = 0;
    sc->last_move_ms = 0;
}

void nv_scroll_set_metrics(nv_scroll_t *sc, int viewport, int content)
{
    if (!sc) return;
    if (viewport < 0) viewport = 0;
    if (content < 0) content = 0;
    sc->cfg.viewport = viewport;
    sc->cfg.content = content;
    sc->cfg.max_offset = sc->cfg.min_offset +
        (content > viewport ? content - viewport : 0);
    sc->offset = clamp_i(sc->offset, sc->cfg.min_offset, sc->cfg.max_offset);
    sc->frac_q8 = 0;
    sc->overscroll = 0;
    sc->raw_overscroll = 0;
    sc->velocity = 0;
    sc->bounce_elapsed_ms = 0;
    if (sc->state == NV_SCROLL_STATE_FLING ||
        sc->state == NV_SCROLL_STATE_BOUNCE)
        sc->state = NV_SCROLL_STATE_IDLE;
}

void nv_scroll_set_range(nv_scroll_t *sc, int min_offset, int max_offset)
{
    if (!sc) return;
    if (max_offset < min_offset) max_offset = min_offset;
    sc->cfg.min_offset = min_offset;
    sc->cfg.max_offset = max_offset;
    sc->offset = clamp_i(sc->offset, min_offset, max_offset);
    sc->frac_q8 = 0;
    sc->overscroll = 0;
    sc->raw_overscroll = 0;
    sc->velocity = 0;
    sc->bounce_elapsed_ms = 0;
    if (sc->state == NV_SCROLL_STATE_FLING ||
        sc->state == NV_SCROLL_STATE_BOUNCE)
        sc->state = NV_SCROLL_STATE_IDLE;
}

void nv_scroll_set_parent(nv_scroll_t *sc, nv_scroll_t *parent)
{
    if (sc) sc->parent = parent;
}

void nv_scroll_set_guard(nv_scroll_t *sc, int left, int right, int top,
                         int bottom)
{
    if (!sc) return;
    sc->cfg.guard_left = left < 0 ? 0 : left;
    sc->cfg.guard_right = right < 0 ? 0 : right;
    sc->cfg.guard_top = top < 0 ? 0 : top;
    sc->cfg.guard_bottom = bottom < 0 ? 0 : bottom;
}

void nv_scroll_set_viewport_rect(nv_scroll_t *sc, int x, int y, int w, int h)
{
    if (!sc) return;
    sc->cfg.viewport_x = x;
    sc->cfg.viewport_y = y;
    sc->cfg.viewport_w = w;
    sc->cfg.viewport_h = h;
}

void nv_scroll_set_refresh_hz(nv_scroll_t *sc, int hz)
{
    if (!sc) return;
    if (hz < 30) hz = 60;
    if (hz > 240) hz = 240;
    sc->cfg.refresh_hz = hz;
}

int nv_scroll_frame_interval_us(const nv_scroll_t *sc)
{
    int hz = (sc && sc->cfg.refresh_hz >= 30) ? sc->cfg.refresh_hz : 60;
    return 1000000 / hz;
}

int nv_scroll_claim(const nv_scroll_t *sc, int x, int y)
{
    if (!sc) return NV_SCROLL_CLAIM_NONE;
    const nv_scroll_config_t *c = &sc->cfg;
    if (c->viewport_w > 0 && c->viewport_h > 0) {
        if (x < c->viewport_x || x >= c->viewport_x + c->viewport_w ||
            y < c->viewport_y || y >= c->viewport_y + c->viewport_h)
            return NV_SCROLL_CLAIM_NONE;
        int lx = x - c->viewport_x;
        int ly = y - c->viewport_y;
        if (lx < c->guard_left ||
            lx >= c->viewport_w - c->guard_right ||
            ly < c->guard_top ||
            ly >= c->viewport_h - c->guard_bottom)
            return NV_SCROLL_CLAIM_REJECTED;
    }
    return NV_SCROLL_CLAIM_ACCEPTED;
}

static void sample_clear(nv_scroll_t *sc)
{
    sc->sample_count = 0;
}

static void sample_add(nv_scroll_t *sc, int64_t t_ms, int value)
{
    if (sc->sample_count > 0 &&
        sc->samples[sc->sample_count - 1].t_ms == t_ms) {
        sc->samples[sc->sample_count - 1].value = value;
        return;
    }
    if (sc->sample_count >= 8) {
        for (int i = 1; i < 8; i++)
            sc->samples[i - 1] = sc->samples[i];
        sc->sample_count = 7;
    }
    sc->samples[sc->sample_count].t_ms = t_ms;
    sc->samples[sc->sample_count].value = value;
    sc->sample_count++;
}

static int velocity_estimate(const nv_scroll_t *sc, int64_t t_ms)
{
    if (sc->sample_count < 2) return 0;
    int last = sc->sample_count - 1;
    if (t_ms - sc->samples[last].t_ms > 80) return 0;
    int first = last;
    while (first > 0 &&
           sc->samples[last].t_ms - sc->samples[first - 1].t_ms <= 120)
        first--;
    int64_t dt = sc->samples[last].t_ms - sc->samples[first].t_ms;
    if (dt < 8) return 0;
    int dv = sc->samples[last].value - sc->samples[first].value;
    double v = (double)dv * 1000.0 / (double)dt;
    int maxv = sc->cfg.max_fling_velocity;
    if (maxv <= 0) maxv = 12000;
    if (v > (double)maxv) v = (double)maxv;
    if (v < -(double)maxv) v = -(double)maxv;
    return dround(v);
}

static int axis_compatible(const nv_scroll_t *parent, int axis)
{
    if (!parent) return 0;
    if (parent->cfg.axis == NV_SCROLL_AXIS_AUTO) return 1;
    return parent->cfg.axis == axis;
}

static void touch_state_reset(nv_scroll_t *sc)
{
    sc->touch_active = 0;
    sc->axis_locked = 0;
    sc->rejected = 0;
    sc->last_pos = 0;
    sc->sample_count = 0;
    sc->have_move_ms = 0;
}

static void start_bounce(nv_scroll_t *sc, int x0, int v0)
{
    sc->bounce_x0 = x0;
    sc->bounce_v0 = v0;
    sc->bounce_elapsed_ms = 0;
    sc->overscroll = x0;
    sc->raw_overscroll = 0;
    sc->velocity = 0;
    sc->frac_q8 = 0;
    sc->state = NV_SCROLL_STATE_BOUNCE;
}

/* Apply a content-offset delta (positive = scroll towards max) to one
 * scroller, passing overflow to the nested parent or root overscroll. */
static int consume_delta(nv_scroll_t *sc, int delta, int64_t t_ms)
{
    if (!sc || delta == 0) return 0;
    if (sc->state == NV_SCROLL_STATE_DOWN ||
        sc->state == NV_SCROLL_STATE_IDLE)
        sc->state = NV_SCROLL_STATE_DRAGGING;

    /* Reversing direction first unwinds an existing elastic overscroll. */
    if (sc->raw_overscroll != 0 &&
        ((sc->raw_overscroll < 0 && delta > 0) ||
         (sc->raw_overscroll > 0 && delta < 0))) {
        int no = sc->raw_overscroll + delta;
        int crossed = (sc->raw_overscroll < 0 && no >= 0) ||
                      (sc->raw_overscroll > 0 && no <= 0);
        if (crossed) {
            delta = no;
            sc->raw_overscroll = 0;
            sc->overscroll = 0;
        } else {
            sc->raw_overscroll = no;
            sc->overscroll = rubber_band(sc, no);
            sc->last_move_ms = t_ms;
            sc->have_move_ms = 1;
            sample_add(sc, t_ms, sc->offset + sc->raw_overscroll);
            return 0;
        }
    }

    int lo = sc->cfg.min_offset;
    int hi = max_offset_norm(sc);
    long long target = (long long)sc->offset + (long long)delta;
    int excess = 0;
    if (target < lo) {
        excess = (int)(target - lo);
        target = lo;
    } else if (target > hi) {
        excess = (int)(target - hi);
        target = hi;
    }
    int applied = (int)target - sc->offset;
    if (applied != 0) {
        sc->offset = (int)target;
        sc->frac_q8 = 0;
        sc->last_move_ms = t_ms;
        sc->have_move_ms = 1;
        sample_add(sc, t_ms, sc->offset + sc->raw_overscroll);
    }
    if (excess != 0) {
        if (sc->parent && axis_compatible(sc->parent, sc->axis_locked)) {
            sc->parent->touch_active = 1;
            sc->parent->state = NV_SCROLL_STATE_DRAGGING;
            if (sc->parent->axis_locked == 0)
                sc->parent->axis_locked = sc->axis_locked;
            consume_delta(sc->parent, excess, t_ms);
        } else if (sc->cfg.bounce) {
            sc->raw_overscroll += excess;
            sc->overscroll = rubber_band(sc, sc->raw_overscroll);
            sc->last_move_ms = t_ms;
            sc->have_move_ms = 1;
            sample_add(sc, t_ms, sc->offset + sc->raw_overscroll);
        }
    }
    return applied;
}

static void dispatch_delta(nv_scroll_t *sc, int delta, int64_t t_ms)
{
    if (!sc || delta == 0) return;
    if (sc->axis_locked == 0) {
        sc->axis_locked = sc->cfg.axis == NV_SCROLL_AXIS_HORIZONTAL
                              ? NV_SCROLL_AXIS_HORIZONTAL
                              : NV_SCROLL_AXIS_VERTICAL;
    }
    consume_delta(sc, delta, t_ms);
}

int nv_scroll_touch_down(nv_scroll_t *sc, int x, int y, int64_t t_ms)
{
    if (!sc) return 0;
    if (nv_scroll_claim(sc, x, y) != NV_SCROLL_CLAIM_ACCEPTED) return 0;

    for (nv_scroll_t *p = sc; p; p = p->parent) {
        p->state = NV_SCROLL_STATE_DOWN;
        p->velocity = 0;
        p->overscroll = 0;
        p->raw_overscroll = 0;
        p->bounce_elapsed_ms = 0;
        p->frac_q8 = 0;
        p->touch_active = 1;
        p->axis_locked = 0;
        p->rejected = 0;
        p->have_move_ms = 0;
        p->last_move_ms = 0;
        sample_clear(p);
        sample_add(p, t_ms, p->offset);
    }
    sc->touch_x = x;
    sc->touch_y = y;
    sc->last_pos = sc->cfg.axis == NV_SCROLL_AXIS_HORIZONTAL ? x : y;
    return 1;
}

int nv_scroll_touch_move(nv_scroll_t *sc, int x, int y, int64_t t_ms)
{
    if (!sc || !sc->touch_active) return 0;
    if (sc->state == NV_SCROLL_STATE_REJECTED) return 0;

    if (sc->state == NV_SCROLL_STATE_DOWN) {
        int dx = x - sc->touch_x;
        int dy = y - sc->touch_y;
        int adx = abs_i(dx), ady = abs_i(dy);
        int slop = sc->cfg.touch_slop;
        if (slop < 1) slop = 1;
        if (adx < slop && ady < slop) return 0;
        int chosen = 0;
        if (sc->cfg.axis == NV_SCROLL_AXIS_VERTICAL) {
            if (ady >= adx) chosen = NV_SCROLL_AXIS_VERTICAL;
        } else if (sc->cfg.axis == NV_SCROLL_AXIS_HORIZONTAL) {
            if (adx >= ady) chosen = NV_SCROLL_AXIS_HORIZONTAL;
        } else {
            chosen = ady >= adx ? NV_SCROLL_AXIS_VERTICAL
                                : NV_SCROLL_AXIS_HORIZONTAL;
        }
        if (chosen == 0) {
            sc->state = NV_SCROLL_STATE_REJECTED;
            sc->rejected = 1;
            sc->axis_locked = 0;
            return 0;
        }
        sc->axis_locked = chosen;
        sc->state = NV_SCROLL_STATE_DRAGGING;
        int pos = chosen == NV_SCROLL_AXIS_HORIZONTAL ? x : y;
        int start = chosen == NV_SCROLL_AXIS_HORIZONTAL ? sc->touch_x
                                                        : sc->touch_y;
        int sign = pos >= start ? 1 : -1;
        sc->last_pos = start + sign * slop;
    }

    if (sc->state != NV_SCROLL_STATE_DRAGGING) return 0;
    int pos = sc->axis_locked == NV_SCROLL_AXIS_HORIZONTAL ? x : y;
    int finger_delta = pos - sc->last_pos;
    sc->last_pos = pos;
    if (finger_delta == 0) return 0;
    int delta = -finger_delta;
    dispatch_delta(sc, delta, t_ms);
    return 1;
}

static int can_fling(const nv_scroll_t *sc, int v)
{
    if (v == 0) return 0;
    if (max_offset_norm(sc) <= sc->cfg.min_offset) return 0;
    if (v > 0 && sc->offset >= max_offset_norm(sc)) return 0;
    if (v < 0 && sc->offset <= sc->cfg.min_offset) return 0;
    return 1;
}

int nv_scroll_touch_up(nv_scroll_t *sc, int x, int y, int64_t t_ms)
{
    if (!sc || !sc->touch_active) return 0;
    if (sc->state == NV_SCROLL_STATE_DOWN ||
        sc->state == NV_SCROLL_STATE_DRAGGING) {
        /* Process a final coordinate even if the input stream coalesced it. */
        if (sc->state == NV_SCROLL_STATE_DOWN) {
            int dx = x - sc->touch_x, dy = y - sc->touch_y;
            if (abs_i(dx) >= sc->cfg.touch_slop ||
                abs_i(dy) >= sc->cfg.touch_slop)
                (void)nv_scroll_touch_move(sc, x, y, t_ms);
        } else {
            (void)nv_scroll_touch_move(sc, x, y, t_ms);
        }
    }

    nv_scroll_t *chain[8];
    int n = 0;
    for (nv_scroll_t *p = sc; p && n < 8; p = p->parent)
        chain[n++] = p;

    int best = -1;
    int64_t best_t = 0;
    int best_v = 0;
    for (int i = 0; i < n; i++) {
        nv_scroll_t *p = chain[i];
        int v = velocity_estimate(p, t_ms);
        int recent = p->have_move_ms && t_ms - p->last_move_ms <= 120;
        int has_os = p->raw_overscroll != 0 || p->overscroll != 0;
        int qualifies = recent &&
            (abs_i(v) >= p->cfg.min_fling_velocity || has_os);
        if (!qualifies) continue;
        if (best < 0 || p->last_move_ms >= best_t) {
            best = i;
            best_t = p->last_move_ms;
            best_v = v;
        }
    }

    for (int i = 0; i < n; i++) {
        nv_scroll_t *p = chain[i];
        if (i == best) {
            int has_os = p->overscroll != 0 || p->raw_overscroll != 0;
            int v = best_v;
            if (has_os) {
                int v0 = (int)((long long)v * p->cfg.bounce_scale / 100);
                if (!p->cfg.bounce) v0 = 0;
                if (p->cfg.bounce) start_bounce(p, p->overscroll, v0);
                else {
                    p->state = NV_SCROLL_STATE_IDLE;
                    p->velocity = 0;
                    p->overscroll = 0;
                    p->raw_overscroll = 0;
                }
            } else if (abs_i(v) >= p->cfg.min_fling_velocity) {
                if (can_fling(p, v)) {
                    int maxv = p->cfg.max_fling_velocity;
                    if (maxv <= 0) maxv = 12000;
                    p->velocity = clamp_i(v, -maxv, maxv);
                    p->overscroll = 0;
                    p->raw_overscroll = 0;
                    p->frac_q8 = 0;
                    p->state = NV_SCROLL_STATE_FLING;
                } else if (p->cfg.bounce) {
                    int v0 = (int)((long long)v * p->cfg.bounce_scale / 100);
                    start_bounce(p, 0, v0);
                } else {
                    p->state = NV_SCROLL_STATE_IDLE;
                    p->velocity = 0;
                }
            } else {
                p->state = NV_SCROLL_STATE_IDLE;
                p->velocity = 0;
            }
        } else {
            if (p->cfg.bounce && p->overscroll != 0)
                start_bounce(p, p->overscroll, 0);
            else {
                p->state = NV_SCROLL_STATE_IDLE;
                p->velocity = 0;
                p->overscroll = 0;
                p->raw_overscroll = 0;
            }
        }
        p->touch_active = 0;
        p->axis_locked = 0;
        p->rejected = 0;
        p->last_pos = 0;
        p->sample_count = 0;
        p->have_move_ms = 0;
        p->frac_q8 = (p->state == NV_SCROLL_STATE_FLING) ? p->frac_q8 : 0;
    }
    return 1;
}

int nv_scroll_cancel_motion(nv_scroll_t *sc)
{
    if (!sc) return 0;
    int had = 0;
    for (nv_scroll_t *p = sc; p; p = p->parent) {
        if (p->state == NV_SCROLL_STATE_FLING ||
            p->state == NV_SCROLL_STATE_BOUNCE)
            had = 1;
        if (p->state == NV_SCROLL_STATE_FLING ||
            p->state == NV_SCROLL_STATE_BOUNCE)
            p->state = NV_SCROLL_STATE_IDLE;
        p->velocity = 0;
        p->overscroll = 0;
        p->raw_overscroll = 0;
        p->bounce_elapsed_ms = 0;
        p->frac_q8 = 0;
    }
    return had;
}

void nv_scroll_touch_cancel(nv_scroll_t *sc)
{
    if (!sc) return;
    for (nv_scroll_t *p = sc; p; p = p->parent) {
        if (p->state == NV_SCROLL_STATE_FLING ||
            p->state == NV_SCROLL_STATE_BOUNCE)
            p->state = NV_SCROLL_STATE_IDLE;
        p->velocity = 0;
        p->overscroll = 0;
        p->raw_overscroll = 0;
        p->bounce_elapsed_ms = 0;
        p->frac_q8 = 0;
        touch_state_reset(p);
    }
}

int nv_scroll_tick(nv_scroll_t *sc, int dt_ms)
{
    if (!sc) return 0;
    if (dt_ms < 0) dt_ms = 0;
    int maxdt = sc->cfg.max_frame_dt_ms;
    if (maxdt < 1) maxdt = 50;
    if (dt_ms > maxdt) dt_ms = maxdt;

    if (sc->state == NV_SCROLL_STATE_FLING) {
        if (dt_ms == 0) return 1;
        int old_visual = sc->offset + sc->overscroll;
        int old_state = sc->state;
        double k = (double)sc->cfg.friction_x1000 / 1000.0;
        if (k < 0.0) k = 0.0;
        double x = k * (double)dt_ms / 1000.0;
        double decay = exp_neg(x);
        double dist = k > 1e-9
            ? (double)sc->velocity * (1.0 - decay) / k
            : (double)sc->velocity * (double)dt_ms / 1000.0;
        int new_v = dround((double)sc->velocity * decay);

        long long pos_fp = (long long)sc->offset * 256 + sc->frac_q8;
        long long dx_fp = (long long)dround(dist * 256.0);
        long long target_fp = pos_fp + dx_fp;
        long long min_fp = (long long)sc->cfg.min_offset * 256;
        long long max_fp = (long long)max_offset_norm(sc) * 256;

        if (target_fp < min_fp) {
            sc->offset = sc->cfg.min_offset;
            sc->frac_q8 = 0;
            if (sc->cfg.bounce)
                start_bounce(sc, 0,
                    (int)((long long)new_v * sc->cfg.bounce_scale / 100));
            else {
                sc->velocity = 0;
                sc->state = NV_SCROLL_STATE_IDLE;
            }
        } else if (target_fp > max_fp) {
            sc->offset = max_offset_norm(sc);
            sc->frac_q8 = 0;
            if (sc->cfg.bounce)
                start_bounce(sc, 0,
                    (int)((long long)new_v * sc->cfg.bounce_scale / 100));
            else {
                sc->velocity = 0;
                sc->state = NV_SCROLL_STATE_IDLE;
            }
        } else {
            /* Floor division keeps the fractional part in [0,255]. */
            long long noff = target_fp /* non-negative for min >= 0 */;
            if (target_fp < 0) {
                noff = -(((-target_fp) + 255) / 256);
                sc->frac_q8 = (int)(target_fp - noff * 256);
            } else {
                noff = target_fp / 256;
                sc->frac_q8 = (int)(target_fp - noff * 256);
            }
            sc->offset = (int)noff;
            sc->velocity = new_v;
            if (abs_i(new_v) < sc->cfg.stop_velocity) {
                sc->velocity = 0;
                sc->frac_q8 = 0;
                sc->state = NV_SCROLL_STATE_IDLE;
            }
        }
        int changed = old_state != sc->state ||
                      old_visual != sc->offset + sc->overscroll;
        return sc->state != NV_SCROLL_STATE_IDLE || changed;
    }

    if (sc->state == NV_SCROLL_STATE_BOUNCE) {
        if (dt_ms == 0) return 1;
        int old_visual = sc->offset + sc->overscroll;
        int old_state = sc->state;
        sc->bounce_elapsed_ms += dt_ms;
        double t = (double)sc->bounce_elapsed_ms / 1000.0;
        double omega = (double)sc->cfg.bounce_omega_x1000 / 1000.0;
        if (omega <= 0.0) omega = 18.0;
        double x0 = (double)sc->bounce_x0;
        double v0 = (double)sc->bounce_v0;
        double e = exp_neg(omega * t);
        double pos = (x0 + (v0 + omega * x0) * t) * e;
        double vel = (v0 - omega * (v0 + omega * x0) * t) * e;
        if (sc->bounce_elapsed_ms >= 1000 ||
            (abs_d(pos) < 0.5 && abs_d(vel) < 5.0)) {
            sc->overscroll = 0;
            sc->velocity = 0;
            sc->bounce_elapsed_ms = 0;
            sc->state = NV_SCROLL_STATE_IDLE;
        } else {
            sc->overscroll = dround(pos);
            sc->velocity = dround(vel);
        }
        int changed = old_state != sc->state ||
                      old_visual != sc->offset + sc->overscroll;
        return sc->state != NV_SCROLL_STATE_IDLE || changed;
    }
    return 0;
}

int nv_scroll_scroll_to(nv_scroll_t *sc, int offset)
{
    if (!sc) return 0;
    int old_vis = sc->offset + sc->overscroll;
    (void)nv_scroll_cancel_motion(sc);
    sc->offset = clamp_i(offset, sc->cfg.min_offset, max_offset_norm(sc));
    sc->frac_q8 = 0;
    sc->overscroll = 0;
    sc->raw_overscroll = 0;
    return old_vis != sc->offset;
}

int nv_scroll_set_offset(nv_scroll_t *sc, int offset)
{
    return nv_scroll_scroll_to(sc, offset);
}

int nv_scroll_scroll_by(nv_scroll_t *sc, int delta)
{
    if (!sc) return 0;
    int old_vis = sc->offset + sc->overscroll;
    (void)nv_scroll_cancel_motion(sc);
    long long target = (long long)sc->offset + (long long)delta;
    int lo = sc->cfg.min_offset;
    int hi = max_offset_norm(sc);
    if (target < lo) target = lo;
    if (target > hi) target = hi;
    sc->offset = (int)target;
    sc->frac_q8 = 0;
    sc->overscroll = 0;
    sc->raw_overscroll = 0;
    return old_vis != sc->offset;
}

int nv_scroll_offset(const nv_scroll_t *sc) { return sc ? sc->offset : 0; }
int nv_scroll_visual_offset(const nv_scroll_t *sc)
{
    return sc ? sc->offset + sc->overscroll : 0;
}
int nv_scroll_overscroll(const nv_scroll_t *sc)
{
    return sc ? sc->overscroll : 0;
}
int nv_scroll_velocity(const nv_scroll_t *sc) { return sc ? sc->velocity : 0; }
int nv_scroll_state(const nv_scroll_t *sc)
{
    return sc ? sc->state : NV_SCROLL_STATE_IDLE;
}
int nv_scroll_axis_locked(const nv_scroll_t *sc)
{
    return sc ? sc->axis_locked : 0;
}
int nv_scroll_is_touching(const nv_scroll_t *sc)
{
    return sc ? sc->touch_active : 0;
}
int nv_scroll_is_dragging(const nv_scroll_t *sc)
{
    return sc && sc->state == NV_SCROLL_STATE_DRAGGING;
}
int nv_scroll_is_scrolling(const nv_scroll_t *sc)
{
    if (!sc) return 0;
    return sc->state == NV_SCROLL_STATE_DRAGGING ||
           sc->state == NV_SCROLL_STATE_FLING ||
           sc->state == NV_SCROLL_STATE_BOUNCE;
}
int nv_scroll_is_animating(const nv_scroll_t *sc)
{
    if (!sc) return 0;
    return sc->state == NV_SCROLL_STATE_FLING ||
           sc->state == NV_SCROLL_STATE_BOUNCE;
}
int nv_scroll_work_allowed(const nv_scroll_t *sc)
{
    return !sc || !nv_scroll_is_scrolling(sc);
}
int nv_scroll_touch_rejected(const nv_scroll_t *sc)
{
    return sc ? sc->rejected : 0;
}
int nv_scroll_max_offset(const nv_scroll_t *sc)
{
    return sc ? max_offset_norm(sc) : 0;
}

void nv_scroll_anchor_save(nv_scroll_t *sc, int anchor_content_pos)
{
    if (!sc) return;
    sc->anchor_screen = (int64_t)anchor_content_pos -
                        (int64_t)(sc->offset + sc->overscroll);
    sc->anchor_valid = 1;
}

int nv_scroll_reflow(nv_scroll_t *sc, int viewport, int content,
                     int new_anchor_content_pos)
{
    if (!sc) return 0;
    int had_anchor = sc->anchor_valid;
    int64_t screen = sc->anchor_screen;
    if (viewport < 0) viewport = 0;
    if (content < 0) content = 0;
    sc->cfg.viewport = viewport;
    sc->cfg.content = content;
    sc->cfg.max_offset = sc->cfg.min_offset +
        (content > viewport ? content - viewport : 0);
    if (had_anchor) {
        int64_t target = (int64_t)new_anchor_content_pos - screen;
        sc->offset = clamp_i((int)target, sc->cfg.min_offset,
                             sc->cfg.max_offset);
    } else {
        sc->offset = clamp_i(sc->offset, sc->cfg.min_offset,
                             sc->cfg.max_offset);
    }
    sc->frac_q8 = 0;
    sc->overscroll = 0;
    sc->raw_overscroll = 0;
    sc->velocity = 0;
    sc->bounce_elapsed_ms = 0;
    if (sc->state == NV_SCROLL_STATE_FLING ||
        sc->state == NV_SCROLL_STATE_BOUNCE)
        sc->state = NV_SCROLL_STATE_IDLE;
    sc->anchor_valid = 0;
    return sc->offset;
}

int nv_scroll_resize(nv_scroll_t *sc, int viewport, int content)
{
    if (!sc) return 0;
    if (viewport < 0) viewport = 0;
    if (content < 0) content = 0;
    sc->cfg.viewport = viewport;
    sc->cfg.content = content;
    sc->cfg.max_offset = sc->cfg.min_offset +
        (content > viewport ? content - viewport : 0);
    sc->offset = clamp_i(sc->offset, sc->cfg.min_offset, sc->cfg.max_offset);
    sc->frac_q8 = 0;
    sc->overscroll = 0;
    sc->raw_overscroll = 0;
    sc->velocity = 0;
    sc->bounce_elapsed_ms = 0;
    if (sc->state == NV_SCROLL_STATE_FLING ||
        sc->state == NV_SCROLL_STATE_BOUNCE)
        sc->state = NV_SCROLL_STATE_IDLE;
    return sc->offset;
}

int nv_scroll_visible_range_uniform(const nv_scroll_t *sc, int item_extent,
                                    int spacing, int count, int overscan,
                                    int *first, int *last)
{
    int f = 0, l = 0;
    if (!sc || count <= 0 || item_extent <= 0) {
        if (first) *first = 0;
        if (last) *last = 0;
        return 0;
    }
    int pitch = item_extent + spacing;
    if (pitch <= 0) pitch = item_extent;
    int vp = sc->cfg.viewport > 0 ? sc->cfg.viewport : 0;
    if (vp <= 0) {
        if (first) *first = 0;
        if (last) *last = 0;
        return 0;
    }
    long long view = (long long)sc->offset + sc->overscroll;
    long long top = view - (overscan > 0 ? overscan : 0);
    long long bottom = view + vp + (overscan > 0 ? overscan : 0);
    long long content = sc->cfg.content > 0 ? sc->cfg.content : 0;
    if (top < 0) top = 0;
    if (bottom > content && content > 0) bottom = content;
    if (bottom <= top) {
        if (first) *first = 0;
        if (last) *last = 0;
        return 0;
    }
    f = (int)(top / pitch);
    if (f < 0) f = 0;
    if (f > count) f = count;
    while (f > 0 && (long long)(f - 1) * pitch + item_extent > top) f--;
    while (f < count && (long long)f * pitch + item_extent <= top) f++;
    l = f;
    while (l < count && (long long)l * pitch < bottom) l++;
    if (l < f) l = f;
    if (first) *first = f;
    if (last) *last = l;
    return l - f;
}

int nv_scroll_visible_range_var(const nv_scroll_t *sc,
                                const int *item_extents, int count,
                                int spacing, int overscan, int *first,
                                int *last)
{
    if (first) *first = 0;
    if (last) *last = 0;
    if (!sc || !item_extents || count <= 0) return 0;
    int vp = sc->cfg.viewport > 0 ? sc->cfg.viewport : 0;
    if (vp <= 0) return 0;
    long long view = (long long)sc->offset + sc->overscroll;
    long long top = view - (overscan > 0 ? overscan : 0);
    long long bottom = view + vp + (overscan > 0 ? overscan : 0);
    long long y = 0;
    int f = -1, l = -1;
    for (int i = 0; i < count; i++) {
        int h = item_extents[i];
        if (h < 0) h = 0;
        long long end = y + h;
        if (end > top && y < bottom) {
            if (f < 0) f = i;
            l = i + 1;
        }
        y = end + spacing;
        if (y >= bottom && f >= 0) break;
    }
    if (f < 0) {
        f = count;
        l = count;
    }
    if (first) *first = f;
    if (last) *last = l;
    return l - f;
}

int nv_scroll_recycled_slot(int index, int pool_capacity)
{
    if (pool_capacity <= 0) return -1;
    if (index < 0) index = 0;
    return index % pool_capacity;
}

void nv_scroll_pacer_init(nv_scroll_pacer_t *p, int refresh_hz, int64_t now_us)
{
    if (!p) return;
    if (refresh_hz < 30) refresh_hz = 60;
    if (refresh_hz > 240) refresh_hz = 240;
    p->refresh_hz = refresh_hz;
    p->next_us = now_us + 1000000 / refresh_hz;
}

int nv_scroll_pacer_wait_us(const nv_scroll_pacer_t *p, int64_t now_us)
{
    if (!p || p->refresh_hz <= 0) return 0;
    int64_t d = p->next_us - now_us;
    if (d <= 0) return 0;
    if (d > 1000000) d = 1000000;
    return (int)d;
}

void nv_scroll_pacer_advance(nv_scroll_pacer_t *p, int64_t now_us)
{
    if (!p || p->refresh_hz <= 0) return;
    int64_t interval = 1000000 / p->refresh_hz;
    if (interval < 1) interval = 1;
    p->next_us += interval;
    while (p->next_us <= now_us)
        p->next_us += interval;
}
