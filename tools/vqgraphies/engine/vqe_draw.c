/**
 * @file vqe_draw.c
 * @brief Software renderer: rounded rects, borders, shadows, circles, lines,
 *        arcs, text, and the node draw walk.
 */

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "vqe_internal.h"
#include "vqg_gles.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/*============================================================================
 * PIXELS
 *===========================================================================*/

static inline uint32_t pack(vqe_color_t c)
{
    return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | (uint32_t)c.b;
}

static inline uint32_t gpu_color(vqe_color_t c)
{
    return 0xFF000000u | pack(c);
}

static inline void gpu_state(vqe_canvas_t * c)
{
    vqg_gles_set_state(c->clip.x1, c->clip.y1, c->clip.x2, c->clip.y2,
                       c->clip_radius, c->opa);
}

void vqe__put_px(vqe_canvas_t * c, int32_t x, int32_t y,
                 vqe_color_t colour, uint8_t alpha);
static uint8_t round_coverage(int32_t x, int32_t y, vqe_area_t a, int32_t r);

/* ---------- optional draw profiler (debug) ---------- */
/* Slot 12: canvas_fill; 13: canvas_rect (alpha 255); 14: canvas_rect (blend);
 * 15: image blit (mode 2). Times include nested spans. */
static int       s_prof_on;
static int64_t   s_prof_us[16];
static uint64_t  s_prof_n[16];
static int64_t   prof_now(void);

static inline void put_px(vqe_canvas_t * c, int32_t x, int32_t y,
                          vqe_color_t colour, uint8_t alpha)
{
    vqe__put_px(c, x, y, colour, alpha);
}

