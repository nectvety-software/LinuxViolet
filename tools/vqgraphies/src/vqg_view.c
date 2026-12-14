/**
 * @file vqg_view.c
 * @brief Component implementations built from the node + paint vocabulary.
 */

#include "vqg/vqg_view.h"
#include "vqg/vqg_node.h"
#include "vqg/vqg_paint.h"
#include "vqg/vqg_skin.h"
#include "vqg_look.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*============================================================================
 * SHARED HELPERS
 *===========================================================================*/

static vqg_node_t * group(vqg_node_t * parent)
{
    vqg_node_t * n = vqg_node_new(parent);
    if(!n) return NULL;
    vqg_node_width(n, VQG_PCT(100));
    vqg_node_height(n, VQG_FIT_CONTENT);
    return n;
}

static vqg_node_t * row(vqg_node_t * parent, int32_t gap, vqg_align_t main)
{
    vqg_node_t * n = group(parent);
    if(!n) return NULL;
    vqg_node_flow(n, VQG_FLOW_ROW, main, VQG_ALIGN_CENTER, gap);
    return n;
}

static vqg_node_t * column(vqg_node_t * parent, int32_t gap)
{
    vqg_node_t * n = group(parent);
    if(!n) return NULL;
    vqg_node_column(n, gap);
    return n;
}

static void take_free_space(vqg_node_t * label)
{
    if(label) vqg_node_grow(label, true);
}

static void chip_say(vqg_node_t * chip, const char * text)
{
    if(!chip) return;
    if(chip->first) vqg_node_say(chip->first, text);
    else vqg_node_say(chip, text);
}

/* Change bindings for widgets the engine reports through on_change. */
typedef struct {
    vqg_node_t * widget;
    vqg_tap_cb_t cb;
    void       * user;
} change_binding_t;

static void change_shim(vqe_node_t * node, int32_t value, void * user)
{
    (void)value;
    change_binding_t * b = (change_binding_t *)user;
    if(b && b->cb) b->cb(node, b->user);
}

static void bind_change(vqg_node_t * widget, vqg_tap_cb_t cb, void * user)
{
    if(!widget || !cb) return;

    change_binding_t * b = (change_binding_t *)calloc(1, sizeof(*b));
    if(!b) return;
    b->widget = widget;
    b->cb = cb;
    b->user = user;

    vqe_node_set_change(widget, change_shim, b);
}

static vqg_color_t active_ink(vqg_node_t * action)
{
    return action ? action->style.text : vqg_color_of(VQG_ROLE_INK);
}

/*============================================================================
 * CARD
 *===========================================================================*/

vqg_card_view_t vqg_card_new(vqg_node_t * parent, const char * title,
                             const char * chip, vqg_tone_t tone)
{
    vqg_card_view_t card = { 0 };
    if(!parent) return card;

    card.root = vqg_node_surface(parent, VQG_DEPTH_RAISED);
    vqg_node_width(card.root, VQG_PCT(100));
    vqg_node_height(card.root, VQG_FIT_CONTENT);
    vqg_node_column(card.root, 0);
    vqg_node_pad(card.root, 0);

    if(title && title[0]) {
        card.header = row(card.root, vqg_gap(VQG_GAP_SM), VQG_ALIGN_BETWEEN);
        vqg_node_pad(card.header, vqg_gap(VQG_GAP_SM));
        vqg_node_pad_hor(card.header, vqg_gap(VQG_GAP_LG));

        card.title = vqg_node_text(card.header, title, VQG_TYPE_LABEL);
        take_free_space(card.title);

        if(chip && chip[0]) {
            card.trail = vqg_node_chip(card.header, chip, tone);
        }

        vqg_paint_divider_bottom(card.header);
    }

    card.body = column(card.root, vqg_gap(VQG_GAP_SM));
    vqg_node_pad(card.body, vqg_gap(VQG_GAP_MD));
    vqg_node_pad_hor(card.body, vqg_gap(VQG_GAP_LG));

    return card;
}

