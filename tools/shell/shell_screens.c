#include "shell_internal.h"
#include "media/nova-media.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include "nova-status.h"

static vqe_display_t *g_disp;
static vqe_node_t *g_root;

static int bt_up(void);

void shell_attach(vqe_display_t *d) { g_disp = d; }

/* ---------- small builders ---------- */
static vqe_node_t *nd(vqe_node_t *p) { return vqe_node_new(p); }

static void box(vqe_node_t *n, int x, int y, int w, int h)
{
    vqe_node_set_pos(n, (int16_t)x, (int16_t)y);
    vqe_node_set_size(n, w, h);
}

static vqe_node_t *fill(vqe_node_t *p, int x, int y, int w, int h,
                        vqe_color_t c, uint8_t opa, int radius)
{
    vqe_node_t *n = nd(p);
    box(n, x, y, w, h);
    n->style.bg = c;
    n->style.bg_opa = opa;
    n->style.radius = (int16_t)radius;
    return n;
}

static vqe_node_t *gradient(vqe_node_t *p, int x, int y, int w, int h,
                            vqe_color_t a, vqe_color_t b)
{
    vqe_node_t *n = fill(p, x, y, w, h, a, 255, 0);
    n->style.bg2 = b;
    n->style.gradient = true;
    return n;
}

static vqe_node_t *lab(vqe_node_t *p, const char *text, int px,
                       vqe_color_t col, int align)
{
    vqe_node_t *n = vqe_label(p, text, shell_font(px), col);
    if(!n) return NULL;
    n->style.wrap = false;
    n->style.text_align = (vqe_text_align_t)align;
    return n;
}

static void text_in(vqe_node_t *n, int x, int y, int w, int h, int align)
{
    int lh = n->font ? vqe_font_line_height(n->font) : SDP(14);
    n->style.wrap = false;
    n->style.text_align = (vqe_text_align_t)align;
    vqe_node_set_pos(n, (int16_t)x, (int16_t)(y + (h - lh) / 2));
    vqe_node_set_size(n, w, lh);
}

/* Homo OS iOS metrics: reference canvas 390x844 (see homo/framework/ui). */
static int hw(int v) { return v * SW() / 390; }
static int hh(int v) { return v * SH() / 844; }

/* Draw one Material Icons glyph optically centred in a size x size box.
 * The em box is the box itself; the ink box of the glyph is measured so
 * every icon lands on the same optical centre (no baseline/advance skew). */
static vqe_node_t *icon_at(vqe_node_t *p, uint32_t cp, int x, int y,
                           int size, vqe_color_t tint)
{
    vqe_font_t *f = shell_icon_font(size);
    int xo = 0, yo = 0, gw = 0, gh = 0;
    if(!f || !vqe_font_glyph_box(f, cp, &xo, &yo, &gw, &gh))
        return NULL;

    char txt[8];
    txt[0] = (char)(0xE0 | ((cp >> 12) & 0x0F));
    txt[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    txt[2] = (char)(0x80 | (cp & 0x3F));
    txt[3] = 0;

    int penx = x + size / 2 - xo - gw / 2;
    int baseline = y + size / 2 - yo - gh / 2;

    vqe_node_t *n = vqe_label(p, txt, f, tint);
    if(!n) return NULL;
    n->style.wrap = false;
    n->style.text_align = VQE_TEXT_LEFT;
    box(n, penx, baseline - vqe_font_ascent(f), gw, gh);
    return n;
}

static void line(vqe_node_t *p, int x, int y, int w)
{
    fill(p, x, y, w, 1, pal()->line, 40, 0);
}

/* ---------- actions ---------- */
enum { A_THEME = 1, A_ROTATE, A_TORCH, A_LOCK, A_LEGACY, A_BRIGHT_CYCLE,
       A_INFO, A_CLEAR_RECENT, A_CLOSE_RECENT, A_HOME, A_WIFI, A_BT, A_ASSIST,
       A_HAPTIC, A_CPU, A_DEEP, A_POWER, A_VOLUME, A_BATINFO, A_CAMERA,
       A_MEDIA_PREV, A_MEDIA_TOGGLE, A_MEDIA_NEXT };

static void sm_cmd(const char *cmd);

static int power_armed;
static time_t power_armed_until;

static void app_tap(vqe_node_t *n, void *u)
{
    (void)n;
    shell_vibrate(10);
    pending_launch = (int)(intptr_t)u;
}

static void close_recent_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int i = (int)(intptr_t)u;
    if(i >= 0 && i < nrecent) {
        recent_remove(recent_ids[i]);
        shell_persist_recent();
    }
    shell_dirty = 1;
}

static void close_job_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int ai = (int)(intptr_t)u;
    if(ai >= 0) shell_job_close(apps[ai].id);
    shell_dirty = 1;
}

static void action_tap(vqe_node_t *n, void *u)
{
    (void)n;
    int a = (int)(intptr_t)u;
    shell_vibrate(12);

    switch(a) {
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
    case A_LEGACY:
        shell_quit = 1;
        break;
    case A_HOME:
        shell_screen = S_HOME;
        shell_dirty = 1;
        break;
    case A_BRIGHT_CYCLE: {
        int step = shell_bright < 900 ? 1600 : shell_bright < 2400 ? 3200 : 1100;
        shell_set_brightness(step);
        shell_dirty = 1;
        break;
    }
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
        pending_launch = app_find("assistant");
        shell_screen = S_HOME;
        shell_dirty = 1;
        break;
    case A_INFO:
        shell_toast("NovaLinux violet · VQE");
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
        shell_volume_step(10);
        shell_toast("Âm lượng %d%%", shell_volume);
        shell_dirty = 1;
        break;
    case A_BATINFO: {
        char v[32] = "", t[32] = "", h[32] = "", u[16] = "";
        long mv = 0, deci = 0;
        nv_read_str("/sys/class/power_supply/battery/voltage_now", v, sizeof(v));
        nv_read_str("/sys/class/power_supply/battery/temp", t, sizeof(t));
        nv_read_str("/sys/class/power_supply/battery/health", h, sizeof(h));
        nv_read_str("/sys/class/power_supply/usb/online", u, sizeof(u));
        mv = atol(v);
        deci = atol(t);
        shell_toast("%ld.%02ld V · %ld.%ld°C · %s · %s",
                    mv / 1000000, (mv / 10000) % 100,
                    deci / 10, deci % 10,
                    h[0] ? h : "?",
                    u[0] == '1' ? "đang cắm sạc" : "pin");
        shell_dirty = 1;
        break;
    }
    case A_MEDIA_PREV:
        sm_cmd("prev");
        shell_dirty = 1;
        break;
    case A_MEDIA_TOGGLE:
        sm_cmd("toggle");
        shell_dirty = 1;
        break;
    case A_MEDIA_NEXT:
        sm_cmd("next");
        shell_dirty = 1;
        break;
    default:
        break;
    }
}

