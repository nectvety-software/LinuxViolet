/**
 * @file qeaf_rs.c
 * @brief Flat C ABI used by the Rust crate.
 */

#include "qeaf/qeaf_rs.h"
#include "qeaf_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct qeaf_rs_handle {
    int         kind;
    qeaf_base_t base;
    vqe_node_t *root;
    vqe_node_t *body;
    vqe_node_t *field;
    vqe_node_t *overlay;
    int32_t     next_index;
};

static qeaf_theme_t s_theme;

static vqe_color_t rgb_color(uint32_t rgb)
{
    vqe_color_t c;
    c.r = (uint8_t)(rgb >> 16);
    c.g = (uint8_t)(rgb >> 8);
    c.b = (uint8_t)rgb;
    return c;
}

static qeaf_rs_handle * wrap(qeaf_base_t base)
{
    qeaf_rs_handle * h = (qeaf_rs_handle *)calloc(1, sizeof(*h));
    if(!h) return NULL;
    h->base = base;
    h->root = base.root;
    return h;
}

void qeaf_rs_font_dir(const char * dir)
{
    qeaf_font_dir(dir);
}

void qeaf_rs_theme(bool dark)
{
    s_theme = dark ? qeaf_theme_dark() : qeaf_theme_light();
    qeaf_theme_use(&s_theme);
}

void qeaf_rs_animations(bool on)
{
    qeaf_animations(on);
}

vqe_node_t * qeaf_rs_page(int32_t w, int32_t h)
{
    vqe_node_t * page = vqe_node_new(NULL);
    if(!page) return NULL;
    page->style.w = w;
    page->style.h = h;
    page->style.bg = qeaf_theme()->canvas;
    page->style.bg_opa = 255;
    page->style.pad_top = page->style.pad_right = 24;
    page->style.pad_bottom = page->style.pad_left = 24;
    vqe_node_set_flow(page, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, 12);
    return page;
}

vqe_node_t * qeaf_rs_label(vqe_node_t * parent, const char * text, int px,
                           uint32_t rgb)
{
    return vqe_label(parent, text ? text : "", qeaf_font(px),
                     rgb_color(rgb));
}

vqe_node_t * qeaf_rs_path(vqe_node_t * parent, const char * svg,
                          int32_t view_w, int32_t view_h, uint32_t rgb)
{
    vqe_path_t * p = vqe_path_new();
    if(!p) return NULL;
    if(!vqe_path_parse(p, svg)) {
        vqe_path_free(p);
        return NULL;
    }
    vqe_node_t * n = vqe_path_node(parent, p, view_w, view_h,
                                   rgb_color(rgb));
    if(!n) vqe_path_free(p);
    return n;
}

vqe_node_t * qeaf_rs_node(vqe_node_t * parent)
{
    return vqe_node_new(parent);
}

void qeaf_rs_node_size(vqe_node_t * n, int32_t w, int32_t h)
{
    if(n) vqe_node_set_size(n, w, h);
}

void qeaf_rs_node_pad(vqe_node_t * n, int16_t pad)
{
    if(n) vqe_node_set_pad(n, pad);
}

void qeaf_rs_node_bg(vqe_node_t * n, uint32_t rgb)
{
    if(n) vqe_node_set_bg(n, rgb_color(rgb), 255);
}

void qeaf_rs_node_column(vqe_node_t * n, int16_t gap)
{
    if(n) vqe_node_set_flow(n, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                            VQE_ALIGN_STRETCH, gap);
}

void qeaf_rs_node_row(vqe_node_t * n, int16_t gap)
{
    if(n) vqe_node_set_flow(n, VQE_FLOW_ROW, VQE_ALIGN_START,
                            VQE_ALIGN_CENTER, gap);
}

void qeaf_rs_node_text(vqe_node_t * n, const char * text)
{
    if(n) vqe_node_set_text(n, text ? text : "");
}

/*============================================================================
 * COMPONENTS
 *===========================================================================*/

qeaf_rs_handle * qeaf_rs_button(vqe_node_t * parent, const char * label,
                                int variant, int size)
{
    qeaf_button_t c = qeaf_button(parent, label, (qeaf_variant_t)variant,
                                  (qeaf_size_t)size);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) h->kind = 1;
    return h;
}

qeaf_rs_handle * qeaf_rs_icon_button(vqe_node_t * parent, const char * glyph,
                                     int variant, int size)
{
    qeaf_icon_button_t c = qeaf_icon_button(parent, glyph,
                                            (qeaf_variant_t)variant,
                                            (qeaf_size_t)size);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) h->kind = 2;
    return h;
}

