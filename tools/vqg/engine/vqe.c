/**
 * @file vqe.c
 * @brief Node tree, style defaults, widgets, flex layout and hit testing.
 */

#include "vqe_internal.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/*============================================================================
 * COLOUR
 *===========================================================================*/

vqe_color_t vqe_hex(uint32_t rgb)
{
    vqe_color_t c;
    c.r = (uint8_t)((rgb >> 16) & 0xFF);
    c.g = (uint8_t)((rgb >> 8) & 0xFF);
    c.b = (uint8_t)(rgb & 0xFF);
    return c;
}

vqe_color_t vqe_mix(vqe_color_t a, vqe_color_t b, uint8_t amount)
{
    int32_t t = amount;
    vqe_color_t c;
    c.r = (uint8_t)((a.r * (255 - t) + b.r * t) / 255);
    c.g = (uint8_t)((a.g * (255 - t) + b.g * t) / 255);
    c.b = (uint8_t)((a.b * (255 - t) + b.b * t) / 255);
    return c;
}

/*============================================================================
 * STYLE
 *===========================================================================*/

void vqe_style_init(vqe_style_t * s)
{
    memset(s, 0, sizeof(*s));
    s->w = VQE_SIZE_CONTENT;
    s->h = VQE_SIZE_CONTENT;
    s->knob = VQE_WHITE;
    s->text_align = VQE_TEXT_LEFT;
    s->wrap = true;
    s->opa = 255;
}

void vqe_style_pad(vqe_style_t * s, int16_t all)
{
    s->pad_top = s->pad_right = s->pad_bottom = s->pad_left = all;
}

void vqe_style_pad_hor(vqe_style_t * s, int16_t hor)
{
    s->pad_left = s->pad_right = hor;
}

void vqe_style_pad_ver(vqe_style_t * s, int16_t ver)
{
    s->pad_top = s->pad_bottom = ver;
}

void vqe_style_margin(vqe_style_t * s, int16_t all)
{
    s->margin_top = s->margin_right = s->margin_bottom = s->margin_left = all;
}

/*============================================================================
 * NODES
 *===========================================================================*/

static void append_child(vqe_node_t * parent, vqe_node_t * child)
{
    child->parent = parent;
    child->prev = parent->last;
    child->next = NULL;

    if(parent->last) parent->last->next = child;
    else             parent->first = child;

    parent->last = child;
}

vqe_node_t * vqe_node_new(vqe_node_t * parent)
{
    vqe_node_t * n = (vqe_node_t *)calloc(1, sizeof(*n));
    if(!n) return NULL;

    n->kind = VQE_NODE_PLAIN;
    vqe_style_init(&n->style);
    vqe_style_init(&n->style_pressed);
    vqe_style_init(&n->style_checked);
    n->style_pressed.bg_opa = 0;
    n->style_checked.bg_opa = 0;

    n->main_align = VQE_ALIGN_START;
    n->cross_align = VQE_ALIGN_START;
    n->min = 0;
    n->max = 100;
    n->value = 0;

    if(parent) append_child(parent, n);
    return n;
}

static void detach(vqe_node_t * n)
{
    if(n->parent) {
        if(n->prev) n->prev->next = n->next;
        else        n->parent->first = n->next;

        if(n->next) n->next->prev = n->prev;
        else        n->parent->last = n->prev;

        n->parent = n->prev = n->next = NULL;
    }
}

void vqe_node_delete(vqe_node_t * node)
{
    if(!node) return;

    vqe__anim_forget(node);
    vqe__popup_forget(node);

    vqe_node_t * child = node->first;
    while(child) {
        vqe_node_t * next = child->next;
        vqe_node_delete(child);
        child = next;
    }

    vqe_path_free(node->path);
    node->path = NULL;
    detach(node);
    free(node);
}

void vqe_node_set_flow(vqe_node_t * n, vqe_flow_t flow,
                       vqe_align_t main, vqe_align_t cross, int16_t gap)
{
    if(!n) return;
    n->flow = flow;
    n->main_align = main;
    n->cross_align = cross;
    n->gap = gap;
}

