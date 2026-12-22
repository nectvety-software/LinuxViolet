/**
 * @file vqe_path.c
 * @brief SVG-style vector paths: parse, flatten, fill and stroke.
 *
 * The feature set follows the useful core of mirui's path! macro:
 * M/L/H/V/C/Q/Z in absolute and relative form. Arcs are not supported.
 */

#include "vqe_internal.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PATH_MAX_POINTS   1024
#define PATH_MAX_CONTOURS 32
#define PATH_CURVE_STEPS  14

struct vqe_path {
    int   n;
    float x[PATH_MAX_POINTS];
    float y[PATH_MAX_POINTS];
    int   start[PATH_MAX_CONTOURS];
    int   end[PATH_MAX_CONTOURS];
    bool  closed[PATH_MAX_CONTOURS];
    int   ncont;
    int   cur_start;
    bool  open;
    float sx, sy;          /* current point                        */
};

vqe_path_t * vqe_path_new(void)
{
    return (vqe_path_t *)calloc(1, sizeof(vqe_path_t));
}

void vqe_path_free(vqe_path_t * path)
{
    free(path);
}

void vqe_path_reset(vqe_path_t * path)
{
    if(path) memset(path, 0, sizeof(*path));
}

static bool path_add(vqe_path_t * p, float x, float y)
{
    if(p->n >= PATH_MAX_POINTS) return false;
    p->x[p->n] = x;
    p->y[p->n] = y;
    p->n++;
    p->sx = x;
    p->sy = y;
    return true;
}

static bool ensure_open(vqe_path_t * p)
{
    if(p->open) return true;
    if(p->ncont >= PATH_MAX_CONTOURS) return false;
    p->cur_start = p->n;
    p->start[p->ncont] = p->n;
    p->open = true;
    return true;
}

static void path_begin(vqe_path_t * p, float x, float y)
{
    if(p->open && p->n > p->cur_start) {
        p->end[p->ncont] = p->n;
        p->ncont++;
    }
    p->open = false;
    if(p->ncont >= PATH_MAX_CONTOURS) return;
    p->cur_start = p->n;
    p->start[p->ncont] = p->n;
    p->open = true;
    path_add(p, x, y);
}

void vqe_path_move_to(vqe_path_t * p, float x, float y)
{
    if(p) path_begin(p, x, y);
}

void vqe_path_line_to(vqe_path_t * p, float x, float y)
{
    if(p && ensure_open(p)) path_add(p, x, y);
}

static void flatten_quad(vqe_path_t * p, float x0, float y0, float cx,
                         float cy, float x1, float y1)
{
    for(int i = 1; i <= PATH_CURVE_STEPS; i++) {
        float t = (float)i / PATH_CURVE_STEPS;
        float u = 1.0f - t;
        float x = u * u * x0 + 2.0f * u * t * cx + t * t * x1;
        float y = u * u * y0 + 2.0f * u * t * cy + t * t * y1;
        path_add(p, x, y);
    }
}

static void flatten_cubic(vqe_path_t * p, float x0, float y0, float c1x,
                          float c1y, float c2x, float c2y, float x1, float y1)
{
    for(int i = 1; i <= PATH_CURVE_STEPS; i++) {
        float t = (float)i / PATH_CURVE_STEPS;
        float u = 1.0f - t;
        float x = u * u * u * x0 + 3.0f * u * u * t * c1x
                  + 3.0f * u * t * t * c2x + t * t * t * x1;
        float y = u * u * u * y0 + 3.0f * u * u * t * c1y
                  + 3.0f * u * t * t * c2y + t * t * t * y1;
        path_add(p, x, y);
    }
}

void vqe_path_quad_to(vqe_path_t * p, float cx, float cy, float x, float y)
{
    if(!p || !ensure_open(p)) return;
    flatten_quad(p, p->sx, p->sy, cx, cy, x, y);
}

void vqe_path_cubic_to(vqe_path_t * p, float c1x, float c1y, float c2x,
                       float c2y, float x, float y)
{
    if(!p || !ensure_open(p)) return;
    flatten_cubic(p, p->sx, p->sy, c1x, c1y, c2x, c2y, x, y);
}

void vqe_path_close(vqe_path_t * p)
{
    if(!p || !p->open) return;
    if(p->n > p->start[p->ncont]) {
        p->end[p->ncont] = p->n;
        p->closed[p->ncont] = true;
        p->ncont++;
    }
    p->open = false;
    if(p->ncont > 0) {
        p->sx = p->x[p->start[p->ncont - 1]];
        p->sy = p->y[p->start[p->ncont - 1]];
    }
}

static bool path_finish(vqe_path_t * p)
{
    if(p->open) {
        if(p->n > p->cur_start) {
            p->end[p->ncont] = p->n;
            p->ncont++;
        }
        p->open = false;
    }
    return p->n > 0 && p->ncont > 0;
}

static const char * skip_sep(const char * s)
{
    while(*s && (isspace((unsigned char)*s) || *s == ',')) s++;
    return s;
}

