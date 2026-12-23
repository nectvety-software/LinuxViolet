#include "shell_vq.h"
#include "screens.h"
#include "nova-clipboard.h"
#include "nova-kb-voice.h"
#include "feedback_vq.h"
#include "datetime_vq.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include "nova-status.h"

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
        { "iot", 0x30B0C7 }, { "usb", 0x30B0C7 }, { "bluetooth", 0x0A84FF },
        { "esp", 0x30D158 },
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

/* Character-limited icon caption ("Liên Quân Mo..."). The ellipsis counts
 * inside the budget, so a 12-char caption is 9 letters + "..." and always
 * fits the cell it was sized for. */
void vq_short_label(const char *in, char *out, size_t n, int maxchars)
{
    if(maxchars < 4)
        maxchars = 4;
    int total = 0;
    for(int i = 0; in[i]; ) {
        unsigned char c = (unsigned char)in[i];
        i += c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        total++;
    }
    if(total <= maxchars) {
        snprintf(out, n, "%s", in);
        return;
    }
    int i = 0, chars = 0;
    while(in[i] && chars < maxchars - 3) {
        unsigned char c = (unsigned char)in[i];
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        i += len;
        chars++;
    }
    snprintf(out, n, "%.*s...", i, in);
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
    vq_feedback_cancel_all();
    shell_vibrate(10);
    /* Homo-OS-style launch card: start from the real icon rectangle, not
     * the finger point. VQE cell nodes include 8dp hit padding around the
     * plate (and a label row); dock cells are the icon square itself.
     * Fallback (recents card, external callers) uses a 60dp icon centered
     * at the tap point. */
    int fallback = SW() * 60 / 390;
    if(fallback < SDP(40)) fallback = SDP(40);
    int x = shell_tap_x - fallback / 2;
    int y = shell_tap_y - fallback / 2;
    int w = fallback, h = fallback;
    int pad = SDP(8);
    if(n && n->w > 0 && n->h > 0) {
        if(n->h - n->w > 4) {
            /* Home/app-grid cell: 8dp hit padding on the left/top around
             * the plate plus a label row below it. */
            if(abs(n->w - (fallback + pad)) <= 4) {
                w = h = n->w - pad;
                x = n->x + pad;
                y = n->y + pad;
            }
        } else if(abs(n->h - n->w) <= 4) {
            if(abs(n->w - (fallback + pad)) <= 4) {
                /* Padded square cell (app grid without label). */
                w = h = n->w - pad;
                x = n->x + pad;
                y = n->y + pad;
            } else if(abs(n->w - (fallback + pad / 2)) <= 4) {
                /* Folder mini cell: 56dp plate with 4dp padding/side. */
                w = h = n->w - pad;
                x = n->x + pad / 2;
                y = n->y + pad / 2;
            } else if(abs(n->w - fallback) <= 4) {
                /* Dock cell is exactly the 60dp icon square. */
                w = h = n->w;
                x = n->x;
                y = n->y;
            }
        }
    }
    shell_anim_origin(x, y, w, h);
    pending_launch = (int)(intptr_t)u;
}

/* ---------- long-press context menu on home / apps ---------- */

int vq_ctx_open, vq_ctx_ai, vq_ctx_x, vq_ctx_y;
static int vq_ctx_empty;      /* long press on empty home space */
static int vq_ctx_fi = -1;    /* folder of the open menu, -1 = none */
static int vq_ctx_custom;     /* app icon menu drawn by the custom sheet */
static int vq_dlg;            /* 0 none, 1 app removal action sheet */

static void dlg_close(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    vq_dlg = 0;
    shell_dirty = 1;
}

void vq_dlg_close(void)
{
    vq_dlg = 0;
    shell_dirty = 1;
}

int vq_dlg_active(void)
{
    return vq_dlg != 0;
}

int vq_app_menu_active(void)
{
    return vq_ctx_open && vq_ctx_custom;
}

void vq_app_menu_close(void)
{
    if(!vq_ctx_custom && !vq_ctx_open)
        return;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    shell_dirty = 1;
}

static void dlg_noop(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
}

/* Recursive delete without external helpers: the native image has no
 * /bin/rm or BusyBox, so the old system("rm -rf ...") uninstall always failed
 * there. lstat handles symlinks without following them out of /opt/apps. */
