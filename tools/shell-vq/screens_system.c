#include "shell_vq.h"
#include "screens.h"
#include "nova-kb.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static vqe_display_t *g_disp;
static vqe_node_t *g_root;
vqe_node_t *appinfo_view;

static void wallpaper_dim(vqe_node_t *root, int opa)
{
    int w = 0, h = 0;
    const uint32_t *px = vq_wall_cover(opa, &w, &h);
    if(px) {
        vqe_node_t *img = vqe_image_opaque(root, px, w, h);
        if(img) vq_box(img, 0, 0, SW(), SH());
    }
}

/* Wallpapers are decoded at one fixed size; scale-to-cover keeps their
 * aspect across rotations instead of skewing rows or squashing them. */
static void cov_fill(uint32_t *dst, int w, int h,
                     const uint32_t *src, int sw, int sh)
{
    float kx = (float)sw / (float)w;
    float ky = (float)sh / (float)h;
    float k = kx < ky ? kx : ky;
    int ox = (int)(((float)sw - (float)w * k) * 0.5f);
    int oy = (int)(((float)sh - (float)h * k) * 0.5f);
    for(int y = 0; y < h; y++) {
        int sy = oy + (int)((float)y * k);
        if(sy < 0) sy = 0;
        if(sy >= sh) sy = sh - 1;
        const uint32_t *row = src + (size_t)sy * (size_t)sw;
        uint32_t *d = dst + (size_t)y * (size_t)w;
        for(int x = 0; x < w; x++) {
            int sx = ox + (int)((float)x * k);
            if(sx < 0) sx = 0;
            if(sx >= sw) sx = sw - 1;
            d[x] = row[sx];
        }
    }
}

static uint32_t *cov_buf[2];
static int cov_w[2], cov_h[2], cov_opa[2];
static const uint32_t *cov_src[2];

const uint32_t *vq_wall_cover(int opa, int *ow, int *oh)
{
    int slot = opa ? 1 : 0;
    int ww = 0, wh = 0;
    const uint32_t *wp = opa ? shell_wallpaper_dim(opa, &ww, &wh)
                             : shell_wallpaper(&ww, &wh);
    if(!wp) return NULL;
    int w = SW(), h = SH();
    if(!cov_buf[slot] || cov_w[slot] != w || cov_h[slot] != h ||
       cov_src[slot] != wp || cov_opa[slot] != opa) {
        uint32_t *nb = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
        if(!nb) return NULL;
        cov_fill(nb, w, h, wp, ww, wh);
        free(cov_buf[slot]);
        cov_buf[slot] = nb;
        cov_w[slot] = w;
        cov_h[slot] = h;
        cov_src[slot] = wp;
        cov_opa[slot] = opa;
    }
    if(ow) *ow = w;
    if(oh) *oh = h;
    return cov_buf[slot];
}

/* ---------- theme ---------- */
void vq_apply_theme(void)
{
    const shell_pal_t *P = pal();

    qeaf_theme_t t = qeaf_theme_dark();
    t.dark = shell_theme_dark ? true : false;
    t.flat = false;
    t.canvas = P->wall1;
    t.surface = P->card;
    t.surface_hi = P->card_hi;
    t.surface_lo = P->glass;
    t.text = P->ink;
    t.muted = P->ink2;
    t.faint = P->ink3;
    t.border = P->line;
    t.accent = P->accent;
    t.on_accent = P->on_accent;
    t.positive = P->good;
    t.caution = P->accent_soft;
    t.negative = P->danger;
    t.on_negative = C(0xFFFFFF);
    t.radius = (int16_t)SDP(16);
    t.gap = (int16_t)SDP(12);
    t.border_w = 1;
    qeaf_theme_use(&t);

    vqg_skin_wear(shell_theme_dark ? "ember" : "aurora");
}

/* ---------- control center ---------- */
/* One UI-style sheet: violet glass cards over a blurred backdrop, pulled
 * down from the status bar. The panel sits inside a clipped viewport whose
 * height follows the reveal, so the sheet stays below the status bar and
 * grows top-down with the finger. A drag only resizes the viewport and
 * redraws; no node rebuild happens in the gesture path. */
#define CC_ACCENT 0x8A78D8
/* The sheet background is always the dark violet glass, in both themes, so
 * its labels use light ink instead of the palette's light-theme dark ink. */
#define CC_INK   C(0xFFFFFF)
#define CC_INK2  C(0xD9D2EE)
#define CC_INK3  C(0xAFA5CC)

static vqe_node_t *cc_view, *cc_panel;
static int cc_panel_top, cc_panel_h, cc_reveal_cur;

int vq_cc_height(void) { return cc_panel_h; }

/* True when a screen point lies on the visible part of the sheet. Taps and
 * long presses outside it must not reach the (clipped) child controls. */
int vq_cc_touchable(int x, int y)
{
    if(!cc_view || !cc_panel || cc_reveal_cur <= 0)
        return 0;
    return x >= 0 && x < SW() && y >= cc_panel_top &&
           y < cc_panel_top + cc_reveal_cur;
}

void vq_cc_set_reveal(int reveal)
{
    if(!cc_view || !cc_panel) return;
    if(reveal < 0) reveal = 0;
    if(reveal > cc_panel_h) reveal = cc_panel_h;
    cc_reveal_cur = reveal;
    vqe_node_set_size(cc_view, SW(), reveal);
}

static vqe_node_t *cc_card(vqe_node_t *p, int x, int y, int w, int h, int r,
                           int active)
{
    vqe_node_t *n = vq_fill(p, x, y, w, h,
                            active ? C(CC_ACCENT) : C(0xFFFFFF),
                            active ? 232 : 20, r);
    if(!active) {
        n->style.border = C(0xFFFFFF);
        n->style.border_opa = 26;
        n->style.border_w = 1;
    }
    return n;
}

static void cc_tile(vqe_node_t *p, int x, int y, int w, int h,
                    const char *icon, const char *label, const char *sub,
                    int active, int action)
{
    cc_card(p, x, y, w, h, SDP(22), active);
    vq_icon(p, shell_icon_cp(icon), x + SDP(16), y + SDP(14), SDP(26),
            CC_INK);

    vqe_node_t *l = vq_lab(p, label, SDP(15), CC_INK, VQE_TEXT_LEFT);
    vq_text_in(l, x + SDP(16), y + SDP(44), w - SDP(32), SDP(20),
               VQE_TEXT_LEFT);
    if(sub) {
        vqe_node_t *s = vq_lab(p, sub, SDP(12),
                               active ? C(0xE9E3FF) : CC_INK2,
                               VQE_TEXT_LEFT);
        vq_text_in(s, x + SDP(16), y + SDP(64), w - SDP(32), SDP(16),
                   VQE_TEXT_LEFT);
    }

    vqe_node_t *hit = vq_nd(p);
    vq_box(hit, x, y, w, h);
    hit->style.radius = SDP(22);
    vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)action);
}

static void cc_small(vqe_node_t *p, int x, int y, int cellw, const char *icon,
                     const char *label, int action)
{
    int d = SDP(52);
    int cx = x + (cellw - d) / 2;

    vq_fill(p, cx, y, d, d, C(0xFFFFFF), 18, d / 2);
    vqe_node_t *ring = vq_fill(p, cx, y, d, d, C(0xFFFFFF), 0, d / 2);
    ring->style.border = C(0xFFFFFF);
    ring->style.border_opa = 26;
    ring->style.border_w = 1;
    vq_icon(p, shell_icon_cp(icon), cx + (d - SDP(24)) / 2,
            y + (d - SDP(24)) / 2, SDP(24), CC_INK);

    vqe_node_t *l = vq_lab(p, label, SDP(12), CC_INK2, VQE_TEXT_CENTER);
    vq_text_in(l, x, y + d + SDP(4), cellw, SDP(16), VQE_TEXT_CENTER);

    vqe_node_t *hit = vq_nd(p);
    vq_box(hit, x, y - SDP(4), cellw, d + SDP(22));
    hit->style.radius = SDP(16);
    vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)action);
}

static vqe_node_t *cc_fill[2], *cc_knob[2];
static int cc_tx[2], cc_tw[2], cc_ky[2];

/* Drop every pointer into the previous sheet tree before a rebuild; the old
 * root is dismissed at the end of shell_rebuild(), so stale slider/panel
 * pointers would otherwise dangle. */
static void cc_reset_nodes(void)
{
    cc_view = NULL;
    cc_panel = NULL;
    cc_fill[0] = cc_fill[1] = NULL;
    cc_knob[0] = cc_knob[1] = NULL;
    cc_panel_top = cc_panel_h = cc_reveal_cur = 0;
}

/* Repaint only the filled part and knob of slider id (0 brightness,
 * 1 volume) so finger moves do not rebuild the whole sheet. */
void vq_cc_slider_set(int id, int pct)
{
    if(id < 0 || id > 1) return;
    vqe_node_t *fill = cc_fill[id], *knob = cc_knob[id];
    if(!fill || !knob) return;
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int fw = cc_tw[id] * pct / 100;
    if(fw < SDP(18)) fw = SDP(18);
    vqe_node_set_size(fill, fw, SDP(18));
    int kd = SDP(24);
    int kx = cc_tx[id] + fw - kd / 2;
    if(kx + kd > cc_tx[id] + cc_tw[id]) kx = cc_tx[id] + cc_tw[id] - kd;
    if(kx < cc_tx[id]) kx = cc_tx[id];
    vqe_node_set_pos(knob, (int16_t)kx, (int16_t)cc_ky[id]);
}

static void cc_slider(vqe_node_t *p, int x, int y, int w, const char *icon,
                      int pct, int id)
{
    int h = SDP(58);
    cc_card(p, x, y, w, h, SDP(24), 0);
    vq_icon(p, shell_icon_cp(icon), x + SDP(16), y + (h - SDP(24)) / 2,
            SDP(24), CC_INK);

    int tx = x + SDP(56), tw = w - SDP(56) - SDP(18);
    int ty = y + (h - SDP(18)) / 2;
    vq_fill(p, tx, ty, tw, SDP(18), C(0xFFFFFF), 34, SDP(9));
    int fw = tw * pct / 100;
    if(fw < SDP(18)) fw = SDP(18);
    vqe_node_t *fill = vq_fill(p, tx, ty, fw, SDP(18), C(CC_ACCENT), 235,
                               SDP(9));

    int kd = SDP(24);
    int kx = tx + fw - kd / 2;
    if(kx + kd > tx + tw) kx = tx + tw - kd;
    if(kx < tx) kx = tx;
    int ky = y + (h - kd) / 2;
    vqe_node_t *knob = vq_fill(p, kx, ky, kd, kd, C(0xFFFFFF), 255, kd / 2);

    if(id >= 0 && id <= 1) {
        cc_fill[id] = fill;
        cc_knob[id] = knob;
        cc_tx[id] = tx;
        cc_tw[id] = tw;
        cc_ky[id] = ky;
    }
}

static void cc_wide(vqe_node_t *p, int x, int y, int w, int h,
                    const char *icon, const char *label, int action)
{
    cc_card(p, x, y, w, h, SDP(20), 0);
    vq_icon(p, shell_icon_cp(icon), x + SDP(16), y + (h - SDP(22)) / 2,
            SDP(22), CC_INK);
    vqe_node_t *l = vq_lab(p, label, SDP(14), CC_INK, VQE_TEXT_LEFT);
    vq_text_in(l, x + SDP(50), y, w - SDP(62), h, VQE_TEXT_LEFT);

    vqe_node_t *hit = vq_nd(p);
    vq_box(hit, x, y, w, h);
    hit->style.radius = SDP(20);
    vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)action);
}

