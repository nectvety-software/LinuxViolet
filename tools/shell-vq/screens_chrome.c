#include "shell_vq.h"
#include "screens.h"
#include "nova-clipboard.h"
#include "nova-kb-voice.h"
#include "feedback_vq.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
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
static int vq_dlg;                /* 0 none, 1 info, 2 uninstall confirm */
static char vq_dlg_title[64];
static char vq_dlg_msg[384];
static int vq_dlg_ai = -1;        /* target app of the uninstall modal */

/* Async uninstall worker (fork/exec rm, polled from the main loop so the
 * UI never blocks on I/O and Back/Home gestures never land mid-rm). */
static pid_t un_pid = -1;
static int un_busy;
static char un_id[32], un_name[64], un_dir[512];
static int64_t un_started_ms;

static const char *un_state_dir(void)
{
    const char *d = getenv("NOVA_STATE_DIR");
    return (d && *d) ? d : "/opt/state";
}

static const char *un_apps_dir(void)
{
    const char *d = getenv("NOVA_APPS_DIR");
    return (d && *d) ? d : "/opt/apps";
}

static int un_host_isolated(void)
{
    const char *s = getenv("NOVA_STATE_DIR");
    const char *a = getenv("NOVA_APPS_DIR");
    return (s && *s) || (a && *a);
}

static int64_t un_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Package ids become a single path component and shell/file tokens, so keep
 * them strictly to safe filename characters. */
static int uninstall_id_valid(const char *id)
{
    size_t n;
    if(!id || !*id || id[0] == '.') return 0;
    n = strlen(id);
    if(n >= sizeof(un_id)) return 0;
    for(const char *p = id; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if(!(isalnum(c) || c == '_' || c == '-' || c == '.')) return 0;
    }
    return 1;
}

static int uninstall_is_system(const char *id)
{
    if(un_host_isolated()) {
        char p[512];
        snprintf(p, sizeof(p), "%s/preload/%s", un_state_dir(), id);
        return access(p, F_OK) == 0;
    }
    return shell_app_is_system(id);
}

static int uninstall_app_blocked(int ai)
{
    if(ai < 0 || ai >= napps) return 1;
    if(!uninstall_id_valid(apps[ai].id)) return 1;
    if(!strcmp(apps[ai].exec, "@builtin")) return 1;
    if(uninstall_is_system(apps[ai].id)) return 1;
    return 0;
}

/* Drop lines matching an app id (or layout key) from a newline text file,
 * writing atomically only when something actually changed. */
