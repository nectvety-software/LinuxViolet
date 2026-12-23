/* NovaLinux Home Indicator (see nova-home-indicator.h). */
#include "nova-home-indicator.h"

#include <math.h>
#include <string.h>

void nv_hi_config_default(nv_hi_config_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->enabled = 1;
    cfg->bar_width_dp = NV_HI_BAR_WIDTH_DP;
    cfg->bar_height_dp = NV_HI_BAR_HEIGHT_DP;
    cfg->bar_bottom_dp = NV_HI_BAR_BOTTOM_DP;
    cfg->safe_bottom_dp = NV_HI_SAFE_BOTTOM_DP;
    cfg->gesture_inset_dp = NV_HI_GESTURE_INSET_DP;
    cfg->touch_slop_dp = NV_HI_TOUCH_SLOP_DP;
    cfg->commit_dp = NV_HI_COMMIT_DP;
    cfg->horizontal_slop_dp = NV_HI_HORIZONTAL_SLOP_DP;
    cfg->hold_ms = NV_HI_HOLD_MS;
    cfg->hold_slop_dp = NV_HI_HOLD_SLOP_DP;
}

static int screen_unit(int w, int h)
{
    int m = w < h ? w : h;
    int u = m / 360;
    return u > 0 ? u : 1;
}

int nv_hi_scale_dp(int dp, int w, int h)
{
    return dp * screen_unit(w, h);
}

void nv_hi_metrics(const nv_hi_config_t *cfg, int w, int h, nv_hi_metrics_t *m)
{
    if (!m) return;
    memset(m, 0, sizeof(*m));
    if (!cfg || w <= 0 || h <= 0) return;
    int u = screen_unit(w, h);
    m->w = w;
    m->h = h;
    m->unit = u;

    int bw = cfg->bar_width_dp * u;
    int bh = cfg->bar_height_dp * u;
    if (bw < bh * 2) bw = bh * 2;
    if (bh < 1) bh = 1;
    if (bw > w - 2 * u) bw = w - 2 * u;
    if (bw < 1) bw = 1;
    int bx = (w - bw) / 2;
    int by = h - cfg->bar_bottom_dp * u - bh;
    if (by < 0) by = 0;
    m->bar_x = bx;
    m->bar_y = by;
    m->bar_w = bw;
    m->bar_h = bh;
    m->bar_r = bh / 2;

    m->safe_bottom = cfg->safe_bottom_dp * u;
    if (m->safe_bottom > h) m->safe_bottom = h;
    m->content_bottom = h - m->safe_bottom;

    m->gesture_inset = cfg->gesture_inset_px > 0
                           ? cfg->gesture_inset_px
                           : cfg->gesture_inset_dp * u;
    if (m->gesture_inset > h / 4) m->gesture_inset = h / 4;
    if (m->gesture_inset < 0) m->gesture_inset = 0;
    m->gesture_top = h - m->gesture_inset;

    m->touch_slop = cfg->touch_slop_px > 0
                        ? cfg->touch_slop_px
                        : cfg->touch_slop_dp * u;
    m->commit = cfg->commit_px > 0 ? cfg->commit_px : cfg->commit_dp * u;
    if (m->commit > h / 2) m->commit = h / 2;
    if (m->commit < 1) m->commit = 1;
    m->horizontal_slop = cfg->horizontal_slop_px > 0
                             ? cfg->horizontal_slop_px
                             : cfg->horizontal_slop_dp * u;
    if (m->horizontal_slop > w / 2) m->horizontal_slop = w / 2;
    if (m->horizontal_slop < 1) m->horizontal_slop = 1;
    m->hold_slop = cfg->hold_slop_dp * u;
    if (m->hold_slop < 1) m->hold_slop = 1;
}

int nv_hi_safe_bottom_px(const nv_hi_config_t *cfg, int w, int h)
{
    nv_hi_metrics_t m;
    nv_hi_metrics(cfg, w, h, &m);
    return m.safe_bottom;
}