qeaf_rs_handle * qeaf_rs_card(vqe_node_t * parent, const char * title)
{
    qeaf_card_t c = qeaf_card(parent, title);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 3; h->body = c.body; }
    return h;
}

qeaf_rs_handle * qeaf_rs_panel(vqe_node_t * parent, const char * title)
{
    qeaf_panel_t c = qeaf_panel(parent, title);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 4; h->body = c.body; }
    return h;
}

qeaf_rs_handle * qeaf_rs_dialog(vqe_node_t * parent, const char * title,
                                const char * message)
{
    qeaf_dialog_t c = qeaf_dialog(parent, title, message);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 5; h->body = c.actions; h->overlay = c.scrim; }
    return h;
}

qeaf_rs_handle * qeaf_rs_bottom_sheet(vqe_node_t * parent,
                                      const char * title)
{
    qeaf_bottom_sheet_t c = qeaf_bottom_sheet(parent, title);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 6; h->body = c.body; h->overlay = c.scrim; }
    return h;
}

qeaf_rs_handle * qeaf_rs_navigation_bar(vqe_node_t * parent,
                                        const char * title,
                                        const char * back_glyph)
{
    qeaf_navigation_bar_t c = qeaf_navigation_bar(parent, title, back_glyph);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 7; h->body = c.actions; }
    return h;
}

qeaf_rs_handle * qeaf_rs_status_bar(vqe_node_t * parent, const char * clock,
                                    const char * status)
{
    qeaf_status_bar_t c = qeaf_status_bar(parent, clock, status);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) h->kind = 8;
    return h;
}

qeaf_rs_handle * qeaf_rs_slider(vqe_node_t * parent, const char * label,
                                int32_t min, int32_t max, int32_t value)
{
    qeaf_slider_t c = qeaf_slider(parent, label, min, max, value);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 9; h->field = c.slider; h->body = c.value; }
    return h;
}

qeaf_rs_handle * qeaf_rs_switch(vqe_node_t * parent, const char * label,
                                bool on)
{
    qeaf_switch_t c = qeaf_switch(parent, label, on);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 10; h->field = c.sw; }
    return h;
}

qeaf_rs_handle * qeaf_rs_checkbox(vqe_node_t * parent, const char * label,
                                  bool on)
{
    qeaf_checkbox_t c = qeaf_checkbox(parent, label, on);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 11; h->field = c.box; }
    return h;
}

qeaf_rs_handle * qeaf_rs_progress(vqe_node_t * parent, const char * label,
                                  int32_t min, int32_t max, int32_t value,
                                  int tone)
{
    qeaf_progress_t c = qeaf_progress(parent, label, min, max, value,
                                      (qeaf_tone_t)tone);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 12; h->field = c.bar; h->body = c.value; }
    return h;
}

qeaf_rs_handle * qeaf_rs_notification(vqe_node_t * parent, const char * title,
                                      const char * detail, int tone)
{
    qeaf_notification_t c = qeaf_notification(parent, title, detail,
                                              (qeaf_tone_t)tone);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) h->kind = 13;
    return h;
}

qeaf_rs_handle * qeaf_rs_widget(vqe_node_t * parent, const char * title,
                                const char * metric, const char * caption)
{
    qeaf_widget_t c = qeaf_widget(parent, title, metric, caption);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) h->kind = 14;
    return h;
}

qeaf_rs_handle * qeaf_rs_app_icon(vqe_node_t * parent, const char * glyph,
                                  const char * label, int tone, int size)
{
    qeaf_app_icon_t c = qeaf_app_icon(parent, glyph, label, (qeaf_tone_t)tone,
                                      (qeaf_size_t)size);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) h->kind = 15;
    return h;
}

qeaf_rs_handle * qeaf_rs_search_bar(vqe_node_t * parent,
                                    const char * placeholder)
{
    qeaf_search_bar_t c = qeaf_search_bar(parent, placeholder);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 16; h->field = c.field; }
    return h;
}

qeaf_rs_handle * qeaf_rs_list_item(vqe_node_t * parent, const char * lead,
                                   const char * title, const char * detail,
                                   const char * trail)
{
    qeaf_list_item_t c = qeaf_list_item(parent, lead, title, detail, trail);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) h->kind = 17;
    return h;
}