static int remove_tree(const char *path)
{
    struct stat st;
    if(lstat(path, &st) != 0)
        return errno == ENOENT ? 0 : -1;
    if(!S_ISDIR(st.st_mode)) {
        if(unlink(path) == 0 || errno == ENOENT) return 0;
        return -1;
    }
    DIR *d = opendir(path);
    if(!d) return -1;
    struct dirent *de;
    int rc = 0;
    while((de = readdir(d))) {
        if(!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        char child[600];
        int n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
        if(n <= 0 || (size_t)n >= sizeof(child)) {
            rc = -1;
            continue;
        }
        if(remove_tree(child) != 0) rc = -1;
    }
    closedir(d);
    if(rc == 0 && rmdir(path) != 0 && errno != ENOENT) rc = -1;
    return rc;
}

static void dlg_hide(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    if(vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        char id[32];
        snprintf(id, sizeof(id), "%s", apps[vq_ctx_ai].id);
        if(vq_home_hide_app(id) == 0)
            shell_toast("Đã xóa khỏi Màn hình chính");
        else
            shell_toast("Không thể xóa khỏi Màn hình chính");
    }
    vq_dlg = 0;
    shell_dirty = 1;
}

static void dlg_uninstall(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    int ai = vq_ctx_ai;
    if(ai >= 0 && ai < napps) {
        char id[32], name[64];
        snprintf(id, sizeof(id), "%s", apps[ai].id);
        snprintf(name, sizeof(name), "%s", apps[ai].name);
        if(!id[0] || strchr(id, '/') || !strcmp(id, ".") ||
           !strcmp(id, "..") || shell_app_is_system(id)) {
            vq_dlg = 0;
            shell_toast("Không thể xóa ứng dụng hệ thống");
            shell_dirty = 1;
            return;
        }
        char path[256];
        snprintf(path, sizeof(path), "/opt/apps/%s", id);
        if(remove_tree(path) != 0) {
            vq_dlg = 0;
            shell_toast("Xóa ứng dụng thất bại");
            shell_dirty = 1;
            return;
        }
        vq_home_forget_app(id);
        recent_remove(id);
        shell_persist_recent();
        shell_job_close(id);
        char notif[160];
        snprintf(notif, sizeof(notif), "/opt/state/notif/%s", id);
        unlink(notif);
        shell_scan_apps();
        vq_ctx_ai = -1;
        vq_ctx_fi = -1;
        vq_ctx_open = 0;
        if(vq_appinfo_ai >= napps) vq_appinfo_ai = 0;
        if(shell_screen == S_APPINFO)
            shell_screen = S_HOME;
        else if(shell_screen == S_FOLDER &&
                (vq_folder_open < 0 || vq_folder_open >= vq_folder_count()))
            shell_screen = S_HOME;
        home_bg_invalidate();
        shell_toast("Đã xóa ứng dụng");
    }
    vq_dlg = 0;
    shell_dirty = 1;
}

#ifdef NOVA_SHELL_HOST
static int rm_test_write(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if(!f) return -1;
    fputs(text, f);
    fclose(f);
    return 0;
}

int vq_remove_host_test(void)
{
    const char *id = "org.test.removetest";
    char dir[160], conf[200], asset[220], sub[200], subf[220];
    int fails = 0;
    snprintf(dir, sizeof(dir), "/opt/apps/%s", id);
    snprintf(conf, sizeof(conf), "%s/app.conf", dir);
    snprintf(asset, sizeof(asset), "%s/assets/icon.bin", dir);
    snprintf(sub, sizeof(sub), "%s/sub", dir);
    snprintf(subf, sizeof(subf), "%s/sub/data.bin", dir);

    remove_tree(dir);
    mkdir("/opt/apps", 0755);
    mkdir(dir, 0755);
    mkdir("/opt/state", 0755);
    mkdir("/opt/state/folders", 0755);
    mkdir("/opt/state/notif", 0755);
    remove_tree(sub);
    unlink("/opt/state/folders/Test.list");
    unlink("/opt/state/folders/Test.pin");
    unlink("/opt/state/home_hidden");
    unlink("/opt/state/home_layout");
    unlink("/opt/state/home_dock");

    if(mkdir(dir, 0755) != 0 && errno != EEXIST) fails++;
    char assets[200];
    snprintf(assets, sizeof(assets), "%s/assets", dir);
    if(mkdir(assets, 0755) != 0 && errno != EEXIST) fails++;
    if(mkdir(sub, 0755) != 0 && errno != EEXIST) fails++;
    if(rm_test_write(conf, "NAME=HiFami Removetest\nEXEC=run.sh\n") != 0) fails++;
    if(rm_test_write(asset, "icon") != 0) fails++;
    if(rm_test_write(subf, "nested") != 0) fails++;

    shell_scan_apps();
    int ai = app_find(id);
    if(ai < 0) return fails + 100;

    /* 1. Remove from Home: hidden, removed from dock/folder/layout, app and
     * its files stay installed. */
    dock_idx[1] = ai;
    shell_dock_save();
    if(rm_test_write("/opt/state/folders/Test.list", "org.test.removetest\n") != 0)
        fails++;
    if(rm_test_write("/opt/state/home_layout",
                     "0 1 1 org.test.removetest\n0 0 0 phone\n") != 0)
        fails++;
    if(vq_home_hide_app(id) != 0) fails++;
    if(!vq_home_app_hidden(id)) fails++;
    if(app_find(id) < 0) fails++;
    if(access(dir, F_OK) != 0) fails++;
    if(dock_idx[1] != -1) fails++;
    if(vq_folder_count() != 0) fails++;
    {
        FILE *f = fopen("/opt/state/home_layout", "r");
        char buf[1024] = "";
        if(f) { (void)fread(buf, 1, sizeof(buf) - 1, f); fclose(f); }
        if(strstr(buf, id)) fails++;
        if(!strstr(buf, "phone")) fails++;
    }

    /* 2. Hidden app can be restored to Home. */
    if(vq_home_unhide_app(id) != 0) fails++;
    if(vq_home_app_hidden(id)) fails++;

    /* 3. Delete app from the action sheet: recursive delete and state
     * cleanup; sheet supports user apps only. */
    vq_remove_sheet_open(ai);
    if(!vq_dlg_active()) fails++;
    dock_idx[2] = ai;
    shell_dock_save();
    if(rm_test_write("/opt/state/folders/Test.list", "org.test.removetest\n") != 0)
        fails++;
    if(rm_test_write("/opt/state/home_layout",
                     "0 1 1 org.test.removetest\n") != 0)
        fails++;
    char notif[160];
    snprintf(notif, sizeof(notif), "/opt/state/notif/%s", id);
    if(rm_test_write(notif, "3\n") != 0) fails++;
    vq_home_hide_app(id);
    vq_remove_sheet_open(app_find(id));
    dlg_uninstall(NULL, NULL);
    if(vq_dlg_active()) fails++;
    if(access(dir, F_OK) == 0) fails++;
    if(app_find(id) >= 0) fails++;
    if(vq_home_app_hidden(id)) fails++;
    if(access(notif, F_OK) == 0) fails++;
    if(dock_idx[2] != -1) fails++;
    {
        FILE *f = fopen("/opt/state/home_dock", "r");
        char buf[256] = "";
        if(f) { (void)fread(buf, 1, sizeof(buf) - 1, f); fclose(f); }
        if(strstr(buf, id)) fails++;
    }
    if(vq_folder_count() != 0) fails++;

    /* Built-ins cannot open the removal sheet. */
    int bi = app_find("phone");
    if(bi >= 0) {
        vq_remove_sheet_open(bi);
        if(vq_dlg_active()) fails++;
    }

    unlink("/opt/state/folders/Test.list");
    unlink("/opt/state/home_hidden");
    unlink("/opt/state/home_layout");
    unlink("/opt/state/home_dock");
    return fails;
}
#endif

static void ctx_info(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    if(vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        vq_appinfo_ai = vq_ctx_ai;
        shell_screen = S_APPINFO;
    }
    shell_dirty = 1;
}

static void ctx_add_home(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    if(vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        if(vq_home_unhide_app(apps[vq_ctx_ai].id) == 0)
            shell_toast("Đã thêm vào Màn hình chính");
    }
    shell_dirty = 1;
}

void vq_remove_sheet_open(int ai)
{
    if(ai < 0 || ai >= napps)
        return;
    if(!strcmp(apps[ai].exec, "@builtin") ||
       shell_app_is_system(apps[ai].id))
        return;
    vq_ctx_ai = ai;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    vq_ctx_empty = 0;
    vq_ctx_fi = -1;
    vq_dlg = 1;
    shell_dirty = 1;
}

static void ctx_uninstall(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    if(vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        if(!strcmp(apps[vq_ctx_ai].exec, "@builtin") ||
           shell_app_is_system(apps[vq_ctx_ai].id)) {
            shell_toast("Không thể xóa ứng dụng hệ thống");
            shell_dirty = 1;
            return;
        }
        vq_remove_sheet_open(vq_ctx_ai);
        return;
    }
    shell_dirty = 1;
}

static void ctx_folder_rename(void *u)
{
    (void)u;
    int fi = vq_ctx_fi;
    vq_ctx_open = 0;
    vq_ctx_fi = -1;
    vq_folder_begin_rename(fi);
}

static void ctx_folder_pin(void *u)
{
    (void)u;
    int fi = vq_ctx_fi;
    vq_ctx_open = 0;
    vq_ctx_fi = -1;
    vq_folder_begin_setpin(fi);
}

static void ctx_folder_dissolve(void *u)
{
    (void)u;
    int fi = vq_ctx_fi;
    vq_ctx_open = 0;
    vq_ctx_fi = -1;
    if(fi >= 0 && vq_folder_dissolve(fi) == 0)
        shell_toast("Đã giải tán thư mục");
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
    vq_ctx_fi = -1;
    vq_ctx_ai = ai;
    vq_ctx_x = x;
    vq_ctx_y = y;
    vq_ctx_custom = 1;
    vq_ctx_open = 1;
    shell_vibrate(14);
    shell_dirty = 1;
}

/* Folder tile under a point (long-press menu), -1 = none. */
int vq_folder_at(int x, int y)
{
    vqe_node_t *n = vq_root() ? vqe_node_hit(vq_root(), x, y) : NULL;
    while(n && n->on_tap != vq_folder_tap)
        n = n->parent;
    if(!n)
        return -1;
    int fi = (int)(intptr_t)n->user;
    return (fi >= 0 && fi < vq_folder_count()) ? fi : -1;
}

void vq_ctx_folder_open(int fi, int x, int y)
{
    if(fi < 0 || fi >= vq_folder_count() || vq_dlg)
        return;
    vq_ctx_empty = 0;
    vq_ctx_custom = 0;
    vq_ctx_ai = -1;
    vq_ctx_fi = fi;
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
    int fi = vq_folder_at(x, y);
    if(fi >= 0 && shell_screen == S_HOME) {
        vq_ctx_folder_open(fi, x, y);
        return;
    }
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
    vq_ctx_custom = 0;
    vq_ctx_fi = -1;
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
    vq_ctx_custom = 0;
    vq_settings_sub = 16;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void ctx_customize(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    vq_settings_sub = 10;
    shell_screen = S_SETTINGS;
    shell_dirty = 1;
}

static void ctx_editpage(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    vq_home_edit_begin();
    shell_toast("Kéo biểu tượng để sắp xếp · chạm Xong để thoát");
    shell_dirty = 1;
}

static void ctx_edithome(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    vq_ctx_fi = -1;
    vq_home_edit_begin();
    shell_dirty = 1;
}

static void ctx_wallpaper(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    pending_launch = app_find("wallpaper");
    if(pending_launch < 0)
        shell_toast("Chưa có ứng dụng Hình nền");
    shell_dirty = 1;
}


/* ---------- USB mode sheet + debugging prompt ----------
 * Shown when a USB cable is plugged in (edge detected in the main loop):
 * charge / MTP / PTP / USB debugging (SSH) / open the file manager.
 * Choosing debugging goes through the trust prompt first (the phone's SSH
 * identity code); the choice is applied by /usr/bin/usb-mode. */
int vq_usb_sheet_open;
int vq_usb_rsa_open;
static int vq_usb_always = 1;

enum { USB_OPT_CHARGE, USB_OPT_MTP, USB_OPT_PTP, USB_OPT_DEBUG, USB_OPT_FILES, USB_OPT_N };

static int usb_current_mode(void)
{
    char m[32] = "";
    nv_read_str("/opt/state/usb_mode", m, sizeof(m));
    if(!strcmp(m, "charge")) return USB_OPT_CHARGE;
    if(!strcmp(m, "mtp")) return USB_OPT_MTP;
    if(!strcmp(m, "ptp")) return USB_OPT_PTP;
    return USB_OPT_DEBUG;   /* tether/debug or unset (boot default) */
}

static void usb_apply(const char *mode)
{
    char cmd[200];
    snprintf(cmd, sizeof(cmd),
             "sh /usr/bin/usb-mode %s >/tmp/usb-mode-sheet.log 2>&1", mode);
    shell_run_bg(cmd);
}

static void usb_sheet_geo(int *y0, int *row_h)
{
    *row_h = SDP(56);
    *y0 = SH() - SDP(64 + 12 + 52 + 24) - USB_OPT_N * *row_h;
}

static void usb_draw_sheet(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    static const char *labels[USB_OPT_N] = {
        "Sạc thiết bị này", "Truyền tệp (MTP)", "Truyền ảnh (PTP)",
        "Gỡ lỗi USB (SSH)", "Mở trình quản lý tệp",
    };
    int rh, y0;
    usb_sheet_geo(&y0, &rh);
    vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 110, 0);
    vq_fill(root, 0, y0, SW(), SH() - y0, P->card, 255, SDP(28));
    vq_fill(root, 0, y0 + SDP(28), SW(), SH() - y0 - SDP(28), P->card, 255, 0);
    vqe_node_t *t = vq_lab(root, "Sử dụng USB để", SDP(20), P->ink, VQE_TEXT_CENTER);
    vq_text_in(t, 0, y0 + SDP(14), SW(), SDP(34), VQE_TEXT_CENTER);
    int cur = usb_current_mode();
    int ry = y0 + SDP(64);
    for(int i = 0; i < USB_OPT_N; i++, ry += rh) {
        int sel = (i == cur);
        if(sel) {
            vqe_node_t *ch = vq_lab(root, ">", SDP(20), P->accent, VQE_TEXT_LEFT);
            vq_text_in(ch, SDP(18), ry, SDP(24), rh, VQE_TEXT_LEFT);
        }
        vqe_node_t *l = vq_lab(root, labels[i], SDP(17),
                               sel ? P->accent : P->ink, VQE_TEXT_LEFT);
        vq_text_in(l, SDP(48), ry, SW() - SDP(64), rh, VQE_TEXT_LEFT);
    }
    int by = ry + SDP(12);
    vq_fill(root, SDP(24), by, SW() - 2 * SDP(24), SDP(52), P->sheet, 255, SDP(26));
    vqe_node_t *b = vq_lab(root, "Huỷ", SDP(17), P->ink2, VQE_TEXT_CENTER);
    vq_text_in(b, SDP(24), by, SW() - 2 * SDP(24), SDP(52), VQE_TEXT_CENTER);
}

static char usb_fp[160];
static const char *usb_fingerprint(void)
{
    if(usb_fp[0])
        return usb_fp;
    char hex[80] = "";
    FILE *f = popen("sha256sum /etc/machine-id 2>/dev/null", "r");
    if(f) {
        if(fgets(hex, sizeof(hex), f)) {
            char *sp = strchr(hex, ' ');
            if(sp) *sp = 0;
        }
        fclose(f);
    }
    if(!hex[0])
        snprintf(hex, sizeof(hex), "%s",
                 "????????????????????????????????????????????????????????????????");
    int o = 0;
    for(int i = 0; hex[2 * i] && hex[2 * i + 1] && o < (int)sizeof(usb_fp) - 4; i++) {
        usb_fp[o++] = (char)toupper((unsigned char)hex[2 * i]);
        usb_fp[o++] = (char)toupper((unsigned char)hex[2 * i + 1]);
        usb_fp[o++] = ':';
    }
    if(o) usb_fp[o - 1] = 0;
    return usb_fp;
}

static void usb_rsa_geo(int *x, int *y, int *w, int *h)
{
    *w = SW() - 2 * SDP(24);
    *h = SDP(330);
    *x = SDP(24);
    *y = (SH() - *h) / 2;
}

static void usb_draw_rsa(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 110, 0);
    int x, y, w, h;
    usb_rsa_geo(&x, &y, &w, &h);
    vq_fill(root, x, y, w, h, P->card, 255, SDP(28));
    vqe_node_t *t = vq_lab(root, "Cho phép gỡ lỗi USB?", SDP(18), P->ink,
                           VQE_TEXT_CENTER);
    vq_text_in(t, x, y + SDP(18), w, SDP(30), VQE_TEXT_CENTER);
    vqe_node_t *b1 = vq_lab(root, "Mã xác thực kết nối SSH của thiết bị này là:",
                            SDP(15), P->ink2, VQE_TEXT_LEFT);
    vq_text_in(b1, x + SDP(24), y + SDP(62), w - SDP(48), SDP(24), VQE_TEXT_LEFT);
    const char *fp = usb_fingerprint();
    char l1[40], l2[40], l3[48];
    snprintf(l1, sizeof(l1), "%.31s", fp);
    snprintf(l2, sizeof(l2), "%.31s", fp + (strlen(fp) > 31 ? 31 : 0));
    snprintf(l3, sizeof(l3), "%s", fp + (strlen(fp) > 62 ? 62 : 0));
    vqe_node_t *f1 = vq_lab(root, l1, SDP(15), P->ink, VQE_TEXT_LEFT);
    vq_text_in(f1, x + SDP(24), y + SDP(92), w - SDP(48), SDP(24), VQE_TEXT_LEFT);
    if(l2[0]) {
        vqe_node_t *f2 = vq_lab(root, l2, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(f2, x + SDP(24), y + SDP(116), w - SDP(48), SDP(24),
                   VQE_TEXT_LEFT);
    }
    if(l3[0]) {
        vqe_node_t *f3 = vq_lab(root, l3, SDP(15), P->ink, VQE_TEXT_LEFT);
        vq_text_in(f3, x + SDP(24), y + SDP(140), w - SDP(48), SDP(24),
                   VQE_TEXT_LEFT);
    }
    /* always-trust checkbox */
    int cy = y + SDP(176);
    int cr = SDP(13);
    if(vq_usb_always) {
        vq_fill(root, x + SDP(24), cy, 2 * cr, 2 * cr, P->accent, 255, cr);
        vq_fill(root, x + SDP(24) + cr - SDP(4), cy + cr - SDP(4), SDP(8), SDP(8),
                C(0xFFFFFF), 255, SDP(2));
    } else {
        vq_fill(root, x + SDP(24), cy, 2 * cr, 2 * cr, P->card, 255, cr);
    }
    vqe_node_t *al = vq_lab(root, "Luôn cho phép từ máy tính này", SDP(15),
                            P->ink2, VQE_TEXT_LEFT);
    vq_text_in(al, x + SDP(24) + 2 * cr + SDP(12), cy - SDP(4),
               w - SDP(72) - 2 * cr, SDP(36), VQE_TEXT_LEFT);
    /* buttons */
    int by = y + h - SDP(48) - SDP(20);
    int bw = (w - SDP(48) - SDP(12)) / 2;
    vq_fill(root, x + SDP(24), by, bw, SDP(48), P->sheet, 255, SDP(24));
    vqe_node_t *c = vq_lab(root, "Huỷ", SDP(16), P->ink, VQE_TEXT_CENTER);
    vq_text_in(c, x + SDP(24), by, bw, SDP(48), VQE_TEXT_CENTER);
    vq_fill(root, x + SDP(36) + bw, by, bw, SDP(48), P->accent, 255, SDP(24));
    vqe_node_t *ok = vq_lab(root, "OK", SDP(16), P->on_accent, VQE_TEXT_CENTER);
    vq_text_in(ok, x + SDP(36) + bw, by, bw, SDP(48), VQE_TEXT_CENTER);
}

void vq_usb_open_sheet(void)
{
    vq_ctx_open = 0;
    vq_usb_rsa_open = 0;
    vq_usb_sheet_open = 1;
    shell_dirty = 1;
}

void vq_usb_open_rsa(void)
{
    vq_ctx_open = 0;
    vq_usb_sheet_open = 0;
    vq_usb_always = 1;
    vq_usb_rsa_open = 1;
    shell_dirty = 1;
}

static int usb_in(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/* Returns 1 when the tap was consumed by the USB sheet/prompt. */
int vq_usb_tap(int x, int y)
{
    if(vq_usb_rsa_open) {
        int cx, cy, cw, chh;
        usb_rsa_geo(&cx, &cy, &cw, &chh);
        int by = cy + chh - SDP(48) - SDP(20);
        int bw = (cw - SDP(48) - SDP(12)) / 2;
        int chk_y = cy + SDP(176);
        if(usb_in(x, y, cx + SDP(12), chk_y - SDP(8), cw - SDP(24), SDP(44))) {
            vq_usb_always = !vq_usb_always;
        } else if(usb_in(x, y, cx + SDP(36) + bw, by, bw, SDP(48))) {
            if(vq_usb_always) {
                FILE *f = fopen("/opt/state/usb_debug_trusted", "w");
                if(f) { fprintf(f, "1\n"); fclose(f); }
            }
            usb_apply("debug");
            vq_usb_rsa_open = 0;
        } else {
            vq_usb_rsa_open = 0;
        }
        shell_dirty = 1;
        return 1;
    }
    if(!vq_usb_sheet_open)
        return 0;
    int rh, y0;
    usb_sheet_geo(&y0, &rh);
    if(y < y0) {
        vq_usb_sheet_open = 0;
        shell_dirty = 1;
        return 1;
    }
    int ry = y0 + SDP(64);
    for(int i = 0; i < USB_OPT_N; i++, ry += rh) {
        if(!usb_in(x, y, 0, ry, SW(), rh))
            continue;
        vq_usb_sheet_open = 0;
        switch(i) {
        case USB_OPT_CHARGE:
            usb_apply("charge");
            shell_toast("USB: sạc");
            break;
        case USB_OPT_MTP:
            usb_apply("mtp");
            shell_toast("USB: truyền tệp (MTP)");
            break;
        case USB_OPT_PTP:
            usb_apply("ptp");
            shell_toast("USB: truyền ảnh (PTP)");
            break;
        case USB_OPT_DEBUG:
            if(access("/opt/state/usb_debug_trusted", F_OK) == 0) {
                usb_apply("debug");
                shell_toast("USB: gỡ lỗi (SSH)");
            } else {
                vq_usb_always = 1;
                vq_usb_rsa_open = 1;
            }
            break;
        case USB_OPT_FILES:
            pending_launch = app_find("files");
            if(pending_launch < 0)
                shell_toast("Chưa có trình quản lý tệp");
            break;
        }
        shell_dirty = 1;
        return 1;
    }
    int by = ry + SDP(12);
    if(usb_in(x, y, SDP(24), by, SW() - 2 * SDP(24), SDP(52)))
        vq_usb_sheet_open = 0;
    shell_dirty = 1;
    return 1;
}

extern int32_t vqe__font_wrap(vqe_font_t *font, const char *text, int32_t max_w,
                              const char **starts, int32_t *lens, int32_t cap);

static int dlg_wrap_count(vqe_font_t *f, const char *txt, int maxw)
{
    const char *st[64];
    int32_t ln[64];
    int n = (f && txt)
                ? (int)vqe__font_wrap(f, txt, maxw > 0 ? maxw : 1, st, ln, 64)
                : 0;
    return n > 0 ? n : 1;
}

/* Title uses the synthetic-bold face of the user's current font family. */
static vqe_font_t *dlg_title_font(int px)
{
    static vqe_font_t *cached;
    static unsigned cached_key;
    int eff = px * shell_font_scale_percent() / 100;
    if(eff < 6) eff = 6;
    int fam = nv_font_family_index();
    unsigned key = (unsigned)eff | ((unsigned)fam << 10);
    if(cached && cached_key == key)
        return cached;
    const char *path = nv_font_family_path(fam);
    vqe_font_t *f = path ? vqe_font_open_style(path, eff, 1,
                                               (uint8_t)nv_font_italic())
                         : NULL;
    if(!f) return shell_font(px);
    cached = f;
    cached_key = key;
    return f;
}

/* iOS-style removal action sheet: dimmed screen, dark rounded card with
 * title/subtitle and three stacked pill buttons. */
static void dlg_draw_sheet(vqe_node_t *root)
{
    if(vq_ctx_ai < 0 || vq_ctx_ai >= napps) {
        vq_dlg = 0;
        return;
    }
    char title[128];
    snprintf(title, sizeof(title), "Xóa \"%s\"?", apps[vq_ctx_ai].name);
    static const char *sub =
        "Xóa khỏi Màn hình chính sẽ giữ ứng dụng trong Thư viện ứng dụng của bạn.";
    static const char *labels[3] = {
        "Xóa khỏi Màn hình chính", "Xóa ứng dụng", "Hủy"
    };
    static const unsigned inks[3] = { 0xF5F5F7, 0xFF453A, 0xF5F5F7 };
    void (*cbs[3])(vqe_node_t *, void *) = { dlg_hide, dlg_uninstall, dlg_close };

    int margin = SDP(36);
    int cw = SW() - 2 * margin;
    int cap = SDP(310);
    if(cw > cap) cw = cap;
    if(cw < SDP(180)) cw = SW() - 2 * SDP(16);
    int pad_x = SDP(18), pad_top = SDP(22), pad_bot = SDP(18);
    int inner = cw - 2 * pad_x;

    vqe_font_t *ft = dlg_title_font(SDP(18));
    vqe_font_t *fs = shell_font(SDP(13));
    vqe_font_t *fb = shell_font(SDP(16));
    int lht = ft ? vqe_font_line_height(ft) : SDP(22);
    int lhs = fs ? vqe_font_line_height(fs) : SDP(17);
    int lhb = fb ? vqe_font_line_height(fb) : SDP(20);
    int title_lines = dlg_wrap_count(ft, title, inner);
    int sub_lines = dlg_wrap_count(fs, sub, inner);
    int title_sp = SDP(2);
    if(title_sp > 12) title_sp = 12;
    int sub_sp = SDP(2);
    if(sub_sp > 12) sub_sp = 12;
    int title_h = lht * title_lines + title_sp * (title_lines - 1);
    int sub_h = lhs * sub_lines + sub_sp * (sub_lines - 1);
    int btn_h = lhb + SDP(30);
    if(btn_h < SDP(48)) btn_h = SDP(48);
    int gap_btn = SDP(10);
    int gap_title = SDP(7);
    int gap_body = SDP(20);
    int total_h = pad_top + title_h + gap_title + sub_h + gap_body +
                  3 * btn_h + 2 * gap_btn + pad_bot;
    int x0 = (SW() - cw) / 2;
    int y0 = (SH() - total_h) / 2;
    if(y0 < SDP(28)) y0 = SDP(28);
    if(y0 + total_h > SH() - SDP(20)) y0 = SH() - total_h - SDP(20);
    if(y0 < 0) y0 = 0;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 150, 0);
    vqe_node_set_tap(scrim, dlg_close, NULL);
    vqe_node_t *card = vq_fill(root, x0, y0, cw, total_h,
                               C(0x1C1C1E), 248, SDP(32));
    if(card) {
        card->style.border = C(0xFFFFFF);
        card->style.border_opa = 26;
        card->style.border_w = 2;
        card->style.shadow_w = 28;
        card->style.shadow_dy = 10;
        card->style.shadow_opa = 150;
        vqe_node_set_tap(card, dlg_noop, NULL);
    }

    int ycur = y0 + pad_top;
    vqe_node_t *tl = vqe_label(root, title, ft, C(0xF5F5F7));
    if(tl) {
        tl->style.wrap = false;
        tl->style.text_align = VQE_TEXT_CENTER;
        if(title_lines > 1) {
            tl->style.wrap = true;
            tl->style.line_space = (int8_t)title_sp;
            vq_box(tl, x0 + pad_x, ycur, inner, title_h);
        } else {
            vq_text_in(tl, x0 + pad_x, ycur, inner, title_h, VQE_TEXT_CENTER);
        }
    }
    ycur += title_h + gap_title;

    vqe_node_t *sl = vq_lab(root, sub, SDP(13), C(0xB4B4BA),
                            VQE_TEXT_CENTER);
    if(sl) {
        sl->style.wrap = true;
        sl->style.line_space = (int8_t)sub_sp;
        vq_box(sl, x0 + pad_x, ycur, inner, sub_h);
    }
    ycur += sub_h + gap_body;

    for(int i = 0; i < 3; i++) {
        int by = ycur + i * (btn_h + gap_btn);
        vqe_node_t *btn = vq_fill(root, x0 + pad_x, by, inner, btn_h,
                                  C(0x2C2C2E), 255, btn_h / 2);
        if(btn) {
            btn->style.border = C(0xFFFFFF);
            btn->style.border_opa = 22;
            btn->style.border_w = 2;
            vqe_node_set_tap(btn, cbs[i], NULL);
        }
        vqe_node_t *bl = vq_lab(root, labels[i], SDP(16), C(inks[i]),
                                VQE_TEXT_CENTER);
        vq_text_in(bl, x0 + pad_x, by, inner, btn_h, VQE_TEXT_CENTER);
    }
}

static void app_menu_close_cb(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_custom = 0;
    shell_dirty = 1;
}

static void app_menu_xoa_cb(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    ctx_uninstall(NULL);
}

static void app_menu_info_cb(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    ctx_info(NULL);
}

static void app_menu_edit_cb(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    ctx_edithome(NULL);
}

static void app_menu_add_cb(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    ctx_add_home(NULL);
}

/* Long-press app menu, styled like the removal action sheet: centered
 * dark rounded card with the app icon/name header and stacked pills. */
static void app_menu_draw(vqe_node_t *root)
{
    if(vq_ctx_ai < 0 || vq_ctx_ai >= napps) {
        vq_ctx_open = 0;
        vq_ctx_custom = 0;
        return;
    }
    struct sapp *a = &apps[vq_ctx_ai];
    int user_app = strcmp(a->exec, "@builtin") &&
                   !shell_app_is_system(a->id);
    int hidden = vq_home_app_hidden(a->id);

    struct app_menu_item {
        const char *label;
        unsigned ink;
        void (*cb)(vqe_node_t *, void *);
    };
    struct app_menu_item items[5];
    int nb = 0;
    if(hidden)
        items[nb++] = (struct app_menu_item){
            "Thêm vào Màn hình chính", 0xF5F5F7, app_menu_add_cb };
    if(user_app)
        items[nb++] = (struct app_menu_item){
            "Xóa ứng dụng", 0xFF453A, app_menu_xoa_cb };
    items[nb++] = (struct app_menu_item){
        "Thông tin", 0xF5F5F7, app_menu_info_cb };
    items[nb++] = (struct app_menu_item){
        "Sắp xếp màn hình", 0xF5F5F7, app_menu_edit_cb };
    items[nb++] = (struct app_menu_item){
        "Hủy", 0xF5F5F7, app_menu_close_cb };

    int margin = SDP(36);
    int cw = SW() - 2 * margin;
    int cap = SDP(310);
    if(cw > cap) cw = cap;
    if(cw < SDP(180)) cw = SW() - 2 * SDP(16);
    int pad_x = SDP(18), pad_top = SDP(20), pad_bot = SDP(18);
    int inner = cw - 2 * pad_x;
    vqe_font_t *ft = dlg_title_font(SDP(17));
    vqe_font_t *fb = shell_font(SDP(16));
    int lht = ft ? vqe_font_line_height(ft) : SDP(21);
    int lhb = fb ? vqe_font_line_height(fb) : SDP(20);
    int name_lines = dlg_wrap_count(ft, a->name, inner);
    int name_sp = SDP(2);
    if(name_sp > 10) name_sp = 10;
    int name_h = lht * name_lines + name_sp * (name_lines - 1);
    int icon_sz = SDP(56);
    int gap_icon = SDP(8);
    int gap_btn_start = SDP(16);
    int gap_btn = SDP(10);
    int btn_h = lhb + SDP(28);
    if(btn_h < SDP(48)) btn_h = SDP(48);
    int total_h = pad_top + icon_sz + gap_icon + name_h + gap_btn_start +
                  nb * btn_h + (nb - 1) * gap_btn + pad_bot;
    if(total_h > SH() - SDP(24)) {
        icon_sz = SDP(40);
        pad_top = pad_bot = SDP(12);
        gap_icon = SDP(4);
        gap_btn_start = SDP(10);
        gap_btn = SDP(6);
        btn_h = lhb + SDP(14);
        if(btn_h < SDP(38)) btn_h = SDP(38);
        total_h = pad_top + icon_sz + gap_icon + name_h + gap_btn_start +
                  nb * btn_h + (nb - 1) * gap_btn + pad_bot;
    }
    int x0 = (SW() - cw) / 2;
    int y0 = (SH() - total_h) / 2;
    if(y0 < SDP(18)) y0 = SDP(18);
    if(y0 + total_h > SH() - SDP(18)) y0 = SH() - total_h - SDP(18);
    if(y0 < 0) y0 = 0;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(),
                                C(0x000000), 150, 0);
    vqe_node_set_tap(scrim, app_menu_close_cb, NULL);
    vqe_node_t *card = vq_fill(root, x0, y0, cw, total_h,
                               C(0x1C1C1E), 248, SDP(32));
    if(card) {
        card->style.border = C(0xFFFFFF);
        card->style.border_opa = 26;
        card->style.border_w = 2;
        card->style.shadow_w = 28;
        card->style.shadow_dy = 10;
        card->style.shadow_opa = 150;
        vqe_node_set_tap(card, dlg_noop, NULL);
    }

    int ix = x0 + (cw - icon_sz) / 2;
    int iy = y0 + pad_top;
    vq_app_plate(root, vq_ctx_ai, ix, iy, icon_sz);
    int gsz = (apps[vq_ctx_ai].icon_tile || vq_app_has_icon(vq_ctx_ai))
                  ? icon_sz : icon_sz * 58 / 100;
    vq_app_icon(root, vq_ctx_ai, ix + (icon_sz - gsz) / 2,
                iy + (icon_sz - gsz) / 2, gsz, C(0xFFFFFF));

    int ycur = iy + icon_sz + gap_icon;
    vqe_node_t *tl = vqe_label(root, a->name, ft, C(0xF5F5F7));
    if(tl) {
        tl->style.wrap = false;
        tl->style.text_align = VQE_TEXT_CENTER;
        if(name_lines > 1) {
            tl->style.wrap = true;
            tl->style.line_space = (int8_t)name_sp;
            vq_box(tl, x0 + pad_x, ycur, inner, name_h);
        } else {
            vq_text_in(tl, x0 + pad_x, ycur, inner, name_h, VQE_TEXT_CENTER);
        }
    }
    ycur += name_h + gap_btn_start;

    for(int i = 0; i < nb; i++) {
        int by = ycur + i * (btn_h + gap_btn);
        vqe_node_t *btn = vq_fill(root, x0 + pad_x, by, inner, btn_h,
                                  C(0x2C2C2E), 255, btn_h / 2);
        if(btn) {
            btn->style.border = C(0xFFFFFF);
            btn->style.border_opa = 22;
            btn->style.border_w = 2;
            vqe_node_set_tap(btn, items[i].cb, NULL);
        }
        vqe_node_t *bl = vq_lab(root, items[i].label, SDP(16),
                                C(items[i].ink), VQE_TEXT_CENTER);
        vq_text_in(bl, x0 + pad_x, by, inner, btn_h, VQE_TEXT_CENTER);
    }
}