int nv_hi_content_bottom(const nv_hi_config_t *cfg, int w, int h)
{
    nv_hi_metrics_t m;
    nv_hi_metrics(cfg, w, h, &m);
    return m.content_bottom;
}

int nv_hi_gesture_inset_px(const nv_hi_config_t *cfg, int w, int h)
{
    nv_hi_metrics_t m;
    nv_hi_metrics(cfg, w, h, &m);
    return m.gesture_inset;
}

int nv_hi_default_safe_bottom(int w, int h)
{
    nv_hi_config_t c;
    nv_hi_config_default(&c);
    return nv_hi_safe_bottom_px(&c, w, h);
}

int nv_hi_default_content_bottom(int w, int h)
{
    nv_hi_config_t c;
    nv_hi_config_default(&c);
    return nv_hi_content_bottom(&c, w, h);
}

int nv_hi_default_gesture_inset(int w, int h)
{
    nv_hi_config_t c;
    nv_hi_config_default(&c);
    return nv_hi_gesture_inset_px(&c, w, h);
}

int nv_hi_in_gesture_zone(const nv_hi_config_t *cfg, int x, int y, int w, int h)
{
    nv_hi_metrics_t m;
    nv_hi_metrics(cfg, w, h, &m);
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    return y >= m.gesture_top;
}

int nv_hi_in_bar_rect(const nv_hi_config_t *cfg, int x, int y, int w, int h)
{
    nv_hi_metrics_t m;
    nv_hi_metrics(cfg, w, h, &m);
    return x >= m.bar_x && x < m.bar_x + m.bar_w &&
           y >= m.bar_y && y < m.bar_y + m.bar_h;
}

/* ---------- visual overlay ---------- */

typedef struct {
    int x, y, w, h, r;
    uint32_t rgb;
    int alpha;
} pill_t;

