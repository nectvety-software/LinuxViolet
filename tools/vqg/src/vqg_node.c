/**
 * @file vqg_node.c
 * @brief Structure: sheets, nodes, flow, placement, hooks, repaint walk.
 */

#include "vqg/vqg_node.h"
#include "vqg/vqg_skin.h"
#include "vqg/vqg_paint.h"
#include "vqg/vqg.h"
#include "vqg_look.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*============================================================================
 * SESSION STATE
 *===========================================================================*/

#define VQG_MAX_SHEETS 8

static vqg_sheet_t * s_sheet;
static vqg_sheet_t * s_sheets[VQG_MAX_SHEETS];
static int32_t       s_sheet_count;
static bool          s_begun;

/* Exposed for the paint layer. */
vqg_look_t * vqg__look(vqg_node_t * node);

/*============================================================================
 * HOOK STORAGE
 *===========================================================================*/

typedef struct {
    vqg_tap_cb_t     tap;
    vqg_toggle_cb_t  toggle;
    vqg_repaint_cb_t repaint;
    void           * tap_user;
    void           * toggle_user;
    void           * repaint_user;
} vqg_hooks_t;

typedef struct vqg_hook_rec {
    vqg_node_t         * node;
    vqg_hooks_t          hooks;
    struct vqg_hook_rec * next;
} vqg_hook_rec_t;

static vqg_hook_rec_t * s_hooks;

static vqg_hooks_t * hooks_of(vqg_node_t * node, bool create)
{
    for(vqg_hook_rec_t * r = s_hooks; r; r = r->next) {
        if(r->node == node) return &r->hooks;
    }
    if(!create) return NULL;

    vqg_hook_rec_t * r = (vqg_hook_rec_t *)calloc(1, sizeof(*r));
    if(!r) return NULL;
    r->node = node;
    r->next = s_hooks;
    s_hooks = r;
    return &r->hooks;
}

static void hooks_drop(vqg_node_t * node)
{
    vqg_hook_rec_t ** pp = &s_hooks;
    while(*pp) {
        if((*pp)->node == node) {
            vqg_hook_rec_t * dead = *pp;
            *pp = dead->next;
            free(dead);
            return;
        }
        pp = &(*pp)->next;
    }
}

/*============================================================================
 * REPAINT WALK
 *===========================================================================*/

static void repaint_node(vqg_node_t * node)
{
    const vqg_look_t * look = vqg__look_peek(node);
    if(look) vqg__look_apply(node, look);

    vqg_hooks_t * h = hooks_of(node, false);
    if(h && h->repaint) h->repaint(node, h->repaint_user);

    for(vqe_node_t * c = node->first; c; c = c->next) repaint_node(c);
}

void vqg__repaint_tree(vqg_node_t * root)
{
    if(root) {
        repaint_node(root);
        return;
    }
    for(int32_t i = 0; i < s_sheet_count; i++) repaint_node(s_sheets[i]);
    if(s_sheet) repaint_node(s_sheet);
}

/*============================================================================
 * NODE LIFECYCLE
 *===========================================================================*/

static void release_node_data(vqg_node_t * node)
{
    vqg__look_release(node);
    hooks_drop(node);

    vqe_node_t * c = node->first;
    while(c) {
        vqe_node_t * next = c->next;
        release_node_data(c);
        c = next;
    }
}

static vqg_node_t * base_node(vqg_node_t * parent)
{
    vqg_node_t * node = vqe_node_new(parent);
    if(!node) return NULL;
    node->flags &= ~VQE_FLAG_SCROLL;
    return node;
}

/*============================================================================
 * PUBLIC: SESSION
 *===========================================================================*/

vqg_sheet_t * vqg_begin(void)
{
    if(!s_begun) {
        s_begun = true;
        for(uint32_t i = 0; i < vqg_skin_preset_count(); i++)
            vqg_skin_enroll(vqg_skin_preset_at(i));
    }

    if(!s_sheet) s_sheet = vqg_sheet_new();
    return s_sheet;
}

vqg_sheet_t * vqg_sheet_new(void)
{
    vqg_sheet_t * sheet = base_node(NULL);
    if(!sheet) return NULL;

    vqe_node_set_size(sheet, VQE_SIZE_CONTENT, VQE_SIZE_CONTENT);
    vqe_node_set_pct(sheet, 100, 100);
    vqg_paint_canvas(sheet);
    vqg_node_column(sheet, 0);

    if(s_sheet_count < VQG_MAX_SHEETS) s_sheets[s_sheet_count++] = sheet;
    return sheet;
}