/* Now-playing card. Heights vary with the orientation (84 dp portrait,
 * 58 dp landscape) so the same row fits both layouts. */
static void cc_media_card(vqe_node_t *p, int x, int y, int w, int h)
{
    cc_card(p, x, y, w, h, SDP(24), 0);
    int art = h - SDP(26);
    if(art > SDP(56)) art = SDP(56);
    if(art < SDP(30)) art = SDP(30);
    int ax = x + SDP(14), ay = y + (h - art) / 2;
    vq_fill(p, ax, ay, art, art, C(0xFFFFFF), 26, SDP(14));
    vq_icon(p, shell_icon_cp("music"), ax + (art - SDP(26)) / 2,
            ay + (art - SDP(26)) / 2, SDP(26), CC_INK);
    int tx = ax + art + SDP(12);
    int tw = x + w - tx - SDP(42);
    if(tw < SDP(40)) tw = SDP(40);
    int compact = h < SDP(70);
    vqe_node_t *mt = vq_lab(p, "Không có nội dung đang phát", SDP(13),
                            CC_INK, VQE_TEXT_LEFT);
    vq_text_in(mt, tx, y + (compact ? SDP(8) : SDP(18)), tw, SDP(20),
               VQE_TEXT_LEFT);
    vqe_node_t *ms = vq_lab(p, "Mở ứng dụng nhạc để phát", SDP(12),
                            CC_INK2, VQE_TEXT_LEFT);
    vq_text_in(ms, tx, y + (compact ? SDP(30) : SDP(42)), tw, SDP(18),
               VQE_TEXT_LEFT);
    vq_icon(p, shell_icon_cp("cast"), x + w - SDP(34),
            y + (compact ? SDP(10) : SDP(16)), SDP(18), CC_INK3);
}

vqe_node_t *vq_build_control(vqe_node_t *root)
{
    int ww = 0, wh = 0;
    const uint32_t *bg = shell_cc_backdrop(&ww, &wh);
    if(bg) {
        vqe_node_t *img = vqe_image_opaque(root, bg, ww, wh);
        if(img) vq_box(img, 0, 0, SW(), SH());
    } else {
        wallpaper_dim(root, 150);
    }

    cc_panel_top = nv_status_height() + SDP(4);
    cc_panel_h = SH() - cc_panel_top;
    if(cc_panel_h < 1) cc_panel_h = 1;
    cc_reveal_cur = cc_panel_h;

    /* Clipped viewport: the panel is anchored at the top of the sheet area
     * and only the viewport height changes while dragging, so content is
     * revealed top-down (date/tiles first, bottom buttons last) and the
     * status bar is never painted over. */
    cc_view = vq_nd(root);
    vq_box(cc_view, 0, cc_panel_top, SW(), cc_panel_h);
    cc_view->style.bg_opa = 0;

    cc_panel = vq_nd(cc_view);
    vq_box(cc_panel, 0, 0, SW(), cc_panel_h);
    cc_panel->style.bg = C(0x241C3F);
    cc_panel->style.bg_opa = 176;
    cc_panel->style.radius = SDP(28);

    int land = SW() > SH();
    int pad = SDP(16);
    int margin = SDP(16), gap = SDP(10);
    int cw = SW() - 2 * margin;

    /* Handle + header (date left, settings gear right). */
    int hy;
    if(land) {
        vq_fill(cc_panel, SW() / 2 - SDP(18), SDP(3), SDP(36), SDP(3),
                C(0xFFFFFF), 70, SDP(2));
        hy = SDP(8);
    } else {
        vq_fill(cc_panel, SW() / 2 - SDP(18), SDP(12), SDP(36), SDP(4),
                C(0xFFFFFF), 70, SDP(2));
        hy = SDP(32);
    }
    char date[64];
    shell_date_str(date, sizeof(date));
    int dh = land ? SDP(24) : SDP(26);
    vqe_node_t *dl = vq_lab(cc_panel, date, SDP(13), CC_INK2,
                            VQE_TEXT_LEFT);
    vq_text_in(dl, pad, hy, SW() - 2 * pad - SDP(32), dh, VQE_TEXT_LEFT);
    vq_icon(cc_panel, shell_icon_cp("settings"),
            SW() - pad - SDP(22), hy + SDP(1), SDP(22), CC_INK2);
    vqe_node_t *gear = vq_nd(cc_panel);
    vq_box(gear, SW() - pad - SDP(32), hy - SDP(7), SDP(40), dh + SDP(12));
    gear->style.radius = SDP(12);
    vqe_node_set_tap(gear, vq_action, (void *)(intptr_t)A_SETTINGS);
    int y = hy + dh + SDP(6);

    int wifi_state = shell_wifi_on();
    int wifi_on = wifi_state == 1;
    const char *wifi_sub = wifi_state < 0 ? "Không có" :
                           wifi_on ? "Đang bật" : "Tắt";
    int bt_on = vq_bt_up();
    int tor_on = torch_on();
    int pill_cx = SW() / 2, pill_y = cc_panel_h - SDP(10);

    if(land) {
        /* Landscape 1080-high panel: two balanced columns so every control
         * stays reachable instead of overflowing the bottom edge. */
        int colw = (cw - gap) / 2;
        int lx = margin, rx = margin + colw + gap;
        int th = SDP(80);
        int tw = (colw - gap) / 2;

        int ly = y;
        cc_tile(cc_panel, lx, ly, tw, th, "wifi", "Wi-Fi", wifi_sub,
                wifi_on, A_WIFI);
        cc_tile(cc_panel, lx + tw + gap, ly, tw, th, "bluetooth",
                "Bluetooth", bt_on ? "Đang bật" : "Tắt", bt_on, A_BT);
        wifi_tile_x = lx;
        wifi_tile_y = cc_panel_top + ly;
        wifi_tile_w = tw;
        wifi_tile_h = th;
        bt_tile_x = lx + tw + gap;
        bt_tile_y = wifi_tile_y;
        bt_tile_w = tw;
        bt_tile_h = th;
        ly += th + SDP(8);

        cc_tile(cc_panel, lx, ly, tw, th, "flashlight", "Đèn pin",
                tor_on ? "Đang bật" : "Tắt", tor_on, A_TORCH);
        cc_tile(cc_panel, lx + tw + gap, ly, tw, th, "theme", "Giao diện",
                shell_theme_dark ? "Tối" : "Sáng", shell_theme_dark, A_THEME);
        ly += th + SDP(8);

        int cellw = colw / 4;
        cc_small(cc_panel, lx, ly, cellw, "rotate", "Xoay", A_ROTATE);
        cc_small(cc_panel, lx + cellw, ly, cellw, "lock", "Khóa", A_LOCK);
        cc_small(cc_panel, lx + 2 * cellw, ly, cellw, "assistant", "Trợ lý",
                 A_ASSIST);
        cc_small(cc_panel, lx + 3 * cellw, ly, cellw, "recents", "Gần đây",
                 A_RECENTS);

        int ry = y;
        int bmask = 4095 - 40;
        int bpct = (shell_bright - 40) * 100 / bmask;
        if(bpct < 0) bpct = 0;
        if(bpct > 100) bpct = 100;
        cc_slider(cc_panel, rx, ry, colw, "sun", bpct, 0);
        bright_x = rx + SDP(56);
        bright_w = colw - SDP(74);
        bright_y = cc_panel_top + ry;
        bright_h = SDP(58);
        ry += SDP(58) + SDP(8);

        int vpct = shell_volume;
        if(vpct < 0) vpct = 0;
        if(vpct > 100) vpct = 100;
        cc_slider(cc_panel, rx, ry, colw, "volume", vpct, 1);
        vol_x = rx + SDP(56);
        vol_w = colw - SDP(74);
        vol_y = cc_panel_top + ry;
        vol_h = SDP(58);
        ry += SDP(58) + SDP(8);

        cc_media_card(cc_panel, rx, ry, colw, SDP(58));
        ry += SDP(58) + SDP(8);

        int bw = (colw - gap) / 2, bh = SDP(42);
        cc_wide(cc_panel, rx, ry, bw, bh, "recents", "Gần đây", A_RECENTS);
        cc_wide(cc_panel, rx + bw + gap, ry, bw, bh, "settings", "Cài đặt",
                A_SETTINGS);
        ry += bh + SDP(8);
        cc_wide(cc_panel, rx, ry, bw, bh, "lock", "Khóa máy", A_LOCK);
        cc_wide(cc_panel, rx + bw + gap, ry, bw, bh, "power", "Nguồn",
                A_POWER);
        /* In landscape the right column fills the height; keep the gesture
         * pill under the shorter left column so it never overlaps buttons. */
        pill_cx = lx + colw / 2;
        pill_y = cc_panel_h - SDP(8);
    } else {
        int tw = (cw - gap) / 2, th = SDP(88);
        cc_tile(cc_panel, margin, y, tw, th, "wifi", "Wi-Fi", wifi_sub,
                wifi_on, A_WIFI);
        cc_tile(cc_panel, margin + tw + gap, y, tw, th, "bluetooth",
                "Bluetooth", bt_on ? "Đang bật" : "Tắt", bt_on, A_BT);
        wifi_tile_x = margin;
        wifi_tile_y = cc_panel_top + y;
        wifi_tile_w = tw;
        wifi_tile_h = th;
        bt_tile_x = margin + tw + gap;
        bt_tile_y = wifi_tile_y;
        bt_tile_w = tw;
        bt_tile_h = th;
        y += th + gap;

        cc_tile(cc_panel, margin, y, tw, th, "flashlight", "Đèn pin",
                tor_on ? "Đang bật" : "Tắt", tor_on, A_TORCH);
        cc_tile(cc_panel, margin + tw + gap, y, tw, th, "theme", "Giao diện",
                shell_theme_dark ? "Tối" : "Sáng", shell_theme_dark, A_THEME);
        y += th + SDP(14);

        int cellw = cw / 4;
        cc_small(cc_panel, margin, y, cellw, "rotate", "Xoay", A_ROTATE);
        cc_small(cc_panel, margin + cellw, y, cellw, "lock", "Khóa", A_LOCK);
        cc_small(cc_panel, margin + 2 * cellw, y, cellw, "assistant", "Trợ lý",
                 A_ASSIST);
        cc_small(cc_panel, margin + 3 * cellw, y, cellw, "recents", "Gần đây",
                 A_RECENTS);
        y += SDP(84);

        int bmask = 4095 - 40;
        int bpct = (shell_bright - 40) * 100 / bmask;
        if(bpct < 0) bpct = 0;
        if(bpct > 100) bpct = 100;
        cc_slider(cc_panel, margin, y, cw, "sun", bpct, 0);
        bright_x = margin + SDP(56);
        bright_w = cw - SDP(74);
        bright_y = cc_panel_top + y;
        bright_h = SDP(58);
        y += SDP(58) + SDP(10);

        int vpct = shell_volume;
        if(vpct < 0) vpct = 0;
        if(vpct > 100) vpct = 100;
        cc_slider(cc_panel, margin, y, cw, "volume", vpct, 1);
        vol_x = margin + SDP(56);
        vol_w = cw - SDP(74);
        vol_y = cc_panel_top + y;
        vol_h = SDP(58);
        y += SDP(58) + SDP(14);

        cc_media_card(cc_panel, margin, y, cw, SDP(84));
        y += SDP(84) + SDP(14);

        int bw = (cw - gap) / 2, bh = SDP(52);
        cc_wide(cc_panel, margin, y, bw, bh, "recents", "Gần đây", A_RECENTS);
        cc_wide(cc_panel, margin + bw + gap, y, bw, bh, "settings", "Cài đặt",
                A_SETTINGS);
        y += bh + gap;
        cc_wide(cc_panel, margin, y, bw, bh, "lock", "Khóa máy", A_LOCK);
        cc_wide(cc_panel, margin + bw + gap, y, bw, bh, "power", "Nguồn",
                A_POWER);
    }

    /* Bottom gesture pill lives inside the sheet so it is only visible once
     * the sheet itself is on screen. The status bar is built last so it can
     * never be covered by the sheet. */
    vq_fill(cc_panel, pill_cx - SDP(60), pill_y, SDP(120),
            SDP(4), C(0xFFFFFF), 120, SDP(2));
    vq_status_bar(root, 0);
    vq_toast(root);
    return root;
}

