/**
 * @file qeaf.h
 * @brief QEAFIVELS UI component library.
 *
 * QEAF sits on the VQE engine. It gives one small, named API per component,
 * a light and a dark theme, three sizes, five states, and entry animation for
 * overlays.
 *
 * Order of use:
 *   1. qeaf_theme_use(&theme)         pick a theme (default: light)
 *   2. create components on a page    qeaf_button(page, ...)
 *   3. vqe_display_refresh(display)   layout + draw
 *
 * Components never duplicate a role:
 *   button / icon button     one action
 *   card                     elevated content block
 *   panel                    flat grouping block
 *   widget                   compact metric tile
 *   dialog                   centred modal
 *   bottom sheet             bottom modal
 *   navigation bar           page header and actions
 *   status bar               device strip
 *   slider / switch / checkbox / progress bar
 *   notification             transient banner
 *   app icon                 launcher tile
 *   search bar               query field
 *   list item                one row
 *   context menu             short action list at a point
 */

#ifndef QEAF_H
#define QEAF_H

#include "vqe.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*============================================================================
 * THEME
 *===========================================================================*/

typedef struct {
    bool       dark;
    bool       flat;          /**< no shadows                                 */

    vqe_color_t canvas;
    vqe_color_t surface;
    vqe_color_t surface_hi;
    vqe_color_t surface_lo;
    vqe_color_t text;
    vqe_color_t muted;
    vqe_color_t faint;
    vqe_color_t border;

    vqe_color_t accent;
    vqe_color_t on_accent;
    vqe_color_t positive;
    vqe_color_t caution;
    vqe_color_t negative;
    vqe_color_t on_negative;

    int16_t    radius;        /**< base corner radius, e.g. 14            */
    int16_t    gap;           /**< base gap between items                 */
    int16_t    border_w;
} qeaf_theme_t;

qeaf_theme_t        qeaf_theme_light(void);
qeaf_theme_t        qeaf_theme_dark(void);
void                qeaf_theme_use(const qeaf_theme_t * theme);
const qeaf_theme_t *qeaf_theme(void);

/** Scale every metric and font of the component set, in percent (100 = the
 *  720-wide reference design). Call once before building; 150 suits a
 *  1080-wide panel. */
void                qeaf_scale(int32_t pct);

/** Shared body font at @p px. Cached. Use for custom labels inside a
 *  component body so the type scale matches. */
vqe_font_t *qeaf_font(int px);

/** Folder that holds Montserrat-Medium.ttf. Default: engine/fonts. */
void qeaf_font_dir(const char * dir);

/*============================================================================
 * SHARED TYPES
 *===========================================================================*/

typedef enum {
    QEAF_SIZE_SM = 0,
    QEAF_SIZE_MD,
    QEAF_SIZE_LG
} qeaf_size_t;

typedef enum {
    QEAF_STATE_NORMAL = 0,
    QEAF_STATE_ACTIVE,       /**< selected / on                         */
    QEAF_STATE_FOCUSED,
    QEAF_STATE_PRESSED,
    QEAF_STATE_DISABLED
} qeaf_state_t;

typedef enum {
    QEAF_TONE_NEUTRAL = 0,
    QEAF_TONE_ACCENT,
    QEAF_TONE_POSITIVE,
    QEAF_TONE_CAUTION,
    QEAF_TONE_NEGATIVE
} qeaf_tone_t;

typedef enum {
    QEAF_VARIANT_PRIMARY = 0,
    QEAF_VARIANT_SECONDARY,
    QEAF_VARIANT_GHOST,
    QEAF_VARIANT_DANGER
} qeaf_variant_t;

typedef void (*qeaf_tap_cb_t)(void * user);
typedef void (*qeaf_value_cb_t)(int32_t value, void * user);
typedef void (*qeaf_menu_cb_t)(int32_t index, void * user);

/** Common head. Every component starts with this struct. */
typedef struct {
    vqe_node_t * root;        /**< outer node                             */
    vqe_node_t * body;        /**< content host, may be NULL              */
    vqe_node_t * main;        /**< node that carries state                */
    qeaf_size_t  size;
    qeaf_state_t state;
    bool         interactive;
    vqe_style_t  look;        /**< normal style, restored by state        */
} qeaf_base_t;

/** Apply a state to a component. Disabled also drops the tap target. */
void qeaf_set_state(qeaf_base_t * c, qeaf_state_t state);
qeaf_state_t qeaf_state(const qeaf_base_t * c);

/** Width in px, or 100% when @p px is 0 or less. */
void qeaf_set_width(qeaf_base_t * c, int32_t px);
/** Height in px, or content height when @p px is 0 or less. */
void qeaf_set_height(qeaf_base_t * c, int32_t px);
/** Share free space in a row or column. */
void qeaf_set_grow(qeaf_base_t * c, bool grow);

