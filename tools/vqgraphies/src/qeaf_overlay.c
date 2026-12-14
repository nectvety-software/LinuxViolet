/**
 * @file qeaf_overlay.c
 * @brief Dialog, bottom sheet, navigation bar, status bar, context menu.
 */

#include "qeaf_internal.h"

#include <string.h>

/*============================================================================
 * DIALOG
 *===========================================================================*/

qeaf_dialog_t qeaf_dialog(vqe_node_t * parent, const char * title,
                          const char * message)
{
    qeaf_dialog_t d;
    memset(&d, 0, sizeof(d));
    if(!parent) return d;

    const qeaf_theme_t * t = qeaf_theme();

    d.scrim = qeaf__scrim(parent);
    if(!d.scrim) return d;

    d.card = qeaf__surface(d.scrim, t->surface, t->radius + 2, 18, true);
    d.card->style.w_pct = 84;
    d.card->style.w = VQE_SIZE_CONTENT;
    vqe_node_align(d.card, VQE_ALIGN_CENTER, VQE_ALIGN_CENTER, 0, 0);
    vqe_node_set_flow(d.card, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, 10);

    d.title = qeaf__text(d.card, title, 19, t->text);
    d.message = qeaf__text(d.card, message, 13, t->muted);
    if(d.message) d.message->style.wrap = true;

    d.actions = qeaf__row(d.card, 8);
    d.actions->style.w_pct = 100;
    d.actions->main_align = VQE_ALIGN_END;
    d.actions->flow = VQE_FLOW_ROW;

    qeaf__fade_in(d.card);
    qeaf__base(&d.base, d.card, d.card, d.card, QEAF_SIZE_MD, false);
    return d;
}

void qeaf_dialog_action(qeaf_dialog_t * d, const char * label,
                        qeaf_variant_t variant, qeaf_tap_cb_t cb, void * user)
{
    if(!d || !d->actions) return;
    qeaf_button_t b = qeaf_button(d->actions, label, variant, QEAF_SIZE_SM);
    if(cb) qeaf__on_tap(b.base.root, cb, user);
}

void qeaf_dialog_close(qeaf_dialog_t * d)
{
    if(!d || !d->scrim) return;
    vqe_node_delete(d->scrim);
    d->scrim = NULL;
    d->card = NULL;
    d->base.root = NULL;
}

/*============================================================================
 * BOTTOM SHEET
 *===========================================================================*/

qeaf_bottom_sheet_t qeaf_bottom_sheet(vqe_node_t * parent,
                                      const char * title)
{
    qeaf_bottom_sheet_t s;
    memset(&s, 0, sizeof(s));
    if(!parent) return s;

    const qeaf_theme_t * t = qeaf_theme();

    s.scrim = qeaf__scrim(parent);
    if(!s.scrim) return s;

    s.sheet = qeaf__surface(s.scrim, t->surface, t->radius + 4, qeaf__px(16), true);
    s.sheet->style.w_pct = 100;
    s.sheet->style.h_pct = 55;
    s.sheet->style.bg = t->surface_hi;
    vqe_node_align(s.sheet, VQE_ALIGN_CENTER, VQE_ALIGN_END, 0, 0);
    vqe_node_set_flow(s.sheet, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, qeaf__px(10));
    s.sheet->flags |= VQE_FLAG_SCROLL;

    vqe_node_t * grip_row = qeaf__row(s.sheet, 0);
    grip_row->style.w_pct = 100;
    grip_row->flow = VQE_FLOW_ROW;
    grip_row->main_align = VQE_ALIGN_CENTER;

    vqe_node_t * grip = vqe_node_new(grip_row);
    grip->style.w = qeaf__px(40);
    grip->style.h = qeaf__px(4);
    grip->style.radius = qeaf__px(2);
    grip->style.bg = vqe_mix(t->surface_lo, t->border, 50);
    grip->style.bg_opa = 255;

    s.title = qeaf__text(s.sheet, title, 19, t->text);

    s.body = qeaf__col(s.sheet, 8);
    s.body->style.w_pct = 100;

    qeaf__fade_in(s.sheet);
    qeaf__base(&s.base, s.sheet, s.body, s.sheet, QEAF_SIZE_MD, false);
    return s;
}

void qeaf_bottom_sheet_close(qeaf_bottom_sheet_t * s)
{
    if(!s || !s->scrim) return;
    vqe_node_delete(s->scrim);
    s->scrim = NULL;
    s->sheet = NULL;
    s->base.root = NULL;
}

/*============================================================================
 * NAVIGATION BAR
 *===========================================================================*/

qeaf_navigation_bar_t qeaf_navigation_bar(vqe_node_t * parent,
                                          const char * title,
                                          const char * back_glyph)
{
    qeaf_navigation_bar_t n;
    memset(&n, 0, sizeof(n));
    if(!parent) return n;

    const qeaf_theme_t * t = qeaf_theme();

    n.bar = vqe_node_new(parent);
    n.bar->style.w_pct = 100;
    n.bar->style.h = qeaf__px(56);
    n.bar->style.bg = t->surface;
    n.bar->style.bg_opa = 255;
    n.bar->style.border = t->border;
    n.bar->style.border_w = t->border_w;
    n.bar->style.border_side = VQE_SIDE_BOTTOM;
    n.bar->style.pad_left = n.bar->style.pad_right = qeaf__px(12);
    vqe_node_set_flow(n.bar, VQE_FLOW_ROW, VQE_ALIGN_START,
                      VQE_ALIGN_CENTER, qeaf__px(8));

    n.back = qeaf__text(n.bar, back_glyph, 20, t->text);
    n.back->style.w = qeaf__px(36);
    n.back->style.text_align = VQE_TEXT_CENTER;
    n.back->flags |= VQE_FLAG_CLICKABLE;

    n.title = qeaf__text(n.bar, title, 17, t->text);
    n.title->style.grow = true;
    n.title->style.text_align = VQE_TEXT_CENTER;

    n.actions = qeaf__row(n.bar, 8);

    qeaf__base(&n.base, n.bar, n.actions, n.bar, QEAF_SIZE_MD, false);
    return n;
}