static bool read_num(const char ** ps, float * out)
{
    const char * s = skip_sep(*ps);
    char * end = NULL;
    float v = strtof(s, &end);
    if(end == s) return false;
    *out = v;
    *ps = end;
    return true;
}

bool vqe_path_parse(vqe_path_t * p, const char * svg)
{
    if(!p || !svg) return false;
    vqe_path_reset(p);

    const char * s = svg;
    char cmd = 0;
    bool moved = false;
    float x0 = 0, y0 = 0;
    float sub_x = 0, sub_y = 0;

    while(1) {
        s = skip_sep(s);
        if(!*s) break;

        if(isalpha((unsigned char)*s)) {
            cmd = *s++;
            if(cmd == 'Z' || cmd == 'z') {
                vqe_path_close(p);
                x0 = sub_x;
                y0 = sub_y;
                cmd = 0;
                continue;
            }
            if(!strchr("MmLlHhVvCcQq", cmd)) return false;
            if(cmd == 'M' || cmd == 'm') moved = false;
            continue;
        }

        if(!cmd) return false;

        float a, b, c, d, e, f;
        switch(cmd) {
            case 'M':
            case 'm': {
                if(!read_num(&s, &a) || !read_num(&s, &b)) return false;
                if(cmd == 'm') { a += x0; b += y0; }
                if(!moved) {
                    path_begin(p, a, b);
                    sub_x = a;
                    sub_y = b;
                    moved = true;
                }
                else {
                    path_add(p, a, b);
                }
                x0 = a; y0 = b;
                cmd = (cmd == 'M') ? 'L' : 'l';
                break;
            }
            case 'L':
            case 'l': {
                if(!read_num(&s, &a) || !read_num(&s, &b)) return false;
                if(cmd == 'l') { a += x0; b += y0; }
                vqe_path_line_to(p, a, b);
                x0 = a; y0 = b;
                break;
            }
            case 'H':
            case 'h': {
                if(!read_num(&s, &a)) return false;
                if(cmd == 'h') a += x0;
                vqe_path_line_to(p, a, y0);
                x0 = a;
                break;
            }
            case 'V':
            case 'v': {
                if(!read_num(&s, &a)) return false;
                if(cmd == 'v') a += y0;
                vqe_path_line_to(p, x0, a);
                y0 = a;
                break;
            }
            case 'C':
            case 'c': {
                if(!read_num(&s, &a) || !read_num(&s, &b)
                   || !read_num(&s, &c) || !read_num(&s, &d)
                   || !read_num(&s, &e) || !read_num(&s, &f)) return false;
                if(cmd == 'c') {
                    a += x0; b += y0; c += x0; d += y0; e += x0; f += y0;
                }
                vqe_path_cubic_to(p, a, b, c, d, e, f);
                x0 = e; y0 = f;
                break;
            }
            case 'Q':
            case 'q': {
                if(!read_num(&s, &a) || !read_num(&s, &b)
                   || !read_num(&s, &c) || !read_num(&s, &d)) return false;
                if(cmd == 'q') {
                    a += x0; b += y0; c += x0; d += y0;
                }
                vqe_path_quad_to(p, a, b, c, d);
                x0 = c; y0 = d;
                break;
            }
            default:
                return false;
        }
    }

    return path_finish(p);
}

/*============================================================================
 * DRAW
 *===========================================================================*/

typedef struct {
    float x1, y1, x2, y2;
} edge_t;

static int cmp_float(const void * a, const void * b)
{
    float fa = *(const float *)a;
    float fb = *(const float *)b;
    return (fa > fb) - (fa < fb);
}

static void path_stroke(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    vqe_style_t * s = &n->style;
    if(s->border_w <= 0 || s->border_opa == 0 || !n->path) return;

    float sx[PATH_MAX_POINTS], sy[PATH_MAX_POINTS];
    int32_t vw = n->path_w > 0 ? n->path_w : 100;
    int32_t vh = n->path_h > 0 ? n->path_h : 100;
    float scale_x = (float)vqe_area_w(box) / (float)vw;
    float scale_y = (float)vqe_area_h(box) / (float)vh;
    float scale = scale_x < scale_y ? scale_x : scale_y;
    float ox = box.x1 + ((float)vqe_area_w(box) - vw * scale) / 2.0f;
    float oy = box.y1 + ((float)vqe_area_h(box) - vh * scale) / 2.0f;

    vqe_path_t * p = n->path;
    for(int i = 0; i < p->n; i++) {
        sx[i] = ox + p->x[i] * scale;
        sy[i] = oy + p->y[i] * scale;
    }

    for(int ci = 0; ci < p->ncont; ci++) {
        int a = p->start[ci], b = p->end[ci];
        for(int i = a; i < b - 1; i++)
            vqe__canvas_line(c, (int32_t)sx[i], (int32_t)sy[i],
                             (int32_t)sx[i + 1], (int32_t)sy[i + 1],
                             s->border_w, s->border, s->border_opa);
        /* Close the outline when the source path used Z. */
        int last = b - 1;
        if(p->closed[ci] && last >= a)
            vqe__canvas_line(c, (int32_t)sx[last], (int32_t)sy[last],
                             (int32_t)sx[a], (int32_t)sy[a],
                             s->border_w, s->border, s->border_opa);
    }
}

