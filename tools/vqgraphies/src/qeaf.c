/**
 * @file qeaf.c
 * @brief Theme, shared helpers, and the flat content components.
 */

#include "qeaf_internal.h"

#include <stdio.h>
#include <string.h>


#define QEAF_CBS 128

typedef struct {
    vqe_node_t *    node;
    vqe_node_t *    aux;      /* optional text readout for a value */
    qeaf_tap_cb_t   tap;
    qeaf_value_cb_t value;
    void *          user;
} qeaf_cb_t;

static qeaf_cb_t s_cbs[QEAF_CBS];

static qeaf_theme_t s_theme;
static bool         s_theme_ready;
static bool         s_animate = true;
static int32_t      s_scale = 100;

void qeaf_scale(int32_t pct)
{
    s_scale = pct > 0 ? pct : 100;
}

/*============================================================================
 * THEME
 *===========================================================================*/

qeaf_theme_t qeaf_theme_light(void)
{
    qeaf_theme_t t;
    memset(&t, 0, sizeof(t));
    t.dark = false;
    t.canvas = vqe_hex(0xF4F5F9);
    t.surface = vqe_hex(0xFFFFFF);
    t.surface_hi = vqe_hex(0xFFFFFF);
    t.surface_lo = vqe_hex(0xECEEF5);
    t.text = vqe_hex(0x111827);
    t.muted = vqe_hex(0x5B6474);
    t.faint = vqe_hex(0x8A90A2);
    t.border = vqe_hex(0xDDE1EA);
    t.accent = vqe_hex(0x4C6FFF);
    t.on_accent = vqe_hex(0xFFFFFF);
    t.positive = vqe_hex(0x1F9D63);
    t.caution = vqe_hex(0xB7791F);
    t.negative = vqe_hex(0xC0392B);
    t.on_negative = vqe_hex(0xFFFFFF);
    t.radius = 14;
    t.gap = 10;
    t.border_w = 1;
    return t;
}

qeaf_theme_t qeaf_theme_dark(void)
{
    qeaf_theme_t t = qeaf_theme_light();
    t.dark = true;
    t.canvas = vqe_hex(0x0E1116);
    t.surface = vqe_hex(0x151A21);
    t.surface_hi = vqe_hex(0x1B212A);
    t.surface_lo = vqe_hex(0x10141A);
    t.text = vqe_hex(0xF2F5FA);
    t.muted = vqe_hex(0xA6AFBF);
    t.faint = vqe_hex(0x6F7888);
    t.border = vqe_hex(0x2A3240);
    t.accent = vqe_hex(0x6C8CFF);
    t.on_accent = vqe_hex(0x0B0F16);
    t.positive = vqe_hex(0x35C987);
    t.caution = vqe_hex(0xE0A53A);
    t.negative = vqe_hex(0xF06A5E);
    t.on_negative = vqe_hex(0x140806);
    return t;
}

void qeaf_theme_use(const qeaf_theme_t * theme)
{
    if(!theme) return;
    s_theme = *theme;
    s_theme.radius = (int16_t)qeaf__px(theme->radius);
    s_theme.gap = (int16_t)qeaf__px(theme->gap);
    s_theme_ready = true;
}

const qeaf_theme_t * qeaf_theme(void)
{
    if(!s_theme_ready) {
        s_theme = qeaf_theme_light();
        s_theme_ready = true;
    }
    return &s_theme;
}

void qeaf_animations(bool on)
{
    s_animate = on;
}

/* Drop every node->callback entry. Hosts that rebuild their whole tree (a
 * phone shell, say) call this at the start of each rebuild; without it the
 * fixed slot table fills with dangling node pointers. */
void qeaf_forget_all(void)
{
    memset(s_cbs, 0, sizeof(s_cbs));
}

/*============================================================================
 * HELPERS
 *===========================================================================*/

static char s_font_dir[512] = "engine/fonts";

void qeaf_font_dir(const char * dir)
{
    if(!dir) return;
    snprintf(s_font_dir, sizeof(s_font_dir), "%s", dir);
}

vqe_font_t * qeaf__face(int px)
{
    px = qeaf__px(px);
    if(px < 8) px = 8;
    char path[640];
    snprintf(path, sizeof(path), "%s/Montserrat-Medium.ttf", s_font_dir);
    return vqe_font_open(path, px);
}