void vqe_node_set_size(vqe_node_t * n, int32_t w, int32_t h)
{
    if(!n) return;
    n->style.w = w;
    n->style.h = h;
    n->style.w_pct = 0;
    n->style.h_pct = 0;
}

void vqe_node_set_pct(vqe_node_t * n, int16_t w_pct, int16_t h_pct)
{
    if(!n) return;
    n->style.w_pct = w_pct;
    n->style.h_pct = h_pct;
}

void vqe_node_set_pad(vqe_node_t * n, int16_t all)
{
    if(!n) return;
    vqe_style_pad(&n->style, all);
}

void vqe_node_set_bg(vqe_node_t * n, vqe_color_t colour, uint8_t opa)
{
    if(!n) return;
    n->style.bg = colour;
    n->style.bg_opa = opa;
}

void vqe_node_set_text(vqe_node_t * n, const char * text)
{
    if(!n) return;
    snprintf(n->text, sizeof(n->text), "%s", text ? text : "");
}

void vqe_node_set_value(vqe_node_t * n, int32_t value)
{
    if(!n) return;
    if(value < n->min) value = n->min;
    if(value > n->max) value = n->max;
    n->value = value;
}

void vqe_node_add_point(vqe_node_t * n, int32_t value)
{
    if(!n || n->point_count >= VQE_POINTS_MAX) return;
    n->points[n->point_count++] = value;
}

void vqe_node_set_tap(vqe_node_t * n, void (*cb)(vqe_node_t *, void *), void * user)
{
    if(!n) return;
    n->on_tap = cb;
    n->user = user;
    n->flags |= VQE_FLAG_CLICKABLE;
}

void vqe_node_set_change(vqe_node_t * n,
                         void (*cb)(vqe_node_t *, int32_t, void *), void * user)
{
    if(!n) return;
    n->on_change = cb;
    n->user = user;
    n->flags |= VQE_FLAG_CLICKABLE;
}

bool vqe_node_checked(vqe_node_t * n)
{
    return n && (n->flags & VQE_FLAG_CHECKED);
}

void vqe_node_set_checked(vqe_node_t * n, bool on)
{
    if(!n) return;
    if(on) n->flags |= VQE_FLAG_CHECKED;
    else   n->flags &= ~VQE_FLAG_CHECKED;
}

/*============================================================================
 * WIDGET CONSTRUCTORS
 *===========================================================================*/

vqe_node_t * vqe_label(vqe_node_t * parent, const char * text,
                       vqe_font_t * font, vqe_color_t ink)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_LABEL;
    n->font = font;
    n->style.text = ink;
    vqe_node_set_text(n, text);
    return n;
}

vqe_node_t * vqe_bar(vqe_node_t * parent)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_BAR;
    n->style.h = 10;
    n->style.radius = 5;
    n->style.track = vqe_hex(0xE6E9F2);
    n->style.accent = vqe_hex(0x4F5BD5);
    n->value = 60;
    return n;
}

vqe_node_t * vqe_slider(vqe_node_t * parent)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_SLIDER;
    n->style.h = 20;
    n->style.track = vqe_hex(0xE6E9F2);
    n->style.accent = vqe_hex(0x4F5BD5);
    n->style.knob = VQE_WHITE;
    n->value = 50;
    n->flags |= VQE_FLAG_CLICKABLE;
    return n;
}

vqe_node_t * vqe_switch(vqe_node_t * parent)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_SWITCH;
    vqe_node_set_size(n, 52, 30);
    n->style.track = vqe_hex(0xE6E9F2);
    n->style.accent = vqe_hex(0x4F5BD5);
    n->style.knob = VQE_WHITE;
    n->flags |= VQE_FLAG_CLICKABLE;
    return n;
}

vqe_node_t * vqe_checkbox(vqe_node_t * parent, const char * label,
                          vqe_font_t * font, bool on)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_CHECKBOX;
    n->font = font;
    n->style.accent = vqe_hex(0x4F5BD5);
    n->style.border = vqe_hex(0x767D91);
    n->style.text = vqe_hex(0x14161C);
    vqe_node_set_text(n, label);
    n->flags |= VQE_FLAG_CLICKABLE;
    if(on) n->flags |= VQE_FLAG_CHECKED;
    return n;
}