void vqg_card_set_title(vqg_card_view_t * card, const char * title)
{
    if(!card || !card->title) return;
    vqg_node_say(card->title, title ? title : "");
}

void vqg_card_set_chip(vqg_card_view_t * card, const char * text, vqg_tone_t tone)
{
    if(!card) return;

    if(!text || !text[0]) {
        if(card->trail) {
            vqg_node_drop(card->trail);
            card->trail = NULL;
        }
        return;
    }

    if(card->trail) {
        vqg_paint_chip(card->trail, tone);
        chip_say(card->trail, text);
        return;
    }

    if(!card->header) return;
    card->trail = vqg_node_chip(card->header, text, tone);
}

vqg_node_t * vqg_card_footer(vqg_card_view_t * card)
{
    if(!card || !card->root) return NULL;
    if(card->footer) return card->footer;

    card->footer = row(card->root, vqg_gap(VQG_GAP_SM), VQG_ALIGN_END);
    vqg_node_pad(card->footer, vqg_gap(VQG_GAP_MD));
    vqg_node_pad_hor(card->footer, vqg_gap(VQG_GAP_LG));
    vqg_paint_divider_top(card->footer);

    return card->footer;
}

/*============================================================================
 * DIALOG
 *===========================================================================*/

vqg_dialog_view_t vqg_dialog_new(vqg_node_t * parent, const char * title,
                                 const char * message)
{
    vqg_dialog_view_t dialog = { 0 };
    if(!parent) return dialog;

    dialog.root = vqg_node_surface(parent, VQG_DEPTH_FLOATING);
    vqg_node_width(dialog.root, VQG_PCT(100));
    vqg_node_height(dialog.root, VQG_FIT_CONTENT);
    vqg_node_column(dialog.root, vqg_gap(VQG_GAP_SM));
    vqg_node_pad(dialog.root, vqg_gap(VQG_GAP_LG));

    dialog.title = vqg_node_text(dialog.root, title ? title : "", VQG_TYPE_TITLE);
    vqg_node_fill_width(dialog.title);

    dialog.body = vqg_node_text(dialog.root, message ? message : "", VQG_TYPE_BODY);
    vqg_paint_text_as(dialog.body, VQG_TYPE_BODY, VQG_ROLE_INK_SOFT);
    vqg_node_fill_width(dialog.body);

    dialog.actions = row(dialog.root, vqg_gap(VQG_GAP_SM), VQG_ALIGN_END);
    return dialog;
}

vqg_node_t * vqg_dialog_action(vqg_dialog_view_t * dialog, const char * label,
                               vqg_action_t variant, vqg_tone_t tone)
{
    if(!dialog || !dialog->actions) return NULL;
    return vqg_node_action(dialog->actions, label, variant, tone);
}

/*============================================================================
 * LIST
 *===========================================================================*/

vqg_list_view_t vqg_list_new(vqg_node_t * parent, const char * title,
                             const char * empty_text)
{
    vqg_list_view_t list = { 0 };
    if(!parent) return list;

    vqg_card_view_t card = vqg_card_new(parent, title, NULL, VQG_TONE_NEUTRAL);
    list.root = card.root;
    list.body = card.body;

    vqg_node_pad(card.body, 0);

    if(empty_text && empty_text[0]) {
        list.empty = vqg_node_text(card.body, empty_text, VQG_TYPE_CAPTION);
        vqg_node_fill_width(list.empty);
        vqg_node_pad(list.empty, vqg_gap(VQG_GAP_MD));
        list.empty->style.text_align = VQE_TEXT_CENTER;
    }

    return list;
}

