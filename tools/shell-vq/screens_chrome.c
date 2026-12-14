#include "shell_vq.h"
#include "screens.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>

int bright_x, bright_y, bright_w = 1, bright_h = 1;
int vol_x, vol_y, vol_w = 1, vol_h = 1;
int wifi_tile_x, wifi_tile_y, wifi_tile_w, wifi_tile_h;
int bt_tile_x, bt_tile_y, bt_tile_w, bt_tile_h;
vqe_node_t *apps_view;

/* Reference layout is 390dp wide / 844dp tall on the short edge, so both
 * axes keep the same physical unit when the screen rotates. */
static int vq_u(void)
{
    int a = SW(), b = SH();
    return a < b ? a : b;
}
int vq_hw(int v) { return v * vq_u() / 390; }
int vq_hh(int v) { return v * vq_u() / 390; }

int vq_bt_up(void)
{
    return shell_bt_on() || access("/sys/class/net/bt-pan", F_OK) == 0;
}

static const unsigned TINTS[] = {
    0x0A84FF, 0x30B0C7, 0xFF9F0A, 0xBF5AF2, 0xFF375F,
    0x30D158, 0x5E5CE6, 0xFFD60A, 0xFF453A, 0x30B0C7
};

unsigned vq_tint(const char *name){
    static const struct { const char *key; unsigned rgb; } M[] = {
        { "phone", 0x30D158 }, { "message", 0x0A84FF }, { "browser", 0x30B0C7 },
        { "chrome", 0xFF453A }, { "mail", 0x0A84FF }, { "music", 0xFF375F },
        { "video", 0xFF453A }, { "record", 0xFF453A }, { "camera", 0x8E8E93 },
        { "setting", 0x8E8E93 }, { "about", 0x8E8E93 }, { "photo", 0xFF9F0A },
        { "gallery", 0xFF9F0A }, { "weather", 0x0A84FF }, { "note", 0xFFD60A },
        { "radio", 0xFF9F0A }, { "map", 0x30D158 }, { "store", 0x0A84FF },
        { "clock", 0x30B0C7 }, { "calendar", 0xFF453A }, { "calc", 0xFF9F0A },
        { "file", 0x0A84FF }, { "contact", 0x0A84FF }, { "terminal", 0x48484A },
        { "assistant", 0xBF5AF2 }, { "wi", 0x30B0C7 }, { "recent", 0x5E5CE6 },
        { "keyboard", 0x8E8E93 }, { "game", 0x30D158 },
        { "home", 0x0A84FF }, { "bot", 0xBF5AF2 }, { "smart", 0xBF5AF2 },
    };
    char low[64];
    int i = 0;
    unsigned hash = 0;
    if(!name) return TINTS[0];
    for(; name[i] && i < 63; i++) {
        low[i] = (char)tolower((unsigned char)name[i]);
        hash = hash * 31u + (unsigned char)low[i];
    }
    low[i] = 0;
    for(unsigned k = 0; k < sizeof(M) / sizeof(M[0]); k++)
        if(strstr(low, M[k].key)) return M[k].rgb;
    return TINTS[hash % (sizeof(TINTS) / sizeof(TINTS[0]))];
}

/* ---------- small builders ---------- */
vqe_node_t *vq_nd(vqe_node_t *p) { return vqe_node_new(p); }

/* App icon: the package's own metadata icon when it has one, else the
 * system glyph for that app. */
int vq_app_has_icon(int ai)
{
    return ai >= 0 && ai < napps && apps[ai].icon_px && apps[ai].icon_w > 0;
}

void vq_app_icon(vqe_node_t *parent, int ai, int x, int y, int size,
                 vqe_color_t col)
{
    if(ai >= 0 && ai < napps && apps[ai].icon_px && apps[ai].icon_w > 0) {
        int iw = apps[ai].icon_w, ih = apps[ai].icon_h;
        vqe_node_t *im = vqe_image_rgba(parent, apps[ai].icon_px, iw, ih, 1);
        if(im) {
            /* The engine samples the bitmap into the node box, so the icon
             * fills the same slot as a system glyph, alpha included. */
            vq_box(im, x, y, size, size);
            return;
        }
    }
    vq_icon(parent, shell_icon_cp_for_app(ai >= 0 && ai < napps ? apps[ai].name : ""),
            x, y, size, col);
}

