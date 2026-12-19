/* System Phone app — light Material dialer matching the reference template:
 * warm-white background, soft rounded pill keys (digits + letters), green
 * call pill, dotted dialpad pill, backspace pill and a Calls/Contacts bottom
 * navigation pill.  NovaLinux has no QMI telephony service yet, so placing a
 * call shows an honest toast instead of blocking; the keypad/contact tabs and
 * number entry are fully interactive.
 */
#include "shell_vq.h"
#include "screens.h"
#include "feedback_vq.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char phone_num[32];
static int phone_len;
static int phone_tab;          /* 0 = Calls/dialer, 1 = Contacts */

typedef struct {
    int x0, y0, bw, bh, gx, gy;
    int kh;
    int num_y, num_h;
    int act_y, act_h;
    int nav_x, nav_y, nav_w, nav_h;
    int handle_y;
    int landscape;
} phone_geo_t;

static void phone_geo(phone_geo_t *g)
{
    memset(g, 0, sizeof(*g));
    g->landscape = SW() > SH();
    if(g->landscape) {
        g->bw = SDP(38) * 104 / 56;
        g->bh = SDP(38);
        if(g->bw > SDP(110)) g->bw = SDP(110);
        g->gx = SDP(8);
        g->gy = SDP(5);
        g->kh = 4 * g->bh + 3 * g->gy;
        g->x0 = (SW() - (3 * g->bw + 2 * g->gx)) / 2;
        g->y0 = SDP(66);
        g->num_y = SDP(32);
        g->num_h = SDP(30);
        g->act_y = g->y0 + g->kh + SDP(6);
        g->act_h = g->bh;
        g->handle_y = SDP(10);
        g->nav_w = SDP(220);
        g->nav_h = SDP(38);
        g->nav_x = (SW() - g->nav_w) / 2;
        g->nav_y = SH() - g->nav_h - SDP(10);
    } else {
        int gap = SDP(10);
        int mx = SDP(14);
        g->bw = (SW() - 2 * mx - 2 * gap) / 3;
        g->bh = g->bw * 54 / 100;
        g->gx = gap;
        g->gy = SDP(8);
        g->kh = 4 * g->bh + 3 * g->gy;
        g->x0 = mx;
        g->y0 = SDP(148);
        g->num_y = SDP(66);
        g->num_h = SDP(54);
        g->act_y = g->y0 + g->kh + SDP(16);
        g->act_h = g->bh;
        g->handle_y = SDP(32);
        g->nav_w = SDP(232);
        g->nav_h = SDP(62);
        g->nav_x = (SW() - g->nav_w) / 2;
        g->nav_y = SH() - g->nav_h - SDP(48);
    }
}

void vq_phone_open(void)
{
    phone_tab = 0;
    phone_len = 0;
    phone_num[0] = 0;
    recent_push("phone");
    shell_screen = S_PHONE;
    shell_dirty = 1;
}

#ifdef NOVA_SHELL_HOST
void vq_phone_host_number(const char *num)
{
    phone_tab = 0;
    snprintf(phone_num, sizeof(phone_num), "%s", num ? num : "");
    phone_len = (int)strlen(phone_num);
}

int vq_phone_host_test(void)
{
    int fails = 0;
    phone_geo_t g;
    phone_geo(&g);
    phone_tab = 0;
    phone_len = 0;
    phone_num[0] = 0;
    /* Tap 1 (row0 col0), 5 (row1 col1), 0 (row3 col1). */
    const int taps[3][2] = { { 0, 0 }, { 1, 1 }, { 3, 1 } };
    for(int k = 0; k < 3; k++) {
        int cx = g.x0 + taps[k][1] * (g.bw + g.gx) + g.bw / 2;
        int cy = g.y0 + taps[k][0] * (g.bh + g.gy) + g.bh / 2;
        vq_phone_tap(cx, cy);
    }
    if(strcmp(phone_num, "150")) fails++;
    /* Backspace pill (action row col2) removes the last digit. */
    int bxc = g.x0 + 2 * (g.bw + g.gx) + g.bw / 2;
    int byc = g.act_y + g.act_h / 2;
    vq_phone_tap(bxc, byc);
    if(strcmp(phone_num, "15")) fails++;
    /* Calls / Contacts nav pill toggles the tab and back. */
    int half = g.nav_w / 2;
    vq_phone_tap(g.nav_x + half + half / 2, g.nav_y + g.nav_h / 2);
    if(phone_tab != 1) fails++;
    vq_phone_tap(g.nav_x + half / 2, g.nav_y + g.nav_h / 2);
    if(phone_tab != 0) fails++;
    /* Dialing with a number must not crash and clears/keeps state sanely. */
    vq_phone_tap(g.x0 + (g.bw + g.gx) + g.bw / 2, g.act_y + g.act_h / 2);
    phone_len = 0;
    phone_num[0] = 0;
    return fails;
}
#endif