vqe_node_t * vqe_arc(vqe_node_t * parent)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_ARC;
    n->style.w = 120;
    n->style.h = 120;
    n->style.border_w = 10;
    n->style.track = vqe_hex(0xE6E9F2);
    n->style.accent = vqe_hex(0x4F5BD5);
    n->value = 87;
    return n;
}

vqe_node_t * vqe_chart(vqe_node_t * parent)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_CHART;
    n->style.h = 120;
    n->style.track = vqe_hex(0xE2E5EF);
    n->style.accent = vqe_hex(0x4F5BD5);
    return n;
}

vqe_node_t * vqe_image_mask(vqe_node_t * parent, const uint16_t * mask,
                            int32_t w, int32_t h, vqe_color_t tint,
                            int32_t scale)
{
    if(!mask || w <= 0 || h <= 0) return NULL;
    if(scale < 1) scale = 1;

    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_IMAGE;
    n->img_data = mask;
    n->img_w = (int16_t)w;
    n->img_h = (int16_t)h;
    n->img_mode = 1;
    n->img_scale = (uint8_t)scale;
    n->img_tint = tint;
    return n;
}

vqe_node_t * vqe_image_rgba(vqe_node_t * parent, const uint32_t * pixels,
                            int32_t w, int32_t h, int32_t scale)
{
    if(!pixels || w <= 0 || h <= 0) return NULL;
    if(scale < 1) scale = 1;

    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->kind = VQE_NODE_IMAGE;
    n->img_data = pixels;
    n->img_w = (int16_t)w;
    n->img_h = (int16_t)h;
    n->img_mode = 2;
    n->img_scale = (uint8_t)scale;
    return n;
}

vqe_node_t * vqe_image_opaque(vqe_node_t * parent, const uint32_t * pixels,
                              int32_t w, int32_t h)
{
    vqe_node_t * n = vqe_image_rgba(parent, pixels, w, h, 1);
    if(n) n->img_mode = 3;
    return n;
}

void vqe_node_set_range(vqe_node_t * n, int32_t min, int32_t max)
{
    if(!n) return;
    n->min = min;
    n->max = max;
    if(n->value < min) n->value = min;
    if(n->value > max) n->value = max;
}

void vqe_node_align(vqe_node_t * n, vqe_align_t hor, vqe_align_t ver,
                    int16_t dx, int16_t dy)
{
    if(!n) return;
    n->flags |= VQE_FLAG_ABS;
    n->abs_h = (int16_t)hor;
    n->abs_v = (int16_t)ver;
    n->abs_dx = dx;
    n->abs_dy = dy;
}

void vqe_node_set_pos(vqe_node_t * n, int16_t x, int16_t y)
{
    if(!n) return;
    n->flags |= VQE_FLAG_ABS;
    n->abs_h = VQE_ALIGN_START;
    n->abs_v = VQE_ALIGN_START;
    n->abs_dx = x;
    n->abs_dy = y;
}

void vqe_node_set_opa(vqe_node_t * n, uint8_t opa)
{
    if(n) n->style.opa = opa;
}

void vqe_node_set_path(vqe_node_t * n, vqe_path_t * path,
                       int32_t view_w, int32_t view_h)
{
    if(!n) return;
    if(n->path && n->path != path) vqe_path_free(n->path);
    n->kind = VQE_NODE_PATH;
    n->path = path;
    n->path_w = view_w;
    n->path_h = view_h;
}

vqe_node_t * vqe_path_node(vqe_node_t * parent, vqe_path_t * path,
                           int32_t view_w, int32_t view_h, vqe_color_t tint)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;
    /* The fill colour lives in bg, but the node itself draws no box. */
    n->style.bg = tint;
    n->style.bg_opa = 0;
    vqe_node_set_path(n, path, view_w, view_h);
    return n;
}