/* ---------- settings (One UI style list sheet) ---------- */
#define SET_HEAD_H  SDP(44)
#define SET_ROW_H   SDP(40)

static int set_head(vqe_node_t *card, int x, int w, int y, const char *text)
{
    const shell_pal_t *P = pal();
    vqe_node_t *l = vq_lab(card, text, SDP(13), P->ink, VQE_TEXT_LEFT);
    vq_text_in(l, x + SDP(18), y, w - SDP(36), SET_HEAD_H, VQE_TEXT_LEFT);
    return y + SET_HEAD_H;
}

static int set_row(vqe_node_t *card, int x, int y, int w, int h,
                   const char *ic, unsigned plate, const char *label,
                   const char *sub, const char *value,
                   int sw, int sw_on, int chev, int action, int last)
{
    const shell_pal_t *P = pal();
    int cx = x + SDP(18);
    int ps = SDP(19);
    int cy = y + (h - ps) / 2;
    vq_fill(card, cx, cy, ps, ps, C(plate), 255, SDP(6));
    vq_icon(card, shell_icon_cp(ic), cx + (ps - SDP(11)) / 2,
            cy + (ps - SDP(11)) / 2, SDP(11), C(0xFFFFFF));

    int tx = cx + ps + SDP(10);
    int rz = sw ? SDP(52) : chev ? SDP(28) : SDP(18);
    if(sub) {
        vqe_node_t *l = vq_lab(card, label, SDP(14), P->ink, VQE_TEXT_LEFT);
        vq_text_in(l, tx, y + SDP(8), w - SDP(59) - rz, SDP(22),
                   VQE_TEXT_LEFT);
        vqe_node_t *s = vq_lab(card, sub, SDP(12), P->ink3, VQE_TEXT_LEFT);
        vq_text_in(s, tx, y + SDP(27), w - SDP(59) - rz, SDP(18),
                   VQE_TEXT_LEFT);
    } else {
        vqe_node_t *l = vq_lab(card, label, SDP(14), P->ink, VQE_TEXT_LEFT);
        vq_text_in(l, tx, y, w - SDP(59) - rz, h, VQE_TEXT_LEFT);
    }

    if(value && value[0]) {
        vqe_node_t *v = vq_lab(card, value, SDP(12), P->ink2,
                               VQE_TEXT_RIGHT);
        vq_text_in(v, x + SDP(24), y, w - SDP(24) - rz - SDP(6), h,
                   VQE_TEXT_RIGHT);
    }

    if(sw) {
        int pw = SDP(34), ph = SDP(20);
        int px = x + w - SDP(18) - pw;
        int py = y + (h - ph) / 2;
        vq_fill(card, px, py, pw, ph,
                sw_on ? C(0x69CD66) :
                (shell_theme_dark ? C(0x39393D) : P->card_hi), 255, ph / 2);
        int kw = ph - SDP(4);
        int kx = sw_on ? px + pw - kw - SDP(2) : px + SDP(2);
        vq_fill(card, kx, py + SDP(2), kw, kw, C(0xFFFFFF), 255, kw / 2);
    } else if(chev) {
        vq_icon(card, shell_icon_cp("chevron_right"),
                x + w - SDP(18) - SDP(10), y + (h - SDP(10)) / 2,
                SDP(10), P->ink3);
    }

    if(!last)
        vq_fill(card, x + SDP(16), y + h - 1, w - SDP(32), 1,
                shell_theme_dark ? C(0x38383A) : P->line,
                shell_theme_dark ? 255 : 60, 0);

    if(action) {
        vqe_node_t *hit = vq_nd(card);
        vq_box(hit, x, y, w, h);
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)action);
    }
    return y + h;
}

/* ---------- date & time / developer sub-screens ---------- */
static vqe_node_t *sub_screen(vqe_node_t *root, const char *title)
{
    const shell_pal_t *P = pal();
    vqe_color_t card_col = shell_theme_dark ? C(0x1C1C1E) : P->card;
    if(shell_theme_dark)
        vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 255, 0);
    vq_status_bar(root, 1);
    int bd = SDP(30);
    vq_fill(root, SDP(16), SDP(44), bd, bd, card_col, 255, bd / 2);
    vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
            SDP(44) + (bd - SDP(14)) / 2, SDP(14), P->ink);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_BACK);
    }
    vqe_node_t *t = vq_lab(root, title, SDP(17), P->ink, VQE_TEXT_CENTER);
    vq_text_in(t, 0, SDP(56), SW(), SDP(30), VQE_TEXT_CENTER);
    vqe_node_t *sl = vq_nd(root);
    vq_box(sl, 0, SDP(120), SW(), SH() - SDP(120));
    sl->flags |= VQE_FLAG_SCROLL;
    return sl;
}

vqe_node_t *vq_build_datetime_settings(vqe_node_t *root)
{
    vqe_node_t *sl = sub_screen(root, "Ngày & giờ");
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;

    int auto_on = nv_read_int("/opt/state/time_auto", 1) != 0;
    int h24 = nv_read_int("/opt/state/time24", 1) != 0;
    int dual = nv_read_int("/opt/state/dual_clock", 0) != 0;
    char tz[32] = "";
    nv_read_str("/opt/state/tz", tz, sizeof(tz));
    if(!tz[0]) snprintf(tz, sizeof(tz), "ICT-7");
    time_t nowt = time(NULL);
    struct tm lt;
    localtime_r(&nowt, &lt);
    char dv[48], hv[16];
    strftime(dv, sizeof(dv), "%d/%m/%Y", &lt);
    snprintf(hv, sizeof(hv), "%02d:%02d", lt.tm_hour, lt.tm_min);

    vq_fill(sl, x, y, cw, 2 * rh, shell_theme_dark ? C(0x1C1C1E) : pal()->card,
            255, SDP(18));
    int ry = y;
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x1A73E8, "Tự động",
                 "Dùng thời gian do mạng cung cấp", NULL, 1, auto_on, 0,
                 A_DT_AUTO, 0);
    ry = set_row(sl, x, ry, cw, rh, "wifi", 0x2A8FA8, "Múi giờ",
                 auto_on ? "Tự động theo nhà mạng" : "Chọn tay", tz, 0, 0, 1,
                 A_DT_TZ, 1);
    y += 2 * rh + SDP(12);

    vq_fill(sl, x, y, cw, 3 * rh, shell_theme_dark ? C(0x1C1C1E) : pal()->card,
            255, SDP(18));
    ry = y;
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Ngày",
                 auto_on ? "Tự động" : "Chạm để +1 ngày", dv, 0, 0, 0,
                 auto_on ? 0 : A_DT_DAY, 0);
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Giờ",
                 auto_on ? "Tự động" : "Chạm để +1 giờ", hv, 0, 0, 0,
                 auto_on ? 0 : A_DT_HOUR, 0);
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Phút",
                 auto_on ? "Tự động" : "Chạm để +10 phút", NULL, 0, 0, 0,
                 auto_on ? 0 : A_DT_MIN, 1);
    y += 3 * rh + SDP(12);

    vq_fill(sl, x, y, cw, 2 * rh, shell_theme_dark ? C(0x1C1C1E) : pal()->card,
            255, SDP(18));
    ry = y;
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Định dạng 24 giờ",
                 NULL, NULL, 1, h24, 0, A_DT_24H, 0);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Đồng hồ kép",
                 "Hiện UTC dưới đồng hồ màn hình khóa", NULL, 1, dual, 0,
                 A_DT_DUAL, 1);

    vq_toast(root);
    return root;
}

struct dev_row {
    const char *label;
    const char *sub;
    const char *path;
    const char *const *vals;
    int n;
};
static const char *V_AVRCP[] = { "1.4", "1.5", "1.6" };
static const char *V_CODEC[] = { "SBC", "AAC", "LDAC", "LHDC" };
static const char *V_RATE[] = { "44.1 kHz", "48 kHz", "96 kHz" };
static const char *V_BITS[] = { "16 bit", "24 bit", "32 bit" };
static const char *V_CH[] = { "Mono", "Stereo" };
static const char *V_ONOFF[] = { "Tắt", "Bật" };
static const char *V_LDACQ[] = { "Tắt", "Chuẩn", "Chất lượng cao" };
static const struct dev_row DEV[] = {
    { "AVRCP", "Phiên bản Bluetooth AVRCP", "/opt/state/dev_bt_avrcp", V_AVRCP, 3 },
    { "Codec âm thanh", "Bluetooth audio codec", "/opt/state/dev_bt_codec", V_CODEC, 4 },
    { "Tần số lấy mẫu", "Bluetooth audio", "/opt/state/dev_bt_rate", V_RATE, 3 },
    { "Số bit âm thanh", "Bluetooth audio", "/opt/state/dev_bt_bits", V_BITS, 3 },
    { "Chế độ kênh", "Bluetooth audio", "/opt/state/dev_bt_ch", V_CH, 2 },
    { "Codec LDAC", "Bluetooth audio", "/opt/state/dev_bt_ldac", V_LDACQ, 3 },
    { "Codec LHDC", "Bluetooth audio", "/opt/state/dev_bt_lhdc", V_ONOFF, 2 },
    { "RSSI trên mỗi SSID", "Wi-Fi", "/opt/state/dev_wifi_rssi", V_ONOFF, 2 },
    { "MAC ngẫu nhiên", "Wi-Fi khi kết nối", "/opt/state/dev_wifi_macrand", V_ONOFF, 2 },
    { "Nhật ký Wi-Fi chi tiết", "Wi-Fi", "/opt/state/dev_wifi_log", V_ONOFF, 2 },
};
#define NDEV ((int)(sizeof(DEV) / sizeof(DEV[0])))

void dev_cycle(int i)
{
    if(i < 0 || i >= NDEV) return;
    int cur = nv_read_int(DEV[i].path, 0);
    cur = (cur + 1) % DEV[i].n;
    FILE *f = fopen(DEV[i].path, "w");
    if(f) {
        fprintf(f, "%d\n", cur);
        fclose(f);
    }
    shell_toast("%s: %s", DEV[i].label, DEV[i].vals[cur]);
    shell_dirty = 1;
}