vqg_row_view_t vqg_list_add(vqg_list_view_t * list,
                            const char * lead_text,
                            const char * title,
                            const char * detail,
                            const char * tail_text,
                            vqg_tone_t tail_tone)
{
    vqg_row_view_t row_view = { 0 };
    if(!list || !list->body) return row_view;

    if(list->empty) {
        vqg_node_drop(list->empty);
        list->empty = NULL;
    }

    row_view.root = row(list->body, vqg_gap(VQG_GAP_MD), VQG_ALIGN_START);
    vqg_node_pad(row_view.root, vqg_gap(VQG_GAP_MD));
    vqg_node_pad_hor(row_view.root, vqg_gap(VQG_GAP_LG));
    vqg_paint_divider_bottom(row_view.root);

    if(lead_text && lead_text[0]) {
        row_view.lead = vqg_node_text(row_view.root, lead_text, VQG_TYPE_CAPTION);
        row_view.lead->style.text = vqg_color_of(VQG_ROLE_INK_FAINT);
    }

    vqg_node_t * stack = vqg_node_new(row_view.root);
    vqg_node_column(stack, 2);
    vqg_node_grow(stack, true);

    row_view.title = vqg_node_text(stack, title ? title : "", VQG_TYPE_BODY);
    vqg_paint_text_as(row_view.title, VQG_TYPE_BODY, VQG_ROLE_INK);

    if(detail && detail[0]) {
        row_view.detail = vqg_node_text(stack, detail, VQG_TYPE_CAPTION);
    }

    if(tail_text && tail_text[0]) {
        row_view.tail = vqg_node_chip(row_view.root, tail_text, tail_tone);
    }

    list->count++;
    return row_view;
}

void vqg_row_set_tail(vqg_row_view_t * row_view, const char * text, vqg_tone_t tone)
{
    if(!row_view) return;

    if(!text || !text[0]) {
        if(row_view->tail) {
            vqg_node_drop(row_view->tail);
            row_view->tail = NULL;
        }
        return;
    }

    if(row_view->tail) {
        vqg_paint_chip(row_view->tail, tone);
        chip_say(row_view->tail, text);
        return;
    }

    if(!row_view->root) return;
    row_view->tail = vqg_node_chip(row_view->root, text, tone);
}

void vqg_row_mark(vqg_row_view_t * row_view, bool selected)
{
    if(!row_view || !row_view->root) return;

    vqg_paint_mark(row_view->root, selected);
    if(!selected) vqg_paint_divider_bottom(row_view->root);
}

void vqg_list_clear(vqg_list_view_t * list)
{
    if(!list || !list->body) return;

    vqe_node_t * c = list->body->first;
    while(c) {
        vqe_node_t * next = c->next;
        vqg_node_drop(c);
        c = next;
    }

    list->count = 0;
    list->empty = NULL;
}

/*============================================================================
 * BUTTON
 *===========================================================================*/

vqg_button_view_t vqg_button_new(vqg_node_t * parent, const char * glyph,
                                 const char * label, vqg_action_t variant,
                                 vqg_tone_t tone)
{
    vqg_button_view_t button = { 0 };
    if(!parent) return button;

    button.root = vqg_node_action(parent, NULL, variant, tone);
    if(!button.root) return button;

    vqg_node_flow(button.root, VQG_FLOW_ROW, VQG_ALIGN_CENTER,
                  VQG_ALIGN_CENTER, vqg_gap(VQG_GAP_XS) + 2);

    vqg_color_t ink = active_ink(button.root);

    if(glyph && glyph[0]) {
        button.icon = vqe_label(button.root, glyph,
                                vqg_face(VQG_TYPE_LABEL), ink);
        if(button.icon) button.icon->style.wrap = false;
    }

    button.label = vqe_label(button.root, label ? label : "",
                             vqg_face(VQG_TYPE_LABEL), ink);
    if(button.label) button.label->style.wrap = false;
    return button;
}

void vqg_button_set_label(vqg_button_view_t * button, const char * label)
{
    if(!button || !button->label) return;
    vqg_node_say(button->label, label ? label : "");
}

