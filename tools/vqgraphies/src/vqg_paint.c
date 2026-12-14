/**
 * @file vqg_paint.c
 * @brief Painters + the per-node look record that makes re-skinning work.
 */

#include "vqg/vqg_paint.h"
#include "vqg/vqg_skin.h"
#include "vqg/vqg_node.h"
#include "vqg_look.h"

#include <stdlib.h>
#include <string.h>

const vqg_type_ramp_t * vqg__type_ramp(void);

/*============================================================================
 * LOOK STORAGE
 *===========================================================================*/

typedef struct vqg_look_rec {
    vqg_node_t         * node;
    vqg_look_t           look;
    struct vqg_look_rec * next;
} vqg_look_rec_t;

static vqg_look_rec_t * s_looks;

static vqg_look_rec_t * look_rec(vqg_node_t * node, bool create)
{
    for(vqg_look_rec_t * r = s_looks; r; r = r->next)
        if(r->node == node) return r;

    if(!create) return NULL;

    vqg_look_rec_t * r = (vqg_look_rec_t *)calloc(1, sizeof(*r));
    if(!r) return NULL;
    r->node = node;
    r->next = s_looks;
    s_looks = r;
    return r;
}

vqg_look_t * vqg__look(vqg_node_t * node)
{
    vqg_look_rec_t * r = look_rec(node, true);
    return r ? &r->look : NULL;
}

const vqg_look_t * vqg__look_peek(const vqg_node_t * node)
{
    vqg_look_rec_t * r = look_rec((vqg_node_t *)node, false);
    return r ? &r->look : NULL;
}

void vqg__look_release(vqg_node_t * node)
{
    vqg_look_rec_t ** pp = &s_looks;
    while(*pp) {
        if((*pp)->node == node) {
            vqg_look_rec_t * dead = *pp;
            *pp = dead->next;
            free(dead);
            return;
        }
        pp = &(*pp)->next;
    }
}

void vqg__look_clear(vqg_node_t * node)
{
    vqg_look_t * look = vqg__look(node);
    if(look) memset(look, 0, sizeof(*look));
}

/*============================================================================
 * SKIN HELPERS
 *===========================================================================*/

static bool skin_is_flat(void)     { return vqg_skin_current()->shape.flat; }
static bool skin_is_squared(void)  { return vqg_skin_current()->shape.squared; }

static int32_t radius_for(vqg_metric_t m)
{
    return skin_is_squared() ? 0 : vqg_radius(m);
}

static vqg_color_t hairline(void)
{
    return vqg_color_of(VQG_ROLE_HAIRLINE);
}

static vqg_color_t darken(vqg_color_t c, uint8_t amount)
{
    return vqe_mix(c, VQE_BLACK, amount);
}

static vqg_color_t accent_active(void)
{
    vqg_color_t a  = vqg_color_of(VQG_ROLE_ACCENT);
    vqg_color_t ah = vqg_color_of(VQG_ROLE_ACCENT_HI);
    return vqg_is_dark() ? vqe_mix(ah, a, 110) : a;
}

static void set_text_font(vqg_node_t * node, vqg_type_t role)
{
    const vqg_type_ramp_t * ramp = vqg__type_ramp();
    node->font = vqg_face(role);
    node->style.letter_space = ramp->letter_space[role];
    node->style.line_space = ramp->line_space[role];
}

/*============================================================================
 * SURFACES
 *===========================================================================*/

void vqg_paint_canvas(vqg_node_t * node)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->surface = VQG_LOOK_CANVAS;
        look->surface_arg = 0;
    }

    node->style.bg = vqg_color_of(VQG_ROLE_CANVAS);
    node->style.bg_opa = 255;
    node->style.radius = 0;
    node->style.border_w = 0;
    node->style.shadow_w = 0;
    node->style.shadow_opa = 0;
    vqe_style_pad(&node->style, 0);
}