vqe_font_t * qeaf_font(int px)
{
    return qeaf__face(px);
}

vqe_color_t qeaf__tone(qeaf_tone_t tone)
{
    switch(tone) {
        case QEAF_TONE_ACCENT:   return qeaf_theme()->accent;
        case QEAF_TONE_POSITIVE: return qeaf_theme()->positive;
        case QEAF_TONE_CAUTION:  return qeaf_theme()->caution;
        case QEAF_TONE_NEGATIVE: return qeaf_theme()->negative;
        default:                 return qeaf_theme()->muted;
    }
}

vqe_color_t qeaf__mix(vqe_color_t a, vqe_color_t b, uint8_t t)
{
    return vqe_mix(a, b, t);
}

int32_t qeaf__px(int32_t px)
{
    return (px * s_scale + 50) / 100;
}

int32_t qeaf__height(qeaf_size_t size)
{
    return qeaf__px(size == QEAF_SIZE_SM ? 34 : size == QEAF_SIZE_LG ? 52 : 44);
}

int32_t qeaf__pad(qeaf_size_t size)
{
    return qeaf__px(size == QEAF_SIZE_SM ? 10 : size == QEAF_SIZE_LG ? 18 : 14);
}

int32_t qeaf__font(qeaf_size_t size)
{
    return size == QEAF_SIZE_SM ? 13 : size == QEAF_SIZE_LG ? 17 : 15;
}

vqe_node_t * qeaf__node(vqe_node_t * parent)
{
    return vqe_node_new(parent);
}

vqe_node_t * qeaf__surface(vqe_node_t * parent, vqe_color_t bg, int16_t radius,
                           int16_t pad, bool shadow)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(!n) return NULL;

    n->style.bg = bg;
    n->style.bg_opa = 255;
    n->style.radius = radius;
    n->style.border = qeaf_theme()->border;
    n->style.border_w = 0;
    n->style.border_opa = 255;
    if(pad > 0) vqe_style_pad(&n->style, pad);

    if(shadow && !qeaf_theme()->flat) {
        n->style.shadow_w = 14;
        n->style.shadow_dy = 4;
        n->style.shadow_opa = (uint8_t)(qeaf_theme()->dark ? 110 : 34);
    }
    return n;
}

vqe_node_t * qeaf__text(vqe_node_t * parent, const char * text, int px,
                        vqe_color_t ink)
{
    return vqe_label(parent, text ? text : "", qeaf__face(px), ink);
}

vqe_node_t * qeaf__row(vqe_node_t * parent, int16_t gap)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(n) vqe_node_set_flow(n, VQE_FLOW_ROW, VQE_ALIGN_START,
                            VQE_ALIGN_CENTER, gap);
    return n;
}

vqe_node_t * qeaf__col(vqe_node_t * parent, int16_t gap)
{
    vqe_node_t * n = vqe_node_new(parent);
    if(n) vqe_node_set_flow(n, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                            VQE_ALIGN_START, gap);
    return n;
}

void qeaf__pressed(vqe_node_t * n)
{
    if(!n) return;
    n->style_pressed = n->style;
    if(n->style.bg_opa == 0) {
        n->style_pressed.bg = qeaf_theme()->accent;
        n->style_pressed.bg_opa = 26;
    }
    else {
        n->style_pressed.bg = vqe_mix(n->style.bg,
                                      qeaf_theme()->dark ? VQE_WHITE
                                                         : VQE_BLACK, 18);
    }
}

void qeaf__tap_fire(vqe_node_t * node)
{
    for(int i = 0; i < QEAF_CBS; i++)
        if(s_cbs[i].node == node && s_cbs[i].tap) {
            s_cbs[i].tap(s_cbs[i].user);
            return;
        }
}

static void tap_shim(vqe_node_t * node, void * user)
{
    (void)user;
    qeaf__tap_fire(node);
}

static void value_shim(vqe_node_t * node, int32_t value, void * user)
{
    (void)user;
    for(int i = 0; i < QEAF_CBS; i++)
        if(s_cbs[i].node == node) {
            if(s_cbs[i].aux) {
                char buf[24];
                snprintf(buf, sizeof(buf), "%d", (int)value);
                vqe_node_set_text(s_cbs[i].aux, buf);
            }
            if(s_cbs[i].value) s_cbs[i].value(value, s_cbs[i].user);
            return;
        }
}

