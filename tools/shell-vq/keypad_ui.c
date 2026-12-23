/* Shared Material-style keypad for the PIN entry screens and the system
 * Phone app: warm-white pills on a soft gradient in the light theme, dark
 * charcoal pills on near-black in the dark theme, so the lock screen, the
 * app gate and the privacy shield follow the system appearance.
 */
#include "shell_vq.h"
#include "screens.h"
#include "feedback_vq.h"

#include <string.h>

#define LK_BG_TOP    0xF8F8F6u
#define LK_BG_BOT    0xECECEAu
#define LK_SHEET     0xF3F3F0u
#define LK_KEY       0xFCFCFAu
#define LK_KEY_EDGE  0xE6E6E2u
#define LK_INK       0x171717u
#define LK_SUB       0x8B8B8Bu
#define LK_ICON      0x8E8E8Eu
#define LK_GREEN     0x43BF5Cu
#define LK_GREEN_EDGE 0x3AAE52u
#define LK_HANDLE    0xC6C6C2u

#define LKD_BG_TOP    0x121214u
#define LKD_BG_BOT    0x0A0A0Bu
#define LKD_SHEET     0x1B1B1Du
#define LKD_KEY       0x2B2B2Fu
#define LKD_KEY_EDGE  0x3B3B40u
#define LKD_INK       0xF2F2F5u
#define LKD_SUB       0x9C9CA3u
#define LKD_ICON      0x9C9CA3u
#define LKD_HANDLE    0x44444Au

static uint32_t lk_ink(void) { return shell_theme_dark ? LKD_INK : LK_INK; }
static uint32_t lk_sub(void) { return shell_theme_dark ? LKD_SUB : LK_SUB; }
static uint32_t lk_icon(void) { return shell_theme_dark ? LKD_ICON : LK_ICON; }

static vqe_node_t *key_pill(vqe_node_t *root, int x, int y, int w, int h,
                            uint32_t bg, uint32_t edge)
{
    int r = h * 36 / 100;
    if(r < 4) r = 4;
    vqe_node_t *n = vq_fill(root, x, y, w, h, C(bg), 255, r);
    if(!n) return NULL;
    n->style.border = C(edge);
    n->style.border_opa = 255;
    n->style.border_w = SDP(1) < 1 ? 1 : (int16_t)SDP(1);
    n->style.shadow_opa = 34;
    n->style.shadow_w = SDP(9);
    n->style.shadow_dy = SDP(2);
    return n;
}

void vq_light_bg(vqe_node_t *root)
{
    uint32_t top = shell_theme_dark ? LKD_BG_TOP : LK_BG_TOP;
    uint32_t bot = shell_theme_dark ? LKD_BG_BOT : LK_BG_BOT;
    vqe_node_t *n = vq_fill(root, 0, 0, SW(), SH(), C(top), 255, 0);
    if(n) {
        n->style.gradient = true;
        n->style.bg = C(top);
        n->style.bg2 = C(bot);
    }
}

void vq_light_handle(vqe_node_t *root, int y)
{
    int w = SDP(44), h = SDP(4);
    if(h < 4) h = 4;
    vq_fill(root, SW() / 2 - w / 2, y, w, h,
            shell_theme_dark ? C(LKD_HANDLE) : C(LK_HANDLE), 255, h / 2);
}

void vq_light_sheet(vqe_node_t *root, int top)
{
    if(top < 0) top = 0;
    int h = SH() - top + SDP(32);
    uint32_t sheet = shell_theme_dark ? LKD_SHEET : LK_SHEET;
    vq_fill(root, 0, top, SW(), h, C(sheet), 255, SDP(30));
    vq_fill(root, 0, top + SDP(30), SW(), SH() - top - SDP(30),
            C(sheet), 255, 0);
    vq_light_handle(root, top + SDP(12));
}

static void key_ring(vqe_node_t *root, int cx, int cy, int d, int thick,
                     vqe_color_t col)
{
    vqe_node_t *n = vq_nd(root);
    if(!n) return;
    vq_box(n, cx - d / 2, cy - d / 2, d, d);
    n->style.radius = (int16_t)(d / 2);
    n->style.bg_opa = 0;
    n->style.border = col;
    n->style.border_opa = 255;
    n->style.border_w = (int16_t)thick;
}

/* Small voicemail-loop glyph under the "1" key (two rings joined at the
 * bottom), mirroring the reference dialer. */
static void key_voicemail(vqe_node_t *root, int cx, int cy, int size)
{
    vqe_color_t col = C(lk_sub());
    int d = size;
    int thick = SDP(1);
    if(thick < 2) thick = 2;
    int sep = size / 2;
    int cy2 = cy - d / 4;
    key_ring(root, cx - sep / 2, cy2, d, thick, col);
    key_ring(root, cx + sep / 2, cy2, d, thick, col);
    int lw = sep + d - thick * 2;
    if(lw < 2) lw = 2;
    vq_fill(root, cx - lw / 2, cy2 + d / 2 - thick,
            lw, thick, col, 255, thick / 2);
}