void vqg_paint_surface(vqg_node_t * node, vqg_depth_t depth)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->surface = VQG_LOOK_SURFACE;
        look->surface_arg = (uint8_t)depth;
    }

    int32_t pad = vqg_gap(VQG_GAP_LG);
    vqg_color_t fill = vqg_color_of(VQG_ROLE_SURFACE);

    node->style.radius = (int16_t)radius_for(VQG_RADIUS_LG);
    node->style.border_w = 0;
    node->style.border_opa = 255;
    node->style.shadow_w = 0;
    node->style.shadow_opa = 0;

    switch(depth) {
        case VQG_DEPTH_SUNKEN:
            fill = vqg_color_of(VQG_ROLE_SURFACE_LO);
            node->style.radius = (int16_t)radius_for(VQG_RADIUS_MD);
            pad = vqg_gap(VQG_GAP_MD);
            break;

        case VQG_DEPTH_FLAT:
            fill = vqg_color_of(VQG_ROLE_SURFACE);
            pad = vqg_gap(VQG_GAP_MD);
            break;

        case VQG_DEPTH_FLOATING:
            fill = vqg_color_of(VQG_ROLE_SURFACE_HI);
            node->style.border_w = (int16_t)vqg_metric(VQG_STROKE_HAIR);
            node->style.border = hairline();
            break;

        case VQG_DEPTH_RAISED:
        default:
            break;
    }

    node->style.bg = fill;
    node->style.bg_opa = 255;

    if(depth == VQG_DEPTH_RAISED) {
        if(skin_is_flat()) {
            node->style.border_w = (int16_t)vqg_metric(VQG_STROKE_HAIR);
            node->style.border = hairline();
        }
        else {
            int32_t blur = vqg_metric(VQG_ELEV_MD);
            node->style.shadow_w = (uint8_t)blur;
            node->style.shadow_dy = (int16_t)(blur / 3);
            node->style.shadow_opa = (uint8_t)(vqg_is_dark() ? 140 : 32);
        }
    }
    else if(depth == VQG_DEPTH_FLOATING && !skin_is_flat()) {
        int32_t blur = vqg_metric(VQG_ELEV_LG);
        node->style.shadow_w = (uint8_t)blur;
        node->style.shadow_dy = (int16_t)(blur / 3);
        node->style.shadow_opa = (uint8_t)(vqg_is_dark() ? 140 : 32);
    }

    /* Children must not paint over the rounded corners. */
    if(node->style.radius > 0) node->flags |= VQE_FLAG_CLIP;

    if(depth == VQG_DEPTH_FLOATING && !skin_is_flat()) {
        node->style.bg2 = vqe_mix(fill, vqg_color_of(VQG_ROLE_INK),
                                  (uint8_t)(vqg_is_dark() ? 14 : 6));
        node->style.gradient = true;
    }

    vqe_style_pad(&node->style, (int16_t)pad);
}

void vqg_paint_fill(vqg_node_t * node, vqg_role_t role)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->surface = VQG_LOOK_FILL;
        look->surface_arg = (uint8_t)role;
    }

    node->style.bg = vqg_color_of(role);
    node->style.bg_opa = 255;
}

void vqg_paint_wash(vqg_node_t * node, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->surface = VQG_LOOK_TINT;
        look->surface_arg = (uint8_t)tone;
    }

    vqg_color_t fill, ink;
    vqg_tone_pair(tone, &fill, &ink);
    node->style.bg = fill;
    node->style.bg_opa = 255;
    node->style.text = ink;
}

/*============================================================================
 * INK
 *===========================================================================*/

static void apply_ink(vqg_node_t * node, vqg_type_t role, vqg_color_t colour)
{
    set_text_font(node, role);
    node->style.text = colour;
    node->style.wrap = false;
}

