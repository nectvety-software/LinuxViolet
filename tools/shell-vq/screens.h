#ifndef SHELL_VQ_SCREENS_H
#define SHELL_VQ_SCREENS_H

#include "shell_vq.h"
#include "nova-kb.h"

enum {
    A_THEME = 1, A_ROTATE, A_TORCH, A_CAMERA, A_LOCK,
    A_CLEAR_RECENT, A_HOME, A_WIFI, A_BT, A_ASSIST, A_HAPTIC, A_CPU,
    A_DEEP, A_POWER, A_BATINFO, A_INFO, A_SETTINGS, A_VOLUME, A_BRIGHT,
    A_RECENTS, A_WIFI_PAGE, A_BACK, A_APP_BACK, A_APP_UNINSTALL, A_UNKNOWN_SRC,
    A_HOME_SETTINGS, A_HOME_GRID, A_HOME_LOCKLAYOUT, A_HOME_DTAP, A_HOME_LOCKON,
    A_REC_MEM, A_DT_SETTINGS, A_DEV_SETTINGS, A_DT_AUTO, A_DT_TZ, A_DT_24H,
    A_DT_DUAL, A_DT_DAY, A_DT_HOUR, A_DT_MIN, A_CLEAR_ALL, A_BT_SCREEN,
    A_BT_SCAN, A_APPS_OPEN, A_ACC_HAPTIC, A_ACC_LONG, A_ACC_SCREEN, A_ACC_FONT,
    /* Home widget taps. These must stay below A_DEV_BASE: the range checks
     * for dev/Bluetooth/timezone/widget-picker actions in vq_action() would
     * otherwise hijack them (they previously landed inside the timezone
     * range, so tapping a widget changed the timezone instead). */
    A_WEATHER_REFRESH, A_CALENDAR_OPEN, A_FOLDER_WIDGET,
    A_FOLDERW_BASE,
    /* Strided bases: the range checks in vq_action() dispatch by range, so
     * each group needs as many slots as it has rows (dev options, BT
     * devices, timezones, widget toggles). Without the strides the widget
     * actions landed inside the timezone range and toggled the TZ. */
    A_DEV_BASE = A_FOLDERW_BASE + 16,
    A_BTDEV_BASE = A_DEV_BASE + 16,
    A_TZ_BASE = A_BTDEV_BASE + 16,
    A_WIDGET_BASE = A_TZ_BASE + 32
};

/* Settings sub-page: 0 = list root, 1 = Wi-Fi details */
extern int vq_settings_sub;
/* Screen the settings sheet was opened from (back returns there). */
extern int vq_settings_from;

extern int bright_x, bright_y, bright_w, bright_h;
extern int vol_x, vol_y, vol_w, vol_h;
extern int wifi_tile_x, wifi_tile_y, wifi_tile_w, wifi_tile_h;
extern int bt_tile_x, bt_tile_y, bt_tile_w, bt_tile_h;
extern vqe_node_t *apps_view;
extern vqe_node_t *settings_view;
extern vqe_node_t *appinfo_view;
extern int vq_rec_page;

/* Cover-fitted wallpaper at current display size (opa != 0 dims it). */
const uint32_t *vq_wall_cover(int opa, int *w, int *h);
/* Violet backdrop for the control sheet (built once, W x H 0xAARRGGBB). */
const uint32_t *shell_cc_backdrop(int *w, int *h);
int  vq_cc_height(void);
void vq_cc_set_reveal(int reveal);
int  vq_cc_touchable(int x, int y);
void vq_cc_slider_set(int id, int pct);

int  vq_hw(int v);
int  vq_hh(int v);
int  vq_home_pages(void);
int  vq_bt_up(void);
unsigned vq_tint(const char *name);

vqe_node_t *vq_nd(vqe_node_t *p);
void vq_box(vqe_node_t *n, int x, int y, int w, int h);
void vq_app_icon(vqe_node_t *parent, int ai, int x, int y, int size, vqe_color_t col);
void vq_app_plate(vqe_node_t *parent, int ai, int x, int y, int size);
int  vq_app_has_icon(int ai);
void vq_app_badge_draw(vqe_node_t *parent, int ai, int x, int y, int size);
int  vq_app_badge(int ai);
void vq_short_label(const char *in, char *out, size_t n, int maxchars);
vqe_node_t *vq_fill(vqe_node_t *p, int x, int y, int w, int h,
                    vqe_color_t c, uint8_t opa, int radius);
vqe_node_t *vq_lab(vqe_node_t *p, const char *text, int px,
                   vqe_color_t col, int align);
void vq_text_in(vqe_node_t *n, int x, int y, int w, int h, int align);
void vq_icon(vqe_node_t *p, uint32_t cp, int x, int y, int size,
             vqe_color_t tint);
void vq_line(vqe_node_t *p, int x, int y, int w);
vqe_node_t *vq_app_cell(vqe_node_t *parent, int i, int x, int y,
                        int plate, int scale, int with_label);

vqe_node_t *vq_build_lock(vqe_node_t *root);
vqe_node_t *vq_build_home(vqe_node_t *root);
vqe_node_t *vq_build_power(vqe_node_t *root);
vqe_node_t *vq_build_apps(vqe_node_t *root);
vqe_node_t *vq_build_control(vqe_node_t *root);
vqe_node_t *vq_build_recents(vqe_node_t *root);
vqe_node_t *vq_build_settings(vqe_node_t *root);
vqe_node_t *vq_build_wifi(vqe_node_t *root);
void vq_wifi_poll(void);