void vqe__put_px(vqe_canvas_t * c, int32_t x, int32_t y,
                 vqe_color_t colour, uint8_t alpha)
{
    if(alpha == 0) return;
    if(x < c->clip.x1 || x > c->clip.x2 || y < c->clip.y1 || y > c->clip.y2)
        return;
    if(x < 0 || y < 0 || x >= c->w || y >= c->h) return;

    if(c->clip_radius > 0
       && round_coverage(x, y, c->clip, c->clip_radius) == 0)
        return;

    if(alpha == 255 && c->opa == 255) {
        c->fb[(size_t)y * (size_t)c->stride + (size_t)x] = pack(colour);
        return;
    }
    if(c->opa < 255) alpha = (uint8_t)((alpha * c->opa) / 255);
    if(alpha == 0) return;

    uint32_t * p = &c->fb[(size_t)y * (size_t)c->stride + (size_t)x];
    uint32_t dst = *p;

    int32_t a = alpha;
    int32_t dr = (int32_t)((dst >> 16) & 0xFF);
    int32_t dg = (int32_t)((dst >> 8) & 0xFF);
    int32_t db = (int32_t)(dst & 0xFF);

    int32_t r = (colour.r * a + dr * (255 - a)) / 255;
    int32_t g = (colour.g * a + dg * (255 - a)) / 255;
    int32_t b = (colour.b * a + db * (255 - a)) / 255;

    *p = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void vqe__canvas_init(vqe_canvas_t * c, uint32_t * fb, int32_t w, int32_t h)
{
    c->fb = fb;
    c->w = w;
    c->h = h;
    c->stride = w;
    c->clip.x1 = 0;
    c->clip.y1 = 0;
    c->clip.x2 = w - 1;
    c->clip.y2 = h - 1;
    c->clip_radius = 0;
    c->opa = 255;
    c->gpu = 0;
}

void vqe__canvas_set_stride(vqe_canvas_t * c, int32_t stride)
{
    if(c) c->stride = stride >= c->w ? stride : c->w;
}

vqe_area_t vqe__clip_intersect(vqe_area_t a, vqe_area_t b)
{
    vqe_area_t r;
    r.x1 = a.x1 > b.x1 ? a.x1 : b.x1;
    r.y1 = a.y1 > b.y1 ? a.y1 : b.y1;
    r.x2 = a.x2 < b.x2 ? a.x2 : b.x2;
    r.y2 = a.y2 < b.y2 ? a.y2 : b.y2;
    return r;
}

bool vqe__clip_empty(vqe_area_t a)
{
    return a.x2 < a.x1 || a.y2 < a.y1;
}

/*============================================================================
 * SHAPES
 *===========================================================================*/

static uint8_t corner_alpha(int32_t px, int32_t py, int32_t cx, int32_t cy,
                            int32_t r)
{
    float dx = (float)(px + 0.5f) - (float)cx;
    float dy = (float)(py + 0.5f) - (float)cy;
    float d  = sqrtf(dx * dx + dy * dy);
    float outer = (float)r + 0.5f;
    float inner = (float)r - 0.5f;

    if(d >= outer) return 0;
    if(d <= inner) return 255;
    return (uint8_t)((outer - d) * 255.0f);
}

static uint8_t round_coverage(int32_t x, int32_t y, vqe_area_t a, int32_t r)
{
    if(x < a.x1 || x > a.x2 || y < a.y1 || y > a.y2) return 0;

    if(r <= 0) return 255;

    int32_t max_r = (vqe_area_w(a) < vqe_area_h(a) ? vqe_area_w(a)
                                                   : vqe_area_h(a)) / 2;
    if(r > max_r) r = max_r;
    if(r <= 0) return 255;

    if(x < a.x1 + r && y < a.y1 + r)
        return corner_alpha(x, y, a.x1 + r, a.y1 + r, r);
    if(x > a.x2 - r && y < a.y1 + r)
        return corner_alpha(x, y, a.x2 - r, a.y1 + r, r);
    if(x < a.x1 + r && y > a.y2 - r)
        return corner_alpha(x, y, a.x1 + r, a.y2 - r, r);
    if(x > a.x2 - r && y > a.y2 - r)
        return corner_alpha(x, y, a.x2 - r, a.y2 - r, r);

    return 255;
}

void vqe__canvas_fill(vqe_canvas_t * c, vqe_area_t area, vqe_color_t colour)
{
    int64_t t0 = s_prof_on ? prof_now() : 0;
    vqe_area_t a = vqe__clip_intersect(area, c->clip);
    if(vqe__clip_empty(a)) return;

    if(c->gpu) {
        gpu_state(c);
        vqg_gles_fill_rounded(a.x1, a.y1, vqe_area_w(a), vqe_area_h(a), 0,
                              gpu_color(colour), 255);
        return;
    }

    uint32_t px = pack(colour);
    for(int32_t y = a.y1; y <= a.y2; y++) {
        uint32_t * row = &c->fb[(size_t)y * (size_t)c->stride];
        for(int32_t x = a.x1; x <= a.x2; x++) row[x] = px;
    }
    if(s_prof_on) {
        s_prof_us[12] += prof_now() - t0;
        s_prof_n[12]++;
    }
}

static inline void span_store(uint32_t * row, int32_t x1, int32_t x2, uint32_t px)
{
    for(int32_t x = x1; x <= x2; x++) row[x] = px;
}

static inline void span_blend(uint32_t * row, int32_t x1, int32_t x2,
                              int32_t cr, int32_t cg, int32_t cb, int32_t ia)
{
    for(int32_t x = x1; x <= x2; x++) {
        uint32_t dst = row[x];
        int32_t r = (cr + (int32_t)((dst >> 16) & 0xFF) * ia) / 255;
        int32_t g = (cg + (int32_t)((dst >> 8) & 0xFF) * ia) / 255;
        int32_t b = (cb + (int32_t)(dst & 0xFF) * ia) / 255;
        row[x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
}

static void rect_impl(vqe_canvas_t * c, vqe_area_t area, int16_t radius,
                      vqe_color_t colour, uint8_t opa)
{
    if(opa == 0) return;

    vqe_area_t a = vqe__clip_intersect(area, c->clip);
    if(vqe__clip_empty(a)) return;

    if(c->gpu) {
        gpu_state(c);
        vqg_gles_fill_rounded(area.x1, area.y1, vqe_area_w(area),
                              vqe_area_h(area), radius, gpu_color(colour), opa);
        return;
    }

    int32_t alpha = c->opa < 255 ? (opa * c->opa) / 255 : opa;
    if(alpha == 0) return;

    uint32_t px = pack(colour);
    int32_t ia = 255 - alpha;
    int32_t cr = colour.r * alpha, cg = colour.g * alpha;
    int32_t cb = colour.b * alpha;

    int32_t r = radius;
    int32_t max_r = (vqe_area_w(area) < vqe_area_h(area) ? vqe_area_w(area)
                                                         : vqe_area_h(area)) / 2;
    if(r > max_r) r = max_r;
    if(r < 0) r = 0;

    if(r > 0 && c->clip_radius <= 0 &&
       vqe_area_w(area) == vqe_area_h(area) && r * 2 >= vqe_area_w(area)) {
        vqe__canvas_circle(c, area.x1 + vqe_area_w(area) / 2,
                           area.y1 + vqe_area_h(area) / 2,
                           vqe_area_w(area) / 2, colour, opa);
        return;
    }

    if(c->clip_radius > 0) {
        for(int32_t y = a.y1; y <= a.y2; y++)
            for(int32_t x = a.x1; x <= a.x2; x++) {
                uint8_t cov = round_coverage(x, y, area, radius);
                if(cov) put_px(c, x, y, colour, (uint8_t)((cov * opa) / 255));
            }
        return;
    }

    int32_t lx = area.x1 + r - 1;
    int32_t rx = area.x2 - r + 1;
    int rounded = r > 0;

    for(int32_t y = a.y1; y <= a.y2; y++) {
        uint32_t * row = &c->fb[(size_t)y * (size_t)c->stride];

        if(!rounded || (y >= area.y1 + r && y <= area.y2 - r)) {
            if(alpha == 255) span_store(row, a.x1, a.x2, px);
            else span_blend(row, a.x1, a.x2, cr, cg, cb, ia);
            continue;
        }

        int32_t xl_end = lx < a.x2 ? lx : a.x2;
        int32_t xr_start = rx > a.x1 ? rx : a.x1;

        for(int32_t x = a.x1; x <= xl_end; x++) {
            uint8_t cov = round_coverage(x, y, area, radius);
            if(cov) put_px(c, x, y, colour, (uint8_t)((cov * alpha) / 255));
        }
        int32_t mx1 = xl_end + 1;
        int32_t mx2 = xr_start - 1;
        if(mx1 < a.x1) mx1 = a.x1;
        if(mx2 > a.x2) mx2 = a.x2;
        if(mx1 <= mx2) {
            if(alpha == 255) span_store(row, mx1, mx2, px);
            else span_blend(row, mx1, mx2, cr, cg, cb, ia);
        }
        for(int32_t x = xr_start; x <= a.x2; x++) {
            uint8_t cov = round_coverage(x, y, area, radius);
            if(cov) put_px(c, x, y, colour, (uint8_t)((cov * alpha) / 255));
        }
    }
}

void vqe__canvas_rect(vqe_canvas_t * c, vqe_area_t area, int16_t radius,
                      vqe_color_t colour, uint8_t opa)
{
    int64_t t0 = s_prof_on ? prof_now() : 0;
    rect_impl(c, area, radius, colour, opa);
    if(s_prof_on) {
        int slot = (opa == 255 && c->opa == 255) ? 13 : 14;
        s_prof_us[slot] += prof_now() - t0;
        s_prof_n[slot]++;
    }
}

void vqe__canvas_border(vqe_canvas_t * c, vqe_area_t area, int16_t radius,
                        int16_t width, vqe_color_t colour, uint8_t opa)
{
    if(opa == 0 || width <= 0) return;

    vqe_area_t a = vqe__clip_intersect(area, c->clip);
    if(vqe__clip_empty(a)) return;

    if(c->gpu) {
        gpu_state(c);
        vqg_gles_draw_border(area.x1, area.y1, vqe_area_w(area),
                             vqe_area_h(area), radius, width,
                             gpu_color(colour), opa);
        return;
    }

    vqe_area_t inner;
    inner.x1 = area.x1 + width;
    inner.y1 = area.y1 + width;
    inner.x2 = area.x2 - width;
    inner.y2 = area.y2 - width;

    int32_t inner_r = radius - width;
    if(inner_r < 0) inner_r = 0;

    int32_t max_r = (vqe_area_w(area) < vqe_area_h(area) ? vqe_area_w(area)
                                                         : vqe_area_h(area)) / 2;
    int32_t rc = radius > max_r ? max_r : radius;
    if(rc < 0) rc = 0;
    int32_t band = width + 2;
    int32_t sq = rc + band;

    for(int32_t y = a.y1; y <= a.y2; y++) {
        int32_t yt = y - area.y1, yb = area.y2 - y;
        int32_t y_in_top = yt < band, y_in_bot = yb < band;
        int32_t y_near_c = yt < sq || yb < sq;
        for(int32_t x = a.x1; x <= a.x2; x++) {
            int32_t xl = x - area.x1, xr = area.x2 - x;
            if(!y_in_top && !y_in_bot && xl >= band && xr >= band &&
               !((xl < sq || xr < sq) && y_near_c))
                continue;

            uint8_t outer = round_coverage(x, y, area, radius);
            if(!outer) continue;

            uint8_t inside = 0;
            if(!vqe__clip_empty(inner))
                inside = round_coverage(x, y, inner, inner_r);

            uint8_t cov = outer > inside ? (uint8_t)(outer - inside) : 0;
            if(cov) put_px(c, x, y, colour, (uint8_t)((cov * opa) / 255));
        }
    }
}

void vqe__canvas_circle(vqe_canvas_t * c, int32_t cx, int32_t cy, int32_t r,
                        vqe_color_t colour, uint8_t opa)
{
    if(r <= 0 || opa == 0) return;

    vqe_area_t a;
    a.x1 = cx - r;
    a.y1 = cy - r;
    a.x2 = cx + r;
    a.y2 = cy + r;

    a = vqe__clip_intersect(a, c->clip);
    if(vqe__clip_empty(a)) return;

    if(c->gpu) {
        gpu_state(c);
        vqg_gles_fill_circle(cx, cy, r, gpu_color(colour), opa);
        return;
    }

    if(c->clip_radius > 0) {
        float rr0 = (float)r;
        float outer0 = rr0 + 0.5f;
        float inner0 = rr0 - 0.5f;
        for(int32_t y = a.y1; y <= a.y2; y++) {
            for(int32_t x = a.x1; x <= a.x2; x++) {
                float dx = (float)(x + 0.5f) - (float)cx;
                float dy = (float)(y + 0.5f) - (float)cy;
                float d = sqrtf(dx * dx + dy * dy);
                if(d >= outer0) continue;
                uint8_t cov = d <= inner0
                              ? 255 : (uint8_t)((outer0 - d) * 255.0f);
                put_px(c, x, y, colour, (uint8_t)((cov * opa) / 255));
            }
        }
        return;
    }

    int32_t alpha = c->opa < 255 ? (opa * c->opa) / 255 : opa;
    if(alpha == 0) return;

    uint32_t px = pack(colour);
    int32_t ia = 255 - alpha;
    int32_t cr = colour.r * alpha, cg = colour.g * alpha;
    int32_t cb = colour.b * alpha;

    float rr = (float)r;
    float outer = rr + 0.5f;
    float inner = rr - 0.5f;
    float inner2 = inner * inner;
    float outer2 = outer * outer;

    for(int32_t y = a.y1; y <= a.y2; y++) {
        float dy = (float)(y + 0.5f) - (float)cy;
        float dy2 = dy * dy;
        if(dy2 >= outer2) continue;

        uint32_t * row = &c->fb[(size_t)y * (size_t)c->stride];
        float ih = inner2 - dy2;
        int32_t xi = ih > 0.0f ? (int32_t)sqrtf(ih) : -1;

        if(xi >= 0) {
            int32_t m1 = cx - xi, m2 = cx + xi;
            if(m1 < a.x1) m1 = a.x1;
            if(m2 > a.x2) m2 = a.x2;
            if(m1 <= m2) {
                if(alpha == 255) span_store(row, m1, m2, px);
                else span_blend(row, m1, m2, cr, cg, cb, ia);
            }
        }

        int32_t fx1 = xi >= 0 ? cx - xi : cx;
        int32_t fx2 = xi >= 0 ? cx + xi : cx - 1;

        int32_t e2 = fx1 - 1;
        if(e2 > a.x2) e2 = a.x2;
        for(int32_t x = a.x1; x <= e2; x++) {
            float dx = (float)(x + 0.5f) - (float)cx;
            float d = sqrtf(dx * dx + dy2);
            if(d >= outer) continue;
            uint8_t cov = d <= inner ? 255 : (uint8_t)((outer - d) * 255.0f);
            if(cov) put_px(c, x, y, colour, (uint8_t)((cov * alpha) / 255));
        }

        int32_t s1 = fx2 + 1;
        if(s1 < a.x1) s1 = a.x1;
        for(int32_t x = s1; x <= a.x2; x++) {
            float dx = (float)(x + 0.5f) - (float)cx;
            float d = sqrtf(dx * dx + dy2);
            if(d >= outer) continue;
            uint8_t cov = d <= inner ? 255 : (uint8_t)((outer - d) * 255.0f);
            if(cov) put_px(c, x, y, colour, (uint8_t)((cov * alpha) / 255));
        }
    }
}

void vqe__canvas_line(vqe_canvas_t * c, int32_t x1, int32_t y1,
                      int32_t x2, int32_t y2, int16_t width,
                      vqe_color_t colour, uint8_t opa)
{
    if(width < 1) width = 1;
    if(c->gpu) {
        gpu_state(c);
        vqg_gles_draw_line(x1, y1, x2, y2, width, gpu_color(colour), opa);
        return;
    }

    int32_t dx = x2 - x1;
    int32_t dy = y2 - y1;
    int32_t steps = (dx < 0 ? -dx : dx);
    if((dy < 0 ? -dy : dy) > steps) steps = (dy < 0 ? -dy : dy);
    if(steps == 0) steps = 1;

    for(int32_t i = 0; i <= steps; i++) {
        int32_t x = x1 + dx * i / steps;
        int32_t y = y1 + dy * i / steps;
        vqe_area_t dot;
        dot.x1 = x - width / 2;
        dot.y1 = y - width / 2;
        dot.x2 = dot.x1 + width - 1;
        dot.y2 = dot.y1 + width - 1;
        vqe__canvas_rect(c, dot, width / 2, colour, opa);
    }
}

void vqe__canvas_arc(vqe_canvas_t * c, int32_t cx, int32_t cy, int32_t r,
                     int32_t start_deg, int32_t end_deg, int16_t width,
                     vqe_color_t colour, uint8_t opa)
{
    if(width < 1) width = 1;
    if(r <= width / 2) return;
    if(c->gpu) {
        gpu_state(c);
        vqg_gles_draw_arc(cx, cy, r, start_deg, end_deg, width,
                          gpu_color(colour), opa);
        return;
    }

    int32_t steps = (end_deg - start_deg);
    if(steps < 0) steps = -steps;
    if(steps == 0) steps = 1;

    for(int32_t i = 0; i <= steps; i++) {
        float a = (float)(start_deg + i) * 3.14159265f / 180.0f;
        int32_t x = cx + (int32_t)(cosf(a) * (float)r);
        int32_t y = cy + (int32_t)(sinf(a) * (float)r);
        vqe__canvas_circle(c, x, y, width / 2, colour, opa);
    }
}

/*============================================================================
 * TEXT
 *===========================================================================*/

void vqe__canvas_text(vqe_canvas_t * c, vqe_font_t * font, const char * text,
                      vqe_area_t box, vqe_color_t colour,
                      vqe_text_align_t align)
{
    vqe__canvas_text_ex(c, font, text, box, colour, align, 0, 0, false);
}

void vqe__canvas_text_ex(vqe_canvas_t * c, vqe_font_t * font, const char * text,
                         vqe_area_t box, vqe_color_t colour,
                         vqe_text_align_t align, int8_t letter_space,
                         int8_t line_space, bool nowrap)
{
    if(!font || !text || !*text) return;

    const char * starts[64];
    int32_t lens[64];
    int32_t lines = vqe__font_wrap(font, text, nowrap ? 0 : vqe_area_w(box),
                                   starts, lens, 64);
    int32_t line_h = vqe_font_line_height(font) + line_space;
    int32_t baseline = box.y1 + vqe__font_ascent(font);

    for(int32_t i = 0; i < lines; i++) {
        int32_t w = 0;
        int32_t glyphs = 0;
        for(int32_t k = 0; k < lens[i]; ) {
            uint32_t cp = 0;
            int32_t n = vqe__utf8_decode(starts[i] + k, &cp);
            if(n <= 0) break;
            w += vqe__font_cp_advance(font, cp);
            k += n;
            glyphs++;
        }
        if(glyphs > 1) w += letter_space * (glyphs - 1);

        int32_t x = box.x1;
        if(align == VQE_TEXT_CENTER)      x = box.x1 + (vqe_area_w(box) - w) / 2;
        else if(align == VQE_TEXT_RIGHT)  x = box.x2 - w + 1;

        int32_t y = baseline + i * line_h;

        if(y - vqe__font_ascent(font) > box.y2) break;
        if(y - vqe__font_ascent(font) + line_h < box.y1) continue;

        int32_t pen = x;
        for(int32_t k = 0; k < lens[i]; ) {
            uint32_t cp = 0;
            int32_t n = vqe__utf8_decode(starts[i] + k, &cp);
            if(n <= 0) break;

            vqe__font_blit(c, font, cp, pen, y, colour);
            pen += vqe__font_cp_advance(font, cp) + letter_space;
            k += n;
        }
    }
}

void vqe__canvas_grad(vqe_canvas_t * c, vqe_area_t area, int16_t radius,
                      vqe_color_t top, vqe_color_t bottom, uint8_t opa)
{
    if(opa == 0) return;

    vqe_area_t a = vqe__clip_intersect(area, c->clip);
    if(vqe__clip_empty(a)) return;

    if(c->gpu) {
        gpu_state(c);
        vqg_gles_fill_grad(area.x1, area.y1, vqe_area_w(area),
                           vqe_area_h(area), radius, gpu_color(top),
                           gpu_color(bottom), opa);
        return;
    }

    int32_t h = vqe_area_h(area);
    if(h < 1) h = 1;

    for(int32_t y = a.y1; y <= a.y2; y++) {
        int32_t t = y - area.y1;
        if(t < 0) t = 0;
        if(t >= h) t = h - 1;

        vqe_color_t row;
        row.r = (uint8_t)((top.r * (h - 1 - t) + bottom.r * t) / (h - 1 ? h - 1 : 1));
        row.g = (uint8_t)((top.g * (h - 1 - t) + bottom.g * t) / (h - 1 ? h - 1 : 1));
        row.b = (uint8_t)((top.b * (h - 1 - t) + bottom.b * t) / (h - 1 ? h - 1 : 1));

        for(int32_t x = a.x1; x <= a.x2; x++) {
            uint8_t cov = round_coverage(x, y, area, radius);
            if(cov) put_px(c, x, y, row, (uint8_t)((cov * opa) / 255));
        }
    }
}

void vqe__canvas_border_sides(vqe_canvas_t * c, vqe_area_t area, int16_t radius,
                              int16_t width, vqe_color_t colour, uint8_t opa,
                              uint8_t sides)
{
    if(sides == 0 || sides == (VQE_SIDE_TOP | VQE_SIDE_BOTTOM
                               | VQE_SIDE_LEFT | VQE_SIDE_RIGHT)) {
        vqe__canvas_border(c, area, radius, width, colour, opa);
        return;
    }

    if(sides & VQE_SIDE_TOP) {
        vqe_area_t r = { area.x1, area.y1, area.x2, area.y1 + width - 1 };
        vqe__canvas_rect(c, r, 0, colour, opa);
    }
    if(sides & VQE_SIDE_BOTTOM) {
        vqe_area_t r = { area.x1, area.y2 - width + 1, area.x2, area.y2 };
        vqe__canvas_rect(c, r, 0, colour, opa);
    }
    if(sides & VQE_SIDE_LEFT) {
        vqe_area_t r = { area.x1, area.y1, area.x1 + width - 1, area.y2 };
        vqe__canvas_rect(c, r, 0, colour, opa);
    }
    if(sides & VQE_SIDE_RIGHT) {
        vqe_area_t r = { area.x2 - width + 1, area.y1, area.x2, area.y2 };
        vqe__canvas_rect(c, r, 0, colour, opa);
    }
}

/*============================================================================
 * NODE DRAW
 *===========================================================================*/

static const vqe_style_t * active_style(vqe_node_t * n)
{
    if((n->flags & VQE_FLAG_CHECKED) && n->style_checked.bg_opa > 0)
        return &n->style_checked;
    if((n->flags & VQE_FLAG_PRESSED) && n->style_pressed.bg_opa > 0)
        return &n->style_pressed;
    return &n->style;
}

static void draw_shadow(vqe_canvas_t * c, vqe_area_t a, const vqe_style_t * s)
{
    if(s->shadow_opa == 0 || s->shadow_w == 0) return;

    vqe_area_t sh = a;
    sh.y1 += s->shadow_dy;
    sh.y2 += s->shadow_dy;

    int32_t half = s->shadow_w / 2;

    vqe_area_t wide = sh;
    wide.x1 -= half; wide.x2 += half;
    wide.y1 -= half; wide.y2 += half;
    vqe__canvas_rect(c, wide, s->radius + half, VQE_BLACK,
                     (uint8_t)(s->shadow_opa / 3));

    vqe_area_t narrow = sh;
    narrow.x1 -= half / 2; narrow.x2 += half / 2;
    narrow.y1 -= half / 2; narrow.y2 += half / 2;
    vqe__canvas_rect(c, narrow, s->radius + half / 2, VQE_BLACK,
                     (uint8_t)(s->shadow_opa / 2));
}

static void draw_bar_widget(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    const vqe_style_t * s = &n->style;
    int32_t span = n->max - n->min;
    int32_t frac = span > 0 ? (n->value - n->min) * 1000 / span : 0;
    if(frac < 0) frac = 0;
    if(frac > 1000) frac = 1000;

    int16_t r = (int16_t)(vqe_area_h(box) / 2);
    vqe__canvas_rect(c, box, r, s->track, 255);

    vqe_area_t fill = box;
    fill.x2 = box.x1 + (vqe_area_w(box) * frac) / 1000 - 1;
    if(fill.x2 >= fill.x1)
        vqe__canvas_rect(c, fill, r, s->accent, 255);
}

static void draw_slider_widget(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    const vqe_style_t * s = &n->style;
    int32_t span = n->max - n->min;
    int32_t frac = span > 0 ? (n->value - n->min) * 1000 / span : 0;
    if(frac < 0) frac = 0;
    if(frac > 1000) frac = 1000;

    int32_t cy = box.y1 + vqe_area_h(box) / 2;
    int32_t track_h = 6;

    vqe_area_t track;
    track.x1 = box.x1;
    track.x2 = box.x2;
    track.y1 = cy - track_h / 2;
    track.y2 = track.y1 + track_h - 1;
    vqe__canvas_rect(c, track, track_h / 2, s->track, 255);

    int32_t knob_r = vqe_area_h(box) / 2;
    int32_t x = box.x1 + (vqe_area_w(box) * frac) / 1000;

    vqe_area_t fill = track;
    fill.x2 = x;
    if(fill.x2 >= fill.x1)
        vqe__canvas_rect(c, fill, track_h / 2, s->accent, 255);

    vqe__canvas_circle(c, x, cy, knob_r, s->knob, 255);
    vqe__canvas_border(c, (vqe_area_t){ x - knob_r, cy - knob_r,
                                        x + knob_r, cy + knob_r },
                       knob_r, 2, s->track, 255);
}

static void draw_switch_widget(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    const vqe_style_t * s = &n->style;
    bool on = (n->flags & VQE_FLAG_CHECKED) != 0;
    int32_t h = vqe_area_h(box);
    int32_t r = h / 2;

    vqe__canvas_rect(c, box, r, on ? s->accent : s->track, 255);

    int32_t knob_r = r - 3;
    int32_t cx = on ? box.x2 - r : box.x1 + r;
    int32_t cy = box.y1 + r;
    vqe__canvas_circle(c, cx, cy, knob_r, s->knob, 255);
}

static void draw_check_widget(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    const vqe_style_t * s = &n->style;
    bool on = (n->flags & VQE_FLAG_CHECKED) != 0;

    int32_t side = 20;
    if(vqe_area_h(box) < side) side = vqe_area_h(box);

    vqe_area_t b;
    b.x1 = box.x1;
    b.y1 = box.y1 + (vqe_area_h(box) - side) / 2;
    b.x2 = b.x1 + side - 1;
    b.y2 = b.y1 + side - 1;

    if(on) {
        vqe__canvas_rect(c, b, 6, s->accent, 255);
        vqe__canvas_line(c, b.x1 + 4, b.y1 + 10,
                         b.x1 + 8, b.y1 + 15, 2, VQE_WHITE, 255);
        vqe__canvas_line(c, b.x1 + 8, b.y1 + 15,
                         b.x1 + 16, b.y1 + 5, 2, VQE_WHITE, 255);
    }
    else {
        vqe__canvas_border(c, b, 6, 2, s->border, 255);
    }

    vqe_area_t text = box;
    text.x1 = b.x2 + 8;
    vqe__canvas_text(c, n->font, n->text, text, s->text, VQE_TEXT_LEFT);
}

static void draw_arc_widget(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    const vqe_style_t * s = &n->style;
    int32_t w = vqe_area_w(box);
    int32_t h = vqe_area_h(box);
    int32_t size = w < h ? w : h;
    int32_t r = size / 2 - s->border_w / 2 - 2;
    int32_t cx = box.x1 + w / 2;
    int32_t cy = box.y1 + h / 2;

    vqe__canvas_arc(c, cx, cy, r, 135, 405, s->border_w, s->track, 255);

    int32_t span = n->max - n->min;
    int32_t frac = span > 0 ? (n->value - n->min) * 270 / span : 0;
    if(frac < 0) frac = 0;
    if(frac > 270) frac = 270;

    vqe__canvas_arc(c, cx, cy, r, 135, 135 + frac, s->border_w,
                    s->accent, 255);
}

static void draw_chart_widget(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    const vqe_style_t * s = &n->style;

    for(int i = 1; i < 4; i++) {
        int32_t y = box.y1 + (vqe_area_h(box) * i) / 4;
        vqe__canvas_line(c, box.x1, y, box.x2, y, 1, s->track, 255);
    }

    if(n->point_count < 2) return;

    int32_t lo, hi;
    if(n->max > n->min) {
        lo = n->min;
        hi = n->max;
    }
    else {
        lo = hi = n->points[0];
        for(int32_t i = 1; i < n->point_count; i++) {
            if(n->points[i] < lo) lo = n->points[i];
            if(n->points[i] > hi) hi = n->points[i];
        }
        if(hi == lo) hi = lo + 1;
    }

    int32_t px = box.x1;
    int32_t py = box.y2 - (n->points[0] - lo) * vqe_area_h(box) / (hi - lo);

    for(int32_t i = 1; i < n->point_count; i++) {
        int32_t x = box.x1 + (vqe_area_w(box) * i) / (n->point_count - 1);
        int32_t y = box.y2 - (n->points[i] - lo) * vqe_area_h(box) / (hi - lo);
        vqe__canvas_line(c, px, py, x, y, 2, s->accent, 255);
        px = x;
        py = y;
    }
}

static void draw_image(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t area)
{
    if(!n->img_data || n->img_w <= 0 || n->img_h <= 0) return;
    if(n->w <= 0 || n->h <= 0 || c->opa == 0) return;

    vqe_area_t a = vqe__clip_intersect(area, c->clip);
    if(vqe__clip_empty(a)) return;

    if(c->gpu) {
        gpu_state(c);
        uint32_t tint = n->img_mode == 1 ? gpu_color(n->img_tint)
                                         : 0xFFFFFFFFu;
        vqg_gles_draw_image(area.x1, area.y1, vqe_area_w(area),
                            vqe_area_h(area), n->img_data, n->img_w,
                            n->img_h, n->img_mode, tint);
        return;
    }

    int32_t dw = n->w, dh = n->h;

    if(n->img_mode == 1) {
        const uint16_t * mask = (const uint16_t *)n->img_data;
        for(int32_t y = a.y1; y <= a.y2; y++) {
            int32_t sy = (y - area.y1) * n->img_h / dh;
            if(sy >= n->img_h) sy = n->img_h - 1;
            const uint16_t * row = mask + (size_t)sy * (size_t)n->img_w;
            for(int32_t x = a.x1; x <= a.x2; x++) {
                int32_t sx = (x - area.x1) * n->img_w / dw;
                if(sx >= n->img_w) sx = n->img_w - 1;
                if(row[sx] == 0xFFFF) continue;
                vqe__put_px(c, x, y, n->img_tint, c->opa);
            }
        }
    }
    else if(n->img_mode == 2) {
        int64_t t0 = s_prof_on ? prof_now() : 0;
        const uint32_t * px = (const uint32_t *)n->img_data;
        int64_t stepx = ((int64_t)n->img_w << 16) / dw;
        int64_t sx0 = (int64_t)(a.x1 - area.x1) * n->img_w
                    * 65536 / dw;
        int fast = (c->opa == 255 && c->clip_radius <= 0);
        for(int32_t y = a.y1; y <= a.y2; y++) {
            int32_t sy = (int32_t)(((int64_t)(y - area.y1) * n->img_h
                                    * 65536 / dh) >> 16);
            if(sy >= n->img_h) sy = n->img_h - 1;
            const uint32_t * row = px + (size_t)sy * (size_t)n->img_w;
            uint32_t * drow = &c->fb[(size_t)y * (size_t)c->stride];
            int64_t sx = sx0;
            for(int32_t x = a.x1; x <= a.x2; x++) {
                int32_t ix = (int32_t)(sx >> 16);
                sx += stepx;
                if(ix >= n->img_w) ix = n->img_w - 1;
                uint32_t v = row[ix];
                uint8_t a8 = (uint8_t)(v >> 24);
                if(a8 == 0) continue;
                if(a8 == 255 && fast) {
                    drow[x] = v & 0x00FFFFFF;
                    continue;
                }
                vqe_color_t col;
                col.r = (uint8_t)((v >> 16) & 0xFF);
                col.g = (uint8_t)((v >> 8) & 0xFF);
                col.b = (uint8_t)(v & 0xFF);
                vqe__put_px(c, x, y, col, (uint8_t)((a8 * c->opa) / 255));
            }
        }
        if(s_prof_on) {
            s_prof_us[15] += prof_now() - t0;
            s_prof_n[15]++;
        }
    }
    else if(n->img_mode == 3) {
        int64_t t0 = s_prof_on ? prof_now() : 0;
        const uint32_t * px = (const uint32_t *)n->img_data;
        if(n->img_w == dw && n->img_h == dh && c->opa == 255 &&
           c->clip_radius <= 0) {
            size_t bytes = (size_t)(a.x2 - a.x1 + 1) * 4;
            for(int32_t y = a.y1; y <= a.y2; y++) {
                const uint32_t * srow =
                    px + (size_t)(y - area.y1) * (size_t)n->img_w
                       + (size_t)(a.x1 - area.x1);
                memcpy(&c->fb[(size_t)y * (size_t)c->stride + a.x1],
                       srow, bytes);
            }
        }
        else {
            int64_t stepx = ((int64_t)n->img_w << 16) / dw;
            int64_t sx0 = (int64_t)(a.x1 - area.x1) * n->img_w * 65536 / dw;
            for(int32_t y = a.y1; y <= a.y2; y++) {
                int32_t sy = (int32_t)(((int64_t)(y - area.y1) * n->img_h
                                        * 65536 / dh) >> 16);
                if(sy >= n->img_h) sy = n->img_h - 1;
                const uint32_t * row = px + (size_t)sy * (size_t)n->img_w;
                uint32_t * drow = &c->fb[(size_t)y * (size_t)c->stride];
                int64_t sx = sx0;
                for(int32_t x = a.x1; x <= a.x2; x++) {
                    int32_t ix = (int32_t)(sx >> 16);
                    sx += stepx;
                    if(ix >= n->img_w) ix = n->img_w - 1;
                    uint32_t v = row[ix];
                    if(c->opa == 255 && c->clip_radius <= 0)
                        drow[x] = v & 0x00FFFFFF;
                    else {
                        vqe_color_t col;
                        col.r = (uint8_t)((v >> 16) & 0xFF);
                        col.g = (uint8_t)((v >> 8) & 0xFF);
                        col.b = (uint8_t)(v & 0xFF);
                        vqe__put_px(c, x, y, col, c->opa);
                    }
                }
            }
        }
        if(s_prof_on) {
            s_prof_us[15] += prof_now() - t0;
            s_prof_n[15]++;
        }
    }
}

static void draw_self(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t area,
                      vqe_area_t box)
{
    const vqe_style_t * s = active_style(n);

    draw_shadow(c, area, s);

    if(s->bg_opa > 0) {
        if(s->gradient)
            vqe__canvas_grad(c, area, s->radius, s->bg, s->bg2,
                             s->bg_opa);
        else
            vqe__canvas_rect(c, area, s->radius, s->bg, s->bg_opa);
    }

    if(n->flags & VQE_FLAG_FOCUS) {
        vqe__canvas_border(c, area, (int16_t)(s->radius + 2), 2,
                           s->accent.r || s->accent.g || s->accent.b
                           ? s->accent : s->text, 255);
    }

    if(s->border_w > 0 && s->border_opa > 0)
        vqe__canvas_border_sides(c, area, s->radius, s->border_w,
                                 s->border, s->border_opa, s->border_side);

    switch(n->kind) {
        case VQE_NODE_LABEL:
            vqe__canvas_text_ex(c, n->font, n->text, box, s->text,
                                s->text_align, s->letter_space, s->line_space,
                                !s->wrap);
            break;
        case VQE_NODE_TEXTAREA: {
            char shown[VQE_TEXT_MAX];
            int32_t len = (int32_t)strlen(n->text);

            if(n->masked) {
                if(len >= VQE_TEXT_MAX) len = VQE_TEXT_MAX - 1;
                memset(shown, '*', (size_t)len);
                shown[len] = 0;
            }
            else {
                snprintf(shown, sizeof(shown), "%s", n->text);
            }

            bool multi = (n->flags & VQE_FLAG_MULTILINE) != 0;

            if(shown[0]) {
                vqe__canvas_text_ex(c, n->font, shown, box, s->text,
                                    VQE_TEXT_LEFT, s->letter_space,
                                    s->line_space, !multi);
            }
            else if(n->placeholder[0]) {
                vqe_color_t hint = vqe_mix(s->text, s->bg, 140);
                vqe__canvas_text_ex(c, n->font, n->placeholder, box, hint,
                                    VQE_TEXT_LEFT, s->letter_space, 0, true);
            }

            if(n->flags & VQE_FLAG_FOCUS) {
                int32_t cur = n->cursor;
                if(cur < 0) cur = 0;
                if(cur > len) cur = len;

                char prefix[VQE_TEXT_MAX];
                memcpy(prefix, shown, (size_t)cur);
                prefix[cur] = 0;

                int32_t lh = n->font ? vqe_font_line_height(n->font) : 16;
                int32_t cw = n->font ? vqe_font_width(n->font, prefix,
                                                     s->letter_space) : 0;
                int32_t cy = box.y1;

                if(multi) {
                    const char * starts[64];
                    int32_t lens[64];
                    int32_t lines = n->font
                        ? vqe__font_wrap(n->font, prefix, vqe_area_w(box),
                                         starts, lens, 64) : 1;
                    if(lines <= 0) lines = 1;
                    if(lines > 64) lines = 64;
                    int32_t last = lines - 1;
                    const char * p = starts[last];
                    int32_t plen = lens[last];
                    char line[VQE_TEXT_MAX];
                    if(plen > VQE_TEXT_MAX - 1) plen = VQE_TEXT_MAX - 1;
                    memcpy(line, p, (size_t)plen);
                    line[plen] = 0;
                    cw = n->font ? vqe_font_width(n->font, line,
                                                 s->letter_space) : 0;
                    cy = box.y1 + last * (lh + s->line_space);
                }

                int32_t cx = box.x1 + cw + 1;
                if(cx > box.x2) cx = box.x2;
                if(cx < box.x1) cx = box.x1;
                int32_t bot = cy + lh;
                if(bot > box.y2) bot = box.y2;

                vqe_area_t caret = { cx, cy + 1, cx + 1, bot - 1 };
                vqe__canvas_rect(c, caret, 0, s->accent, 255);
            }
            break;
        }
        case VQE_NODE_PICKER: {
            vqe_area_t tb = box;
            tb.x2 -= 20;
            vqe__canvas_text_ex(c, n->font, n->text, tb, s->text,
                                VQE_TEXT_LEFT, s->letter_space, 0, true);

            int32_t cx = box.x2 - 10;
            int32_t cy = box.y1 + vqe_area_h(box) / 2;
            vqe__canvas_line(c, cx - 4, cy - 2, cx, cy + 2, 2, s->text, 255);
            vqe__canvas_line(c, cx, cy + 2, cx + 4, cy - 2, 2, s->text, 255);
            break;
        }
        case VQE_NODE_BAR:
            draw_bar_widget(c, n, box);
            break;
        case VQE_NODE_SLIDER:
            draw_slider_widget(c, n, box);
            break;
        case VQE_NODE_SWITCH:
            draw_switch_widget(c, n, box);
            break;
        case VQE_NODE_CHECKBOX:
            draw_check_widget(c, n, box);
            break;
        case VQE_NODE_ARC:
            draw_arc_widget(c, n, box);
            break;
        case VQE_NODE_CHART:
            draw_chart_widget(c, n, box);
            break;
        case VQE_NODE_IMAGE:
            draw_image(c, n, area);
            break;
        case VQE_NODE_PATH:
            vqe__draw_path(c, n, box);
            break;
        default:
            break;
    }
}

static void draw_node(vqe_canvas_t * c, vqe_node_t * n, int32_t scroll);

static int64_t prof_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

void vqe_prof_enable(int on) { s_prof_on = on; }

void vqe_prof_get(int kind, int64_t * us, uint64_t * calls)
{
    if(kind < 0 || kind >= 16) return;
    if(us) *us = s_prof_us[kind];
    if(calls) *calls = s_prof_n[kind];
}

/* Ten slowest single node draws of the profiled frame. */
typedef struct {
    int64_t  us;
    int32_t  w, h;
    int32_t  kind;
    int32_t  img;
    int32_t  opa;
    int32_t  radius;
} prof_slow_t;

static prof_slow_t s_slow[10];

void vqe_prof_slow_get(int i, int64_t * us, int32_t * w, int32_t * h,
                       int32_t * kind, int32_t * img)
{
    if(i < 0 || i >= 10) return;
    if(us) *us = s_slow[i].us;
    if(w) *w = s_slow[i].w;
    if(h) *h = s_slow[i].h;
    if(kind) *kind = s_slow[i].kind;
    if(img) *img = s_slow[i].img;
}

void vqe_prof_slow_get2(int i, int32_t * opa, int32_t * radius)
{
    if(i < 0 || i >= 10) return;
    if(opa) *opa = s_slow[i].opa;
    if(radius) *radius = s_slow[i].radius;
}

static void prof_slow_add(int64_t us, vqe_node_t * n)
{
    int worst = 0;
    for(int i = 1; i < 10; i++)
        if(s_slow[i].us < s_slow[worst].us) worst = i;
    if(us <= s_slow[worst].us) return;
    s_slow[worst].us = us;
    s_slow[worst].w = n->w;
    s_slow[worst].h = n->h;
    s_slow[worst].kind = (int32_t)n->kind;
    s_slow[worst].img = n->img_data ? 1 : 0;
    s_slow[worst].opa = n->style.bg_opa;
    s_slow[worst].radius = n->style.radius;
}

void vqe_prof_reset(void)
{
    memset(s_prof_us, 0, sizeof(s_prof_us));
    memset(s_prof_n, 0, sizeof(s_prof_n));
    memset(s_slow, 0, sizeof(s_slow));
}

static void draw_node(vqe_canvas_t * c, vqe_node_t * n, int32_t scroll)
{
    if(!n || (n->flags & VQE_FLAG_HIDDEN) || n->w <= 0 || n->h <= 0) return;

    int32_t top = n->y - scroll;

    vqe_area_t area;
    area.x1 = n->x;
    area.y1 = top;
    area.x2 = n->x + n->w - 1;
    area.y2 = top + n->h - 1;

    vqe_area_t box = vqe__content(n);
    box.y1 = area.y1 + n->style.pad_top;
    box.y2 = area.y2 - n->style.pad_bottom;

    uint8_t base_opa = c->opa;
    c->opa = (uint8_t)((base_opa * n->style.opa) / 255);
    if(c->opa == 0) { c->opa = base_opa; return; }

    int64_t t0 = s_prof_on ? prof_now() : 0;
    draw_self(c, n, area, box);
    if(s_prof_on) {
        int64_t dt = prof_now() - t0;
        int k = (int)n->kind & 15;
        s_prof_us[k] += dt;
        s_prof_n[k]++;
        prof_slow_add(dt, n);
    }

    if(!n->first) { c->opa = base_opa; return; }

    vqe_area_t old = c->clip;
    int16_t old_radius = c->clip_radius;

    vqe_area_t child_clip;
    child_clip.x1 = box.x1;
    child_clip.y1 = box.y1;
    child_clip.x2 = box.x2;
    child_clip.y2 = box.y2;
    c->clip = vqe__clip_intersect(old, child_clip);
    c->clip_radius = (n->flags & VQE_FLAG_CLIP)
                     ? (int16_t)(n->style.radius - n->style.pad_left) : 0;
    if(c->clip_radius < 0) c->clip_radius = 0;

    if(!vqe__clip_empty(c->clip) && c->opa > 0) {
        int32_t child_scroll = scroll + n->scroll_y;
        for(vqe_node_t * ch = n->first; ch; ch = ch->next)
            draw_node(c, ch, child_scroll);
    }

    if((n->flags & VQE_FLAG_SCROLLBAR) && n->content_h > vqe_area_h(box)) {
        int32_t view_h = vqe_area_h(box);
        int32_t thumb_h = view_h * view_h / n->content_h;
        if(thumb_h < 16) thumb_h = 16;
        if(thumb_h > view_h) thumb_h = view_h;

        int32_t travel = view_h - thumb_h;
        int32_t max_scroll = n->content_h - view_h;
        int32_t ty = box.y1 + (max_scroll > 0
                               ? n->scroll_y * travel / max_scroll : 0);

        vqe_area_t track = { box.x2 - 3, box.y1 + 2,
                             box.x2 - 1, box.y2 - 2 };
        vqe_area_t thumb = { box.x2 - 3, ty, box.x2 - 1, ty + thumb_h };
        thumb = vqe__clip_intersect(thumb, track);
        if(!vqe__clip_empty(thumb))
            vqe__canvas_rect(c, thumb, 1, vqe_mix(n->style.text,
                                                  n->style.bg, 90),
                             (uint8_t)(140 * c->opa / 255));
    }

    c->clip = old;
    c->clip_radius = old_radius;
    c->opa = base_opa;
}

void vqe__draw_node(vqe_canvas_t * c, vqe_node_t * node)
{
    draw_node(c, node, 0);
}