vqe_node_t *vq_build_dev_settings(vqe_node_t *root)
{
    vqe_node_t *sl = sub_screen(root, "Tùy chọn nhà phát triển");
    const shell_pal_t *P = pal();
    vqe_color_t card_col = shell_theme_dark ? C(0x1C1C1E) : P->card;
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;

    vqe_node_t *note = vq_lab(sl, "Bluetooth chưa hoạt động trên máy này - các mục "
                                "audio Bluetooth được lưu để dùng sau.",
                            SDP(12), P->ink3, VQE_TEXT_LEFT);
    vq_text_in(note, x, y, cw, SDP(34), VQE_TEXT_LEFT);
    y += SDP(40);

    vq_fill(sl, x, y, cw, NDEV * rh, card_col, 255, SDP(18));
    int ry = y;
    for(int i = 0; i < NDEV; i++) {
        int cur = nv_read_int(DEV[i].path, 0);
        if(cur < 0 || cur >= DEV[i].n) cur = 0;
        ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, DEV[i].label,
                     DEV[i].sub, DEV[i].vals[cur], 0, 0, 1, A_DEV_BASE + i,
                     i == NDEV - 1);
    }
    vq_toast(root);
    return root;
}

/* ---------- timezone, accessibility, widget pickers ---------- */
struct tzrow {
    const char *label;
    const char *tz;
};
static const struct tzrow TZS[] = {
    { "GMT (Giờ quốc tế)", "UTC0" },
    { "TP Hồ Chí Minh GMT+07:00", "ICT-7" },
    { "Bắc Kinh GMT+08:00", "CST-8" },
    { "Tokyo GMT+09:00", "JST-9" },
    { "Ấn Độ GMT+05:30", "IST-5:30" },
    { "Paris GMT+01:00", "CET-1" },
    { "London GMT+00:00", "GMT0" },
    { "New York GMT-05:00", "EST5EDT" },
    { "Los Angeles GMT-08:00", "PST8PDT" },
    { "Moscow GMT+03:00", "MSK-3" },
    { "Sydney GMT+11:00", "AEST-10AEDT" },
    { "Auckland GMT+13:00", "NZST-12NZDT" },
};
#define NTZS ((int)(sizeof(TZS) / sizeof(TZS[0])))

void vq_tz_pick(int i)
{
    if(i < 0 || i >= NTZS)
        return;
    FILE *f = fopen("/opt/state/tz", "w");
    if(f) {
        fprintf(f, "%s\n", TZS[i].tz);
        fclose(f);
    }
    setenv("TZ", TZS[i].tz, 1);
    tzset();
    shell_toast("Múi giờ: %s", TZS[i].label);
    shell_dirty = 1;
}

void vq_widget_toggle(int i)
{
    if(i >= 4) {
        int sorted[16];
        int n = vq_folder_sorted(sorted, 16);
        int pos = i - 4;
        if(pos < 0 || pos >= n)
            return;
        int fi = sorted[pos];
        int r = vq_folder_widget_toggle(fi);
        if(r < 0)
            shell_toast("Tối đa 3 thùng chứa trên trang chủ");
        else if(r)
            shell_toast("Đã thêm \"%s\"", vq_folder_name(fi));
        else
            shell_toast("Đã bỏ \"%s\"", vq_folder_name(fi));
        shell_dirty = 1;
        return;
    }
    static const char *paths[4] = {
        "/opt/state/home_widget", "/opt/state/home_w_weather",
        "/opt/state/home_w_calendar", "/opt/state/home_widget_folder"
    };
    if(i < 0 || i > 3)
        return;
    const char *path = paths[i];
    int def = (i == 1 || i == 2) ? nv_read_int("/opt/state/home_widgets", 1) : 0;
    int on = nv_read_int(path, def) != 0;
    FILE *f = fopen(path, "w");
    if(f) {
        fprintf(f, "%d\n", on ? 0 : 1);
        fclose(f);
    }
    shell_toast("%s", on ? (i == 0 ? "Đã tắt đồng hồ" :
                            i == 1 ? "Đã tắt thời tiết" :
                            i == 2 ? "Đã tắt lịch" : "Đã tắt thùng chứa")
                         : (i == 0 ? "Đã thêm đồng hồ" :
                            i == 1 ? "Đã thêm thời tiết" :
                            i == 2 ? "Đã thêm lịch" : "Đã thêm thùng chứa"));
    shell_dirty = 1;
}

vqe_node_t *vq_build_tz_settings(vqe_node_t *root)
{
    vqe_node_t *sl = sub_screen(root, "Múi giờ");
    const shell_pal_t *P = pal();
    char cur[32] = "";
    nv_read_str("/opt/state/tz", cur, sizeof(cur));
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;
    vq_fill(sl, x, y, cw, NTZS * rh, shell_theme_dark ? C(0x1C1C1E) : P->card,
            255, SDP(18));
    int ry = y;
    for(int i = 0; i < NTZS; i++)
        ry = set_row(sl, x, ry, cw, rh, "wifi", 0x2A8FA8, TZS[i].label, NULL,
                     !strcmp(TZS[i].tz, cur) ? "Đang dùng" : NULL, 0, 0, 1,
                     A_TZ_BASE + i, i == NTZS - 1);
    vq_toast(root);
    return root;
}

/* System font-size levels (percent of the base text size). The same
 * /opt/state/font_scale file drives shell_font() here and nv_text() in
 * every nova-ui app (Files, browsers, ...). */
static const int FONT_PCTS[] = { 85, 100, 115, 130, 150 };
static const char *FONT_NAMES[] = { "Nhỏ", "Mặc định", "Lớn", "Rất lớn", "Cực lớn" };
#define NFONT_LEVELS ((int)(sizeof(FONT_PCTS) / sizeof(FONT_PCTS[0])))

static int font_level_for(int pct)
{
    int best = 1, bd = 1000000;
    for(int i = 0; i < NFONT_LEVELS; i++) {
        int d = FONT_PCTS[i] > pct ? FONT_PCTS[i] - pct : pct - FONT_PCTS[i];
        if(d < bd) { bd = d; best = i; }
    }
    return best;
}

void vq_font_cycle(void)
{
    int pct = shell_font_scale_percent();
    int lvl = (font_level_for(pct) + 1) % NFONT_LEVELS;
    shell_set_font_scale(FONT_PCTS[lvl]);
    shell_toast("Cỡ chữ: %s (%d%%)", FONT_NAMES[lvl], FONT_PCTS[lvl]);
    shell_dirty = 1;
}

vqe_node_t *vq_build_accessibility(vqe_node_t *root)
{
    vqe_node_t *sl = sub_screen(root, "Trợ năng");
    const shell_pal_t *P = pal();
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
    int lp = nv_read_int("/opt/state/long_press_ms", 500);
    const char *lpv = lp <= 300 ? "Ngắn" : lp >= 700 ? "Dài" : "Trung bình";
    int flvl = font_level_for(shell_font_scale_percent());
    char fv[64];
    snprintf(fv, sizeof(fv), "%s · %d%%", FONT_NAMES[flvl], FONT_PCTS[flvl]);

    vq_fill(sl, x, y, cw, 4 * rh, card, 255, SDP(18));
    int ry = y;
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
                 "Kích thước chữ", "Áp dụng cho toàn hệ thống", fv, 0, 0, 1,
                 A_ACC_FONT, 0);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x8A78D8, "Rung phản hồi",
                 "Phản hồi khi chạm nút", NULL, 1, shell_haptics, 0,
                 A_ACC_HAPTIC, 0);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
                 "Thời gian chạm và giữ", "Nhấn giữ để mở menu", lpv, 0, 0, 1,
                 A_ACC_LONG, 0);
    set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
            "Đảo màu sắc", NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 1);
    y += 4 * rh + SDP(12);

    vq_fill(sl, x, y, cw, 3 * rh, card, 255, SDP(18));
    ry = y;
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
                 "Trình đọc màn hình", "Đầu ra văn bản thành giọng nói",
                 "Chưa hỗ trợ", 0, 0, 0, 0, 0);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
                 "Cử chỉ thu phóng", NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 0);
    set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
            "Tự động xoay màn hình", "Cần cảm biến gia tốc",
            "Chưa hỗ trợ", 0, 0, 0, 0, 1);
    vq_toast(root);
    return root;
}

vqe_node_t *vq_build_widget_picker(vqe_node_t *root)
{
    vqe_node_t *sl = sub_screen(root, "Tiện ích");
    const shell_pal_t *P = pal();
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;
    int legacy = nv_read_int("/opt/state/home_widgets", 1);
    int sorted[16];
    int nf = vq_folder_sorted(sorted, 16);
    int rows = 4 + nf;
    vq_fill(sl, x, y, cw, rows * rh, shell_theme_dark ? C(0x1C1C1E) : P->card,
            255, SDP(18));
    int ry = y;
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Đồng hồ",
                 "Giờ và ngày ở đầu trang chính", NULL, 1,
                 nv_read_int("/opt/state/home_widget", 0), 0, A_WIDGET_BASE, 0);
    ry = set_row(sl, x, ry, cw, rh, "weather", 0xE37400, "Thời tiết",
                 "Thời tiết ở đầu trang chính", NULL, 1,
                 nv_read_int("/opt/state/home_w_weather", legacy), 0,
                 A_WIDGET_BASE + 1, 0);
    ry = set_row(sl, x, ry, cw, rh, "calendar", 0x1A73E8, "Lịch",
                 "Ngày tháng ở đầu trang chính", NULL, 1,
                 nv_read_int("/opt/state/home_w_calendar", legacy), 0,
                 A_WIDGET_BASE + 2, 0);
    ry = set_row(sl, x, ry, cw, rh, "files", 0x2A8FA8, "Thùng chứa",
                 "Hiện các thùng chứa đã ghim ở đầu trang chính", NULL, 1,
                 nv_read_int("/opt/state/home_widget_folder", 0), 0,
                 A_WIDGET_BASE + 3, nf == 0);
    for(int j = 0; j < nf; j++) {
        int fi = sorted[j];
        ry = set_row(sl, x, ry, cw, rh, "files", 0x2A8FA8,
                     vq_folder_name(fi),
                     vq_folder_locked(fi) ? "Thùng chứa · có PIN"
                                          : "Thùng chứa",
                     NULL, 1, vq_folder_widget_is_pinned(fi), 0,
                     A_WIDGET_BASE + 4 + j, j == nf - 1);
    }
    vq_toast(root);
    return root;
}

/* ---------- home screen settings (vq_settings_sub == 10) ---------- */
static const char *HOME_GRIDS[] = { "4x6", "4x7", "5x6", "5x7", "6x6", "6x7" };

static int home_grid_idx(void)
{
    char gc[16] = "";
    nv_read_str("/opt/state/home_grid", gc, sizeof(gc));
    for(int i = 0; i < 6; i++)
        if(!strcmp(HOME_GRIDS[i], gc)) return i;
    return -1;
}

static int state_on(const char *path)
{
    return nv_read_int(path, 0) != 0;
}