void vqg_button_set_style(vqg_button_view_t * button, vqg_action_t variant,
                          vqg_tone_t tone)
{
    if(!button || !button->root) return;

    vqg_paint_action(button->root, variant, tone);
    vqg_color_t ink = active_ink(button->root);
    if(button->label) button->label->style.text = ink;
    if(button->icon)  button->icon->style.text = ink;
}

void vqg_button_set_enabled(vqg_button_view_t * button, bool enabled)
{
    if(!button || !button->root) return;

    if(enabled) {
        button->root->flags |= VQE_FLAG_CLICKABLE;
        const vqg_look_t * look = vqg__look_peek(button->root);
        if(look) vqg__look_apply(button->root, look);
    }
    else {
        button->root->flags &= ~VQE_FLAG_CLICKABLE;
        button->root->style.bg = vqg_color_of(VQG_ROLE_SURFACE_LO);
        button->root->style.text = vqg_color_of(VQG_ROLE_INK_FAINT);
    }
}

void vqg_button_on_tap(vqg_button_view_t * button, vqg_tap_cb_t cb, void * user)
{
    if(!button || !button->root) return;
    vqg_node_on_tap(button->root, cb, user);
}

/*============================================================================
 * TEXT BOX
 *===========================================================================*/

vqg_textbox_view_t vqg_textbox_new(vqg_node_t * parent, const char * caption,
                                   const char * placeholder, const char * glyph,
                                   const char * hint, bool multiline)
{
    vqg_textbox_view_t box = { 0 };
    if(!parent) return box;

    box.root = column(parent, vqg_gap(VQG_GAP_XS) + 2);

    if(caption && caption[0]) {
        box.caption = vqg_node_text(box.root, caption, VQG_TYPE_CAPTION);
    }

    vqg_node_t * shell = row(box.root, vqg_gap(VQG_GAP_SM), VQG_ALIGN_START);
    vqg_paint_input_row(shell);

    if(glyph && glyph[0]) {
        box.glyph = vqg_node_text(shell, glyph, VQG_TYPE_BODY);
        box.glyph->style.text = vqg_color_of(VQG_ROLE_INK_FAINT);
    }

    box.field = vqe_textarea(shell, placeholder,
                             vqg_face(VQG_TYPE_BODY),
                             vqg_color_of(VQG_ROLE_INK));
    if(box.field) {
        box.field->style.bg_opa = 0;
        box.field->style.border_w = 0;
        box.field->style.accent = vqg_color_of(VQG_ROLE_ACCENT);
        vqe_style_pad(&box.field->style, 0);
        box.field->style.grow = true;
        int32_t lh = vqg_face(VQG_TYPE_BODY)
                     ? vqe_font_line_height(vqg_face(VQG_TYPE_BODY)) : 18;

        if(multiline) {
            vqe_node_set_multiline(box.field, true);
            box.field->style.wrap = true;
            vqg_node_height(box.field, lh * 3 + 6);
        }
        else {
            vqg_node_height(box.field, lh);
        }
    }

    if(hint && hint[0]) {
        box.hint = vqg_node_text(shell, hint, VQG_TYPE_CAPTION);
        box.hint->style.text = vqg_color_of(VQG_ROLE_INK_FAINT);
    }

    return box;
}

const char * vqg_textbox_text(const vqg_textbox_view_t * box)
{
    return box && box->field ? box->field->text : "";
}

void vqg_textbox_set_text(vqg_textbox_view_t * box, const char * text)
{
    if(!box || !box->field) return;
    vqg_node_say(box->field, text ? text : "");
}

void vqg_textbox_mask(vqg_textbox_view_t * box, bool masked)
{
    if(box && box->field) box->field->masked = masked;
}

void vqg_textbox_set_invalid(vqg_textbox_view_t * box, bool invalid)
{
    if(!box || !box->field) return;

    vqg_color_t edge = invalid ? vqg_color_of(VQG_ROLE_NEGATIVE)
                       : vqg_color_of(VQG_ROLE_HAIRLINE);

    vqg_node_t * shell = box->field->parent;
    if(shell) {
        shell->style.border = edge;
        shell->style.border_w = (int16_t)(invalid
            ? vqg_metric(VQG_STROKE_THICK) : vqg_metric(VQG_STROKE_HAIR));
    }

    if(box->caption) {
        box->caption->style.text = invalid ? vqg_color_of(VQG_ROLE_NEGATIVE)
                                           : vqg_color_of(VQG_ROLE_INK_SOFT);
    }
}