/* Added on top of the rebuilt sheet: context menu, action sheet, USB sheet. */
void vq_shell_overlays(vqe_node_t *root)
{
    if(!root)
        return;
    if(vq_dt_active()) {
        vq_dt_draw(root);
        return;
    }
    if(vq_clip_picker_active()) {
        vq_clip_picker_draw(root);
        return;
    }
    if(vq_dlg) {
        dlg_draw_sheet(root);
        return;
    }
    if(vq_usb_sheet_open || vq_usb_rsa_open) {
        if(vq_usb_sheet_open)
            usb_draw_sheet(root);
        else
            usb_draw_rsa(root);
        return;
    }
    if(vq_ctx_open && vq_ctx_custom) {
        app_menu_draw(root);
        return;
    }
    if(!vq_ctx_open)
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
    } else if(vq_ctx_open && vq_ctx_fi >= 0 && vq_ctx_fi < vq_folder_count()) {
        qeaf_context_menu_t m = qeaf_context_menu(root, vq_ctx_x, vq_ctx_y);
        qeaf_context_item(&m, "Đổi tên", QEAF_TONE_NEUTRAL, ctx_folder_rename, NULL);
        qeaf_context_item(&m,
                          vq_folder_locked(vq_ctx_fi) ? "Bỏ mật khẩu" : "Đặt mật khẩu",
                          QEAF_TONE_NEUTRAL, ctx_folder_pin, NULL);
        qeaf_context_item(&m, "Sắp xếp màn hình", QEAF_TONE_NEUTRAL,
                          ctx_edithome, NULL);
        qeaf_context_item(&m, "Giải tán thư mục", QEAF_TONE_NEGATIVE,
                          ctx_folder_dissolve, NULL);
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
    if(action >= A_WIDGET_BASE && action < A_WIDGET_BASE + 24) {
        vq_widget_toggle(action - A_WIDGET_BASE);
        return;
    }
    if(action >= A_FACEID_APP_BASE &&
       action < A_FACEID_APP_BASE + MAX_APPS) {
        vq_faceid_app_action(action - A_FACEID_APP_BASE);
        return;
    }
    if(action >= A_FOLDERW_BASE && action < A_FOLDERW_BASE + 16) {
        int fi = action - A_FOLDERW_BASE;
        if(fi >= 0 && fi < vq_folder_count())
            vq_folder_tap(NULL, (void *)(intptr_t)fi);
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
    case A_TORCH: {
        int want = !torch_on();
        shell_torch(want);
        if(want && !torch_on())
            shell_toast("Không có đèn pin");
        shell_dirty = 1;
        break;
    }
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
    case A_FOLDER_WIDGET:
        if(vq_folder_count() <= 0)
            shell_toast("Nhấn giữ một biểu tượng, kéo lên biểu tượng khác và giữ lâu để tạo thùng chứa");
        else
            vq_folder_tap(NULL, (void *)(intptr_t)0);
        shell_dirty = 1;
        break;
    case A_WEATHER_REFRESH: {
        /* Tapping the weather widget opens the Weather app; refreshing
         * happens there (and automatically after Wi-Fi connects). */
        pending_launch = app_find("weather");
        if(pending_launch < 0)
            shell_toast("Chưa có ứng dụng Thời tiết");
        shell_dirty = 1;
        break;
    }
    case A_CALENDAR_OPEN:
        pending_launch = app_find("calendar");
        if(pending_launch < 0)
            shell_toast("Chưa có ứng dụng Lịch");
        shell_dirty = 1;
        break;
    case A_WALLPAPER_EDIT:
        pending_launch = app_find("wallpaper");
        if(pending_launch < 0)
            shell_toast("Chưa có ứng dụng Hình nền");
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
            vq_settings_sub = vq_faceid_settings_parent(vq_settings_sub);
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
    case A_FACEID_OPEN:
        vq_faceid_action_open();
        break;
    case A_FACEID_ENROLL:
        vq_faceid_action_enroll();
        break;
    case A_FACEID_UNLOCK:
        vq_faceid_action_toggle_unlock();
        break;
    case A_FACEID_AUTOFILL:
        vq_faceid_action_toggle_autofill();
        break;
    case A_FACEID_ALT:
        vq_faceid_action_alt();
        break;
    case A_FACEID_CHANGE_PIN:
        vq_faceid_action_change_pin();
        break;
    case A_FACEID_APPS:
        vq_faceid_action_apps();
        break;
    case A_FACEID_ACCESS:
        vq_faceid_action_access();
        break;
    case A_FACEID_APP_GATE:
        vq_faceid_action_toggle_app_gate();
        break;
    case A_FACEID_RELOCK:
        vq_faceid_action_toggle_relock();
        break;
    case A_FACEID_REMOVE:
        vq_faceid_action_remove();
        break;
    case A_FACEID_REMOVE_PIN:
        vq_faceid_action_remove_pin();
        break;
    case A_PIN_LENGTH:
        vq_faceid_action_pin_length();
        break;
    case A_PIN_TIER2:
        vq_faceid_action_pin_tier(2);
        break;
    case A_PIN_TIER3:
        vq_faceid_action_pin_tier(3);
        break;
    case A_PIN_SECURE:
        vq_faceid_action_toggle_secure();
        break;
    case A_FACEID_SHIELD:
        if(!vq_lock_pin_set()) {
            shell_toast("Cần đặt mật mã trước");
            break;
        }
        vq_shield_toggle();
        shell_dirty = 1;
        break;
    case A_SHIELD_TIMEOUT:
        vq_shield_timeout_cycle();
        shell_dirty = 1;
        break;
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
        vq_dt_open_tz();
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
    case A_ACC_FONT:
        vq_font_cycle();
        break;
    case A_DISPLAY_CUSTOM:
        vq_settings_sub = 17;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_DISPLAY_ZOOM: {        static const int ZP[] = { 100, 110, 120 };
        static const char *ZN[] = { "Mặc định", "Chữ lớn", "Lớn" };
        int cur = shell_display_scale_percent();
        int lvl = 0, bd = 1000000;
        for(int i = 0; i < 3; i++) {
            int d = ZP[i] > cur ? ZP[i] - cur : cur - ZP[i];
            if(d < bd) { bd = d; lvl = i; }
        }
        lvl = (lvl + 1) % 3;
        shell_set_display_scale(ZP[lvl]);
        shell_toast("Thu phóng: %s (%d%%)", ZN[lvl], ZP[lvl]);
        shell_dirty = 1;
        break;
    }
    case A_TRUE_TONE: {
        int on = nv_true_tone_enabled();
        if(!on && nv_ambient_lux() < 0) {
            shell_toast("Không có cảm biến ánh sáng");
            break;
        }
        nv_true_tone_set(!on);
        shell_toast(on ? "Đã tắt True Tone" : "Đã bật True Tone");
        shell_dirty = 1;
        break;
    }
    case A_FONT_FAMILY:
        vq_dt_open_font();
        break;
    case A_FONT_WEIGHT: {
        static const char *WN[] = { "Chuẩn", "Đậm vừa", "Đậm" };
        int w = (nv_font_weight() + 1) % 3;
        nv_font_weight_set(w);
        shell_toast("Độ đậm: %s", WN[w]);
        shell_dirty = 1;
        break;
    }
    case A_FONT_ITALIC:
        nv_font_italic_set(!nv_font_italic());
        shell_dirty = 1;
        break;
    case A_FONT_RESET:
        nv_font_reset();
        shell_set_font_scale(100);
        shell_toast("Đã đặt lại hiển thị");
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
        vq_dt_open_date();
        break;
    case A_DT_HOUR:
    case A_DT_MIN:
        vq_dt_open_time();
        break;
    case A_BT_SCREEN:
        vq_settings_sub = 13;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_BT_SCAN:
        shell_run_bg("bluetoothctl --timeout 6 scan on >/tmp/btscan.log 2>&1");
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
            if(on)
                shell_run_bg("sleep 2; udhcpc -i wlan0 -n -q -t 8 -T 1 "
                             ">/dev/null 2>&1 </dev/null");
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
        /* Nova AI chatbox + agent; keep the old assistant as fallback. */
        pending_launch = app_find("ai");
        if(pending_launch < 0)
            pending_launch = app_find("assistant");
        if(pending_launch < 0)
            shell_toast("Chưa có ứng dụng Nova AI");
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
    case A_VOL_MEDIA:
    case A_VOL_RING:
    case A_VOL_ALARM:
    case A_VOL_CALL: {
        int s = action == A_VOL_MEDIA ? NV_VOL_STREAM_MEDIA
              : action == A_VOL_RING ? NV_VOL_STREAM_RING
              : action == A_VOL_ALARM ? NV_VOL_STREAM_ALARM
              : NV_VOL_STREAM_CALL;
        nv_volume_select_stream(s);
        /* While Control Center owns the foreground, hardware volume keys
         * must follow the newly selected stream too. */
        if(shell_screen == S_CONTROL) nv_volume_set_override(s);
        shell_volume = nv_volume_stream_level(s);
        shell_volume_sync(shell_volume);
        shell_dirty = 1;
        break;
    }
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
/* Battery glyph and semantic colours come from the shared nova-status.c
 * (nv_batt_glyph_cp/nv_batt_color), the same helpers every app's status bar
 * uses, so Home and apps cannot drift to a different battery icon. */

/* Status-bar glyphs from the bundled Material Icons font
 * (/usr/share/fonts/MaterialIcons.ttf). Verified by rendering the
 * font cmap: this build has NO signal_*_bar family (E8D7..E8DB are
 * download/folder/movie/thumb icons). The only true signal/wifi
 * glyphs present are the wifi fan (0xE63E) and ascending bars
 * (0xE202). Every icon uses the same cell size. */
#define CP_SB_WIFI     0xE63E
#define CP_SB_CELL     0xE202

static int sb_cell(int u) { return 18 * u; }

static void wifi_glyph2(vqe_node_t *root, int cx, int cy, int u,
                        int wifi_bars, vqe_color_t col, vqe_color_t dim)
{
    /* -1 off / 0 unassociated: dim fan. >=1 associated: accent fan. */
    vq_icon(root, CP_SB_WIFI, cx - sb_cell(u) / 2, cy - sb_cell(u) / 2,
            sb_cell(u), wifi_bars >= 1 ? col : dim);
}

static void signal_glyph(vqe_node_t *root, int cx, int cy, int u, int bars,
                         vqe_color_t col, vqe_color_t dim)
{
    vq_icon(root, CP_SB_CELL, cx - sb_cell(u) / 2, cy - sb_cell(u) / 2,
            sb_cell(u), bars > 0 ? col : dim);
}

static int status_bar_ex(vqe_node_t *root, vqe_color_t ink, vqe_color_t dim,
                         const char *left)
{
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
    uint32_t ink_rgb = ((uint32_t)ink.r << 16) | ((uint32_t)ink.g << 8) | ink.b;
    int dark_ui = ((int)ink.r + (int)ink.g + (int)ink.b) > 382;
    vqe_color_t tcol = C(nv_batt_color(si.cap, 0, ink_rgb, dark_ui));
    vqe_color_t icol = C(nv_batt_color(si.cap, si.charging, ink_rgb, dark_ui));
    int cell = sb_cell(u);
    vqe_font_t *pf = shell_font(16 * ps);
    int tw = pf ? vqe_font_width(pf, pc, 0) : 34 * u;
    if(tw <= 0) tw = 34 * u;
    int tr = xr - cell - 4 * u;
    vqe_node_t *pct = vq_lab(root, pc, 16 * ps, tcol, VQE_TEXT_RIGHT);
    vq_text_in(pct, tr - tw, cy - 8 * ps, tw, 16 * ps, VQE_TEXT_RIGHT);

    vq_icon(root, nv_batt_glyph_cp(si.cap, si.charging),
            xr - cell, cy - cell / 2, cell, icol);
    {
        int gap = 4 * u;
        int wifi_cx = tr - tw - 8 * u - cell / 2;
        wifi_glyph2(root, wifi_cx, cy, u, si.wifi_bars,
                    C(nv_sb_accent(dark_ui)), dim);
        signal_glyph(root, wifi_cx - cell - gap, cy, u, si.bars, ink, dim);
    }

    return h;
}

static int status_bar_common(vqe_node_t *root, int dark_ink, const char *left)
{
    const shell_pal_t *P = pal();
    vqe_color_t ink = dark_ink ? P->ink : C(0xFFFFFF);
    vqe_color_t dim = dark_ink ? P->ink2 : C(0xE6EFFB);
    return status_bar_ex(root, ink, dim, left);
}

void vq_status_bar(vqe_node_t *root, int dark_ink)
{
    status_bar_common(root, dark_ink, NULL);
}

void vq_status_bar_lock(vqe_node_t *root)
{
    status_bar_common(root, 1, "NovaLinux");
}

/* Fixed dark ink for the forced-light keypad/Phone screens. */
void vq_status_bar_light(vqe_node_t *root)
{
    status_bar_ex(root, C(0x171717), C(0x767676), NULL);
}

void vq_status_bar_lock_light(vqe_node_t *root)
{
    status_bar_ex(root, C(0x171717), C(0x767676), "NovaLinux");
}

void vq_toast(vqe_node_t *root)
{
    const char *msg = shell_toast_msg();
    if(!msg) return;

    int w = SW() - SDP(120), h = SDP(46);
    if(w > SDP(340)) w = SDP(340);
    int x = (SW() - w) / 2;
    int y = SH() - SDP(150);
    vq_fill(root, x, y, w, h, C(0x000000), 180, SDP(23));
    vqe_node_t *t = vq_lab(root, msg, SDP(14), C(0xFFFFFF), VQE_TEXT_CENTER);
    vq_text_in(t, x, y, w, h, VQE_TEXT_CENTER);
}

/* ---------- shared VQE clipboard history picker ---------- */
static void (*clip_apply)(const char *text);
static int clip_open, clip_offset;
#define VQ_CLIP_ROWS 4

static void clip_panel_geo(int *top, int *row_h)
{
    *row_h = SDP(54);
    int h = SDP(48) + VQ_CLIP_ROWS * *row_h + SDP(20);
    *top = SH() - SDP(24) - h;
    if(*top < 0) *top = 0;
}

static int clip_entry_payload(int idx, char *out, size_t cap)
{
    if(!out || cap == 0) return -1;
    out[0] = 0;
    int kind = nv_clip_kind(idx);
    if(kind == NV_CLIP_TEXT || kind == NV_CLIP_URI)
        return nv_clip_text(idx, out, cap) < 0 ? -1 : 0;
    if(kind == NV_CLIP_FILE || kind == NV_CLIP_IMAGE) {
        char paths[4096];
        if(nv_clip_paths(idx, paths, sizeof(paths)) != 0) return -1;
        char *nl = strchr(paths, '\n');
        if(nl) *nl = 0;
        snprintf(out, cap, "%s", paths);
        return out[0] ? 0 : -1;
    }
    return -1;
}

void vq_clip_picker_open(void (*apply)(const char *text))
{
    clip_apply = apply;
    clip_open = 1;
    clip_offset = 0;
    shell_dirty = 1;
}

void vq_clip_picker_close(void)
{
    clip_open = 0;
    clip_apply = NULL;
    shell_dirty = 1;
}

int vq_clip_picker_active(void) { return clip_open; }

void vq_clip_picker_draw(vqe_node_t *root)
{
    if(!clip_open) return;
    const shell_pal_t *P = pal();
    int top, row_h;
    clip_panel_geo(&top, &row_h);
    int total = nv_clip_count();
    if(clip_offset > total - VQ_CLIP_ROWS)
        clip_offset = total > VQ_CLIP_ROWS ? total - VQ_CLIP_ROWS : 0;
    if(clip_offset < 0) clip_offset = 0;

    vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 120, 0);
    int x = SDP(16), w = SW() - 2 * SDP(16);
    int h = SH() - SDP(24) - top;
    vq_fill(root, x, top, w, h, shell_theme_dark ? C(0x1C1C1E) : P->card,
            255, SDP(24));
    vqe_node_t *t = vq_lab(root, "Clipboard", SDP(16), P->ink,
                           VQE_TEXT_LEFT);
    vq_text_in(t, x + SDP(18), top + SDP(8), w - SDP(150), SDP(32),
               VQE_TEXT_LEFT);
    vqe_node_t *sub = vq_lab(root,
        total ? "Chạm một mục để dán" : "Chưa sao chép gì",
        SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(sub, x + SDP(18), top + SDP(28), w - SDP(150), SDP(18),
               VQE_TEXT_LEFT);
    if(total > VQ_CLIP_ROWS) {
        vq_icon(root, 0xE5C4, x + w - SDP(116), top + SDP(12), SDP(20),
                clip_offset > 0 ? P->accent : P->ink3);
        vq_icon(root, 0xE5CC, x + w - SDP(78), top + SDP(12), SDP(20),
                clip_offset + VQ_CLIP_ROWS < total ? P->accent : P->ink3);
    }
    vq_icon(root, shell_icon_cp("back"), x + w - SDP(40), top + SDP(12),
            SDP(20), P->ink2);
    int ry = top + SDP(48);
    for(int r = 0; r < VQ_CLIP_ROWS; r++) {
        int y = ry + r * row_h;
        if(clip_offset + r >= total) break;
        int idx = clip_offset + r;
        char label[NV_CLIP_LABEL_CAP] = "";
        nv_clip_label(idx, label, sizeof(label));
        vq_fill(root, x + SDP(10), y, w - SDP(20), row_h - SDP(6),
                shell_theme_dark ? C(0x2C2C2E) : P->card_hi, 255, SDP(14));
        vqe_node_t *l = vq_lab(root, label, SDP(14), P->ink,
                               VQE_TEXT_LEFT);
        vq_text_in(l, x + SDP(24), y + SDP(4), w - SDP(48), SDP(26),
                   VQE_TEXT_LEFT);
        int kind = nv_clip_kind(idx);
        char badge[32];
        snprintf(badge, sizeof(badge), "%s%s",
                 kind == NV_CLIP_URI ? "LINK" :
                 kind == NV_CLIP_FILE ? "FILE" :
                 kind == NV_CLIP_IMAGE ? "IMAGE" : "TEXT",
                 nv_clip_mode(idx) == NV_CLIP_MODE_CUT ? " · CẮT" : "");
        vqe_node_t *b = vq_lab(root, badge, SDP(10), P->ink3,
                               VQE_TEXT_LEFT);
        vq_text_in(b, x + SDP(24), y + SDP(27), w - SDP(48), SDP(14),
                   VQE_TEXT_LEFT);
    }
    if(total > VQ_CLIP_ROWS) {
        vq_icon(root, 0xE5C4, x + w - SDP(116), top + SDP(12), SDP(20),
                clip_offset > 0 ? P->accent : P->ink3);
        vq_icon(root, 0xE5CC, x + w - SDP(78), top + SDP(12), SDP(20),
                clip_offset + VQ_CLIP_ROWS < total ? P->accent : P->ink3);
    }
}

int vq_clip_picker_tap(int x, int y)
{
    if(!clip_open) return 0;
    int top, row_h;
    clip_panel_geo(&top, &row_h);
    int total = nv_clip_count();
    if(clip_offset > total - VQ_CLIP_ROWS)
        clip_offset = total > VQ_CLIP_ROWS ? total - VQ_CLIP_ROWS : 0;
    if(clip_offset < 0) clip_offset = 0;
    int margin = SDP(16), w = SW() - 2 * margin;
    if(x < margin || x >= margin + w || y < top || y >= SH() - SDP(24)) {
        clip_open = 0;
        clip_apply = NULL;
        shell_dirty = 1;
        return 1;
    }
    if(y < top + SDP(44)) {
        if(x >= margin + w - SDP(62)) {
            clip_open = 0;
            clip_apply = NULL;
        } else if(x >= margin + w - SDP(102)) {
            if(clip_offset + VQ_CLIP_ROWS < total)
                clip_offset += VQ_CLIP_ROWS;
        } else if(x >= margin + w - SDP(142)) {
            if(clip_offset > 0) clip_offset -= VQ_CLIP_ROWS;
        }
        shell_dirty = 1;
        return 1;
    }
    int row = (y - (top + SDP(48))) / row_h;
    int idx = (row >= 0 && row < VQ_CLIP_ROWS) ? clip_offset + row : -1;
    if(idx >= 0 && idx < total) {
        static char payload[NV_CLIP_TEXT_MAX + 1];
        if(clip_entry_payload(idx, payload, sizeof(payload)) == 0 &&
           clip_apply && payload[0]) {
            clip_apply(payload);
        } else if(!clip_apply) {
            /* No shell screen owns the field: make the entry the newest one
             * and ask whichever app has focus to paste it (nova-clipboard
             * request channel). */
            nv_clip_promote(idx);
            nv_clip_request(NV_CLIP_ACT_PASTE);
        }
    }
    clip_open = 0;
    clip_apply = NULL;
    shell_dirty = 1;
    return 1;
}

/* ---------- shared OS keyboard ----------
 * One keyboard for the whole shell: key data and geometry come from
 * nova-kb.c (kb_rows/kb_key_box - the same source kb_hit() uses in the
 * launcher and the browser); only the painting is VQE nodes here. The
 * folder rename/PIN screens pass tap_fn = NULL and keep using the global
 * kb_hit() handler; the Wi-Fi sheet passes its tap handler instead. */
static void vq_kb_tool_geo(const struct kb_geo *g, int *clip_x, int *mic_x,
                           int *py, int *pw, int *ph)
{
    int kx0 = g->kbm;
    int kw = 20 * g->half - g->gap;
    if(kw > SW() - 2 * g->kbm) kw = SW() - 2 * g->kbm;
    int gap = SDP(8);
    int w = (kw - gap) / 2;
    if(w < SDP(60)) w = SDP(60);
    if(clip_x) *clip_x = kx0;
    if(mic_x) *mic_x = kx0 + w + gap;
    if(py) *py = g->tool_y + SDP(3);
    if(pw) *pw = w;
    if(ph) {
        int h = g->tool_h - SDP(6);
        if(h < SDP(20)) h = SDP(20);
        *ph = h;
    }
}

int vq_kb_tool_hit(const struct kb_geo *g, int x, int y)
{
    if(!g || g->tool_h <= 0) return -1;
    int cx, mx, py, pw, ph;
    vq_kb_tool_geo(g, &cx, &mx, &py, &pw, &ph);
    if(y < py || y >= py + ph) return -1;
    if(x >= cx && x < cx + pw) return 5;   /* clipboard */
    if(x >= mx && x < mx + pw) return 6;   /* microphone / voice input */
    return -1;
}

int vq_kb_voice_toggle(void)
{
    int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
    if(vr < 0) {
        shell_toast("Thiếu nova-kb-voice hoặc không mở được mic");
    } else if(vr == 1) {
        shell_toast("Đang nghe… chạm mic để dừng");
    }
    return vr;
}

/* Poll keyboard voice dictation; returns 1 when the shell should repaint. */
int vq_kb_voice_poll(void)
{
    static int last_state = -1;
    int changed = 0;
    char msg[160];
    int vs = kb_voice_ui_state(msg, sizeof(msg));
    if(vs != last_state) {
        last_state = vs;
        changed = 1;
        if(vs == KB_VOICE_LISTENING)
            shell_toast("Đang nghe…");
        else if(vs == KB_VOICE_TRANSCRIBING)
            shell_toast("Đang nhận dạng…");
    }
    char text[512], err[160];
    int vr = kb_voice_poll(text, sizeof(text), err, sizeof(err));
    if(vr == 1) {
        if(shell_screen == S_FOLDER && vq_folder_rename_active())
            vq_folder_clip_apply(text);
        else if(shell_screen == S_SETTINGS)
            (void)vq_wifi_voice_apply(text);
        else
            shell_toast("Không có ô nhập giọng nói");
        changed = 1;
    } else if(vr < 0) {
        shell_toast("%s", err[0] ? err : "Không nhận dạng được giọng nói.");
        changed = 1;
    }
    return changed;
}

void vq_kb_draw_geo(vqe_node_t *root, const struct kb_geo *g, int page,
                    int shift, void (*tap_fn)(vqe_node_t *, void *))
{
    const shell_pal_t *P = pal();
    vq_fill(root, 0, g->y, SW(), g->h,
            shell_theme_dark ? C(0x111318) : C(0xE9ECF0), 255, 0);
    if(g->tool_h > 0) {
        int px, mx, py, pw, ph;
        vq_kb_tool_geo(g, &px, &mx, &py, &pw, &ph);
        /* Clipboard pill (tool 5). */
        vq_fill(root, px, py, pw, ph,
                shell_theme_dark ? C(0x23272F) : C(0xFFFFFF), 255, ph / 2);
        vq_icon(root, shell_icon_cp("clipboard"), px + SDP(10),
                py + (ph - SDP(18)) / 2, SDP(18), P->ink);
        vqe_node_t *l = vq_lab(root, "Clipboard", SDP(12), P->ink,
                               VQE_TEXT_LEFT);
        vq_text_in(l, px + SDP(34), py, pw - SDP(42), ph, VQE_TEXT_LEFT);
        if(tap_fn) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, px, py, pw, ph);
            hit->style.radius = ph / 2;
            vqe_node_set_tap(hit, tap_fn, (void *)(intptr_t)((15 << 4) | 5));
        }
        /* Voice dictation pill (tool 6): icon + live state. */
        char vmsg[160];
        int vs = kb_voice_ui_state(vmsg, sizeof(vmsg));
        int vactive = vs == KB_VOICE_LISTENING || vs == KB_VOICE_TRANSCRIBING;
        vqe_color_t vbg = !vactive
                              ? (shell_theme_dark ? C(0x23272F) : C(0xFFFFFF))
                              : (vs == KB_VOICE_LISTENING ? P->danger
                                                          : P->accent);
        vqe_color_t vfg = vactive ? P->on_accent : P->ink;
        vq_fill(root, mx, py, pw, ph, vbg, 255, ph / 2);
        uint32_t mic_cp = vs == KB_VOICE_LISTENING ? shell_icon_cp("stop")
                                                   : shell_icon_cp("mic");
        vq_icon(root, mic_cp, mx + SDP(10), py + (ph - SDP(18)) / 2,
                SDP(18), vfg);
        const char *vl = !vactive ? "Giọng nói" :
                         vs == KB_VOICE_LISTENING ? "Đang nghe…" :
                                                    "Đang nhận dạng…";
        vqe_node_t *vl_lab = vq_lab(root, vl, SDP(12), vfg, VQE_TEXT_LEFT);
        vq_text_in(vl_lab, mx + SDP(34), py, pw - SDP(42), ph, VQE_TEXT_LEFT);
        if(tap_fn) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, mx, py, pw, ph);
            hit->style.radius = ph / 2;
            vqe_node_set_tap(hit, tap_fn, (void *)(intptr_t)((15 << 4) | 6));
        }
    }
    for(int r = 0; r < 4; r++) {
        const struct kb_row *row = &kb_rows(page)[r];
        for(int i = 0; i < row->n; i++) {
            const struct kb_key *k = &row->keys[i];
            int x, y, w, h;
            kb_key_box(g, page, r, i, &x, &y, &w, &h);
            vqe_color_t bg =
                k->code == K_ENTER ? P->accent :
                k->code == K_SHIFT && shift ? P->accent :
                k->code == K_CHAR ? (shell_theme_dark ? C(0x23272F)
                                                      : C(0xFFFFFF))
                                  : (shell_theme_dark ? C(0x2B2F36)
                                                      : C(0xD8DCE2));
            vq_fill(root, x, y, w, h, bg, 255, SDP(8));
            int isz = SDP(22);
            if(k->code == K_BACK) {
                vq_icon(root, shell_icon_cp("backspace"),
                        x + (w - isz) / 2, y + (h - isz) / 2, isz, P->ink);
            } else if(k->code == K_SHIFT) {
                vq_icon(root, shell_icon_cp("shift"),
                        x + (w - isz) / 2, y + (h - isz) / 2, isz,
                        shift ? P->on_accent : P->ink);
            } else if(k->code == K_ENTER) {
                vq_icon(root, shell_icon_cp("check"),
                        x + (w - isz) / 2, y + (h - isz) / 2, isz,
                        P->on_accent);
            } else if(k->code == K_SPACE) {
                vq_fill(root, x + w / 2 - SDP(30), y + h / 2 - SDP(3),
                        SDP(60), SDP(6), P->ink3, 255, SDP(3));
            } else if(k->code == K_EMOJI && !strcmp(k->label, "gallery")) {
                vq_icon(root, shell_icon_cp("gallery"),
                        x + (w - isz) / 2, y + (h - isz) / 2, isz, P->ink);
            } else if((k->code == K_CHAR || k->code == K_PAGE ||
                       k->code == K_LANG) && k->label[0] >= 32) {
                char t[16];
                snprintf(t, sizeof(t), "%s", k->label);
                if(shift && k->code == K_CHAR && t[0] >= 'a' && t[0] <= 'z')
                    t[0] = (char)(t[0] - 32);
                int has_sup = k->shift && k->shift[0];
                int fs = has_sup ? 19 : (k->code == K_CHAR ? 21 : 18);
                if(k->code == K_PAGE && strlen(t) >= 3) fs = 17;
                vqe_node_t *l = vq_lab(root, t, SDP(fs), P->ink,
                                       VQE_TEXT_CENTER);
                vq_text_in(l, x, y + (has_sup ? SDP(8) : SDP(2)), w,
                           h - (has_sup ? SDP(12) : SDP(4)), VQE_TEXT_CENTER);
                if(has_sup) {
                    vqe_node_t *s = vq_lab(root, k->shift, SDP(12), P->ink3,
                                           VQE_TEXT_CENTER);
                    vq_text_in(s, x, y + SDP(1), w, SDP(16),
                               VQE_TEXT_CENTER);
                }
            }
            if(tap_fn) {
                vqe_node_t *hit = vq_nd(root);
                vq_box(hit, x, y, w, h);
                vqe_node_set_tap(hit, tap_fn,
                                 (void *)(intptr_t)((r << 4) | i));
            }
        }
    }
}