static qeaf_cb_t * cb_slot(vqe_node_t * n)
{
    for(int i = 0; i < QEAF_CBS; i++)
        if(s_cbs[i].node == n) return &s_cbs[i];
    for(int i = 0; i < QEAF_CBS; i++)
        if(!s_cbs[i].node) return &s_cbs[i];
    return &s_cbs[0];
}

void qeaf__on_tap(vqe_node_t * n, qeaf_tap_cb_t cb, void * user)
{
    if(!n || !cb) return;
    qeaf_cb_t * slot = cb_slot(n);
    slot->node = n;
    slot->tap = cb;
    slot->user = user;
    n->on_tap = tap_shim;
}

void qeaf__on_value(vqe_node_t * n, qeaf_value_cb_t cb, void * user)
{
    if(!n || !cb) return;
    qeaf_cb_t * slot = cb_slot(n);
    slot->node = n;
    slot->aux = NULL;
    slot->value = cb;
    slot->user = user;
    n->on_change = value_shim;
}

void qeaf__slider_bind(vqe_node_t * slider, vqe_node_t * value_label,
                       qeaf_value_cb_t cb, void * user)
{
    if(!slider) return;
    qeaf_cb_t * slot = cb_slot(slider);
    slot->node = slider;
    slot->aux = value_label;
    slot->value = cb;
    slot->user = user;
    slider->on_change = value_shim;
}

void qeaf__base(qeaf_base_t * c, vqe_node_t * root, vqe_node_t * body,
                vqe_node_t * main, qeaf_size_t size, bool interactive)
{
    c->root = root;
    c->body = body;
    c->main = main ? main : root;
    c->size = size;
    c->state = QEAF_STATE_NORMAL;
    c->interactive = interactive;
    if(c->main) c->look = c->main->style;
}

void qeaf__fade_in(vqe_node_t * n)
{
    if(!n || !s_animate) return;
    n->style.opa = 0;
    vqe_anim_fade(n, 255, 160);
}

vqe_node_t * qeaf__scrim(vqe_node_t * parent)
{
    vqe_node_t * s = vqe_node_new(parent);
    if(!s) return NULL;
    s->style.w_pct = 100;
    s->style.h_pct = 100;
    s->style.bg = VQE_BLACK;
    s->style.bg_opa = 120;
    s->style.radius = 0;
    s->flags |= VQE_FLAG_ABS | VQE_FLAG_CLICKABLE;
    vqe_node_set_pos(s, 0, 0);
    return s;
}

/*============================================================================
 * STATE
 *===========================================================================*/

void qeaf_set_state(qeaf_base_t * c, qeaf_state_t state)
{
    if(!c || !c->main) return;

    c->state = state;
    vqe_node_t * m = c->main;
    m->style = c->look;
    m->flags &= ~(VQE_FLAG_FOCUS | VQE_FLAG_PRESSED | VQE_FLAG_CHECKED);

    if(c->interactive) m->flags |= VQE_FLAG_CLICKABLE;

    switch(state) {
        case QEAF_STATE_ACTIVE: {
            m->flags |= VQE_FLAG_CHECKED;
            m->style_checked = c->look;
            if(c->look.bg_opa > 0)
                m->style_checked.bg = vqe_mix(c->look.bg,
                                              qeaf_theme()->accent, 32);
            m->style_checked.border = qeaf_theme()->accent;
            m->style_checked.border_w = c->look.border_w
                                        ? c->look.border_w
                                        : qeaf_theme()->border_w;
            break;
        }
        case QEAF_STATE_FOCUSED:
            m->flags |= VQE_FLAG_FOCUS;
            break;

        case QEAF_STATE_PRESSED:
            m->flags |= VQE_FLAG_PRESSED;
            qeaf__pressed(m);
            break;

        case QEAF_STATE_DISABLED:
            m->flags &= ~VQE_FLAG_CLICKABLE;
            m->style.opa = 110;
            break;

        default:
            break;
    }
}

qeaf_state_t qeaf_state(const qeaf_base_t * c)
{
    return c ? c->state : QEAF_STATE_NORMAL;
}

void qeaf_set_width(qeaf_base_t * c, int32_t px)
{
    if(!c || !c->root) return;
    if(px > 0) {
        c->root->style.w = px;
        c->root->style.w_pct = 0;
    }
    else {
        c->root->style.w = VQE_SIZE_CONTENT;
        c->root->style.w_pct = 100;
    }
}