vqg_sheet_t * vqg_sheet_current(void)
{
    return s_sheet;
}

void vqg_sheet_present(vqg_sheet_t * sheet)
{
    if(!sheet) return;
    s_sheet = sheet;
    vqg_paint_canvas(sheet);
}

void vqg_sheet_dismiss(vqg_sheet_t * sheet)
{
    if(!sheet) return;

    for(int32_t i = 0; i < s_sheet_count; i++) {
        if(s_sheets[i] == sheet) {
            for(int32_t k = i; k + 1 < s_sheet_count; k++)
                s_sheets[k] = s_sheets[k + 1];
            s_sheet_count--;
            break;
        }
    }

    if(s_sheet == sheet) s_sheet = s_sheet_count ? s_sheets[s_sheet_count - 1] : NULL;

    release_node_data(sheet);
    vqe_node_delete(sheet);
}

/*============================================================================
 * PUBLIC: NODES
 *===========================================================================*/

vqg_node_t * vqg_node_new(vqg_node_t * parent)
{
    return parent ? base_node(parent) : NULL;
}

vqg_node_t * vqg_node_surface(vqg_node_t * parent, vqg_depth_t depth)
{
    if(!parent) return NULL;
    vqg_node_t * node = base_node(parent);
    if(node) vqg_paint_surface(node, depth);
    return node;
}

vqg_node_t * vqg_node_text(vqg_node_t * parent, const char * text, vqg_type_t role)
{
    if(!parent) return NULL;

    vqg_node_t * node = vqe_label(parent, text ? text : "",
                                  vqg_face(role), vqg_color_of(VQG_ROLE_INK));
    if(!node) return NULL;

    vqg_paint_text(node, role);
    return node;
}

void vqg_node_fill_width(vqg_node_t * node)
{
    if(!node) return;
    vqe_node_set_pct(node, 100, node->style.h_pct);
    node->style.wrap = true;
}

void vqg_node_wrap(vqg_node_t * node, bool wrap)
{
    if(node) node->style.wrap = wrap;
}

vqg_node_t * vqg_node_action(vqg_node_t * parent, const char * label,
                             vqg_action_t variant, vqg_tone_t tone)
{
    if(!parent) return NULL;

    vqg_node_t * node = base_node(parent);
    if(!node) return NULL;

    vqg_paint_action(node, variant, tone);
    vqe_node_set_size(node, VQE_SIZE_CONTENT, VQE_SIZE_CONTENT);
    node->flags |= VQE_FLAG_CLICKABLE;

    if(label) {
        vqe_node_set_flow(node, VQE_FLOW_ROW, VQE_ALIGN_CENTER,
                          VQE_ALIGN_CENTER, 0);
        vqg_node_t * text = vqe_label(node, label,
                                      vqg_face(VQG_TYPE_LABEL), node->style.text);
        if(text) {
            text->flags &= ~VQE_FLAG_CLICKABLE;
            text->style.wrap = false;
        }
    }

    return node;
}

vqg_node_t * vqg_node_chip(vqg_node_t * parent, const char * label, vqg_tone_t tone)
{
    if(!parent) return NULL;

    vqg_node_t * node = base_node(parent);
    if(!node) return NULL;

    vqg_paint_chip(node, tone);
    vqe_node_set_size(node, VQE_SIZE_CONTENT, VQE_SIZE_CONTENT);
    vqe_node_set_flow(node, VQE_FLOW_ROW, VQE_ALIGN_CENTER,
                      VQE_ALIGN_CENTER, 0);

    if(label) {
        vqe_label(node, label, vqg_face(VQG_TYPE_CAPTION), node->style.text);
    }

    return node;
}

vqg_node_t * vqg_node_rule(vqg_node_t * parent)
{
    if(!parent) return NULL;

    vqg_node_t * node = base_node(parent);
    if(!node) return NULL;

    node->style.w_pct = 100;
    node->style.w = VQE_SIZE_CONTENT;
    node->style.h = (int32_t)vqg_metric(VQG_STROKE_HAIR);
    node->style.h_pct = 0;
    vqg_paint_fill(node, VQG_ROLE_HAIRLINE);
    return node;
}