void vqe__draw_path(vqe_canvas_t * c, vqe_node_t * n, vqe_area_t box)
{
    if(!n->path || n->path->ncont <= 0 || c->opa == 0) return;

    vqe_area_t area = vqe__clip_intersect(box, c->clip);
    if(vqe__clip_empty(area)) return;

    vqe_path_t * p = n->path;

    /* Viewbox. Use the path bounds when the caller gives none. */
    float bx0 = p->x[0], by0 = p->y[0], bx1 = p->x[0], by1 = p->y[0];
    for(int i = 1; i < p->n; i++) {
        if(p->x[i] < bx0) bx0 = p->x[i];
        if(p->x[i] > bx1) bx1 = p->x[i];
        if(p->y[i] < by0) by0 = p->y[i];
        if(p->y[i] > by1) by1 = p->y[i];
    }
    float vw = n->path_w > 0 ? (float)n->path_w : bx1 - bx0;
    float vh = n->path_h > 0 ? (float)n->path_h : by1 - by0;
    if(vw <= 0.0f) vw = 1.0f;
    if(vh <= 0.0f) vh = 1.0f;

    float scale_x = (float)vqe_area_w(box) / vw;
    float scale_y = (float)vqe_area_h(box) / vh;
    float scale = scale_x < scale_y ? scale_x : scale_y;
    /* Fill works in box-local pixels. Stroke maps to the screen itself. */
    float ox = ((float)vqe_area_w(box) - vw * scale) / 2.0f;
    float oy = ((float)vqe_area_h(box) - vh * scale) / 2.0f;

    float * px = (float *)malloc(sizeof(float) * (size_t)p->n);
    float * py = (float *)malloc(sizeof(float) * (size_t)p->n);
    int32_t * cov = (int32_t *)calloc((size_t)vqe_area_w(box) + 1, sizeof(int32_t));
    float * xs = (float *)malloc(sizeof(float) * (size_t)p->n);
    if(!px || !py || !cov || !xs) {
        free(px); free(py); free(cov); free(xs);
        return;
    }

    for(int i = 0; i < p->n; i++) {
        px[i] = ox + p->x[i] * scale;
        py[i] = oy + p->y[i] * scale;
    }

    int32_t box_w = vqe_area_w(box);
    vqe_style_t * s = &n->style;

    for(int32_t y = area.y1; y <= area.y2; y++) {
        memset(cov, 0, sizeof(int32_t) * (size_t)(box_w + 1));

        for(int sub = 0; sub < 4; sub++) {
            float sy = (float)(y - box.y1) + ((float)sub + 0.5f) / 4.0f;
            int nx = 0;

            for(int ci = 0; ci < p->ncont; ci++) {
                int a = p->start[ci], b = p->end[ci];
                for(int i = a; i < b; i++) {
                    int j = (i + 1 < b) ? i + 1 : a;
                    float y1 = py[i], y2 = py[j];
                    if((y1 <= sy && y2 > sy) || (y2 <= sy && y1 > sy)) {
                        float t = (sy - y1) / (y2 - y1);
                        float xx = px[i] + t * (px[j] - px[i]);
                        if(nx < p->n + 2) xs[nx++] = xx;
                    }
                }
            }

            if(nx < 2) continue;
            qsort(xs, (size_t)nx, sizeof(float), cmp_float);

            for(int k = 0; k + 1 < nx; k += 2) {
                float xa = xs[k], xb = xs[k + 1];
                if(xb <= xa) continue;
                int32_t ia = (int32_t)floorf(xa);
                int32_t ib = (int32_t)ceilf(xb) - 1;
                if(ia < 0) ia = 0;
                if(ib >= box_w) ib = box_w - 1;
                for(int32_t x = ia; x <= ib; x++) {
                    float left = xa > (float)x ? xa : (float)x;
                    float right = xb < (float)(x + 1) ? xb : (float)(x + 1);
                    if(right > left)
                        cov[x] += (int32_t)((right - left) * 64.0f);
                }
            }
        }

        vqe_color_t colour = s->bg;
        if(s->gradient) {
            int32_t t = (y - box.y1) * 255 / (vqe_area_h(box) > 1
                                              ? vqe_area_h(box) - 1 : 1);
            colour = vqe_mix(s->bg, s->bg2, (uint8_t)t);
        }

        for(int32_t x = area.x1; x <= area.x2; x++) {
            int32_t a = cov[x - box.x1];
            if(a <= 0) continue;
            if(a > 256) a = 256;
            vqe__put_px(c, x, y, colour, (uint8_t)(a * c->opa / 256));
        }
    }

    path_stroke(c, n, box);

    free(px);
    free(py);
    free(cov);
    free(xs);
}
