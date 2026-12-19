/* VQE shell visual feedback adapter (see feedback_vq.h). */
#include "shell_vq.h"
#include "feedback_vq.h"
#include "qeaf_visual_feedback.h"

#include <string.h>
#include <time.h>

#define VQ_FB_SLOTS 4
#define VQ_FB_HOLD_MS 70u   /* simulated press before release */

typedef struct {
    int active;
    int view;
    uint32_t base_rgb;   /* 0xRRGGBB actual surface colour */
    uint32_t ink_rgb;    /* 0xRRGGBB ripple/highlight colour */
    qeaf_vf_touch_t touch;
    uint32_t release_at;
};

static struct {
    int active;
    uint32_t x, y, w, h;
    int view;
    qeaf_vf_touch_t touch;
    uint32_t release_at;
    uint32_t base_rgb;
    uint32_t ink_rgb;
} s_fx[VQ_FB_SLOTS];

static uint32_t *s_frame;
static int s_fw, s_fh;

static uint32_t rgb565_to_rgb(uint16_t c)
{
    uint32_t r = (c >> 11) & 31u;
    uint32_t g = (c >> 5) & 63u;
    uint32_t b = c & 31u;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return (r << 16) | (g << 8) | b;
}

static uint16_t rgb_to_565(uint32_t c)
{
    uint32_t r = (c >> 16) & 255u;
    uint32_t g = (c >> 8) & 255u;
    uint32_t b = c & 255u;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static uint32_t vqe_rgb(vqe_color_t c)
{
    return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | (uint32_t)c.b;
}

static int luma(uint32_t rgb)
{
    int r = (int)((rgb >> 16) & 255u);
    int g = (int)((rgb >> 8) & 255u);
    int b = (int)(rgb & 255u);
    return (r * 299 + g * 587 + b * 114) / 1000;
}

static int pixel_from_frame(int x, int y, uint32_t *rgb)
{
    if(!s_frame || x < 0 || y < 0 || x >= s_fw || y >= s_fh) return 0;
    uint32_t p = s_frame[(size_t)y * (size_t)s_fw + (size_t)x];
    *rgb = p & 0xFFFFFFu;
    return 1;
}

/* Find the visible surface colour/radius under the clicked hit node. */
static void pick_surface(struct vqe_node *node, int x, int y, uint32_t *base,
                         int *radius)
{
    int w = node ? node->w : 1;
    int h = node ? node->h : 1;
    if(node && node->style.bg_opa >= 32) {
        *base = vqe_rgb(node->style.bg);
        *radius = node->style.radius;
        return;
    }

    /* A fill child/image inside the hit node (button fill, app icon). */
    for(struct vqe_node *c = node ? node->first : NULL; c; c = c->next) {
        if(c->flags & VQE_FLAG_HIDDEN) continue;
        if(c->w <= 0 || c->h <= 0) continue;
        if(c->style.bg_opa >= 32 || c->kind == VQE_NODE_IMAGE) {
            if(c->style.bg_opa >= 32) {
                *base = vqe_rgb(c->style.bg);
                *radius = c->style.radius;
            } else if(!pixel_from_frame(x, y, base)) {
                const shell_pal_t *P = pal();
                *base = vqe_rgb(P->card);
            }
            if(c->kind == VQE_NODE_IMAGE && *radius <= 0) {
                int m = c->w < c->h ? c->w : c->h;
                *radius = m * 22 / 100;
            }
            if(*radius <= 0 && node) *radius = node->style.radius;
            return;
        }
    }

    /* Sibling fill covering the hit row (e.g. Settings list row inside a
     * card; the card fill was added before the transparent hit node). */
    if(node && node->parent) {
        struct vqe_node *best = NULL;
        long best_area = 0;
        for(struct vqe_node *c = node->parent->first; c; c = c->next) {
            if(c == node || (c->flags & VQE_FLAG_HIDDEN)) continue;
            if(c->style.bg_opa < 32) continue;
            long area = (long)c->w * (long)c->h;
            if(area < (long)w * (long)h / 2) continue;
            if(c->x <= node->x && c->y <= node->y &&
               c->x + c->w >= node->x + node->w &&
               c->y + c->h >= node->y + node->h && area > best_area) {
                best = c;
                best_area = area;
            }
        }
        if(best) {
            *base = vqe_rgb(best->style.bg);
            *radius = best->style.radius;
            return;
        }
    }

    /* Ancestor surface (e.g. dialogs or cards). */
    for(struct vqe_node *p = node ? node->parent : NULL; p; p = p->parent) {
        if(p->style.bg_opa >= 180) {
            *base = vqe_rgb(p->style.bg);
            *radius = node ? node->style.radius : 0;
            return;
        }
    }

    /* Last resort: sample the last rendered frame or use a theme colour. */
    if(!pixel_from_frame(x, y, base)) {
        const shell_pal_t *P = pal();
        *base = vqe_rgb(shell_theme_dark ? P->card_hi : P->card);
    }
    *radius = node ? node->style.radius : 0;
    if(*radius <= 0) {
        int m = w < h ? w : h;
        *radius = m * 16 / 100;
    }
}

uint32_t vq_feedback_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u +
                      (uint64_t)ts.tv_nsec / 1000000u);
}