/* ---------- app grid cell ---------- */
vqe_node_t *vq_app_cell(vqe_node_t *parent, int i, int x, int y,
                        int plate, int scale, int with_label)
{
    const shell_pal_t *P = pal();
    int pm = plate + SDP(8);

    vqe_node_t *cell = vq_nd(parent);
    vq_box(cell, x - SDP(8), y - SDP(8), pm, pm + (with_label ? SDP(44) : 0));

    if(vq_app_has_icon(i)) {
        /* Tile art (system or package) fills the whole plate slot. */
        vq_app_icon(parent, i, x, y, plate, C(0xFFFFFF));
    } else {
        vq_app_plate(parent, i, x, y, plate);
        vq_app_icon(parent, i, x + (plate - 26 * scale) / 2,
                    y + (plate - 26 * scale) / 2, 26 * scale, C(0xFFFFFF));
    }

    if(with_label) {
        int lpx = SDP(12);
        char lbl[64];
        vq_short_label(apps[i].name, lbl, sizeof(lbl), 12);
        vqe_node_t *l = vq_lab(parent, lbl, lpx, P->ink,
                               VQE_TEXT_CENTER);
        if(l) vq_text_in(l, x - vq_hw(15), y + plate + plate * 4 / 60,
                         plate + vq_hw(30), lpx + SDP(6), VQE_TEXT_CENTER);
    }

    vqe_node_set_tap(cell, vq_app_tap, (void *)(intptr_t)i);
    return cell;
}