void vqe_node_set_multiline(vqe_node_t * n, bool on)
{
    if(!n) return;
    if(on) n->flags |= VQE_FLAG_MULTILINE;
    else   n->flags &= ~VQE_FLAG_MULTILINE;
}

vqe_node_t * vqe_textarea(vqe_node_t * parent, const char * placeholder,
                          vqe_font_t * font, vqe_color_t ink)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;
    n->kind = VQE_NODE_TEXTAREA;
    n->font = font;
    n->style.text = ink;
    n->flags |= VQE_FLAG_CLICKABLE;
    if(placeholder) snprintf(n->placeholder, sizeof(n->placeholder), "%s", placeholder);
    return n;
}

vqe_node_t * vqe_picker(vqe_node_t * parent, const char * options,
                        vqe_font_t * font, vqe_color_t ink)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;
    n->kind = VQE_NODE_PICKER;
    n->font = font;
    n->style.text = ink;
    n->flags |= VQE_FLAG_CLICKABLE;
    vqe_picker_set_options(n, options);
    return n;
}

void vqe_picker_set_options(vqe_node_t * n, const char * options)
{
    if(!n) return;
    n->options[0] = 0;
    if(options) snprintf(n->options, sizeof(n->options), "%s", options);
    vqe_picker_choose(n, 0);
}

void vqe_picker_choose(vqe_node_t * n, int32_t index)
{
    if(!n || n->kind != VQE_NODE_PICKER) return;

    int32_t count = 1;
    for(const char * p = n->options; *p; p++) if(*p == '\n') count++;
    if(index < 0) index = 0;
    if(index >= count) index = count - 1;

    n->value = index;

    const char * start = n->options;
    for(int32_t i = 0; i < index; i++) {
        while(*start && *start != '\n') start++;
        if(*start == '\n') start++;
    }

    int32_t len = 0;
    while(start[len] && start[len] != '\n'
          && len < VQE_TEXT_MAX - 1) len++;
    memcpy(n->text, start, (size_t)len);
    n->text[len] = 0;
}

int32_t vqe_picker_index(vqe_node_t * n)
{
    return n && n->kind == VQE_NODE_PICKER ? n->value : 0;
}

const char * vqe_picker_text(vqe_node_t * n)
{
    return n && n->kind == VQE_NODE_PICKER ? n->text : "";
}

vqe_node_t * vqe_button(vqe_node_t * parent, const char * label,
                        vqe_font_t * font, vqe_color_t bg, vqe_color_t ink,
                        int16_t radius)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->style.bg = bg;
    n->style.bg_opa = 255;
    n->style.radius = radius;
    vqe_style_pad_hor(&n->style, 16);
    vqe_style_pad_ver(&n->style, 10);
    n->flags |= VQE_FLAG_CLICKABLE;

    vqe_node_set_flow(n, VQE_FLOW_ROW, VQE_ALIGN_CENTER, VQE_ALIGN_CENTER, 0);
    vqe_label(n, label, font, ink);
    return n;
}

/*============================================================================
 * LAYOUT — SIZES
 *===========================================================================*/

#define MAX_CHILDREN 64

vqe_area_t vqe__content(vqe_node_t * node)
{
    vqe_area_t a;
    a.x1 = node->x + node->style.pad_left;
    a.y1 = node->y + node->style.pad_top;
    a.x2 = node->x + node->w - node->style.pad_right - 1;
    a.y2 = node->y + node->h - node->style.pad_bottom - 1;
    if(a.x2 < a.x1) a.x2 = a.x1 - 1;
    if(a.y2 < a.y1) a.y2 = a.y1 - 1;
    return a;
}

static int32_t horizontal_pad(const vqe_style_t * s)
{
    return s->pad_left + s->pad_right;
}

static int32_t vertical_pad(const vqe_style_t * s)
{
    return s->pad_top + s->pad_bottom;
}

static int32_t natural_w(vqe_node_t * n, int32_t avail_w);
static int32_t natural_h(vqe_node_t * n, int32_t w);
static int32_t natural_h_raw(vqe_node_t * n, int32_t w);
static int32_t child_count(vqe_node_t * n);
static void    place(vqe_node_t * n, int32_t x, int32_t y, int32_t w, int32_t h);