static void tap_action(vqe_node_t *n, int action)
{
    vqe_node_set_tap(n, action_tap, (void *)(intptr_t)action);
}

/* ---------- media session card ---------- */
/* Reads the canonical snapshot the nova-media daemon writes for the active
 * session; commands go back through the daemon, which routes them to the
 * owning app. Without the daemon the legacy control file still applies. */
struct sm_now {
    char title[64], artist[64];
    int pos, dur, playing, valid;
};

static void sm_read(struct sm_now *m)
{
    memset(m, 0, sizeof(*m));
    FILE *f = fopen("/opt/state/media", "r");
    if(!f) return;
    char line[128];
    while(fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if(!eq) continue;
        *eq++ = 0;
        char *nl = strchr(eq, '\n');
        if(nl) *nl = 0;
        if(!strcmp(line, "TITLE"))
            snprintf(m->title, sizeof(m->title), "%s", eq);
        else if(!strcmp(line, "ARTIST"))
            snprintf(m->artist, sizeof(m->artist), "%s", eq);
        else if(!strcmp(line, "POS"))
            m->pos = atoi(eq);
        else if(!strcmp(line, "DUR"))
            m->dur = atoi(eq);
        else if(!strcmp(line, "STATE"))
            m->playing = !strcmp(eq, "play");
    }
    fclose(f);
    m->valid = m->title[0] != 0;
}

static void sm_cmd(const char *cmd)
{
    if(nv_media_send_cmd("active", cmd) == 0)
        return;
    FILE *f = fopen("/opt/state/media.ctl", "a");
    if(f) {
        fprintf(f, "%s\n", cmd);
        fclose(f);
    } else {
        shell_toast("Không có phiên media");
    }
}

static void sm_btn(vqe_node_t *p, int x, int y, int d, const char *icon,
                   int action, vqe_color_t bg, vqe_color_t fg)
{
    fill(p, x, y, d, d, bg, 255, d / 2);
    int is = d * 5 / 10;
    icon_at(p, shell_icon_cp(icon), x + (d - is) / 2, y + (d - is) / 2, is, fg);
    vqe_node_t *h = nd(p);
    box(h, x, y, d, d);
    h->style.radius = d / 2;
    tap_action(h, action);
}

static void media_card(vqe_node_t *root, int x, int y, int w, int h)
{
    const shell_pal_t *P = pal();
    struct sm_now m;
    sm_read(&m);

    fill(root, x, y, w, h, P->card_hi, 255, SDP(18));

    int pad = SDP(12);
    int art = h - 2 * pad;
    int ax = x + pad, ay = y + pad;
    fill(root, ax, ay, art, art, P->card, 255, SDP(12));
    int is = art * 4 / 10;
    icon_at(root, shell_icon_cp("music"), ax + (art - is) / 2,
            ay + (art - is) / 2, is, P->accent);

    int tx = ax + art + pad;
    int tw = x + w - pad - tx;
    char t[64], a[64];
    snprintf(t, sizeof(t), "%s", m.valid ? m.title : "Chưa có media");
    snprintf(a, sizeof(a), "%s", m.valid ? m.artist : "Mở ứng dụng nhạc");
    vqe_node_t *tl = lab(root, t, SDP(15), P->ink, VQE_TEXT_LEFT);
    text_in(tl, tx, y + pad, tw, SDP(22), VQE_TEXT_LEFT);
    vqe_node_t *al = lab(root, a, SDP(11), P->ink2, VQE_TEXT_LEFT);
    text_in(al, tx, y + pad + SDP(22), tw, SDP(18), VQE_TEXT_LEFT);

    int d = SDP(36), gap = SDP(8);
    int bx = x + w - pad - d;
    int by = y + h - pad - d;

    int bary = y + pad + SDP(48);
    int ttime = SDP(64);
    int barw = tw - ttime - SDP(8);
    int bmax = bx - 2 * (d + gap) - SDP(8) - tx;
    if(barw > bmax)
        barw = bmax;
    if(barw > SDP(40)) {
        fill(root, tx, bary, barw, SDP(4), P->line, 90, SDP(2));
        int fw = m.dur > 0 ? barw * (m.pos > m.dur ? m.dur : m.pos) / m.dur : 0;
        if(fw > 0)
            fill(root, tx, bary, fw, SDP(4), P->accent, 255, SDP(2));
    }
    char ts[40];
    snprintf(ts, sizeof(ts), "%d:%02d / %d:%02d", m.pos / 60, m.pos % 60,
             m.dur / 60, m.dur % 60);
    vqe_node_t *tml = lab(root, ts, SDP(10), P->ink3, VQE_TEXT_RIGHT);
    text_in(tml, x + pad, bary - SDP(6), w - 2 * pad, SDP(16), VQE_TEXT_RIGHT);

    sm_btn(root, bx, by, d, "next", A_MEDIA_NEXT, P->card, P->ink);
    sm_btn(root, bx - d - gap, by, d, m.playing ? "pause" : "play",
           A_MEDIA_TOGGLE, P->accent, P->on_accent);
    sm_btn(root, bx - 2 * (d + gap), by, d, "prev", A_MEDIA_PREV, P->card, P->ink);
}

