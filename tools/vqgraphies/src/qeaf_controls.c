/**
 * @file qeaf_controls.c
 * @brief Slider, switch, checkbox and progress bar.
 */

#include "qeaf_internal.h"

#include <stdio.h>
#include <string.h>

/*============================================================================
 * SLIDER
 *===========================================================================*/

qeaf_slider_t qeaf_slider(vqe_node_t * parent, const char * label,
                          int32_t min, int32_t max, int32_t value)
{
    qeaf_slider_t s;
    memset(&s, 0, sizeof(s));
    if(!parent) return s;

    const qeaf_theme_t * t = qeaf_theme();

    s.base.root = qeaf__col(parent, 8);
    s.base.root->style.w_pct = 100;

    vqe_node_t * head = qeaf__row(s.base.root, 8);
    head->style.w_pct = 100;
    head->flow = VQE_FLOW_ROW;
    head->main_align = VQE_ALIGN_BETWEEN;

    s.label = qeaf__text(head, label, 12, t->muted);
    s.value = qeaf__text(head, "", 13, t->text);

    s.slider = vqe_slider(s.base.root);
    if(s.slider) {
        s.slider->style.w_pct = 100;
        s.slider->style.accent = t->accent;
        s.slider->style.track = vqe_mix(t->surface_lo, t->border, 40);
        s.slider->style.knob = t->surface_hi;
        vqe_node_set_range(s.slider, min, max);
        s.slider->value = value;
    }

    s.min = min;
    s.max = max;

    qeaf__base(&s.base, s.base.root, s.base.root, s.slider,
               QEAF_SIZE_MD, true);

    /* The readout follows the slider. */
    if(s.value) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d", (int)value);
        vqe_node_set_text(s.value, buf);
    }
    qeaf__slider_bind(s.slider, s.value, NULL, NULL);
    return s;
}

void qeaf_slider_set(qeaf_slider_t * s, int32_t value)
{
    if(!s || !s->slider) return;
    if(value < s->min) value = s->min;
    if(value > s->max) value = s->max;
    s->slider->value = value;
    if(s->value) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d", (int)value);
        vqe_node_set_text(s->value, buf);
    }
}

int32_t qeaf_slider_value(const qeaf_slider_t * s)
{
    return s && s->slider ? s->slider->value : 0;
}

void qeaf_slider_on_change(qeaf_slider_t * s, qeaf_value_cb_t cb, void * user)
{
    if(!s || !s->slider) return;
    qeaf__slider_bind(s->slider, s->value, cb, user);
}

/*============================================================================
 * SWITCH
 *===========================================================================*/

qeaf_switch_t qeaf_switch(vqe_node_t * parent, const char * label, bool on)
{
    qeaf_switch_t s;
    memset(&s, 0, sizeof(s));
    if(!parent) return s;

    const qeaf_theme_t * t = qeaf_theme();

    s.base.root = qeaf__row(parent, qeaf__px(12));
    s.base.root->style.w_pct = 100;
    s.base.root->style.h = qeaf__px(46);
    s.base.root->style.pad_left = s.base.root->style.pad_right = 2;
    s.base.root->flow = VQE_FLOW_ROW;
    s.base.root->main_align = VQE_ALIGN_BETWEEN;
    s.base.root->cross_align = VQE_ALIGN_CENTER;

    s.label = qeaf__text(s.base.root, label, 15, t->text);

    s.sw = vqe_switch(s.base.root);
    if(s.sw) {
        s.sw->style.accent = t->accent;
        s.sw->style.track = vqe_mix(t->surface_lo, t->border, 50);
        s.sw->style.knob = t->surface_hi;
        if(on) {
            s.sw->flags |= VQE_FLAG_CHECKED;
            s.sw->value = 1;
        }
    }

    qeaf__base(&s.base, s.base.root, s.base.root, s.sw,
               QEAF_SIZE_MD, true);
    return s;
}

bool qeaf_switch_is_on(const qeaf_switch_t * s)
{
    return s && s->sw && (s->sw->flags & VQE_FLAG_CHECKED);
}