static int32_t natural_h(vqe_node_t * n, int32_t w)
{
    int32_t h = natural_h_raw(n, w);
    if(n->style.min_h > h) h = n->style.min_h;
    return h;
}

static int32_t natural_h_raw(vqe_node_t * n, int32_t w)
{
    const vqe_style_t * s = &n->style;
    if(s->h != VQE_SIZE_CONTENT) return s->h;
    int32_t inner_w = w - horizontal_pad(s);
    if(inner_w < 0) inner_w = 0;

    switch(n->kind) {
        case VQE_NODE_LABEL: {
            const char * starts[64];
            int32_t lens[64];
            int32_t lines = (!s->wrap || !n->font) ? 1
                            : vqe__font_wrap(n->font, n->text, inner_w,
                                             starts, lens, 64);
            if(lines <= 0) lines = 1;
            int32_t lh = n->font ? vqe_font_line_height(n->font) : 0;
            return lines * lh + (lines - 1) * s->line_space + vertical_pad(s);
        }
        case VQE_NODE_TEXTAREA: {
            int32_t lh = n->font ? vqe_font_line_height(n->font) : 16;
            if(n->flags & VQE_FLAG_MULTILINE) {
                const char * starts[64];
                int32_t lens[64];
                int32_t lines = n->font
                    ? vqe__font_wrap(n->font, n->text[0] ? n->text : " ",
                                     inner_w, starts, lens, 64) : 1;
                if(lines <= 0) lines = 1;
                return lines * lh + (lines - 1) * s->line_space + vertical_pad(s);
            }
            return lh + vertical_pad(s);
        }
        case VQE_NODE_PICKER: {
            int32_t lh = n->font ? vqe_font_line_height(n->font) : 16;
            return lh + 8 + vertical_pad(s);
        }
        case VQE_NODE_BAR:    return 10 + vertical_pad(s);
        case VQE_NODE_SLIDER: return 20 + vertical_pad(s);
        case VQE_NODE_SWITCH: return 30 + vertical_pad(s);
        case VQE_NODE_CHECKBOX: {
            int32_t lh = n->font ? vqe_font_line_height(n->font) : 16;
            return (lh > 20 ? lh : 20) + vertical_pad(s);
        }
        case VQE_NODE_ARC:    return (w > 0 ? w : 120) + vertical_pad(s);
        case VQE_NODE_CHART:  return 120 + vertical_pad(s);
        case VQE_NODE_IMAGE: {
            int32_t sc = n->img_scale > 0 ? n->img_scale : 1;
            return n->img_h * sc + vertical_pad(s);
        }
        case VQE_NODE_PATH:
            return (n->path_h > 0 ? n->path_h : 24) + vertical_pad(s);
        default: break;
    }

    /* Plain container. A row is as tall as its tallest child. */
    int32_t total = 0;

    if(n->flow == VQE_FLOW_ROW) {
        for(vqe_node_t * c = n->first; c; c = c->next) {
            if(c->flags & VQE_FLAG_ABS) continue;
            int32_t cw = natural_w(c, inner_w);
            int32_t ch = natural_h(c, cw) + c->style.margin_top
                         + c->style.margin_bottom;
            if(ch > total) total = ch;
        }
    }
    else {
        int32_t count = 0;
        for(vqe_node_t * c = n->first; c; c = c->next) {
            if(c->flags & VQE_FLAG_ABS) continue;
            int32_t cw = natural_w(c, inner_w);
            int32_t ch = natural_h(c, cw);
            total += ch + c->style.margin_top + c->style.margin_bottom;
            count++;
        }
        if(count > 1) total += n->gap * (count - 1);
    }

    return total + vertical_pad(s);
}

/** Number of direct children. */
static int32_t child_count(vqe_node_t * n)
{
    int32_t count = 0;
    for(vqe_node_t * c = n->first; c; c = c->next) count++;
    return count;
}

