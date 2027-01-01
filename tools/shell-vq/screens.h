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
    A_BT_SCAN, A_BT_NAME, A_BT_DISC, A_BT_NAME_OK, A_BT_NAME_CANCEL,
    A_APPS_OPEN, A_ACC_HAPTIC, A_ACC_LONG, A_ACC_SCREEN, A_ACC_FONT, A_ACC_AUTOROT,
    A_VOL_MEDIA, A_VOL_RING, A_VOL_ALARM, A_VOL_CALL,
    /* Home widget taps. These must stay below A_DEV_BASE: the range checks
     * for dev/Bluetooth/timezone/widget-picker actions in vq_action() would
     * otherwise hijack them (they previously landed inside the timezone
     * range, so tapping a widget changed the timezone instead). */
    A_WEATHER_REFRESH, A_CALENDAR_OPEN, A_FOLDER_WIDGET, A_WALLPAPER_EDIT,
    A_FACEID_OPEN, A_FACEID_ENROLL, A_FACEID_UNLOCK, A_FACEID_AUTOFILL,
    A_FACEID_ALT, A_FACEID_CHANGE_PIN, A_FACEID_APPS, A_FACEID_ACCESS,
    A_FACEID_APP_GATE, A_FACEID_RELOCK, A_FACEID_REMOVE, A_FACEID_REMOVE_PIN,
    A_FACEID_SHIELD, A_SHIELD_TIMEOUT,
    /* Fingerprint provider (same settings screen, same app gate). */
    A_FP_ENROLL, A_FP_REMOVE, A_FP_UNLOCK,
    /* Kho bảo mật (nova-vault) trong cùng màn hình. */
    A_VAULT_CREATE, A_VAULT_LOCK, A_VAULT_DESTROY,
    /* Display customization (Settings > Hiển thị > Tùy chỉnh). */
    A_DISPLAY_CUSTOM, A_DISPLAY_ZOOM, A_TRUE_TONE, A_FONT_FAMILY,
    A_FONT_WEIGHT, A_FONT_ITALIC, A_FONT_RESET,
    /* Select-field dropdowns (org.vqeafengine.menu look) + date picker. */
    A_SEL_FONT_FAMILY, A_SEL_FONT_SCALE, A_SEL_FONT_WEIGHT, A_SEL_ZOOM,
    A_SEL_TZ, A_DATE_PICK, A_TIME_PICK, A_TIME_PICK_MIN,
    A_SET_SEARCH, A_SET_SEARCH_CLOSE,
    /* Keyboard settings (Settings > Ban phim). Kept below A_FOLDERW_BASE
     * so all strided ranges above stay contiguous and non-overlapping. */
    A_KB_SETTINGS, A_KB_THEME_PAGE, A_KB_UPDATES_PAGE, A_KB_RESET,
    A_KB_ONEHAND_CYCLE, A_KB_TOGGLE_BASE,
    A_FOLDERW_BASE = A_KB_TOGGLE_BASE + 16,
    /* Strided bases: the range checks in vq_action() dispatch by range, so
     * each group needs as many slots as it has rows (dev options, BT
     * devices, timezones, widget toggles). Without the strides the widget
     * actions landed inside the timezone range and toggled the TZ. */
    A_DEV_BASE = A_FOLDERW_BASE + 16,
    A_BTDEV_BASE = A_DEV_BASE + 16,
    A_TZ_BASE = A_BTDEV_BASE + 16,
    A_WIDGET_BASE = A_TZ_BASE + 32,
    A_FACEID_APP_BASE = A_WIDGET_BASE + 32,
    A_APP_LAUNCH = A_FACEID_APP_BASE + 32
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
int  vq_cc_media_poll(void);
int  vq_cc_backdrop_load(void);
void vq_cc_backdrop_clear(void);
int  vq_cc_generation(void);
void vq_cc_geometry(int *top, int *h, int *panel_opa);
const uint32_t *vq_cc_base_pixels(int *w, int *h);
int  vq_cc_slider_fast_update(int id, int pct, uint32_t *frame, int fw, int fh);