/* Character-limited icon caption ("Liên Quân Mo..."). */
void vq_short_label(const char *in, char *out, size_t n, int maxchars)
{
    int i = 0, chars = 0;
    while(in[i] && chars < maxchars) {
        unsigned char c = (unsigned char)in[i];
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        i += len;
        chars++;
    }
    if(in[i])
        snprintf(out, n, "%.*s...", i, in);
    else
        snprintf(out, n, "%s", in);
}

/* Unread notification count for an app: /opt/state/notif/<id>. */
int vq_app_badge(int ai)
{
    if(ai < 0 || ai >= napps)
        return 0;
    char p[160];
    snprintf(p, sizeof(p), "/opt/state/notif/%s", apps[ai].id);
    return nv_read_int(p, 0);
}

/* Red count bubble at the corner of an app icon. */
void vq_app_badge_draw(vqe_node_t *parent, int ai, int x, int y, int size)
{
    int n = vq_app_badge(ai);
    if(n <= 0)
        return;
    char b[8];
    snprintf(b, sizeof(b), "%d", n > 99 ? 99 : n);
    int r = size / 4 > SDP(8) ? size / 4 : SDP(8);
    int bx = x + size - r, by = y + r;
    vq_fill(parent, bx - r, by - r, 2 * r, 2 * r, C(0xFF3B30), 255, r);
    vqe_node_t *t = vq_lab(parent, b, SDP(9), C(0xFFFFFF), VQE_TEXT_CENTER);
    vq_text_in(t, bx - r, by - r, 2 * r, 2 * r, VQE_TEXT_CENTER);
}

/* Tinted square behind an app glyph. Packages that ship their own icon art
 * are drawn as-is (no OS ring or plate behind them). */
void vq_app_plate(vqe_node_t *parent, int ai, int x, int y, int size)
{
    if(ai >= 0 && ai < napps && apps[ai].icon_px)
        return;
    vq_fill(parent, x, y, size, size,
            C(vq_tint(ai >= 0 && ai < napps ? apps[ai].name : "")),
            255, size * 22 / 100);
}

void vq_box(vqe_node_t *n, int x, int y, int w, int h)
{
    vqe_node_set_pos(n, (int16_t)x, (int16_t)y);
    vqe_node_set_size(n, w, h);
}

vqe_node_t *vq_fill(vqe_node_t *p, int x, int y, int w, int h,
                    vqe_color_t c, uint8_t opa, int radius)
{
    vqe_node_t *n = vq_nd(p);
    vq_box(n, x, y, w, h);
    n->style.bg = c;
    n->style.bg_opa = opa;
    n->style.radius = (int16_t)radius;
    return n;
}

vqe_node_t *vq_lab(vqe_node_t *p, const char *text, int px,
                   vqe_color_t col, int align)
{
    vqe_node_t *n = vqe_label(p, text, shell_font(px), col);
    if(!n) return NULL;
    n->style.wrap = false;
    n->style.text_align = (vqe_text_align_t)align;
    return n;
}

void vq_text_in(vqe_node_t *n, int x, int y, int w, int h, int align)
{
    if(!n) return;
    int lh = n->font ? vqe_font_line_height(n->font) : SDP(14);
    n->style.wrap = false;
    n->style.text_align = (vqe_text_align_t)align;
    vqe_node_set_pos(n, (int16_t)x, (int16_t)(y + (h - lh) / 2));
    vqe_node_set_size(n, w, lh);
}