/** Entry animation for overlays. On by default. */
void qeaf_animations(bool on);

/** Clear the internal node->callback table. Call before rebuilding a whole
 *  component tree so reclaimed nodes cannot collide with stale slots. */
void qeaf_forget_all(void);

/*============================================================================
 * 1. BUTTON
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *label;
    qeaf_variant_t variant;
} qeaf_button_t;

qeaf_button_t qeaf_button(vqe_node_t * parent, const char * label,
                          qeaf_variant_t variant, qeaf_size_t size);
void qeaf_button_set_label(qeaf_button_t * b, const char * label);
void qeaf_button_on_tap(qeaf_button_t * b, qeaf_tap_cb_t cb, void * user);

/*============================================================================
 * 2. ICON BUTTON
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *glyph;
    qeaf_variant_t variant;
} qeaf_icon_button_t;

qeaf_icon_button_t qeaf_icon_button(vqe_node_t * parent, const char * glyph,
                                    qeaf_variant_t variant, qeaf_size_t size);
void qeaf_icon_button_on_tap(qeaf_icon_button_t * b, qeaf_tap_cb_t cb,
                             void * user);

/*============================================================================
 * 3. CARD
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *title;
    vqe_node_t *body;
} qeaf_card_t;

qeaf_card_t qeaf_card(vqe_node_t * parent, const char * title);
void qeaf_card_set_title(qeaf_card_t * c, const char * title);

/*============================================================================
 * 4. PANEL
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *title;
    vqe_node_t *body;
} qeaf_panel_t;

qeaf_panel_t qeaf_panel(vqe_node_t * parent, const char * title);
void qeaf_panel_set_title(qeaf_panel_t * p, const char * title);

/*============================================================================
 * 5. DIALOG
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *scrim;
    vqe_node_t *card;
    vqe_node_t *title;
    vqe_node_t *message;
    vqe_node_t *actions;
} qeaf_dialog_t;

qeaf_dialog_t qeaf_dialog(vqe_node_t * parent, const char * title,
                          const char * message);
void qeaf_dialog_action(qeaf_dialog_t * d, const char * label,
                        qeaf_variant_t variant, qeaf_tap_cb_t cb, void * user);
void qeaf_dialog_close(qeaf_dialog_t * d);

/*============================================================================
 * 6. BOTTOM SHEET
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *scrim;
    vqe_node_t *sheet;
    vqe_node_t *title;
    vqe_node_t *body;
} qeaf_bottom_sheet_t;

qeaf_bottom_sheet_t qeaf_bottom_sheet(vqe_node_t * parent, const char * title);
void qeaf_bottom_sheet_close(qeaf_bottom_sheet_t * s);

/*============================================================================
 * 7. NAVIGATION BAR
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *bar;
    vqe_node_t *back;
    vqe_node_t *title;
    vqe_node_t *actions;
} qeaf_navigation_bar_t;

qeaf_navigation_bar_t qeaf_navigation_bar(vqe_node_t * parent,
                                          const char * title,
                                          const char * back_glyph);
void qeaf_navigation_bar_set_title(qeaf_navigation_bar_t * n,
                                   const char * title);
void qeaf_navigation_bar_action(qeaf_navigation_bar_t * n, const char * glyph,
                                qeaf_tap_cb_t cb, void * user);
void qeaf_navigation_bar_on_back(qeaf_navigation_bar_t * n, qeaf_tap_cb_t cb,
                                 void * user);

/*============================================================================
 * 8. STATUS BAR
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *bar;
    vqe_node_t *clock;
    vqe_node_t *status;
} qeaf_status_bar_t;

qeaf_status_bar_t qeaf_status_bar(vqe_node_t * parent, const char * clock,
                                  const char * status);
void qeaf_status_bar_set(qeaf_status_bar_t * s, const char * clock,
                         const char * status);

/*============================================================================
 * 9. SLIDER
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *label;
    vqe_node_t *value;
    vqe_node_t *slider;
    int32_t min, max;
} qeaf_slider_t;

qeaf_slider_t qeaf_slider(vqe_node_t * parent, const char * label,
                          int32_t min, int32_t max, int32_t value);
void qeaf_slider_set(qeaf_slider_t * s, int32_t value);
int32_t qeaf_slider_value(const qeaf_slider_t * s);
void qeaf_slider_on_change(qeaf_slider_t * s, qeaf_value_cb_t cb, void * user);

/*============================================================================
 * 10. SWITCH
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *label;
    vqe_node_t *sw;
} qeaf_switch_t;

qeaf_switch_t qeaf_switch(vqe_node_t * parent, const char * label, bool on);
bool qeaf_switch_is_on(const qeaf_switch_t * s);
void qeaf_switch_set(qeaf_switch_t * s, bool on);
void qeaf_switch_on_change(qeaf_switch_t * s, qeaf_value_cb_t cb, void * user);

/*============================================================================
 * 11. CHECKBOX
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *box;
} qeaf_checkbox_t;

qeaf_checkbox_t qeaf_checkbox(vqe_node_t * parent, const char * label,
                              bool on);
bool qeaf_checkbox_is_on(const qeaf_checkbox_t * c);
void qeaf_checkbox_set(qeaf_checkbox_t * c, bool on);
void qeaf_checkbox_on_change(qeaf_checkbox_t * c, qeaf_value_cb_t cb,
                             void * user);

/*============================================================================
 * 12. PROGRESS BAR
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *label;
    vqe_node_t *value;
    vqe_node_t *bar;
    int32_t     min, max;
} qeaf_progress_t;

qeaf_progress_t qeaf_progress(vqe_node_t * parent, const char * label,
                              int32_t min, int32_t max, int32_t value,
                              qeaf_tone_t tone);
void qeaf_progress_set(qeaf_progress_t * p, int32_t value);

/*============================================================================
 * 13. NOTIFICATION
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *glyph;
    vqe_node_t *title;
    vqe_node_t *detail;
    vqe_node_t *close;
    qeaf_tone_t tone;
} qeaf_notification_t;

qeaf_notification_t qeaf_notification(vqe_node_t * parent, const char * title,
                                      const char * detail, qeaf_tone_t tone);
void qeaf_notification_set(qeaf_notification_t * n, const char * title,
                           const char * detail);
void qeaf_notification_dismiss(qeaf_notification_t * n);

/*============================================================================
 * 14. WIDGET
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *title;
    vqe_node_t *metric;
    vqe_node_t *caption;
    vqe_node_t *footer;
} qeaf_widget_t;

qeaf_widget_t qeaf_widget(vqe_node_t * parent, const char * title,
                          const char * metric, const char * caption);
void qeaf_widget_set(qeaf_widget_t * w, const char * metric,
                     const char * caption);

/*============================================================================
 * 15. APP ICON
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *tile;
    vqe_node_t *glyph;
    vqe_node_t *label;
} qeaf_app_icon_t;

qeaf_app_icon_t qeaf_app_icon(vqe_node_t * parent, const char * glyph,
                              const char * label, qeaf_tone_t tone,
                              qeaf_size_t size);
void qeaf_app_icon_on_tap(qeaf_app_icon_t * i, qeaf_tap_cb_t cb, void * user);

/*============================================================================
 * 16. SEARCH BAR
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *shell;
    vqe_node_t *glyph;
    vqe_node_t *field;
    vqe_node_t *cancel;
    vqe_node_t *go;
    qeaf_tap_cb_t submit_cb;
    void *        submit_user;
} qeaf_search_bar_t;

qeaf_search_bar_t qeaf_search_bar(vqe_node_t * parent, const char * placeholder);
const char * qeaf_search_text(const qeaf_search_bar_t * s);
void qeaf_search_clear(qeaf_search_bar_t * s);
void qeaf_search_on_submit(qeaf_search_bar_t * s, qeaf_tap_cb_t cb,
                           void * user);

/*============================================================================
 * 17. LIST ITEM
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *lead;
    vqe_node_t *title;
    vqe_node_t *detail;
    vqe_node_t *trail;
    vqe_node_t *chevron;
} qeaf_list_item_t;

qeaf_list_item_t qeaf_list_item(vqe_node_t * parent, const char * lead,
                                const char * title, const char * detail,
                                const char * trail);
void qeaf_list_item_on_tap(qeaf_list_item_t * i, qeaf_tap_cb_t cb,
                           void * user);

/*============================================================================
 * 18. CONTEXT MENU
 *===========================================================================*/

typedef struct {
    qeaf_base_t base;
    vqe_node_t *scrim;
    vqe_node_t *menu;
    vqe_node_t *body;
    int32_t     next_index;
} qeaf_context_menu_t;

qeaf_context_menu_t qeaf_context_menu(vqe_node_t * parent, int32_t x,
                                      int32_t y);
void qeaf_context_item(qeaf_context_menu_t * m, const char * label,
                       qeaf_tone_t tone, qeaf_tap_cb_t cb, void * user);
void qeaf_context_menu_close(qeaf_context_menu_t * m);

#ifdef __cplusplus
}
#endif

#endif /* QEAF_H */
