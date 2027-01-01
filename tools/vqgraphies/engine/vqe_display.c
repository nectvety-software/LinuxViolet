/**
 * @file vqe_display.c
 * @brief Display, redraw, timers and pointer input.
 */

#include "vqe_internal.h"
#include "vqg_gles.h"

#include <stdlib.h>
#include <string.h>

struct vqe_display {
    int32_t       w, h;
    int32_t       stride;   /* row pitch in pixels, >= w */
    uint32_t *    fb;
    vqe_node_t *  root;
    vqe_flush_cb  flush;
    void *        flush_user;
    bool          no_background;   /* caller paints every pixel itself */
};

static void popup_close(void);
static void anim_update(void);

vqe_display_t * vqe_display_create(int32_t w, int32_t h, uint32_t * fb)
{
    if(w <= 0 || h <= 0 || !fb) return NULL;

    vqe_display_t * d = (vqe_display_t *)calloc(1, sizeof(*d));
    if(!d) return NULL;

    d->w = w;
    d->h = h;
    d->stride = w;
    d->fb = fb;
    return d;
}

void vqe_display_free(vqe_display_t * d)
{
    popup_close();
    free(d);
}

void vqe_display_set_root(vqe_display_t * d, vqe_node_t * root)
{
    if(d && d->root != root) popup_close();
    if(d) d->root = root;
}

void vqe_display_set_fb(vqe_display_t * d, uint32_t * fb)
{
    if(d && fb) {
        d->fb = fb;
        d->stride = d->w;
    }
}

void vqe_display_set_fb_stride(vqe_display_t * d, uint32_t * fb, int32_t stride)
{
    if(!d || !fb) return;
    d->fb = fb;
    d->stride = stride >= d->w ? stride : d->w;
}

void vqe_display_set_flush(vqe_display_t * d, vqe_flush_cb cb, void * user)
{
    if(!d) return;
    d->flush = cb;
    d->flush_user = user;
}

void vqe_display_set_clear(vqe_display_t * d, bool on)
{
    if(d) d->no_background = !on;
}

static int tree_has_path(const vqe_node_t * n)
{
    if(!n) return 0;
    if(n->kind == VQE_NODE_PATH) return 1;
    for(const vqe_node_t * ch = n->first; ch; ch = ch->next)
        if(tree_has_path(ch)) return 1;
    return 0;
}

static void draw_scene(vqe_display_t * d, vqe_canvas_t * c)
{
    /* Clear only when the root cannot cover the screen opaquely. */
    vqe_node_t * r = d->root;
    const vqe_style_t * rs = &r->style;
    bool covers = d->no_background ||
                  (r->x <= 0 && r->y <= 0 &&
                   r->x + r->w >= d->w && r->y + r->h >= d->h &&
                   rs->bg_opa >= 255 && !rs->gradient && rs->radius <= 0);
    if(!covers) {
        vqe_area_t all = { 0, 0, d->w - 1, d->h - 1 };
        vqe__canvas_fill(c, all, VQE_BLACK);
    }
    vqe__draw_node(c, d->root);
}

void vqe_display_refresh(vqe_display_t * d)
{
    if(!d || !d->root) return;

    anim_update();
    vqe_layout(d->root, d->w, d->h);

    int use_gpu = 0;
    if(vqg_backend_requested() == VQG_BACKEND_GLES &&
       !tree_has_path(d->root) &&
       vqg_gles_init(d->w, d->h) == 0 && vqg_gles_ready()) {
        use_gpu = 1;
    }

    if(use_gpu) {
        vqg_gles_begin();
        vqe_canvas_t c;
        vqe__canvas_init(&c, d->fb, d->w, d->h);
        vqe__canvas_set_stride(&c, d->stride);
        c.gpu = 1;
        draw_scene(d, &c);
        if(vqg_gles_present(d->fb, d->stride) != 0)
            use_gpu = 0;
    }

    if(!use_gpu) {
        vqe_canvas_t c;
        vqe__canvas_init(&c, d->fb, d->w, d->h);
        vqe__canvas_set_stride(&c, d->stride);
        draw_scene(d, &c);
    }

    if(d->flush) {
        vqe_area_t screen = { 0, 0, d->w - 1, d->h - 1 };
        d->flush(d->flush_user, &screen, d->fb);
    }
}

/*============================================================================
 * TIME
 *===========================================================================*/

#define VQE_TIMERS 16

typedef struct {
    bool       active;
    uint32_t   period;
    uint32_t   last;
    void     (*cb)(void *);
    void *     user;
} vqe_timer_slot_t;