void vq_feedback_region(int x, int y, int w, int h, int radius,
                        uint32_t base_rgb, int tap_x, int tap_y,
                        uint32_t now_ms, int view_id)
{
    if(w <= 0 || h <= 0) return;
    int lim = w < h ? w : h;
    if(radius < 0) radius = 0;
    if(radius > lim / 2) radius = lim / 2;

    int slot = 0;
    for(int i = 0; i < VQ_FB_SLOTS; i++) {
        if(!s_fx[i].active) { slot = i; break; }
        if(s_fx[i].release_at < s_fx[slot].release_at) slot = i;
    }
    memset(&s_fx[slot], 0, sizeof(s_fx[slot]));
    s_fx[slot].active = 1;
    s_fx[slot].view = view_id;
    s_fx[slot].base_rgb = base_rgb;
    s_fx[slot].ink_rgb = luma(base_rgb) > 145 ? 0x000000u : 0xFFFFFFu;
    qeaf_vf_init(&s_fx[slot].touch.state);
    s_fx[slot].touch.style =
        qeaf_vf_style(x, y, w, h, radius, rgb_to_565(base_rgb),
                      rgb_to_565(base_rgb),
                      rgb_to_565(s_fx[slot].ink_rgb), 0x0000u, 1);
    s_fx[slot].touch.now = now_ms;
    s_fx[slot].touch.active = 1;
    qeaf_vf_down(&s_fx[slot].touch.state, tap_x, tap_y, now_ms);
    s_fx[slot].release_at = now_ms + VQ_FB_HOLD_MS;
}

void vq_feedback_tap(struct vqe_node *node, int x, int y, uint32_t now_ms,
                     int view_id)
{
    if(!node || node->w <= 0 || node->h <= 0) return;
    if(!(node->flags & VQE_FLAG_CLICKABLE) && !node->on_tap) return;

    int scroll = 0;
    for(struct vqe_node *p = node->parent; p; p = p->parent)
        scroll += p->scroll_y;
    int x0 = node->x;
    int y0 = node->y - scroll;
    int w = node->w;
    int h = node->h;

    uint32_t base = 0;
    int radius = 0;
    pick_surface(node, x, y, &base, &radius);
    vq_feedback_region(x0, y0, w, h, radius, base, x, y, now_ms, view_id);
}

void vq_feedback_sync_view(int view_id)
{
    for(int i = 0; i < VQ_FB_SLOTS; i++)
        if(s_fx[i].active && s_fx[i].view != view_id)
            s_fx[i].active = 0;
}

void vq_feedback_cancel_all(void)
{
    for(int i = 0; i < VQ_FB_SLOTS; i++)
        s_fx[i].active = 0;
}

int vq_feedback_active(uint32_t now_ms)
{
    for(int i = 0; i < VQ_FB_SLOTS; i++) {
        if(!s_fx[i].active) continue;
        if(s_fx[i].touch.state.down) return 1;
        if(qeaf_vf_animating(&s_fx[i].touch.state, now_ms)) return 1;
    }
    return 0;
}