/* Control Center editable feature layout (long-press / jiggle / drag across pages) */
int  vq_cc_edit_active(void);
void vq_cc_edit_exit(void);
int  vq_cc_edit_done_hit(int x, int y);
int  vq_cc_long_press(int x, int y);
int  vq_cc_press_active(void);
void vq_cc_press_move(int x, int y);
int  vq_cc_edit_drag_handle(int ox, int oy, int x, int y);
int  vq_cc_swipe_drag(int ox, int oy, int x, int y);
void vq_cc_swipe_end(void);
int  vq_cc_touch_drop(int x, int y);
int  vq_cc_page_count(void);
int  vq_cc_page_current(void);
void vq_cc_page_step(int dir);
int  vq_cc_grid_hit(int x, int y);
int  vq_cc_anim_tick(void);
void vq_cc_debug_geom(int *x, int *y, int *w, int *h, int *cw, int *ch,
                      int *page, int *pages, int *edit);

int  vq_hw(int v);
int  vq_hh(int v);
int  vq_conn_notif_poll(void);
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
int  vq_lock_pin_len(void);
int  vq_pin_check(const char *pin);
void vq_pin_set_new(const char *pin);
void vq_pin_clear(void);
void vq_pinpad_draw(vqe_node_t *root);
int  vq_pinpad_hit(int x, int y);
void vq_pinpad_dots(vqe_node_t *root, int cx, int y, int filled, int bad);

/* Shared Settings row/sub-screen builders (screens_system.c) */
int  vq_set_head(vqe_node_t *card, int x, int w, int y, const char *text);
int  vq_set_row(vqe_node_t *card, int x, int y, int w, int h,
                const char *ic, unsigned plate, const char *label,
                const char *sub, const char *value,
                int sw, int sw_on, int chev, int action, int last);
vqe_node_t *vq_sub_screen(vqe_node_t *root, const char *title);

/* Face ID & Passcode (screens_faceid.c) */
int  vq_faceid_enrolled(void);
int  vq_faceid_alt_set(void);
int  vq_faceid_real_enrolled(void);
int  vq_faceid_face_enrolled(void);
/* Fingerprint (FPC1020 via nova-fingerprint): enrolled = template count > 0. */
int  vq_fingerprint_enrolled(void);
int  vq_fingerprint_count(void);
void vq_fingerprint_action_enroll(void);
void vq_fingerprint_action_remove(void);
void vq_fingerprint_action_toggle_unlock(void);
/* Kho bảo mật: 4 = chưa tạo, 3 = đang khoá, 0 = đã mở, -1 = không có nova-vault.
 * vq_pin_ok_hook() gọi sau MỌI lần PIN đúng để mở khoá kho trong nền. */
int  vq_vault_status(int force, int *count);
void vq_pin_ok_hook(const char *pin);
void vq_vault_lock_on_lock(void);
void vq_vault_action_create(void);
void vq_vault_action_lock(void);
void vq_vault_action_destroy(void);
int  vq_faceid_lock_tap(int x, int y);
int  vq_faceid_lock_active(void);
int  vq_faceid_gate_active(void);
int  vq_faceid_pin_active(void);
int  vq_faceid_animating(void);
int  vq_faceid_tick(int64_t now_ms);
int  vq_faceid_take_unlock(void);
int  vq_faceid_gate_tap(int x, int y);
void vq_faceid_gate_cancel(void);
int  vq_faceid_launch_blocked(int app_index);
void vq_faceid_gate_open(int app_index);
void vq_build_faceid_gate(vqe_node_t *root);
void vq_faceid_lock_layer(vqe_node_t *root);
int  vq_faceid_pin_tap(int x, int y);
int  vq_faceid_settings_parent(int sub);
void vq_faceid_action_open(void);
void vq_faceid_action_enroll(void);
void vq_faceid_action_toggle_unlock(void);
void vq_faceid_action_toggle_autofill(void);
void vq_faceid_action_toggle_app_gate(void);
void vq_faceid_action_toggle_relock(void);
void vq_faceid_action_alt(void);
void vq_faceid_action_change_pin(void);
void vq_faceid_action_remove(void);
void vq_faceid_action_remove_pin(void);
void vq_faceid_action_apps(void);
void vq_faceid_action_access(void);
void vq_faceid_app_action(int app_index);
vqe_node_t *vq_build_faceid_settings(vqe_node_t *root);
void vq_faceid_host_preview(const char *what);
int  vq_faceid_host_test(void);

/* Security shield: idle privacy overlay that re-checks Face ID/PIN before
 * revealing the unchanged screen underneath. */