static int un_trim_line(char *s)
{
    size_t n = strlen(s);
    while(n && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
    return (int)n;
}

static int filter_id_file(const char *path, const char *key, int is_layout,
                          char fkeys[][96], int nf)
{
    FILE *f = fopen(path, "r");
    if(!f) return 0;
    static char keep[256][192];
    int nkeep = 0, removed = 0;
    char line[512];
    while(fgets(line, sizeof(line), f)) {
        char copy[512];
        snprintf(copy, sizeof(copy), "%s", line);
        un_trim_line(copy);
        if(!copy[0]) continue;
        int drop = 0;
        char keybuf[192];
        keybuf[0] = 0;
        if(is_layout) {
            const char *p = copy;
            while(*p == ' ' || *p == '\t') p++;
            for(int f_i = 0; f_i < 3; f_i++) {
                while(*p >= '0' && *p <= '9') p++;
                while(*p == ' ' || *p == '\t') p++;
            }
            snprintf(keybuf, sizeof(keybuf), "%.190s", *p ? p : "");
        } else {
            snprintf(keybuf, sizeof(keybuf), "%.190s", copy);
        }
        if(key && !strcmp(keybuf, key)) drop = 1;
        for(int k = 0; !drop && k < nf; k++)
            if(!strcmp(keybuf, fkeys[k])) drop = 1;
        if(drop) { removed++; continue; }
        if(nkeep < 256) {
            snprintf(keep[nkeep], sizeof(keep[0]), "%.190s", line);
            nkeep++;
        }
    }
    fclose(f);
    if(!removed) return 0;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *o = fopen(tmp, "w");
    if(!o) return -1;
    for(int i = 0; i < nkeep; i++) fputs(keep[i], o);
    fflush(o);
    fsync(fileno(o));
    fclose(o);
    if(rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return removed;
}

/* Remove every reference to `id` from folders (.list/.pin) and the home
 * layout/order files on disk. The in-memory folder cache reloads from disk
 * on every access, so no stale app indices survive here. */
static void uninstall_cleanup_files(const char *id)
{
    char sdir[360], fdir[380], fkeys[16][96];
    int nf = 0;
    snprintf(sdir, sizeof(sdir), "%.350s", un_state_dir());
    snprintf(fdir, sizeof(fdir), "%s/folders", sdir);

    DIR *d = opendir(fdir);
    if(d) {
        struct dirent *de;
        while((de = readdir(d))) {
            const char *dot = strrchr(de->d_name, '.');
            if(!dot || strcmp(dot, ".list") || de->d_name[0] == '.') continue;
            size_t bl = (size_t)(dot - de->d_name);
            if(!bl || bl >= 80) continue;
            char base[80], fp[660];
            snprintf(base, sizeof(base), "%.*s", (int)bl, de->d_name);
            snprintf(fp, sizeof(fp), "%s/%.255s", fdir, de->d_name);

            FILE *ff = fopen(fp, "r");
            if(!ff) continue;
            char keep[32][64];
            int nk = 0, total = 0;
            char ln[128];
            while(fgets(ln, sizeof(ln), ff)) {
                un_trim_line(ln);
                if(!ln[0]) continue;
                total++;
                if(strcmp(ln, id) && nk < 32) {
                    snprintf(keep[nk], sizeof(keep[0]), "%.60s", ln);
                    nk++;
                }
            }
            fclose(ff);

            int removed_one = nk != total;
            if(nk == 0) {
                unlink(fp);
                char pinp[480];
                snprintf(pinp, sizeof(pinp), "%s/%s.pin", fdir, base);
                unlink(pinp);
                if(nf < 16) {
                    snprintf(fkeys[nf], sizeof(fkeys[0]), "@folder:%s", base);
                    nf++;
                }
            } else if(removed_one) {
                char tmp[680];
                snprintf(tmp, sizeof(tmp), "%s.tmp", fp);
                FILE *o = fopen(tmp, "w");
                if(o) {
                    for(int i = 0; i < nk; i++) fprintf(o, "%s\n", keep[i]);
                    fflush(o);
                    fclose(o);
                    rename(tmp, fp);
                } else unlink(tmp);
            }
        }
        closedir(d);
    }

    char p[560];
    snprintf(p, sizeof(p), "%s/home_layout", sdir);
    filter_id_file(p, id, 1, fkeys, nf);
    snprintf(p, sizeof(p), "%s/home_order", sdir);
    filter_id_file(p, id, 0, NULL, 0);
}

static void dlg_close(void *u)
{
    (void)u;
    if(un_busy) return;   /* do not close underneath an in-flight rm */
    vq_dlg = 0;
    shell_dirty = 1;
}

static void dlg_scrim_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    dlg_close(NULL);
}

int vq_dialog_active(void)
{
    return vq_dlg != 0;
}

int vq_dialog_dismiss(void)
{
    if(!vq_dlg) return 0;
    /* Consumes Back even while busy: navigation must not leave the modal. */
    dlg_close(NULL);
    return 1;
}

void vq_dialog_cancel_all(void)
{
    int changed = 0;
    if(vq_dlg && !un_busy) { vq_dlg = 0; changed = 1; }
    if(vq_ctx_open && !un_busy) {
        vq_ctx_open = 0;
        vq_ctx_fi = -1;
        changed = 1;
    }
    if(changed) shell_dirty = 1;
}

void vq_uninstall_open(int ai)
{
    vq_ctx_open = 0;
    vq_ctx_fi = -1;
    if(ai < 0 || ai >= napps) {
        shell_dirty = 1;
        return;
    }
    if(uninstall_app_blocked(ai)) {
        shell_toast("Không thể gỡ ứng dụng hệ thống");
        shell_dirty = 1;
        return;
    }
    vq_dlg_ai = ai;
    vq_ctx_ai = ai;
    snprintf(vq_dlg_title, sizeof(vq_dlg_title), "Gỡ cài đặt ứng dụng?");
    snprintf(vq_dlg_msg, sizeof(vq_dlg_msg),
             "%s và toàn bộ dữ liệu sẽ bị xoá vĩnh viễn, không thể khôi phục.",
             apps[ai].name);
    vq_dlg = 2;
    shell_dirty = 1;
}

static void ctx_uninstall(void *u)
{
    (void)u;
    int ai = vq_ctx_ai;
    vq_uninstall_open(ai);
}

static void dlg_uninstall(void *u)
{
    (void)u;
    if(un_busy) return;
    int ai = (vq_dlg_ai >= 0 && vq_dlg_ai < napps) ? vq_dlg_ai : vq_ctx_ai;
    if(uninstall_app_blocked(ai)) {
        vq_dlg = 0;
        shell_toast("Không thể gỡ ứng dụng hệ thống");
        shell_dirty = 1;
        return;
    }

    snprintf(un_id, sizeof(un_id), "%s", apps[ai].id);
    snprintf(un_name, sizeof(un_name), "%s", apps[ai].name);
    snprintf(un_dir, sizeof(un_dir), "%s/%s", un_apps_dir(), un_id);

    /* Close a running instance of the package on the main thread before rm. */
    shell_job_close(un_id);

    pid_t pid = fork();
    if(pid == 0) {
        execl("/bin/rm", "rm", "-rf", "--", un_dir, (char *)NULL);
        execlp("rm", "rm", "-rf", "--", un_dir, (char *)NULL);
        _exit(127);
    }
    if(pid < 0) {
        vq_dlg = 0;
        shell_toast("Gỡ cài đặt thất bại");
        shell_dirty = 1;
        return;
    }
    un_pid = pid;
    un_busy = 1;
    un_started_ms = un_mono_ms();
    shell_vibrate(10);
    shell_dirty = 1;
}

void vq_uninstall_tick(void)
{
    if(!un_busy || un_pid <= 0) return;
    int status = 0;
    pid_t r = waitpid(un_pid, &status, WNOHANG);
    int done = 0, ok = 0;
    if(r == un_pid) {
        done = 1;
        ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    } else if(r < 0 && errno != EINTR) {
        done = 1;
        ok = 0;
    } else if(un_mono_ms() - un_started_ms > 30000) {
        kill(un_pid, SIGKILL);
        waitpid(un_pid, NULL, 0);
        done = 1;
        ok = 0;
    }
    if(!done) return;

    un_busy = 0;
    un_pid = -1;
    vq_dlg = 0;
    if(ok) {
        int leave = (shell_screen == S_APPINFO || shell_screen == S_FOLDER);
        uninstall_cleanup_files(un_id);
        recent_remove(un_id);
        home_drag_ai = -1;
        if(!un_host_isolated()) {
            shell_persist_recent();
            shell_scan_apps();
            shell_dock_save();
        }
        vq_home_layout_invalidate();
        home_bg_invalidate();
        if(leave) shell_screen = S_HOME;
        vq_appinfo_ai = -1;
        shell_toast("Đã gỡ %s", un_name);
    } else {
        shell_toast("Gỡ cài đặt thất bại");
    }
    vq_dlg_ai = -1;
    vq_ctx_ai = -1;
    shell_dirty = 1;
}

static long long dlg_path_size(const char *p, int depth)
{
    if(depth > 8) return 0;
    struct stat st;
    if(lstat(p, &st) != 0) return 0;
    if(!S_ISDIR(st.st_mode)) return (long long)st.st_size;
    DIR *d = opendir(p);
    if(!d) return 0;
    long long total = 0;
    struct dirent *de;
    while((de = readdir(d))) {
        if(!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char sub[560];
        if((size_t)snprintf(sub, sizeof(sub), "%s/%s", p, de->d_name) >= sizeof(sub))
            continue;
        total += dlg_path_size(sub, depth + 1);
    }
    closedir(d);
    return total;
}

/* Custom confirm modal: app icon + name + meta, explicit permanent-data
 * warning banner, equal-width Cancel / Uninstall buttons, tap-outside and
 * Back dismissal (both disabled only for Back while rm is running). */
static void uninstall_modal_draw(vqe_node_t *root)
{
    const qeaf_theme_t *t = qeaf_theme();
    const shell_pal_t *P = pal();
    int ai = (vq_dlg_ai >= 0 && vq_dlg_ai < napps) ? vq_dlg_ai :
             ((vq_ctx_ai >= 0 && vq_ctx_ai < napps) ? vq_ctx_ai : -1);

    vqe_node_t *scrim = vqe_node_new(root);
    scrim->style.w_pct = 100;
    scrim->style.h_pct = 100;
    scrim->style.bg = VQE_BLACK;
    scrim->style.bg_opa = 150;
    scrim->style.radius = 0;
    scrim->flags |= VQE_FLAG_ABS | VQE_FLAG_CLICKABLE;
    vqe_node_set_pos(scrim, 0, 0);
    scrim->on_tap = dlg_scrim_tap;

    vqe_node_t *card = vqe_node_new(scrim);
    card->style.w = VQE_SIZE_CONTENT;
    card->style.w_pct = 87;
    card->style.bg = t->surface;
    card->style.bg_opa = 255;
    card->style.radius = (int16_t)SDP(26);
    card->style.shadow_w = t->flat ? 0 : 20;
    card->style.shadow_dy = 8;
    vqe_style_pad(&card->style, (int16_t)SDP(22));
    vqe_node_align(card, VQE_ALIGN_CENTER, VQE_ALIGN_CENTER, 0, 0);
    vqe_node_set_flow(card, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_STRETCH, SDP(12));
    card->flags |= VQE_FLAG_CLICKABLE;

    vqe_node_t *title = vqe_label(card,
        un_busy ? "Đang gỡ cài đặt…" : "Gỡ cài đặt ứng dụng?",
        shell_font(SDP(20)), t->text);
    title->style.w_pct = 100;
    title->style.text_align = VQE_TEXT_CENTER;

    /* Centered icon plate + app name + package/size meta. */
    vqe_node_t *hero = vqe_node_new(card);
    hero->style.w_pct = 100;
    vqe_node_set_flow(hero, VQE_FLOW_COLUMN, VQE_ALIGN_CENTER,
                      VQE_ALIGN_CENTER, SDP(9));

    int isz = SDP(74), inner = SDP(48), pad = (isz - inner) / 2;
    vqe_node_t *ibox = vqe_node_new(hero);
    ibox->style.w = isz;
    ibox->style.h = isz;
    ibox->style.radius = (int16_t)SDP(20);
    unsigned tint = vq_tint(ai >= 0 ? apps[ai].name : "");
    ibox->style.bg = C(tint);
    ibox->style.bg_opa = 38;
    vq_app_icon(ibox, ai, pad, pad, inner, C(tint));

    char namebuf[64];
    vq_short_label(ai >= 0 ? apps[ai].name : "", namebuf,
                   sizeof(namebuf), 24);
    vqe_node_t *nl = vqe_label(hero, namebuf, shell_font(SDP(17)), t->text);
    nl->style.w_pct = 100;
    nl->style.text_align = VQE_TEXT_CENTER;
    nl->style.wrap = false;

    /* Package + freed-size summary so the user knows what is being removed. */
    if(ai >= 0) {
        char meta[96];
        char dirbuf[512];
        snprintf(dirbuf, sizeof(dirbuf), "%s/%s", un_apps_dir(), apps[ai].id);
        long long dsz = dlg_path_size(dirbuf, 0);
        char szb[32];
        if(dsz >= 1024 * 1024)
            snprintf(szb, sizeof(szb), "%.1f MB",
                     (double)dsz / (1024.0 * 1024.0));
        else
            snprintf(szb, sizeof(szb), "%lld KB", dsz / 1024);
        snprintf(meta, sizeof(meta), "%s  ·  %s", apps[ai].id, szb);
        vqe_node_t *metal = vqe_label(hero, meta, shell_font(SDP(12)), t->muted);
        metal->style.w_pct = 100;
        metal->style.text_align = VQE_TEXT_CENTER;
        metal->style.wrap = false;
    }

    /* Soft danger warning banner with clear, non-redundant wording. Fixed
     * pixel geometry (no 1px+grow wrap measurement loop) keeps the card a
     * compact centered dialog on both light and dark themes. */
    int card_w = SW() * 87 / 100;
    int warn_w = card_w - 2 * SDP(22), warn_h = SDP(64);
    vqe_node_t *warn = vqe_node_new(card);
    vqe_node_set_size(warn, warn_w, warn_h);
    warn->style.bg = C(0xF06A5E);
    warn->style.bg_opa = shell_theme_dark ? 34 : 28;
    warn->style.radius = (int16_t)SDP(16);

    vq_icon(warn, 0xE002 /* warning */, SDP(12), SDP(11), SDP(20), C(0xF06A5E));

    const char *msg = un_busy ?
        "Đang xoá tệp và dữ liệu ứng dụng, vui lòng đợi…" :
        "Tệp và toàn bộ dữ liệu sẽ bị xoá vĩnh viễn khỏi thiết bị, không thể khôi phục.";
    vqe_node_t *ml = vqe_label(warn, msg, shell_font(SDP(12)), P->ink);
    ml->style.wrap = true;
    ml->style.text_align = VQE_TEXT_LEFT;
    vqe_node_set_pos(ml, (int16_t)SDP(42), (int16_t)SDP(10));
    vqe_node_set_size(ml, warn_w - SDP(54), warn_h - SDP(14));

    vqe_node_t *row = vqe_node_new(card);
    row->style.w_pct = 100;
    row->style.margin_top = SDP(6);
    vqe_node_set_flow(row, VQE_FLOW_ROW, VQE_ALIGN_START,
                      VQE_ALIGN_CENTER, SDP(10));

    qeaf_button_t bc = qeaf_button(row, "Huỷ", QEAF_VARIANT_SECONDARY,
                                   QEAF_SIZE_MD);
    bc.base.root->style.w = 1;
    bc.base.root->style.grow = true;
    /* Neutral tonal pill that reads clearly on both dark and light cards. */
    bc.base.root->style.bg = t->text;
    bc.base.root->style.bg_opa = 22;
    if(un_busy) bc.base.root->style.opa = 120;
    else qeaf_button_on_tap(&bc, dlg_close, NULL);

    qeaf_button_t bok = qeaf_button(row,
        un_busy ? "Đang gỡ…" : "Gỡ cài đặt", QEAF_VARIANT_DANGER, QEAF_SIZE_MD);
    bok.base.root->style.w = 1;
    bok.base.root->style.grow = true;
    if(un_busy) bok.base.root->style.opa = 150;
    else qeaf_button_on_tap(&bok, dlg_uninstall, NULL);
}

static void ctx_info(void *u)
{
    (void)u;
    int ai = vq_ctx_ai;
    vq_ctx_open = 0;
    vq_ctx_fi = -1;
    if(ai >= 0 && ai < napps)
        vq_appinfo_open(ai);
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
    vq_home_edit_begin();
    shell_toast("Kéo biểu tượng để sắp xếp · chạm Xong để thoát");
    shell_dirty = 1;
}

static void ctx_edithome(void *u)
{
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_fi = -1;
    vq_home_edit_begin();
    shell_dirty = 1;
}

static void ctx_wallpaper(void *u)
{
    (void)u;
    vq_ctx_open = 0;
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

/* ---------- shell-native context menu (app / folder / empty space) ----------
 * Replaces qeaf_context_menu, whose fixed 220dp width and raw (x, y) anchor
 * overflowed the right/bottom edges of the phone screen and had no icons. */
enum {
    CM_UNINSTALL = 1, CM_INFO, CM_ARRANGE,
    CM_F_RENAME, CM_F_PIN, CM_F_DISSOLVE,
    CM_WIDGETS, CM_CUSTOMIZE, CM_EDITPAGE, CM_WALLPAPER
};

typedef struct {
    const char *label;
    unsigned icon;
    int id;
    int danger;
} ctx_ent_t;

static int ctx_collect_entries(ctx_ent_t *out, int maxn, int *header_out)
{
    *header_out = 0;
    if(vq_ctx_fi >= 0 && vq_ctx_fi < vq_folder_count()) {
        ctx_ent_t e[4] = {
            { "Đổi tên", 0xE3C9, CM_F_RENAME, 0 },
            { vq_folder_locked(vq_ctx_fi) ? "Bỏ mật khẩu" : "Đặt mật khẩu",
              0xE897, CM_F_PIN, 0 },
            { "Sắp xếp màn hình", 0xE5C3, CM_ARRANGE, 0 },
            { "Giải tán thư mục", 0xE872, CM_F_DISSOLVE, 1 },
        };
        int n = 4 > maxn ? maxn : 4;
        memcpy(out, e, sizeof(ctx_ent_t) * (size_t)n);
        return n;
    }
    if(!vq_ctx_empty && vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        int ai = vq_ctx_ai, n = 0;
        *header_out = 1;
        if(!uninstall_app_blocked(ai)) {
            ctx_ent_t u = { "Gỡ cài đặt", 0xE872, CM_UNINSTALL, 1 };
            if(n < maxn) out[n++] = u;
        }
        ctx_ent_t rest[2] = {
            { "Thông tin", 0xE88E, CM_INFO, 0 },
            { "Sắp xếp màn hình", 0xE5C3, CM_ARRANGE, 0 },
        };
        for(int i = 0; i < 2 && n < maxn; i++) out[n++] = rest[i];
        return n;
    }
    ctx_ent_t e[4] = {
        { "Tiện ích", 0xE5C3, CM_WIDGETS, 0 },
        { "Tùy chỉnh", 0xE8B8, CM_CUSTOMIZE, 0 },
        { "Sửa trang", 0xE3C9, CM_EDITPAGE, 0 },
        { "Sửa hình nền", 0xE1BC, CM_WALLPAPER, 0 },
    };
    int n = 4 > maxn ? maxn : 4;
    memcpy(out, e, sizeof(ctx_ent_t) * (size_t)n);
    return n;
}

static void ctx_menu_item_tap(vqe_node_t *n, void *u)
{
    (void)n;
    switch((int)(intptr_t)u) {
    case CM_UNINSTALL:  ctx_uninstall(NULL); break;
    case CM_INFO:       ctx_info(NULL); break;
    case CM_ARRANGE:    ctx_edithome(NULL); break;
    case CM_F_RENAME:   ctx_folder_rename(NULL); break;
    case CM_F_PIN:      ctx_folder_pin(NULL); break;
    case CM_F_DISSOLVE: ctx_folder_dissolve(NULL); break;
    case CM_WIDGETS:    ctx_widgets(NULL); break;
    case CM_CUSTOMIZE:  ctx_customize(NULL); break;
    case CM_EDITPAGE:   ctx_editpage(NULL); break;
    case CM_WALLPAPER:  ctx_wallpaper(NULL); break;
    default: break;
    }
}

static void ctx_menu_dismiss_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    vq_ctx_open = 0;
    vq_ctx_fi = -1;
    shell_dirty = 1;
}

static void ctx_menu_noop_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
}

/* Computes the clamped on-screen rectangle of the context menu. Shared by
 * the renderer and the host tests so bounds are asserted exactly. */
static void ctx_menu_rect(int *ox, int *oy, int *ow, int *oh)
{
    ctx_ent_t ents[8];
    int has_hdr = 0, n = ctx_collect_entries(ents, 8, &has_hdr);
    int margin = SDP(12);
    int mw = SDP(236);
    if(mw > SW() - 2 * margin) mw = SW() - 2 * margin;
    int pv = SDP(7), hh = has_hdr ? SDP(60) : 0, ih = SDP(46);
    int mh = hh + n * ih + 2 * pv;

    int x = vq_ctx_x;
    if(x > SW() - margin - mw) x = SW() - margin - mw;  /* anchor inside */
    if(x < margin) x = margin;
    int y = vq_ctx_y;
    int bottom_lim = SH() - SDP(44);                    /* above gesture bar */
    if(y > bottom_lim - mh) y = bottom_lim - mh;
    int top_lim = SDP(34);                              /* below status bar */
    if(y < top_lim) y = top_lim;
    if(y + mh > bottom_lim) mh = bottom_lim - y;        /* tiny-screen guard */

    *ox = x; *oy = y; *ow = mw; *oh = mh;
}

/* Exported for host layout/interaction tests. */
void vq_ctx_menu_rect_host(int *x, int *y, int *w, int *h)
{
    ctx_menu_rect(x, y, w, h);
}

static void ctx_menu_draw(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    int mx, my, mw, mh;
    ctx_menu_rect(&mx, &my, &mw, &mh);

    ctx_ent_t ents[8];
    int has_hdr = 0;
    int n = ctx_collect_entries(ents, 8, &has_hdr);
    int pv = SDP(7), hh = has_hdr ? SDP(60) : 0, ih = SDP(46);
    vqe_color_t card_bg = shell_theme_dark ? C(0x26262B) : P->card;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(), VQE_BLACK, 62, 0);
    vqe_node_set_tap(scrim, ctx_menu_dismiss_tap, NULL);

    vqe_node_t *card = vq_fill(scrim, mx, my, mw, mh, card_bg, 255, SDP(22));
    vqe_node_set_tap(card, ctx_menu_noop_tap, NULL);
    card->style.shadow_w = 22;
    card->style.shadow_dy = 8;

    if(has_hdr && vq_ctx_ai >= 0 && vq_ctx_ai < napps) {
        int ai = vq_ctx_ai;
        int bs = SDP(38), bx = SDP(14), by = (hh - bs) / 2;
        unsigned tint = vq_tint(apps[ai].name);
        vq_fill(card, bx, by, bs, bs, C(tint), 44, SDP(12));
        int isz = SDP(23);
        vq_app_icon(card, ai, bx + (bs - isz) / 2, by + (bs - isz) / 2,
                    isz, C(tint));
        vqe_node_t *nl = vq_lab(card, apps[ai].name, SDP(15), P->ink,
                                VQE_TEXT_LEFT);
        vq_text_in(nl, SDP(62), SDP(11), mw - SDP(76), SDP(20), VQE_TEXT_LEFT);
        vqe_node_t *idl = vq_lab(card, apps[ai].id, SDP(11), P->ink3,
                                 VQE_TEXT_LEFT);
        vq_text_in(idl, SDP(62), SDP(30), mw - SDP(76), SDP(18), VQE_TEXT_LEFT);
        vq_line(card, SDP(14), hh - SDP(2), mw - SDP(28));
    }

    for(int i = 0; i < n; i++) {
        int ry = hh + pv + i * ih;
        int rx = SDP(6), rw = mw - 2 * rx;
        vqe_color_t ink = ents[i].danger ? P->danger : P->ink;
        vqe_color_t icol = ents[i].danger ? P->danger : P->ink2;
        vqe_node_t *row = vq_fill(card, rx, ry, rw, ih, card_bg, 0, SDP(14));
        vqe_node_set_tap(row, ctx_menu_item_tap, (void *)(intptr_t)ents[i].id);
        row->style_pressed.bg = ents[i].danger ? C(0xF06A5E) : P->card_hi;
        row->style_pressed.bg_opa = ents[i].danger ? 32 : 180;
        vq_icon(row, ents[i].icon, SDP(14), (ih - SDP(19)) / 2, SDP(19), icol);
        vqe_node_t *l = vq_lab(row, ents[i].label, SDP(15), ink, VQE_TEXT_LEFT);
        vq_text_in(l, SDP(44), 0, rw - SDP(56), ih, VQE_TEXT_LEFT);
    }
}