vqe_node_t *vq_build_home_settings(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    if(shell_theme_dark)
        vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 255, 0);
    vqe_color_t card_col = shell_theme_dark ? C(0x1C1C1E) : P->card;
    vq_status_bar(root, 1);

    int bd = SDP(30);
    vq_fill(root, SDP(16), SDP(44), bd, bd, card_col, 255, bd / 2);
    vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
            SDP(44) + (bd - SDP(14)) / 2, SDP(14), P->ink);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_BACK);
    }
    vqe_node_t *title = vq_lab(root, "Màn hình chính", SDP(17), P->ink,
                               VQE_TEXT_CENTER);
    vq_text_in(title, 0, SDP(56), SW(), SDP(30), VQE_TEXT_CENTER);

    int top = SDP(120);
    vqe_node_t *sl = vq_nd(root);
    vq_box(sl, 0, top, SW(), SH() - top);
    sl->flags |= VQE_FLAG_SCROLL;

    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8);
    int rh = SET_ROW_H;
    char gv[16];
    int gi = home_grid_idx();
    snprintf(gv, sizeof(gv), "%s", gi >= 0 ? HOME_GRIDS[gi] : "Tự động");

    vq_fill(sl, x, y, cw, 4 * rh, card_col, 255, SDP(18));
    int ry = y;
    ry = set_row(sl, x, ry, cw, rh, "info", 0x8158C8,
                 "Trình khởi chạy mặc định", NULL, "Nova Shell", 0, 0, 0, 0, 0);
    ry = set_row(sl, x, ry, cw, rh, "theme", 0x5F6368,
                 "Bố cục màn hình chính", NULL, gv, 0, 0, 1, A_HOME_GRID, 0);
    ry = set_row(sl, x, ry, cw, rh, "power", 0xE37400, "Khóa bố cục",
                 "Không kéo thả đổi vị trí", NULL, 1,
                 state_on("/opt/state/home_locklayout"), 0, A_HOME_LOCKLAYOUT, 0);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x1A73E8,
                 "Chạm hai lần để khóa màn hình", NULL, NULL, 1,
                 state_on("/opt/state/home_dtap"), 0, A_HOME_DTAP, 1);
    y += 4 * rh + SDP(12);

    vq_fill(sl, x, y, cw, 3 * rh, card_col, 255, SDP(18));
    ry = y;
    ry = set_row(sl, x, ry, cw, rh, "power", 0x5F6368, "Chế độ hiện để khóa",
                 "Khóa khi hết thời gian chờ", NULL, 1,
                 state_on("/opt/state/home_lockon"), 0, A_HOME_LOCKON, 0);
    ry = set_row(sl, x, ry, cw, rh, "chip", 0x1E8E3E, "Hiện thông tin bộ nhớ",
                 "Ở màn hình Gần đây", NULL, 1,
                 state_on("/opt/state/recents_mem"), 0, A_REC_MEM, 0);
    ry = set_row(sl, x, ry, cw, rh, "camera", 0x5F6368,
                 "Làm mờ xem trước Gần đây", NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 1);
    y += 3 * rh + SDP(12);

    vq_fill(sl, x, y, cw, rh, card_col, 255, SDP(18));
    set_row(sl, x, y, cw, rh, "search", 0x5F6368, "Hiện đề xuất",
            "Gợi ý ứng dụng trên màn hình chính", "Chưa hỗ trợ", 0, 0, 0, 0, 1);

    vq_toast(root);
    return root;
}

/* ---------- Bluetooth settings (vq_settings_sub == 13) ---------- */
struct btdev {
	char mac[24];
	char name[64];
	int connected;
};

static int bt_powered(void)
{
	FILE *p = popen("bluetoothctl show 2>/dev/null", "r");
	if(!p)
		return 0;
	int powered = 0;
	char line[160];
	while(fgets(line, sizeof(line), p))
		if(strstr(line, "Powered: yes"))
			powered = 1;
	pclose(p);
	return powered;
}

static int bt_devices(struct btdev *d, int max)
{
	FILE *p = popen("bluetoothctl devices 2>/dev/null", "r");
	if(!p)
		return 0;
	int n = 0;
	char line[200];
	while(n < max && fgets(line, sizeof(line), p)) {
		char *nl = strchr(line, '\n');
		if(nl) *nl = 0;
		if(strncmp(line, "Device ", 7)) continue;
		char mac[24] = "", name[80] = "";
		if(sscanf(line + 7, "%23s %79[^\n]", mac, name) >= 1) {
			snprintf(d[n].mac, sizeof(d[n].mac), "%s", mac);
			snprintf(d[n].name, sizeof(d[n].name), "%s", name[0] ? name : mac);
			d[n].connected = strstr(line, "Connected") ? 1 : 0;
			n++;
		}
	}
	pclose(p);
	return n;
}

void bt_connect_idx(int i)
{
	struct btdev d[24];
	int n = bt_devices(d, 24);
	if(i < 0 || i >= n)
		return;
	char cmd[160];
	snprintf(cmd, sizeof(cmd),
		 "bluetoothctl connect %s >/tmp/btconn.log 2>&1 &", d[i].mac);
	int rc = system(cmd);
	(void)rc;
	shell_toast("Đang kết nối %s", d[i].name);
	shell_dirty = 1;
}

vqe_node_t *vq_build_bt(vqe_node_t *root)
{
	const shell_pal_t *P = pal();
	vqe_node_t *sl = sub_screen(root, "Bluetooth");
	int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;
	int on = vq_bt_up();
	int powered = bt_powered();
	vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;

	/* header card like the reference */
	vq_fill(sl, x, y, cw, SDP(120), card, 255, SDP(18));
	vq_fill(sl, x + SDP(16), y + SDP(14), SDP(36), SDP(36), C(0x1A73E8), 255, SDP(9));
	vq_icon(sl, shell_icon_cp("bluetooth"), x + SDP(16) + SDP(8),
		y + SDP(14) + SDP(8), SDP(20), C(0xFFFFFF));
	vqe_node_t *bt = vq_lab(sl, "Bluetooth", SDP(20), P->ink, VQE_TEXT_LEFT);
	vq_text_in(bt, x + SDP(64), y + SDP(18), cw - SDP(80), SDP(30), VQE_TEXT_LEFT);
	vqe_node_t *desc = vq_lab(sl,
		"Kết nối với các phụ kiện để nghe nhạc, gọi điện và chơi trò chơi.",
		SDP(12), P->ink2, VQE_TEXT_LEFT);
	desc->flags |= VQE_FLAG_MULTILINE;
	vq_text_in(desc, x + SDP(16), y + SDP(58), cw - SDP(32), SDP(48), VQE_TEXT_LEFT);
	y += SDP(132);

	/* master switch */
	vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
	set_row(sl, x, y, cw, rh, "bluetooth", 0x1A73E8, "Bluetooth", NULL,
		on ? "Bật" : "Tắt", 1, on, 0, A_BT, 1);
	y += rh + SDP(10);

	vqe_node_t *hint = vq_lab(sl,
		on ? (powered ? "Đang tìm thiết bị gần đây."
			      : "Bộ điều khiển Bluetooth chưa sẵn sàng.")
		   : "Bật Bluetooth để tìm và kết nối thiết bị.",
		SDP(12), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(hint, x + SDP(4), y, cw - SDP(8), SDP(20), VQE_TEXT_LEFT);
	y += SDP(28);

	/* my devices */
	vqe_node_t *h1 = vq_lab(sl, "Thiết bị của tôi", SDP(13), P->ink2, VQE_TEXT_LEFT);
	vq_text_in(h1, x + SDP(4), y, cw, SDP(20), VQE_TEXT_LEFT);
	y += SDP(24);

	struct btdev d[24];
	int nd = bt_devices(d, 24);
	if(nd == 0) {
		vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
		set_row(sl, x, y, cw, rh, "bluetooth", 0x5F6368, "Chưa có thiết bị",
			"Ghép đôi từ màn hình này khi Bluetooth bật", NULL,
			0, 0, 0, 0, 1);
		y += rh;
	} else {
		vq_fill(sl, x, y, cw, nd * rh, card, 255, SDP(18));
		int ry = y;
		for(int i = 0; i < nd; i++)
			ry = set_row(sl, x, ry, cw, rh, "bluetooth", 0x1A73E8,
				d[i].name, d[i].mac,
				d[i].connected ? "Đã kết nối" : "Không kết nối",
				0, 0, 1, A_BTDEV_BASE + i, i == nd - 1);
		y += nd * rh;
	}
	y += SDP(10);

	/* other devices */
	vqe_node_t *h2 = vq_lab(sl, "Các thiết bị khác", SDP(13), P->ink2, VQE_TEXT_LEFT);
	vq_text_in(h2, x + SDP(4), y, cw, SDP(20), VQE_TEXT_LEFT);
	y += SDP(24);
	vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
	set_row(sl, x, y, cw, rh, "search", 0x5F6368, "Quét thiết bị",
		"Tìm phụ kiện Bluetooth ở gần", NULL, 0, 0, 1, A_BT_SCAN, 1);
	y += rh + SDP(10);

	vqe_node_t *foot = vq_lab(sl,
		"Máy này có thể được tìm thấy với tên \"NovaLinux\" khi Bluetooth mở.",
		SDP(11), P->ink3, VQE_TEXT_LEFT);
	foot->flags |= VQE_FLAG_MULTILINE;
	vq_text_in(foot, x + SDP(4), y, cw - SDP(8), SDP(40), VQE_TEXT_LEFT);

	vq_toast(root);
	return root;
}

/* ---------- folder container screen (S_FOLDER) ---------- */
static int fold_pin_len;
static char fold_pin[8];
static int fold_mode;       /* 0 view, 1 unlock, 2 set pin, 3 rename */
static int fold_bad;
static char fold_name[64];
static int fold_name_len;

int vq_folder_rename_active(void) { return fold_mode == 3; }

void vq_folder_rename_key(char c)
{
    if(fold_name_len < (int)sizeof(fold_name) - 1) {
        fold_name[fold_name_len++] = c;
        fold_name[fold_name_len] = 0;
    }
    shell_dirty = 1;
}

void vq_folder_rename_back(void)
{
    if(fold_name_len > 0)
        fold_name[--fold_name_len] = 0;
    shell_dirty = 1;
}

void vq_folder_rename_done(void)
{
    if(vq_folder_rename(vq_folder_open, fold_name) == 0)
        shell_toast("Đã đổi tên");
    else
        shell_toast("Đổi tên thất bại");
    fold_mode = 0;
    shell_dirty = 1;
}

void vq_folder_pin_key(int ch)
{
    if(fold_pin_len >= 4)
        fold_pin_len = 0;
    fold_pin[fold_pin_len++] = (char)ch;
    if(fold_pin_len == 4) {
        fold_pin[4] = 0;
        if(fold_mode == 2) {
            vq_folder_set_pin(vq_folder_open, fold_pin);
            fold_mode = 0;
            vq_folder_unlocked = 1;
            fold_bad = 0;
        } else if(vq_folder_check_pin(vq_folder_open, fold_pin)) {
            vq_folder_unlocked = 1;
            fold_mode = 0;
            fold_bad = 0;
        } else {
            fold_bad = 1;
        }
        fold_pin_len = 0;
    }
    shell_dirty = 1;
}

void vq_folder_pin_back(void)
{
    if(fold_pin_len > 0)
        fold_pin_len--;
    shell_dirty = 1;
}

/* Folder-screen keyboard state: rename gets ABC page + shift (one-shot)
 * + 123/ABC page switching + Telex; the PIN pad starts on the number
 * page and can switch back too. Previously the handler ignored SHIFT
 * and PAGE entirely, so uppercase and the number page were unreachable
 * while renaming (and the drawn keyboard never showed shift). */
static int fold_kb_page, fold_kb_shift, fold_pin_page = 1;
static struct kb_telex fold_telex;

static void fold_kb_reset(int page)
{
    fold_kb_page = page;
    fold_kb_shift = 0;
    kb_telex_end(&fold_telex);
    fold_telex.active = nv_read_int("/opt/state/kb_vi", 0);
    fold_telex.start = 0;
    fold_telex.raw[0] = 0;
}

int vq_folder_kb_page(void)
{
    return vq_folder_rename_active() ? fold_kb_page : fold_pin_page;
}

void vq_folder_kb_reset_pin(void) { fold_pin_page = 1; }

/* Clipboard paste target for folder rename (PIN entry never offers paste). */
void vq_folder_clip_apply(const char *text)
{
    if(!vq_folder_rename_active() || !text) return;
    kb_telex_end(&fold_telex);
    for(const char *p = text; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if(c == '\n' || c == '\r' || c == '\t') c = ' ';
        if(c < 32 || c == '/') continue;
        vq_folder_rename_key((char)c);
    }
    shell_dirty = 1;
}

void vq_folder_kb_key(const struct kb_key *k)
{
    if(!k)
        return;
    if(vq_folder_rename_active()) {
        switch(k->code) {
        case K_SHIFT:
            fold_kb_shift = !fold_kb_shift;
            break;
        case K_PAGE:
            fold_kb_page = !fold_kb_page;
            kb_telex_end(&fold_telex);
            break;
        case K_LANG: {
            fold_telex.active = !fold_telex.active;
            kb_telex_end(&fold_telex);
            FILE *f = fopen("/opt/state/kb_vi", "w");
            if(f) { fprintf(f, "%d\n", fold_telex.active); fclose(f); }
            break;
        }
        case K_CHAR: {
            char c = k->label[0];
            if(fold_kb_shift && c >= 'a' && c <= 'z')
                c = (char)(c - 32);
            fold_kb_shift = 0;
            if(fold_telex.active)
                kb_telex_key(&fold_telex, fold_name, &fold_name_len,
                             (int)sizeof(fold_name) - 1, c);
            else
                vq_folder_rename_key(c);
            break;
        }
        case K_SPACE:
            kb_telex_end(&fold_telex);
            vq_folder_rename_key(' ');
            break;
        case K_BACK:
            if(fold_telex.active)
                kb_telex_backspace(&fold_telex, fold_name, &fold_name_len,
                                   (int)sizeof(fold_name) - 1);
            else
                vq_folder_rename_back();
            break;
        case K_ENTER:
            kb_telex_end(&fold_telex);
            vq_folder_rename_done();
            return;
        default:
            break;
        }
    } else {
        switch(k->code) {
        case K_PAGE:
            fold_pin_page = !fold_pin_page;
            break;
        case K_CHAR:
            if(k->label[0] >= '0' && k->label[0] <= '9')
                vq_folder_pin_key(k->label[0]);
            break;
        case K_BACK:
            vq_folder_pin_back();
            return;
        default:
            break;
        }
    }
    shell_dirty = 1;
}

int vq_folder_pin_active(void)
{
    return vq_folder_open >= 0 && (!vq_folder_unlocked || fold_mode == 2);
}

static void folder_back_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    shell_screen = S_HOME;
    shell_dirty = 1;
}