/* ---------- power menu (long-press power key) ---------- */

static void power_off_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    shell_vibrate(20);
    shell_poweroff(); /* does not return on device; host shows toast */
    shell_dirty = 1;
}

static void power_reboot_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    shell_vibrate(20);
    shell_reboot(); /* does not return on device; host shows toast */
    shell_dirty = 1;
}

static void power_cancel_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    shell_vibrate(12);
    shell_screen = S_HOME;
    shell_dirty = 1;
}

static void power_sleep_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    shell_vibrate(16);
    /* Suspend now: unbind the UDC first (DWC3 refuses suspend at -16
     * while a gadget is bound), then enter mem suspend. Resume
     * rebinds only if the UDC stayed unbound. */
    {
        int ufd = open("/sys/kernel/config/usb_gadget/g1/UDC", O_WRONLY);
        if(ufd >= 0) {
            (void)!write(ufd, "", 0);
            close(ufd);
        }
    }
    sync();
    {
        int pfd = open("/sys/power/state", O_WRONLY);
        if(pfd >= 0) {
            ssize_t wr = write(pfd, "mem", 3);
            (void)wr;
            close(pfd);
        }
    }
    {
        char udcbuf[64] = "";
        (void)nv_read_str("/sys/kernel/config/usb_gadget/g1/UDC",
                          udcbuf, sizeof(udcbuf));
        if(!udcbuf[0])
            shell_run_bg("sh /usr/bin/usb-mode boot >/dev/null 2>&1");
    }
    shell_screen = S_LOCK;
    shell_dirty = 1;
}

