/* Material Design 3 helper layer for the QEAPP native API v6.
 *
 * Header-only on purpose: a .qen module is freestanding and must not pull in
 * libc or a widget tree. Every helper below is a pure inline wrapper around
 * qeaf_app_api_v6, so it compiles to direct function-pointer calls with no
 * absolute relocations. Apps may still call the v6 functions directly. */
#ifndef VQEAF_QEAF_MATERIAL_H
#define VQEAF_QEAF_MATERIAL_H

#include "qeaf_api.h"

#define QEAF_MD_RGB565(r, g, b) ((uint16_t)((((uint16_t)((r) * 31u / 255u) & 0x1Fu) << 11) | \
                                             (((uint16_t)((g) * 63u / 255u) & 0x3Fu) << 5) |  \
                                             ((uint16_t)((b) * 31u / 255u) & 0x1Fu)))

/* M3-inspired palette tuned for the 720x1560 Redmi canvas. */
#define QEAF_MD_PRIMARY          QEAF_MD_RGB565(11, 87, 208)
#define QEAF_MD_PRIMARY_CONTAINER QEAF_MD_RGB565(222, 235, 255)
#define QEAF_MD_ON_PRIMARY       QEAF_MD_RGB565(255, 255, 255)
#define QEAF_MD_SURFACE          QEAF_MD_RGB565(255, 255, 255)
#define QEAF_MD_SURFACE_VARIANT  QEAF_MD_RGB565(242, 246, 252)
#define QEAF_MD_BACKGROUND       QEAF_MD_RGB565(248, 250, 253)
#define QEAF_MD_ON_SURFACE       QEAF_MD_RGB565(27, 27, 31)
#define QEAF_MD_ON_VARIANT       QEAF_MD_RGB565(95, 99, 104)
#define QEAF_MD_OUTLINE          QEAF_MD_RGB565(218, 220, 224)
#define QEAF_MD_ERROR            QEAF_MD_RGB565(179, 38, 30)
#define QEAF_MD_SUCCESS          QEAF_MD_RGB565(30, 142, 62)

/* 8px grid and M3 shape scale. */
#define QEAF_MD_SPACE_1   4
#define QEAF_MD_SPACE_2   8
#define QEAF_MD_SPACE_3   16
#define QEAF_MD_SPACE_4   24
#define QEAF_MD_SPACE_5   32
#define QEAF_MD_RADIUS_SM 8
#define QEAF_MD_RADIUS_MD 16
#define QEAF_MD_RADIUS_LG 28
#define QEAF_MD_RADIUS_PILL 999

static inline void qeaf_md_text(const qeaf_app_api_v6 *api, int x, int y,
                                const char *text, uint32_t size_px,
                                uint32_t weight, uint16_t fg, uint16_t bg)
{
    if(api != NULL && api->draw_text_ex != NULL)
        (void)api->draw_text_ex(x, y, text, size_px, weight, fg, bg);
}

static inline void qeaf_md_text_centered(const qeaf_app_api_v6 *api,
                                         int x, int y, int w, int h,
                                         const char *text, uint32_t size_px,
                                         uint32_t weight, uint16_t fg,
                                         uint16_t bg)
{
    qeaf_text_metrics_t metrics;
    if(api == NULL || api->measure_text == NULL || api->draw_text_ex == NULL ||
       api->measure_text(text, size_px, &metrics) != 0) return;
    int tx = x + (w - metrics.width) / 2;
    int ty = y + (h - metrics.height) / 2;
    (void)api->draw_text_ex(tx, ty, text, size_px, weight, fg, bg);
}

/* Elevation first, then the surface, gives M3's layered card look without a
 * blur pass or an alpha channel. */
static inline void qeaf_md_card(const qeaf_app_api_v6 *api,
                                int x, int y, int w, int h, int radius,
                                uint32_t elevation, uint16_t colour)
{
    if(api == NULL) return;
    if(api->draw_elevation != NULL)
        (void)api->draw_elevation(x, y, w, h, radius, elevation);
    if(api->fill_rounded_rect != NULL)
        (void)api->fill_rounded_rect(x, y, w, h, radius, colour);
}