static void folder_setpin_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    if(vq_folder_locked(vq_folder_open)) {
        vq_folder_set_pin(vq_folder_open, NULL);
        vq_folder_unlocked = 1;
    } else {
        fold_mode = 2;
        fold_pin_len = 0;
        fold_bad = 0;
        fold_pin_page = 1;
    }
    shell_dirty = 1;
}

static void folder_rename_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    snprintf(fold_name, sizeof(fold_name), "%s", vq_folder_name(vq_folder_open));
    fold_name_len = (int)strlen(fold_name);
    fold_mode = 3;
    fold_kb_reset(0);
    shell_dirty = 1;
}

static void folder_dissolve_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    vq_folder_dissolve(vq_folder_open);
    shell_screen = S_HOME;
    shell_dirty = 1;
}

void vq_folder_begin_rename(int fi)
{
    if(fi < 0 || fi >= vq_folder_count()) return;
    vq_folder_open = fi;
    vq_folder_unlocked = 1;
    snprintf(fold_name, sizeof(fold_name), "%s", vq_folder_name(fi));
    fold_name_len = (int)strlen(fold_name);
    fold_mode = 3;
    fold_kb_reset(0);
    shell_screen = S_FOLDER;
    shell_dirty = 1;
}

void vq_folder_begin_setpin(int fi)
{
    if(fi < 0 || fi >= vq_folder_count()) return;
    vq_folder_open = fi;
    if(vq_folder_locked(fi)) {
        vq_folder_set_pin(fi, NULL);
        vq_folder_unlocked = 1;
        fold_mode = 0;
        shell_toast("Đã bỏ mật khẩu");
    } else {
        vq_folder_unlocked = 0;
        fold_mode = 2;
        fold_pin_len = 0;
        fold_bad = 0;
        fold_pin_page = 1;
    }
    shell_screen = S_FOLDER;
    shell_dirty = 1;
}

void vq_folder_clear_name(void)
{
    fold_name[0] = 0;
    fold_name_len = 0;
    shell_dirty = 1;
}

static void folder_clear_tap(vqe_node_t *n, void *u)
{
    (void)n;
    (void)u;
    vq_folder_clear_name();
}

/* VQE-native keyboard for the folder rename/PIN screens. kb_draw() paints
 * through nova-ui straight onto the DRM buffer, which the VQE present then
 * overwrites - the keys never appeared. Same geometry as kb_hit() (used by
 * the tap handler), drawn as nodes like the Wi-Fi keyboard. */
static void folder_kb_draw(vqe_node_t *root)
{
    int page = vq_folder_kb_page();
    struct kb_geo g;
    kb_layout(page, SDP(24), vq_folder_rename_active() ? 1 : 0, &g);
    vq_kb_draw_geo(root, &g, page, fold_kb_shift, NULL);
}

vqe_node_t *vq_build_folder(vqe_node_t *root)
{
    const shell_pal_t *P = pal();
    /* Dimmed wallpaper behind the glass card, like the reference. */
    vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 255, 0);
    wallpaper_dim(root, 170);
    vq_status_bar(root, 0);
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;

    int bd = SDP(30);
    vq_fill(root, SDP(16), SDP(44), bd, bd, card, 255, bd / 2);
    vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
            SDP(44) + (bd - SDP(14)) / 2, SDP(14), P->ink);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
        vqe_node_set_tap(hit, folder_back_tap, NULL);
    }
    vqe_node_t *t = vq_lab(root, vq_folder_name(vq_folder_open), SDP(21),
                            C(0xFFFFFF), VQE_TEXT_CENTER);
    vq_text_in(t, 0, SDP(84), SW(), SDP(32), VQE_TEXT_CENTER);

    if(fold_mode == 3) {
        /* Inline rename field: a glass pill under the title, OS keyboard. */
        int fw = SW() * 72 / 100;
        int fx = SW() / 2 - fw / 2;
        int fy = SH() * 30 / 100;
        int fh = SDP(52);
        vq_fill(root, fx, fy, fw, fh,
                shell_theme_dark ? C(0x000000) : C(0xFFFFFF),
                shell_theme_dark ? 140 : 220, fh / 2);
        vqe_node_t *in = vq_lab(root, fold_name, SDP(16),
                                shell_theme_dark ? C(0xFFFFFF) : P->ink,
                                VQE_TEXT_LEFT);
        vq_text_in(in, fx + SDP(20), fy, fw - SDP(64), fh, VQE_TEXT_LEFT);
        int cb = SDP(30);
        vq_fill(root, fx + fw - cb - SDP(10), fy + (fh - cb) / 2, cb, cb,
                shell_theme_dark ? C(0xFFFFFF) : C(0x000000),
                shell_theme_dark ? 60 : 30, cb / 2);
        vqe_node_t *cx = vq_lab(root, "×", SDP(16),
                                shell_theme_dark ? C(0xFFFFFF) : P->ink,
                                VQE_TEXT_CENTER);
        vq_text_in(cx, fx + fw - cb - SDP(10), fy + (fh - cb) / 2, cb, cb,
                   VQE_TEXT_CENTER);
        vqe_node_set_tap(cx, folder_clear_tap, NULL);
        folder_kb_draw(root);
        return root;
    }

    if(vq_folder_pin_active()) {
        vqe_node_t *msg = vq_lab(root, fold_bad ? "Sai mật khẩu - thử lại"
                               : fold_mode == 2 ? "Nhập mật khẩu mới"
                                                : "Nhập mật khẩu thùng chứa",
                                 SDP(15), fold_bad ? P->danger : P->ink2,
                                 VQE_TEXT_CENTER);
        vq_text_in(msg, 0, SH() * 30 / 100, SW(), SDP(26), VQE_TEXT_CENTER);
        int dot = SDP(14), gap = SDP(18);
        int total = 4 * dot + 3 * gap;
        int dx = SW() / 2 - total / 2;
        for(int i = 0; i < 4; i++) {
            int r = dot / 2;
            int cx = dx + i * (dot + gap) + r, cy = SH() * 36 / 100;
            if(i < fold_pin_len)
                vq_fill(root, cx - r, cy - r, dot, dot,
                        fold_bad ? P->danger : P->accent, 255, r);
            else
                vq_fill(root, cx - r, cy - r, dot, dot, P->ink3, 120, r);
        }
        folder_kb_draw(root);
        return root;
    }

    /* unlocked: glass card over the dimmed wallpaper, folder's apps inside */
    const char *ids[16];
    int n = vq_folder_apps(vq_folder_open, ids, 16);
    int cols = 4;
    int plate = SDP(56);
    int cardx = SDP(20), cardw = SW() - 2 * SDP(20);
    int cardy = SDP(140);
    int rows = (n + cols - 1) / cols;
    if(rows < 2) rows = 2;
    int cardh = SDP(24) + rows * SDP(104);
    vq_fill(root, cardx, cardy, cardw, cardh,
            shell_theme_dark ? C(0x14161C) : C(0xFFFFFF),
            shell_theme_dark ? 165 : 120, SDP(28));
    int pitch = (cardw - 2 * SDP(16)) / cols;
    int margin = cardx + SDP(16) + (pitch - plate) / 2;
    vqe_color_t fink = shell_theme_dark ? C(0xFFFFFF) : P->ink;
    for(int k = 0; k < n; k++) {
        int ai = app_find(ids[k]);
        int col = k % cols, row = k / cols;
        int x = margin + col * pitch;
        int y = cardy + SDP(20) + row * SDP(104);
        if(ai < 0)
            continue;
        if(vq_app_has_icon(ai)) {
            vq_app_icon(root, ai, x, y, plate, C(0xFFFFFF));
        } else {
            vq_app_plate(root, ai, x, y, plate);
            vq_app_icon(root, ai, x + SDP(8), y + SDP(8), plate - SDP(16), P->ink);
        }
        vqe_node_t *cell = vq_nd(root);
        vq_box(cell, x - SDP(4), y - SDP(4), plate + SDP(8), plate + SDP(8));
        vqe_node_set_tap(cell, vq_app_tap, (void *)(intptr_t)ai);
        char lbl[64];
        vq_short_label(apps[ai].name, lbl, sizeof(lbl), 12);
        vqe_node_t *lb = vq_lab(root, lbl, SDP(11), fink,
                                VQE_TEXT_CENTER);
        vq_text_in(lb, x - SDP(10), y + plate + SDP(2), plate + SDP(20),
                   SDP(18), VQE_TEXT_CENTER);
    }

    /* folder actions */
    int by = SH() - SDP(96);
    int bw = (SW() - SDP(48) - 2 * SDP(12)) / 3;
    vq_fill(root, SDP(24), by, bw, SDP(44), card, 255, SDP(22));
    vqe_node_t *b0 = vq_lab(root, "Đổi tên", SDP(13), P->ink, VQE_TEXT_CENTER);
    vq_text_in(b0, SDP(24), by, bw, SDP(44), VQE_TEXT_CENTER);
    vqe_node_set_tap(b0, folder_rename_tap, NULL);
    vq_fill(root, SDP(36) + bw, by, bw, SDP(44), card, 255, SDP(22));
    vqe_node_t *b1 = vq_lab(root,
        vq_folder_locked(vq_folder_open) ? "Bỏ mật khẩu" : "Đặt mật khẩu",
        SDP(13), P->ink, VQE_TEXT_CENTER);
    vq_text_in(b1, SDP(36) + bw, by, bw, SDP(44), VQE_TEXT_CENTER);
    vqe_node_set_tap(b1, folder_setpin_tap, NULL);
    vq_fill(root, SDP(48) + 2 * bw, by, bw, SDP(44), card, 255, SDP(22));
    vqe_node_t *b2 = vq_lab(root, "Giải tán", SDP(13), P->danger,
                            VQE_TEXT_CENTER);
    vq_text_in(b2, SDP(48) + 2 * bw, by, bw, SDP(44), VQE_TEXT_CENTER);
    vqe_node_set_tap(b2, folder_dissolve_tap, NULL);

    vq_toast(root);
    return root;
}