static vqe_timer_slot_t  s_timers[VQE_TIMERS];
static uint32_t s_time;

uint32_t vqe_time(void)
{
    return s_time;
}

void vqe_tick(uint32_t ms)
{
    s_time += ms;
    anim_update();

    for(int i = 0; i < VQE_TIMERS; i++) {
        vqe_timer_slot_t * t = &s_timers[i];
        if(!t->active) continue;

        while(s_time - t->last >= t->period) {
            t->last += t->period;
            if(t->cb) t->cb(t->user);
        }
    }
}

int32_t vqe_timer_add(uint32_t period_ms, void (*cb)(void *), void * user)
{
    if(period_ms == 0 || !cb) return -1;

    for(int i = 0; i < VQE_TIMERS; i++) {
        if(!s_timers[i].active) {
            s_timers[i].active = true;
            s_timers[i].period = period_ms;
            s_timers[i].last = s_time;
            s_timers[i].cb = cb;
            s_timers[i].user = user;
            return i + 1;
        }
    }
    return -1;
}

void vqe_timer_cancel(int32_t id)
{
    if(id <= 0 || id > VQE_TIMERS) return;
    s_timers[id - 1].active = false;
}

/*============================================================================
 * INPUT
 *===========================================================================*/

static vqe_node_t * s_pressed;
static vqe_node_t * s_focus;

static vqe_node_t * s_popup;
static vqe_node_t * s_popup_picker;
static bool        s_popup_drag;
static bool        s_popup_moved;
static int32_t     s_popup_last_y;

void vqe_input_blur(vqe_display_t * d)
{
    (void)d;
    if(s_focus) s_focus->flags &= ~VQE_FLAG_FOCUS;
    s_focus = NULL;
}

static void focus_on(vqe_display_t * d, vqe_node_t * n)
{
    (void)d;
    if(s_focus == n) return;
    if(s_focus) s_focus->flags &= ~VQE_FLAG_FOCUS;
    s_focus = n;
    if(n) {
        n->flags |= VQE_FLAG_FOCUS;
        n->cursor = (int32_t)strlen(n->text);
    }
}

bool vqe_input_key(vqe_display_t * d, uint32_t ch)
{
    (void)d;
    if(!s_focus || s_focus->kind != VQE_NODE_TEXTAREA) return false;

    if(ch == '\n') {
        if(!(s_focus->flags & VQE_FLAG_MULTILINE)) return false;
    }
    else if(ch < 32 || ch > 126) {
        return false;
    }

    size_t len = strlen(s_focus->text);
    if(len >= VQE_TEXT_MAX - 1) return false;

    int32_t at = s_focus->cursor;
    if(at < 0) at = 0;
    if(at > (int32_t)len) at = (int32_t)len;

    memmove(&s_focus->text[at + 1], &s_focus->text[at], len - (size_t)at + 1);
    s_focus->text[at] = (char)ch;
    s_focus->cursor = at + 1;

    if(s_focus->on_change)
        s_focus->on_change(s_focus, (int32_t)len + 1, s_focus->user);
    return true;
}

bool vqe_input_backspace(vqe_display_t * d)
{
    (void)d;
    if(!s_focus || s_focus->kind != VQE_NODE_TEXTAREA) return false;

    size_t len = strlen(s_focus->text);
    int32_t at = s_focus->cursor;
    if(at < 0) at = 0;
    if(at > (int32_t)len) at = (int32_t)len;
    if(at == 0) return false;

    memmove(&s_focus->text[at - 1], &s_focus->text[at], len - (size_t)at + 1);
    s_focus->cursor = at - 1;

    if(s_focus->on_change)
        s_focus->on_change(s_focus, (int32_t)len - 1, s_focus->user);
    return true;
}

bool vqe_input_cursor(vqe_display_t * d, int32_t delta)
{
    (void)d;
    if(!s_focus || s_focus->kind != VQE_NODE_TEXTAREA) return false;

    int32_t at = s_focus->cursor + delta;
    int32_t len = (int32_t)strlen(s_focus->text);
    if(at < 0) at = 0;
    if(at > len) at = len;
    s_focus->cursor = at;
    return true;
}

/*============================================================================
 * KEYBOARD FOCUS
 *===========================================================================*/

static bool focusable(vqe_node_t * n)
{
    if(n->flags & VQE_FLAG_HIDDEN) return false;
    if(n->flags & VQE_FLAG_CLICKABLE) return true;
    return n->kind == VQE_NODE_SLIDER || n->kind == VQE_NODE_SWITCH
           || n->kind == VQE_NODE_CHECKBOX || n->kind == VQE_NODE_TEXTAREA
           || n->kind == VQE_NODE_PICKER;
}