void qeaf_set_height(qeaf_base_t * c, int32_t px)
{
    if(!c || !c->root) return;
    c->root->style.h = px > 0 ? px : VQE_SIZE_CONTENT;
}

void qeaf_set_grow(qeaf_base_t * c, bool grow)
{
    if(!c || !c->root) return;
    c->root->style.grow = grow;
    /* A full-width node that grows would overflow its row. Give it a
       content basis so the row shares the free space instead. */
    if(grow && c->root->style.w_pct == 100) {
        c->root->style.w_pct = 0;
        c->root->style.w = 0;
    }
}

/*============================================================================
 * BUTTON
 *===========================================================================*/

static void style_variant(vqe_style_t * s, qeaf_variant_t v)
{
    const qeaf_theme_t * t = qeaf_theme();

    switch(v) {
        case QEAF_VARIANT_SECONDARY:
            s->bg = t->surface;
            s->bg_opa = 255;
            s->border = t->border;
            s->border_w = t->border_w;
            s->text = t->text;
            break;

        case QEAF_VARIANT_GHOST:
            s->bg_opa = 0;
            s->border_w = 0;
            s->text = t->accent;
            break;

        case QEAF_VARIANT_DANGER:
            s->bg = t->negative;
            s->bg_opa = 255;
            s->text = t->on_negative;
            break;

        case QEAF_VARIANT_PRIMARY:
        default:
            s->bg = t->accent;
            s->bg_opa = 255;
            s->text = t->on_accent;
            break;
    }
}

qeaf_button_t qeaf_button(vqe_node_t * parent, const char * label,
                          qeaf_variant_t variant, qeaf_size_t size)
{
    qeaf_button_t b;
    memset(&b, 0, sizeof(b));
    if(!parent) return b;

    vqe_node_t * root = vqe_node_new(parent);
    if(!root) return b;

    int32_t h = qeaf__height(size);
    root->style.h = h;
    root->style.w = VQE_SIZE_CONTENT;
    root->style.radius = (int16_t)(h / 2);
    root->style.pad_left = root->style.pad_right = 18;
    root->style.gradient = false;
    root->flags |= VQE_FLAG_CLICKABLE;
    vqe_node_set_flow(root, VQE_FLOW_ROW, VQE_ALIGN_CENTER,
                      VQE_ALIGN_CENTER, 0);

    style_variant(&root->style, variant);
    qeaf__pressed(root);

    b.label = qeaf__text(root, label, qeaf__font(size), root->style.text);
    b.variant = variant;

    qeaf__base(&b.base, root, NULL, root, size, true);
    return b;
}

void qeaf_button_set_label(qeaf_button_t * b, const char * label)
{
    if(!b || !b->label) return;
    vqe_node_set_text(b->label, label ? label : "");
}

void qeaf_button_on_tap(qeaf_button_t * b, qeaf_tap_cb_t cb, void * user)
{
    if(b) qeaf__on_tap(b->base.root, cb, user);
}

/*============================================================================
 * ICON BUTTON
 *===========================================================================*/

qeaf_icon_button_t qeaf_icon_button(vqe_node_t * parent, const char * glyph,
                                    qeaf_variant_t variant, qeaf_size_t size)
{
    qeaf_icon_button_t b;
    memset(&b, 0, sizeof(b));
    if(!parent) return b;

    vqe_node_t * root = vqe_node_new(parent);
    if(!root) return b;

    int32_t h = qeaf__height(size) + 4;
    root->style.w = h;
    root->style.h = h;
    root->style.radius = (int16_t)(h / 3);
    root->style.pad_left = root->style.pad_right = 0;
    root->flags |= VQE_FLAG_CLICKABLE;
    vqe_node_set_flow(root, VQE_FLOW_ROW, VQE_ALIGN_CENTER,
                      VQE_ALIGN_CENTER, 0);

    style_variant(&root->style, variant);
    qeaf__pressed(root);

    b.glyph = qeaf__text(root, glyph, qeaf__font(size) + 2, root->style.text);
    b.variant = variant;

    qeaf__base(&b.base, root, NULL, root, size, true);
    return b;
}

void qeaf_icon_button_on_tap(qeaf_icon_button_t * b, qeaf_tap_cb_t cb,
                             void * user)
{
    if(b) qeaf__on_tap(b->base.root, cb, user);
}