static int32_t natural_w(vqe_node_t * n, int32_t avail_w)
{
    const vqe_style_t * s = &n->style;

    if(s->w_pct > 0) return avail_w * s->w_pct / 100;
    if(s->w != VQE_SIZE_CONTENT) return s->w;

    switch(n->kind) {
        case VQE_NODE_LABEL: {
            int32_t tw = n->font ? vqe_font_width(n->font, n->text, avail_w) : 0;
            int32_t len = (int32_t)strlen(n->text);
            if(len > 0) tw += s->letter_space * (len - 1);
            return tw + horizontal_pad(s);
        }
        case VQE_NODE_TEXTAREA:
            return avail_w > 0 ? avail_w : 200;
        case VQE_NODE_PICKER: {
            int32_t tw = n->font ? vqe_font_width(n->font, n->text, 0) : 0;
            return tw + 28 + horizontal_pad(s);
        }
        case VQE_NODE_BAR:
        case VQE_NODE_SLIDER:
        case VQE_NODE_CHART:
            return avail_w > 0 ? avail_w : 100;
        case VQE_NODE_SWITCH:
            return 52 + horizontal_pad(s);
        case VQE_NODE_CHECKBOX: {
            int32_t tw = n->font ? vqe_font_width(n->font, n->text, 0) : 0;
            return 24 + tw + horizontal_pad(s);
        }
        case VQE_NODE_ARC:
            return s->h != VQE_SIZE_CONTENT ? s->h : 120;
        case VQE_NODE_IMAGE: {
            int32_t sc = n->img_scale > 0 ? n->img_scale : 1;
            return n->img_w * sc + horizontal_pad(s);
        }
        case VQE_NODE_PATH:
            return (n->path_w > 0 ? n->path_w : 24) + horizontal_pad(s);
        default:
            break;
    }

    int32_t inner_w = avail_w - horizontal_pad(s);
    if(inner_w < 0) inner_w = 0;

    if(n->flow == VQE_FLOW_ROW) {
        int32_t total = 0, count = 0;
        for(vqe_node_t * c = n->first; c; c = c->next) {
            total += natural_w(c, inner_w) + c->style.margin_left
                     + c->style.margin_right;
            count++;
        }
        if(count > 1) total += n->gap * (count - 1);
        return total + horizontal_pad(s);
    }

    int32_t widest = 0;
    for(vqe_node_t * c = n->first; c; c = c->next) {
        int32_t cw = natural_w(c, inner_w) + c->style.margin_left
                     + c->style.margin_right;
        if(cw > widest) widest = cw;
    }
    return widest + horizontal_pad(s);
}

/*============================================================================
 * LAYOUT — PLACEMENT
 *===========================================================================*/

static void place_abs(vqe_node_t * n, vqe_area_t box)
{
    int32_t content_w = vqe_area_w(box);
    int32_t content_h = vqe_area_h(box);

    for(vqe_node_t * c = n->first; c; c = c->next) {
        if(!(c->flags & VQE_FLAG_ABS)) continue;

        int32_t aw = c->style.w_pct > 0 ? content_w * c->style.w_pct / 100
                                        : natural_w(c, content_w);
        int32_t ah = natural_h(c, aw);
        if(c->style.h_pct > 0) ah = content_h * c->style.h_pct / 100;

        int32_t ax = c->abs_h == VQE_ALIGN_CENTER ? box.x1 + (content_w - aw) / 2
                     : c->abs_h == VQE_ALIGN_END  ? box.x1 + content_w - aw
                     : box.x1;
        int32_t ay = c->abs_v == VQE_ALIGN_CENTER ? box.y1 + (content_h - ah) / 2
                     : c->abs_v == VQE_ALIGN_END  ? box.y1 + content_h - ah
                     : box.y1;

        place(c, ax + c->abs_dx, ay + c->abs_dy, aw, ah);
    }
}