int  vq_shield_enabled(void);
int  vq_shield_timeout_s(void);
int  vq_shield_armed(void);
int  vq_shield_active(void);
void vq_shield_raise(void);
void vq_shield_drop(void);
int  vq_shield_should_raise(int64_t idle_ms);
int  vq_shield_tap(int x, int y);
void vq_shield_toggle(void);
void vq_shield_timeout_cycle(void);
void vq_build_shield(vqe_node_t *root);
#ifdef NOVA_SHELL_HOST
void vq_wifi_host_setup(int sub);
void vq_oobe_host_pin(int stage);
#endif

void vq_status_bar(vqe_node_t *root, int dark_ink);
void vq_status_bar_lock(vqe_node_t *root);
void vq_status_bar_light(vqe_node_t *root);
void vq_status_bar_lock_light(vqe_node_t *root);

/* Shared light Material keypad / Phone app UI (keypad_ui.c, screens_phone.c) */
void vq_light_bg(vqe_node_t *root);
void vq_light_handle(vqe_node_t *root, int y);
void vq_light_sheet(vqe_node_t *root, int top);
void vq_key_digit(vqe_node_t *root, int x, int y, int w, int h,
                  const char *digit, const char *letters, int voicemail);
void vq_key_icon(vqe_node_t *root, int x, int y, int w, int h,
                 uint32_t icon_cp, int green);
void vq_key_dialpad(vqe_node_t *root, int x, int y, int w, int h);
void vq_keypad_geo(int *x0, int *y0, int *bw, int *bh, int *gx, int *gy);
void vq_keypad_feedback(int x, int y);
void vq_phone_open(void);
vqe_node_t *vq_build_phone(vqe_node_t *root);
void vq_phone_tap(int x, int y);
#ifdef NOVA_SHELL_HOST
void vq_phone_host_number(const char *num);
int  vq_phone_host_test(void);
#endif
void vq_toast(vqe_node_t *root);
void vq_action(vqe_node_t *n, void *u);
int  vq_shell_view_id(void);
void vq_app_tap(vqe_node_t *n, void *u);
void vq_close_recent(vqe_node_t *n, void *u);
void vq_close_job(vqe_node_t *n, void *u);

/* Press ripple over one keyboard key box (view id kept by the shell). */
void vq_kb_key_feedback(const struct kb_geo *g, int page, int row, int idx,
                        int tap_x, int tap_y);
/* Shared OS keyboard (VQE rendering of nova-kb.c): one keyboard for every
 * shell screen. Geometry comes from the caller's kb_geo (kb_layout() for
 * bottom-docked keyboards, a hand-built geo for the Wi-Fi sheet); key data
 * comes from kb_rows(). tap_fn, when given, gets (row << 4) | idx per key. */
void vq_kb_sheet_geo(struct kb_geo *g, int toolbar);
void vq_kb_draw_geo(vqe_node_t *root, const struct kb_geo *g, int page,
                    int shift, void (*tap_fn)(vqe_node_t *, void *));
void vq_kb_draw_geo_ex(vqe_node_t *root, const struct kb_geo *g, int page,
                       int shift, int vi, void (*tap_fn)(vqe_node_t *, void *));
int  vq_kb_tool_hit(const struct kb_geo *g, int x, int y);
int  vq_kb_voice_toggle(void);
int  vq_kb_voice_poll(void);
int  vq_wifi_voice_apply(const char *text);

/* Clipboard history picker shown over the keyboard; apply() receives the
 * chosen entry as insertable text (TEXT/URI payload or first file path). */
void vq_clip_picker_open(void (*apply)(const char *text));
void vq_clip_picker_close(void);
int  vq_clip_picker_active(void);
void vq_clip_picker_draw(vqe_node_t *root);
int  vq_clip_picker_tap(int x, int y);
int  vq_clip_picker_long(int x, int y);

/* Long-press clipboard menu for text fields (Dán / Sao chép / Xoá hết). */
void vq_clipmenu_open(int x, int y, const char *text,
                      void (*apply)(const char *), void (*clear)(void),
                      void (*selall)(void));
void vq_clipmenu_close(void);
int  vq_clipmenu_active(void);