void vqg_paint_text(vqg_node_t * node, vqg_type_t role)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->ink = VQG_INK_ROLE;
        look->ink_role = (uint8_t)role;
        look->ink_color = (uint8_t)VQG_ROLE_INK;
    }

    vqg_role_t ink = (role == VQG_TYPE_CAPTION || role == VQG_TYPE_LABEL)
                     ? VQG_ROLE_INK_SOFT : VQG_ROLE_INK;
    apply_ink(node, role, vqg_color_of(ink));
}

void vqg_paint_text_as(vqg_node_t * node, vqg_type_t role, vqg_role_t ink)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->ink = VQG_INK_EXPLICIT;
        look->ink_role = (uint8_t)role;
        look->ink_color = (uint8_t)ink;
    }

    apply_ink(node, role, vqg_color_of(ink));
}

void vqg_paint_text_on(vqg_node_t * node, vqg_type_t role, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->ink = VQG_INK_TONE;
        look->ink_role = (uint8_t)role;
        look->ink_color = (uint8_t)tone;
    }

    vqg_color_t fill, ink;
    vqg_tone_pair(tone, &fill, &ink);
    apply_ink(node, role, ink);
}

/*============================================================================
 * STROKES
 *===========================================================================*/

static void apply_divider(vqg_node_t * node, uint8_t mode)
{
    node->style.border_w = (int16_t)vqg_metric(VQG_STROKE_HAIR);
    node->style.border = hairline();
    node->style.border_opa = 255;
    node->style.border_side = mode == 1 ? VQE_SIDE_TOP : VQE_SIDE_BOTTOM;
    node->style.radius = 0;
    node->style.bg_opa = 0;
}

void vqg_paint_divider_top(vqg_node_t * node)
{
    if(!node) return;
    vqg_look_t * look = vqg__look(node);
    if(look) look->divider = 1;
    apply_divider(node, 1);
}

void vqg_paint_divider_bottom(vqg_node_t * node)
{
    if(!node) return;
    vqg_look_t * look = vqg__look(node);
    if(look) look->divider = 2;
    apply_divider(node, 2);
}

void vqg_paint_border_none(vqg_node_t * node)
{
    if(!node) return;
    vqg_look_t * look = vqg__look(node);
    if(look) look->divider = 0;
    node->style.border_w = 0;
}

/*============================================================================
 * ACTIONS
 *===========================================================================*/

static void apply_action(vqg_node_t * node, vqg_action_t variant, vqg_tone_t tone)
{
    vqg_color_t fill, ink;
    vqg_tone_pair(tone, &fill, &ink);

    vqg_color_t solid = tone == VQG_TONE_ACCENT
                        ? vqg_color_of(VQG_ROLE_ACCENT) : fill;
    vqg_color_t on_solid = VQE_WHITE;

    node->style.bg_opa = 0;
    node->style.border_w = 0;
    node->style.border_opa = 255;
    node->style.radius = (int16_t)radius_for(VQG_RADIUS_MD);
    node->style.pad_left = node->style.pad_right = (int16_t)vqg_gap(VQG_GAP_LG);
    node->style.pad_top = node->style.pad_bottom = (int16_t)vqg_gap(VQG_GAP_SM);
    node->style.min_h = 44;
    node->style.w = VQE_SIZE_CONTENT;
    node->style.h = VQE_SIZE_CONTENT;
    node->style.shadow_w = 0;

    switch(variant) {
        case VQG_ACTION_OUTLINE:
            node->style.border_w = (int16_t)vqg_metric(VQG_STROKE_HAIR);
            node->style.border = hairline();
            node->style.text = vqg_color_of(VQG_ROLE_INK);
            node->style_pressed.bg = vqg_color_of(VQG_ROLE_SURFACE_HI);
            node->style_pressed.bg_opa = 255;
            break;

        case VQG_ACTION_GHOST:
            node->style.text = vqg_color_of(VQG_ROLE_INK_SOFT);
            node->style_pressed.bg = vqg_color_of(VQG_ROLE_SURFACE_LO);
            node->style_pressed.bg_opa = 255;
            break;

        case VQG_ACTION_SOLID:
        default: {
            /* Solid means the tone at full strength, with light ink. */
            vqg_color_t strong = tone == VQG_TONE_ACCENT
                                 ? vqg_color_of(VQG_ROLE_ACCENT) : ink;
            on_solid = vqg_is_dark() ? VQE_BLACK : VQE_WHITE;
            if(tone == VQG_TONE_ACCENT)
                on_solid = vqg_color_of(VQG_ROLE_ON_ACCENT);

            node->style.text = on_solid;
            node->style.bg = strong;
            node->style.bg_opa = 255;
            node->style_pressed.bg = darken(strong, 28);
            node->style_pressed.bg_opa = 255;
            break;
        }
    }
}