void vqg_textbox_on_change(vqg_textbox_view_t * box, vqg_tap_cb_t cb, void * user)
{
    if(!box || !box->field) return;
    bind_change(box->field, cb, user);
}

/*============================================================================
 * PICKER
 *===========================================================================*/

vqg_picker_view_t vqg_picker_new(vqg_node_t * parent, const char * caption,
                                 const char * options)
{
    vqg_picker_view_t picker = { 0 };
    if(!parent) return picker;

    picker.root = column(parent, vqg_gap(VQG_GAP_XS) + 2);

    if(caption && caption[0]) {
        picker.caption = vqg_node_text(picker.root, caption, VQG_TYPE_CAPTION);
    }

    picker.field = vqe_picker(picker.root, options ? options : "",
                              vqg_face(VQG_TYPE_BODY),
                              vqg_color_of(VQG_ROLE_INK));
    if(picker.field) {
        vqg_node_width(picker.field, VQG_PCT(100));
        vqg_paint_picker(picker.field);
    }

    return picker;
}

uint32_t vqg_picker_index(const vqg_picker_view_t * picker)
{
    return picker && picker->field ? (uint32_t)vqe_picker_index(picker->field) : 0;
}

void vqg_picker_choose(vqg_picker_view_t * picker, uint32_t index)
{
    if(picker && picker->field) vqe_picker_choose(picker->field, (int32_t)index);
}

void vqg_picker_text(const vqg_picker_view_t * picker, char * buf, uint32_t size)
{
    if(!picker || !picker->field || !buf || size == 0) return;
    snprintf(buf, size, "%s", vqe_picker_text(picker->field));
}

void vqg_picker_set_options(vqg_picker_view_t * picker, const char * options)
{
    if(!picker || !picker->field) return;
    vqe_picker_set_options(picker->field, options ? options : "");
}

/*============================================================================
 * TOGGLE
 *===========================================================================*/

vqg_toggle_view_t vqg_toggle_new(vqg_node_t * parent, const char * title,
                                 const char * detail, bool on)
{
    vqg_toggle_view_t toggle = { 0 };
    if(!parent) return toggle;

    toggle.root = row(parent, vqg_gap(VQG_GAP_MD), VQG_ALIGN_BETWEEN);
    vqg_node_pad(toggle.root, vqg_gap(VQG_GAP_SM));

    vqg_node_t * stack = vqg_node_new(toggle.root);
    vqg_node_column(stack, 2);
    vqg_node_grow(stack, true);

    toggle.title = vqg_node_text(stack, title ? title : "", VQG_TYPE_BODY);
    vqg_paint_text_as(toggle.title, VQG_TYPE_BODY, VQG_ROLE_INK);

    if(detail && detail[0]) {
        toggle.detail = vqg_node_text(stack, detail, VQG_TYPE_CAPTION);
    }

    toggle.sw = vqe_switch(toggle.root);
    if(toggle.sw) {
        vqe_node_set_size(toggle.sw, 52, 30);
        vqg_paint_switch(toggle.sw, VQG_TONE_ACCENT);
        vqe_node_set_checked(toggle.sw, on);
    }

    return toggle;
}

bool vqg_toggle_is_on(const vqg_toggle_view_t * toggle)
{
    return toggle && toggle->sw && vqe_node_checked(toggle->sw);
}

void vqg_toggle_set(vqg_toggle_view_t * toggle, bool on)
{
    if(toggle && toggle->sw) vqe_node_set_checked(toggle->sw, on);
}