static uint32_t blend_px(uint32_t dst, uint32_t ink, int alpha)
{
    if(alpha <= 0) return dst;
    if(alpha >= 255) return (dst & 0xFF000000u) | ink;
    int dr = (int)((dst >> 16) & 255u), dg = (int)((dst >> 8) & 255u),
        db = (int)(dst & 255u);
    int ir = (int)((ink >> 16) & 255u), ig = (int)((ink >> 8) & 255u),
        ib = (int)(ink & 255u);
    int r = (dr * (255 - alpha) + ir * alpha) / 255;
    int g = (dg * (255 - alpha) + ig * alpha) / 255;
    int b = (db * (255 - alpha) + ib * alpha) / 255;
    return (dst & 0xFF000000u) | ((uint32_t)r << 16) | ((uint32_t)g << 8) |
           (uint32_t)b;
}

static void blend_rect_rounded(uint32_t *fb, int fw, int fh, int x, int y,
                               int w, int h, int radius, uint32_t ink,
                               int alpha)
{
    if(alpha <= 0 || w <= 0 || h <= 0) return;
    int py0 = y < 0 ? 0 : y;
    int py1 = y + h > fh ? fh : y + h;
    for(int py = py0; py < py1; py++) {
        int left = 0, right = 0;
        if(qeaf_rounded_rect_row(x, y, w, h, radius, py, &left, &right) != 0)
            continue;
        if(left < 0) left = 0;
        if(right > fw) right = fw;
        if(left >= right) continue;
        uint32_t *row = fb + (size_t)py * (size_t)fw;
        for(int px = left; px < right; px++)
            row[px] = blend_px(row[px], ink, alpha);
    }
}

/* Ripple circle clipped to the rounded button rect. */
static void blend_ripple(uint32_t *fb, int fw, int fh, const qeaf_vf_style_t *s,
                         int cx, int cy, int radius, uint32_t ink, int alpha)
{
    if(alpha <= 0 || radius <= 0) return;
    int64_t r2 = (int64_t)radius * radius;
    int py0 = s->y < 0 ? 0 : s->y;
    int py1 = s->y + s->h > fh ? fh : s->y + s->h;
    for(int py = py0; py < py1; py++) {
        int left = 0, right = 0;
        if(qeaf_rounded_rect_row(s->x, s->y, s->w, s->h, s->radius, py,
                                 &left, &right) != 0) continue;
        int dy = py - cy;
        int64_t inner = r2 - (int64_t)dy * dy;
        if(inner <= 0) continue;
        int half = (int)qeaf_vf_isqrt((uint32_t)inner);
        int xs = cx - half, xe = cx + half;
        if(xs < left) xs = left;
        if(xe > right) xe = right;
        if(xs < 0) xs = 0;
        if(xe > fw) xe = fw;
        if(xs >= xe) continue;
        uint32_t *row = fb + (size_t)py * (size_t)fw;
        for(int px = xs; px < xe; px++)
            row[px] = blend_px(row[px], ink, alpha);
    }
}

static void blend_glow(uint32_t *fb, int fw, int fh, int cx, int cy,
                       int radius, uint32_t ink, int max_alpha)
{
    if(max_alpha <= 0 || radius <= 2) return;
    int64_t r2 = (int64_t)radius * radius;
    int y0 = cy - radius, y1 = cy + radius;
    if(y0 < 0) y0 = 0;
    if(y1 >= fh) y1 = fh - 1;
    for(int py = y0; py <= y1; py++) {
        int dy = py - cy;
        int64_t inner = r2 - (int64_t)dy * dy;
        if(inner <= 0) continue;
        int half = (int)qeaf_vf_isqrt((uint32_t)inner);
        int x0 = cx - half, x1 = cx + half;
        if(x0 < 0) x0 = 0;
        if(x1 >= fw) x1 = fw - 1;
        uint32_t *row = fb + (size_t)py * (size_t)fw;
        for(int px = x0; px <= x1; px++) {
            int dx = px - cx;
            int dist = (int)qeaf_vf_isqrt((uint32_t)(dx * dx + dy * dy));
            if(dist >= radius) continue;
            int a = max_alpha * (radius - dist) / radius;
            row[px] = blend_px(row[px], ink, a);
        }
    }
}