void vqg_paint_action(vqg_node_t * node, vqg_action_t variant, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->action = (uint8_t)variant + 1;
        look->action_tone = (uint8_t)tone;
        look->ink = VQG_INK_NONE;
    }

    apply_action(node, variant, tone);

    /* The label child keeps its own ink; re-sync it. */
    for(vqe_node_t * c = node->first; c; c = c->next) c->style.text = node->style.text;
}

/*============================================================================
 * CHIPS
 *===========================================================================*/

static void apply_chip(vqg_node_t * node, vqg_tone_t tone)
{
    vqg_color_t fill, ink;
    vqg_tone_pair(tone, &fill, &ink);

    node->style.bg = fill;
    node->style.bg_opa = 255;
    node->style.radius = (int16_t)(skin_is_squared() ? 0 : VQG_RADIUS_PILL);
    node->style.pad_left = node->style.pad_right = (int16_t)vqg_gap(VQG_GAP_SM);
    node->style.pad_top = node->style.pad_bottom = 3;
    node->style.text = ink;
    node->style.w = VQE_SIZE_CONTENT;
    node->style.h = VQE_SIZE_CONTENT;
    node->style.shadow_w = 0;
    node->font = vqg_face(VQG_TYPE_CAPTION);
    node->style.letter_space = 1;

    if(!skin_is_flat()) {
        node->style.border_w = 1;
        node->style.border = vqe_mix(fill, ink, 44);
        node->style.border_opa = 255;
    }

    for(vqe_node_t * c = node->first; c; c = c->next) {
        c->style.text = ink;
        c->style.wrap = false;
        c->font = vqg_face(VQG_TYPE_CAPTION);
    }
}

void vqg_paint_chip(vqg_node_t * node, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->chip = 1;
        look->chip_tone = (uint8_t)tone;
    }

    apply_chip(node, tone);
}

/*============================================================================
 * METERS
 *===========================================================================*/

static void apply_meter(vqg_node_t * node, vqg_tone_t tone)
{
    vqg_color_t fill, ink;
    vqg_tone_pair(tone, &fill, &ink);

    vqg_color_t bar = tone == VQG_TONE_ACCENT
                      ? vqe_mix(vqg_color_of(VQG_ROLE_ACCENT),
                                vqg_color_of(VQG_ROLE_ACCENT_HI), 165)
                      : ink;

    node->style.radius = (int16_t)(skin_is_squared() ? 0 : vqg_radius(VQG_RADIUS_PILL));
    node->style.border_w = 0;
    vqe_style_pad(&node->style, 0);
    node->style.bg = vqg_color_of(VQG_ROLE_SURFACE_LO);
    node->style.bg_opa = 255;
    node->style.track = node->style.bg;
    node->style.accent = bar;
}

void vqg_paint_meter(vqg_node_t * node, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->meter = 1;
        look->meter_tone = (uint8_t)tone;
    }

    apply_meter(node, tone);
}

/*============================================================================
 * SELECTION
 *===========================================================================*/

