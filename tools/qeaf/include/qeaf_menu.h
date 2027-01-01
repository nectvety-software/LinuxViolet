/* qeaf_menu.h - dropdown select and popup/context menus.
 *
 * Covers the menu shapes in the reference set:
 *
 *   - a select field with a floating label cut into the outline, a value and
 *     an up/down caret;
 *   - a popup list with highlighted rows, a check mark, separators, disabled
 *     rows and submenu arrows;
 *   - a context menu with leading or trailing icons, drawn through a callback
 *     so the app chooses its icon set;
 *   - a soft pink theme and a light blue/grey theme.
 *
 * The library owns layout, hit-testing, keyboard movement, selection state and
 * painting. Text is drawn with qeaf_fonts.h (outline Inter), never the 8x8
 * pixel face.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_MENU_H
#define VQEAF_QEAF_MENU_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_api.h"
#include "qeaf_fonts.h"

#define QEAF_MENU_MAX_ITEMS 8
#define QEAF_MENU_TEXT 48
#define QEAF_MENU_ITEM_H 64
#define QEAF_MENU_PAD 8
#define QEAF_MENU_RADIUS 24

/* Item flags. */
#define QEAF_MENU_FLAG_ENABLED 1u
#define QEAF_MENU_FLAG_CHECKED 2u
#define QEAF_MENU_FLAG_SUBMENU 4u
#define QEAF_MENU_FLAG_SEPARATOR 8u

/* Actions returned by touch/key. */
#define QEAF_MENU_ACTION_NONE 0
#define QEAF_MENU_ACTION_SELECT 1
#define QEAF_MENU_ACTION_SUBMENU 2
#define QEAF_MENU_ACTION_CLOSE 3

/* Keyboard keys. */
#define QEAF_MENU_KEY_UP 1
#define QEAF_MENU_KEY_DOWN 2
#define QEAF_MENU_KEY_ENTER 3
#define QEAF_MENU_KEY_ESCAPE 4

typedef struct {
    const char *label;
    uint8_t icon;    /* app-defined id passed to the icon callback */
    uint8_t flags;
} qeaf_menu_item_t;

typedef struct {
    uint16_t canvas;
    uint16_t surface;
    uint16_t field;
    uint16_t on_surface;
    uint16_t muted;
    uint16_t accent;
    uint16_t accent_soft;
    uint16_t outline;
    uint16_t shadow;
    uint8_t icon_right;   /* 1 = trailing icons, 0 = leading */
} qeaf_menu_theme_t;

typedef struct {
    int32_t x, y, w, h;       /* anchor (select field or touch point) */
    int32_t px, py, pw, ph;   /* panel */
    int32_t item_h;
    int32_t selected;
    int32_t pressed;
    int32_t chosen;
    int32_t open;
    int32_t scroll;
    int32_t visible;
    qeaf_menu_item_t items[QEAF_MENU_MAX_ITEMS];
    int32_t count;
} qeaf_menu_t;

typedef struct {
    int32_t x, y, w, h;
    int32_t open;
    char label[QEAF_MENU_TEXT];
    char value[QEAF_MENU_TEXT];
} qeaf_select_t;

typedef struct {
    int32_t x, y, w, h;
} qeaf_menu_rect_t;

typedef void (*qeaf_menu_icon_fn)(const qeaf_app_api_v6 *api, int32_t icon,
                                  int32_t cx, int32_t cy, int32_t size,
                                  uint16_t fg, uint16_t bg, void *user);

/* ---- themes ------------------------------------------------------------ */
static inline qeaf_menu_theme_t qeaf_menu_theme_soft(void)
{
    qeaf_menu_theme_t theme;
    theme.canvas = 0xE71Du;
    theme.surface = 0xFFFFu;
    theme.field = 0xEF9Fu;
    theme.on_surface = 0x2104u;
    theme.muted = 0x8410u;
    theme.accent = 0x8AD3u;
    theme.accent_soft = 0xFDDFu;   /* pink row */
    theme.outline = 0x8AD3u;
    theme.shadow = 0xC618u;
    theme.icon_right = 1;
    return theme;
}