int vq_settings_sub;
int vq_settings_from = S_HOME;
vqe_node_t *settings_view;

vqe_node_t *vq_build_settings(vqe_node_t *root)
{
    const shell_pal_t *P = pal();

    if(vq_settings_sub == 10)
        return vq_build_home_settings(root);
    if(vq_settings_sub == 11)
        return vq_build_datetime_settings(root);
    if(vq_settings_sub == 12)
        return vq_build_dev_settings(root);
    if(vq_settings_sub == 13)
        return vq_build_bt(root);
    if(vq_settings_sub == 14)
        return vq_build_tz_settings(root);
    if(vq_settings_sub == 15)
        return vq_build_accessibility(root);
    if(vq_settings_sub == 16)
        return vq_build_widget_picker(root);
    if(vq_settings_sub)
        return vq_build_wifi(root);

    /* Settings list sits on the sheet background; the dark theme matches the
     * reference with a black page and neutral grouped cards. */
    if(shell_theme_dark)
        vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 255, 0);
    vqe_color_t card_col = shell_theme_dark ? C(0x1C1C1E) : P->card;
    vq_status_bar(root, 1);

    /* header: round back button, centred title, search row */
    int bd = SDP(30);
    vq_fill(root, SDP(16), SDP(44), bd, bd, card_col, 255, bd / 2);
    vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
            SDP(44) + (bd - SDP(14)) / 2, SDP(14), P->ink);
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_BACK);
    }

    vqe_node_t *title = vq_lab(root, "Cài đặt", SDP(17), P->ink,
                               VQE_TEXT_CENTER);
    vq_text_in(title, 0, SDP(56), SW(), SDP(30), VQE_TEXT_CENTER);

    vq_icon(root, shell_icon_cp("search"), SDP(42), SDP(112), SDP(13),
            P->accent);
    vqe_node_t *ph = vq_lab(root, "Tìm kiếm cài đặt", SDP(13), P->ink2,
                            VQE_TEXT_LEFT);
    vq_text_in(ph, SDP(64), SDP(106), SW() - SDP(88), SDP(26),
               VQE_TEXT_LEFT);

    /* Everything below the header scrolls, like an Android preference list. */
    int top = SDP(134);
    vqe_node_t *sl = vq_nd(root);
    vq_box(sl, 0, top, SW(), SH() - top);
    sl->flags |= VQE_FLAG_SCROLL;
    settings_view = sl;

    /* one grouped card for the whole list */
    int cw = SW() - SDP(32);
    int x = SDP(16);
    int y = 0;
    vq_fill(sl, x, y, cw, SDP(576 + 72 + 96 + 48), card_col, 255, SDP(18));

    int ry = y;
    char rotv[16];
    snprintf(rotv, sizeof(rotv), "%d°", nv_rotation());
    char bp[16];
    snprintf(bp, sizeof(bp), "%d%%",
             (shell_bright - 40) * 100 / (4095 - 40));
    char volv[16];
    snprintf(volv, sizeof(volv), "%d%%", shell_volume);
    char bt[40];
    batt_text(bt, sizeof(bt));
    const char *cpu = shell_cpu_mode == 1 ? "Hiệu năng cao" :
                      shell_cpu_mode == 2 ? "Tiết kiệm pin" : "Cân bằng";

    ry = set_head(sl, x, cw, ry, "Hiển thị");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "theme", 0x5F6368,
                 "Chế độ tối", NULL, NULL, 1, shell_theme_dark, 0,
                 A_THEME, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "rotate", 0x2A8FA8,
                 "Xoay màn hình", NULL, rotv, 0, 0, 1, A_ROTATE, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "sun", 0xE37400,
                 "Độ sáng", NULL, bp, 0, 0, 1, A_BRIGHT, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "volume", 0x1A73E8,
                 "Âm lượng", NULL, volv, 0, 0, 1, A_VOLUME, 1);

    ry = set_head(sl, x, cw, ry, "Kết nối");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "wifi", 0x2A8FA8,
                 "Wi-Fi", NULL,
                 shell_wifi_on() == 1 ? "Đang bật" : "Tắt",
                 0, 0, 1, A_WIFI_PAGE, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "bluetooth", 0x1A73E8,
                 "Bluetooth", NULL, vq_bt_up() ? "Đang bật" : "Tắt",
                 0, 0, 1, A_BT_SCREEN, 1);

    ry = set_head(sl, x, cw, ry, "Hệ thống");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "bolt", 0x1E8E3E,
                 "Pin", NULL, bt, 0, 0, 1, A_BATINFO, 1);

    ry = set_head(sl, x, cw, ry, "Màn hình chính");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "home", 0x8158C8,
                 "Màn hình chính", NULL, NULL, 0, 0, 1, A_HOME_SETTINGS, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "clock", 0xE37400,
                 "Ngày & giờ", NULL, NULL, 0, 0, 1, A_DT_SETTINGS, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "settings", 0x8A78D8,
                 "Trợ năng", NULL, NULL, 0, 0, 1, A_ACC_SCREEN, 0);
    set_row(sl, x, ry, cw, SET_ROW_H, "settings", 0x5F6368,
            "Tùy chọn nhà phát triển", NULL, NULL, 0, 0, 1, A_DEV_SETTINGS, 1);

    ry = set_head(sl, x, cw, ry, "Hiệu năng");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "chip", 0xD93025,
                 "Chế độ CPU", NULL, cpu, 0, 0, 1, A_CPU, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "vibration", 0x8A78D8,
                 "Phản hồi rung", NULL, NULL, 1, shell_haptics, 0,
                 A_HAPTIC, 0);
    set_row(sl, x, ry, cw, SET_ROW_H, "power", 0x5F6368,
            "Ngủ sâu", NULL, NULL, 1, shell_deepsleep, 0, A_DEEP, 1);

    /* footer card: about this build */
    int fy = y + SDP(576 + 72 + 96 + 48) + SDP(12);
    vq_fill(sl, SDP(28), fy, SW() - SDP(56), SET_ROW_H, card_col, 255,
            SDP(18));
    set_row(sl, SDP(28), fy, SW() - SDP(56), SET_ROW_H, "info",
            0x1A73E8, "Về NovaLinux", NULL, "NovaLinux violet",
            0, 0, 1, A_INFO, 1);
    /* Bottom breathing room for the scrolled list. */
    vq_fill(sl, 0, fy + SET_ROW_H, SW(), SDP(20), C(0), 0, 0);

    vq_toast(root);
    return root;
}

/* ---------- session ---------- */
/* ---------- app detail (S_APPINFO) ---------- */
int vq_appinfo_ai = -1;