/* ---------- select-field dropdown (org.vqeafengine.menu look) ---------- */

int vq_sel_open_id;
static int vq_sel_ax, vq_sel_ay, vq_sel_aw, vq_sel_ah;

void vq_sel_close(void)
{
    if(vq_sel_open_id) {
        vq_sel_open_id = 0;
        shell_dirty = 1;
    }
}

void vq_sel_open_for(int id)
{
    int x = 0, y = 0, w = 0, h = 0;
    vq_sel_anchor(id, &x, &y, &w, &h);
    if(w <= 0 || h <= 0) return;
    vq_sel_ax = x; vq_sel_ay = y; vq_sel_aw = w; vq_sel_ah = h;
    vq_sel_open_id = id;
    shell_dirty = 1;
}

static void sel_opt_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int idx = (int)(intptr_t)u;
    int id = vq_sel_open_id;
    vq_sel_open_id = 0;
    vq_sel_choose(id, idx);
    shell_dirty = 1;
}

static void sel_dismiss_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    vq_sel_open_id = 0;
    shell_dirty = 1;
}

static void sel_noop_tap(vqe_node_t *n, void *u) { (void)n; (void)u; }

static void sel_menu_rect(int n, int *ox, int *oy, int *ow, int *oh)
{
    int margin = SDP(12);
    int mw = vq_sel_aw;
    if(mw < SDP(180)) mw = SDP(180);
    if(mw > SW() - 2 * margin) mw = SW() - 2 * margin;
    int ih = SDP(46), pv = SDP(8);
    int mh = n * ih + 2 * pv;
    int x = vq_sel_ax + vq_sel_aw - mw;
    if(x < margin) x = margin;
    if(x > SW() - margin - mw) x = SW() - margin - mw;
    int top_lim = SDP(34), bot_lim = SH() - SDP(44);
    int y = vq_sel_ay + vq_sel_ah + SDP(4);
    if(y + mh > bot_lim) y = vq_sel_ay - mh - SDP(4);
    if(y < top_lim) y = top_lim;
    if(y + mh > bot_lim) mh = bot_lim - y;
    *ox = x; *oy = y; *ow = mw; *oh = mh;
}

static void sel_menu_draw(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    const char *labels[24];
    int cur = -1;
    int id = vq_sel_open_id;
    int n = vq_sel_fill(id, labels, &cur, 24);
    if(n <= 0) { vq_sel_open_id = 0; return; }
    int mx, my, mw, mh;
    sel_menu_rect(n, &mx, &my, &mw, &mh);
    int ih = SDP(46), pv = SDP(8);
    vqe_color_t card_bg = shell_theme_dark ? C(0x26262B) : P->card;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(), VQE_BLACK, 62, 0);
    vqe_node_set_tap(scrim, sel_dismiss_tap, NULL);

    vqe_node_t *card = vq_fill(scrim, mx, my, mw, mh, card_bg, 255, SDP(18));
    vqe_node_set_tap(card, sel_noop_tap, NULL);
    card->style.shadow_w = 22;
    card->style.shadow_dy = 8;

    for(int i = 0; i < n; i++) {
        int ry = pv + i * ih;
        if(ry + ih > mh) break;
        int rx = SDP(6), rw = mw - 2 * rx;
        int is_cur = i == cur;
        vqe_node_t *row = vq_fill(card, rx, ry, rw, ih, card_bg, 0, SDP(12));
        vqe_node_set_tap(row, sel_opt_tap, (void *)(intptr_t)i);
        row->style_pressed.bg = P->card_hi;
        row->style_pressed.bg_opa = 180;
        vqe_node_t *l = vq_lab(row, labels[i], SDP(15),
                               is_cur ? P->accent : P->ink, VQE_TEXT_LEFT);
        vq_text_in(l, SDP(14), 0, rw - SDP(46), ih, VQE_TEXT_LEFT);
        if(is_cur)
            vq_icon(row, 0xE5CA /* check */, rw - SDP(32),
                    (ih - SDP(18)) / 2, SDP(18), P->accent);
    }
}

/* ---------- "Chọn ngày" date picker dialog (qeaf_date_picker look) ---------- */

static int vq_dp_open, vq_dp_y, vq_dp_m, vq_dp_d;
static int vq_ye_open;
static char vq_ye_buf[8];
static int vq_ye_len;

int vq_datepick_active(void) { return vq_dp_open; }

void vq_datepick_close(void)
{
    if(vq_dp_open) {
        vq_dp_open = 0;
        shell_dirty = 1;
    }
}

void vq_datepick_show(void)
{
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    vq_dp_y = lt.tm_year + 1900;
    vq_dp_m = lt.tm_mon + 1;
    vq_dp_d = lt.tm_mday;
    vq_dp_open = 1;
#ifdef NOVA_SHELL_HOST
    if(getenv("SHELL_DP_YEAR")) {
        vq_ye_open = 1;
        vq_ye_len = 0;
        vq_ye_buf[0] = 0;
    }
#endif
    shell_dirty = 1;
}

static int dp_days_in_month(int y, int m)
{
    static const int dm[] = { 31, 28, 31, 30, 31, 30,
                              31, 31, 30, 31, 30, 31 };
    if(m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return dm[m - 1];
}

static int dp_weekday(int y, int m, int d)   /* 0 = Chủ nhật */
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if(m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static void dp_prev_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    if(--vq_dp_m < 1) { vq_dp_m = 12; vq_dp_y--; }
    shell_dirty = 1;
}

static void dp_next_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    if(++vq_dp_m > 12) { vq_dp_m = 1; vq_dp_y++; }
    shell_dirty = 1;
}

static void dp_day_tap(vqe_node_t *n, void *u)
{
    (void)n;
    vq_dp_d = (int)(intptr_t)u;
    shell_dirty = 1;
}

static void dp_cancel_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    vq_dp_open = 0;
    shell_dirty = 1;
}

static void dp_ok_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    int dim = dp_days_in_month(vq_dp_y, vq_dp_m);
    if(vq_dp_d > dim) vq_dp_d = dim;
    if(vq_dp_d < 1) vq_dp_d = 1;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    struct tm want;
    memset(&want, 0, sizeof(want));
    want.tm_year = vq_dp_y - 1900;
    want.tm_mon = vq_dp_m - 1;
    want.tm_mday = vq_dp_d;
    want.tm_hour = lt.tm_hour;
    want.tm_min = lt.tm_min;
    want.tm_sec = lt.tm_sec;
    want.tm_isdst = -1;
    time_t wt = mktime(&want);
    long long delta = (long long)wt - (long long)now;
    if(delta > 2147483000LL) delta = 2147483000LL;
    if(delta < -2147483000LL) delta = -2147483000LL;
    shell_clock_adjust((int)delta);
    {
        FILE *f = fopen("/opt/state/time_auto", "w");
        if(f) {
            fprintf(f, "0\n");
            fclose(f);
        }
    }
    vq_dp_open = 0;
    shell_toast("Đã đặt ngày %02d/%02d/%04d", vq_dp_d, vq_dp_m, vq_dp_y);
    shell_dirty = 1;
}

/* Pencil in the "Chọn ngày" header: type a 4-digit year to jump there. */
int vq_datepick_year_active(void) { return vq_ye_open; }

void vq_datepick_year_close(void)
{
    if(vq_ye_open) {
        vq_ye_open = 0;
        shell_dirty = 1;
    }
}

static void dp_edit_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    vq_ye_open = 1;
    vq_ye_len = 0;
    vq_ye_buf[0] = 0;
    shell_dirty = 1;
}

static void ye_digit_tap(vqe_node_t *n, void *u)
{
    (void)n;
    if(vq_ye_len < 4) {
        vq_ye_buf[vq_ye_len++] = (char)('0' + (int)(intptr_t)u);
        vq_ye_buf[vq_ye_len] = 0;
    }
    shell_dirty = 1;
}

static void ye_del_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    if(vq_ye_len > 0)
        vq_ye_buf[--vq_ye_len] = 0;
    shell_dirty = 1;
}

static void ye_cancel_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    vq_ye_open = 0;
    shell_dirty = 1;
}

static void ye_ok_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    int year = vq_ye_len > 0 ? atoi(vq_ye_buf) : 0;
    if(year < 1900 || year > 2200) {
        shell_toast("Năm phải trong khoảng 1900–2200");
        shell_dirty = 1;
        return;
    }
    vq_dp_y = year;
    int dim = dp_days_in_month(vq_dp_y, vq_dp_m);
    if(vq_dp_d > dim) vq_dp_d = dim;
    vq_ye_open = 0;
    shell_dirty = 1;
}

static void yearentry_draw(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    int cw = SW() - 2 * SDP(22);
    if(cw > SDP(340)) cw = SDP(340);
    int pad = SDP(16);
    int key_h = SDP(48), gap = SDP(8);
    int card_h = pad + SDP(20) + SDP(46) + SDP(12) + 4 * key_h + 3 * gap + pad;
    int cx = (SW() - cw) / 2, cy = (SH() - card_h) / 2;
    vqe_color_t card_bg = shell_theme_dark ? C(0x1E1E22) : P->card;
    vqe_color_t key_bg = shell_theme_dark ? C(0x2C2C31) : P->card_hi;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(), VQE_BLACK, 140, 0);
    vqe_node_set_tap(scrim, ye_cancel_tap, NULL);

    vqe_node_t *card = vq_fill(scrim, cx, cy, cw, card_h, card_bg, 255,
                               SDP(24));
    vqe_node_set_tap(card, sel_noop_tap, NULL);
    card->style.shadow_w = 24;
    card->style.shadow_dy = 10;

    int y = pad;
    vqe_node_t *title = vq_lab(card, "Chọn năm", SDP(13), P->ink2,
                               VQE_TEXT_LEFT);
    vq_text_in(title, pad, y, cw - 2 * pad - SDP(60), SDP(18), VQE_TEXT_LEFT);
    {
        vqe_node_t *hb = vq_nd(card);
        vq_box(hb, cw - pad - SDP(52), y - SDP(6), SDP(52), SDP(28));
        vqe_node_set_tap(hb, ye_cancel_tap, NULL);
        vqe_node_t *cl = vq_lab(card, "Huỷ", SDP(13), P->accent,
                                VQE_TEXT_RIGHT);
        vq_text_in(cl, cw - pad - SDP(52), y, SDP(52), SDP(18),
                   VQE_TEXT_RIGHT);
    }
    y += SDP(20);

    char disp[8];
    for(int i = 0; i < 4; i++)
        disp[i] = i < vq_ye_len ? vq_ye_buf[i] : '_';
    disp[4] = 0;
    vqe_node_t *dv = vq_lab(card, disp, SDP(30),
                            vq_ye_len ? P->ink : P->ink3, VQE_TEXT_CENTER);
    vq_text_in(dv, pad, y, cw - 2 * pad, SDP(46), VQE_TEXT_CENTER);
    y += SDP(46) + SDP(12);

    int kw = (cw - 2 * pad - 2 * gap) / 3;
    for(int r = 0; r < 4; r++) {
        for(int c = 0; c < 3; c++) {
            int kx = pad + c * (kw + gap);
            int ky = y + r * (key_h + gap);
            int idx = r * 3 + c;
            int digit = idx < 9 ? idx + 1 : (idx == 10 ? 0 : -1);
            int is_ok = idx == 11;
            vqe_node_t *k = vq_fill(card, kx, ky, kw, key_h,
                                    is_ok ? P->accent : key_bg, 255,
                                    SDP(14));
            if(idx == 9) {
                vqe_node_set_tap(k, ye_del_tap, NULL);
                vq_icon(k, shell_icon_cp("backspace"),
                        (kw - SDP(20)) / 2, (key_h - SDP(20)) / 2,
                        SDP(20), P->ink);
            } else if(is_ok) {
                vqe_node_set_tap(k, ye_ok_tap, NULL);
                vqe_node_t *kl = vq_lab(k, "OK", SDP(15), P->on_accent,
                                        VQE_TEXT_CENTER);
                vq_text_in(kl, 0, 0, kw, key_h, VQE_TEXT_CENTER);
            } else {
                vqe_node_set_tap(k, ye_digit_tap, (void *)(intptr_t)digit);
                char kb[4];
                snprintf(kb, sizeof(kb), "%d", digit);
                vqe_node_t *kl = vq_lab(k, kb, SDP(18), P->ink,
                                        VQE_TEXT_CENTER);
                vq_text_in(kl, 0, 0, kw, key_h, VQE_TEXT_CENTER);
            }
        }
    }
}