/* ---------- wallpaper / status ---------- */
static vqe_node_t *base_screen(void)
{
    const shell_pal_t *P = pal();
    vqe_node_t *root = nd(NULL);
    if(!root) return NULL;

    vqe_node_set_pos(root, 0, 0);
    vqe_node_set_size(root, SW(), SH());
    root->style.bg = P->wall1;
    root->style.bg_opa = 255;

    int ww = 0, wh = 0;
    const uint32_t *wp = shell_wallpaper(&ww, &wh);
    if(wp) {
        /* shell_wallpaper() already bakes the theme tint and status shade,
         * and returns an opaque buffer at the screen size. Let the frame
         * clear cover the root so its flat fill is not painted twice. */
        vqe_node_t *img = vqe_image_rgba_opaque(root, wp, ww, wh, 1);
        if(img) {
            box(img, 0, 0, SW(), SH());
            root->style.bg_opa = 0;
            return root;
        }
    }

    int h1 = SH() * 58 / 100;
    gradient(root, 0, 0, SW(), h1, P->wall1, P->wall2);
    gradient(root, 0, h1, SW(), SH() - h1, P->wall2, P->wall3);
    return root;
}

/* ---------- status bar (mirrors nova-status.c geometry) ---------- */
static void battery_icon(vqe_node_t *root, int xr, int cy, int u,
                         vqe_color_t ink, vqe_color_t dim,
                         int cap, int charging)
{
    const shell_pal_t *P = pal();
    int bw = 25 * u, bh = 14 * u, tip = 2 * u;
    int x = xr - bw - tip, y = cy - bh / 2;
    vqe_color_t col = charging ? P->accent :
                      (cap >= 0 && cap <= 15 ? P->danger : ink);

    vqe_node_t *out = nd(root);
    box(out, x, y, bw, bh);
    out->style.border = dim;
    out->style.border_opa = 200;
    out->style.border_w = 2 * u;
    out->style.radius = bh / 2;

    fill(root, xr - tip, cy - 3 * u, tip, 6 * u, dim, 200, tip / 2);

    if(cap < 0) return;
    int pad = 4 * u;
    int fillw = (bw - 2 * pad) * (cap > 100 ? 100 : cap) / 100;
    if(cap > 0 && fillw < 2 * u) fillw = 2 * u;
    if(fillw > 0)
        fill(root, x + pad, y + pad, fillw, bh - 2 * pad, col, 230,
             (bh - 2 * pad) / 4);

    if(charging) {
        int bx = x + bw / 2, by = cy - 5 * u;
        fill(root, bx - u, by, 3 * u, 4 * u, C(0x0C1013), 255, 0);
        fill(root, bx - 2 * u, by + 4 * u, 3 * u, 4 * u, C(0x0C1013), 255, 0);
    }
}

static void wifi_glyph(vqe_node_t *root, int cx, int cy, int u, vqe_color_t col)
{
    int y = cy - 7 * u;
    fill(root, cx - 10 * u, y, 20 * u, 2 * u, col, 255, u);
    fill(root, cx - 7 * u, y + 4 * u, 14 * u, 2 * u, col, 255, u);
    fill(root, cx - 4 * u, y + 8 * u, 8 * u, 2 * u, col, 255, u);
    fill(root, cx - u, y + 12 * u, 2 * u, 2 * u, col, 255, u);
}