static int in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static void phone_nav_pill(vqe_node_t *root, const phone_geo_t *g)
{
    int r = g->nav_h * 38 / 100;
    if(r < 4) r = 4;
    vqe_node_t *n = vq_fill(root, g->nav_x, g->nav_y, g->nav_w, g->nav_h,
                            C(0xFCFCFA), 255, r);
    if(n) {
        n->style.border = C(0xE6E6E2);
        n->style.border_opa = 255;
        n->style.border_w = SDP(1) < 1 ? 1 : (int16_t)SDP(1);
        n->style.shadow_opa = 32;
        n->style.shadow_w = SDP(9);
        n->style.shadow_dy = SDP(2);
    }
    int half = g->nav_w / 2;
    int isz = SDP(24);
    int lpx = SDP(12);
    for(int i = 0; i < 2; i++) {
        int active = (phone_tab == i);
        vqe_color_t col = active ? C(0x171717) : C(0x9A9A9A);
        int cx = g->nav_x + (i == 0 ? half / 2 : half + half / 2);
        uint32_t cp = shell_icon_cp(i == 0 ? "phone" : "contacts");
        vq_icon(root, cp, cx - isz / 2, g->nav_y + SDP(7), isz, col);
        const char *lbl = i == 0 ? "Calls" : "Contacts";
        vqe_node_t *t = vq_lab(root, lbl, lpx, col, VQE_TEXT_CENTER);
        if(t) {
            int lh = t->font ? vqe_font_line_height(t->font) : lpx;
            vq_text_in(t, cx - half / 2, g->nav_y + g->nav_h - lh - SDP(7),
                       half, lh, VQE_TEXT_CENTER);
        }
    }
}

static void phone_dialer(vqe_node_t *root, const phone_geo_t *g)
{
    static const char *digits[12] = { "1", "2", "3", "4", "5", "6",
                                      "7", "8", "9", "*", "0", "#" };
    static const char *subs[12] = { "", "ABC", "DEF", "GHI", "JKL", "MNO",
                                    "PQRS", "TUV", "WXYZ", ",", "+", ";" };
    if(phone_len > 0) {
        int px = g->landscape ? SDP(20) : SDP(30);
        vqe_node_t *n = vq_lab(root, phone_num, px, C(0x171717),
                               VQE_TEXT_CENTER);
        if(n)
            vq_text_in(n, SDP(20), g->num_y, SW() - 2 * SDP(20),
                       g->num_h, VQE_TEXT_CENTER);
    }
    for(int i = 0; i < 12; i++) {
        int cx = g->x0 + (i % 3) * (g->bw + g->gx);
        int cy = g->y0 + (i / 3) * (g->bh + g->gy);
        vq_key_digit(root, cx, cy, g->bw, g->bh, digits[i], subs[i], i == 0);
    }
    int ax = g->x0, ay = g->act_y;
    vq_key_dialpad(root, ax, ay, g->bw, g->act_h);
    vq_key_icon(root, ax + (g->bw + g->gx), ay, g->bw, g->act_h,
                shell_icon_cp("phone"), 1);
    vq_key_icon(root, ax + 2 * (g->bw + g->gx), ay, g->bw, g->act_h,
                shell_icon_cp("backspace"), 0);
}