void qeaf_navigation_bar_set_title(qeaf_navigation_bar_t * n,
                                   const char * title)
{
    if(n && n->title) vqe_node_set_text(n->title, title ? title : "");
}

void qeaf_navigation_bar_on_back(qeaf_navigation_bar_t * n, qeaf_tap_cb_t cb,
                                 void * user)
{
    if(n && n->back) qeaf__on_tap(n->back, cb, user);
}

void qeaf_navigation_bar_action(qeaf_navigation_bar_t * n, const char * glyph,
                                qeaf_tap_cb_t cb, void * user)
{
    if(!n || !n->actions) return;
    qeaf_icon_button_t b = qeaf_icon_button(n->actions, glyph,
                                            QEAF_VARIANT_GHOST,
                                            QEAF_SIZE_SM);
    if(cb) qeaf__on_tap(b.base.root, cb, user);
}

/*============================================================================
 * STATUS BAR
 *===========================================================================*/

qeaf_status_bar_t qeaf_status_bar(vqe_node_t * parent, const char * clock,
                                  const char * status)
{
    qeaf_status_bar_t s;
    memset(&s, 0, sizeof(s));
    if(!parent) return s;

    const qeaf_theme_t * t = qeaf_theme();

    s.bar = vqe_node_new(parent);
    s.bar->style.w_pct = 100;
    s.bar->style.h = qeaf__px(26);
    s.bar->style.bg = t->canvas;
    s.bar->style.bg_opa = 255;
    s.bar->style.pad_left = s.bar->style.pad_right = qeaf__px(14);
    vqe_node_set_flow(s.bar, VQE_FLOW_ROW, VQE_ALIGN_BETWEEN,
                      VQE_ALIGN_CENTER, qeaf__px(8));

    s.clock = qeaf__text(s.bar, clock, 12, t->text);
    s.status = qeaf__text(s.bar, status, 12, t->muted);

    qeaf__base(&s.base, s.bar, s.bar, s.bar, QEAF_SIZE_SM, false);
    return s;
}

void qeaf_status_bar_set(qeaf_status_bar_t * s, const char * clock,
                         const char * status)
{
    if(!s) return;
    if(s->clock) vqe_node_set_text(s->clock, clock ? clock : "");
    if(s->status) vqe_node_set_text(s->status, status ? status : "");
}

/*============================================================================
 * CONTEXT MENU
 *===========================================================================*/

static void menu_item_shim(vqe_node_t * item, void * user)
{
    vqe_node_t * scrim = (vqe_node_t *)user;
    qeaf__tap_fire(item);
    if(scrim) vqe_node_delete(scrim);
}

qeaf_context_menu_t qeaf_context_menu(vqe_node_t * parent, int32_t x,
                                      int32_t y)
{
    qeaf_context_menu_t m;
    memset(&m, 0, sizeof(m));
    if(!parent) return m;

    const qeaf_theme_t * t = qeaf_theme();

    m.scrim = qeaf__scrim(parent);
    if(!m.scrim) return m;
    m.scrim->user = m.scrim;
    m.scrim->on_tap = qeaf__dismiss;

    m.menu = qeaf__surface(m.scrim, t->surface_hi, t->radius, 6, true);
    m.menu->style.w = qeaf__px(220);
    m.menu->style.h = VQE_SIZE_CONTENT;
    vqe_node_set_pos(m.menu, (int16_t)x, (int16_t)y);
    vqe_node_set_flow(m.menu, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, 0);
    m.menu->style.opa = 255;

    m.body = m.menu;
    m.next_index = 0;
    qeaf__fade_in(m.menu);
    qeaf__base(&m.base, m.scrim, m.menu, m.menu, QEAF_SIZE_MD, false);
    return m;
}

void qeaf_context_item(qeaf_context_menu_t * m, const char * label,
                       qeaf_tone_t tone, qeaf_tap_cb_t cb, void * user)
{
    if(!m || !m->menu) return;

    const qeaf_theme_t * t = qeaf_theme();
    vqe_color_t ink = tone == QEAF_TONE_NEUTRAL ? t->text : qeaf__tone(tone);

    vqe_node_t * item = vqe_node_new(m->menu);
    item->style.w_pct = 100;
    item->style.h = qeaf__px(38);
    item->style.radius = qeaf__px(8);
    item->style.pad_left = item->style.pad_right = qeaf__px(10);
    item->flags |= VQE_FLAG_CLICKABLE;
    vqe_node_set_flow(item, VQE_FLOW_ROW, VQE_ALIGN_START,
                      VQE_ALIGN_CENTER, 8);

    qeaf__text(item, label, 14, ink);
    qeaf__pressed(item);

    item->value = m->next_index++;
    if(cb) qeaf__on_tap(item, cb, user);

    if(m->scrim) {
        item->user = m->scrim;
        item->on_tap = menu_item_shim;
    }
}

void qeaf_context_menu_close(qeaf_context_menu_t * m)
{
    if(!m || !m->scrim) return;
    vqe_node_delete(m->scrim);
    m->scrim = NULL;
    m->menu = NULL;
    m->base.root = NULL;
}