static void apply_mark(vqg_node_t * node, bool selected)
{
    if(!selected) {
        node->style.bg_opa = 0;
        node->style.border_w = 0;
        node->style.border_side = 0;
        return;
    }

    vqg_color_t accent  = vqg_color_of(VQG_ROLE_ACCENT);
    vqg_color_t surface = vqg_color_of(VQG_ROLE_SURFACE);

    node->style.bg = vqe_mix(accent, surface, 232);
    node->style.bg_opa = 255;
    node->style.border_side = VQE_SIDE_LEFT;
    node->style.border = accent;
    node->style.border_w = (int16_t)vqg_metric(VQG_STROKE_THICK);
    node->style.border_opa = 255;
}

void vqg_paint_mark(vqg_node_t * node, bool selected)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) look->mark = selected ? 1 : 0;

    apply_mark(node, selected);
}

/*============================================================================
 * FOCUS RING
 *===========================================================================*/

void vqg_paint_focus_ring(vqg_node_t * node, bool on)
{
    if(!node) return;

    if(on) {
        node->style.border = vqg_color_of(VQG_ROLE_ACCENT);
        node->style.border_w = (int16_t)vqg_metric(VQG_STROKE_THICK);
        node->style.border_opa = 200;
        node->style.border_side = 0;
    }
    else {
        node->style.border_w = 0;
    }
}

/*============================================================================
 * COMPOSITE WIDGETS
 *===========================================================================*/

void vqg_paint_slider(vqg_node_t * node, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->widget = VQG_WIDGET_SLIDER;
        look->widget_tone = (uint8_t)tone;
    }

    vqg_color_t fill, ink;
    vqg_tone_pair(tone, &fill, &ink);

    node->style.track = vqg_color_of(VQG_ROLE_SURFACE_LO);
    node->style.accent = tone == VQG_TONE_ACCENT ? accent_active() : ink;
    node->style.knob = vqg_color_of(VQG_ROLE_SURFACE_HI);
    node->style.radius = (int16_t)(skin_is_squared() ? 0 : 100);
    node->style.border_w = 0;
    vqe_style_pad(&node->style, 0);
}

void vqg_paint_switch(vqg_node_t * node, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->widget = VQG_WIDGET_SWITCH;
        look->widget_tone = (uint8_t)tone;
    }

    vqg_color_t on = tone == VQG_TONE_ACCENT ? accent_active()
                     : vqg_color_of(tone == VQG_TONE_POSITIVE ? VQG_ROLE_POSITIVE
                                     : tone == VQG_TONE_CAUTION ? VQG_ROLE_CAUTION
                                     : tone == VQG_TONE_NEGATIVE ? VQG_ROLE_NEGATIVE
                                     : VQG_ROLE_ACCENT);

    node->style.track = vqg_color_of(VQG_ROLE_SURFACE_LO);
    node->style.accent = on;
    node->style.knob = vqg_color_of(VQG_ROLE_SURFACE_HI);
    node->style.radius = (int16_t)(skin_is_squared() ? 0 : 100);
    node->style.border_w = 0;
    vqe_style_pad(&node->style, 0);
}

void vqg_paint_checkbox(vqg_node_t * node, vqg_tone_t tone)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) {
        look->widget = VQG_WIDGET_CHECKBOX;
        look->widget_tone = (uint8_t)tone;
    }

    node->style.accent = tone == VQG_TONE_ACCENT
                         ? accent_active()
                         : vqg_color_of(VQG_ROLE_POSITIVE);
    node->style.border = hairline();
    node->style.track = vqg_color_of(VQG_ROLE_SURFACE_LO);
    node->style.text = vqg_color_of(VQG_ROLE_INK);
    node->font = vqg_face(VQG_TYPE_BODY);
    node->style.bg_opa = 0;
    node->style.border_w = 0;
    vqe_style_pad(&node->style, 0);
}