qeaf_rs_handle * qeaf_rs_context_menu(vqe_node_t * parent, int32_t x,
                                      int32_t y)
{
    qeaf_context_menu_t c = qeaf_context_menu(parent, x, y);
    qeaf_rs_handle * h = wrap(c.base);
    if(h) { h->kind = 18; h->body = c.menu; h->overlay = c.scrim; }
    return h;
}

/*============================================================================
 * ACCESS
 *===========================================================================*/

vqe_node_t * qeaf_rs_root(const qeaf_rs_handle * h)
{
    return h ? h->root : NULL;
}

vqe_node_t * qeaf_rs_body(const qeaf_rs_handle * h)
{
    return h ? h->body : NULL;
}

vqe_node_t * qeaf_rs_field(const qeaf_rs_handle * h)
{
    return h ? h->field : NULL;
}

void qeaf_rs_free(qeaf_rs_handle * h)
{
    free(h);
}

void qeaf_rs_close(qeaf_rs_handle * h)
{
    if(!h) return;
    if(h->kind == 13) {
        if(h->root) vqe_node_delete(h->root);
    }
    else if(h->overlay) {
        vqe_node_delete(h->overlay);
    }
    h->root = NULL;
    h->overlay = NULL;
    h->base.root = NULL;
}

void qeaf_rs_state(qeaf_rs_handle * h, int state)
{
    if(h) qeaf_set_state(&h->base, (qeaf_state_t)state);
}

void qeaf_rs_width(qeaf_rs_handle * h, int32_t px)
{
    if(h) qeaf_set_width(&h->base, px);
}

void qeaf_rs_height(qeaf_rs_handle * h, int32_t px)
{
    if(h) qeaf_set_height(&h->base, px);
}

void qeaf_rs_grow(qeaf_rs_handle * h, bool grow)
{
    if(h) qeaf_set_grow(&h->base, grow);
}

void qeaf_rs_slider_set(qeaf_rs_handle * h, int32_t value)
{
    if(!h || h->kind != 9 || !h->field) return;
    if(value < h->field->min) value = h->field->min;
    if(value > h->field->max) value = h->field->max;
    h->field->value = value;
    if(h->body) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d", (int)value);
        vqe_node_set_text(h->body, buf);
    }
}

void qeaf_rs_switch_set(qeaf_rs_handle * h, bool on)
{
    if(!h || !h->field) return;
    if(on) h->field->flags |= VQE_FLAG_CHECKED;
    else   h->field->flags &= ~VQE_FLAG_CHECKED;
    h->field->value = on ? 1 : 0;
}

void qeaf_rs_checkbox_set(qeaf_rs_handle * h, bool on)
{
    if(!h || !h->field) return;
    if(on) h->field->flags |= VQE_FLAG_CHECKED;
    else   h->field->flags &= ~VQE_FLAG_CHECKED;
    h->field->value = on ? 1 : 0;
}

void qeaf_rs_progress_set(qeaf_rs_handle * h, int32_t value)
{
    if(!h || h->kind != 12 || !h->field) return;
    if(value < h->field->min) value = h->field->min;
    if(value > h->field->max) value = h->field->max;
    h->field->value = value;
    if(h->body && h->field->max > h->field->min) {
        char buf[24];
        int32_t pct = (value - h->field->min) * 100
                      / (h->field->max - h->field->min);
        snprintf(buf, sizeof(buf), "%d%%", (int)pct);
        vqe_node_set_text(h->body, buf);
    }
}

void qeaf_rs_dialog_action(qeaf_rs_handle * h, const char * label, int variant)
{
    if(h && h->kind == 5 && h->body)
        qeaf_button(h->body, label, (qeaf_variant_t)variant, QEAF_SIZE_SM);
}

void qeaf_rs_on_tap(qeaf_rs_handle * h, qeaf_tap_cb_t cb, void * user)
{
    if(h && h->root) qeaf__on_tap(h->root, cb, user);
}

void qeaf_rs_tap(qeaf_rs_handle * h)
{
    if(h && h->root) qeaf__tap_fire(h->root);
}

void qeaf_rs_menu_item(qeaf_rs_handle * h, const char * label, int tone)
{
    if(!h || h->kind != 18 || !h->body) return;

    qeaf_context_menu_t temp;
    memset(&temp, 0, sizeof(temp));
    temp.base = h->base;
    temp.menu = h->body;
    temp.scrim = h->overlay;
    temp.next_index = h->next_index;

    qeaf_context_item(&temp, label, (qeaf_tone_t)tone, NULL, NULL);
    h->next_index = temp.next_index;
}