static void datepick_draw(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    if(vq_ye_open) {
        yearentry_draw(root);
        return;
    }
    int cw = SW() - 2 * SDP(22);
    if(cw > SDP(340)) cw = SDP(340);
    int pad = SDP(16);
    int cell_w = (cw - 2 * pad) / 7;
    int cell_h = SDP(40);
    int card_h = pad + SDP(20) + SDP(38) + SDP(30) + SDP(22) +
                 6 * cell_h + SDP(10) + SDP(40) + pad;
    int cx = (SW() - cw) / 2, cy = (SH() - card_h) / 2;
    vqe_color_t card_bg = shell_theme_dark ? C(0x1E1E22) : P->card;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(), VQE_BLACK, 140, 0);
    vqe_node_set_tap(scrim, dp_cancel_tap, NULL);

    vqe_node_t *card = vq_fill(scrim, cx, cy, cw, card_h, card_bg, 255,
                               SDP(24));
    vqe_node_set_tap(card, sel_noop_tap, NULL);
    card->style.shadow_w = 24;
    card->style.shadow_dy = 10;

    int y = pad;
    vqe_node_t *title = vq_lab(card, "Chọn ngày", SDP(13), P->ink2,
                               VQE_TEXT_LEFT);
    vq_text_in(title, pad, y, cw - 2 * pad, SDP(18), VQE_TEXT_LEFT);
    y += SDP(20);

    static const char *WD[] = { "CN", "T2", "T3", "T4", "T5", "T6", "T7" };
    char big[64];
    snprintf(big, sizeof(big), "%s, %02d/%02d/%04d",
             WD[dp_weekday(vq_dp_y, vq_dp_m, vq_dp_d)],
             vq_dp_d, vq_dp_m, vq_dp_y);
    vqe_node_t *bd = vq_lab(card, big, SDP(24), P->ink, VQE_TEXT_LEFT);
    vq_text_in(bd, pad, y, cw - 2 * pad - SDP(30), SDP(32), VQE_TEXT_LEFT);
    vq_icon(card, 0xE3C9 /* edit */, cw - pad - SDP(22), y + SDP(4), SDP(20),
            P->ink2);
    {
        vqe_node_t *hit = vq_nd(card);
        vq_box(hit, cw - pad - SDP(36), y - SDP(4), SDP(40), SDP(40));
        vqe_node_set_tap(hit, dp_edit_tap, NULL);
    }
    y += SDP(38);

    char mon[48];
    snprintf(mon, sizeof(mon), "Tháng %d, %d", vq_dp_m, vq_dp_y);
    vqe_node_t *mn = vq_lab(card, mon, SDP(15), P->ink, VQE_TEXT_CENTER);
    vq_text_in(mn, pad, y, cw - 2 * pad, SDP(26), VQE_TEXT_CENTER);
    vq_icon(card, 0xE5CB /* chevron_left */, pad, y + SDP(2), SDP(20), P->ink2);
    {
        vqe_node_t *hit = vq_nd(card);
        vq_box(hit, pad - SDP(6), y - SDP(4), SDP(34), SDP(34));
        vqe_node_set_tap(hit, dp_prev_tap, NULL);
    }
    vq_icon(card, 0xE5CC /* chevron_right */, cw - pad - SDP(20), y + SDP(2),
            SDP(20), P->ink2);
    {
        vqe_node_t *hit = vq_nd(card);
        vq_box(hit, cw - pad - SDP(28), y - SDP(4), SDP(34), SDP(34));
        vqe_node_set_tap(hit, dp_next_tap, NULL);
    }
    y += SDP(30);

    static const char *WKD[] = { "T2", "T3", "T4", "T5", "T6", "T7", "CN" };
    for(int c = 0; c < 7; c++) {
        vqe_node_t *wl = vq_lab(card, WKD[c], SDP(11), P->ink3,
                                VQE_TEXT_CENTER);
        vq_text_in(wl, pad + c * cell_w, y, cell_w, SDP(16), VQE_TEXT_CENTER);
    }
    y += SDP(22);

    int offset = (dp_weekday(vq_dp_y, vq_dp_m, 1) + 6) % 7;
    int dim = dp_days_in_month(vq_dp_y, vq_dp_m);
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    int ty = lt.tm_year + 1900, tm = lt.tm_mon + 1, td = lt.tm_mday;

    for(int i = 0; i < 42; i++) {
        int day = i - offset + 1;
        if(day < 1 || day > dim) continue;
        int c = i % 7, r = i / 7;
        int x0 = pad + c * cell_w;
        int y0 = y + r * cell_h;
        int dsz = SDP(32);
        int dx = x0 + (cell_w - dsz) / 2;
        int dy = y0 + (cell_h - dsz) / 2;
        int is_sel = day == vq_dp_d;
        if(is_sel)
            vq_fill(card, dx, dy, dsz, dsz, P->accent, 255, dsz / 2);
        char db[8];
        snprintf(db, sizeof(db), "%d", day);
        vqe_node_t *dl = vq_lab(card, db, SDP(14),
                                is_sel ? P->on_accent : P->ink,
                                VQE_TEXT_CENTER);
        vq_text_in(dl, dx, dy, dsz, dsz, VQE_TEXT_CENTER);
        if(!is_sel && day == td && vq_dp_m == tm && vq_dp_y == ty)
            vq_fill(card, dx + dsz / 2 - SDP(2), dy + dsz - SDP(2),
                    SDP(4), SDP(4), P->accent, 255, SDP(2));
        vqe_node_t *hit = vq_nd(card);
        vq_box(hit, x0, y0, cell_w, cell_h);
        vqe_node_set_tap(hit, dp_day_tap, (void *)(intptr_t)day);
    }
    y += 6 * cell_h + SDP(10);

    int bw = (cw - 2 * pad - SDP(10)) / 2, bh = SDP(40);
    vqe_node_t *bc = vq_fill(card, pad, y, bw, bh, P->accent_soft, 255,
                             bh / 2);
    vqe_node_set_tap(bc, dp_cancel_tap, NULL);
    vqe_node_t *bcl = vq_lab(bc, "Huỷ", SDP(14), P->ink, VQE_TEXT_CENTER);
    vq_text_in(bcl, 0, 0, bw, bh, VQE_TEXT_CENTER);

    vqe_node_t *bo = vq_fill(card, pad + bw + SDP(10), y, bw, bh, P->accent,
                             255, bh / 2);
    vqe_node_set_tap(bo, dp_ok_tap, NULL);
    vqe_node_t *bol = vq_lab(bo, "OK", SDP(14), P->on_accent, VQE_TEXT_CENTER);
    vq_text_in(bol, 0, 0, bw, bh, VQE_TEXT_CENTER);
}

/* ---------- "Chọn giờ" time picker dialog (qeaf_time_picker look) ---------- */

static int vq_tp_open, vq_tp_h, vq_tp_m, vq_tp_sel, vq_tp_wheel;

int vq_timepick_active(void) { return vq_tp_open; }

void vq_timepick_close(void)
{
    if(vq_tp_open) {
        vq_tp_open = 0;
        shell_dirty = 1;
    }
}

void vq_timepick_show(int hour, int minute, int sel)
{
    vq_tp_h = ((hour % 24) + 24) % 24;
    vq_tp_m = ((minute % 60) + 60) % 60;
    vq_tp_sel = sel ? 1 : 0;
    vq_tp_wheel = 0;
#ifdef NOVA_SHELL_HOST
    if(getenv("SHELL_TP_WHEEL"))
        vq_tp_wheel = 1;
#endif
    vq_tp_open = 1;
    shell_dirty = 1;
}

static void tp_field_tap(vqe_node_t *n, void *u)
{
    (void)n;
    vq_tp_sel = (int)(intptr_t)u;
    shell_dirty = 1;
}

static void tp_ampm_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int pm = (int)(intptr_t)u;
    vq_tp_h = (vq_tp_h % 12) + (pm ? 12 : 0);
    shell_dirty = 1;
}

static void tp_dial_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int v = (int)(intptr_t)u;
    if(vq_tp_sel == 0) {
        int pm = vq_tp_h >= 12;
        vq_tp_h = (v % 12) + (pm ? 12 : 0);
    } else {
        vq_tp_m = v;
    }
    shell_dirty = 1;
}

static void tp_wheel_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int v = (int)(intptr_t)u;
    if(v < 24)
        vq_tp_h = v;
    else
        vq_tp_m = v - 24;
    shell_dirty = 1;
}

static void tp_mode_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    vq_tp_wheel = !vq_tp_wheel;
    shell_dirty = 1;
}

static void tp_cancel_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    vq_tp_open = 0;
    shell_dirty = 1;
}

static void tp_ok_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    struct tm want;
    memset(&want, 0, sizeof(want));
    want.tm_year = lt.tm_year;
    want.tm_mon = lt.tm_mon;
    want.tm_mday = lt.tm_mday;
    want.tm_hour = vq_tp_h;
    want.tm_min = vq_tp_m;
    want.tm_sec = 0;
    want.tm_isdst = -1;
    time_t wt = mktime(&want);
    long long delta = (long long)wt - (long long)now;
    if(delta > 2147483000LL) delta = 2147483000LL;
    if(delta < -2147483000LL) delta = -2147483000LL;
    shell_clock_adjust((int)delta);
    FILE *f = fopen("/opt/state/time_auto", "w");
    if(f) {
        fprintf(f, "0\n");
        fclose(f);
    }
    vq_tp_open = 0;
    shell_toast("Đã đặt giờ %02d:%02d", vq_tp_h, vq_tp_m);
    shell_dirty = 1;
}