void vq_feedback_paint(uint32_t *pixels, int w, int h, uint32_t now_ms)
{
    if(!pixels || w <= 0 || h <= 0) return;
    s_frame = pixels;
    s_fw = w;
    s_fh = h;

    for(int i = 0; i < VQ_FB_SLOTS; i++) {
        if(!s_fx[i].active) continue;
        qeaf_vf_touch_t *t = &s_fx[i].touch;
        qeaf_vf_state_t *st = &t->state;
        qeaf_vf_style_t *sty = &t->style;
        t->now = now_ms;

        if(st->down && now_ms >= s_fx[i].release_at) {
            qeaf_vf_up(st, s_fx[i].release_at);
            qeaf_vf_toggle(st, s_fx[i].release_at);
        }
        if(!st->down && !qeaf_vf_animating(st, now_ms)) {
            s_fx[i].active = 0;
            continue;
        }

        uint32_t ink = s_fx[i].ink_rgb;
        int light_surface = luma(s_fx[i].base_rgb) > 145;
        int alpha_div = light_surface ? 3 : 2; /* subtle Material wash */

        int ga = qeaf_vf_glow_alpha(st, now_ms) / alpha_div;
        if(ga > 0) {
            int gx = qeaf_vf_glow_x(st, sty);
            int gy = qeaf_vf_glow_y(st, sty);
            int gr = QEAF_VF_GLOW_RADIUS;
            if(gr > sty->w / 2) gr = sty->w / 2;
            if(gr > sty->h / 2) gr = sty->h / 2;
            blend_glow(pixels, w, h, gx, gy, gr, ink, ga);
        }

        uint32_t sp = qeaf_vf_shimmer_progress(st, now_ms);
        if(sp < 256u && sty->w <= SW() * 3 / 4) {
            int band = qeaf_vf_shimmer_x(sty, sp);
            int sa = 56 / alpha_div;
            for(int row = 0; row < sty->h; row++) {
                int py = sty->y + row;
                if(py < 0 || py >= h) continue;
                int left = 0, right = 0;
                if(qeaf_rounded_rect_row(sty->x, sty->y, sty->w, sty->h,
                                         sty->radius, py, &left, &right) != 0)
                    continue;
                int xs = band + row * 2, xe = xs + 26;
                if(xs < left) xs = left;
                if(xe > right) xe = right;
                if(xs < 0) xs = 0;
                if(xe > w) xe = w;
                if(xs >= xe) continue;
                uint32_t *prow = pixels + (size_t)py * (size_t)w;
                for(int px = xs; px < xe; px++)
                    prow[px] = blend_px(prow[px], ink, sa);
            }
        }

        int ha = qeaf_vf_highlight_alpha(st, now_ms) / alpha_div;
        blend_rect_rounded(pixels, w, h, sty->x, sty->y, sty->w, sty->h,
                           sty->radius, ink, ha);

        if(st->ripple_on) {
            int maxr = qeaf_vf_ripple_max_radius(sty, st->touch_x, st->touch_y);
            int rr = qeaf_vf_ripple_radius(st, now_ms, maxr);
            int ra = qeaf_vf_ripple_alpha(st, now_ms) / alpha_div;
            blend_ripple(pixels, w, h, sty, st->touch_x, st->touch_y, rr,
                         ink, ra);
        }

        int rima = qeaf_vf_rim_alpha(st, now_ms) / alpha_div;
        if(rima > 0 && sty->w >= 4 && sty->h >= 4) {
            int r = sty->radius;
            if(r > sty->w / 2) r = sty->w / 2;
            if(r > sty->h / 2) r = sty->h / 2;
            blend_rect_rounded(pixels, w, h, sty->x + r, sty->y,
                               sty->w - 2 * r, 1, 0, ink, rima);
            blend_rect_rounded(pixels, w, h, sty->x + r,
                               sty->y + sty->h - 1, sty->w - 2 * r, 1, 0,
                               ink, rima);
            blend_rect_rounded(pixels, w, h, sty->x, sty->y + r, 1,
                               sty->h - 2 * r, 0, ink, rima);
            blend_rect_rounded(pixels, w, h, sty->x + sty->w - 1,
                               sty->y + r, 1, sty->h - 2 * r, 0, ink, rima);
        }
    }
}