static long long path_size(const char *p)
{
	struct stat st;
	if(lstat(p, &st) != 0) return 0;
	if(!S_ISDIR(st.st_mode)) return (long long)st.st_size;
	DIR *d = opendir(p);
	if(!d) return 0;
	long long t = 0;
	struct dirent *de;
	while((de = readdir(d))) {
		if(!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
		char c[700];
		snprintf(c, sizeof(c), "%s/%s", p, de->d_name);
		t += path_size(c);
	}
	closedir(d);
	return t;
}

static void conf_value(const char *path, const char *key, char *out, size_t n)
{
	out[0] = 0;
	FILE *f = fopen(path, "r");
	if(!f) return;
	char line[256];
	size_t kl = strlen(key);
	while(fgets(line, sizeof(line), f)) {
		if(!strncmp(line, key, kl) && line[kl] == '=') {
			char *v = line + kl + 1;
			char *nl = strchr(v, '\n');
			if(nl) *nl = 0;
			snprintf(out, n, "%s", v);
			break;
		}
	}
	fclose(f);
}

static void fmt_epoch(long long epoch, char *out, size_t n)
{
	if(epoch <= 0) { snprintf(out, n, "-"); return; }
	time_t t = (time_t)epoch;
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(out, n, "%02d/%02d/%04d %02d:%02d",
		 tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900, tm.tm_hour, tm.tm_min);
}

static void fmt_bytes(long long b, char *out, size_t n)
{
	if(b >= 1024LL * 1024 * 1024) snprintf(out, n, "%.1f GB", (double)b / (1024.0*1024*1024));
	else if(b >= 1024 * 1024) snprintf(out, n, "%.1f MB", (double)b / (1024.0*1024));
	else if(b >= 1024) snprintf(out, n, "%lld KB", b / 1024);
	else snprintf(out, n, "%lld B", b);
}

static int manifest_perms(const char *dir, char out[][48], int max)
{
	char path[560];
	snprintf(path, sizeof(path), "%s/manifest.json", dir);
	FILE *f = fopen(path, "r");
	if(!f) return 0;
	static char buf[16384];
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	char *k = strstr(buf, "\"permissions\"");
	if(!k) return 0;
	char *lb = strchr(k, '[');
	char *rb = lb ? strchr(lb, ']') : NULL;
	if(!lb || !rb) return 0;
	int c = 0;
	char *q = lb;
	while(c < max) {
		char *s = strchr(q, '"');
		if(!s || s >= rb) break;
		char *e = strchr(s + 1, '"');
		if(!e || e > rb) break;
		int len = (int)(e - s - 1);
		if(len > 0 && len < 47) {
			memcpy(out[c], s + 1, len);
			out[c][len] = 0;
			c++;
		}
		q = e + 1;
	}
	return c;
}

static const char *perm_group(const char *perm)
{
	if(strstr(perm, "location")) return "Vị trí";
	if(strstr(perm, "storage") || strstr(perm, "file")) return "Lưu trữ";
	if(strstr(perm, "phone") || strstr(perm, "call") || strstr(perm, "telephony"))
		return "Điện thoại";
	if(strstr(perm, "sms") || strstr(perm, "message") || strstr(perm, "contact"))
		return "Tin nhắn & danh bạ";
	return "Quyền khác";
}

vqe_node_t *vq_build_appinfo(vqe_node_t *root)
{
	const shell_pal_t *P = pal();
	if(vq_appinfo_ai < 0 || vq_appinfo_ai >= napps) vq_appinfo_ai = 0;
	struct sapp *a = &apps[vq_appinfo_ai];
	int sysapp = !strcmp(a->exec, "@builtin");
	char dir[520], conf[560];
	snprintf(dir, sizeof(dir), "/opt/apps/%s", a->id);
	snprintf(conf, sizeof(conf), "%s/app.conf", dir);

	if(shell_theme_dark) vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 255, 0);
	vqe_color_t card_col = shell_theme_dark ? C(0x1C1C1E) : P->card;

	int bd = SDP(30);
	vq_fill(root, SDP(16), SDP(44), bd, bd, card_col, 255, bd / 2);
	vq_icon(root, shell_icon_cp("back"), SDP(16) + (bd - SDP(14)) / 2,
		SDP(44) + (bd - SDP(14)) / 2, SDP(14), P->ink);
	{
		vqe_node_t *hit = vq_nd(root);
		vq_box(hit, SDP(8), SDP(36), SDP(46), SDP(46));
		vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_APP_BACK);
	}
	vqe_node_t *title = vq_lab(root, "Thông tin ứng dụng", SDP(17), P->ink,
				   VQE_TEXT_CENTER);
	vq_text_in(title, 0, SDP(56), SW(), SDP(30), VQE_TEXT_CENTER);

	int top = SDP(100);
	vqe_node_t *sl = vq_nd(root);
	vq_box(sl, 0, top, SW(), SH() - top);
	sl->flags |= VQE_FLAG_SCROLL;
	appinfo_view = sl;

	int cw = SW() - SDP(32), x = SDP(16), y = SDP(8);
	int rh = SDP(54);

	/* app card */
	int ps = SDP(48);
	vq_fill(sl, x, y, cw, SDP(76), card_col, 255, SDP(18));
	vq_fill(sl, x + SDP(16), y + SDP(14), ps, ps, C(vq_tint(a->name)), 255, SDP(14));
	vq_app_icon(sl, vq_appinfo_ai, x + SDP(16) + (ps - SDP(26)) / 2,
		    y + SDP(14) + (ps - SDP(26)) / 2, SDP(26), C(0xFFFFFF));
	vqe_node_t *nl = vq_lab(sl, a->name, SDP(16), P->ink, VQE_TEXT_LEFT);
	vq_text_in(nl, x + SDP(76), y + SDP(14), cw - SDP(92), SDP(26), VQE_TEXT_LEFT);
	vqe_node_t *pl = vq_lab(sl, a->id, SDP(11), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(pl, x + SDP(76), y + SDP(40), cw - SDP(92), SDP(18), VQE_TEXT_LEFT);
	y += SDP(88);

	/* info card */
	char ver[32] = "-", src[160] = "", upd[40] = "";
	char when[40] = "-", size[32] = "-";
	conf_value(conf, "VERSION", ver, sizeof(ver));
	conf_value(conf, "SOURCE", src, sizeof(src));
	conf_value(conf, "UPDATED", upd, sizeof(upd));
	struct stat st;
	if(stat(dir, &st) == 0) {
		char t[40];
		fmt_epoch((long long)st.st_mtime, t, sizeof(t));
		snprintf(when, sizeof(when), "%s", t);
	}
	if(!upd[0]) snprintf(upd, sizeof(upd), "%s", when);
	fmt_bytes(path_size(dir), size, sizeof(size));
	if(!src[0]) snprintf(src, sizeof(src), "%s", sysapp ? "Hệ thống" : "Tải xuống");
	if(sysapp) {
		snprintf(when, sizeof(when), "%s", "-");
		snprintf(upd, sizeof(upd), "%s", "-");
	}

	int n = 6;
	vq_fill(sl, x, y, cw, n * rh, card_col, 255, SDP(18));
	int ry = y;
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Mã phiên bản", NULL, ver, 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x1A73E8, "Package", NULL, a->id, 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x1E8E3E, "Cài đặt lúc", NULL, when, 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0xE37400, "Cập nhật lần cuối", NULL, upd, 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x8158C8, "Nguồn cài đặt", NULL, src, 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x2A8FA8, "Dung lượng", NULL, size, 0, 0, 0, 0, 1);
	y += n * rh + SDP(10);

	/* permissions */
	char perms[32][48];
	int np = manifest_perms(dir, perms, 32);
	vqe_node_t *plb = vq_lab(sl, "QUYỀN ỨNG DỤNG", SDP(11), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(plb, x + SDP(6), y, cw, SDP(18), VQE_TEXT_LEFT);
	y += SDP(22);
	static const char *GRP[] = { "Vị trí", "Lưu trữ", "Điện thoại", "Tin nhắn & danh bạ", "Quyền khác" };
	int counts[5] = { 0, 0, 0, 0, 0 };
	for(int i = 0; i < np; i++) {
		const char *g = perm_group(perms[i]);
		for(int k = 0; k < 5; k++)
			if(!strcmp(g, GRP[k])) counts[k]++;
	}
	int ng = 0, gr = 0;
	for(int k = 0; k < 5; k++)
		if(counts[k]) { ng++; }
	if(!ng) {
		vq_fill(sl, x, y, cw, rh, card_col, 255, SDP(18));
		set_row(sl, x, y, cw, rh, "settings", 0x5F6368, "Không khai báo quyền",
			NULL, NULL, 0, 0, 0, 0, 1);
		y += rh;
	} else {
		vq_fill(sl, x, y, cw, ng * rh, card_col, 255, SDP(18));
		gr = y;
		for(int k = 0; k < 5; k++) {
			if(!counts[k]) continue;
			char val[24];
			snprintf(val, sizeof(val), "%d quyền", counts[k]);
			gr = set_row(sl, x, gr, cw, rh, "settings", 0x1E8E3E,
				     GRP[k], NULL, val, 0, 0, 1, 0, (--ng == 0));
		}
		y += (ng ? ng : 1) * rh;
	}
	y += SDP(10);

	/* options */
	vqe_node_t *olb = vq_lab(sl, "TUỲ CHỌN", SDP(11), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(olb, x + SDP(6), y, cw, SDP(18), VQE_TEXT_LEFT);
	y += SDP(22);
	int unk = nv_read_int("/opt/state/unknown_sources", 1) != 0;
	int no = 5;
	vq_fill(sl, x, y, cw, no * rh, card_col, 255, SDP(18));
	ry = y;
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x1A73E8,
		     "Cài từ nguồn không xác định", NULL, NULL,
		     1, unk, 0, A_UNKNOWN_SRC, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Tự khởi chạy",
		     "Mở ứng dụng khi khởi động máy", "Chưa hỗ trợ", 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Thông báo trong ứng dụng",
		     NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Toàn màn hình",
		     NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Làm mờ xem trước Gần đây",
		     NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 1);
	y += no * rh + SDP(10);

	/* advanced */
	vqe_node_t *alb = vq_lab(sl, "NÂNG CAO", SDP(11), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(alb, x + SDP(6), y, cw, SDP(18), VQE_TEXT_LEFT);
	y += SDP(22);
	int na = 4;
	vq_fill(sl, x, y, cw, na * rh, card_col, 255, SDP(18));
	ry = y;
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Xoá mặc định",
		     NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Dữ liệu dùng tháng này",
		     NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "CPU đã dùng",
		     NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 0);
	ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Pin đã dùng",
		     NULL, "Chưa hỗ trợ", 0, 0, 0, 0, 1);
	y += na * rh + SDP(10);

	/* actions */
	int nact = sysapp ? 1 : 2;
	vq_fill(sl, x, y, cw, nact * rh, card_col, 255, SDP(18));
	ry = y;
	if(!sysapp)
		ry = set_row(sl, x, ry, cw, rh, "settings", 0xF06A5E, "Gỡ cài đặt",
			     "Xoá ứng dụng và dữ liệu", NULL, 0, 0, 1,
			     A_APP_UNINSTALL, 0);
	if(!sysapp)
		set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Đóng",
			NULL, NULL, 0, 0, 0, A_APP_BACK, 1);
	else
		set_row(sl, x, ry, cw, rh, "settings", 0x5F6368, "Đóng",
			NULL, NULL, 0, 0, 0, A_APP_BACK, 1);
	y += nact * rh + SDP(24);

	vq_status_bar(root, shell_theme_dark);
	return root;
}

void shell_attach(vqe_display_t *d)
{
    g_disp = d;
}

vqe_node_t *vq_root(void) { return g_root; }

void shell_rebuild(void)
{
    qeaf_forget_all();
    vq_apply_theme();
    cc_reset_nodes();

    vqg_sheet_t *ns = vqg_sheet_new();
    if(!ns) {
        shell_dirty = 0;
        return;
    }
    vqe_node_set_flow(ns, VQE_FLOW_NONE, VQE_ALIGN_START,
                      VQE_ALIGN_START, 0);
    vqe_node_set_pad(ns, 0);
    apps_view = NULL;
    settings_view = NULL;

    switch(shell_screen) {
    case S_LOCK:     vq_build_lock(ns);     break;
    case S_HOME:     vq_build_home(ns);     break;
    case S_APPS:     vq_build_apps(ns);     break;
    case S_CONTROL:  vq_build_control(ns);  break;
    case S_RECENTS:  vq_build_recents(ns);  break;
    case S_SETTINGS: vq_build_settings(ns); break;
    case S_OOBE:     vq_build_oobe(ns);     break;
    case S_APPINFO:  vq_build_appinfo(ns);  break;
    case S_FOLDER:   vq_build_folder(ns);   break;
    case S_POWER:    vq_build_power(ns);    break;
    default:         vq_build_home(ns);     break;
    }

    vqg_sheet_present(ns);

    /* The sheet canvas repaints its own colour; override it so the root fill
     * is either the wanted colour (settings) or absent (wallpaper screens,
     * whose first child already covers the whole display). */
    int ww = 0, wh = 0;
    switch(shell_screen) {
    case S_SETTINGS:
        ns->style.bg = pal()->sheet;
        ns->style.bg_opa = 255;
        break;
    case S_POWER:
        ns->style.bg = pal()->sheet;
        ns->style.bg_opa = 255;
        break;
    case S_LOCK: case S_HOME: case S_APPS: case S_CONTROL: case S_RECENTS:
        if(shell_wallpaper(&ww, &wh)) ns->style.bg_opa = 0;
        break;
    case S_OOBE:
        ns->style.bg_opa = 0;
        break;
    default:
        break;
    }

    if(g_disp) vqe_display_set_root(g_disp, ns);
    vq_shell_overlays(ns);
    if(g_root) vqg_sheet_dismiss(g_root);
    else {
        vqg_sheet_t *first = vqg_sheet_current();
        if(first && first != ns) vqg_sheet_dismiss(first);
    }
    g_root = ns;
    shell_dirty = 0;
}