static float clamp01(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

/* Capsule signed-distance coverage at pixel center (px,py). */
static float pill_coverage(const pill_t *p, int px, int py)
{
    float cx0 = p->x + p->r;
    float cx1 = p->x + p->w - p->r;
    if (cx1 < cx0) cx1 = cx0;
    float x = px + 0.5f;
    float y = py + 0.5f;
    float cy = p->y + p->h * 0.5f;
    float qx = x < cx0 ? cx0 : (x > cx1 ? cx1 : x);
    float dx = x - qx, dy = y - cy;
    float d = sqrtf(dx * dx + dy * dy) - (float)p->h * 0.5f;
    return clamp01(0.5f - d);
}

static int luminance_px(uint32_t rgb)
{
    int r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return (299 * r + 587 * g + 114 * b) / 1000;
}

static int pick_pill_color(const pill_t *p, int w, int h,
                           const uint32_t *px, int stride_px,
                           const uint16_t *px16, int *alpha_out)
{
    (void)h;
    int samples = 0;
    long sum = 0;
    /* Sample a band directly above the bar so a previous frame's pill cannot
     * skew the contrast decision. */
    int sy = p->y - 6;
    if (sy < 0) sy = 0;
    int sx0 = p->x - p->r * 2;
    int sx1 = p->x + p->w + p->r * 2;
    if (sx0 < 0) sx0 = 0;
    if (sx1 > w) sx1 = w;
    int step = p->h > 4 ? p->h / 2 : 2;
    if (step < 1) step = 1;
    for (int x = sx0; x < sx1; x += step) {
        int l;
        if (px) l = luminance_px(px[(size_t)sy * stride_px + x]);
        else {
            uint16_t v = px16[(size_t)sy * stride_px + x];
            uint32_t rgb = ((uint32_t)((v >> 11) & 0x1f) << 19) |
                           ((uint32_t)((v >> 5) & 0x3f) << 10) |
                           ((uint32_t)(v & 0x1f) << 3);
            l = luminance_px(rgb);
        }
        sum += l;
        samples++;
    }
    int avg = samples ? (int)(sum / samples) : 0;
    if (avg > 145) {
        *alpha_out = 190;
        return 0x111318;   /* dark pill on light content */
    }
    *alpha_out = 205;
    return 0xF4F6FA;       /* light pill on dark content */
}

int nv_hi_draw_xrgb(uint32_t *pixels, int w, int h, int stride_px,
                    const nv_hi_config_t *cfg, int auto_contrast)
{
    if (!pixels || !cfg || !cfg->enabled || w <= 0 || h <= 0 ||
        stride_px < w)
        return -1;
    nv_hi_metrics_t m;
    nv_hi_metrics(cfg, w, h, &m);
    if (m.bar_w <= 0 || m.bar_h <= 0 || m.bar_y >= h) return -1;
    pill_t p = { m.bar_x, m.bar_y, m.bar_w, m.bar_h, m.bar_r, 0, 205 };
    if (auto_contrast)
        p.rgb = (uint32_t)pick_pill_color(&p, w, h, pixels, stride_px,
                                          NULL, &p.alpha);
    else
        p.rgb = 0xF4F6FA;
    int y0 = p.y, y1 = p.y + p.h;
    int x0 = p.x, x1 = p.x + p.w;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;
    if (y1 > h) y1 = h;
    if (x1 > w) x1 = w;
    int sr = (p.rgb >> 16) & 0xFF;
    int sg = (p.rgb >> 8) & 0xFF;
    int sb = p.rgb & 0xFF;
    for (int y = y0; y < y1; y++) {
        uint32_t *row = pixels + (size_t)y * stride_px;
        for (int x = x0; x < x1; x++) {
            float cov = pill_coverage(&p, x, y);
            if (cov <= 0.0f) continue;
            int a = (int)(cov * p.alpha + 0.5f);
            if (a <= 0) continue;
            uint32_t dst = row[x] & 0xFFFFFFu;
            int dr = (dst >> 16) & 0xFF;
            int dg = (dst >> 8) & 0xFF;
            int db = dst & 0xFF;
            int r = dr + (sr - dr) * a / 255;
            int g = dg + (sg - dg) * a / 255;
            int b = db + (sb - db) * a / 255;
            row[x] = 0xFF000000u | ((uint32_t)r << 16) |
                     ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
    return 0;
}

int nv_hi_draw_rgb565(uint16_t *pixels, int w, int h, int stride_px,
                      const nv_hi_config_t *cfg, int auto_contrast)
{
    if (!pixels || !cfg || !cfg->enabled || w <= 0 || h <= 0 ||
        stride_px < w)
        return -1;
    nv_hi_metrics_t m;
    nv_hi_metrics(cfg, w, h, &m);
    if (m.bar_w <= 0 || m.bar_h <= 0 || m.bar_y >= h) return -1;
    pill_t p = { m.bar_x, m.bar_y, m.bar_w, m.bar_h, m.bar_r, 0, 205 };
    if (auto_contrast)
        p.rgb = (uint32_t)pick_pill_color(&p, w, h, NULL, stride_px,
                                          pixels, &p.alpha);
    else
        p.rgb = 0xF4F6FA;
    int y0 = p.y, y1 = p.y + p.h;
    int x0 = p.x, x1 = p.x + p.w;
    if (y0 < 0) y0 = 0;
    if (x0 < 0) x0 = 0;
    if (y1 > h) y1 = h;
    if (x1 > w) x1 = w;
    int sr = (p.rgb >> 16) & 0xFF;
    int sg = (p.rgb >> 8) & 0xFF;
    int sb = p.rgb & 0xFF;
    for (int y = y0; y < y1; y++) {
        uint16_t *row = pixels + (size_t)y * stride_px;
        for (int x = x0; x < x1; x++) {
            float cov = pill_coverage(&p, x, y);
            if (cov <= 0.0f) continue;
            int a = (int)(cov * p.alpha + 0.5f);
            if (a <= 0) continue;
            uint16_t v = row[x];
            int dr = ((v >> 11) & 0x1F) << 3;
            int dg = ((v >> 5) & 0x3F) << 2;
            int db = (v & 0x1F) << 3;
            int r = dr + (sr - dr) * a / 255;
            int g = dg + (sg - dg) * a / 255;
            int b = db + (sb - db) * a / 255;
            row[x] = (uint16_t)((((r >> 3) & 0x1F) << 11) |
                                (((g >> 2) & 0x3F) << 5) |
                                ((b >> 3) & 0x1F));
        }
    }
    return 0;
}

int nv_hi_draw_fb(void *mem, int w, int h, int stride_bytes, int rgb565,
                  const nv_hi_config_t *cfg)
{
    if (!mem || stride_bytes <= 0) return -1;
    if (rgb565) {
        int stride_px = stride_bytes / 2;
        return nv_hi_draw_rgb565((uint16_t *)mem, w, h, stride_px, cfg, 1);
    }
    int stride_px = stride_bytes / 4;
    return nv_hi_draw_xrgb((uint32_t *)mem, w, h, stride_px, cfg, 1);
}

/* ---------- input arbitration ---------- */

void nv_hi_gesture_init(nv_hi_gesture_t *g, const nv_hi_config_t *cfg)
{
    if (!g) return;
    memset(g, 0, sizeof(*g));
    if (cfg) g->cfg = *cfg;
    else nv_hi_config_default(&g->cfg);
    g->state = NV_HI_STATE_IDLE;
}

/* Reset per-touch state while preserving the configured metrics/overrides. */
static void reset_touch(nv_hi_gesture_t *g)
{
    nv_hi_config_t cfg = g->cfg;
    memset(g, 0, sizeof(*g));
    g->cfg = cfg;
    g->state = NV_HI_STATE_IDLE;
}

int nv_hi_touch_down(nv_hi_gesture_t *g, int x, int y, long long t_ms,
                     int w, int h)
{
    if (!g) return NV_HI_CLAIM_NONE;
    reset_touch(g);
    if (!g->cfg.enabled || w <= 0 || h <= 0)
        return NV_HI_CLAIM_NONE;
    g->w = w;
    g->h = h;
    if (!nv_hi_in_gesture_zone(&g->cfg, x, y, w, h))
        return NV_HI_CLAIM_APP;
    g->active = 1;
    g->state = NV_HI_STATE_DOWN;
    g->sx = g->cx = g->last_mx = x;
    g->sy = g->cy = g->last_my = y;
    g->t0 = g->tlast = g->last_move_ms = t_ms;
    return NV_HI_CLAIM_SYSTEM;
}

static void refresh_state(nv_hi_gesture_t *g, int x, int y, long long t_ms)
{
    nv_hi_metrics_t m;
    nv_hi_metrics(&g->cfg, g->w, g->h, &m);
    g->cx = x;
    g->cy = y;
    g->tlast = t_ms;
    int dx = x - g->sx;
    int dy = y - g->sy;          /* positive downward */
    int up = -dy;                /* positive upward */
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;

    int mdx = x - g->last_mx, mdy = y - g->last_my;
    if (mdx < 0) mdx = -mdx;
    if (mdy < 0) mdy = -mdy;
    if (mdx + mdy >= m.hold_slop) {
        g->last_mx = x;
        g->last_my = y;
        g->last_move_ms = t_ms;
    } else if (mdx || mdy) {
        /* tiny jitter still updates position for progress/hold slop */
    }

    if (g->axis == 0) {
        if (adx < m.touch_slop && ady < m.touch_slop)
            return;
        if (up > 0 && ady >= adx) {
            g->axis = 1;
            g->claimed = 1;
            g->state = NV_HI_STATE_VERTICAL;
        } else if (adx > ady) {
            g->axis = 2;
            g->claimed = 1;
            g->state = NV_HI_STATE_HORIZONTAL;
            g->horizontal_dir = dx < 0 ? -1 : 1;
        } else {
            /* downward swipe in the bottom inset: system candidate that
             * cannot complete a vertical Home/Recents gesture */
            g->axis = 1;
            g->claimed = 1;
            g->state = NV_HI_STATE_VERTICAL;
        }
    }

    if (g->axis == 1) {
        if (up >= m.commit && ady >= adx) {
            if (!g->crossed) {
                g->crossed = 1;
                g->cross_ms = t_ms;
                g->cross_x = x;
                g->cross_y = y;
            }
        }
        int p = m.commit > 0 ? (up * 100 / m.commit) : 0;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        g->progress = p;
        if (g->crossed && !g->hold_fired && t_ms - g->last_move_ms <
                             g->cfg.hold_ms)
            g->state = NV_HI_STATE_VERTICAL;
    } else if (g->axis == 2) {
        int p = m.horizontal_slop > 0 ? (adx * 100 / m.horizontal_slop) : 0;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        g->progress = p;
        if (adx >= m.horizontal_slop)
            g->horizontal_dir = dx < 0 ? -1 : 1;
    }
}

int nv_hi_touch_move(nv_hi_gesture_t *g, int x, int y, long long t_ms)
{
    if (!g || !g->active) return 0;
    g->hist[g->hist_i].x = x;
    g->hist[g->hist_i].y = y;
    g->hist[g->hist_i].t = t_ms;
    g->hist_i = (g->hist_i + 1) % NV_HI_HIST;
    if (g->hist_n < NV_HI_HIST) g->hist_n++;
    refresh_state(g, x, y, t_ms);
    return g->claimed ? 1 : 0;
}

/* Every sample of the last hold_ms must fit in a small box: that is a
 * resting finger.  A stale anchor used to accumulate sub-slop jitter until
 * it looked like a move and reset the hold clock, turning Recents into Home
 * on this panel; the window makes the decision from the real path. */
static int hist_settled(const nv_hi_gesture_t *g, long long t_ms)
{
    nv_hi_metrics_t m;
    nv_hi_metrics(&g->cfg, g->w, g->h, &m);
    int minx = 0, maxx = 0, miny = 0, maxy = 0, n = 0;
    for (int k = 0; k < g->hist_n; k++) {
        int idx = (g->hist_i - 1 - k + 2 * NV_HI_HIST) % NV_HI_HIST;
        const nv_hi_sample_t *s = &g->hist[idx];
        if (t_ms - s->t > g->cfg.hold_ms) break;
        if (!n) {
            minx = maxx = s->x;
            miny = maxy = s->y;
        } else {
            if (s->x < minx) minx = s->x;
            if (s->x > maxx) maxx = s->x;
            if (s->y < miny) miny = s->y;
            if (s->y > maxy) maxy = s->y;
        }
        n++;
    }
    return n > 1 && (maxx - minx) + (maxy - miny) <= 3 * m.hold_slop;
}

/* A held finger still jitters by a few dozen pixels on this panel, which used
 * to reset the hold clock and turn Recent Apps back into Home.  A hold now
 * also counts when the whole sample window fits in a small box, wherever the
 * finger is: a slow continuous drag keeps leaving that box and still ends as
 * Home. */
static int hold_settled(const nv_hi_gesture_t *g, long long t_ms)
{
    if (!g->crossed) return 0;
    if (t_ms - g->last_move_ms >= g->cfg.hold_ms) return 1;
    if (t_ms - g->cross_ms < g->cfg.hold_ms) return 0;
    return hist_settled(g, t_ms);
}

int nv_hi_peek(nv_hi_gesture_t *g, long long t_ms)
{
    if (!g || !g->active) return NV_HI_ACTION_NONE;
    if (g->axis == 1 && g->crossed && !g->hold_fired &&
        hold_settled(g, t_ms)) {
        g->hold_fired = 1;
        g->state = NV_HI_STATE_HOLD;
        return NV_HI_ACTION_RECENTS;
    }
    return NV_HI_ACTION_NONE;
}

int nv_hi_holding(const nv_hi_gesture_t *g, long long t_ms)
{
    if (!g || !g->active) return 0;
    return g->axis == 1 && hold_settled(g, t_ms);
}

int nv_hi_touch_up(nv_hi_gesture_t *g, int x, int y, long long t_ms)
{
    if (!g || !g->active) return NV_HI_ACTION_NONE;
    /* Judge the hold on the samples seen while the finger was down: the
     * release sample can jump (some panels report a zeroed position), which
     * used to reset the hold clock and turn Recent Apps into Home. */
    int was_crossed = g->crossed;
    int crossed_x = g->cross_x, crossed_y = g->cross_y;
    long long crossed_ms = g->cross_ms;
    long long last_move_ms = g->last_move_ms;
    int hold_fired = g->hold_fired;
    int pre_x = g->cx, pre_y = g->cy;
    refresh_state(g, x, y, t_ms);
    g->crossed = was_crossed;
    g->cross_x = crossed_x;
    g->cross_y = crossed_y;
    g->cross_ms = crossed_ms;
    if (last_move_ms < g->last_move_ms) g->last_move_ms = last_move_ms;
    g->hold_fired = hold_fired;
    nv_hi_metrics_t m;
    nv_hi_metrics(&g->cfg, g->w, g->h, &m);
    int action = NV_HI_ACTION_CANCEL;
    int dx = x - g->sx;
    int dy = y - g->sy;
    int jx = x - pre_x, jy = y - pre_y;
    if (jx < 0) jx = -jx;
    if (jy < 0) jy = -jy;
    /* A release sample that jumps further than the commit distance from the
     * last real sample is driver noise, not the finger: judge the gesture
     * where the finger actually was. */
    if (jx + jy > m.commit) {
        dx = pre_x - g->sx;
        dy = pre_y - g->sy;
    }
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    if (g->axis == 1) {
        int up = -dy;
        if (g->crossed && up >= m.commit && ady >= adx) {
            if (g->hold_fired || hold_settled(g, t_ms))
                action = NV_HI_ACTION_RECENTS;
            else
                action = NV_HI_ACTION_HOME;
        }
    } else if (g->axis == 2) {
        if (adx >= m.horizontal_slop && adx > ady) {
            action = dx < 0 ? NV_HI_ACTION_NEXT_APP
                            : NV_HI_ACTION_PREV_APP;
        }
    }
    g->active = 0;
    g->claimed = 0;
    if (action == NV_HI_ACTION_CANCEL)
        g->state = NV_HI_STATE_IDLE;
    else
        g->state = NV_HI_STATE_IDLE;
    return action;
}

void nv_hi_cancel(nv_hi_gesture_t *g)
{
    if (!g) return;
    g->active = 0;
    g->claimed = 0;
    g->state = NV_HI_STATE_IDLE;
}

int nv_hi_claimed(const nv_hi_gesture_t *g)
{
    return g && g->claimed;
}

int nv_hi_blocks_content(const nv_hi_gesture_t *g)
{
    return g && g->active && g->claimed;
}

int nv_hi_axis(const nv_hi_gesture_t *g)
{
    return g ? g->axis : 0;
}

int nv_hi_progress(const nv_hi_gesture_t *g)
{
    return g ? g->progress : 0;
}

int nv_hi_state(const nv_hi_gesture_t *g)
{
    return g ? g->state : NV_HI_STATE_IDLE;
}

int nv_hi_is_active(const nv_hi_gesture_t *g)
{
    return g && g->active;
}

int nv_hi_crossed(const nv_hi_gesture_t *g)
{
    return g && g->crossed;
}

int nv_hi_action_is_app_switch(int action)
{
    return action == NV_HI_ACTION_PREV_APP || action == NV_HI_ACTION_NEXT_APP;
}