static void timepick_draw(vqe_node_t *root)
{
    static const int DX[12] = { 0, 50, 87, 100, 87, 50,
                                0, -50, -87, -100, -87, -50 };
    static const int DY[12] = { -100, -87, -50, 0, 50, 87,
                                100, 87, 50, 0, -50, -87 };
    const shell_pal_t *P = pal();
    int cw = SW() - 2 * SDP(22);
    if(cw > SDP(320)) cw = SDP(320);
    int pad = SDP(16);
    int field_h = SDP(46);
    int dial_r = SDP(84);
    int body_h = vq_tp_wheel ? 5 * SDP(34) : 2 * dial_r;
    int card_h = pad + SDP(26) + field_h + SDP(14) + body_h + SDP(14) +
                 SDP(40) + pad;
    int cx0 = (SW() - cw) / 2, cy0 = (SH() - card_h) / 2;
    vqe_color_t card_bg = shell_theme_dark ? C(0x1E1E22) : P->card;
    vqe_color_t box_off = shell_theme_dark ? C(0x2C2C31) : P->card_hi;
    vqe_color_t box_on = shell_theme_dark ? C(0x3A2F5C) : P->accent_soft;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(), VQE_BLACK, 140, 0);
    vqe_node_set_tap(scrim, tp_cancel_tap, NULL);

    vqe_node_t *card = vq_fill(scrim, cx0, cy0, cw, card_h, card_bg, 255,
                               SDP(24));
    vqe_node_set_tap(card, sel_noop_tap, NULL);
    card->style.shadow_w = 24;
    card->style.shadow_dy = 10;

    int y = pad;
    vqe_node_t *title = vq_lab(card, "Chọn giờ", SDP(13), P->ink2,
                               VQE_TEXT_LEFT);
    vq_text_in(title, pad, y, cw - 2 * pad - SDP(100), SDP(18), VQE_TEXT_LEFT);

    int tw = SDP(92), th = SDP(26);
    vqe_node_t *tb = vq_fill(card, cw - pad - tw, y - SDP(3), tw, th,
                             box_off, 255, th / 2);
    vqe_node_set_tap(tb, tp_mode_tap, NULL);
    vqe_node_t *tl = vq_lab(tb, vq_tp_wheel ? "Đồng hồ" : "Bàn phím", SDP(11),
                            P->ink, VQE_TEXT_CENTER);
    vq_text_in(tl, 0, 0, tw, th, VQE_TEXT_CENTER);
    y += SDP(26);

    int fw = SDP(62), gap = SDP(14), ampm_w = SDP(44);
    int group_w = fw * 2 + gap + SDP(8) + ampm_w;
    int gx = (cw - group_w) / 2;
    int h12 = vq_tp_h % 12;
    if(h12 == 0) h12 = 12;
    for(int i = 0; i < 2; i++) {
        int bx = gx + i * (fw + gap);
        int act = vq_tp_sel == i;
        vqe_node_t *box = vq_fill(card, bx, y, fw, field_h,
                                  act ? box_on : box_off, 255, SDP(12));
        vqe_node_set_tap(box, tp_field_tap, (void *)(intptr_t)i);
        char fb[8];
        snprintf(fb, sizeof(fb), "%02d", i == 0 ? h12 : vq_tp_m);
        vqe_node_t *fl = vq_lab(box, fb, SDP(22),
                                act ? P->accent : P->ink, VQE_TEXT_CENTER);
        vq_text_in(fl, 0, 0, fw, field_h, VQE_TEXT_CENTER);
    }
    {
        vqe_node_t *colon = vq_lab(card, ":", SDP(22), P->ink2,
                                   VQE_TEXT_CENTER);
        vq_text_in(colon, gx + fw, y, gap, field_h, VQE_TEXT_CENTER);
    }
    int pm = vq_tp_h >= 12;
    int pill_h = (field_h - SDP(4)) / 2;
    for(int i = 0; i < 2; i++) {
        int on = (i == 1) == pm;
        int py = y + i * (pill_h + SDP(4));
        vqe_node_t *p = vq_fill(card, gx + 2 * fw + gap + SDP(8), py, ampm_w,
                                pill_h, on ? P->accent : box_off, 255, SDP(8));
        vqe_node_set_tap(p, tp_ampm_tap, (void *)(intptr_t)i);
        vqe_node_t *pl = vq_lab(p, i ? "CH" : "SA", SDP(12),
                                on ? P->on_accent : P->ink2, VQE_TEXT_CENTER);
        vq_text_in(pl, 0, 0, ampm_w, pill_h, VQE_TEXT_CENTER);
    }
    y += field_h + SDP(14);

    if(!vq_tp_wheel) {
        int ccx = cw / 2, ccy = y + dial_r;
        vq_fill(card, ccx - dial_r, ccy - dial_r, 2 * dial_r, 2 * dial_r,
                box_off, 255, dial_r);
        int nr = dial_r - SDP(22);
        int nsz = SDP(34);
        int sel_i = vq_tp_sel == 0 ? (vq_tp_h % 12) : (vq_tp_m / 5);
        for(int i = 0; i < 12; i++) {
            int nx = ccx + DX[i] * nr / 100;
            int ny = ccy + DY[i] * nr / 100;
            int val = vq_tp_sel == 0 ? (i == 0 ? 12 : i) : i * 5;
            int is_sel = i == sel_i;
            if(is_sel)
                vq_fill(card, nx - nsz / 2, ny - nsz / 2, nsz, nsz,
                        P->accent, 255, nsz / 2);
            char nb[4];
            snprintf(nb, sizeof(nb), "%d", val);
            vqe_node_t *nl = vq_lab(card, nb, SDP(15),
                                    is_sel ? P->on_accent : P->ink,
                                    VQE_TEXT_CENTER);
            vq_text_in(nl, nx - nsz / 2, ny - nsz / 2, nsz, nsz,
                       VQE_TEXT_CENTER);
            vqe_node_t *hit = vq_nd(card);
            vq_box(hit, nx - nsz / 2, ny - nsz / 2, nsz, nsz);
            vqe_node_set_tap(hit, tp_dial_tap, (void *)(intptr_t)val);
        }
        for(int k = 1; k <= 3; k++) {
            int hx = ccx + DX[sel_i] * (k * (nr - nsz) / 4) / 100;
            int hy = ccy + DY[sel_i] * (k * (nr - nsz) / 4) / 100;
            vq_fill(card, hx - SDP(2), hy - SDP(2), SDP(4), SDP(4),
                    P->accent, 255, SDP(2));
        }
        vq_fill(card, ccx - SDP(4), ccy - SDP(4), SDP(8), SDP(8),
                P->accent, 255, SDP(4));
    } else {
        int col_w = (cw - 2 * pad - SDP(12)) / 2;
        int row_h = SDP(34);
        for(int c = 0; c < 2; c++) {
            int cx = pad + c * (col_w + SDP(12));
            int cur = c == 0 ? vq_tp_h : vq_tp_m;
            int mod = c == 0 ? 24 : 60;
            for(int i = 0; i < 5; i++) {
                int v = ((cur + i - 2) % mod + mod) % mod;
                int ry = y + i * row_h;
                int mid = i == 2;
                if(mid)
                    vq_fill(card, cx, ry, col_w, row_h, box_on, 255, SDP(10));
                char wb[8];
                snprintf(wb, sizeof(wb), "%02d", v);
                vqe_node_t *wl = vq_lab(card, wb, mid ? SDP(18) : SDP(15),
                                        mid ? P->accent :
                                        (i == 0 || i == 4 ? P->ink3 : P->ink2),
                                        VQE_TEXT_CENTER);
                vq_text_in(wl, cx, ry, col_w, row_h, VQE_TEXT_CENTER);
                vqe_node_t *hit = vq_nd(card);
                vq_box(hit, cx, ry, col_w, row_h);
                vqe_node_set_tap(hit, tp_wheel_tap,
                                 (void *)(intptr_t)(c == 0 ? v : v + 24));
            }
        }
    }
    y += body_h + SDP(14);

    int bw = (cw - 2 * pad - SDP(10)) / 2, bh = SDP(40);
    vqe_node_t *bc = vq_fill(card, pad, y, bw, bh, P->accent_soft, 255,
                             bh / 2);
    vqe_node_set_tap(bc, tp_cancel_tap, NULL);
    vqe_node_t *bcl = vq_lab(bc, "Huỷ", SDP(14), P->ink, VQE_TEXT_CENTER);
    vq_text_in(bcl, 0, 0, bw, bh, VQE_TEXT_CENTER);

    vqe_node_t *bo = vq_fill(card, pad + bw + SDP(10), y, bw, bh, P->accent,
                             255, bh / 2);
    vqe_node_set_tap(bo, tp_ok_tap, NULL);
    vqe_node_t *bol = vq_lab(bo, "OK", SDP(14), P->on_accent, VQE_TEXT_CENTER);
    vq_text_in(bol, 0, 0, bw, bh, VQE_TEXT_CENTER);
}

/* Added on top of the rebuilt sheet: context menu, dialog, USB sheet. */
static void clipmenu_draw(vqe_node_t *root);
void vq_shell_overlays(vqe_node_t *root)
{
    if(!root)
        return;
    if(vq_clipmenu_active()) {
        clipmenu_draw(root);
        return;
    }
    if(vq_clip_picker_active()) {
        vq_clip_picker_draw(root);
        return;
    }
    if(vq_usb_sheet_open || vq_usb_rsa_open) {
        if(vq_usb_sheet_open)
            usb_draw_sheet(root);
        else
            usb_draw_rsa(root);
        return;
    }
    if(vq_sel_open_id) {
        sel_menu_draw(root);
        return;
    }
    if(vq_tp_open) {
        timepick_draw(root);
        return;
    }
    if(vq_dp_open) {
        datepick_draw(root);
        return;
    }
    if(!vq_ctx_open && !vq_dlg)
        return;
    /* QEAF widgets are sized for a 390-unit reference design; the shell runs
     * its own chrome at 150%, but menus must match the panel. */
    qeaf_scale(SW() * 100 / 390);
    if(vq_dlg == 2) {
        uninstall_modal_draw(root);
    } else if(vq_dlg) {
        qeaf_dialog_t d = qeaf_dialog(root, vq_dlg_title, vq_dlg_msg);
        qeaf_dialog_action(&d, "Đóng", QEAF_VARIANT_PRIMARY, dlg_close, NULL);
    } else if(vq_ctx_open) {
        ctx_menu_draw(root);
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
    if(action >= A_KB_TOGGLE_BASE && action < A_KB_TOGGLE_BASE + 16) {
        vq_kb_settings_toggle(action - A_KB_TOGGLE_BASE);
        shell_dirty = 1;
        return;
    }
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
        vq_vault_lock_on_lock();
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
        } else if(vq_settings_search_active()) {
            vq_settings_search_end();
        } else if(vq_settings_sub)
            vq_settings_sub = vq_kb_settings_parent(vq_settings_sub);
        else {
            int to = vq_settings_from;
            if(to == S_SETTINGS || to == S_LOCK) to = S_HOME;
            shell_screen = to;
        }
        shell_dirty = 1;
        break;
    case A_APP_BACK:
        shell_screen = vq_appinfo_back_target();
        shell_dirty = 1;
        break;
    case A_APP_LAUNCH:
        if(vq_appinfo_ai >= 0 && vq_appinfo_ai < napps) {
            pending_launch = vq_appinfo_ai;
            shell_screen = S_HOME;
        }
        shell_dirty = 1;
        break;
    case A_APP_UNINSTALL:
        vq_uninstall_open(vq_appinfo_ai);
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
    case A_FACEID_SHIELD:
        if(!vq_faceid_enrolled() || !vq_lock_pin_set()) {
            shell_toast("Cần Face ID/vân tay và mật mã trước");
            break;
        }
        vq_shield_toggle();
        shell_dirty = 1;
        break;
    case A_SHIELD_TIMEOUT:
        vq_shield_timeout_cycle();
        shell_dirty = 1;
        break;
    case A_FP_ENROLL:
        vq_fingerprint_action_enroll();
        break;
    case A_FP_REMOVE:
        vq_fingerprint_action_remove();
        break;
    case A_FP_UNLOCK:
        vq_fingerprint_action_toggle_unlock();
        break;
    case A_VAULT_CREATE:
        vq_vault_action_create();
        break;
    case A_VAULT_LOCK:
        vq_vault_action_lock();
        break;
    case A_VAULT_DESTROY:
        vq_vault_action_destroy();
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
    case A_ACC_FONT:
        vq_font_cycle();
        break;
    case A_ACC_AUTOROT: {
        int v = 1;
        FILE *f = fopen("/opt/state/auto_rotate", "r");
        if(f) {
            int x = 0;
            if(fscanf(f, "%d", &x) == 1)
                v = x;
            fclose(f);
        }
        v = !v;
        f = fopen("/opt/state/auto_rotate", "w");
        if(f) {
            fprintf(f, "%d\n", v);
            fclose(f);
        }
        if(!v)
            shell_toast("Tự động xoay: tắt");
        else
            shell_toast("Tự động xoay: bật");
        shell_dirty = 1;
        break;
    }
    case A_DISPLAY_CUSTOM:
        vq_settings_sub = 17;
        shell_screen = S_SETTINGS;
        shell_dirty = 1;
        break;
    case A_KB_SETTINGS:
    case A_KB_THEME_PAGE:
    case A_KB_UPDATES_PAGE:
    case A_KB_RESET:
    case A_KB_ONEHAND_CYCLE:
        vq_kb_settings_action(action);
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
    case A_SEL_FONT_FAMILY: vq_sel_open_for(VQ_SEL_FONT_FAMILY); break;
    case A_SEL_FONT_SCALE: vq_sel_open_for(VQ_SEL_FONT_SCALE); break;
    case A_SEL_FONT_WEIGHT: vq_sel_open_for(VQ_SEL_FONT_WEIGHT); break;
    case A_SEL_ZOOM: vq_sel_open_for(VQ_SEL_ZOOM); break;
    case A_SEL_TZ: vq_sel_open_for(VQ_SEL_TZ); break;
    case A_DATE_PICK: vq_datepick_show(); break;
    case A_SET_SEARCH: vq_settings_search_begin(); break;
    case A_SET_SEARCH_CLOSE: vq_settings_search_end(); break;
    case A_TIME_PICK:
    case A_TIME_PICK_MIN: {
        time_t now = time(NULL);
        struct tm lt;
        localtime_r(&now, &lt);
        vq_timepick_show(lt.tm_hour, lt.tm_min, action == A_TIME_PICK_MIN);
        break;
    }
    case A_FONT_FAMILY: {
        int n = nv_font_family_count();
        int i = n > 0 ? (nv_font_family_index() + 1) % n : 0;
        nv_font_family_set(i);
        shell_toast("Phông chữ: %s", nv_font_family_label(i));
        shell_dirty = 1;
        break;
    }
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
        shell_run_bg("bluetoothctl --timeout 6 scan on >/tmp/btscan.log 2>&1");
        shell_toast("Đang quét thiết bị Bluetooth");
        shell_dirty = 1;
        break;
    case A_BT_NAME:
        vq_bt_name_begin();
        break;
    case A_BT_NAME_OK:
        vq_bt_name_commit();
        break;
    case A_BT_NAME_CANCEL:
        vq_bt_name_end();
        break;
    case A_BT_DISC:
        vq_bt_discoverable_toggle();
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
        const char *badge = kind == NV_CLIP_URI ? "LINK" :
                            kind == NV_CLIP_FILE ? "FILE" :
                            kind == NV_CLIP_IMAGE ? "IMAGE" : "TEXT";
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
           clip_apply && payload[0])
            clip_apply(payload);
    }
    clip_open = 0;
    clip_apply = NULL;
    shell_dirty = 1;
    return 1;
}

/* Long-press inside the clipboard history panel: delete one entry, or the
 * whole history when the header is held. */
int vq_clip_picker_long(int x, int y)
{
    if(!clip_open) return 0;
    int top, row_h;
    clip_panel_geo(&top, &row_h);
    int total = nv_clip_count();
    int margin = SDP(16), w = SW() - 2 * margin;
    if(x < margin || x >= margin + w || y < top || y >= SH() - SDP(24))
        return 1;
    if(y < top + SDP(48)) {
        if(total > 0) {
            nv_clip_clear();
            clip_offset = 0;
            shell_toast("Đã xoá toàn bộ clipboard");
            shell_dirty = 1;
        }
        return 1;
    }
    int row = (y - (top + SDP(48))) / row_h;
    int idx = (row >= 0 && row < VQ_CLIP_ROWS) ? clip_offset + row : -1;
    if(idx >= 0 && idx < total) {
        nv_clip_remove(idx);
        shell_toast("Đã xoá mục khỏi clipboard");
        shell_dirty = 1;
    }
    return 1;
}

/* ---------- long-press clipboard menu on text fields ---------- */

#define VQ_CM_MAX 4