/*============================================================================
 * CARD
 *===========================================================================*/

qeaf_card_t qeaf_card(vqe_node_t * parent, const char * title)
{
    qeaf_card_t c;
    memset(&c, 0, sizeof(c));
    if(!parent) return c;

    const qeaf_theme_t * t = qeaf_theme();
    c.base.root = qeaf__surface(parent, t->surface, t->radius, 16, true);
    if(!c.base.root) return c;

    c.base.root->style.w_pct = 100;
    vqe_node_set_flow(c.base.root, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, 10);

    if(title && title[0])
        c.title = qeaf__text(c.base.root, title, 19, t->text);

    c.body = qeaf__col(c.base.root, 8);
    c.body->style.w_pct = 100;

    qeaf__base(&c.base, c.base.root, c.body, c.base.root,
               QEAF_SIZE_MD, false);
    return c;
}

void qeaf_card_set_title(qeaf_card_t * c, const char * title)
{
    if(!c || !c->title) return;
    vqe_node_set_text(c->title, title ? title : "");
}

/*============================================================================
 * PANEL
 *===========================================================================*/

qeaf_panel_t qeaf_panel(vqe_node_t * parent, const char * title)
{
    qeaf_panel_t p;
    memset(&p, 0, sizeof(p));
    if(!parent) return p;

    const qeaf_theme_t * t = qeaf_theme();
    p.base.root = qeaf__surface(parent, t->surface_lo, t->radius, 14, false);
    if(!p.base.root) return p;

    p.base.root->style.w_pct = 100;
    p.base.root->style.border_w = t->border_w;
    vqe_node_set_flow(p.base.root, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, 8);

    if(title && title[0]) {
        p.title = qeaf__text(p.base.root, title, 12, t->muted);
        p.title->style.wrap = false;
    }

    p.body = qeaf__col(p.base.root, 8);
    p.body->style.w_pct = 100;

    qeaf__base(&p.base, p.base.root, p.body, p.base.root,
               QEAF_SIZE_MD, false);
    return p;
}

void qeaf_panel_set_title(qeaf_panel_t * p, const char * title)
{
    if(!p || !p->title) return;
    vqe_node_set_text(p->title, title ? title : "");
}

/*============================================================================
 * WIDGET
 *===========================================================================*/

qeaf_widget_t qeaf_widget(vqe_node_t * parent, const char * title,
                          const char * metric, const char * caption)
{
    qeaf_widget_t w;
    memset(&w, 0, sizeof(w));
    if(!parent) return w;

    const qeaf_theme_t * t = qeaf_theme();
    w.base.root = qeaf__surface(parent, t->surface, t->radius, 14, true);
    if(!w.base.root) return w;

    w.base.root->style.w_pct = 100;
    vqe_node_set_flow(w.base.root, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_START, 6);

    w.title = qeaf__text(w.base.root, title, 12, t->muted);
    w.metric = qeaf__text(w.base.root, metric, 26, t->text);
    w.caption = qeaf__text(w.base.root, caption, 12, t->faint);

    qeaf__base(&w.base, w.base.root, w.base.root, w.base.root,
               QEAF_SIZE_MD, false);
    return w;
}

void qeaf_widget_set(qeaf_widget_t * w, const char * metric,
                     const char * caption)
{
    if(!w) return;
    if(w->metric) vqe_node_set_text(w->metric, metric ? metric : "");
    if(w->caption) vqe_node_set_text(w->caption, caption ? caption : "");
}

/*============================================================================
 * APP ICON
 *===========================================================================*/