static int32_t collect_focus(vqe_node_t * n, vqe_node_t ** out, int32_t count,
                             int32_t cap)
{
    for(vqe_node_t * c = n->first; c; c = c->next) {
        if(focusable(c) && count < cap) out[count++] = c;
        count = collect_focus(c, out, count, cap);
    }
    return count;
}

static bool focus_step(vqe_display_t * d, int32_t dir)
{
    if(!d || !d->root) return false;

    vqe_node_t * list[256];
    int32_t count = collect_focus(d->root, list, 0, 256);
    if(count == 0) return false;

    int32_t at = -1;
    for(int32_t i = 0; i < count; i++) if(list[i] == s_focus) at = i;

    int32_t next = at < 0 ? 0 : (at + dir + count) % count;
    focus_on(d, list[next]);
    return true;
}

bool vqe_input_focus_next(vqe_display_t * d) { return focus_step(d, 1); }
bool vqe_input_focus_prev(vqe_display_t * d) { return focus_step(d, -1); }

bool vqe_input_focus_activate(vqe_display_t * d)
{
    (void)d;
    if(!s_focus) return false;

    if(s_focus->kind == VQE_NODE_SWITCH || s_focus->kind == VQE_NODE_CHECKBOX) {
        s_focus->flags ^= VQE_FLAG_CHECKED;
        if(s_focus->on_change)
            s_focus->on_change(s_focus,
                               (s_focus->flags & VQE_FLAG_CHECKED) ? 1 : 0,
                               s_focus->user);
        return true;
    }

    if(s_focus->on_tap) {
        s_focus->on_tap(s_focus, s_focus->user);
        return true;
    }
    return false;
}

static void slider_from_point(vqe_node_t * n, int32_t x)
{
    vqe_area_t box = vqe__content(n);
    int32_t w = vqe_area_w(box);

    int32_t pos = x - box.x1;
    if(pos < 0) pos = 0;
    if(w > 1 && pos > w - 1) pos = w - 1;

    int32_t span = n->max - n->min;
    int32_t value = n->min;
    if(w > 1 && span > 0) value = n->min + (pos * span) / (w - 1);

    if(value != n->value) {
        n->value = value;
        if(n->on_change) n->on_change(n, value, n->user);
    }
}

static void activate(vqe_node_t * n)
{
    n->flags ^= VQE_FLAG_CHECKED;
    if(n->on_change)
        n->on_change(n, (n->flags & VQE_FLAG_CHECKED) ? 1 : 0, n->user);
}

static bool inside(vqe_node_t * root, vqe_node_t * n)
{
    for(; n; n = n->parent) if(n == root) return true;
    return false;
}

static void pick_item(vqe_node_t * item, void * user)
{
    vqe_node_t * picker = (vqe_node_t *)user;
    vqe_picker_choose(picker, item->value);
    if(picker->on_change)
        picker->on_change(picker, picker->value, picker->user);
    popup_close();
}

static int32_t option_count(vqe_node_t * picker)
{
    int32_t count = 1;
    for(const char * p = picker->options; *p; p++)
        if(*p == '\n') count++;
    return count;
}