static void signal_bars(vqe_node_t *root, int xr, int cy, int u, int bars,
                        vqe_color_t col, vqe_color_t dim)
{
    for(int i = 0; i < 4; i++) {
        int h = (14 + 10 * i) * u / 3;
        int x = xr - (4 - i) * 5 * u;
        fill(root, x, cy + 8 * u - h, 3 * u, h, i < bars ? col : dim,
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
        vqe_node_t *op = lab(root, left, 14 * u, ink, VQE_TEXT_LEFT);
        text_in(op, 16 * u, 0, SW() / 2, h, VQE_TEXT_LEFT);
    } else {
        char t[16];
        shell_clock_str(t, sizeof(t));
        vqe_node_t *clk = lab(root, t, 16 * u, ink, VQE_TEXT_LEFT);
        text_in(clk, 16 * u, 0, 130 * u, h, VQE_TEXT_LEFT);
    }

    int ps = u > 1 ? u - 1 : 1;
    char pc[16];
    if(si.cap >= 0)
        snprintf(pc, sizeof(pc), "%d%%", si.cap > 100 ? 100 : si.cap);
    else
        snprintf(pc, sizeof(pc), "--");
    vqe_color_t bcol = si.cap >= 0 && si.cap <= 15 ? P->danger :
                       (si.cap >= 100 ? P->good : ink);
    vqe_node_t *pct = lab(root, pc, 16 * ps, bcol, VQE_TEXT_RIGHT);
    text_in(pct, xr - 25 * u - 7 * u - 90 * u, cy - 8 * ps, 90 * u, 16 * ps,
            VQE_TEXT_RIGHT);

    battery_icon(root, xr, cy, u, ink, dim, si.cap, si.charging);
    wifi_glyph(root, xr - 68 * u, cy, u, si.wifi ? P->accent : dim);
    signal_bars(root, xr - 84 * u, cy, u, si.bars, ink, dim);

    return h;
}

static int status_bar(vqe_node_t *root, int dark_ink)
{
    return status_bar_common(root, dark_ink, NULL);
}

/* Lock screens have no status clock: the carrier sits on the left, like the
 * Pixel reference, while the large clock starts below the strip. */
static int status_bar_lock(vqe_node_t *root)
{
    return status_bar_common(root, 1, "NovaLinux");
}

static void add_toast(vqe_node_t *root)
{
    const char *msg = shell_toast_msg();
    if(!msg) return;

    const shell_pal_t *P = pal();
    int w = SW() - SDP(120), h = SDP(46);
    vqe_node_t *pill = fill(root, SDP(60), SH() - SDP(150), w, h,
                            C(0x000000), 180, SDP(23));
    (void)pill;
    vqe_node_t *t = lab(root, msg, SDP(14), C(0xFFFFFF), VQE_TEXT_CENTER);
    text_in(t, SDP(60), SH() - SDP(150), w, h, VQE_TEXT_CENTER);
    (void)P;
}

/* ---------- lock screen ---------- */
/* Pixel-style: carrier in the status strip, a large left-aligned clock with
 * the date under it, and flashlight / camera shortcuts in the bottom corners. */
static vqe_node_t *build_lock(void)
{
    const shell_pal_t *P = pal();
    vqe_node_t *root = base_screen();
    if(!root) return NULL;

    status_bar_lock(root);

    int side = SW() < SH() ? SW() : SH();
    int u = side / 360;
    if(u < 1) u = 1;

    char t[16], d[64];
    shell_clock_str(t, sizeof(t));
    shell_date_str(d, sizeof(d));

    int top = nv_status_height() + 20 * u;
    vqe_node_t *clk = lab(root, t, 80 * u, P->ink, VQE_TEXT_LEFT);
    text_in(clk, 24 * u, top, SW() - 48 * u, 92 * u, VQE_TEXT_LEFT);

    vqe_node_t *date = lab(root, d, 15 * u, P->ink2, VQE_TEXT_LEFT);
    text_in(date, 24 * u, top + 92 * u, SW() - 48 * u, 22 * u, VQE_TEXT_LEFT);

    media_card(root, 24 * u, top + 130 * u, SW() - 48 * u, 104 * u);

    vqe_color_t chip = shell_theme_dark ? C(0x000000) : C(0xFFFFFF);
    int chip_opa = shell_theme_dark ? 90 : 150;
    int sz = 56 * u;
    int sy = SH() - 100 * u;
    int lx = 20 * u;
    int rx = SW() - 20 * u - sz;

    vqe_node_t *lb = fill(root, lx, sy, sz, sz, chip, chip_opa, sz / 2);
    (void)lb;
    icon_at(root, shell_icon_cp("flashlight"), lx + (sz - 28 * u) / 2,
            sy + (sz - 28 * u) / 2, 28 * u,
            torch_on() ? P->accent : P->ink);
    vqe_node_t *lh = nd(root);
    box(lh, lx, sy, sz, sz);
    lh->style.radius = sz / 2;
    tap_action(lh, A_TORCH);

    vqe_node_t *rb = fill(root, rx, sy, sz, sz, chip, chip_opa, sz / 2);
    (void)rb;
    icon_at(root, shell_icon_cp("camera"), rx + (sz - 28 * u) / 2,
            sy + (sz - 28 * u) / 2, 28 * u, P->ink);
    vqe_node_t *rh = nd(root);
    box(rh, rx, sy, sz, sz);
    rh->style.radius = sz / 2;
    tap_action(rh, A_CAMERA);

    vqe_node_t *hint = lab(root, "Vuốt lên để mở khóa", 13 * u, P->ink2,
                           VQE_TEXT_CENTER);
    text_in(hint, 0, SH() - 146 * u, SW(), 20 * u, VQE_TEXT_CENTER);

    int lbar_w = hw(134), lbar_h = hh(5);
    if(lbar_h < 3) lbar_h = 3;
    fill(root, SW() / 2 - lbar_w / 2, SH() - hh(8) - lbar_h, lbar_w, lbar_h,
         P->ink, 200, lbar_h / 2);

    add_toast(root);
    return root;
}

/* ---------- app grid ---------- */
static const unsigned TINTS[] = {
    0x3D6BD8, 0xC8553D, 0x2FA36B, 0x8158C8, 0xC4457F,
    0x2A8FA8, 0xB9821F, 0x49709A, 0x4C8DFF, 0x7A5BD6
};

/* Tile colour per app, following the Homo OS launcher palette. */
static unsigned tint_for_app(const char *name)
{
    static const struct { const char *key; unsigned rgb; } M[] = {
        { "phone", 0x1E8E3E }, { "message", 0x1A73E8 }, { "browser", 0x1A73E8 },
        { "chrome", 0xD93025 }, { "mail", 0xD93025 }, { "music", 0xD93025 },
        { "video", 0xC5221F }, { "record", 0xD93025 }, { "camera", 0x5F6368 },
        { "setting", 0x5F6368 }, { "about", 0x5F6368 }, { "photo", 0xE37400 },
        { "gallery", 0x1E8E3E }, { "weather", 0xE37400 }, { "note", 0xE37400 },
        { "radio", 0xE37400 }, { "map", 0x1E8E3E }, { "store", 0x1E8E3E },
        { "clock", 0x186AE0 }, { "calendar", 0x1A73E8 }, { "calc", 0x186AE0 },
        { "file", 0x186AE0 }, { "contact", 0x1A73E8 }, { "terminal", 0x202124 },
        { "assistant", 0x7A5BD6 }, { "wi", 0x2A8FA8 }, { "recent", 0x8158C8 },
        { "iot", 0x2A8FA8 }, { "usb", 0x2A8FA8 }, { "bluetooth", 0x1A73E8 },
        { "esp", 0x1E8E3E },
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

static vqe_node_t *app_cell(vqe_node_t *parent, int i, int x, int y,
                            int plate, int scale, int with_label)
{
    const shell_pal_t *P = pal();
    int pm = plate + SDP(8);

    vqe_node_t *cell = nd(parent);
    box(cell, x - SDP(8), y - SDP(8), pm, pm + (with_label ? SDP(44) : 0));

    vqe_node_t *bg = fill(parent, x, y, plate, plate,
                          C(tint_for_app(apps[i].name)),
                          shell_theme_dark ? 235 : 255,
                          plate * 22 / 100);
    (void)bg;
    icon_at(parent, shell_icon_cp_for_app(apps[i].name),
            x + (plate - 24 * scale) / 2, y + (plate - 24 * scale) / 2,
            24 * scale, C(0xFFFFFF));

    if(with_label) {
        int lpx = plate * 11 / 60;
        vqe_node_t *l = lab(parent, apps[i].name, lpx, P->ink,
                            VQE_TEXT_CENTER);
        char nm[48];
        snprintf(nm, sizeof(nm), "%s", apps[i].name);
        vqe_node_set_text(l, nm);
        text_in(l, x - hw(15), y + plate + plate * 4 / 60, plate + hw(30),
                lpx + SDP(6), VQE_TEXT_CENTER);
    }

    vqe_node_set_tap(cell, app_tap, (void *)(intptr_t)i);
    return cell;
}

/* ---------- home ---------- */
static vqe_node_t *build_home(void)
{
    const shell_pal_t *P = pal();
    vqe_node_t *root = base_screen();
    if(!root) return NULL;

    status_bar(root, !shell_theme_dark);

    /* iOS/Homo home metrics on the 390x844 reference. */
    int icon = hw(60);
    int gap = hw(32);
    int margin = (SW() - 4 * icon - 3 * gap) / 2;
    if(margin < 0) margin = 0;
    int pitch = hh(107);
    if(pitch < icon) pitch = icon;
    int first = hh(79);
    int dock_h = hh(82);
    int dock_top = SH() - hh(20) - dock_h;

    int rows = (dock_top - first) / pitch;
    if(rows < 1) rows = 1;
    int per_page = rows * 4;
    int pages = (napps + per_page - 1) / per_page;
    if(pages < 1) pages = 1;
    if(home_page >= pages) home_page = pages - 1;

    int start = home_page * per_page;
    for(int k = 0; k < per_page; k++) {
        int i = start + k;
        if(i >= napps) break;
        int col = k % 4, row = k / 4;
        int cx = margin + col * (icon + gap);
        int cy = first + row * pitch;
        app_cell(root, i, cx, cy, icon, 4, 1);
    }

    if(napps == 0) {
        vqe_node_t *empty = lab(root, "Chưa có ứng dụng nào trong /opt/apps",
                                hw(15), P->ink2, VQE_TEXT_CENTER);
        text_in(empty, 0, first, SW(), hw(24), VQE_TEXT_CENTER);
    }

    /* Page dots: equal iOS dots, centred above the dock. */
    int dot = hw(8);
    int dot_y = dock_top - hh(34);
    int total = pages * dot + (pages - 1) * dot;
    int dot_x = SW() / 2 - total / 2;
    for(int p = 0; p < pages && p < 8; p++) {
        fill(root, dot_x + p * dot * 2, dot_y, dot, dot,
             p == home_page ? P->ink : P->ink3, p == home_page ? 240 : 110,
             dot / 2);
    }

    /* Glass dock: same icon size as the grid, like iOS. */
    int dm = hw(8);
    vqe_node_t *dock = nd(root);
    box(dock, dm, dock_top, SW() - 2 * dm, dock_h);
    dock->style.bg = P->glass;
    dock->style.bg_opa = 95;
    dock->style.border = P->glass;
    dock->style.border_opa = 70;
    dock->style.border_w = 2;
    dock->style.radius = dock_h * 39 / 100;

    for(int s = 0; s < 4; s++) {
        int ai = dock_idx[s];
        if(ai < 0 || ai >= napps) continue;
        int cx = dm + (SW() - 2 * dm) * (2 * s + 1) / 8;
        int cy = dock_top + (dock_h - icon) / 2;
        fill(root, cx - icon / 2, cy, icon, icon,
             C(tint_for_app(apps[ai].name)),
             shell_theme_dark ? 235 : 255, icon * 22 / 100);
        icon_at(root, shell_icon_cp_for_app(apps[ai].name),
                cx - 48, cy + (icon - 96) / 2, 96, C(0xFFFFFF));
        vqe_node_t *cell = nd(root);
        box(cell, cx - icon / 2, cy, icon, icon);
        vqe_node_set_tap(cell, app_tap, (void *)(intptr_t)ai);
    }

    int bar_w = hw(134), bar_h = hh(5);
    if(bar_h < 3) bar_h = 3;
    fill(root, SW() / 2 - bar_w / 2, SH() - hh(8) - bar_h, bar_w, bar_h,
         P->ink, 200, bar_h / 2);

    add_toast(root);
    return root;
}

/* ---------- app drawer ---------- */
static vqe_node_t *build_apps(void)
{
    const shell_pal_t *P = pal();
    vqe_node_t *root = base_screen();
    if(!root) return NULL;

    status_bar(root, !shell_theme_dark);

    vqe_node_t *title = lab(root, "Ứng dụng", hw(22), P->ink, VQE_TEXT_LEFT);
    text_in(title, hw(20), hh(44), SW() - hw(40), hh(30), VQE_TEXT_LEFT);

    int plate = hw(60);
    int gap = hw(32);
    int margin = (SW() - 4 * plate - 3 * gap) / 2;
    if(margin < 0) margin = 0;
    int row_h = hh(107);
    int y0 = hh(115);
    int rows = (napps + 3) / 4;
    if(rows < 1) rows = 1;

    vqe_node_t *view = nd(root);
    box(view, 0, y0, SW(), SH() - y0 - hh(28));
    view->flags |= VQE_FLAG_SCROLL | VQE_FLAG_SCROLLBAR;
    vqe_node_set_flow(view, VQE_FLOW_COLUMN, VQE_ALIGN_START,
                      VQE_ALIGN_START, 0);
    vqe_node_set_pad(view, 0);
    apps_view = view;

    for(int r = 0; r < rows; r++) {
        vqe_node_t *row = nd(view);
        vqe_node_set_size(row, SW(), row_h);
        for(int c = 0; c < 4; c++) {
            int i = r * 4 + c;
            if(i >= napps) break;
            int cx = margin + c * (plate + gap);
            app_cell(row, i, cx, hh(12), plate, 4, 1);
        }
    }

    if(!napps) {
        vqe_node_t *empty = lab(root, "Chưa có ứng dụng nào", hw(15),
                                P->ink2, VQE_TEXT_CENTER);
        text_in(empty, 0, SH() / 2, SW(), hh(20), VQE_TEXT_CENTER);
    }

    int gbar_w = hw(134), gbar_h = hh(5);
    if(gbar_h < 3) gbar_h = 3;
    fill(root, SW() / 2 - gbar_w / 2, SH() - hh(8) - gbar_h, gbar_w, gbar_h,
         P->ink, 110, gbar_h / 2);

    add_toast(root);
    return root;
}

/* PART2 */
int bright_x, bright_y, bright_w, bright_h;
int wifi_tile_x, wifi_tile_y, wifi_tile_w, wifi_tile_h;
int bt_tile_x, bt_tile_y, bt_tile_w, bt_tile_h;
vqe_node_t *apps_view;

static int bt_up(void)
{
    return shell_bt_on() || access("/sys/class/net/bt-pan", F_OK) == 0;
}

/* ---------- control center ---------- */
static void quick_tile(vqe_node_t *p, int x, int y, const char *icon,
                       const char *label, int active, int action)
{
    const shell_pal_t *P = pal();
    int tile = SDP(56);
    int is = 4;
    int iw = is * 24;

    vqe_node_t *hit = nd(p);
    box(hit, x - SDP(8), y - SDP(8), tile + SDP(16),
        tile + SDP(16) + SDP(28));
    tap_action(hit, action);
    hit->style.radius = SDP(16);

    fill(p, x, y, tile, tile,
         active ? P->accent : P->card_hi, 255, tile / 2);
    icon_at(p, shell_icon_cp(icon), x + (tile - iw) / 2, y + (tile - iw) / 2,
            iw, active ? P->on_accent : P->ink);

    vqe_node_t *l = lab(p, label, SDP(12),
                        active ? P->ink : P->ink2, VQE_TEXT_CENTER);
    text_in(l, x - SDP(24), y + tile + SDP(6), tile + SDP(48), SDP(24),
            VQE_TEXT_CENTER);
}

static vqe_node_t *build_control(void)
{
    const shell_pal_t *P = pal();
    vqe_node_t *root = base_screen();
    if(!root) return NULL;

    int sheet_h = SH() * 62 / 100 + SDP(30);
    int sy = SH() - sheet_h;
    /* The sheet is opaque; dim only the wallpaper strip still visible. */
    fill(root, 0, 0, SW(), sy, C(0x000000), 150, 0);
    fill(root, 0, sy, SW(), sheet_h, P->sheet, 255, SDP(28));

    fill(root, SW() / 2 - SDP(40), sy + SDP(8), SDP(80), SDP(4),
         P->ink2, 120, SDP(2));

    vqe_node_t *title = lab(root, "Trung tâm điều khiển", SDP(19), P->ink,
                            VQE_TEXT_LEFT);
    text_in(title, SDP(24), sy + SDP(30), SW() - SDP(48), SDP(34),
            VQE_TEXT_LEFT);

    int tile = SDP(56);
    int gap = (SW() - SDP(48) - 4 * tile) / 3;
    int step = tile + gap;
    int cx0 = SDP(24) + tile / 2;
    int gy = sy + SDP(86);

    int wx = cx0 - tile / 2;
    int bx = cx0 + step - tile / 2;
    wifi_tile_x = wx - SDP(8);
    wifi_tile_y = gy - SDP(8);
    wifi_tile_w = tile + SDP(16);
    wifi_tile_h = tile + SDP(16) + SDP(28);
    bt_tile_x = bx - SDP(8);
    bt_tile_y = gy - SDP(8);
    bt_tile_w = wifi_tile_w;
    bt_tile_h = wifi_tile_h;

    quick_tile(root, wx, gy, "wifi", "Wi-Fi", shell_wifi_on() == 1, A_WIFI);
    quick_tile(root, bx, gy, "bluetooth", "Bluetooth", bt_up(), A_BT);
    quick_tile(root, cx0 + 2 * step - tile / 2, gy, "flashlight", "Đèn pin",
               torch_on(), A_TORCH);
    quick_tile(root, cx0 + 3 * step - tile / 2, gy, "rotate", "Xoay",
               0, A_ROTATE);

    int gy2 = gy + SDP(106);
    quick_tile(root, cx0 - tile / 2, gy2, "theme", "Giao diện",
               shell_theme_dark, A_THEME);
    quick_tile(root, cx0 + step - tile / 2, gy2, "lock", "Khóa",
               0, A_LOCK);
    quick_tile(root, cx0 + 2 * step - tile / 2, gy2, "assistant", "Trợ lý",
               0, A_ASSIST);
    quick_tile(root, cx0 + 3 * step - tile / 2, gy2, "power", "Nguồn",
               0, A_POWER);

    int by = sy + SDP(320);
    bright_x = SDP(88);
    bright_y = by;
    bright_w = SW() - SDP(160);
    bright_h = SDP(44);

    icon_at(root, shell_icon_cp("weather"), SDP(24), by + SDP(6), 48, P->ink2);

    vqe_node_t *track = fill(root, bright_x, by + SDP(16), bright_w,
                             SDP(12), P->card_hi, 255, SDP(6));
    (void)track;

    int lo = 40, hi = 4095;
    int pct = (shell_bright - lo) * 100 / (hi - lo);
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int fw = bright_w * pct / 100;
    if(fw < SDP(12)) fw = SDP(12);
    fill(root, bright_x, by + SDP(16), fw, SDP(12), P->accent, 255, SDP(6));
    fill(root, bright_x + fw - SDP(9), by + SDP(9), SDP(18), SDP(18),
         P->ink, 255, SDP(9));

    char pb[16];
    snprintf(pb, sizeof(pb), "%d%%", pct);
    vqe_node_t *pl = lab(root, pb, SDP(12), P->ink3, VQE_TEXT_RIGHT);
    text_in(pl, SW() - SDP(80), by, SDP(56), SDP(44), VQE_TEXT_RIGHT);

    media_card(root, SDP(24), by + SDP(64), SW() - SDP(48), SDP(108));

    vqe_node_t *hint = lab(root, "Vuốt xuống để đóng", SDP(12), P->ink3,
                           VQE_TEXT_CENTER);
    text_in(hint, 0, SH() - SDP(44), SW(), SDP(20), VQE_TEXT_CENTER);

    add_toast(root);
    return root;
}

/* ---------- recents ---------- */
static vqe_node_t *build_recents(void)
{
    const shell_pal_t *P = pal();
    vqe_node_t *root = base_screen();
    if(!root) return NULL;

    fill(root, 0, 0, SW(), SH(), C(0x000000), 170, 0);

    vqe_node_t *title = lab(root, "Gần đây", SDP(24), P->ink, VQE_TEXT_LEFT);
    text_in(title, SDP(24), SDP(40), SW() / 2, SDP(36), VQE_TEXT_LEFT);

    if(nrecent > 0) {
        vqe_node_t *clear = lab(root, "Xóa tất cả", SDP(13), P->ink2,
                                VQE_TEXT_RIGHT);
        text_in(clear, SW() / 2, SDP(40), SW() / 2 - SDP(24), SDP(36),
                VQE_TEXT_RIGHT);
        vqe_node_set_tap(clear, action_tap, (void *)(intptr_t)A_CLEAR_RECENT);
    }

    int y = SDP(110);
    int card_h = SDP(58);
    int card_w = SW() - SDP(48);

    if(nrecent == 0 && shell_njobs == 0) {
        vqe_node_t *empty = lab(root, "Chưa có ứng dụng nào được mở",
                                SDP(15), P->ink2, VQE_TEXT_CENTER);
        text_in(empty, 0, SH() / 2 - SDP(40), SW(), SDP(28),
                VQE_TEXT_CENTER);
    }

    /* running apps first: tapping resumes the stopped process */
    for(int j = 0; j < shell_njobs && y + card_h < SH() - SDP(60); j++) {
        int ai = app_find(shell_jobs[j].id);
        const char *name = ai >= 0 ? apps[ai].name : shell_jobs[j].id;
        uint32_t ic = ai >= 0 ? shell_icon_cp_for_app(name)
                              : shell_icon_cp("apps");

        fill(root, SDP(24), y, card_w, card_h, P->card, 240, SDP(18));

        int plate_x = SDP(38), plate_y = y + SDP(10), plate_sz = SDP(38);
        fill(root, plate_x, plate_y, plate_sz, plate_sz,
             C(tint_for_app(name)), 230, SDP(11));
        int isz = plate_sz * 5 / 8;
        icon_at(root, ic, plate_x + (plate_sz - isz) / 2,
                plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));

        vqe_node_t *nm = lab(root, name, SDP(15), P->ink, VQE_TEXT_LEFT);
        text_in(nm, SDP(88), y + SDP(6), card_w - SDP(180), SDP(26),
                VQE_TEXT_LEFT);
        vqe_node_t *sub = lab(root, "Đang chạy", SDP(11), P->good,
                              VQE_TEXT_LEFT);
        text_in(sub, SDP(88), y + SDP(30), card_w - SDP(180), SDP(20),
                VQE_TEXT_LEFT);

        if(ai >= 0) {
            vqe_node_t *hit = nd(root);
            box(hit, SDP(24), y, card_w - SDP(64), card_h);
            hit->style.radius = SDP(18);
            vqe_node_set_tap(hit, app_tap, (void *)(intptr_t)ai);
        }

        vqe_node_t *x = lab(root, "×", SDP(22), P->ink2, VQE_TEXT_CENTER);
        text_in(x, SW() - SDP(24) - SDP(56), y, SDP(40), card_h,
                VQE_TEXT_CENTER);
        vqe_node_set_tap(x, close_job_tap, (void *)(intptr_t)ai);

        y += card_h + SDP(14);
    }

    for(int k = 0; k < nrecent && y + card_h < SH() - SDP(60); k++) {
        if(shell_job_find(recent_ids[k]) >= 0) continue;

        int ai = app_find(recent_ids[k]);
        const char *name = ai >= 0 ? apps[ai].name : recent_ids[k];
        uint32_t ic = ai >= 0 ? shell_icon_cp_for_app(name)
                              : shell_icon_cp("apps");

        fill(root, SDP(24), y, card_w, card_h, P->card, 240, SDP(18));

        int plate_x = SDP(38), plate_y = y + SDP(10), plate_sz = SDP(38);
        fill(root, plate_x, plate_y, plate_sz, plate_sz,
             C(TINTS[k % 10]), 230, SDP(11));
        int isz = plate_sz * 5 / 8;
        icon_at(root, ic, plate_x + (plate_sz - isz) / 2,
                plate_y + (plate_sz - isz) / 2, isz, C(0xFFFFFF));

        vqe_node_t *nm = lab(root, name, SDP(15), P->ink, VQE_TEXT_LEFT);
        text_in(nm, SDP(88), y + SDP(6), card_w - SDP(180), SDP(26),
                VQE_TEXT_LEFT);
        vqe_node_t *sub = lab(root, ai >= 0 ? apps[ai].id : recent_ids[k],
                              SDP(11), P->ink3, VQE_TEXT_LEFT);
        text_in(sub, SDP(88), y + SDP(30), card_w - SDP(180), SDP(20),
                VQE_TEXT_LEFT);

        if(ai >= 0) {
            vqe_node_t *hit = nd(root);
            box(hit, SDP(24), y, card_w - SDP(64), card_h);
            hit->style.radius = SDP(18);
            vqe_node_set_tap(hit, app_tap, (void *)(intptr_t)ai);
        }

        vqe_node_t *x = lab(root, "×", SDP(22), P->ink2, VQE_TEXT_CENTER);
        text_in(x, SW() - SDP(24) - SDP(56), y, SDP(40), card_h,
                VQE_TEXT_CENTER);
        vqe_node_set_tap(x, close_recent_tap, (void *)(intptr_t)k);

        y += card_h + SDP(14);
    }

    vqe_node_t *hint = lab(root, "Nhấn để chuyển ứng dụng · × để đóng",
                           SDP(12), P->ink3, VQE_TEXT_CENTER);
    text_in(hint, 0, SH() - SDP(44), SW(), SDP(20), VQE_TEXT_CENTER);

    add_toast(root);
    return root;
}

/* ---------- settings ---------- */
static void section_label(vqe_node_t *p, int *y, const char *text)
{
    const shell_pal_t *P = pal();
    vqe_node_t *l = lab(p, text, SDP(12), P->ink3, VQE_TEXT_LEFT);
    text_in(l, SDP(36), *y, SW() - SDP(72), SDP(24), VQE_TEXT_LEFT);
    *y += SDP(24);
}

static int settings_row(vqe_node_t *card, int x, int y, int w, int h,
                        const char *label, const char *value,
                        int action, int sw, int sw_on, int last)
{
    const shell_pal_t *P = pal();
    int val_w = w - SDP(48) - (sw ? SDP(96) : 0);

    vqe_node_t *l = lab(card, label, SDP(15), P->ink, VQE_TEXT_LEFT);
    text_in(l, SDP(24), y, val_w, h, VQE_TEXT_LEFT);

    if(value && value[0]) {
        vqe_node_t *v = lab(card, value, SDP(13), P->ink2, VQE_TEXT_RIGHT);
        text_in(v, SDP(24), y, val_w, h, VQE_TEXT_RIGHT);
    }

    if(sw) {
        int pw = SDP(30), ph = SDP(18);
        int px = w - SDP(24) - pw;
        int py = y + (h - ph) / 2;
        fill(card, px, py, pw, ph, sw_on ? P->accent : P->card_hi, 255, ph / 2);
        int kw = ph - SDP(4);
        int kx = sw_on ? px + pw - kw - SDP(2) : px + SDP(2);
        fill(card, kx, py + SDP(2), kw, kw, C(0xFFFFFF), 255, kw / 2);
    }

    if(!last) line(card, SDP(24), y + h - 1, w - SDP(48));

    if(action) {
        vqe_node_t *hit = nd(card);
        box(hit, 0, y, w, h);
        tap_action(hit, action);
    }
    (void)x;
    return y + h;
}

static vqe_node_t *build_settings(void)
{
    const shell_pal_t *P = pal();
    vqe_node_t *root = nd(NULL);
    if(!root) return NULL;

    vqe_node_set_pos(root, 0, 0);
    vqe_node_set_size(root, SW(), SH());
    root->style.bg = P->sheet;
    root->style.bg_opa = 255;

    status_bar(root, 1);

    vqe_node_t *title = lab(root, "Cài đặt", SDP(26), P->ink, VQE_TEXT_LEFT);
    text_in(title, SDP(24), SDP(46), SW() / 2, SDP(40), VQE_TEXT_LEFT);

    vqe_node_t *done = lab(root, "Xong", SDP(15), P->accent, VQE_TEXT_RIGHT);
    text_in(done, SW() / 2, SDP(46), SW() / 2 - SDP(24), SDP(40),
            VQE_TEXT_RIGHT);
    vqe_node_set_tap(done, action_tap, (void *)(intptr_t)A_HOME);

    int cw = SW() - SDP(48);
    int rh = SDP(40);
    int y = SDP(104);

    section_label(root, &y, "Hiển thị");
    int ch = rh * 4;
    fill(root, SDP(24), y, cw, ch, P->card, 240, SDP(16));
    int ry = y;
    char rotv[16];
    snprintf(rotv, sizeof(rotv), "%d°", nv_rotation());
    settings_row(root, SDP(24), ry, cw, rh, "Chế độ tối", NULL,
                 A_THEME, 1, shell_theme_dark, 0);
    ry += rh;
    settings_row(root, SDP(24), ry, cw, rh, "Xoay màn hình", rotv,
                 A_ROTATE, 0, 0, 0);
    ry += rh;
    char bp[16];
    snprintf(bp, sizeof(bp), "%d%%",
             (shell_bright - 40) * 100 / (4095 - 40));
    settings_row(root, SDP(24), ry, cw, rh, "Độ sáng", bp,
                 A_BRIGHT_CYCLE, 0, 0, 0);
    ry += rh;
    char volv[16];
    snprintf(volv, sizeof(volv), "%d%%", shell_volume);
    settings_row(root, SDP(24), ry, cw, rh, "Âm lượng", volv,
                 A_VOLUME, 0, 0, 1);
    y += ch + SDP(10);

    section_label(root, &y, "Kết nối");
    ch = rh * 2;
    fill(root, SDP(24), y, cw, ch, P->card, 240, SDP(16));
    ry = y;
    settings_row(root, SDP(24), ry, cw, rh, "Wi-Fi",
                 shell_wifi_on() == 1 ? "Đang bật" : "Tắt", A_WIFI, 0, 0, 0);
    ry += rh;
    settings_row(root, SDP(24), ry, cw, rh, "Bluetooth",
                 bt_up() ? "Đang bật" : "Tắt", A_BT, 0, 0, 1);
    y += ch + SDP(10);

    section_label(root, &y, "Hệ thống");
    ch = rh * 3;
    fill(root, SDP(24), y, cw, ch, P->card, 240, SDP(16));
    ry = y;
    char bt[40];
    batt_text(bt, sizeof(bt));
    settings_row(root, SDP(24), ry, cw, rh, "Pin", bt, A_BATINFO, 0, 0, 0);
    ry += rh;
    settings_row(root, SDP(24), ry, cw, rh, "Phiên bản",
                 "NovaLinux violet", A_INFO, 0, 0, 0);
    ry += rh;
    settings_row(root, SDP(24), ry, cw, rh, "Cài đặt đầy đủ",
                 "Nova launcher ›", A_LEGACY, 0, 0, 1);
    y += ch + SDP(10);

    section_label(root, &y, "Hiệu năng");
    ch = rh * 3;
    fill(root, SDP(24), y, cw, ch, P->card, 240, SDP(16));
    ry = y;
    const char *cpu = shell_cpu_mode == 1 ? "Hiệu năng cao" :
                      shell_cpu_mode == 2 ? "Tiết kiệm pin" : "Cân bằng";
    settings_row(root, SDP(24), ry, cw, rh, "Chế độ CPU", cpu,
                 A_CPU, 0, 0, 0);
    ry += rh;
    settings_row(root, SDP(24), ry, cw, rh, "Phản hồi rung", NULL,
                 A_HAPTIC, 1, shell_haptics, 0);
    ry += rh;
    settings_row(root, SDP(24), ry, cw, rh, "Ngủ sâu", NULL,
                 A_DEEP, 1, shell_deepsleep, 1);

    if(shell_wifi_on() != 1 && !bt_up()) {
        vqe_node_t *note = lab(root, "Chạm để bật Wi-Fi hoặc Bluetooth",
                               SDP(11), P->ink3, VQE_TEXT_CENTER);
        text_in(note, 0, SH() - SDP(48), SW(), SDP(18), VQE_TEXT_CENTER);
    }

    add_toast(root);
    return root;
}

/* ---------- rebuild ---------- */
void shell_rebuild(void)
{
    if(g_root) {
        vqe_node_delete(g_root);
        g_root = NULL;
    }
    apps_view = NULL;

    switch(shell_screen) {
    case S_LOCK:     g_root = build_lock();     break;
    case S_HOME:     g_root = build_home();     break;
    case S_APPS:     g_root = build_apps();     break;
    case S_CONTROL:  g_root = build_control();  break;
    case S_RECENTS:  g_root = build_recents();  break;
    case S_SETTINGS: g_root = build_settings(); break;
    default:         g_root = build_home();     break;
    }

    if(g_disp && g_root) vqe_display_set_root(g_disp, g_root);
    shell_dirty = 0;
}