void vqg_toggle_on_change(vqg_toggle_view_t * toggle, vqg_toggle_cb_t cb, void * user)
{
    if(!toggle || !toggle->sw) return;
    vqg_node_on_toggle(toggle->sw, cb, user);
}

/*============================================================================
 * CHECK ROW
 *===========================================================================*/

vqg_check_view_t vqg_check_new(vqg_node_t * parent, const char * label, bool on)
{
    vqg_check_view_t check = { 0 };
    if(!parent) return check;

    check.root = vqe_checkbox(parent, label ? label : "",
                              vqg_face(VQG_TYPE_BODY), on);
    if(check.root) {
        vqg_node_width(check.root, VQG_PCT(100));
        vqg_paint_checkbox(check.root, VQG_TONE_ACCENT);
        vqe_node_set_checked(check.root, on);
    }
    return check;
}

void vqg_check_set_label(vqg_check_view_t * check, const char * label)
{
    if(check && check->root) vqg_node_say(check->root, label ? label : "");
}

const char * vqg_check_label(const vqg_check_view_t * check)
{
    return check && check->root ? check->root->text : "";
}

bool vqg_check_is_on(const vqg_check_view_t * check)
{
    return check && check->root && vqe_node_checked(check->root);
}

void vqg_check_set(vqg_check_view_t * check, bool on)
{
    if(check && check->root) vqe_node_set_checked(check->root, on);
}

void vqg_check_on_change(vqg_check_view_t * check, vqg_toggle_cb_t cb, void * user)
{
    if(!check || !check->root) return;
    vqg_node_on_toggle(check->root, cb, user);
}

/*============================================================================
 * SLIDE
 *===========================================================================*/

static void slide_readout(vqg_slide_view_t * slide, int32_t value)
{
    if(!slide || !slide->readout) return;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", (int)value);
    vqg_node_say(slide->readout, buf);
}

static void slide_shim(vqe_node_t * node, int32_t value, void * user)
{
    (void)node;
    vqg_node_t * label = (vqg_node_t *)user;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", (int)value);
    if(label) vqg_node_say(label, buf);
}

vqg_slide_view_t vqg_slide_new(vqg_node_t * parent, const char * caption,
                               int32_t min, int32_t max, int32_t value)
{
    vqg_slide_view_t slide = { 0 };
    if(!parent) return slide;

    slide.root = column(parent, vqg_gap(VQG_GAP_XS) + 2);

    vqg_node_t * head = row(slide.root, 0, VQG_ALIGN_BETWEEN);

    slide.caption = vqg_node_text(head, caption ? caption : "", VQG_TYPE_CAPTION);
    take_free_space(slide.caption);

    slide.readout = vqg_node_text(head, "0", VQG_TYPE_LABEL);
    vqg_paint_text_as(slide.readout, VQG_TYPE_LABEL, VQG_ROLE_INK);

    slide.slider = vqe_slider(slide.root);
    if(slide.slider) {
        vqg_node_width(slide.slider, VQG_PCT(100));
        vqg_node_height(slide.slider, 20);
        vqe_node_set_range(slide.slider, min, max);
        vqe_node_set_value(slide.slider, value);
        vqg_paint_slider(slide.slider, VQG_TONE_ACCENT);
        vqe_node_set_change(slide.slider, slide_shim, slide.readout);
    }

    slide_readout(&slide, value);
    return slide;
}

int32_t vqg_slide_value(const vqg_slide_view_t * slide)
{
    return slide && slide->slider ? slide->slider->value : 0;
}

void vqg_slide_set(vqg_slide_view_t * slide, int32_t value)
{
    if(!slide || !slide->slider) return;
    vqe_node_set_value(slide->slider, value);
    slide_readout(slide, value);
}

void vqg_slide_on_change(vqg_slide_view_t * slide, vqg_tap_cb_t cb, void * user)
{
    if(!slide || !slide->slider) return;
    bind_change(slide->slider, cb, user);
}

/*============================================================================
 * METER
 *===========================================================================*/