/* OOBE wizard and shared PIN keypad (screens_oobe.c) */
extern int vq_oobe_wifi;
vqe_node_t *vq_build_oobe(vqe_node_t *root);
void vq_oobe_begin(void);
void vq_oobe_tap(int x, int y);
void vq_oobe_back(void);
int  vq_oobe_active(void);
int  vq_oobe_step(void);
int  vq_lock_pin_set(void);
int  vq_lock_pin_bad(void);
int  vq_lock_pin_tap(int x, int y);
void vq_pin_lock_layer(vqe_node_t *root);
#ifdef NOVA_SHELL_HOST
void vq_wifi_host_setup(int sub);
#endif

void vq_status_bar(vqe_node_t *root, int dark_ink);
void vq_status_bar_lock(vqe_node_t *root);
void vq_toast(vqe_node_t *root);
void vq_action(vqe_node_t *n, void *u);
void vq_app_tap(vqe_node_t *n, void *u);
void vq_close_recent(vqe_node_t *n, void *u);
void vq_close_job(vqe_node_t *n, void *u);

/* Shared OS keyboard (VQE rendering of nova-kb.c): one keyboard for every
 * shell screen. Geometry comes from the caller's kb_geo (kb_layout() for
 * bottom-docked keyboards, a hand-built geo for the Wi-Fi sheet); key data
 * comes from kb_rows(). tap_fn, when given, gets (row << 4) | idx per key. */
void vq_kb_draw_geo(vqe_node_t *root, const struct kb_geo *g, int page,
                    int shift, void (*tap_fn)(vqe_node_t *, void *));

/* Clipboard history picker shown over the keyboard; apply() receives the
 * chosen entry as insertable text (TEXT/URI payload or first file path). */
void vq_clip_picker_open(void (*apply)(const char *text));
void vq_clip_picker_close(void);
int  vq_clip_picker_active(void);
void vq_clip_picker_draw(vqe_node_t *root);
int  vq_clip_picker_tap(int x, int y);
void vq_folder_clip_apply(const char *text);

/* long-press context menu / dialogs on top of the sheet */
vqe_node_t *vq_root(void);
void vq_usb_open_sheet(void);
void vq_usb_open_rsa(void);
int  vq_usb_tap(int x, int y);
extern int vq_usb_sheet_open;
extern int vq_usb_rsa_open;
void vq_home_long(int x, int y);
void vq_shell_overlays(vqe_node_t *root);
int  vq_icon_at(int x, int y);
void vq_ctx_open_at(int ai, int x, int y);
int  vq_folder_at(int x, int y);
void vq_ctx_folder_open(int fi, int x, int y);
void vq_ctx_empty_open(int x, int y);
void vq_wall_cycle(void);
extern int vq_ctx_open;

/* extra settings sub-screens */
vqe_node_t *vq_build_datetime_settings(vqe_node_t *root);
vqe_node_t *vq_build_dev_settings(vqe_node_t *root);
vqe_node_t *vq_build_tz_settings(vqe_node_t *root);
vqe_node_t *vq_build_accessibility(vqe_node_t *root);
vqe_node_t *vq_build_widget_picker(vqe_node_t *root);
void vq_tz_pick(int i);
void vq_widget_toggle(int i);
void vq_font_cycle(void);
void dev_cycle(int i);
void bt_connect_idx(int i);

/* app detail screen */
extern int vq_appinfo_ai;
void vq_appinfo_open(int ai);
vqe_node_t *vq_build_appinfo(vqe_node_t *root);
vqe_node_t *vq_build_folder(vqe_node_t *root);
void vq_folder_pin_key(int ch);
void vq_folder_pin_back(void);
int  vq_folder_pin_active(void);
void vq_folder_begin_rename(int fi);
void vq_folder_begin_setpin(int fi);
void vq_folder_clear_name(void);

/* home icon drag and drop */
extern int home_drag_ai;
void home_drag_begin(int ai, int x, int y);
void home_drag_move(int x, int y);
void home_drag_end(int x, int y);
void home_bg_invalidate(void);

/* folder containers on the home screen */
int  vq_folder_count(void);
const char *vq_folder_name(int i);
int  vq_folder_locked(int i);
int  vq_folder_apps(int i, const char *ids[], int max);
int  vq_app_in_folder(int ai);
int  vq_folder_create(int ai, int aj);
int  vq_folder_add(int fi, int ai);
int  vq_folder_remove_app(int fi, int ai);
int  vq_folder_dissolve(int fi);
int  vq_folder_rename(int fi, const char *newname);
int  vq_folder_rename_active(void);
void vq_folder_rename_key(char c);
void vq_folder_rename_back(void);
void vq_folder_rename_done(void);
int  vq_folder_pin_set(int fi);
int  vq_folder_widget_list(int *out, int max);
int  vq_folder_widget_is_pinned(int fi);
int  vq_folder_widget_toggle(int fi);
void vq_folder_widget_save_order(int *idxs, int n);
int  vq_folder_sorted(int *out, int max);
int  vq_widget_folder_slot_at(int x, int y);
int  vq_widget_dragging(void);
void vq_widget_drag_begin(int slot, int x, int y);
void vq_widget_drag_move(int x, int y);
void vq_widget_drag_end(int x, int y);
int  vq_folder_kb_page(void);
void vq_folder_kb_reset_pin(void);
void vq_folder_kb_key(const struct kb_key *k);
void vq_folder_set_pin(int fi, const char *pin);
int  vq_folder_check_pin(int fi, const char *pin);
void vq_folder_tap(vqe_node_t *n, void *u);
extern int vq_folder_open;   /* folder shown by S_FOLDER, -1 = none */
extern int vq_folder_unlocked;

#endif