void vq_key_digit(vqe_node_t *root, int x, int y, int w, int h,
                  const char *digit, const char *letters, int voicemail)
{
    key_pill(root, x, y, w, h,
             shell_theme_dark ? LKD_KEY : LK_KEY,
             shell_theme_dark ? LKD_KEY_EDGE : LK_KEY_EDGE);
    if(!digit) return;
    int dpx = SDP(24);
    vqe_node_t *d = vq_lab(root, digit, dpx, C(lk_ink()), VQE_TEXT_CENTER);
    if(!d) return;
    int dlh = d->font ? vqe_font_line_height(d->font) : dpx;

    int has_sub = (letters && letters[0]) || voicemail;
    if(!has_sub) {
        vq_text_in(d, x, y, w, h, VQE_TEXT_CENTER);
        return;
    }
    int spx = SDP(10);
    int slh = spx;
    vqe_node_t *s = NULL;
    if(letters && letters[0]) {
        s = vq_lab(root, letters, spx, C(lk_sub()), VQE_TEXT_CENTER);
        if(s && s->font) slh = vqe_font_line_height(s->font);
    } else {
        slh = SDP(4);
    }
    int gap = SDP(1);
    if(gap < 1) gap = 1;
    int total = dlh + gap + slh;
    int top = y + (h - total) / 2 - SDP(1);
    if(top < y + SDP(2)) top = y + SDP(2);
    vq_text_in(d, x, top, w, dlh, VQE_TEXT_CENTER);
    if(s)
        vq_text_in(s, x, top + dlh + gap, w, slh, VQE_TEXT_CENTER);
    else if(voicemail)
        key_voicemail(root, x + w / 2, top + dlh + gap + slh / 2, SDP(5));
}

void vq_key_icon(vqe_node_t *root, int x, int y, int w, int h,
                 uint32_t icon_cp, int green)
{
    key_pill(root, x, y, w, h, green ? LK_GREEN : (shell_theme_dark ? LKD_KEY : LK_KEY),
             green ? LK_GREEN_EDGE : (shell_theme_dark ? LKD_KEY_EDGE : LK_KEY_EDGE));
    int sz = SDP(24);
    vq_icon(root, icon_cp, x + (w - sz) / 2, y + (h - sz) / 2, sz,
            green ? C(0xFFFFFF) : C(lk_icon()));
}

/* Dotted dialpad icon pill (bottom-left action in the reference). */
void vq_key_dialpad(vqe_node_t *root, int x, int y, int w, int h)
{
    key_pill(root, x, y, w, h,
             shell_theme_dark ? LKD_KEY : LK_KEY,
             shell_theme_dark ? LKD_KEY_EDGE : LK_KEY_EDGE);
    int dot = SDP(3);
    if(dot < 4) dot = 4;
    int gap = SDP(3);
    if(gap < 3) gap = 3;
    int gw = 3 * dot + 2 * gap;
    int total = 4 * dot + 3 * gap;
    int x0 = x + (w - gw) / 2;
    int y0 = y + (h - total) / 2;
    for(int r = 0; r < 4; r++) {
        int cols = 1;
        int c0 = 1;
        if(r < 3) { cols = 3; c0 = 0; }
        for(int c = c0; c < c0 + cols; c++) {
            vq_fill(root, x0 + c * (dot + gap), y0 + r * (dot + gap),
                    dot, dot, C(lk_ink()), 255, dot / 2);
        }
    }
}

/* Shared PIN keypad geometry: 3 columns x 4 rows of light pills. */
void vq_keypad_geo(int *x0, int *y0, int *bw, int *bh, int *gx, int *gy)
{
    int gap = SDP(10);
    if(SW() > SH()) {
        int mx = SDP(18);
        int avail = SW() - SW() / 2 - 2 * mx;
        int w = (avail - 2 * gap) / 3;
        if(w > SDP(112)) w = SDP(112);
        int h = w * 54 / 100;
        int gyy = SDP(6);
        *bw = w;
        *bh = h;
        *gx = gap;
        *gy = gyy;
        *x0 = SW() / 2 + (SW() / 2 - (3 * w + 2 * gap)) / 2;
        int total = 4 * h + 3 * gyy;
        *y0 = SH() - SDP(24) - total;
    } else {
        int mx = SDP(14);
        int w = (SW() - 2 * mx - 2 * gap) / 3;
        int h = w * 54 / 100;
        int gyy = SDP(8);
        *bw = w;
        *bh = h;
        *gx = gap;
        *gy = gyy;
        *x0 = mx;
        *y0 = SH() * 52 / 100;
    }
}


/* Visual feedback for the shared PIN keypad pills (custom hit-tested
 * controls, not clickable VQE nodes). */
void vq_keypad_feedback(int x, int y)
{
    int x0, y0, bw, bh, gx, gy;
    vq_keypad_geo(&x0, &y0, &bw, &bh, &gx, &gy);
    for(int i = 0; i < 12; i++) {
        if(i == 9) continue;
        int cx = x0 + (i % 3) * (bw + gx);
        int cy = y0 + (i / 3) * (bh + gy);
        if(x < cx || x >= cx + bw || y < cy || y >= cy + bh) continue;
        int r = bh * 36 / 100;
        if(r < 4) r = 4;
        vq_feedback_region(cx, cy, bw, bh, r,
                           shell_theme_dark ? LKD_KEY : LK_KEY, x, y,
                           vq_feedback_now_ms(), vq_shell_view_id());
        return;
    }
}