static int cm_open, cm_x, cm_y;
static char cm_text[256];
static void (*cm_apply)(const char *);
static void (*cm_clear)(void);
static void (*cm_selall)(void);

int vq_clipmenu_active(void) { return cm_open; }

void vq_clipmenu_close(void)
{
    if(cm_open) {
        cm_open = 0;
        shell_dirty = 1;
    }
}

void vq_clipmenu_open(int x, int y, const char *text,
                      void (*apply)(const char *), void (*clear)(void),
                      void (*selall)(void))
{
    snprintf(cm_text, sizeof(cm_text), "%s", text ? text : "");
    cm_x = x;
    cm_y = y;
    cm_apply = apply;
    cm_clear = clear;
    cm_selall = selall;
    cm_open = 1;
    shell_dirty = 1;
}

static int cm_items(int *ids)
{
    int n = 0;
    char probe[8];
    if(cm_apply && nv_clip_latest_text(probe, sizeof(probe)))
        ids[n++] = 0;
    if(cm_text[0]) {
        ids[n++] = 1;
        if(cm_selall)
            ids[n++] = 3;
        if(cm_clear)
            ids[n++] = 2;
    }
    return n;
}

static void cm_items_geo(int n, int *ox, int *oy, int *ow, int *oh)
{
    int w = SDP(150), rh = SDP(44), pad = SDP(6);
    int h = n * rh + 2 * pad;
    int x = cm_x - w / 2;
    if(x < SDP(10)) x = SDP(10);
    if(x + w > SW() - SDP(10)) x = SW() - SDP(10) - w;
    int y = cm_y - h - SDP(10);
    if(y < SDP(40)) y = cm_y + SDP(18);
    if(y + h > SH() - SDP(20)) y = SH() - SDP(20) - h;
    *ox = x; *oy = y; *ow = w; *oh = h;
}

static void cm_dismiss_tap(vqe_node_t *n, void *u)
{
    (void)n; (void)u;
    vq_clipmenu_close();
}

static void cm_item_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int id = (int)(intptr_t)u;
    void (*apply)(const char *) = cm_apply;
    void (*clear)(void) = cm_clear;
    void (*selall)(void) = cm_selall;
    char text[sizeof(cm_text)];
    snprintf(text, sizeof(text), "%s", cm_text);
    cm_open = 0;
    if(id == 0) {
        static char buf[NV_CLIP_TEXT_MAX + 1];
        if(apply && nv_clip_latest_text(buf, sizeof(buf))) {
            apply(buf);
            shell_toast("Đã dán");
        }
    } else if(id == 1) {
        nv_clip_add_text(text);
        shell_toast("Đã sao chép");
    } else if(id == 2) {
        if(clear)
            clear();
        shell_toast("Đã xoá nội dung");
    } else if(id == 3) {
        if(selall)
            selall();
    }
    shell_dirty = 1;
}

static void clipmenu_draw(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    int ids[VQ_CM_MAX];
    int n = cm_items(ids);
    if(n <= 0) {
        cm_open = 0;
        return;
    }
    int x, y, w, h;
    cm_items_geo(n, &x, &y, &w, &h);
    int rh = SDP(44), pad = SDP(6);
    vqe_color_t bg = shell_theme_dark ? C(0x26262B) : P->card;

    vqe_node_t *scrim = vq_fill(root, 0, 0, SW(), SH(), VQE_BLACK, 70, 0);
    vqe_node_set_tap(scrim, cm_dismiss_tap, NULL);
    vqe_node_t *card = vq_fill(scrim, x, y, w, h, bg, 255, SDP(14));
    vqe_node_set_tap(card, sel_noop_tap, NULL);
    card->style.shadow_w = 20;
    card->style.shadow_dy = 8;

    for(int i = 0; i < n; i++) {
        const char *lab = ids[i] == 0 ? "Dán" :
                          ids[i] == 1 ? "Sao chép" :
                          ids[i] == 3 ? "Chọn tất cả" : "Xoá hết";
        vqe_node_t *row = vq_fill(card, SDP(4), pad + i * rh, w - SDP(8), rh,
                                  bg, 0, SDP(10));
        vqe_node_set_tap(row, cm_item_tap, (void *)(intptr_t)ids[i]);
        row->style_pressed.bg = P->card_hi;
        row->style_pressed.bg_opa = 180;
        vqe_node_t *l = vq_lab(row, lab, SDP(14),
                               ids[i] == 2 ? P->danger : P->ink,
                               VQE_TEXT_LEFT);
        vq_text_in(l, SDP(12), 0, w - SDP(32), rh, VQE_TEXT_LEFT);
    }
}

/* Per-key press ripple for the OS keyboard: the keys are plain fills without
 * a key-coloured surface node, so the generic vq_feedback_tap() cannot find
 * the key geometry. Feed the tapped key's box explicitly (same radius the
 * key is painted with). */
void vq_kb_key_feedback(const struct kb_geo *g, int page, int row, int idx,
                        int tap_x, int tap_y)
{
    if(!g || !g->key_h)
        return;
    int kx, ky, kw, kh;
    kb_key_box(g, page, row, idx, &kx, &ky, &kw, &kh);
    struct kb_palette kp;
    kb_theme_palette(kb_theme_current(), &kp);
    int rad = kb_expressive_enabled() ? g->key_h * 44 / 100 : SDP(6);
    if(tap_x < kx || tap_x >= kx + kw || tap_y < ky || tap_y >= ky + kh) {
        tap_x = kx + kw / 2;
        tap_y = ky + kh / 2;
    }
    vq_feedback_region(kx, ky, kw, kh, rad, kp.key, tap_x, tap_y,
                       vq_feedback_now_ms(), vq_shell_view_id());
}

/* ---------- shared OS keyboard ----------
 * One keyboard for the whole shell: key data and geometry come from
 * nova-kb.c (kb_rows/kb_key_box - the same source kb_hit() uses in the
 * launcher and the browser); only the painting is VQE nodes here. The
 * folder rename/PIN screens pass tap_fn = NULL and keep using the global
 * kb_hit() handler; the Wi-Fi sheet passes its tap handler instead. */
/* Five-icon toolbar aligned with nova-kb.c: menu grid (tool 0), wand (1),
 * symbols (3), clipboard (5), microphone (6).  Logical indices 5 and 6 keep
 * their meaning for every caller. */
static void vq_kb_toolbar_geo(const struct kb_geo *g, int cx[5], int *cy,
                              int *vis, int *br)
{
    int span = 20 * g->half - g->gap;
    int x0 = g->kbm;
    int oh = kb_pref_get("kb_onehand", 0);
    if(oh >= 1 && oh <= 2) {
        int narrow = (span + g->gap) * 76 / 100;
        x0 = oh == 1 ? g->kbm : g->kbm + (span + g->gap - narrow);
        span = narrow - g->gap;
    }
    static const int frac[5] = { 8, 25, 42, 59, 92 };
    for(int i = 0; i < 5; i++)
        cx[i] = x0 + span * frac[i] / 100;
    *cy = g->tool_y + g->tool_h / 2;
    *vis = 31;
    if(!kb_pref_get("kb_menu_key", 1)) *vis &= ~(1 << 0);
    if(!kb_pref_get("kb_ai_tools", 1)) *vis &= ~(1 << 1);
    if(!kb_pref_get("kb_voice_key", 1)) *vis &= ~(1 << 4);
    *br = SDP(14);
}

static void vq_kb_sunburst(vqe_node_t *root, int cx, int cy, int core_r,
                           vqe_color_t col)
{
    static const int cs16[16] = { 100, 92, 71, 38, 0, -38, -71, -92, -100, -92, -71, -38, 0, 38, 71, 92 };
    static const int sn16[16] = { 0, 38, 71, 92, 100, 92, 71, 38, 0, -38, -71, -92, -100, -92, -71, -38 };
    int pr = core_r * 3 / 8, ring = core_r * 4 / 5;
    for(int i = 0; i < 16; i++) {
        int px = cx + cs16[i] * ring / 100, py = cy + sn16[i] * ring / 100;
        vq_fill(root, px - pr, py - pr, pr * 2, pr * 2, col, 255, pr);
    }
    vq_fill(root, cx - core_r, cy - core_r, core_r * 2, core_r * 2, col, 255, core_r);
}

static int vq_kb_tool_slot_hit(const struct kb_geo *g, int x, int y)
{
    if(!g || g->tool_h <= 0 || y < g->tool_y || y >= g->tool_y + g->tool_h)
        return -1;
    int cx[5], cy, vis, br;
    vq_kb_toolbar_geo(g, cx, &cy, &vis, &br);
    for(int i = 0; i < 5; i++) {
        if(!(vis & (1 << i))) continue;
        int dx = x - cx[i];
        if(dx < 0) dx = -dx;
        if(dx <= SDP(21)) {
            static const int ids[5] = { 0, 1, 3, 5, 6 };
            return ids[i];
        }
    }
    return -1;
}

int vq_kb_tool_hit(const struct kb_geo *g, int x, int y)
{
    int t = vq_kb_tool_slot_hit(g, x, y);
    return (t == 5 || t == 6) ? t : -1;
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
    vq_kb_draw_geo_ex(root, g, page, shift, 0, tap_fn);
}