static void popup_open(vqe_display_t * d, vqe_node_t * picker)
{
    popup_close();
    if(!d || !d->root || !picker) return;

    int32_t line = picker->font ? vqe_font_line_height(picker->font) : 16;
    int32_t item_h = line + 8;
    int32_t count = option_count(picker);
    int32_t w = picker->w > 40 ? picker->w : 200;
    int32_t natural = count * item_h + 8;

    /* Pick the side with more room and cap the height to the screen. */
    int32_t below = d->h - 4 - (picker->y + picker->h + 2);
    int32_t above = picker->y - 2 - 4;
    bool down = below >= natural || below >= above;
    int32_t room = down ? below : above;
    int32_t h = natural < room ? natural : room;
    int32_t py = down ? picker->y + picker->h + 2 : picker->y - h - 2;

    if(h < item_h * 2 + 8) {
        /* Neither side has real room: use the screen, centred. */
        h = d->h - 8;
        if(h > natural) h = natural;
        py = 4;
    }
    if(py < 4) py = 4;
    if(py + h > d->h - 4) py = d->h - 4 - h;

    vqe_node_t * pop = vqe_node_new(d->root);
    if(!pop) return;

    pop->flags |= VQE_FLAG_ABS | VQE_FLAG_CLIP;
    if(h < natural) pop->flags |= VQE_FLAG_SCROLL | VQE_FLAG_SCROLLBAR;
    pop->style.bg = picker->style.bg;
    pop->style.bg2 = vqe_mix(picker->style.bg, VQE_WHITE, 12);
    pop->style.gradient = true;
    pop->style.bg_opa = 255;
    pop->style.border = picker->style.border;
    pop->style.border_w = 1;
    pop->style.border_opa = 255;
    pop->style.radius = 10;
    pop->style.shadow_w = 14;
    pop->style.shadow_dy = 5;
    pop->style.shadow_opa = 60;
    pop->style.pad_top = pop->style.pad_bottom = 4;
    pop->style.pad_left = pop->style.pad_right = 4;
    pop->style.w = w;
    pop->style.h = h;
    pop->style.opa = 255;
    vqe_node_set_flow(pop, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, 0);

    /* Absolute offsets count from the root's content box. */
    int32_t ox = d->root->x + d->root->style.pad_left;
    int32_t oy = d->root->y + d->root->style.pad_top;
    vqe_node_set_pos(pop, (int16_t)(picker->x - ox),
                     (int16_t)(py - oy));

    const char * start = picker->options;
    for(int32_t i = 0; i < count; i++) {
        const char * end = start;
        while(*end && *end != '\n') end++;

        char label[VQE_TEXT_MAX];
        int32_t len = (int32_t)(end - start);
        if(len > VQE_TEXT_MAX - 1) len = VQE_TEXT_MAX - 1;
        memcpy(label, start, (size_t)len);
        label[len] = 0;

        vqe_node_t * item = vqe_label(pop, label, picker->font,
                                      picker->style.text);
        if(item) {
            item->style.w_pct = 100;
            item->style.w = VQE_SIZE_CONTENT;
            item->style.pad_left = item->style.pad_right = 8;
            item->style.pad_top = item->style.pad_bottom = 4;
            item->style.wrap = false;
            item->flags |= VQE_FLAG_CLICKABLE;
            item->value = i;

            if(i == picker->value) {
                vqe_color_t accent = picker->style.accent;
                if(accent.r == 0 && accent.g == 0 && accent.b == 0)
                    accent = picker->style.text;
                item->style.bg = vqe_mix(picker->style.bg, accent, 26);
                item->style.bg_opa = 255;
                item->style.radius = 6;
                item->style.text = accent;
            }

            vqe_node_set_tap(item, pick_item, picker);
        }

        start = *end == '\n' ? end + 1 : end;
    }

    s_popup = pop;
    s_popup_picker = picker;
}

void popup_close(void)
{
    if(!s_popup) return;
    if(s_pressed && inside(s_popup, s_pressed)) s_pressed = NULL;
    vqe_node_t * pop = s_popup;
    s_popup = NULL;
    s_popup_picker = NULL;
    vqe_node_delete(pop);
}

void vqe__popup_forget(vqe_node_t * node)
{
    if(!s_popup) return;

    if(node == s_popup) {
        s_popup = NULL;
        s_popup_picker = NULL;
        return;
    }
    if(inside(node, s_popup) || inside(node, s_popup_picker))
        popup_close();
}

bool vqe_input_pointer(vqe_display_t * d, int32_t x, int32_t y, bool down)
{
    if(!d || !d->root) return false;

    vqe_node_t * hit = vqe_node_hit(d->root, x, y);

    if(down && s_popup && !inside(s_popup, hit)) {
        popup_close();
        return true;
    }

    if(down && s_popup && inside(s_popup, hit)) {
        s_popup_drag = true;
        s_popup_moved = false;
        s_popup_last_y = y;
    }

    if(down) {
        if(s_pressed) {
            s_pressed->flags &= ~VQE_FLAG_PRESSED;
            s_pressed = NULL;
        }

        if(!hit) return false;

        if(hit->kind == VQE_NODE_SLIDER) {
            s_pressed = hit;
            hit->flags |= VQE_FLAG_PRESSED;
            slider_from_point(hit, x);
            return true;
        }

        if(hit->kind == VQE_NODE_SWITCH || hit->kind == VQE_NODE_CHECKBOX) {
            activate(hit);
            return true;
        }

        if(hit->kind == VQE_NODE_TEXTAREA) {
            focus_on(d, hit);
            return true;
        }

        if(hit->kind == VQE_NODE_PICKER) {
            if(s_popup && s_popup_picker == hit) popup_close();
            else popup_open(d, hit);
            return true;
        }

        if(hit->flags & VQE_FLAG_CLICKABLE) {
            s_pressed = hit;
            hit->flags |= VQE_FLAG_PRESSED;
            return true;
        }

        return false;
    }

    /* Release. */
    bool dragged = s_popup_moved;
    s_popup_drag = false;
    s_popup_moved = false;

    if(s_pressed) {
        vqe_node_t * node = s_pressed;
        s_pressed = NULL;
        node->flags &= ~VQE_FLAG_PRESSED;

        if(node->kind == VQE_NODE_SLIDER) return true;
        if(dragged) return true;
        if(hit == node && node->on_tap) {
            node->on_tap(node, node->user);
            return true;
        }
    }

    return false;
}