qeaf_app_icon_t qeaf_app_icon(vqe_node_t * parent, const char * glyph,
                              const char * label, qeaf_tone_t tone,
                              qeaf_size_t size)
{
    qeaf_app_icon_t i;
    memset(&i, 0, sizeof(i));
    if(!parent) return i;

    const qeaf_theme_t * t = qeaf_theme();
    vqe_color_t tint = qeaf__tone(tone);

    i.base.root = qeaf__col(parent, qeaf__px(6));
    i.base.root->style.w = VQE_SIZE_CONTENT;
    vqe_node_set_flow(i.base.root, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_CENTER, qeaf__px(6));
    i.base.root->flags |= VQE_FLAG_CLICKABLE;

    int32_t tile = qeaf__px(size == QEAF_SIZE_SM ? 46 : size == QEAF_SIZE_LG ? 76 : 60);

    i.tile = vqe_node_new(i.base.root);
    i.tile->style.w = tile;
    i.tile->style.h = tile;
    i.tile->style.radius = (int16_t)(tile / 4);
    i.tile->style.bg = vqe_mix(t->surface, tint, t->dark ? 34 : 18);
    i.tile->style.bg_opa = 255;
    i.tile->style.border = vqe_mix(tint, t->surface, 60);
    i.tile->style.border_w = t->border_w;
    vqe_node_set_flow(i.tile, VQE_FLOW_ROW, VQE_ALIGN_CENTER,
                      VQE_ALIGN_CENTER, 0);

    i.glyph = qeaf__text(i.tile, glyph, 20, tint);

    i.label = qeaf__text(i.base.root, label, 12, t->muted);
    i.label->style.wrap = false;

    qeaf__pressed(i.base.root);
    qeaf__base(&i.base, i.base.root, i.tile, i.base.root, size, true);
    return i;
}

void qeaf_app_icon_on_tap(qeaf_app_icon_t * i, qeaf_tap_cb_t cb, void * user)
{
    if(i) qeaf__on_tap(i->base.root, cb, user);
}

/*============================================================================
 * NOTIFICATION
 *===========================================================================*/

void qeaf__dismiss(vqe_node_t * node, void * user)
{
    (void)node;
    if(user) vqe_node_delete((vqe_node_t *)user);
}

qeaf_notification_t qeaf_notification(vqe_node_t * parent, const char * title,
                                      const char * detail, qeaf_tone_t tone)
{
    qeaf_notification_t n;
    memset(&n, 0, sizeof(n));
    if(!parent) return n;

    const qeaf_theme_t * t = qeaf_theme();
    vqe_color_t tint = qeaf__tone(tone);

    n.base.root = qeaf__surface(parent, t->surface_hi, t->radius, qeaf__px(12), true);
    if(!n.base.root) return n;

    n.base.root->style.w_pct = 100;
    n.base.root->style.border = vqe_mix(tint, t->surface, 70);
    n.base.root->style.border_w = t->border_w;
    vqe_node_set_flow(n.base.root, VQE_FLOW_ROW, VQE_ALIGN_START,
                      VQE_ALIGN_CENTER, qeaf__px(12));

    n.glyph = qeaf__text(n.base.root, tone == QEAF_TONE_NEGATIVE ? "!"
                                                     : tone == QEAF_TONE_CAUTION ? "!"
                                                     : "i",
                         17, tint);
    n.glyph->style.w = qeaf__px(20);
    n.glyph->style.text_align = VQE_TEXT_CENTER;

    vqe_node_t * stack = qeaf__col(n.base.root, 2);
    stack->style.grow = true;

    n.title = qeaf__text(stack, title, 15, t->text);
    n.detail = qeaf__text(stack, detail, 12, t->muted);
    if(n.detail) n.detail->style.wrap = true;

    n.close = qeaf__text(n.base.root, "x", 15, t->faint);
    n.close->flags |= VQE_FLAG_CLICKABLE;
    n.close->user = n.base.root;
    n.close->on_tap = qeaf__dismiss;

    n.tone = tone;
    qeaf__fade_in(n.base.root);
    qeaf__base(&n.base, n.base.root, stack, n.base.root,
               QEAF_SIZE_MD, false);
    return n;
}

void qeaf_notification_set(qeaf_notification_t * n, const char * title,
                           const char * detail)
{
    if(!n) return;
    if(n->title) vqe_node_set_text(n->title, title ? title : "");
    if(n->detail) vqe_node_set_text(n->detail, detail ? detail : "");
}

void qeaf_notification_dismiss(qeaf_notification_t * n)
{
    if(!n || !n->base.root) return;
    vqe_node_delete(n->base.root);
    n->base.root = NULL;
}

/*============================================================================
 * SEARCH BAR
 *===========================================================================*/