static void meter_show(vqg_node_t * bar, vqg_node_t * readout, const char * reading)
{
    if(!bar || !readout) return;

    if(reading) {
        vqg_node_say(readout, reading);
        return;
    }

    int32_t span = bar->max - bar->min;
    int32_t pct = span > 0 ? (bar->value - bar->min) * 100 / span : 0;

    char buf[24];
    snprintf(buf, sizeof(buf), "%d%%", (int)pct);
    vqg_node_say(readout, buf);
}

vqg_meter_view_t vqg_meter_new(vqg_node_t * parent, const char * caption,
                               int32_t min, int32_t max, int32_t value,
                               vqg_tone_t tone)
{
    vqg_meter_view_t meter = { 0 };
    if(!parent) return meter;

    meter.root = column(parent, vqg_gap(VQG_GAP_XS) + 2);

    vqg_node_t * head = row(meter.root, 0, VQG_ALIGN_BETWEEN);

    meter.caption = vqg_node_text(head, caption ? caption : "", VQG_TYPE_CAPTION);
    take_free_space(meter.caption);

    meter.readout = vqg_node_text(head, "0%", VQG_TYPE_LABEL);
    vqg_paint_text_as(meter.readout, VQG_TYPE_LABEL, VQG_ROLE_INK);

    meter.bar = vqe_bar(meter.root);
    if(meter.bar) {
        vqg_node_width(meter.bar, VQG_PCT(100));
        vqg_node_height(meter.bar, 10);
        vqe_node_set_range(meter.bar, min, max);
        vqe_node_set_value(meter.bar, value);
        vqg_paint_meter(meter.bar, tone);
    }

    meter_show(meter.bar, meter.readout, NULL);
    return meter;
}

int32_t vqg_meter_value(const vqg_meter_view_t * meter)
{
    return meter && meter->bar ? meter->bar->value : 0;
}

void vqg_meter_set(vqg_meter_view_t * meter, int32_t value,
                   const char * reading)
{
    if(!meter || !meter->bar) return;

    if(value < meter->bar->min) value = meter->bar->min;
    if(value > meter->bar->max) value = meter->bar->max;

    vqe_node_set_value(meter->bar, value);
    meter_show(meter->bar, meter->readout, reading);
}

/*============================================================================
 * BADGE / AVATAR / DIVIDER / SPACER
 *===========================================================================*/

vqg_node_t * vqg_badge_new(vqg_node_t * parent, const char * text, vqg_tone_t tone)
{
    return vqg_node_chip(parent, text, tone);
}

vqg_avatar_view_t vqg_avatar_new(vqg_node_t * parent, const char * initials,
                                 int32_t size, vqg_tone_t tone)
{
    vqg_avatar_view_t avatar = { 0 };
    if(!parent) return avatar;

    avatar.root = vqg_node_new(parent);
    vqg_node_size(avatar.root, size, size);
    vqg_paint_wash(avatar.root, tone);
    avatar.root->style.radius = 100;
    vqg_node_flow(avatar.root, VQG_FLOW_ROW, VQG_ALIGN_CENTER,
                  VQG_ALIGN_CENTER, 0);

    avatar.initials = vqg_node_text(avatar.root, initials ? initials : "?",
                                    size >= 44 ? VQG_TYPE_LABEL
                                               : VQG_TYPE_CAPTION);
    avatar.initials->style.text = avatar.root->style.text;
    avatar.initials->style.text_align = VQE_TEXT_CENTER;
    return avatar;
}

vqg_node_t * vqg_divider_new(vqg_node_t * parent)
{
    return vqg_node_rule(parent);
}

vqg_node_t * vqg_spacer_new(vqg_node_t * parent, vqg_metric_t gap)
{
    if(!parent) return NULL;

    vqg_node_t * n = vqg_node_new(parent);
    vqg_node_width(n, VQG_PCT(100));
    vqg_node_height(n, vqg_gap(gap));
    return n;
}