void vq_icon(vqe_node_t *p, uint32_t cp, int x, int y, int size,
             vqe_color_t tint)
{
    vqe_font_t *f = shell_icon_font(size);
    if(!f) return;
    char txt[8];
    txt[0] = (char)(0xE0 | ((cp >> 12) & 0x0F));
    txt[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    txt[2] = (char)(0x80 | (cp & 0x3F));
    txt[3] = 0;

    vqe_node_t *n = vqe_label(p, txt, f, tint);
    if(!n) return;
    int lh = vqe_font_line_height(f);
    n->style.wrap = false;
    n->style.text_align = VQE_TEXT_CENTER;
    vq_box(n, x, y + (size - lh) / 2, size, lh);
}

void vq_line(vqe_node_t *p, int x, int y, int w)
{
    vq_fill(p, x, y, w, 1, pal()->line, 40, 0);
}

/* ---------- actions ---------- */
static int power_armed;
static time_t power_armed_until;

void vq_app_tap(vqe_node_t *n, void *u)
{
    (void)n;
    shell_vibrate(10);
    pending_launch = (int)(intptr_t)u;
}

/* ---------- long-press context menu on home / apps ---------- */

int vq_ctx_open, vq_ctx_ai, vq_ctx_x, vq_ctx_y;
static int vq_ctx_empty;      /* long press on empty home space */
static int vq_dlg;                /* 0 none, 1 info, 2 uninstall confirm */
static char vq_dlg_title[64];
static char vq_dlg_msg[384];

static void dlg_close(void *u)
{
    (void)u;
    vq_dlg = 0;
    shell_dirty = 1;
}

static void dlg_uninstall(void *u)
{
    (void)u;
    if(vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        char cmd[440];
        snprintf(cmd, sizeof(cmd), "rm -rf '/opt/apps/%s'", apps[vq_ctx_ai].id);
        int rc = system(cmd);
        shell_toast(rc == 0 ? "Đã gỡ cài đặt" : "Gỡ cài đặt thất bại");
        shell_scan_apps();
        if(shell_screen == S_APPINFO)
            shell_screen = S_HOME;
    }
    vq_dlg = 0;
    shell_dirty = 1;
}

static void ctx_info(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    if(vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        vq_appinfo_ai = vq_ctx_ai;
        shell_screen = S_APPINFO;
    }
    shell_dirty = 1;
}

static void ctx_uninstall(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    if(vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        snprintf(vq_dlg_title, sizeof(vq_dlg_title), "Gỡ cài đặt?");
        snprintf(vq_dlg_msg, sizeof(vq_dlg_msg),
                 "%s sẽ bị xoá khỏi máy.", apps[vq_ctx_ai].name);
        vq_dlg = 2;
    }
    shell_dirty = 1;
}

/* Long press on an app icon: remember it and open the menu. */
int vq_icon_at(int x, int y)
{
    vqe_node_t *n = vq_root() ? vqe_node_hit(vq_root(), x, y) : NULL;
    while(n && n->on_tap != vq_app_tap)
        n = n->parent;
    if(!n)
        return -1;
    int ai = (int)(intptr_t)n->user;
    return (ai >= 0 && ai < napps) ? ai : -1;
}

void vq_ctx_open_at(int ai, int x, int y)
{
    if(ai < 0 || ai >= napps || vq_dlg)
        return;
    vq_ctx_empty = 0;
    vq_ctx_ai = ai;
    vq_ctx_x = x;
    vq_ctx_y = y;
    vq_ctx_open = 1;
    shell_vibrate(14);
    shell_dirty = 1;
}

void vq_home_long(int x, int y)
{
    if(shell_screen != S_HOME && shell_screen != S_APPS)
        return;
    int ai = vq_icon_at(x, y);
    if(ai < 0 && shell_screen == S_HOME)
        vq_ctx_empty_open(x, y);
    else
        vq_ctx_open_at(ai, x, y);
}

/* Long press on empty home space: widgets / customise / edit page / wallpaper. */
void vq_ctx_empty_open(int x, int y)
{
    vq_ctx_empty = 1;
    vq_ctx_ai = -1;
    vq_ctx_x = x;
    vq_ctx_y = y;
    vq_ctx_open = 1;
    shell_vibrate(14);
    shell_dirty = 1;
}

static void ctx_widgets(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_settings_sub = 16;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void ctx_customize(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_settings_sub = 10;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void ctx_editpage(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    shell_toast(vq_home_pages() > 1 ? "Đang sửa trang" : "Chỉ có một trang");
    shell_dirty = 1;
}

static void ctx_wallpaper(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_wall_cycle();
    shell_dirty = 1;
}

/* Added on top of the rebuilt sheet: context menu or dialog. */
void vq_shell_overlays(vqe_node_t *root)
{
    if(!root)
        return;
    if(!vq_ctx_open && !vq_dlg)
        return;
    /* QEAF widgets are sized for a 390-unit reference design; the shell runs
     * its own chrome at 150%, but menus must match the panel. */
    qeaf_scale(SW() * 100 / 390);
    if(vq_ctx_open && vq_ctx_empty) {
        qeaf_context_menu_t m = qeaf_context_menu(root, vq_ctx_x, vq_ctx_y);
        qeaf_context_item(&m, "Tiện ích", QEAF_TONE_NEUTRAL, ctx_widgets, NULL);
        qeaf_context_item(&m, "Tùy chỉnh", QEAF_TONE_NEUTRAL, ctx_customize, NULL);
        qeaf_context_item(&m, "Sửa trang", QEAF_TONE_NEUTRAL, ctx_editpage, NULL);
        qeaf_context_item(&m, "Sửa hình nền", QEAF_TONE_NEUTRAL, ctx_wallpaper, NULL);
    } else if(vq_ctx_open && vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        struct sapp *a = &apps[vq_ctx_ai];
        qeaf_context_menu_t m = qeaf_context_menu(root, vq_ctx_x, vq_ctx_y);
        if(strcmp(a->exec, "@builtin"))
            qeaf_context_item(&m, "Gỡ cài đặt", QEAF_TONE_NEGATIVE,
                              ctx_uninstall, NULL);
        qeaf_context_item(&m, "Thông tin", QEAF_TONE_NEUTRAL, ctx_info, NULL);
    } else if(vq_dlg) {
        qeaf_dialog_t d = qeaf_dialog(root, vq_dlg_title, vq_dlg_msg);
        if(vq_dlg == 2) {
            qeaf_dialog_action(&d, "Huỷ", QEAF_VARIANT_SECONDARY, dlg_close, NULL);
            qeaf_dialog_action(&d, "Gỡ", QEAF_VARIANT_DANGER, dlg_uninstall, NULL);
        } else {
            qeaf_dialog_action(&d, "Đóng", QEAF_VARIANT_PRIMARY, dlg_close, NULL);
        }
    }
    qeaf_scale(150);   /* back to the shell's own chrome scale */
}

void vq_close_recent(vqe_node_t *n, void *u)
{
    (void)n;
    int i = (int)(intptr_t)u;
    if(i >= 0 && i < nrecent) {
        recent_remove(recent_ids[i]);
        shell_persist_recent();
    }
    shell_dirty = 1;
}

void vq_close_job(vqe_node_t *n, void *u)
{
    (void)n;
    int ai = (int)(intptr_t)u;
    if(ai >= 0) shell_job_close(apps[ai].id);
    shell_dirty = 1;
}

void vq_action(vqe_node_t *n, void *u)
{
    (void)n;
    int action = (int)(intptr_t)u;
    shell_vibrate(12);

    /* Developer options rows share one range of action ids. */
    if(action >= A_TZ_BASE && action < A_TZ_BASE + 32) {
        vq_tz_pick(action - A_TZ_BASE);
        return;
    }
    if(action >= A_WIDGET_BASE && action < A_WIDGET_BASE + 16) {
        vq_widget_toggle(action - A_WIDGET_BASE);
        return;
    }
    if(action >= A_BTDEV_BASE && action < A_TZ_BASE) {
        bt_connect_idx(action - A_BTDEV_BASE);
        return;
    }
    if(action >= A_DEV_BASE && action < A_BTDEV_BASE) {
        dev_cycle(action - A_DEV_BASE);
        return;
    }

    switch(action) {
    case A_THEME:
        shell_set_theme(!shell_theme_dark);
        shell_dirty = 1;
        break;
    case A_ROTATE:
        shell_rotate();
        break;
    case A_TORCH:
        shell_torch(!torch_on());
        shell_dirty = 1;
        break;
    case A_CAMERA:
        pending_launch = app_find("camera");
        if(pending_launch < 0)
            shell_toast("Không tìm thấy Camera");
        shell_dirty = 1;
        break;
    case A_LOCK:
        shell_screen = S_LOCK;
        shell_dirty = 1;
        break;
    case A_HOME:
        shell_screen = S_HOME;
        shell_dirty = 1;
        break;
    case A_RECENTS:
        shell_screen = S_RECENTS;
        shell_dirty = 1;
        break;
    case A_CLEAR_ALL: {
        for(int k = nrecent - 1; k >= 0; k--)
            recent_remove(recent_ids[k]);
        shell_persist_recent();
        shell_job_clear();
        vq_rec_page = 0;
        shell_dirty = 1;
        break;
    }
    case A_SETTINGS:
        if(vq_oobe_wifi) {
            vq_oobe_wifi = 0;
            shell_screen = S_OOBE;
        } else {
            if(shell_screen != S_SETTINGS) vq_settings_from = shell_screen;
            vq_settings_sub = 0;
            shell_screen = S_SETTINGS;
        }
        shell_dirty = 1;
        break;
    case A_BACK:
        /* Android-style: sub-pages pop one level, the sheet itself returns
         * to the screen it was opened from instead of jumping home. */
        if(vq_oobe_wifi) {
            vq_oobe_wifi = 0;
            shell_screen = S_OOBE;
        } else if(vq_settings_sub)
            vq_settings_sub = (vq_settings_sub == 4 || vq_settings_sub == 5)
                              ? 1 : 0;
        else {
            int to = vq_settings_from;
            if(to == S_SETTINGS || to == S_LOCK) to = S_HOME;
            shell_screen = to;
        }
        shell_dirty = 1;
        break;
    case A_APP_BACK:
        shell_screen = S_HOME;
        shell_dirty = 1;
        break;
    case A_APP_UNINSTALL:
        vq_ctx_ai = vq_appinfo_ai;
        ctx_uninstall(NULL);
        break;
    case A_UNKNOWN_SRC: {
        int on = nv_read_int("/opt/state/unknown_sources", 1) != 0;
        FILE *f = fopen("/opt/state/unknown_sources", "w");
        if(f) {
            fprintf(f, "%d\n", on ? 0 : 1);
            fclose(f);
        }
        shell_toast(on ? "Đã tắt nguồn không xác định"
                       : "Đã bật nguồn không xác định");
        shell_dirty = 1;
        break;
    }
    case A_HOME_SETTINGS:
        vq_settings_sub = 10;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_HOME_GRID: {
        static const char *G[] = { "4x6", "4x7", "5x6", "5x7", "6x6", "6x7" };
        char gc[16] = "";
        nv_read_str("/opt/state/home_grid", gc, sizeof(gc));
        int i = -1;
        for(int k = 0; k < 6; k++)
            if(!strcmp(G[k], gc)) i = k;
        i = (i + 1) % 6;
        FILE *f = fopen("/opt/state/home_grid", "w");
        if(f) {
            fprintf(f, "%s\n", G[i]);
            fclose(f);
        }
        shell_toast("Bố cục %s", G[i]);
        shell_dirty = 1;
        break;
    }
    case A_HOME_LOCKLAYOUT:
    case A_HOME_DTAP:
    case A_HOME_LOCKON:
    case A_REC_MEM: {
        const char *path = action == A_HOME_LOCKLAYOUT ? "/opt/state/home_locklayout" :
                           action == A_HOME_DTAP ? "/opt/state/home_dtap" :
                           action == A_HOME_LOCKON ? "/opt/state/home_lockon" :
                           "/opt/state/recents_mem";
        int on = nv_read_int(path, 0) != 0;
        FILE *f = fopen(path, "w");
        if(f) {
            fprintf(f, "%d\n", on ? 0 : 1);
            fclose(f);
        }
        shell_dirty = 1;
        break;
    }
    case A_DT_SETTINGS:
        vq_settings_sub = 11;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_DEV_SETTINGS:
        vq_settings_sub = 12;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_DT_AUTO:
    case A_DT_24H:
    case A_DT_DUAL: {
        const char *path = action == A_DT_AUTO ? "/opt/state/time_auto" :
                           action == A_DT_24H ? "/opt/state/time24" :
                           "/opt/state/dual_clock";
        int def = action == A_DT_DUAL ? 0 : 1;
        int on = nv_read_int(path, def) != 0;
        FILE *f = fopen(path, "w");
        if(f) {
            fprintf(f, "%d\n", on ? 0 : 1);
            fclose(f);
        }
        shell_dirty = 1;
        break;
    }
    case A_DT_TZ:
        vq_settings_sub = 14;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_ACC_SCREEN:
        vq_settings_sub = 15;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_ACC_HAPTIC:
        shell_set_haptics(!shell_haptics);
        shell_dirty = 1;
        break;
    case A_ACC_LONG: {
        int lp = nv_read_int("/opt/state/long_press_ms", 500);
        lp = lp <= 300 ? 500 : lp == 500 ? 800 : 250;
        FILE *f = fopen("/opt/state/long_press_ms", "w");
        if(f) {
            fprintf(f, "%d\n", lp);
            fclose(f);
        }
        shell_toast("Chạm và giữ: %d ms", lp);
        shell_dirty = 1;
        break;
    }
    case A_DT_DAY:
        shell_clock_adjust(86400);
        shell_dirty = 1;
        break;
    case A_DT_HOUR:
        shell_clock_adjust(3600);
        shell_dirty = 1;
        break;
    case A_DT_MIN:
        shell_clock_adjust(600);
        shell_dirty = 1;
        break;
    case A_BT_SCREEN:
        vq_settings_sub = 13;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_BT_SCAN:
        system("bluetoothctl --timeout 6 scan on >/tmp/btscan.log 2>&1 &");
        shell_toast("Đang quét thiết bị Bluetooth");
        shell_dirty = 1;
        break;
    case A_APPS_OPEN:
        shell_screen = S_APPS;
        shell_dirty = 1;
        break;
    case A_WIFI_PAGE:
        vq_settings_sub = 1;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_CLEAR_RECENT:
        shell_job_clear();
        nrecent = 0;
        shell_persist_recent();
        shell_dirty = 1;
        break;
    case A_WIFI: {
        int on = shell_wifi_on() != 1;
        if(shell_wifi_set(on) == 0) {
            shell_toast(on ? "Wi-Fi: bật" : "Wi-Fi: tắt");
            if(on) {
                int drc = system("(sleep 2; udhcpc -i wlan0 -n -q -t 8 -T 1) "
                                 ">/dev/null 2>&1 </dev/null &");
                (void)drc;
            }
        } else {
            shell_toast("Không có thiết bị Wi-Fi");
        }
        shell_dirty = 1;
        break;
    }
    case A_BT: {
        int on = !shell_bt_on();
        if(shell_bt_set(on) == 0)
            shell_toast(on ? "Bluetooth: bật" : "Bluetooth: tắt");
        else
            shell_toast("Không có Bluetooth");
        shell_dirty = 1;
        break;
    }
    case A_ASSIST:
        shell_toast("Trợ lý chưa khả dụng");
        shell_dirty = 1;
        break;
    case A_INFO:
        shell_toast("NovaLinux violet · VQGraphies");
        shell_dirty = 1;
        break;
    case A_HAPTIC:
        shell_set_haptics(!shell_haptics);
        shell_vibrate(20);
        shell_dirty = 1;
        break;
    case A_CPU:
        shell_cycle_cpu();
        shell_toast(shell_cpu_mode == 1 ? "CPU: hiệu năng cao" :
                    shell_cpu_mode == 2 ? "CPU: tiết kiệm pin" :
                    "CPU: cân bằng");
        shell_dirty = 1;
        break;
    case A_DEEP:
        shell_set_deepsleep(!shell_deepsleep);
        shell_toast(shell_deepsleep ? "Ngủ sâu: bật" : "Ngủ sâu: tắt");
        shell_dirty = 1;
        break;
    case A_POWER:
        if(power_armed && time(NULL) <= power_armed_until) {
            shell_poweroff();
        } else {
            power_armed = 1;
            power_armed_until = time(NULL) + 3;
            shell_toast("Nhấn lần nữa để tắt nguồn");
        }
        shell_dirty = 1;
        break;
    case A_VOLUME:
        shell_set_volume(shell_volume >= 100 ? 0 : shell_volume + 10);
        shell_toast("Âm lượng %d%%", shell_volume);
        shell_dirty = 1;
        break;
    case A_BRIGHT: {
        int v = shell_bright + 2048;
        if(v > 4095) v = 40;
        shell_set_brightness(v);
        shell_toast("Độ sáng %d%%",
                    (shell_bright - 40) * 100 / (4095 - 40));
        shell_dirty = 1;
        break;
    }
    case A_BATINFO: {
        char v[32] = "", t[32] = "", h[32] = "", u[16] = "";
        nv_read_str("/sys/class/power_supply/battery/voltage_now", v, sizeof(v));
        nv_read_str("/sys/class/power_supply/battery/temp", t, sizeof(t));
        nv_read_str("/sys/class/power_supply/battery/health", h, sizeof(h));
        nv_read_str("/sys/class/power_supply/usb/online", u, sizeof(u));
        long mv = atol(v), deci = atol(t);
        shell_toast("%ld.%02ld V · %ld.%ld°C · %s · %s",
                    mv / 1000000, (mv / 10000) % 100,
                    deci / 10, deci % 10,
                    h[0] ? h : "?",
                    u[0] == '1' ? "đang cắm sạc" : "pin");
        shell_dirty = 1;
        break;
    }
    default:
        break;
    }
}

/* ---------- status bar ---------- */
static void battery_icon(vqe_node_t *root, int xr, int cy, int u,
                         vqe_color_t ink, vqe_color_t dim,
                         int cap, int charging)
{
    const shell_pal_t *P = pal();
    int bw = 25 * u, bh = 14 * u, tip = 2 * u;
    int x = xr - bw - tip, y = cy - bh / 2;
    vqe_color_t col = charging ? P->accent :
                      (cap >= 0 && cap <= 15 ? P->danger : ink);

    vqe_node_t *out = vq_nd(root);
    vq_box(out, x, y, bw, bh);
    out->style.border = dim;
    out->style.border_opa = 200;
    out->style.border_w = 2 * u;
    out->style.radius = bh / 2;

    vq_fill(root, xr - tip, cy - 3 * u, tip, 6 * u, dim, 200, tip / 2);

    if(cap < 0) return;
    int pad = 4 * u;
    int fillw = (bw - 2 * pad) * (cap > 100 ? 100 : cap) / 100;
    if(cap > 0 && fillw < 2 * u) fillw = 2 * u;
    if(fillw > 0)
        vq_fill(root, x + pad, y + pad, fillw, bh - 2 * pad, col, 230,
                (bh - 2 * pad) / 4);

    if(charging) {
        int bx = x + bw / 2, by = cy - 5 * u;
        vq_fill(root, bx - u, by, 3 * u, 4 * u, C(0x0C1013), 255, 0);
        vq_fill(root, bx - 2 * u, by + 4 * u, 3 * u, 4 * u, C(0x0C1013), 255, 0);
    }
}

static void wifi_glyph(vqe_node_t *root, int cx, int cy, int u, vqe_color_t col)
{
    int y = cy - 7 * u;
    vq_fill(root, cx - 10 * u, y, 20 * u, 2 * u, col, 255, u);
    vq_fill(root, cx - 7 * u, y + 4 * u, 14 * u, 2 * u, col, 255, u);
    vq_fill(root, cx - 4 * u, y + 8 * u, 8 * u, 2 * u, col, 255, u);
    vq_fill(root, cx - u, y + 12 * u, 2 * u, 2 * u, col, 255, u);
}

static void signal_bars(vqe_node_t *root, int xr, int cy, int u, int bars,
                        vqe_color_t col, vqe_color_t dim)
{
    for(int i = 0; i < 4; i++) {
        int h = (14 + 10 * i) * u / 3;
        int x = xr - (4 - i) * 5 * u;
        vq_fill(root, x, cy + 8 * u - h, 3 * u, h, i < bars ? col : dim,
                255, u / 2);
    }
}

static int status_bar_common(vqe_node_t *root, int dark_ink, const char *left)
{
    const shell_pal_t *P = pal();
    vqe_color_t ink = dark_ink ? P->ink : C(0xFFFFFF);
    vqe_color_t dim = dark_ink ? P->ink2 : C(0xE6EFFB);

    int side = SW() < SH() ? SW() : SH();
    int u = side / 360;
    if(u < 1) u = 1;
    int h = 24 * u;
    int cy = h / 2;
    int xr = SW() - 16 * u;

    struct nv_status_info si;
    nv_status_collect(&si);

    if(left) {
        vqe_node_t *op = vq_lab(root, left, 14 * u, ink, VQE_TEXT_LEFT);
        vq_text_in(op, 16 * u, 0, SW() / 2, h, VQE_TEXT_LEFT);
    } else {
        char t[16];
        shell_clock_str(t, sizeof(t));
        vqe_node_t *clk = vq_lab(root, t, 16 * u, ink, VQE_TEXT_LEFT);
        vq_text_in(clk, 16 * u, 0, 130 * u, h, VQE_TEXT_LEFT);
    }

    int ps = u > 1 ? u - 1 : 1;
    char pc[16];
    if(si.cap >= 0)
        snprintf(pc, sizeof(pc), "%d%%", si.cap > 100 ? 100 : si.cap);
    else
        snprintf(pc, sizeof(pc), "--");
    vqe_color_t bcol = si.cap >= 0 && si.cap <= 15 ? P->danger :
                       (si.cap >= 100 ? P->good : ink);
    vqe_node_t *pct = vq_lab(root, pc, 16 * ps, bcol, VQE_TEXT_RIGHT);
    vq_text_in(pct, xr - 25 * u - 7 * u - 90 * u, cy - 8 * ps, 90 * u,
               16 * ps, VQE_TEXT_RIGHT);

    battery_icon(root, xr, cy, u, ink, dim, si.cap, si.charging);
    wifi_glyph(root, xr - 68 * u, cy, u, si.wifi ? P->accent : dim);
    signal_bars(root, xr - 84 * u, cy, u, si.bars, ink, dim);

    return h;
}

void vq_status_bar(vqe_node_t *root, int dark_ink)
{
    status_bar_common(root, dark_ink, NULL);
}

void vq_status_bar_lock(vqe_node_t *root)
{
    status_bar_common(root, 1, "NovaLinux");
}

void vq_toast(vqe_node_t *root)
{
    const char *msg = shell_toast_msg();
    if(!msg) return;

    int w = SW() - SDP(120), h = SDP(46);
    vq_fill(root, SDP(60), SH() - SDP(150), w, h, C(0x000000), 180, SDP(23));
    vqe_node_t *t = vq_lab(root, msg, SDP(14), C(0xFFFFFF), VQE_TEXT_CENTER);
    vq_text_in(t, SDP(60), SH() - SDP(150), w, h, VQE_TEXT_CENTER);
}

/* ---------- app grid cell ---------- */
vqe_node_t *vq_app_cell(vqe_node_t *parent, int i, int x, int y,
                        int plate, int scale, int with_label)
{
    const shell_pal_t *P = pal();
    int pm = plate + SDP(8);

    vqe_node_t *cell = vq_nd(parent);
    vq_box(cell, x - SDP(8), y - SDP(8), pm, pm + (with_label ? SDP(44) : 0));

    vq_app_plate(parent, i, x, y, plate);
    vq_app_icon(parent, i, x + (plate - 26 * scale) / 2,
                y + (plate - 26 * scale) / 2, 26 * scale, C(0xFFFFFF));

    if(with_label) {
        int lpx = SDP(12);
        vqe_node_t *l = vq_lab(parent, apps[i].name, lpx, P->ink,
                               VQE_TEXT_CENTER);
        if(l) vq_text_in(l, x - vq_hw(15), y + plate + plate * 4 / 60,
                         plate + vq_hw(30), lpx + SDP(6), VQE_TEXT_CENTER);
    }

    vqe_node_set_tap(cell, vq_app_tap, (void *)(intptr_t)i);
    return cell;
}