static inline qeaf_menu_theme_t qeaf_menu_theme_light(void)
{
    qeaf_menu_theme_t theme;
    theme.canvas = 0xE71Cu;
    theme.surface = 0xFFFFu;
    theme.field = 0xEF5Du;
    theme.on_surface = 0x2104u;
    theme.muted = 0x630Du;
    theme.accent = 0xD73Du;
    theme.accent_soft = 0xE71Cu;   /* grey row */
    theme.outline = 0xD73Du;
    theme.shadow = 0xC618u;
    theme.icon_right = 0;
    return theme;
}

/* ---- helpers ----------------------------------------------------------- */
static inline void qeaf_menu_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if(dst == NULL || cap == 0) return;
    if(src != NULL) {
        while(src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static inline int qeaf_menu_text_w(const char *s, int32_t size)
{
    qeaf_fonts_style_t style = qeaf_fonts_style(
        QEAF_FONTS_FAMILY_INTER, QEAF_FONTS_REGULAR, size, 0xFFFFu, 0x0000u);
    if(s == NULL) return 0;
    return qeaf_fonts_measure(&style, s);
}

static inline void qeaf_menu_text(const qeaf_app_api_v6 *api, int32_t x,
                                  int32_t y, const char *s, int32_t size,
                                  uint16_t fg, uint16_t bg)
{
    if(api == NULL || s == NULL) return;
    qeaf_fonts_style_t style = qeaf_fonts_style(
        QEAF_FONTS_FAMILY_INTER, QEAF_FONTS_REGULAR, size, fg, bg);
    style.fallback = QEAF_FONTS_FALLBACK_FAMILY;
    (void)qeaf_fonts_draw_text(api, x, y, &style, s);
}

static inline void qeaf_menu_text_center(const qeaf_app_api_v6 *api,
                                         int32_t cx, int32_t y, const char *s,
                                         int32_t size, uint16_t fg, uint16_t bg)
{
    qeaf_menu_text(api, cx - qeaf_menu_text_w(s, size) / 2, y, s, size, fg, bg);
}

/* ---- model ------------------------------------------------------------- */
static inline void qeaf_menu_init(qeaf_menu_t *menu)
{
    if(menu == NULL) return;
    for(size_t i = 0; i < sizeof(*menu); i++) ((uint8_t *)menu)[i] = 0;
    menu->item_h = QEAF_MENU_ITEM_H;
    menu->pressed = -1;
    menu->chosen = -1;
}

static inline void qeaf_menu_clear(qeaf_menu_t *menu)
{
    if(menu == NULL) return;
    menu->count = 0;
    menu->selected = 0;
    menu->scroll = 0;
    menu->chosen = -1;
}

static inline int32_t qeaf_menu_add(qeaf_menu_t *menu, const char *label,
                                    uint8_t icon, uint8_t flags)
{
    if(menu == NULL || menu->count >= QEAF_MENU_MAX_ITEMS) return -1;
    int32_t index = menu->count++;
    menu->items[index].label = label;
    menu->items[index].icon = icon;
    menu->items[index].flags = flags == 0 ? QEAF_MENU_FLAG_ENABLED : flags;
    return index;
}

static inline qeaf_menu_item_t *qeaf_menu_item(qeaf_menu_t *menu,
                                              int32_t index)
{
    if(menu == NULL || index < 0 || index >= menu->count) return NULL;
    return &menu->items[index];
}

static inline void qeaf_menu_set_item(qeaf_menu_t *menu, int32_t index,
                                      const char *label, uint8_t icon,
                                      uint8_t flags)
{
    qeaf_menu_item_t *item = qeaf_menu_item(menu, index);
    if(item == NULL) return;
    item->label = label;
    item->icon = icon;
    item->flags = flags;
}

/* ---- select field ------------------------------------------------------ */
static inline qeaf_select_t qeaf_select(int32_t x, int32_t y, int32_t w,
                                       int32_t h, const char *label,
                                       const char *value)
{
    qeaf_select_t field;
    for(size_t i = 0; i < sizeof(field); i++) ((uint8_t *)&field)[i] = 0;
    field.x = x;
    field.y = y;
    field.w = w;
    field.h = h;
    qeaf_menu_copy(field.label, sizeof(field.label), label);
    qeaf_menu_copy(field.value, sizeof(field.value), value);
    return field;
}

static inline int qeaf_select_hit(const qeaf_select_t *field, int32_t x,
                                 int32_t y)
{
    if(field == NULL) return 0;
    return x >= field->x && x < field->x + field->w &&
           y >= field->y && y < field->y + field->h;
}

/* ---- layout ------------------------------------------------------------ */
static inline void qeaf_menu_layout(qeaf_menu_t *menu, int32_t anchor_x,
                                    int32_t anchor_y, int32_t anchor_w,
                                    int32_t anchor_h, int32_t panel_w,
                                    int32_t screen_w, int32_t screen_h)
{
    if(menu == NULL) return;
    menu->x = anchor_x;
    menu->y = anchor_y;
    menu->w = anchor_w;
    menu->h = anchor_h;
    menu->pw = panel_w > 0 ? panel_w : anchor_w;
    if(menu->pw < 160) menu->pw = 160;
    menu->ph = menu->count * menu->item_h + QEAF_MENU_PAD * 2;
    menu->visible = menu->count;
    int32_t max_h = screen_h - 16;
    if(menu->ph > max_h) {
        menu->visible = (max_h - QEAF_MENU_PAD * 2) / menu->item_h;
        if(menu->visible < 1) menu->visible = 1;
        menu->ph = menu->visible * menu->item_h + QEAF_MENU_PAD * 2;
    }
    menu->px = anchor_x;
    if(menu->px + menu->pw > screen_w - 8) menu->px = screen_w - 8 - menu->pw;
    if(menu->px < 8) menu->px = 8;
    menu->py = anchor_y + anchor_h + 6;
    if(menu->py + menu->ph > screen_h - 8)
        menu->py = anchor_y - menu->ph - 6;
    if(menu->py < 8) menu->py = 8;
}

static inline qeaf_menu_rect_t qeaf_menu_rect(const qeaf_menu_t *menu)
{
    qeaf_menu_rect_t rect = { 0, 0, 0, 0 };
    if(menu == NULL || !menu->open) return rect;
    rect.x = menu->px;
    rect.y = menu->py;
    rect.w = menu->pw;
    rect.h = menu->ph;
    return rect;
}

static inline int32_t qeaf_menu_row_y(const qeaf_menu_t *menu, int32_t index)
{
    if(menu == NULL) return 0;
    return menu->py + QEAF_MENU_PAD + (index - menu->scroll) * menu->item_h;
}

/* Item index under the point, or -1. */
static inline int32_t qeaf_menu_hit(const qeaf_menu_t *menu, int32_t x,
                                    int32_t y)
{
    if(menu == NULL || !menu->open) return -1;
    if(x < menu->px || x >= menu->px + menu->pw ||
       y < menu->py || y >= menu->py + menu->ph) return -1;
    if(y < menu->py + QEAF_MENU_PAD || y >= menu->py + menu->ph - QEAF_MENU_PAD)
        return -1;
    int32_t index = (y - menu->py - QEAF_MENU_PAD) / menu->item_h + menu->scroll;
    if(index < 0 || index >= menu->count) return -1;
    return index;
}

/* ---- touch and keyboard ------------------------------------------------ */
static inline int32_t qeaf_menu_touch(qeaf_menu_t *menu, int32_t x, int32_t y,
                                      int pressed)
{
    if(menu == NULL || !menu->open) return QEAF_MENU_ACTION_NONE;
    int inside = x >= menu->px && x < menu->px + menu->pw &&
                 y >= menu->py && y < menu->py + menu->ph;
    if(pressed) {
        menu->pressed = inside ? qeaf_menu_hit(menu, x, y) : -2;
        return QEAF_MENU_ACTION_NONE;
    }
    int32_t held = menu->pressed;
    menu->pressed = -1;
    if(!inside) {
        if(held == -2) {
            menu->open = 0;
            return QEAF_MENU_ACTION_CLOSE;
        }
        return QEAF_MENU_ACTION_NONE;
    }
    int32_t index = qeaf_menu_hit(menu, x, y);
    if(index >= 0 && index == held) {
        qeaf_menu_item_t *item = &menu->items[index];
        if(!(item->flags & QEAF_MENU_FLAG_ENABLED)) return QEAF_MENU_ACTION_NONE;
        menu->chosen = index;
        menu->selected = index;
        if(item->flags & QEAF_MENU_FLAG_SUBMENU) return QEAF_MENU_ACTION_SUBMENU;
        menu->open = 0;
        return QEAF_MENU_ACTION_SELECT;
    }
    return QEAF_MENU_ACTION_NONE;
}

static inline int32_t qeaf_menu_key(qeaf_menu_t *menu, int32_t key)
{
    if(menu == NULL || !menu->open) return QEAF_MENU_ACTION_NONE;
    if(key == QEAF_MENU_KEY_UP || key == QEAF_MENU_KEY_DOWN) {
        int32_t direction = key == QEAF_MENU_KEY_DOWN ? 1 : -1;
        int32_t guard = 0;
        do {
            menu->selected += direction;
            if(menu->selected < 0) menu->selected = menu->count - 1;
            if(menu->selected >= menu->count) menu->selected = 0;
            guard++;
        } while(guard <= menu->count &&
                ((menu->items[menu->selected].flags & QEAF_MENU_FLAG_SEPARATOR) ||
                 !(menu->items[menu->selected].flags & QEAF_MENU_FLAG_ENABLED)));
        if(menu->selected < menu->scroll) menu->scroll = menu->selected;
        if(menu->selected >= menu->scroll + menu->visible)
            menu->scroll = menu->selected - menu->visible + 1;
        return QEAF_MENU_ACTION_NONE;
    }
    if(key == QEAF_MENU_KEY_ESCAPE) {
        menu->open = 0;
        return QEAF_MENU_ACTION_CLOSE;
    }
    if(key == QEAF_MENU_KEY_ENTER) {
        qeaf_menu_item_t *item = qeaf_menu_item(menu, menu->selected);
        if(item == NULL || !(item->flags & QEAF_MENU_FLAG_ENABLED))
            return QEAF_MENU_ACTION_NONE;
        menu->chosen = menu->selected;
        if(item->flags & QEAF_MENU_FLAG_SUBMENU) return QEAF_MENU_ACTION_SUBMENU;
        menu->open = 0;
        return QEAF_MENU_ACTION_SELECT;
    }
    return QEAF_MENU_ACTION_NONE;
}

/* ---- painting ---------------------------------------------------------- */
static inline void qeaf_menu_triangle(const qeaf_app_api_v6 *api, int32_t cx,
                                     int32_t cy, int32_t size, int up,
                                     uint16_t color)
{
    if(api == NULL) return;
    for(int32_t row = 0; row < size; row++) {
        int32_t half = up ? row / 2 : (size - row) / 2;
        (void)api->fill_rounded_rect(cx - half, cy - size / 2 + row,
                                    half * 2 + 1, 1, 0, color);
    }
}

static inline void qeaf_menu_check(const qeaf_app_api_v6 *api, int32_t cx,
                                   int32_t cy, int32_t size, uint16_t color)
{
    if(api == NULL) return;
    int32_t s = size / 2;
    if(s < 3) s = 3;
    int32_t span1 = s * 2 / 3;
    int32_t span2 = s * 4 / 3;
    for(int32_t t = 0; t <= 256; t += 48) {
        int32_t x = cx - s + span1 * t / 256;
        int32_t y = cy + span1 * t / 256;
        (void)api->fill_rounded_rect(x, y, 3, 3, 1, color);
    }
    for(int32_t t = 0; t <= 256; t += 40) {
        int32_t x = cx - s / 3 + span2 * t / 256;
        int32_t y = cy + span1 - span2 * t / 256;
        (void)api->fill_rounded_rect(x, y, 3, 3, 1, color);
    }
}

static inline qeaf_menu_rect_t qeaf_select_draw(const qeaf_app_api_v6 *api,
                                                const qeaf_select_t *field,
                                                const qeaf_menu_theme_t *theme)
{
    qeaf_menu_rect_t rect = { 0, 0, 0, 0 };
    if(api == NULL || field == NULL || theme == NULL ||
       api->fill_rounded_rect == NULL) return rect;
    rect.x = field->x;
    rect.y = field->y;
    rect.w = field->w;
    rect.h = field->h;
    uint16_t outline = field->open ? theme->accent : theme->muted;
    (void)api->fill_rounded_rect(field->x, field->y, field->w, field->h, 10,
                                outline);
    (void)api->fill_rounded_rect(field->x + 2, field->y + 2, field->w - 4,
                                field->h - 4, 8, theme->field);
    int32_t label_w = qeaf_menu_text_w(field->label, 16);
    (void)api->fill_rounded_rect(field->x + 16, field->y - 8, label_w + 8, 16,
                                0, theme->canvas);
    qeaf_menu_text(api, field->x + 20, field->y - 8, field->label, 16,
                   field->open ? theme->accent : theme->muted, theme->canvas);
    qeaf_menu_text(api, field->x + 20,
                   field->y + (field->h - qeaf_fonts_line_height(24)) / 2,
                   field->value, 24, theme->on_surface, theme->field);
    qeaf_menu_triangle(api, field->x + field->w - 28, field->y + field->h / 2,
                       14, !field->open, theme->on_surface);
    return rect;
}

static inline qeaf_menu_rect_t qeaf_menu_draw(const qeaf_app_api_v6 *api,
                                              qeaf_menu_t *menu,
                                              const qeaf_menu_theme_t *theme,
                                              qeaf_menu_icon_fn icon_fn,
                                              void *user)
{
    qeaf_menu_rect_t rect = { 0, 0, 0, 0 };
    if(api == NULL || menu == NULL || theme == NULL || !menu->open ||
       api->fill_rounded_rect == NULL) return rect;
    rect.x = menu->px;
    rect.y = menu->py;
    rect.w = menu->pw;
    rect.h = menu->ph;

    (void)api->fill_rounded_rect(menu->px - 2, menu->py + 4, menu->pw + 4,
                                menu->ph + 4, QEAF_MENU_RADIUS + 2,
                                theme->shadow);
    (void)api->fill_rounded_rect(menu->px, menu->py, menu->pw, menu->ph,
                                QEAF_MENU_RADIUS, theme->surface);

    for(int32_t i = menu->scroll; i < menu->scroll + menu->visible &&
                                  i < menu->count; i++) {
        qeaf_menu_item_t *item = &menu->items[i];
        int32_t ry = qeaf_menu_row_y(menu, i);
        if(item->flags & QEAF_MENU_FLAG_SEPARATOR) {
            (void)api->fill_rounded_rect(menu->px + 16, ry + menu->item_h / 2,
                                        menu->pw - 32, 1, 0, theme->muted);
            continue;
        }
        int selected = i == menu->selected;
        uint16_t row_bg = selected ? theme->accent_soft : theme->surface;
        if(selected)
            (void)api->fill_rounded_rect(menu->px + QEAF_MENU_PAD, ry,
                                        menu->pw - QEAF_MENU_PAD * 2,
                                        menu->item_h, 16, row_bg);
        int32_t text_x = menu->px + 24;
        if(item->flags & QEAF_MENU_FLAG_CHECKED) {
            qeaf_menu_check(api, menu->px + 34, ry + menu->item_h / 2, 20,
                            theme->on_surface);
            text_x += 30;
        }
        uint16_t fg = (item->flags & QEAF_MENU_FLAG_ENABLED)
                      ? theme->on_surface : theme->muted;
        if(!theme->icon_right && icon_fn != NULL && item->icon != 0u) {
            icon_fn(api, item->icon, menu->px + 34, ry + menu->item_h / 2, 24,
                    fg, row_bg, user);
            text_x += 34;
        }
        qeaf_menu_text(api, text_x,
                       ry + (menu->item_h - qeaf_fonts_line_height(20)) / 2,
                       item->label != NULL ? item->label : "", 20, fg, row_bg);
        if(theme->icon_right && icon_fn != NULL && item->icon != 0u)
            icon_fn(api, item->icon, menu->px + menu->pw - 34,
                    ry + menu->item_h / 2, 24, fg, row_bg, user);
        if(item->flags & QEAF_MENU_FLAG_SUBMENU)
            qeaf_menu_triangle(api, menu->px + menu->pw - 24,
                               ry + menu->item_h / 2, 12, 0, fg);
    }
    return rect;
}

#endif /* VQEAF_QEAF_MENU_H */