static inline void qeaf_md_button(const qeaf_app_api_v6 *api,
                                  int x, int y, int w, int h,
                                  const char *label, int filled,
                                  uint16_t fg, uint16_t bg)
{
    if(api == NULL || api->fill_rounded_rect == NULL) return;
    if(filled && api->draw_elevation != NULL)
        (void)api->draw_elevation(x, y, w, h, QEAF_MD_RADIUS_PILL,
                                  QEAF_ELEVATION_LOW);
    (void)api->fill_rounded_rect(x, y, w, h, QEAF_MD_RADIUS_PILL, bg);
    qeaf_md_text_centered(api, x, y, w, h, label, QEAF_TEXT_SIZE_LABEL,
                          QEAF_TEXT_WEIGHT_BOLD, fg, bg);
}

/* Standard top app bar: coloured surface, large title and optional subtitle. */
static inline void qeaf_md_app_bar(const qeaf_app_api_v6 *api, int h,
                                   const char *title, const char *subtitle)
{
    if(api == NULL || api->fill_rounded_rect == NULL) return;
    (void)api->fill_rounded_rect(0, 0, 720, h, 0, QEAF_MD_PRIMARY);
    qeaf_md_text(api, QEAF_MD_SPACE_4, QEAF_MD_SPACE_4, title,
                 QEAF_TEXT_SIZE_HEADLINE, QEAF_TEXT_WEIGHT_BOLD,
                 QEAF_MD_ON_PRIMARY, QEAF_MD_PRIMARY);
    if(subtitle != NULL)
        qeaf_md_text(api, QEAF_MD_SPACE_4, QEAF_MD_SPACE_4 + 56, subtitle,
                     QEAF_TEXT_SIZE_LABEL, QEAF_TEXT_WEIGHT_REGULAR,
                     QEAF_MD_ON_PRIMARY, QEAF_MD_PRIMARY);
}

/* ---- virtual list / scrolling -------------------------------------------
 * A .qen has no ticker or widget tree, so the app owns the scroll offset and
 * these helpers only do integer maths + immediate-mode drawing. The caller
 * draws only rows in [first,last), which keeps a long list cheap on the
 * 720x1560 canvas. */
typedef struct {
    int offset;
    int view_h;
    int content_h;
} qeaf_md_list_view_t;

static inline int qeaf_md_list_max_offset(const qeaf_md_list_view_t *view)
{
    if(view == NULL) return 0;
    int extra = view->content_h - view->view_h;
    return extra > 0 ? extra : 0;
}

static inline int qeaf_md_list_clamp(qeaf_md_list_view_t *view)
{
    if(view == NULL) return 0;
    if(view->offset < 0) view->offset = 0;
    int max = qeaf_md_list_max_offset(view);
    if(view->offset > max) view->offset = max;
    return view->offset;
}

static inline int qeaf_md_list_scroll(qeaf_md_list_view_t *view, int dy)
{
    if(view == NULL) return 0;
    view->offset += dy;
    return qeaf_md_list_clamp(view);
}

/* Returns [first,last) row indices that can touch the viewport. */
static inline int qeaf_md_list_visible(const qeaf_md_list_view_t *view,
                                       int row_h, int *first, int *last)
{
    if(view == NULL || first == NULL || last == NULL || row_h <= 0) return -1;
    int count = (view->content_h + row_h - 1) / row_h;
    if(count <= 0) { *first = 0; *last = 0; return 0; }
    int start = view->offset / row_h;
    if(start < 0) start = 0;
    if(start >= count) start = count - 1;
    int end = (view->offset + view->view_h + row_h - 1) / row_h;
    if(end > count) end = count;
    if(end < start + 1) end = start + 1;
    *first = start;
    *last = end;
    return 0;
}

/* Material scrollbar: slim track on the right, proportional rounded thumb. */
static inline void qeaf_md_scrollbar(const qeaf_app_api_v6 *api,
                                     const qeaf_md_list_view_t *view,
                                     int x, int y, int track_h)
{
    if(api == NULL || view == NULL || api->fill_rounded_rect == NULL ||
       track_h <= 0) return;
    (void)api->fill_rounded_rect(x, y, 10, track_h, 5, QEAF_MD_OUTLINE);
    int max = qeaf_md_list_max_offset(view);
    if(max <= 0 || view->content_h <= 0) return;
    int thumb = track_h * view->view_h / view->content_h;
    if(thumb < 48) thumb = 48;
    if(thumb > track_h) thumb = track_h;
    int travel = track_h - thumb;
    int ty = y + (travel > 0 ? view->offset * travel / max : 0);
    (void)api->fill_rounded_rect(x + 2, ty, 6, thumb, 3, QEAF_MD_PRIMARY);
}

#endif /* VQEAF_QEAF_MATERIAL_H */