static void power_recovery_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    shell_vibrate(20);
    /* Bootloader control on violet is the misc-partition BCB:
     * "boot-recovery" in the first bytes boots recovery; there is no
     * separate fastboot entry point from the running OS. */
    {
        static const char cmd[] =
            "dd if=/dev/zero of=/tmp/bcb.bin bs=2048 count=1 2>/dev/null; "
            "printf 'boot-recovery' | dd of=/tmp/bcb.bin bs=1 count=13 conv=notrunc 2>/dev/null; "
            "dd if=/tmp/bcb.bin of=/dev/mmcblk0p50 bs=512 count=4 conv=notrunc 2>/dev/null; "
            "sync";
        (void)!system(cmd);
    }
    shell_reboot();
    shell_dirty = 1;
}

static void power_button(vqe_node_t *root, int x, int y, int w, int h,
                         const char *label, int danger,
                         void (*fn)(vqe_node_t *, void *))
{
    const shell_pal_t *P = pal();
    vqe_color_t bgc = danger ? P->danger : P->card;
    vqe_color_t ink = danger ? C(0xFFFFFF) : P->ink;
    vqe_node_t *btn = vq_nd(root);
    vq_box(btn, x, y, w, h);
    /* Fill and label are both children of the button, in that order:
     * vq_fill() positions relative to its parent, so (0,0,w,h) is the
     * button's own rect and the label draws on top of the fill. Adding
     * the fill as a later sibling of the button would paint over the
     * label (buttons appeared with no title). */
    vq_fill(btn, 0, 0, w, h, bgc, 255, SDP(16));
    vqe_node_t *l = vq_lab(btn, label, SDP(16), ink, VQE_TEXT_CENTER);
    if(l) vq_text_in(l, 0, 0, w, h, VQE_TEXT_CENTER);
    vqe_node_set_tap(btn, fn, NULL);
}