/* Text-field long-press hooks: return 1 when the point is inside the field. */
int  vq_folder_clipmenu(int x, int y);
void vq_folder_clear(void);
int  vq_wifi_clipmenu(int x, int y);
int  vq_settings_search_active(void);
void vq_settings_search_begin(void);
void vq_settings_search_end(void);
int  vq_settings_search_kb_page(void);
void vq_settings_search_key(const struct kb_key *k);
int  vq_settings_search_backword(void);
void vq_wifi_kb_backspace(void);
int  vq_wifi_kb_page(void);
int  vq_bt_name_active(void);
void vq_bt_name_begin(void);
void vq_bt_name_end(void);
int  vq_bt_name_kb_page(void);
void vq_bt_name_key(const struct kb_key *k);
void vq_bt_name_commit(void);
int  vq_bt_name_backword(void);
int  vq_bt_discoverable(void);
void vq_bt_discoverable_toggle(void);
const char *vq_bt_alias(void);
int  vq_btpair_active(void);
int  vq_btpair_poll(void);
void vq_build_btpair(vqe_node_t *root);
int  vq_btpair_tap(int x, int y);
#ifdef NOVA_SHELL_HOST
void vq_btpair_preview(const char *mac, const char *name, int has_pass, int pass);
#endif
int  vq_settings_search_clipmenu(int x, int y);
void vq_settings_search_clipboard_picker(void);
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
int  vq_wallpaper_poll(void);
extern int vq_ctx_open;

/* Select-field dropdown menus (org.vqeafengine.menu look: anchored panel,
 * check on the current option) and the "Chọn ngày" date picker dialog. */
enum {
    VQ_SEL_NONE = 0, VQ_SEL_FONT_FAMILY, VQ_SEL_FONT_SCALE,
    VQ_SEL_FONT_WEIGHT, VQ_SEL_ZOOM, VQ_SEL_TZ
};
extern int vq_sel_open_id;
void vq_sel_open_for(int id);
void vq_sel_close(void);
int  vq_sel_fill(int id, const char **labels, int *cur, int max);
void vq_sel_choose(int id, int idx);
void vq_sel_anchor(int id, int *x, int *y, int *w, int *h);
void vq_datepick_show(void);
void vq_datepick_close(void);
int  vq_datepick_active(void);
int  vq_datepick_year_active(void);
void vq_datepick_year_close(void);
void vq_timepick_show(int hour, int minute, int sel);
void vq_timepick_close(void);
int  vq_timepick_active(void);

/* Uninstall confirmation modal + async package removal */
int  vq_dialog_active(void);
int  vq_dialog_dismiss(void);
void vq_dialog_cancel_all(void);
void vq_uninstall_open(int ai);
void vq_uninstall_tick(void);
#ifdef NOVA_SHELL_HOST
int  vq_uninstall_host_test(void);
void vq_uninstall_host_preview(void);
#endif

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
int  vq_appinfo_back_target(void);
void vq_appctx_host_preview(const char *mode);
int  vq_appctx_host_test(void);
void vq_ctx_menu_rect_host(int *x, int *y, int *w, int *h);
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
/* edit / jiggle mode, edge scrolling and persisted layout */
void vq_home_edit_begin(void);
void vq_home_edit_exit(void);
int  vq_home_edit_active(void);
int  vq_home_drag_active(void);
int  vq_home_edit_done_hit(int x, int y);
int  vq_home_anim_tick(void);
void vq_home_layout_invalidate(void);
void vq_home_layout_folder_renamed(const char *old_name, const char *new_name);
#ifdef NOVA_SHELL_HOST
int  vq_home_host_dock_test(void);
int  vq_home_host_wallpaper_test(void);
#endif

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
int  vq_folder_kb_backword(void);
void vq_folder_set_pin(int fi, const char *pin);
int  vq_folder_check_pin(int fi, const char *pin);
void vq_folder_tap(vqe_node_t *n, void *u);
extern int vq_folder_open;   /* folder shown by S_FOLDER, -1 = none */
extern int vq_folder_unlocked;

/* Keyboard settings (screens_system.c) */
vqe_node_t *vq_build_kb_settings(vqe_node_t *root);
int  vq_kb_settings_parent(int sub);
void vq_kb_settings_action(int action);
void vq_kb_settings_toggle(int slot);
#ifdef NOVA_SHELL_HOST
void vq_kb_settings_host_preview(int sub);
int  vq_kb_settings_host_test(void);
#endif

#endif