void vq_kb_draw_geo_ex(vqe_node_t *root, const struct kb_geo *g, int page,
                       int shift, int vi, void (*tap_fn)(vqe_node_t *, void *))
{
    struct kb_palette kp;
    kb_theme_palette(kb_theme_current(), &kp);
    int exp = kb_expressive_enabled();
    int hints = kb_hints_enabled();
    int rad = exp ? g->key_h * 44 / 100 : SDP(6);
    vq_fill(root, 0, g->y, SW(), SDP(48), C(kp.bg), 255, exp ? SDP(22) : 0);
    vq_fill(root, 0, g->y + SDP(24), SW(), g->h - SDP(24), C(kp.bg), 255, 0);

    if(g->tool_h > 0) {
        int cx[5], cy, vis, br;
        vq_kb_toolbar_geo(g, cx, &cy, &vis, &br);
        /* 0: app-grid on olive rounded-square badge. */
        if(vis & (1 << 0)) {
            vq_fill(root, cx[0] - br, cy - br, br * 2, br * 2, C(kp.olive_bg), 255, br * 2 / 3);
            vq_icon(root, 0xE5C3, cx[0] - br / 2, cy - br / 2, br, C(0xFFFFFF));
            if(tap_fn) {
                vqe_node_t *hit = vq_nd(root);
                vq_box(hit, cx[0] - SDP(20), g->tool_y, SDP(40), g->tool_h);
                vqe_node_set_tap(hit, tap_fn, (void *)(intptr_t)((15 << 4) | 0));
            }
        }
        /* 1: sparkle wand. */
        if(vis & (1 << 1)) {
            vq_icon(root, 0xE663, cx[1] - br / 2, cy - br / 2, br + SDP(2), C(kp.text));
            if(tap_fn) {
                vqe_node_t *hit = vq_nd(root);
                vq_box(hit, cx[1] - SDP(20), g->tool_y, SDP(40), g->tool_h);
                vqe_node_set_tap(hit, tap_fn, (void *)(intptr_t)((15 << 4) | 1));
            }
        }
        /* 2: smiley / symbols. */
        vq_icon(root, 0xE7F2, cx[2] - br / 2, cy - br / 2, br + SDP(2), C(kp.text));
        if(tap_fn) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, cx[2] - SDP(20), g->tool_y, SDP(40), g->tool_h);
            vqe_node_set_tap(hit, tap_fn, (void *)(intptr_t)((15 << 4) | 3));
        }
        /* 3: clipboard (logical tool 5). */
        vq_icon(root, 0xE14F, cx[3] - br / 2, cy - br / 2, br, C(kp.text));
        if(tap_fn) {
            vqe_node_t *hit = vq_nd(root);
            vq_box(hit, cx[3] - SDP(20), g->tool_y, SDP(40), g->tool_h);
            vqe_node_set_tap(hit, tap_fn, (void *)(intptr_t)((15 << 4) | 5));
        }
        /* 4: mic on olive sunburst (logical tool 6). */
        if(vis & (1 << 4)) {
            int vs = kb_voice_ui_state(NULL, 0);
            if(vs == KB_VOICE_LISTENING) {
                vq_kb_sunburst(root, cx[4], cy, br, C(0xD93025));
                vq_icon(root, shell_icon_cp("stop"), cx[4] - br / 2, cy - br / 2, br, C(0xFFFFFF));
            } else if(vs == KB_VOICE_TRANSCRIBING) {
                vq_kb_sunburst(root, cx[4], cy, br, C(kp.olive_bg));
                vq_icon(root, 0xE1B8, cx[4] - br / 2, cy - br / 2, br, C(0xFFFFFF));
            } else {
                vq_kb_sunburst(root, cx[4], cy, br, C(kp.olive_bg));
                vq_icon(root, shell_icon_cp("mic"), cx[4] - br / 2, cy - br / 2, br, C(0xFFFFFF));
            }
            if(tap_fn) {
                vqe_node_t *hit = vq_nd(root);
                vq_box(hit, cx[4] - SDP(20), g->tool_y, SDP(40), g->tool_h);
                vqe_node_set_tap(hit, tap_fn, (void *)(intptr_t)((15 << 4) | 6));
            }
        }
    }
    for(int r = 0; r < 4; r++) {
        const struct kb_row *row = &kb_rows(page)[r];
        for(int i = 0; i < row->n; i++) {
            const struct kb_key *k = &row->keys[i];
            int x, y, w, h;
            kb_key_box(g, page, r, i, &x, &y, &w, &h);
            vqe_color_t bg = C(kp.key);
            if(k->code == K_PAGE || k->code == K_SHIFT || k->code == K_BACK ||
               (k->code == K_CHAR && r == 3 && k->label[0] == '.'))
                bg = C(kp.special);
            if((k->code == K_SHIFT && shift) ||
               (k->code == K_PAGE && page) || (k->code == K_LANG && vi))
                bg = C(kp.active);
            vq_fill(root, x, y, w, h, bg, 255, rad);
            int isz = h * 44 / 100;
            if(k->code == K_BACK) {
                vq_icon(root, shell_icon_cp("backspace"),
                        x + (w - isz) / 2, y + (h - isz) / 2, isz, C(kp.text));
            } else if(k->code == K_SHIFT) {
                vq_icon(root, shell_icon_cp("shift"),
                        x + (w - isz) / 2, y + (h - isz) / 2, isz, C(kp.text));
            } else if(k->code == K_ENTER) {
                vq_icon(root, 0xE8B6, x + (w - isz) / 2, y + (h - isz) / 2, isz, C(kp.text));
            } else if(k->code == K_SPACE) {
                const char *lbl = vi ? "Tiếng Việt" : "English";
                vqe_node_t *l = vq_lab(root, lbl, SDP(13), C(kp.sub), VQE_TEXT_CENTER);
                vq_text_in(l, x, y, w, h, VQE_TEXT_CENTER);
            } else if(k->code == K_EMOJI) {
                vq_icon(root, 0xEA22, x + (w - isz) / 2, y + (h - isz) / 2, isz, C(kp.text));
            } else if(k->code == K_CHAR && k->label[0] == '.' && k->label[1] == 0) {
                int dr = h / 16;
                if(dr < 3) dr = 3;
                vq_fill(root, x + w / 2 - dr, y + h / 2 - dr, dr * 2, dr * 2,
                        C(kp.text), 255, dr);
            } else if(k->code == K_CHAR || k->code == K_PAGE || k->code == K_LANG) {
                char t[16];
                if(k->code == K_LANG)
                    snprintf(t, sizeof(t), "%s", vi ? "VI" : "EN");
                else
                    snprintf(t, sizeof(t), "%s", k->label);
                if(shift && k->code == K_CHAR && t[0] >= 'a' && t[0] <= 'z')
                    t[0] = (char)(t[0] - 32);
                int has_sup = (k->code == K_CHAR) && k->shift && k->shift[0] && hints;
                if(t[0] == ',' && t[1] == 0) {
                    vqe_node_t *l = vq_lab(root, t, SDP(22), C(kp.text), VQE_TEXT_CENTER);
                    vq_text_in(l, x, y - h * 12 / 100, w, h, VQE_TEXT_CENTER);
                } else if(has_sup) {
                    vqe_node_t *l = vq_lab(root, t, SDP(20), C(kp.text), VQE_TEXT_CENTER);
                    vq_text_in(l, x, y + h * 20 / 100, w, h * 76 / 100, VQE_TEXT_CENTER);
                    vqe_node_t *s = vq_lab(root, k->shift, SDP(11), C(kp.sub), VQE_TEXT_CENTER);
                    vq_text_in(s, x, y + h * 2 / 100, w, h * 34 / 100, VQE_TEXT_CENTER);
                } else {
                    int fs = k->code == K_CHAR ? 22 : (strlen(t) >= 4 ? 15 : 18);
                    vqe_node_t *l = vq_lab(root, t, SDP(fs), C(kp.text), VQE_TEXT_CENTER);
                    vq_text_in(l, x, y, w, h, VQE_TEXT_CENTER);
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
    vq_vault_lock_on_lock();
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

    vqe_node_t *hint =     vq_lab(root,
        "Recovery/Fastboot khởi động lại vào recovery.",
        SDP(12), P->ink3, VQE_TEXT_CENTER);
    if(hint) vq_text_in(hint, x, y + 5 * bh + SDP(48), bw, SDP(18),
                        VQE_TEXT_CENTER);

    vq_toast(root);
    return root;
}

#ifdef NOVA_SHELL_HOST
static vqe_node_t *host_find_text(vqe_node_t *n, const char *txt)
{
    if(!n) return NULL;
    if(n->text[0] && !strcmp(n->text, txt)) return n;
    for(vqe_node_t *c = n->first; c; c = c->next) {
        vqe_node_t *r = host_find_text(c, txt);
        if(r) return r;
    }
    return NULL;
}

void vq_uninstall_host_preview(void)
{
    if(getenv("SHELL_LIGHT")) shell_theme_dark = 0;
    shell_screen = S_HOME;
    int ai = -1;
    for(int i = 0; i < napps; i++) {
        if(!strcmp(apps[i].exec, "@builtin")) continue;
        if(!uninstall_app_blocked(i)) { ai = i; break; }
    }
    if(ai < 0 && napps < MAX_APPS) {
        memset(&apps[napps], 0, sizeof(apps[0]));
        snprintf(apps[napps].id, sizeof(apps[0].id), "chatnova");
        snprintf(apps[napps].name, sizeof(apps[0].name), "Nhắn tin Nova");
        snprintf(apps[napps].exec, sizeof(apps[0].exec), "/tmp/chatnova/run");
        ai = napps++;
    }
    if(ai >= 0) vq_uninstall_open(ai);
}

static void host_mkdir(const char *p)
{
    mkdir(p, 0755);
}

static void host_write_file(const char *path, const char *txt)
{
    FILE *f = fopen(path, "w");
    if(f) { fputs(txt, f); fclose(f); }
}

int vq_uninstall_host_test(void)
{
    int pass = 0, fail = 0;
#define UN_CHECK(c) do { \
    if(c) { pass++; } \
    else { fail++; fprintf(stderr, "UN_CHECK fail line %d: %s\n", __LINE__, #c); } \
} while(0)

    char root[128];
    snprintf(root, sizeof(root), "/tmp/nova-uninstall-test-%d", (int)getpid());
    char sdir[180], adir[180], fdir[200], pdir[200], path[300];
    snprintf(sdir, sizeof(sdir), "%s/state", root);
    snprintf(adir, sizeof(adir), "%s/apps", root);
    snprintf(fdir, sizeof(fdir), "%s/folders", sdir);
    snprintf(pdir, sizeof(pdir), "%s/preload", sdir);
    host_mkdir(root);
    host_mkdir(sdir);
    host_mkdir(adir);
    host_mkdir(fdir);
    host_mkdir(pdir);
    snprintf(path, sizeof(path), "%s/demo_pkg", adir);
    host_mkdir(path);
    snprintf(path, sizeof(path), "%s/keep_pkg", adir);
    host_mkdir(path);
    snprintf(path, sizeof(path), "%s/demo2_pkg", adir);
    host_mkdir(path);

    snprintf(path, sizeof(path), "%s/f1.list", fdir);
    host_write_file(path, "demo_pkg\nother_pkg\n");
    snprintf(path, sizeof(path), "%s/f2.list", fdir);
    host_write_file(path, "demo_pkg\n");
    snprintf(path, sizeof(path), "%s/f2.pin", fdir);
    host_write_file(path, "1234\n");
    snprintf(path, sizeof(path), "%s/home_layout", sdir);
    host_write_file(path,
        "0 0 0 demo_pkg\n"
        "0 0 1 other_pkg\n"
        "0 1 0 @folder:f1\n"
        "0 1 1 @folder:f2\n");
    snprintf(path, sizeof(path), "%s/home_order", sdir);
    host_write_file(path, "demo_pkg\nother_pkg\n");

    snprintf(path, sizeof(path), "%s/sys_pkg", pdir);
    host_write_file(path, "1\n");

    setenv("NOVA_STATE_DIR", sdir, 1);
    setenv("NOVA_APPS_DIR", adir, 1);

    int base_n = napps;
    int saved_screen = shell_screen;
    struct sapp saved[3];
    for(int i = 0; i < 3 && base_n + i < MAX_APPS; i++) {
        saved[i] = apps[base_n + i];
        memset(&apps[base_n + i], 0, sizeof(apps[0]));
    }
    const char *ids[3] = { "demo_pkg", "sys_pkg", "bad/id" };
    const char *names[3] = { "Demo App", "System App", "Bad App" };
    const char *execs[3] = { "/opt/apps/demo_pkg/run", "/opt/apps/sys_pkg/run",
                             "/opt/apps/bad/run" };
    for(int i = 0; i < 3; i++) {
        snprintf(apps[base_n + i].id, 32, "%s", ids[i]);
        snprintf(apps[base_n + i].name, 64, "%s", names[i]);
        snprintf(apps[base_n + i].exec, 192, "%s", execs[i]);
    }
    /* Reserve a 4th test slot for demo2_pkg by reusing one after checks. */
    napps = base_n + 3;
    int ai = base_n, sysai = base_n + 1, badai = base_n + 2;
    int bi = -1;
    for(int i = 0; i < napps; i++)
        if(!strcmp(apps[i].exec, "@builtin")) { bi = i; break; }

    vq_uninstall_open(sysai);
    UN_CHECK(!vq_dialog_active());
    vq_uninstall_open(badai);
    UN_CHECK(!vq_dialog_active());
    if(bi >= 0) vq_uninstall_open(bi);
    UN_CHECK(!vq_dialog_active());

    vq_uninstall_open(ai);
    UN_CHECK(vq_dialog_active());
    shell_rebuild();
    vqe_node_t *rootn = vq_root();
    if(rootn) vqe_layout(rootn, SW(), SH());
    vqe_node_t *edge = rootn ? vqe_node_hit(rootn, 2, 2) : NULL;
    UN_CHECK(edge && edge->on_tap == dlg_scrim_tap);
    if(edge && edge->on_tap) edge->on_tap(edge, edge->user);
    UN_CHECK(!vq_dialog_active());   /* tap outside card dismisses */

    vq_uninstall_open(ai);
    UN_CHECK(vq_dialog_dismiss() == 1 && !vq_dialog_active());
    UN_CHECK(vq_dialog_dismiss() == 0);

    /* Cancel button on the rendered modal closes without touching files. */
    vq_uninstall_open(ai);
    shell_rebuild();
    vqe_node_t *clab = host_find_text(vq_root(), "Huỷ");
    vqe_node_t *cbtn = clab ? clab->parent : NULL;
    UN_CHECK(cbtn && cbtn->on_tap != NULL);
    if(cbtn && cbtn->on_tap) cbtn->on_tap(cbtn, cbtn->user);
    UN_CHECK(!vq_dialog_active());
    snprintf(path, sizeof(path), "%s/demo_pkg", adir);
    UN_CHECK(access(path, F_OK) == 0);

    /* Confirm button runs async removal and cleans folders + home files. */
    vq_uninstall_open(ai);
    shell_rebuild();
    vqe_node_t *olab = host_find_text(vq_root(), "Gỡ cài đặt");
    vqe_node_t *obtn = olab ? olab->parent : NULL;
    UN_CHECK(obtn && obtn->on_tap != NULL);
    if(obtn && obtn->on_tap) obtn->on_tap(obtn, obtn->user);
    UN_CHECK(un_busy == 1 && vq_dialog_active());
    UN_CHECK(vq_dialog_dismiss() == 1 && vq_dialog_active());
    shell_rebuild();
    UN_CHECK(host_find_text(vq_root(), "Đang gỡ…") != NULL);

    for(int i = 0; i < 150 && un_busy; i++) {
        vq_uninstall_tick();
        if(un_busy) usleep(20000);
    }
    UN_CHECK(un_busy == 0 && !vq_dialog_active());
    snprintf(path, sizeof(path), "%s/demo_pkg", adir);
    UN_CHECK(access(path, F_OK) != 0);
    snprintf(path, sizeof(path), "%s/keep_pkg", adir);
    UN_CHECK(access(path, F_OK) == 0);

    snprintf(path, sizeof(path), "%s/f1.list", fdir);
    FILE *ff = fopen(path, "r");
    char body[512] = "";
    if(ff) { size_t n = fread(body, 1, sizeof(body) - 1, ff); body[n] = 0; fclose(ff); }
    UN_CHECK(strstr(body, "demo_pkg") == NULL);
    UN_CHECK(strstr(body, "other_pkg") != NULL);
    snprintf(path, sizeof(path), "%s/f2.list", fdir);
    UN_CHECK(access(path, F_OK) != 0);
    snprintf(path, sizeof(path), "%s/f2.pin", fdir);
    UN_CHECK(access(path, F_OK) != 0);

    snprintf(path, sizeof(path), "%s/home_layout", sdir);
    ff = fopen(path, "r");
    memset(body, 0, sizeof(body));
    if(ff) { size_t n = fread(body, 1, sizeof(body) - 1, ff); body[n] = 0; fclose(ff); }
    UN_CHECK(strstr(body, "demo_pkg") == NULL);
    UN_CHECK(strstr(body, "@folder:f2") == NULL);
    UN_CHECK(strstr(body, "other_pkg") != NULL);
    UN_CHECK(strstr(body, "@folder:f1") != NULL);

    snprintf(path, sizeof(path), "%s/home_order", sdir);
    ff = fopen(path, "r");
    memset(body, 0, sizeof(body));
    if(ff) { size_t n = fread(body, 1, sizeof(body) - 1, ff); body[n] = 0; fclose(ff); }
    UN_CHECK(strstr(body, "demo_pkg") == NULL);
    UN_CHECK(strstr(body, "other_pkg") != NULL);

    /* App Info entry point navigates back to Home once removal finishes. */
    snprintf(apps[ai].id, 32, "demo2_pkg");
    snprintf(apps[ai].exec, 192, "/opt/apps/demo2_pkg/run");
    shell_screen = S_APPINFO;
    vq_appinfo_ai = ai;
    vq_uninstall_open(ai);
    UN_CHECK(vq_dialog_active());
    dlg_uninstall(NULL);
    UN_CHECK(un_busy == 1);
    for(int i = 0; i < 150 && un_busy; i++) {
        vq_uninstall_tick();
        if(un_busy) usleep(20000);
    }
    snprintf(path, sizeof(path), "%s/demo2_pkg", adir);
    UN_CHECK(access(path, F_OK) != 0 && shell_screen == S_HOME);

    /* Busy flag cleared on child exit; closing outside isolated dirs works. */
    UN_CHECK(un_pid == -1 && !un_busy);
    napps = base_n;
    for(int i = 0; i < 3; i++) apps[base_n + i] = saved[i];
    napps = base_n;
    shell_screen = saved_screen;
    shell_dirty = 1;
    unsetenv("NOVA_STATE_DIR");
    unsetenv("NOVA_APPS_DIR");
    vq_dlg = 0;

    pid_t cp = fork();
    if(cp == 0) {
        execlp("rm", "rm", "-rf", "--", root, (char *)NULL);
        _exit(127);
    }
    if(cp > 0) waitpid(cp, NULL, 0);

    fprintf(stdout, "UNINSTALL_TEST: %d passed, %d failed\n", pass, fail);
#undef UN_CHECK
    return fail ? 1 : 0;
}

/* Pick an uninstallable, non-system app for menu/App Info previews. */
static int host_pick_user_app(void)
{
    for(int i = 0; i < napps; i++) {
        if(!uninstall_app_blocked(i)) return i;
    }
    return -1;
}

void vq_appctx_host_preview(const char *mode)
{
    if(getenv("SHELL_LIGHT")) shell_theme_dark = 0;
    int ai = host_pick_user_app();
    if(ai < 0 && napps < MAX_APPS) {
        memset(&apps[napps], 0, sizeof(apps[0]));
        snprintf(apps[napps].id, sizeof(apps[0].id), "chatnova");
        snprintf(apps[napps].name, sizeof(apps[0].name), "Nhắn tin Nova");
        snprintf(apps[napps].exec, sizeof(apps[0].exec), "/tmp/chatnova/run");
        ai = napps++;
    }
    vq_ctx_open = 0;
    vq_dlg = 0;
    shell_screen = S_HOME;
    if(ai < 0) return;

    if(!strcmp(mode, "appctx-menu-right")) {
        vq_ctx_open_at(ai, SW() - SDP(6), SH() * 56 / 100);
    } else if(!strcmp(mode, "appctx-menu-bottom")) {
        vq_ctx_open_at(ai, SW() / 2, SH() - SDP(48));
    } else if(!strcmp(mode, "appctx-modal")) {
        shell_screen = S_APPINFO;
        vq_appinfo_ai = ai;
        vq_uninstall_open(ai);
    } else {
        /* "app-info" */
        vq_appinfo_open(ai);
    }
}

static vqe_node_t *host_clickable_ancestor(vqe_node_t *n)
{
    while(n && !n->on_tap) n = n->parent;
    return n;
}

int vq_appctx_host_test(void)
{
    int pass = 0, fail = 0;
#define AC_CHECK(c) do { \
    if(c) { pass++; } \
    else { fail++; fprintf(stderr, "AC_CHECK fail line %d: %s\n", __LINE__, #c); } \
} while(0)

    int saved_screen = shell_screen, saved_dark = shell_theme_dark;
    int saved_ctx = vq_ctx_open, saved_dlg = vq_dlg, saved_napps = napps;
    int saved_ai = vq_appinfo_ai;

    /* Isolated app data dir for App Info metadata + permission manifest. */
    char root[128], adir[160], appdir[200], fpath[260];
    snprintf(root, sizeof(root), "/tmp/nova-appctx-test-%d", (int)getpid());
    snprintf(adir, sizeof(adir), "%s/apps", root);
    host_mkdir(root);
    host_mkdir(adir);
    setenv("NOVA_APPS_DIR", adir, 1);

    int ai = host_pick_user_app();
    if(ai < 0 && napps < MAX_APPS) {
        memset(&apps[napps], 0, sizeof(apps[0]));
        snprintf(apps[napps].id, sizeof(apps[0].id), "ctx_demo_pkg");
        snprintf(apps[napps].name, sizeof(apps[0].name), "Ứng dụng Demo");
        snprintf(apps[napps].exec, sizeof(apps[0].exec), "/tmp/ctx_demo/run");
        ai = napps++;
    }
    int sysai = -1;
    for(int i = 0; i < saved_napps; i++)
        if(!strcmp(apps[i].exec, "@builtin")) { sysai = i; break; }

    if(ai >= 0) {
        snprintf(appdir, sizeof(appdir), "%s/%s", adir, apps[ai].id);
        host_mkdir(appdir);
        snprintf(fpath, sizeof(fpath), "%s/app.conf", appdir);
        host_write_file(fpath, "VERSION=2.4.1\nSOURCE=Kho thử nghiệm\n");
        snprintf(fpath, sizeof(fpath), "%s/manifest.json", appdir);
        host_write_file(fpath,
            "{\"permissions\":[\"location.gps\",\"storage.read\",\"camera.flash\"]}");

        /* 1. Context menu near bottom-right edge stays fully on screen. */
        shell_screen = S_HOME;
        shell_theme_dark = 1;
        vq_ctx_open_at(ai, SW() - SDP(4), SH() - SDP(8));
        shell_rebuild();
        vqe_node_t *rt = vq_root();
        vqe_layout(rt, SW(), SH());
        int mx, my, mw, mh;
        vq_ctx_menu_rect_host(&mx, &my, &mw, &mh);
        AC_CHECK(vq_ctx_open == 1);
        AC_CHECK(mx >= 0 && my >= SDP(30));
        AC_CHECK(mx + mw <= SW() && my + mh <= SH() - SDP(30));
        AC_CHECK(mw < SW() * 85 / 100);

        vqe_node_t *u_lbl = host_find_text(rt, "Gỡ cài đặt");
        vqe_node_t *i_lbl = host_find_text(rt, "Thông tin");
        vqe_node_t *a_lbl = host_find_text(rt, "Sắp xếp màn hình");
        AC_CHECK(u_lbl && i_lbl && a_lbl);
        AC_CHECK(host_find_text(rt, apps[ai].name) != NULL); /* app header */

        vqe_node_t *u_row = host_clickable_ancestor(u_lbl);
        vqe_node_t *i_row = host_clickable_ancestor(i_lbl);
        AC_CHECK(u_row && i_row && u_row != i_row);
        AC_CHECK(i_row && i_row->x >= 0 && i_row->x + i_row->w <= SW() &&
                 i_row->y >= 0 && i_row->y + i_row->h <= SH());
        /* Each row contains a Material icon glyph label next to its text. */
        int icon_labels = 0;
        for(vqe_node_t *c = i_row ? i_row->first : NULL; c; c = c->next)
            if(c->text[0] && strcmp(c->text, i_lbl->text)) icon_labels++;
        AC_CHECK(icon_labels >= 1);

        /* 2. Scrim tap closes the menu cleanly. */
        vqe_node_t *sc = vqe_node_hit(rt, 4, SDP(8));
        AC_CHECK(sc && sc->on_tap == ctx_menu_dismiss_tap);
        if(sc && sc->on_tap) sc->on_tap(sc, sc->user);
        AC_CHECK(!vq_ctx_open);

        /* 3. Tapping "Thông tin" in the menu opens App Info for that app. */
        vq_ctx_open_at(ai, 120, 420);
        shell_rebuild();
        rt = vq_root();
        vqe_layout(rt, SW(), SH());
        i_lbl = host_find_text(rt, "Thông tin");
        vqe_node_t *ih = i_lbl ? vqe_node_hit(rt, i_lbl->x + i_lbl->w / 2,
                                              i_lbl->y + i_lbl->h / 2) : NULL;
        AC_CHECK(ih && ih->on_tap != NULL);
        if(ih && ih->on_tap) ih->on_tap(ih, ih->user);
        AC_CHECK(!vq_ctx_open && shell_screen == S_APPINFO &&
                 vq_appinfo_ai == ai);

        /* 4. App Info layout: Uninstall reachable near top, no placeholder
         * clutter, non-overlapping value columns and permission cards. */
        shell_rebuild();
        rt = vq_root();
        vqe_layout(rt, SW(), SH());
        vqe_node_t *uv_lbl = host_find_text(rt, "Gỡ cài đặt");
        AC_CHECK(uv_lbl != NULL);
        AC_CHECK(uv_lbl && uv_lbl->y > SDP(80) && uv_lbl->y < SH() * 45 / 100);
        AC_CHECK(!host_find_text(rt, "Chưa hỗ trợ"));

        vqe_node_t *src_l = host_find_text(rt, "Nguồn cài đặt");
        vqe_node_t *src_v = host_find_text(rt, "Kho thử nghiệm");
        AC_CHECK(src_l && src_v && src_l->x + src_l->w <= src_v->x);

        vqe_node_t *p1 = host_find_text(rt, "Vị trí");
        vqe_node_t *p2 = host_find_text(rt, "Lưu trữ");
        vqe_node_t *close_l = host_find_text(rt, "Đóng");
        AC_CHECK(p1 && p2 && close_l);
        AC_CHECK(p1 && p2 && p2->y > p1->y);
        AC_CHECK(close_l && p2 && close_l->y >= p2->y + SDP(40));

        /* Tapping the top "Gỡ cài đặt" pill opens the uninstall modal. */
        vqe_node_t *uhit = uv_lbl ? vqe_node_hit(rt,
            uv_lbl->x + uv_lbl->w / 2, uv_lbl->y + uv_lbl->h / 2) : NULL;
        AC_CHECK(uhit && uhit->on_tap != NULL);
        if(uhit && uhit->on_tap) uhit->on_tap(uhit, uhit->user);
        AC_CHECK(vq_dialog_active() && shell_screen == S_APPINFO);
        AC_CHECK(vq_dialog_dismiss() == 1 && !vq_dialog_active());

        /* 5. Menu "Gỡ cài đặt" item opens the modal and closes the menu. */
        shell_screen = S_HOME;
        vq_ctx_open_at(ai, SW() / 2, SH() / 2);
        shell_rebuild();
        rt = vq_root();
        vqe_layout(rt, SW(), SH());
        u_lbl = host_find_text(rt, "Gỡ cài đặt");
        uhit = u_lbl ? vqe_node_hit(rt, u_lbl->x + u_lbl->w / 2,
                                   u_lbl->y + u_lbl->h / 2) : NULL;
        AC_CHECK(uhit && uhit->on_tap != NULL);
        if(uhit && uhit->on_tap) uhit->on_tap(uhit, uhit->user);
        AC_CHECK(vq_dialog_active() && !vq_ctx_open);
        vq_dialog_dismiss();

        /* 6. Back from App Info returns to the screen it was opened from. */
        shell_screen = S_APPS;
        vq_appinfo_open(ai);
        AC_CHECK(shell_screen == S_APPINFO && vq_appinfo_back_target() == S_APPS);
        vq_action(NULL, (void *)(intptr_t)A_APP_BACK);
        AC_CHECK(shell_screen == S_APPS);
        shell_screen = S_HOME;
        vq_appinfo_open(ai);
        AC_CHECK(vq_appinfo_back_target() == S_HOME);

        /* System-app App Info offers no uninstall action. */
        if(sysai >= 0) {
            shell_screen = S_HOME;
            vq_appinfo_open(sysai);
            shell_rebuild();
            AC_CHECK(host_find_text(vq_root(), "Gỡ cài đặt") == NULL);

            /* System-app context menu hides Gỡ cài đặt too. */
            shell_screen = S_HOME;
            vq_ctx_open_at(sysai, 300, 500);
            shell_rebuild();
            AC_CHECK(vq_ctx_open &&
                     !host_find_text(vq_root(), "Gỡ cài đặt") &&
                     host_find_text(vq_root(), "Thông tin") != NULL);
            vq_ctx_open = 0;
        }
    }

    unsetenv("NOVA_APPS_DIR");
    napps = saved_napps;
    shell_screen = saved_screen;
    shell_theme_dark = saved_dark;
    vq_ctx_open = saved_ctx;
    vq_dlg = saved_dlg;
    vq_appinfo_ai = saved_ai;
    shell_dirty = 1;

    char rmroot[160];
    snprintf(rmroot, sizeof(rmroot), "%s", root);
    pid_t cp = fork();
    if(cp == 0) {
        execlp("rm", "rm", "-rf", "--", rmroot, (char *)NULL);
        _exit(127);
    }
    if(cp > 0) waitpid(cp, NULL, 0);

    fprintf(stdout, "APPCTX_TEST: %d passed, %d failed\n", pass, fail);
#undef AC_CHECK
    return fail ? 1 : 0;
}
#endif