qeaf_search_bar_t qeaf_search_bar(vqe_node_t * parent,
                                  const char * placeholder)
{
    qeaf_search_bar_t s;
    memset(&s, 0, sizeof(s));
    if(!parent) return s;

    const qeaf_theme_t * t = qeaf_theme();

    s.base.root = vqe_node_new(parent);
    s.base.root->style.w_pct = 100;
    s.base.root->style.h = qeaf__px(44);
    s.base.root->style.radius = qeaf__px(22);
    s.base.root->style.bg = t->surface_lo;
    s.base.root->style.bg_opa = 255;
    s.base.root->style.border = t->border;
    s.base.root->style.border_w = t->border_w;
    s.base.root->style.pad_left = s.base.root->style.pad_right = qeaf__px(14);
    vqe_node_set_flow(s.base.root, VQE_FLOW_ROW, VQE_ALIGN_START,
                      VQE_ALIGN_CENTER, 10);

    s.glyph = qeaf__text(s.base.root, "Q", 15, t->muted);

    s.field = vqe_textarea(s.base.root, placeholder, qeaf__face(15), t->text);
    if(s.field) {
        s.field->style.grow = true;
        s.field->style.bg_opa = 0;
        s.field->style.border_w = 0;
        s.field->style.accent = t->accent;
        vqe_style_pad(&s.field->style, 0);
        vqe_node_set_multiline(s.field, false);
    }

    s.cancel = qeaf__text(s.base.root, "x", 14, t->faint);
    s.cancel->flags |= VQE_FLAG_CLICKABLE;

    s.go = qeaf__text(s.base.root, "Go", 13, t->accent);
    s.go->flags |= VQE_FLAG_CLICKABLE;

    qeaf__base(&s.base, s.base.root, NULL, s.base.root, QEAF_SIZE_MD, true);
    return s;
}

const char * qeaf_search_text(const qeaf_search_bar_t * s)
{
    return s && s->field ? s->field->text : "";
}

void qeaf_search_clear(qeaf_search_bar_t * s)
{
    if(s && s->field) vqe_node_set_text(s->field, "");
}

void qeaf_search_on_submit(qeaf_search_bar_t * s, qeaf_tap_cb_t cb,
                           void * user)
{
    if(!s) return;
    s->submit_cb = cb;
    s->submit_user = user;
    if(s->go) qeaf__on_tap(s->go, cb, user);
}

/*============================================================================
 * LIST ITEM
 *===========================================================================*/

qeaf_list_item_t qeaf_list_item(vqe_node_t * parent, const char * lead,
                                const char * title, const char * detail,
                                const char * trail)
{
    qeaf_list_item_t i;
    memset(&i, 0, sizeof(i));
    if(!parent) return i;

    const qeaf_theme_t * t = qeaf_theme();

    i.base.root = vqe_node_new(parent);
    i.base.root->style.w_pct = 100;
    i.base.root->style.h = qeaf__px(60);
    i.base.root->style.pad_left = i.base.root->style.pad_right = qeaf__px(14);
    i.base.root->style.border = t->border;
    i.base.root->style.border_w = t->border_w;
    i.base.root->style.border_side = VQE_SIDE_BOTTOM;
    i.base.root->flags |= VQE_FLAG_CLICKABLE;
    vqe_node_set_flow(i.base.root, VQE_FLOW_ROW, VQE_ALIGN_START,
                      VQE_ALIGN_CENTER, qeaf__px(12));

    i.lead = qeaf__text(i.base.root, lead, 12, t->accent);
    i.lead->style.w = qeaf__px(30);
    i.lead->style.h = qeaf__px(30);
    i.lead->style.radius = qeaf__px(15);
    i.lead->style.bg = vqe_mix(t->surface, t->accent, t->dark ? 34 : 16);
    i.lead->style.bg_opa = 255;
    i.lead->style.text_align = VQE_TEXT_CENTER;

    vqe_node_t * stack = qeaf__col(i.base.root, 2);
    stack->style.grow = true;

    i.title = qeaf__text(stack, title, 15, t->text);
    i.detail = qeaf__text(stack, detail, 12, t->muted);

    i.trail = qeaf__text(i.base.root, trail, 12, t->muted);
    i.chevron = qeaf__text(i.base.root, ">", 14, t->faint);

    qeaf__pressed(i.base.root);
    qeaf__base(&i.base, i.base.root, stack, i.base.root,
               QEAF_SIZE_MD, true);
    return i;
}

void qeaf_list_item_on_tap(qeaf_list_item_t * i, qeaf_tap_cb_t cb,
                           void * user)
{
    if(i) qeaf__on_tap(i->base.root, cb, user);
}