vqe_node_t *vq_build_power(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    int cw = SW() - SDP(48);
    int x = SDP(24);
    int bw = cw;
    int bh = SDP(56);
    int y = SH() / 2 - SDP(196);

    vqe_node_t *t = vq_lab(root, "Nguồn điện", SDP(20), P->ink2,
                            VQE_TEXT_CENTER);
    if(t) vq_text_in(t, 0, y - SDP(52), SW(), SDP(28), VQE_TEXT_CENTER);

    power_button(root, x, y, bw, bh, "Tắt nguồn", 1, power_off_tap);
    power_button(root, x, y + bh + SDP(12), bw, bh, "Khởi động lại", 0,
                 power_reboot_tap);
    power_button(root, x, y + 2 * (bh + SDP(12)), bw, bh, "Ngủ", 0,
                 power_sleep_tap);
    power_button(root, x, y + 3 * (bh + SDP(12)), bw, bh,
                 "Recovery / Fastboot", 0, power_recovery_tap);
    power_button(root, x, y + 4 * (bh + SDP(12)), bw, bh, "Huỷ", 0,
                 power_cancel_tap);

    vqe_node_t *hint = vq_lab(root,
        "Recovery/Fastboot khởi động lại vào recovery.",
        SDP(12), P->ink3, VQE_TEXT_CENTER);
    if(hint) vq_text_in(hint, x, y + 5 * bh + SDP(48), bw, SDP(18),
                        VQE_TEXT_CENTER);

    vq_toast(root);
    return root;
}