bool vqe_input_move(vqe_display_t * d, int32_t x, int32_t y)
{
    (void)d;
    (void)y;

    if(s_pressed && s_pressed->kind == VQE_NODE_SLIDER) {
        slider_from_point(s_pressed, x);
        return true;
    }

    if(s_popup && s_popup_drag) {
        int32_t dy = y - s_popup_last_y;
        if(dy != 0) {
            s_popup_last_y = y;
            if(dy > 4 || dy < -4) s_popup_moved = true;

            int32_t view_h = s_popup->h - s_popup->style.pad_top
                             - s_popup->style.pad_bottom;
            int32_t max_scroll = s_popup->content_h - view_h;
            if(max_scroll < 0) max_scroll = 0;

            s_popup->scroll_y -= dy;
            if(s_popup->scroll_y < 0) s_popup->scroll_y = 0;
            if(s_popup->scroll_y > max_scroll) s_popup->scroll_y = max_scroll;
        }
        return true;
    }
    return false;
}

/*============================================================================
 * ANIMATION
 *===========================================================================*/

#define VQE_ANIMS 16

enum { ANIM_FADE, ANIM_SCROLL };

typedef struct {
    bool        active;
    vqe_node_t * node;
    int         kind;
    int32_t     from_i, to_i;
    uint8_t     from_b, to_b;
    uint32_t    start, dur;
} anim_t;

static anim_t s_anims[VQE_ANIMS];

static anim_t * anim_slot(vqe_node_t * n)
{
    for(int i = 0; i < VQE_ANIMS; i++)
        if(s_anims[i].active && s_anims[i].node == n) return &s_anims[i];
    for(int i = 0; i < VQE_ANIMS; i++)
        if(!s_anims[i].active) return &s_anims[i];
    return &s_anims[0];
}

static float anim_ease(float t)
{
    return t * t * (3.0f - 2.0f * t);
}

static void anim_update(void)
{
    uint32_t now = s_time;

    for(int i = 0; i < VQE_ANIMS; i++) {
        anim_t * a = &s_anims[i];
        if(!a->active) continue;

        float t = a->dur == 0 ? 1.0f
                              : (float)(now - a->start) / (float)a->dur;
        if(t > 1.0f) t = 1.0f;
        float k = anim_ease(t);

        if(a->kind == ANIM_FADE) {
            int32_t v = a->from_b + (int32_t)((a->to_b - a->from_b) * k);
            a->node->style.opa = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
        }
        else {
            a->node->scroll_y = a->from_i
                              + (int32_t)((a->to_i - a->from_i) * k);
        }

        if(t >= 1.0f) a->active = false;
    }
}

void vqe_anim_fade(vqe_node_t * n, uint8_t to, uint32_t ms)
{
    if(!n) return;

    anim_t * a = anim_slot(n);
    a->active = true;
    a->node = n;
    a->kind = ANIM_FADE;
    a->from_b = n->style.opa;
    a->to_b = to;
    a->start = s_time;
    a->dur = ms;

    if(ms == 0) { n->style.opa = to; a->active = false; }
}

void vqe_anim_scroll(vqe_node_t * n, int32_t to, uint32_t ms)
{
    if(!n) return;

    anim_t * a = anim_slot(n);
    a->active = true;
    a->node = n;
    a->kind = ANIM_SCROLL;
    a->from_i = n->scroll_y;
    a->to_i = to;
    a->start = s_time;
    a->dur = ms;

    if(ms == 0) { n->scroll_y = to; a->active = false; }
}

void vqe_anim_stop(vqe_node_t * n)
{
    for(int i = 0; i < VQE_ANIMS; i++)
        if(s_anims[i].node == n) s_anims[i].active = false;
}

void vqe__anim_forget(vqe_node_t * n)
{
    vqe_anim_stop(n);
}