void vqg_node_drop(vqg_node_t * node)
{
    if(!node) return;
    release_node_data(node);
    vqe_node_delete(node);
}

void vqg_node_say(vqg_node_t * node, const char * text)
{
    if(node) vqe_node_set_text(node, text ? text : "");
}

void vqg_node_say_fmt(vqg_node_t * node, const char * fmt, ...)
{
    if(!node || !fmt) return;

    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    vqg_node_say(node, buf);
}

/*============================================================================
 * PUBLIC: GEOMETRY
 *===========================================================================*/

static bool is_pct(int32_t v)
{
    return v <= -1000 && v >= -1100;
}

static int32_t pct_of(int32_t v)
{
    return -1000 - v;
}

void vqg_node_size(vqg_node_t * node, int32_t w, int32_t h)
{
    if(!node) return;

    if(is_pct(w)) {
        node->style.w_pct = (int16_t)pct_of(w);
        node->style.w = VQE_SIZE_CONTENT;
    }
    else {
        node->style.w_pct = 0;
        node->style.w = w;
    }

    if(is_pct(h)) {
        node->style.h_pct = (int16_t)pct_of(h);
        node->style.h = VQE_SIZE_CONTENT;
    }
    else {
        node->style.h_pct = 0;
        node->style.h = h;
    }
}

void vqg_node_width(vqg_node_t * node, int32_t w)
{
    if(!node) return;

    if(is_pct(w)) {
        node->style.w_pct = (int16_t)pct_of(w);
        node->style.w = VQE_SIZE_CONTENT;
    }
    else {
        node->style.w_pct = 0;
        node->style.w = w;
    }
}

void vqg_node_height(vqg_node_t * node, int32_t h)
{
    if(!node) return;

    if(is_pct(h)) {
        node->style.h_pct = (int16_t)pct_of(h);
        node->style.h = VQE_SIZE_CONTENT;
    }
    else {
        node->style.h_pct = 0;
        node->style.h = h;
    }
}

void vqg_node_nip(vqg_node_t * node, int32_t all)
{
    if(!node) return;
    vqe_style_margin(&node->style, (int16_t)all);
}

void vqg_node_nip_hor(vqg_node_t * node, int32_t hor)
{
    if(!node) return;
    node->style.margin_left = node->style.margin_right = (int16_t)hor;
}

void vqg_node_nip_ver(vqg_node_t * node, int32_t ver)
{
    if(!node) return;
    node->style.margin_top = node->style.margin_bottom = (int16_t)ver;
}

void vqg_node_pad(vqg_node_t * node, int32_t all)
{
    if(!node) return;
    vqe_style_pad(&node->style, (int16_t)all);
}

void vqg_node_pad_hor(vqg_node_t * node, int32_t hor)
{
    if(!node) return;
    vqe_style_pad_hor(&node->style, (int16_t)hor);
}

void vqg_node_round(vqg_node_t * node, vqg_metric_t radius)
{
    if(!node) return;
    node->style.radius = (int16_t)vqg_radius(radius);
}

void vqg_node_scrolls(vqg_node_t * node, bool vertical)
{
    if(!node) return;
    if(vertical) node->flags |= VQE_FLAG_SCROLL;
    else         node->flags &= ~VQE_FLAG_SCROLL;
}

void vqg_node_clips(vqg_node_t * node, bool clip)
{
    (void)node;
    (void)clip;
    /* Children are always clipped to their parent's content box. */
}

void vqg_node_grow(vqg_node_t * node, bool grow)
{
    if(node) node->style.grow = grow;
}

/*============================================================================
 * PUBLIC: FLOW
 *===========================================================================*/