static void phone_contacts(vqe_node_t *root, const phone_geo_t *g)
{
    int ty = g->landscape ? SH() * 22 / 100 : SDP(176);
    vqe_node_t *t = vq_lab(root, "Danh bạ", SDP(26), C(0x171717),
                           VQE_TEXT_CENTER);
    if(t) {
        int lh = t->font ? vqe_font_line_height(t->font) : SDP(26);
        vq_text_in(t, 0, ty, SW(), lh, VQE_TEXT_CENTER);
    }
    vqe_node_t *s = vq_lab(root, "Chưa có liên hệ nào", SDP(14),
                           C(0x8B8B8B), VQE_TEXT_CENTER);
    if(s) {
        int lh = s->font ? vqe_font_line_height(s->font) : SDP(14);
        vq_text_in(s, 0, ty + SDP(54), SW(), lh, VQE_TEXT_CENTER);
    }
}

vqe_node_t *vq_build_phone(vqe_node_t *root)
{
    phone_geo_t g;
    phone_geo(&g);
    vq_light_bg(root);
    vq_status_bar_light(root);
    vq_light_handle(root, g.handle_y);
    if(phone_tab == 0)
        phone_dialer(root, &g);
    else
        phone_contacts(root, &g);
    phone_nav_pill(root, &g);
    vq_toast(root);
    return root;
}

void vq_phone_tap(int x, int y)
{
    phone_geo_t g;
    phone_geo(&g);
    int half = g.nav_w / 2;
    if(in_rect(x, y, g.nav_x, g.nav_y, g.nav_w, g.nav_h)) {
        int nr = g.nav_h * 38 / 100;
        if(nr < 4) nr = 4;
        vq_feedback_region(g.nav_x, g.nav_y, g.nav_w, g.nav_h, nr,
                           0xFCFCFAu, x, y, vq_feedback_now_ms(),
                           vq_shell_view_id());
        int tab = x >= g.nav_x + half ? 1 : 0;
        if(tab != phone_tab) {
            phone_tab = tab;
            shell_dirty = 1;
        }
        return;
    }
    if(phone_tab != 0) return;
    for(int i = 0; i < 12; i++) {
        int cx = g.x0 + (i % 3) * (g.bw + g.gx);
        int cy = g.y0 + (i / 3) * (g.bh + g.gy);
        if(!in_rect(x, y, cx, cy, g.bw, g.bh)) continue;
        int kr = g.bh * 36 / 100;
        if(kr < 4) kr = 4;
        vq_feedback_region(cx, cy, g.bw, g.bh, kr, 0xFCFCFAu, x, y,
                           vq_feedback_now_ms(), vq_shell_view_id());
        static const char *digits[12] = { "1", "2", "3", "4", "5", "6",
                                          "7", "8", "9", "*", "0", "#" };
        if(phone_len < (int)sizeof(phone_num) - 1) {
            phone_num[phone_len++] = digits[i][0];
            phone_num[phone_len] = 0;
        }
        shell_dirty = 1;
        return;
    }
    int ax = g.x0, ay = g.act_y;
    if(in_rect(x, y, ax + (g.bw + g.gx), ay, g.bw, g.act_h)) {
        int ar = g.act_h * 36 / 100;
        if(ar < 4) ar = 4;
        vq_feedback_region(ax + (g.bw + g.gx), ay, g.bw, g.act_h, ar,
                           0x43BF5Cu, x, y, vq_feedback_now_ms(),
                           vq_shell_view_id());
        if(phone_len > 0)
            shell_toast("Chưa hỗ trợ gọi điện");
        else
            shell_toast("Nhập số để gọi");
        shell_dirty = 1;
        return;
    }
    if(in_rect(x, y, ax + 2 * (g.bw + g.gx), ay, g.bw, g.act_h)) {
        int br = g.act_h * 36 / 100;
        if(br < 4) br = 4;
        vq_feedback_region(ax + 2 * (g.bw + g.gx), ay, g.bw, g.act_h, br,
                           0xFCFCFAu, x, y, vq_feedback_now_ms(),
                           vq_shell_view_id());
        if(phone_len > 0) {
            phone_num[--phone_len] = 0;
            shell_dirty = 1;
        }
        return;
    }
}
