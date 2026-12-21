/* qeaf_aa.h - anti-aliased 2D drawing into an offscreen RGB565 canvas.
 *
 * The ABI only offers hard-edged `fill_rounded_rect` and write-only
 * `blit_pixels`. That is why UI shapes look jagged: a circle is a stair of
 * rectangles and nothing can read the canvas back to blend an edge.
 *
 * This header owns an offscreen RGB565 buffer instead. Shapes are rasterised
 * with analytic coverage (signed distance to a disc or rounded box, Wu lines)
 * and blended into that buffer, then the whole canvas is presented with one
 * `blit_pixels`. No framebuffer read is needed because the buffer is ours.
 *
 * Typical use:
 *
 *   static uint16_t g_pixels[W * H];
 *   qeaf_aa_canvas_t canvas = qeaf_aa_canvas(g_pixels, W, H, 0x0000);
 *   qeaf_aa_clear(&canvas, bg);
 *   qeaf_aa_round_rect(&canvas, 16, 16, 200, 80, 24, fg);
 *   qeaf_aa_disc(&canvas, 120, 120, 48, accent);
 *   qeaf_aa_blit(api, &canvas, 0, 0);
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_AA_H
#define VQEAF_QEAF_AA_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_api.h"

typedef struct {
    uint16_t *pixels;
    int32_t w;
    int32_t h;
    int32_t stride;
} qeaf_aa_canvas_t;

static inline qeaf_aa_canvas_t qeaf_aa_canvas(uint16_t *pixels, int32_t w,
                                              int32_t h, int32_t stride)
{
    qeaf_aa_canvas_t canvas;
    canvas.pixels = pixels;
    canvas.w = w;
    canvas.h = h;
    canvas.stride = stride > 0 ? stride : w;
    return canvas;
}

static inline void qeaf_aa_clear(qeaf_aa_canvas_t *canvas, uint16_t color)
{
    if(canvas == NULL || canvas->pixels == NULL) return;
    for(int32_t y = 0; y < canvas->h; y++)
        for(int32_t x = 0; x < canvas->w; x++)
            canvas->pixels[y * canvas->stride + x] = color;
}

/* RGB565 source-over, alpha 0..255. */
static inline uint16_t qeaf_aa_mix(uint16_t a, uint16_t b, uint32_t alpha)
{
    if(alpha == 0u) return a;
    if(alpha >= 255u) return b;
    uint32_t inv = 255u - alpha;
    uint32_t ar = (a >> 11) & 31u, ag = (a >> 5) & 63u, ab = a & 31u;
    uint32_t br = (b >> 11) & 31u, bg = (b >> 5) & 63u, bb = b & 31u;
    uint32_t r = (ar * inv + br * alpha + 127u) / 255u;
    uint32_t g = (ag * inv + bg * alpha + 127u) / 255u;
    uint32_t bl = (ab * inv + bb * alpha + 127u) / 255u;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

static inline void qeaf_aa_pixel(qeaf_aa_canvas_t *canvas, int32_t x, int32_t y,
                                 uint16_t color, uint32_t alpha)
{
    if(canvas == NULL || canvas->pixels == NULL || alpha == 0u) return;
    if(x < 0 || y < 0 || x >= canvas->w || y >= canvas->h) return;
    uint16_t *slot = &canvas->pixels[y * canvas->stride + x];
    *slot = qeaf_aa_mix(*slot, color, alpha > 255u ? 255u : alpha);
}

/* Floor square root, bit by bit (no libm). */
static inline uint32_t qeaf_aa_isqrt(uint32_t value)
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

/* Coverage 0..255 from a signed distance in Q8 pixels: the 0.5 px band around
 * the edge fades. */
static inline uint32_t qeaf_aa_coverage(int32_t distance_q8)
{
    int32_t coverage = 128 - distance_q8;
    if(coverage <= 0) return 0;
    if(coverage >= 256) return 255;
    return (uint32_t)coverage * 255u / 256u;
}

static inline int32_t qeaf_aa_abs(int32_t v)
{
    return v < 0 ? -v : v;
}

/* Filled disc, analytic edge. */
static inline void qeaf_aa_disc(qeaf_aa_canvas_t *canvas, int32_t cx, int32_t cy,
                                int32_t radius, uint16_t color)
{
    if(canvas == NULL || radius <= 0) return;
    int32_t r8 = radius * 256;
    for(int32_t y = cy - radius - 1; y <= cy + radius + 1; y++) {
        for(int32_t x = cx - radius - 1; x <= cx + radius + 1; x++) {
            if(x < 0 || y < 0 || x >= canvas->w || y >= canvas->h) continue;
            int32_t dx = (x * 256 + 128) - cx * 256;
            int32_t dy = (y * 256 + 128) - cy * 256;
            uint32_t distance = qeaf_aa_isqrt(
                (uint32_t)((int64_t)dx * dx + (int64_t)dy * dy));
            uint32_t alpha = qeaf_aa_coverage((int32_t)distance - r8);
            if(alpha > 0) qeaf_aa_pixel(canvas, x, y, color, alpha);
        }
    }
}

/* Filled rounded rectangle, analytic signed distance to the rounded box. */
static inline void qeaf_aa_round_rect(qeaf_aa_canvas_t *canvas, int32_t x,
                                      int32_t y, int32_t w, int32_t h,
                                      int32_t radius, uint16_t color)
{
    if(canvas == NULL || w <= 0 || h <= 0) return;
    if(radius < 0) radius = 0;
    if(radius > w / 2) radius = w / 2;
    if(radius > h / 2) radius = h / 2;
    int32_t cx = x + w / 2;
    int32_t cy = y + h / 2;
    int32_t half_w = w / 2;
    int32_t half_h = h / 2;
    int32_t r8 = radius * 256;
    for(int32_t py = y - 1; py <= y + h; py++) {
        for(int32_t px = x - 1; px <= x + w; px++) {
            if(px < 0 || py < 0 || px >= canvas->w || py >= canvas->h) continue;
            int32_t qx = qeaf_aa_abs((px * 256 + 128) - cx * 256) -
                         (half_w * 256 - r8);
            int32_t qy = qeaf_aa_abs((py * 256 + 128) - cy * 256) -
                         (half_h * 256 - r8);
            int32_t ox = qx > 0 ? qx : 0;
            int32_t oy = qy > 0 ? qy : 0;
            int32_t outside = (int32_t)qeaf_aa_isqrt(
                (uint32_t)((int64_t)ox * ox + (int64_t)oy * oy));
            int32_t inner = qx > qy ? qx : qy;
            int32_t distance = outside + (inner < 0 ? inner : 0) - r8;
            uint32_t alpha = qeaf_aa_coverage(distance);
            if(alpha > 0) qeaf_aa_pixel(canvas, px, py, color, alpha);
        }
    }
}

/* Wu line with two covered pixels per step. */
static inline void qeaf_aa_line(qeaf_aa_canvas_t *canvas, int32_t x0, int32_t y0,
                               int32_t x1, int32_t y1, uint16_t color)
{
    if(canvas == NULL) return;
    int steep = qeaf_aa_abs(y1 - y0) > qeaf_aa_abs(x1 - x0);
    if(steep) {
        int32_t swap = x0; x0 = y0; y0 = swap;
        swap = x1; x1 = y1; y1 = swap;
    }
    if(x0 > x1) {
        int32_t swap = x0; x0 = x1; x1 = swap;
        swap = y0; y0 = y1; y1 = swap;
    }
    int32_t dx = x1 - x0;
    int32_t dy = y1 - y0;
    int32_t gradient = dx == 0 ? 0 : dy * 256 / dx;
    int32_t y_fixed = y0 * 256;
    for(int32_t x = x0; x <= x1; x++) {
        int32_t y = y_fixed / 256;
        int32_t frac = y_fixed - y * 256;
        if(frac < 0) { frac += 256; y -= 1; }
        uint32_t a = (uint32_t)(255 - frac) * 255u / 256u;
        uint32_t b = (uint32_t)frac * 255u / 256u;
        if(steep) {
            qeaf_aa_pixel(canvas, y, x, color, a);
            qeaf_aa_pixel(canvas, y + 1, x, color, b);
        } else {
            qeaf_aa_pixel(canvas, x, y, color, a);
            qeaf_aa_pixel(canvas, x, y + 1, color, b);
        }
        y_fixed += gradient;
    }
}

/* Presents the canvas with one ABI blit. */
static inline int qeaf_aa_blit(const qeaf_app_api_v6 *api,
                               const qeaf_aa_canvas_t *canvas, int32_t x,
                               int32_t y)
{
    if(api == NULL || api->blit_pixels == NULL || canvas == NULL ||
       canvas->pixels == NULL || canvas->w <= 0 || canvas->h <= 0) return -1;
    return api->blit_pixels(x, y, canvas->w, canvas->h, canvas->stride,
                            canvas->pixels);
}

#endif /* VQEAF_QEAF_AA_H */