void vqg_node_flow(vqg_node_t * node, vqg_flow_t flow,
                   vqg_align_t main, vqg_align_t cross, int32_t gap)
{
    if(!node) return;

    vqe_align_t m = VQE_ALIGN_START;
    switch(main) {
        case VQG_ALIGN_CENTER:  m = VQE_ALIGN_CENTER; break;
        case VQG_ALIGN_END:     m = VQE_ALIGN_END; break;
        case VQG_ALIGN_BETWEEN: m = VQE_ALIGN_BETWEEN; break;
        default:                m = VQE_ALIGN_START; break;
    }

    vqe_align_t c = VQE_ALIGN_START;
    switch(cross) {
        case VQG_ALIGN_CENTER:  c = VQE_ALIGN_CENTER; break;
        case VQG_ALIGN_END:     c = VQE_ALIGN_END; break;
        case VQG_ALIGN_STRETCH: c = VQE_ALIGN_STRETCH; break;
        default:                c = VQE_ALIGN_START; break;
    }

    vqe_node_set_flow(node, flow == VQG_FLOW_ROW ? VQE_FLOW_ROW : VQE_FLOW_COLUMN,
                      m, c, (int16_t)gap);
}

void vqg_node_row(vqg_node_t * node, int32_t gap)
{
    vqg_node_flow(node, VQG_FLOW_ROW, VQG_ALIGN_START, VQG_ALIGN_CENTER, gap);
}

void vqg_node_column(vqg_node_t * node, int32_t gap)
{
    vqg_node_flow(node, VQG_FLOW_COLUMN, VQG_ALIGN_START, VQG_ALIGN_STRETCH, gap);
}

/*============================================================================
 * PUBLIC: PLACEMENT
 *===========================================================================*/

void vqg_node_trail(vqg_node_t * node, vqg_align_t trailing,
                    vqg_align_t vertical, int32_t dx, int32_t dy)
{
    if(!node) return;

    vqe_align_t h = trailing == VQG_ALIGN_END    ? VQE_ALIGN_END
                    : trailing == VQG_ALIGN_CENTER ? VQE_ALIGN_CENTER
                    : VQE_ALIGN_START;
    vqe_align_t v = vertical == VQG_ALIGN_END    ? VQE_ALIGN_END
                    : vertical == VQG_ALIGN_CENTER ? VQE_ALIGN_CENTER
                    : VQE_ALIGN_START;

    vqe_node_align(node, h, v, (int16_t)dx, (int16_t)dy);
}

void vqg_node_center(vqg_node_t * node)
{
    if(node) vqe_node_align(node, VQE_ALIGN_CENTER, VQE_ALIGN_CENTER, 0, 0);
}

/*============================================================================
 * PUBLIC: HOOKS
 *===========================================================================*/

static void tap_shim(vqe_node_t * node, void * user)
{
    (void)user;
    vqg_hooks_t * h = hooks_of(node, false);
    if(h && h->tap) h->tap(node, h->tap_user);
}

static void toggle_shim(vqe_node_t * node, int32_t value, void * user)
{
    (void)user;
    vqg_hooks_t * h = hooks_of(node, false);
    if(h && h->toggle) h->toggle(node, value != 0, h->toggle_user);
}

void vqg_node_on_tap(vqg_node_t * node, vqg_tap_cb_t cb, void * user)
{
    if(!node) return;
    vqg_hooks_t * h = hooks_of(node, true);
    if(!h) return;

    h->tap = cb;
    h->tap_user = user;
    vqe_node_set_tap(node, cb ? tap_shim : NULL, NULL);
}

void vqg_node_on_toggle(vqg_node_t * node, vqg_toggle_cb_t cb, void * user)
{
    if(!node) return;
    vqg_hooks_t * h = hooks_of(node, true);
    if(!h) return;

    h->toggle = cb;
    h->toggle_user = user;
    vqe_node_set_change(node, cb ? toggle_shim : NULL, NULL);
}

void vqg_node_on_repaint(vqg_node_t * node, vqg_repaint_cb_t cb, void * user)
{
    if(!node) return;
    vqg_hooks_t * h = hooks_of(node, true);
    if(!h) return;

    h->repaint = cb;
    h->repaint_user = user;
}

void vqg_node_clickable(vqg_node_t * node, bool on)
{
    if(!node) return;
    if(on) node->flags |= VQE_FLAG_CLICKABLE;
    else   node->flags &= ~VQE_FLAG_CLICKABLE;
}

void vqg_node_checkable(vqg_node_t * node, bool on)
{
    if(!node) return;
    if(on) node->flags |= VQE_FLAG_CLICKABLE;
}

bool vqg_node_checked(vqg_node_t * node)
{
    return node ? (node->flags & VQE_FLAG_CHECKED) != 0 : false;
}