void qeaf_switch_set(qeaf_switch_t * s, bool on)
{
    if(!s || !s->sw) return;
    if(on) s->sw->flags |= VQE_FLAG_CHECKED;
    else   s->sw->flags &= ~VQE_FLAG_CHECKED;
    s->sw->value = on ? 1 : 0;
}

void qeaf_switch_on_change(qeaf_switch_t * s, qeaf_value_cb_t cb, void * user)
{
    if(!s || !s->sw) return;
    qeaf__on_value(s->sw, cb, user);
}

/*============================================================================
 * CHECKBOX
 *===========================================================================*/

qeaf_checkbox_t qeaf_checkbox(vqe_node_t * parent, const char * label,
                              bool on)
{
    qeaf_checkbox_t c;
    memset(&c, 0, sizeof(c));
    if(!parent) return c;

    const qeaf_theme_t * t = qeaf_theme();

    c.box = vqe_checkbox(parent, label, qeaf__face(15), on);
    if(!c.box) return c;
    c.box->style.text = t->text;

    c.box->style.w_pct = 100;
    c.box->style.h = qeaf__px(44);
    c.box->style.accent = t->accent;
    c.box->style.bg = t->surface_hi;
    c.box->style.border = t->border;
    c.box->style.radius = qeaf__px(7);

    qeaf__base(&c.base, c.box, c.box, c.box, QEAF_SIZE_MD, true);
    return c;
}

bool qeaf_checkbox_is_on(const qeaf_checkbox_t * c)
{
    return c && c->box && (c->box->flags & VQE_FLAG_CHECKED);
}

void qeaf_checkbox_set(qeaf_checkbox_t * c, bool on)
{
    if(!c || !c->box) return;
    if(on) c->box->flags |= VQE_FLAG_CHECKED;
    else   c->box->flags &= ~VQE_FLAG_CHECKED;
    c->box->value = on ? 1 : 0;
}

void qeaf_checkbox_on_change(qeaf_checkbox_t * c, qeaf_value_cb_t cb,
                             void * user)
{
    if(c && c->box) qeaf__on_value(c->box, cb, user);
}

/*============================================================================
 * PROGRESS BAR
 *===========================================================================*/

qeaf_progress_t qeaf_progress(vqe_node_t * parent, const char * label,
                              int32_t min, int32_t max, int32_t value,
                              qeaf_tone_t tone)
{
    qeaf_progress_t p;
    memset(&p, 0, sizeof(p));
    if(!parent) return p;

    const qeaf_theme_t * t = qeaf_theme();

    p.base.root = qeaf__col(parent, 8);
    p.base.root->style.w_pct = 100;

    vqe_node_t * head = qeaf__row(p.base.root, 8);
    head->style.w_pct = 100;
    head->main_align = VQE_ALIGN_BETWEEN;
    head->flow = VQE_FLOW_ROW;

    p.label = qeaf__text(head, label, 12, t->muted);
    p.value = qeaf__text(head, "", 12, t->muted);

    p.bar = vqe_bar(p.base.root);
    if(p.bar) {
        p.bar->style.w_pct = 100;
        p.bar->style.accent = qeaf__tone(tone);
        p.bar->style.track = vqe_mix(t->surface_lo, t->border, 50);
        p.bar->style.radius = qeaf__px(6);
        vqe_node_set_range(p.bar, min, max);
        p.bar->value = value;
    }

    p.min = min;
    p.max = max;

    qeaf__base(&p.base, p.base.root, p.base.root, p.bar,
               QEAF_SIZE_MD, false);

    qeaf_progress_set(&p, value);
    return p;
}

void qeaf_progress_set(qeaf_progress_t * p, int32_t value)
{
    if(!p || !p->bar) return;
    if(value < p->min) value = p->min;
    if(value > p->max) value = p->max;
    p->bar->value = value;

    if(p->value && p->max > p->min) {
        char buf[24];
        int32_t pct = (value - p->min) * 100 / (p->max - p->min);
        snprintf(buf, sizeof(buf), "%d%%", (int)pct);
        vqe_node_set_text(p->value, buf);
    }
}