static void apply_field(vqg_node_t * node)
{
    node->style.bg = vqg_color_of(VQG_ROLE_SURFACE_LO);
    node->style.bg_opa = 255;
    node->style.radius = (int16_t)radius_for(VQG_RADIUS_MD);
    node->style.border_w = (int16_t)vqg_metric(VQG_STROKE_HAIR);
    node->style.border = hairline();
    node->style.border_opa = 255;
    node->style.accent = vqg_color_of(VQG_ROLE_ACCENT);
    node->style.pad_top = node->style.pad_bottom = (int16_t)vqg_gap(VQG_GAP_SM);
    node->style.pad_left = node->style.pad_right = (int16_t)vqg_gap(VQG_GAP_MD);
}

void vqg_paint_field(vqg_node_t * node)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) look->widget = VQG_WIDGET_FIELD;

    apply_field(node);
    vqg_paint_field_ink(node);
}

void vqg_paint_field_ink(vqg_node_t * node)
{
    if(!node) return;
    node->font = vqg_face(VQG_TYPE_BODY);
    node->style.text = vqg_color_of(VQG_ROLE_INK);
}

void vqg_paint_input_row(vqg_node_t * node)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) look->widget = VQG_WIDGET_INPUT_ROW;

    apply_field(node);
}

void vqg_paint_picker(vqg_node_t * node)
{
    if(!node) return;

    vqg_look_t * look = vqg__look(node);
    if(look) look->widget = VQG_WIDGET_PICKER;

    apply_field(node);
    node->font = vqg_face(VQG_TYPE_BODY);
    node->style.text = vqg_color_of(VQG_ROLE_INK);
}

/*============================================================================
 * REPLAY
 *===========================================================================*/

void vqg__look_apply(vqg_node_t * node, const vqg_look_t * look)
{
    if(!node || !look) return;

    switch(look->surface) {
        case VQG_LOOK_CANVAS:
            vqg_paint_canvas(node);
            break;
        case VQG_LOOK_SURFACE:
            vqg_paint_surface(node, (vqg_depth_t)look->surface_arg);
            break;
        case VQG_LOOK_FILL:
            vqg_paint_fill(node, (vqg_role_t)look->surface_arg);
            break;
        case VQG_LOOK_TINT:
            vqg_paint_wash(node, (vqg_tone_t)look->surface_arg);
            break;
        default:
            break;
    }

    if(look->action)
        vqg_paint_action(node, (vqg_action_t)(look->action - 1),
                         (vqg_tone_t)look->action_tone);

    if(look->chip)
        vqg_paint_chip(node, (vqg_tone_t)look->chip_tone);

    if(look->meter)
        vqg_paint_meter(node, (vqg_tone_t)look->meter_tone);

    switch(look->widget) {
        case VQG_WIDGET_SLIDER:
            vqg_paint_slider(node, (vqg_tone_t)look->widget_tone);
            break;
        case VQG_WIDGET_SWITCH:
            vqg_paint_switch(node, (vqg_tone_t)look->widget_tone);
            break;
        case VQG_WIDGET_CHECKBOX:
            vqg_paint_checkbox(node, (vqg_tone_t)look->widget_tone);
            break;
        case VQG_WIDGET_FIELD:
            vqg_paint_field(node);
            break;
        case VQG_WIDGET_PICKER:
            vqg_paint_picker(node);
            break;
        case VQG_WIDGET_INPUT_ROW:
            vqg_paint_input_row(node);
            break;
        default:
            break;
    }

    if(look->divider == 1)      vqg_paint_divider_top(node);
    else if(look->divider == 2) vqg_paint_divider_bottom(node);

    if(look->mark) apply_mark(node, true);

    if(look->ink == VQG_INK_ROLE) {
        vqg_paint_text(node, (vqg_type_t)look->ink_role);
    }
    else if(look->ink == VQG_INK_EXPLICIT) {
        vqg_paint_text_as(node, (vqg_type_t)look->ink_role,
                          (vqg_role_t)look->ink_color);
    }
    else if(look->ink == VQG_INK_TONE) {
        vqg_paint_text_on(node, (vqg_type_t)look->ink_role,
                          (vqg_tone_t)look->ink_color);
    }
}