static void place(vqe_node_t * n, int32_t x, int32_t y, int32_t w, int32_t h)
{
    if(!n) return;
    if(n->style.min_w > 0 && w < n->style.min_w) w = n->style.min_w;
    if(n->style.min_h > 0 && h < n->style.min_h) h = n->style.min_h;
    if(w < 0) w = 0;
    if(h < 0) h = 0;

    n->x = x;
    n->y = y;
    n->w = w;
    n->h = h;

    vqe_area_t box = vqe__content(n);
    int32_t content_w = vqe_area_w(box);
    int32_t content_h = vqe_area_h(box);

    if(n->flow == VQE_FLOW_NONE) {
        int32_t cx = box.x1, cy = box.y1;
        for(vqe_node_t * c = n->first; c; c = c->next) {
            if(c->flags & VQE_FLAG_ABS) continue;
            int32_t cw = natural_w(c, content_w);
            int32_t ch = natural_h(c, cw);
            if(c->style.h_pct > 0) ch = content_h * c->style.h_pct / 100;
            place(c, cx + c->style.margin_left, cy + c->style.margin_top, cw, ch);
        }
        place_abs(n, box);
        /* Scrollable absolute layouts (e.g. settings rows) need the real
         * bounds of their children, not just the viewport height. */
        int32_t mh = content_h;
        if(n->flags & VQE_FLAG_SCROLL) {
            for(vqe_node_t * c = n->first; c; c = c->next) {
                if(c->flags & VQE_FLAG_HIDDEN) continue;
                if(c->y + c->h - box.y1 > mh) mh = c->y + c->h - box.y1;
            }
        }
        n->content_h = mh;
        return;
    }

    /* Collect direct children (a fixed cap keeps the code simple). */
    vqe_node_t * kids[MAX_CHILDREN];
    int32_t cw[MAX_CHILDREN], ch[MAX_CHILDREN];
    int32_t count = 0;

    for(vqe_node_t * c = n->first; c && count < MAX_CHILDREN; c = c->next) {
        if(c->flags & VQE_FLAG_ABS) continue;
        kids[count] = c;
        cw[count] = natural_w(c, content_w);
        ch[count] = natural_h(c, cw[count]);
        if(c->style.h_pct > 0) ch[count] = content_h * c->style.h_pct / 100;
        count++;
    }

    int32_t total = 0;
    int32_t grow_count = 0;

    if(n->flow == VQE_FLOW_ROW) {
        for(int32_t i = 0; i < count; i++) {
            total += cw[i] + kids[i]->style.margin_left + kids[i]->style.margin_right;
            if(kids[i]->style.grow) grow_count++;
        }
        total += n->gap * (count > 1 ? count - 1 : 0);

        int32_t free_space = content_w - total;
        if(free_space < 0) free_space = 0;

        if(grow_count > 0) {
            int32_t share = free_space / grow_count;
            for(int32_t i = 0; i < count; i++) {
                if(kids[i]->style.grow) cw[i] += share;
            }
            free_space = 0;
        }

        int32_t x_pos = box.x1;
        int32_t gap = n->gap;

        if(n->main_align == VQE_ALIGN_CENTER)      x_pos += free_space / 2;
        else if(n->main_align == VQE_ALIGN_END)    x_pos += free_space;
        else if(n->main_align == VQE_ALIGN_BETWEEN && count > 1)
            gap += free_space / (count - 1);

        int32_t max_bottom = box.y1;

        for(int32_t i = 0; i < count; i++) {
            vqe_node_t * c = kids[i];
            int32_t cy = box.y1 + c->style.margin_top;
            int32_t target_h = ch[i];

            if(n->cross_align == VQE_ALIGN_STRETCH) {
                target_h = content_h - c->style.margin_top
                           - c->style.margin_bottom;
            }
            else if(n->cross_align == VQE_ALIGN_CENTER) {
                cy = box.y1 + (content_h - (ch[i] + c->style.margin_top
                                            + c->style.margin_bottom)) / 2
                     + c->style.margin_top;
            }
            else if(n->cross_align == VQE_ALIGN_END) {
                cy = box.y1 + content_h - ch[i] - c->style.margin_bottom;
            }

            place(c, x_pos + c->style.margin_left, cy, cw[i], target_h);

            x_pos += cw[i] + c->style.margin_left + c->style.margin_right + gap;
            if(c->y + c->h > max_bottom) max_bottom = c->y + c->h;
        }

        n->content_h = max_bottom - box.y1;
    }
    else { /* VQE_FLOW_COLUMN */
        for(int32_t i = 0; i < count; i++) {
            total += ch[i] + kids[i]->style.margin_top + kids[i]->style.margin_bottom;
            if(kids[i]->style.grow) grow_count++;
        }
        total += n->gap * (count > 1 ? count - 1 : 0);

        int32_t free_space = content_h - total;
        if(free_space < 0) free_space = 0;

        if(grow_count > 0) {
            int32_t share = free_space / grow_count;
            for(int32_t i = 0; i < count; i++) {
                if(kids[i]->style.grow) ch[i] += share;
            }
            free_space = 0;
        }

        int32_t y_pos = box.y1;
        int32_t gap = n->gap;

        if(n->main_align == VQE_ALIGN_CENTER)      y_pos += free_space / 2;
        else if(n->main_align == VQE_ALIGN_END)    y_pos += free_space;
        else if(n->main_align == VQE_ALIGN_BETWEEN && count > 1)
            gap += free_space / (count - 1);

        int32_t max_right = box.x1;
        int32_t used = 0;

        for(int32_t i = 0; i < count; i++) {
            vqe_node_t * c = kids[i];
            int32_t cx = box.x1 + c->style.margin_left;
            int32_t target_w = cw[i];

            if(n->cross_align == VQE_ALIGN_STRETCH) {
                target_w = content_w - c->style.margin_left
                           - c->style.margin_right;
            }
            else if(n->cross_align == VQE_ALIGN_CENTER) {
                cx = box.x1 + (content_w - (cw[i] + c->style.margin_left
                                            + c->style.margin_right)) / 2
                     + c->style.margin_left;
            }
            else if(n->cross_align == VQE_ALIGN_END) {
                cx = box.x1 + content_w - cw[i] - c->style.margin_right;
            }

            place(c, cx, y_pos + c->style.margin_top, target_w, ch[i]);

            y_pos += ch[i] + c->style.margin_top + c->style.margin_bottom + gap;
            used += ch[i] + c->style.margin_top + c->style.margin_bottom + gap;
            if(c->x + c->w > max_right) max_right = c->x + c->w;
        }

        n->content_h = used > 0 ? used - gap : 0;
    }

    /* Absolutely placed children sit on top of the flow. */
    place_abs(n, box);

    /* Scrolling. */
    if(n->flags & VQE_FLAG_SCROLL) {
        int32_t max_scroll = n->content_h - content_h;
        if(max_scroll < 0) max_scroll = 0;
        if(n->scroll_y < 0) n->scroll_y = 0;
        if(n->scroll_y > max_scroll) n->scroll_y = max_scroll;
    }
    else {
        n->scroll_y = 0;
    }
}

void vqe_layout(vqe_node_t * root, int32_t w, int32_t h)
{
    if(!root) return;
    place(root, 0, 0, w, h);
}

/*============================================================================
 * HIT TEST
 *===========================================================================*/

static bool node_clickable(vqe_node_t * n)
{
    if(n->flags & VQE_FLAG_CLICKABLE) return true;
    return n->kind == VQE_NODE_SLIDER || n->kind == VQE_NODE_SWITCH
           || n->kind == VQE_NODE_CHECKBOX || n->kind == VQE_NODE_TEXTAREA
           || n->kind == VQE_NODE_PICKER;
}

vqe_node_t * vqe_node_hit(vqe_node_t * root, int32_t x, int32_t y)
{
    if(!root || (root->flags & VQE_FLAG_HIDDEN)) return NULL;

    if(x < root->x || x >= root->x + root->w) return NULL;
    if(y < root->y || y >= root->y + root->h) return NULL;

    /* Children are drawn in order, so search backwards for the topmost. */
    vqe_node_t * child = root->last;
    while(child) {
        vqe_node_t * hit = vqe_node_hit(child, x, y + root->scroll_y);
        if(hit) return hit;
        child = child->prev;
    }

    if(node_clickable(root)) return root;
    return NULL;
}
