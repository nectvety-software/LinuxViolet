#include "shell_vq.h"
#include "screens.h"
#include "nova-kb.h"
#include "feedback_vq.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#include <math.h>
#include <sys/stat.h>

static vqe_display_t *g_disp;
static vqe_node_t *g_root;
vqe_node_t *appinfo_view;

/* Select-field anchors, filled by the display/date-time builders below. */
static void sel_anchor_set(int id, int x, int y, int w, int h);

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
static unsigned cov_gen[2];

const uint32_t *vq_wall_cover(int opa, int *ow, int *oh)
{
    int slot = opa ? 1 : 0;
    int ww = 0, wh = 0;
    const uint32_t *wp = opa ? shell_wallpaper_dim(opa, &ww, &wh)
                             : shell_wallpaper(&ww, &wh);
    if(!wp) return NULL;
    int w = SW(), h = SH();
    if(!opa && ww == w && wh == h) {
        if(ow) *ow = w;
        if(oh) *oh = h;
        return wp;
    }
    unsigned gen = shell_wallpaper_generation();
    if(!cov_buf[slot] || cov_w[slot] != w || cov_h[slot] != h ||
       cov_src[slot] != wp || cov_opa[slot] != opa || cov_gen[slot] != gen) {
        uint32_t *nb = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
        if(!nb) return NULL;
        cov_fill(nb, w, h, wp, ww, wh);
        free(cov_buf[slot]);
        cov_buf[slot] = nb;
        cov_w[slot] = w;
        cov_h[slot] = h;
        cov_src[slot] = wp;
        cov_opa[slot] = opa;
        cov_gen[slot] = gen;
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

/* Canonical media snapshot written by the nova-media daemon in
 * /opt/state/media. The card is hidden unless a real producer session is
 * active (APP + ID present) and playing/paused. */
struct cc_media_state {
    int active;
    char title[128];
    char artist[96];
    char album[96];
    char app[48];
    char state[16];
    char id[16];
};
static struct cc_media_state cc_media_now;

/* Last frame of the app underneath the Control Center overlay, saved by the
 * app to /run/nova_cc_backdrop before it suspends itself. The shell turns it
 * into an opaque, heavily blurred ambient wash tinted with the current theme
 * so the overlay never looks transparent and app text cannot bleed through. */
static uint32_t *cc_app_bg;
static int cc_app_bg_w, cc_app_bg_h;
static int cc_app_bg_active;
static int cc_app_bg_theme = -1;
static int cc_gen;   /* bumped whenever the Control Center tree/cache changes */

/* Average the snapshot into a coarse grid, mix each cell with a theme
 * gradient, then bilinearly upscale to a full opaque backdrop. */
static void cc_style_backdrop(uint32_t *px, int w, int h)
{
    enum { CELL = 24 };
    int gw = (w + CELL - 1) / CELL;
    int gh = (h + CELL - 1) / CELL;
    if(gw < 1) gw = 1;
    if(gh < 1) gh = 1;
    int *grid = (int *)malloc((size_t)gw * (size_t)gh * 3 * sizeof(int));
    if(!grid) return;
    for(int gy = 0; gy < gh; gy++) {
        int y0 = gy * CELL, y1 = y0 + CELL;
        if(y1 > h) y1 = h;
        for(int gx = 0; gx < gw; gx++) {
            int x0 = gx * CELL, x1 = x0 + CELL;
            if(x1 > w) x1 = w;
            long sr = 0, sg = 0, sb = 0, n = 0;
            for(int y = y0; y < y1; y += 2) {
                const uint32_t *row = px + (size_t)y * w;
                for(int x = x0; x < x1; x += 2) {
                    uint32_t p = row[x];
                    sr += (p >> 16) & 0xFF;
                    sg += (p >> 8) & 0xFF;
                    sb += p & 0xFF;
                    n++;
                }
            }
            if(n <= 0) n = 1;
            int ar = (int)(sr / n), ag = (int)(sg / n), ab = (int)(sb / n);
            int v = gh > 1 ? gy * 100 / (gh - 1) : 0;
            int baser, baseg, baseb, mix;
            if(shell_theme_dark) {
                /* Deep violet environment wash; white status ink stays clear. */
                baser = (42 * (100 - v) + 22 * v) / 100;
                baseg = (34 * (100 - v) + 18 * v) / 100;
                baseb = (68 * (100 - v) + 39 * v) / 100;
                mix = 22;
            } else {
                /* Soft lavender wash for the light theme (dark status ink). */
                baser = (243 * (100 - v) + 222 * v) / 100;
                baseg = (238 * (100 - v) + 214 * v) / 100;
                baseb = (251 * (100 - v) + 236 * v) / 100;
                mix = 18;
            }
            int *g = grid + ((size_t)gy * gw + gx) * 3;
            g[0] = (baser * (100 - mix) + ar * mix) / 100;
            g[1] = (baseg * (100 - mix) + ag * mix) / 100;
            g[2] = (baseb * (100 - mix) + ab * mix) / 100;
        }
    }
    int *xm0 = (int *)malloc((size_t)w * sizeof(int));
    int *xm1 = (int *)malloc((size_t)w * sizeof(int));
    int *xw = (int *)malloc((size_t)w * sizeof(int));
    if(!xm0 || !xm1 || !xw) {
        free(xm0); free(xm1); free(xw); free(grid);
        return;
    }
    for(int x = 0; x < w; x++) {
        int sx128 = (int)(((long long)(2 * x + 1) * (long long)gw * 128LL) /
                          (2LL * (long long)w)) - 64;
        if(sx128 < 0) sx128 = 0;
        int maxx = (gw - 1) * 128;
        if(sx128 > maxx) sx128 = maxx;
        int a = sx128 >> 7;
        xm0[x] = a;
        xm1[x] = a + 1 < gw ? a + 1 : a;
        xw[x] = sx128 & 127;
    }
    for(int y = 0; y < h; y++) {
        int sy128 = (int)(((long long)(2 * y + 1) * (long long)gh * 128LL) /
                          (2LL * (long long)h)) - 64;
        if(sy128 < 0) sy128 = 0;
        int maxy = (gh - 1) * 128;
        if(sy128 > maxy) sy128 = maxy;
        int y0 = sy128 >> 7;
        int y1 = y0 + 1 < gh ? y0 + 1 : y0;
        int wy = sy128 & 127;
        const int *row0 = grid + (size_t)y0 * (size_t)gw * 3;
        const int *row1 = grid + (size_t)y1 * (size_t)gw * 3;
        uint32_t *dst = px + (size_t)y * (size_t)w;
        for(int x = 0; x < w; x++) {
            int wx = xw[x];
            const int *a = row0 + xm0[x] * 3;
            const int *b = row0 + xm1[x] * 3;
            const int *c = row1 + xm0[x] * 3;
            const int *d = row1 + xm1[x] * 3;
            int w00 = (128 - wx) * (128 - wy);
            int w10 = wx * (128 - wy);
            int w01 = (128 - wx) * wy;
            int w11 = wx * wy;
            int r = (a[0] * w00 + b[0] * w10 + c[0] * w01 + d[0] * w11) >> 14;
            int g = (a[1] * w00 + b[1] * w10 + c[1] * w01 + d[1] * w11) >> 14;
            int bl = (a[2] * w00 + b[2] * w10 + c[2] * w01 + d[2] * w11) >> 14;
            dst[x] = 0xFF000000u | ((uint32_t)r << 16) |
                     ((uint32_t)g << 8) | (uint32_t)bl;
        }
    }
    free(xm0); free(xm1); free(xw); free(grid);
}

int vq_cc_backdrop_load(void)
{
    free(cc_app_bg);
    cc_app_bg = NULL;
    cc_app_bg_w = cc_app_bg_h = 0;
    cc_app_bg_active = 0;
    cc_app_bg_theme = -1;
    cc_gen++;
    FILE *f = fopen("/run/nova_cc_backdrop", "rb");
    if(!f) return -1;
    char magic[8];
    int32_t hdr[3];
    if(fread(magic, 1, 8, f) != 8 ||
       memcmp(magic, "NVCCB1\0\0", 8) != 0 ||
       fread(hdr, sizeof(int32_t), 3, f) != 3) {
        fclose(f);
        return -1;
    }
    int w = hdr[0], h = hdr[1];
    if(w != SW() || h != SH() || w <= 0 || h <= 0) {
        fclose(f);
        return -1;
    }
    size_t n = (size_t)w * (size_t)h;
    uint32_t *px = (uint32_t *)malloc(n * 4);
    if(!px) {
        fclose(f);
        return -1;
    }
    if(fread(px, 4, n, f) != n) {
        free(px);
        fclose(f);
        return -1;
    }
    fclose(f);
    cc_style_backdrop(px, w, h);
    cc_app_bg = px;
    cc_app_bg_w = w;
    cc_app_bg_h = h;
    cc_app_bg_active = 1;
    cc_app_bg_theme = shell_theme_dark;
    return 0;
}

void vq_cc_backdrop_clear(void)
{
    if(cc_app_bg_active || cc_app_bg)
        cc_gen++;
    cc_app_bg_active = 0;
    cc_app_bg_theme = -1;
    free(cc_app_bg);
    cc_app_bg = NULL;
    cc_app_bg_w = cc_app_bg_h = 0;
}

int vq_cc_generation(void) { return cc_gen; }

void vq_cc_geometry(int *top, int *h, int *panel_opa)
{
    if(top) *top = cc_panel_top;
    if(h) *h = cc_panel_h;
    if(panel_opa)
        *panel_opa = (cc_app_bg_active && cc_app_bg) ? 242 : 176;
}

const uint32_t *vq_cc_base_pixels(int *w, int *h)
{
    if(cc_app_bg_active && cc_app_bg) {
        if(w) *w = cc_app_bg_w;
        if(h) *h = cc_app_bg_h;
        return cc_app_bg;
    }
    int ww = 0, hh = 0;
    const uint32_t *bg = shell_cc_backdrop(&ww, &hh);
    if(w) *w = ww;
    if(h) *h = hh;
    return bg;
}

static void cc_media_load(struct cc_media_state *m)
{
    memset(m, 0, sizeof(*m));
    FILE *f = fopen("/opt/state/media", "r");
    if(!f) return;
    char line[512];
    while(fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while(n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = 0;
        char *eq = strchr(line, '=');
        if(!eq) continue;
        *eq = 0;
        const char *val = eq + 1;
        if(!strcmp(line, "TITLE"))
            snprintf(m->title, sizeof(m->title), "%s", val);
        else if(!strcmp(line, "ARTIST"))
            snprintf(m->artist, sizeof(m->artist), "%s", val);
        else if(!strcmp(line, "ALBUM"))
            snprintf(m->album, sizeof(m->album), "%s", val);
        else if(!strcmp(line, "APP"))
            snprintf(m->app, sizeof(m->app), "%s", val);
        else if(!strcmp(line, "STATE"))
            snprintf(m->state, sizeof(m->state), "%s", val);
        else if(!strcmp(line, "ID"))
            snprintf(m->id, sizeof(m->id), "%s", val);
    }
    fclose(f);
    /* New snapshots always carry APP and ID; requiring them rejects stale
     * legacy /opt/state/media files left from older builds. */
    m->active = m->title[0] && m->app[0] && m->id[0] &&
                (!strcmp(m->state, "play") || !strcmp(m->state, "pause"));
}

static int cc_media_same(const struct cc_media_state *a,
                         const struct cc_media_state *b)
{
    return a->active == b->active &&
           !strcmp(a->title, b->title) &&
           !strcmp(a->artist, b->artist) &&
           !strcmp(a->album, b->album) &&
           !strcmp(a->app, b->app) &&
           !strcmp(a->state, b->state) &&
           !strcmp(a->id, b->id);
}

/* Periodic refresh while the sheet is open: track/state changes rebuild the
 * sheet so the card appears/disappears and metadata stays current. */
int vq_cc_media_poll(void)
{
    struct cc_media_state m;
    cc_media_load(&m);
    if(cc_media_same(&m, &cc_media_now)) return 0;
    cc_media_now = m;
    return 1;
}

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

static vqe_node_t *cc_fill[2], *cc_knob[2];
static int cc_tx[2], cc_tw[2], cc_ky[2];
static int cc_sl_x[2], cc_sl_y[2], cc_sl_w[2], cc_sl_h[2], cc_sl_ty[2];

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
        cc_sl_x[id] = x;
        cc_sl_y[id] = y;
        cc_sl_w[id] = w;
        cc_sl_h[id] = h;
        cc_sl_ty[id] = ty;
    }
}

static inline uint32_t cc_blend_rgb(uint32_t dst, int sr, int sg, int sb,
                                    int a)
{
    if(a <= 0) return dst;
    if(a >= 255)
        return 0xFF000000u | ((uint32_t)sr << 16) |
               ((uint32_t)sg << 8) | (uint32_t)sb;
    int dr = (int)((dst >> 16) & 0xFF);
    int dg = (int)((dst >> 8) & 0xFF);
    int db = (int)(dst & 0xFF);
    int r = (sr * a + dr * (255 - a) + 127) / 255;
    int g = (sg * a + dg * (255 - a) + 127) / 255;
    int b = (sb * a + db * (255 - a) + 127) / 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) |
           (uint32_t)b;
}

/* Anti-aliased rounded pill drawn straight into a cached frame. */
static void cc_draw_pill(uint32_t *frame, int W, int H, int ox, int oy,
                         int x, int y, int w, int h, int r,
                         int sr, int sg, int sb, int alpha)
{
    if(w <= 0 || h <= 0) return;
    int x0 = ox + x, y0 = oy + y;
    float hw = (float)w * 0.5f, hh = (float)h * 0.5f;
    float rr = (float)r;
    if(rr > hw) rr = hw;
    if(rr > hh) rr = hh;
    int px0 = x0 < 0 ? 0 : x0;
    int py0 = y0 < 0 ? 0 : y0;
    int px1 = x0 + w > W ? W : x0 + w;
    int py1 = y0 + h > H ? H : y0 + h;
    for(int py = py0; py < py1; py++) {
        float fy = (float)(py - y0) + 0.5f - hh;
        float qy = fabsf(fy) - (hh - rr);
        uint32_t *row = frame + (size_t)py * (size_t)W;
        for(int px = px0; px < px1; px++) {
            float fx = (float)(px - x0) + 0.5f - hw;
            float qx = fabsf(fx) - (hw - rr);
            float ex = qx > 0.0f ? qx : 0.0f;
            float ey = qy > 0.0f ? qy : 0.0f;
            float mx = qx > qy ? qx : qy;
            float d = sqrtf(ex * ex + ey * ey) + (mx < 0.0f ? mx : 0.0f) - rr;
            float cov = 0.5f - d;
            if(cov <= 0.0f) continue;
            if(cov > 1.0f) cov = 1.0f;
            int a = (int)(cov * (float)alpha + 0.5f);
            if(a <= 0) continue;
            row[px] = cc_blend_rgb(row[px], sr, sg, sb, a);
        }
    }
}

static void cc_draw_knob(uint32_t *frame, int W, int H, int ox, int oy,
                         int x, int y, int box, int alpha)
{
    if(box <= 0) return;
    int x0 = ox + x, y0 = oy + y;
    float r = (float)box * 0.5f;
    float cx = (float)x0 + r, cy = (float)y0 + r;
    int px0 = x0 < 0 ? 0 : x0;
    int py0 = y0 < 0 ? 0 : y0;
    int px1 = x0 + box > W ? W : x0 + box;
    int py1 = y0 + box > H ? H : y0 + box;
    for(int py = py0; py < py1; py++) {
        float dy = (float)py + 0.5f - cy;
        uint32_t *row = frame + (size_t)py * (size_t)W;
        for(int px = px0; px < px1; px++) {
            float dx = (float)px + 0.5f - cx;
            float d = sqrtf(dx * dx + dy * dy) - r;
            float cov = 0.5f - d;
            if(cov <= 0.0f) continue;
            if(cov > 1.0f) cov = 1.0f;
            int a = (int)(cov * (float)alpha + 0.5f);
            if(a <= 0) continue;
            row[px] = cc_blend_rgb(row[px], 255, 255, 255, a);
        }
    }
}

/* Fast slider repaint into the cached Control Center frame: restore the
 * clean card strip (base + panel + card tint), then draw track/fill/knob
 * directly. Replaces a full 1080x2340 VQE redraw (~66 ms) with <1 ms. */
int vq_cc_slider_fast_update(int id, int pct, uint32_t *frame, int fw, int fh)
{
    if(id < 0 || id > 1 || !frame) return 0;
    int W = SW(), H = SH();
    if(fw != W || fh != H || cc_sl_w[id] <= 0) return 0;
    int bw = 0, bh = 0;
    const uint32_t *base = vq_cc_base_pixels(&bw, &bh);
    if(!base || bw != W || bh != H) return 0;
    if(pct < 0) pct = 0;
    if(pct > 100) pct = 100;
    int tw = cc_tw[id], tx = cc_tx[id], ty = cc_sl_ty[id], ky = cc_ky[id];
    int kd = SDP(24), th = SDP(18);
    int fillw = tw * pct / 100;
    if(fillw < SDP(18)) fillw = SDP(18);
    int kx = tx + fillw - kd / 2;
    if(kx + kd > tx + tw) kx = tx + tw - kd;
    if(kx < tx) kx = tx;
    int p_opa = (cc_app_bg_active && cc_app_bg) ? 242 : 176;
    int card_x = cc_sl_x[id], card_y = cc_sl_y[id];
    int card_w = cc_sl_w[id], card_h = cc_sl_h[id];
    int sx = tx - SDP(8);
    if(sx < card_x + 2) sx = card_x + 2;
    int ex = tx + tw + SDP(4);
    if(ex > card_x + card_w - 2) ex = card_x + card_w - 2;
    int sy = ky - SDP(2);
    if(sy < card_y + 2) sy = card_y + 2;
    int ey = ky + kd + SDP(2);
    if(ey > card_y + card_h - 2) ey = card_y + card_h - 2;
    int y0 = cc_panel_top + sy, y1 = cc_panel_top + ey;
    if(y0 < 0) y0 = 0;
    if(y1 > H) y1 = H;
    for(int y = y0; y < y1; y++) {
        const uint32_t *br = base + (size_t)y * (size_t)W;
        uint32_t *fr = frame + (size_t)y * (size_t)W;
        for(int x = sx; x < ex; x++) {
            uint32_t p = cc_blend_rgb(br[x], 0x24, 0x1C, 0x3F, p_opa);
            fr[x] = cc_blend_rgb(p, 255, 255, 255, 20);
        }
    }
    cc_draw_pill(frame, W, H, 0, cc_panel_top, tx, ty, tw, th, th / 2,
                 255, 255, 255, 34);
    cc_draw_pill(frame, W, H, 0, cc_panel_top, tx, ty, fillw, th, th / 2,
                 0x8A, 0x78, 0xD8, 235);
    cc_draw_knob(frame, W, H, 0, cc_panel_top, kx, ky, kd, 255);
    return 1;
}

/* Now-playing card, shown only while a music/video session is active.
 * Heights vary with the orientation (84 dp portrait, 58 dp landscape) so the
 * same row fits both layouts. */
static void cc_media_card(vqe_node_t *p, int x, int y, int w, int h,
                          const struct cc_media_state *m)
{
    cc_card(p, x, y, w, h, SDP(24), 0);
    int compact = h < SDP(70);
    int art = compact ? h - SDP(20) : h - SDP(26);
    if(art > SDP(56)) art = SDP(56);
    if(art < SDP(28)) art = SDP(28);
    int ax = x + SDP(14), ay = y + (h - art) / 2;
    vq_fill(p, ax, ay, art, art, C(0xFFFFFF), 26, SDP(14));
    int is_video = strstr(m->app, "video") || strstr(m->app, "browser");
    const char *art_icon = is_video ? "video" : "music";
    int isz = compact ? SDP(22) : SDP(26);
    vq_icon(p, shell_icon_cp(art_icon), ax + (art - isz) / 2,
            ay + (art - isz) / 2, isz, CC_INK);

    int tx = ax + art + SDP(12);
    int tw = x + w - tx - SDP(44);
    if(tw < SDP(40)) tw = SDP(40);

    char title[128];
    vq_short_label(m->title, title, sizeof(title), compact ? 30 : 32);
    vqe_node_t *mt = vq_lab(p, title, SDP(13), CC_INK, VQE_TEXT_LEFT);
    vq_text_in(mt, tx, y + (compact ? SDP(7) : SDP(14)), tw, SDP(20),
               VQE_TEXT_LEFT);

    char sub[256];
    if(m->artist[0] && m->album[0])
        snprintf(sub, sizeof(sub), "%s  ·  %s", m->artist, m->album);
    else if(m->artist[0])
        snprintf(sub, sizeof(sub), "%s", m->artist);
    else if(m->album[0])
        snprintf(sub, sizeof(sub), "%s", m->album);
    else
        snprintf(sub, sizeof(sub), "%s", is_video ? "Video" : "Âm thanh");
    char sub_short[256];
    vq_short_label(sub, sub_short, sizeof(sub_short), compact ? 34 : 36);
    vqe_node_t *ms = vq_lab(p, sub_short, SDP(12), CC_INK2, VQE_TEXT_LEFT);
    vq_text_in(ms, tx, y + (compact ? SDP(27) : SDP(36)), tw, SDP(18),
               VQE_TEXT_LEFT);

    int playing = !strcmp(m->state, "play");
    if(!compact) {
        vqe_node_t *st = vq_lab(p, playing ? "Đang phát" : "Tạm dừng",
                                SDP(10), CC_INK3, VQE_TEXT_LEFT);
        vq_text_in(st, tx, y + SDP(57), tw, SDP(16), VQE_TEXT_LEFT);
    }
    int psz = compact ? SDP(18) : SDP(20);
    vq_icon(p, shell_icon_cp(playing ? "play" : "pause"),
            x + w - SDP(18) - psz, y + (h - psz) / 2, psz, CC_INK2);
}


/* Four-stream selector for the Control Center volume slider. Each chip uses
 * the same Material Icons glyph as the volume HUD so the two stay visually
 * consistent; icons + labels fit both the portrait row and the landscape
 * header. The selected stream lives in the central volume state. */
static void cc_vol_chips(vqe_node_t *p, int x, int y, int w, int h, int gap)
{
    static const char *labels[NV_VOL_STREAM_COUNT] = {
        "Nhạc", "Chuông", "Báo thức", "Gọi"
    };
    static const char *icons[NV_VOL_STREAM_COUNT] = {
        "music", "notifications", "alarm", "call"
    };
    static const int acts[NV_VOL_STREAM_COUNT] = {
        A_VOL_MEDIA, A_VOL_RING, A_VOL_ALARM, A_VOL_CALL
    };
    if(w < SDP(120) || h < SDP(22)) return;
    int cw = (w - (NV_VOL_STREAM_COUNT - 1) * gap) / NV_VOL_STREAM_COUNT;
    if(cw <= 0) return;
    int compact = h < SDP(32);
    int isz = compact ? SDP(15) : SDP(18);
    int fpx = compact ? SDP(10) : SDP(11);
    vqe_font_t *f = shell_font(fpx);
    int sel = nv_volume_selected_stream();
    for(int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
        int active = i == sel;
        int cx = x + i * (cw + gap);
        vqe_node_t *chip = vq_nd(p);
        if(!chip) continue;
        vq_box(chip, cx, y, cw, h);
        chip->style.bg = active ? C(CC_ACCENT) : C(0xFFFFFF);
        chip->style.bg_opa = active ? 235 : 28;
        if(!active) {
            chip->style.border = C(0xFFFFFF);
            chip->style.border_opa = 26;
            chip->style.border_w = 1;
        }
        chip->style.radius = SDP(16);
        vqe_node_set_tap(chip, vq_action, (void *)(intptr_t)acts[i]);
        int tw = f ? vqe_font_width(f, labels[i], cw) : SDP(34);
        int iw = isz;
        int gapx = SDP(4);
        if(iw + gapx + tw > cw - SDP(8)) {
            iw = isz * 82 / 100;
            gapx = SDP(3);
        }
        int total = iw + gapx + tw;
        if(total > cw - SDP(6)) total = cw - SDP(6);
        int lx = cx + (cw - total) / 2;
        if(lx < cx + SDP(4)) lx = cx + SDP(4);
        vqe_color_t ink = active ? C(0xFFFFFF) : CC_INK2;
        vq_icon(chip, shell_icon_cp(icons[i]), lx - cx, (h - iw) / 2,
                iw, ink);
        int tx = lx + iw + gapx;
        int tmax = cx + cw - SDP(4) - tx;
        if(tmax < SDP(12)) tmax = SDP(12);
        vqe_node_t *l = vq_lab(chip, labels[i], fpx, ink, VQE_TEXT_LEFT);
        if(l) vq_text_in(l, tx - cx, 0, tmax, h, VQE_TEXT_LEFT);
    }
}

/* ---------- editable Control Center feature grid ----------
 * The quick features are app-icon-like tiles in a 4 x 3 grid with multiple
 * pages. Long-press enters jiggle/edit mode; hold a tile and drag it to a
 * slot (same-page insertion or cross-page move), drag to the left/right
 * screen edge for 450 ms to turn pages / append one, and tap "Xong" or
 * outside the grid to leave edit mode. Layout persists in /opt/state/cc_layout
 * with the same "page row col key" format as the Home screen model. */
#define CC_COLS 4
#define CC_ROWS 3
#define CC_PER_PAGE (CC_COLS * CC_ROWS)
#define CC_MAX_PAGES 8
#define CC_LAYOUT_FILE "/opt/state/cc_layout"
#define CC_EDGE_DWELL_MS 450
#define CC_JIGGLE_MS 120

struct cc_feature_def {
    const char *key;
    const char *label;
    const char *icon;
    int action;
};
static const struct cc_feature_def CC_FEATURES[] = {
    { "wifi",       "Wi-Fi",     "wifi",       A_WIFI },
    { "bluetooth",  "Bluetooth", "bluetooth",  A_BT },
    { "flashlight", "Đèn pin",   "flashlight", A_TORCH },
    { "theme",      "Giao diện", "theme",      A_THEME },
    { "rotate",     "Xoay",      "rotate",     A_ROTATE },
    { "lock",       "Khóa",      "lock",       A_LOCK },
    { "assistant",  "Nova AI",   "assistant",  A_ASSIST },
    { "recents",    "Gần đây",   "recents",    A_RECENTS },
    { "settings",   "Cài đặt",   "settings",   A_SETTINGS },
    { "power",      "Nguồn",     "power",      A_POWER },
};
#define CC_NFEAT ((int)(sizeof(CC_FEATURES) / sizeof(CC_FEATURES[0])))

static int cc_feat_page[CC_NFEAT], cc_feat_row[CC_NFEAT], cc_feat_col[CC_NFEAT];
static int cc_model_pages = 1, cc_model_loaded;
static int cc_page;
static int cc_edit_mode, cc_jiggle_bucket = -1;
static int cc_press_idx = -1, cc_press_x, cc_press_y, cc_press_moved;
static int cc_direct_idx = -1;
static int cc_drag_idx = -1, cc_drag_x, cc_drag_y;
static int cc_drag_target_valid, cc_drag_target_page;
static int cc_drag_target_row, cc_drag_target_col;
static int cc_drag_orig_page, cc_drag_orig_row, cc_drag_orig_col;
static int cc_drag_snap_page[CC_NFEAT], cc_drag_snap_row[CC_NFEAT];
static int cc_drag_snap_col[CC_NFEAT];
static int cc_drag_snap_pages = 1;
static int cc_drag_edge_dir;
static int64_t cc_drag_edge_since;
static int cc_swipe_active;
static int cc_grid_x, cc_grid_y, cc_grid_w, cc_grid_h;
static int cc_grid_cell_w, cc_grid_cell_h;

static int64_t cc_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const char *cc_layout_path(void)
{
    const char *p = getenv("NOVA_CC_LAYOUT");
    return (p && *p) ? p : CC_LAYOUT_FILE;
}

static int cc_feat_by_key(const char *key)
{
    if(!key) return -1;
    for(int i = 0; i < CC_NFEAT; i++)
        if(!strcmp(CC_FEATURES[i].key, key)) return i;
    return -1;
}

static int cc_slot_feature(int page, int row, int col, int skip)
{
    for(int i = 0; i < CC_NFEAT; i++) {
        if(i == skip) continue;
        if(cc_feat_page[i] == page && cc_feat_row[i] == row &&
           cc_feat_col[i] == col)
            return i;
    }
    return -1;
}

static void cc_model_default(void)
{
    for(int i = 0; i < CC_NFEAT; i++) {
        cc_feat_page[i] = i / CC_PER_PAGE;
        cc_feat_row[i] = (i % CC_PER_PAGE) / CC_COLS;
        cc_feat_col[i] = i % CC_COLS;
    }
    cc_model_pages = (CC_NFEAT + CC_PER_PAGE - 1) / CC_PER_PAGE;
    if(cc_model_pages < 1) cc_model_pages = 1;
    if(cc_model_pages > CC_MAX_PAGES) cc_model_pages = CC_MAX_PAGES;
}

static void cc_model_load(void)
{
    if(cc_model_loaded) return;
    for(int i = 0; i < CC_NFEAT; i++) {
        cc_feat_page[i] = -1;
        cc_feat_row[i] = 0;
        cc_feat_col[i] = 0;
    }
    unsigned char used[CC_MAX_PAGES][CC_ROWS][CC_COLS];
    memset(used, 0, sizeof(used));
    FILE *f = fopen(cc_layout_path(), "r");
    if(f) {
        char line[192];
        while(fgets(line, sizeof(line), f)) {
            if(line[0] == '#' || line[0] == '\n' || line[0] == '\r')
                continue;
            int p = -1, r = -1, c = -1;
            char key[64] = "";
            if(sscanf(line, "%d %d %d %63s", &p, &r, &c, key) != 4)
                continue;
            if(p < 0 || p >= CC_MAX_PAGES || r < 0 || r >= CC_ROWS ||
               c < 0 || c >= CC_COLS)
                continue;
            int fi = cc_feat_by_key(key);
            if(fi < 0 || cc_feat_page[fi] >= 0 || used[p][r][c])
                continue;
            cc_feat_page[fi] = p;
            cc_feat_row[fi] = r;
            cc_feat_col[fi] = c;
            used[p][r][c] = 1;
        }
        fclose(f);
    }
    int maxp = 0;
    for(int i = 0; i < CC_NFEAT; i++)
        if(cc_feat_page[i] >= 0 && cc_feat_page[i] + 1 > maxp)
            maxp = cc_feat_page[i] + 1;
    for(int i = 0; i < CC_NFEAT; i++) {
        if(cc_feat_page[i] >= 0) continue;
        int placed = 0;
        for(int p = 0; p < CC_MAX_PAGES && !placed; p++)
            for(int r = 0; r < CC_ROWS && !placed; r++)
                for(int c = 0; c < CC_COLS && !placed; c++) {
                    if(used[p][r][c]) continue;
                    cc_feat_page[i] = p;
                    cc_feat_row[i] = r;
                    cc_feat_col[i] = c;
                    used[p][r][c] = 1;
                    placed = 1;
                    if(p + 1 > maxp) maxp = p + 1;
                }
        if(!placed) {
            cc_model_default();
            cc_model_loaded = 1;
            return;
        }
    }
    cc_model_pages = maxp > 1 ? maxp : 1;
    if(cc_model_pages > CC_MAX_PAGES) cc_model_pages = CC_MAX_PAGES;
    cc_model_loaded = 1;
}

static void cc_model_write(void)
{
    const char *path = cc_layout_path();
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if(!f) return;
    for(int i = 0; i < CC_NFEAT; i++) {
        if(cc_feat_page[i] < 0) continue;
        fprintf(f, "%d %d %d %s\n", cc_feat_page[i], cc_feat_row[i],
                cc_feat_col[i], CC_FEATURES[i].key);
    }
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    rename(tmp, path);
}

static int cc_edge_zone(void)
{
    int e = SDP(30);
    if(e < SDP(18)) e = SDP(18);
    if(e > SDP(44)) e = SDP(44);
    if(e < 1) e = 1;
    return e;
}

static void cc_grid_set(int panel_top, int x, int y, int w, int h)
{
    cc_grid_x = x;
    cc_grid_y = panel_top + y;
    cc_grid_w = w;
    cc_grid_h = h;
    cc_grid_cell_w = w / CC_COLS;
    cc_grid_cell_h = h / CC_ROWS;
    if(cc_grid_cell_w < 1) cc_grid_cell_w = 1;
    if(cc_grid_cell_h < 1) cc_grid_cell_h = 1;
}

int vq_cc_grid_hit(int x, int y)
{
    return cc_grid_w > 0 && cc_grid_h > 0 &&
           x >= cc_grid_x && x < cc_grid_x + cc_grid_w &&
           y >= cc_grid_y && y < cc_grid_y + cc_grid_h;
}

static int cc_feature_at(int x, int y)
{
    if(!vq_cc_grid_hit(x, y)) return -1;
    int r = (y - cc_grid_y) / cc_grid_cell_h;
    int c = (x - cc_grid_x) / cc_grid_cell_w;
    if(r < 0) r = 0;
    if(r >= CC_ROWS) r = CC_ROWS - 1;
    if(c < 0) c = 0;
    if(c >= CC_COLS) c = CC_COLS - 1;
    return cc_slot_feature(cc_page, r, c, -1);
}

static int cc_drag_map(int x, int y, int *row, int *col)
{
    if(cc_grid_w <= 0 || cc_grid_h <= 0) return 0;
    if(y < cc_grid_y || y >= cc_grid_y + cc_grid_h) return 0;
    int c;
    if(x >= cc_grid_x && x < cc_grid_x + cc_grid_w) {
        c = (x - cc_grid_x) / cc_grid_cell_w;
    } else if(x < cc_grid_x) {
        int edge = cc_edge_zone();
        if(x >= cc_grid_x - cc_grid_cell_w / 2 || x < edge) c = 0;
        else return 0;
    } else {
        int edge = cc_edge_zone();
        if(x < cc_grid_x + cc_grid_w + cc_grid_cell_w / 2 ||
           x >= SW() - edge)
            c = CC_COLS - 1;
        else
            return 0;
    }
    if(c < 0) c = 0;
    if(c >= CC_COLS) c = CC_COLS - 1;
    int r = (y - cc_grid_y) / cc_grid_cell_h;
    if(r < 0) r = 0;
    if(r >= CC_ROWS) r = CC_ROWS - 1;
    *row = r;
    *col = c;
    return 1;
}

static void cc_drag_restore(void)
{
    for(int i = 0; i < CC_NFEAT; i++) {
        cc_feat_page[i] = cc_drag_snap_page[i];
        cc_feat_row[i] = cc_drag_snap_row[i];
        cc_feat_col[i] = cc_drag_snap_col[i];
    }
    cc_model_pages = cc_drag_snap_pages;
}

static void cc_drag_preview(void)
{
    if(cc_drag_idx < 0 || cc_drag_idx >= CC_NFEAT) return;
    int drag = cc_drag_idx;
    cc_drag_restore();
    cc_feat_page[drag] = -1;
    if(cc_drag_target_valid) {
        int tp = cc_drag_target_page;
        int tr = cc_drag_target_row;
        int tc = cc_drag_target_col;
        cc_model_pages = tp >= cc_drag_snap_pages ? tp + 1
                                                  : cc_drag_snap_pages;
        if(tp == cc_drag_orig_page) {
            int s = cc_drag_orig_row * CC_COLS + cc_drag_orig_col;
            int t = tr * CC_COLS + tc;
            if(t != s) {
                int occupant = cc_slot_feature(tp, tr, tc, drag);
                if(occupant >= 0) {
                    int cells[CC_PER_PAGE + 1], its[CC_PER_PAGE + 1], n = 0;
                    if(s < t) {
                        for(int c = s + 1; c <= t; c++) {
                            int r = c / CC_COLS, co = c % CC_COLS;
                            for(int i = 0; i < CC_NFEAT; i++) {
                                if(i == drag) continue;
                                if(cc_feat_page[i] == tp &&
                                   cc_feat_row[i] == r &&
                                   cc_feat_col[i] == co) {
                                    cells[n] = c;
                                    its[n] = i;
                                    n++;
                                    break;
                                }
                            }
                        }
                        int prev = s;
                        for(int j = 0; j < n; j++) {
                            cc_feat_page[its[j]] = tp;
                            cc_feat_row[its[j]] = prev / CC_COLS;
                            cc_feat_col[its[j]] = prev % CC_COLS;
                            prev = cells[j];
                        }
                    } else {
                        for(int c = t; c < s; c++) {
                            int r = c / CC_COLS, co = c % CC_COLS;
                            for(int i = 0; i < CC_NFEAT; i++) {
                                if(i == drag) continue;
                                if(cc_feat_page[i] == tp &&
                                   cc_feat_row[i] == r &&
                                   cc_feat_col[i] == co) {
                                    cells[n] = c;
                                    its[n] = i;
                                    n++;
                                    break;
                                }
                            }
                        }
                        for(int j = 0; j < n; j++) {
                            int nc = (j + 1 < n) ? cells[j + 1] : s;
                            cc_feat_page[its[j]] = tp;
                            cc_feat_row[its[j]] = nc / CC_COLS;
                            cc_feat_col[its[j]] = nc % CC_COLS;
                        }
                    }
                }
            }
        } else {
            int occupant = cc_slot_feature(tp, tr, tc, drag);
            if(occupant >= 0 && cc_drag_orig_page >= 0) {
                cc_feat_page[occupant] = cc_drag_orig_page;
                cc_feat_row[occupant] = cc_drag_orig_row;
                cc_feat_col[occupant] = cc_drag_orig_col;
            }
        }
    }
}

static void cc_drag_set_target(int valid, int row, int col, int force)
{
    if(cc_drag_idx < 0) return;
    int page = cc_page;
    if(!force && valid == cc_drag_target_valid &&
       (!valid || (page == cc_drag_target_page &&
                   row == cc_drag_target_row &&
                   col == cc_drag_target_col)))
        return;
    cc_drag_target_valid = valid;
    cc_drag_target_page = page;
    cc_drag_target_row = row;
    cc_drag_target_col = col;
    cc_drag_preview();
    shell_dirty = 1;
}

static void cc_drag_begin(int idx, int x, int y)
{
    if(idx < 0 || idx >= CC_NFEAT) return;
    cc_model_load();
    cc_edit_mode = 1;
    cc_jiggle_bucket = -1;
    cc_drag_idx = idx;
    cc_drag_x = x;
    cc_drag_y = y;
    cc_drag_snap_pages = cc_model_pages;
    for(int i = 0; i < CC_NFEAT; i++) {
        cc_drag_snap_page[i] = cc_feat_page[i];
        cc_drag_snap_row[i] = cc_feat_row[i];
        cc_drag_snap_col[i] = cc_feat_col[i];
    }
    cc_drag_orig_page = cc_feat_page[idx];
    cc_drag_orig_row = cc_feat_row[idx];
    cc_drag_orig_col = cc_feat_col[idx];
    cc_drag_target_valid = 0;
    cc_drag_target_page = cc_page;
    cc_drag_target_row = cc_drag_orig_row;
    cc_drag_target_col = cc_drag_orig_col;
    int edge = cc_edge_zone();
    cc_drag_edge_dir = x < edge ? -1 : (x >= SW() - edge ? 1 : 0);
    cc_drag_edge_since = cc_now_ms();
    int r = 0, c = 0;
    int valid = cc_drag_map(x, y, &r, &c);
    cc_drag_set_target(valid, r, c, 1);
    shell_vibrate(16);
    shell_dirty = 1;
}

static void cc_drag_move(int x, int y)
{
    if(cc_drag_idx < 0) return;
    cc_drag_x = x;
    cc_drag_y = y;
    int r = 0, c = 0;
    int valid = cc_drag_map(x, y, &r, &c);
    cc_drag_set_target(valid, r, c, 0);
    int edge = cc_edge_zone();
    int dir = x < edge ? -1 : (x >= SW() - edge ? 1 : 0);
    if(dir != cc_drag_edge_dir) {
        cc_drag_edge_dir = dir;
        cc_drag_edge_since = cc_now_ms();
    }
    shell_dirty = 1;
}

static void cc_drag_end(int x, int y)
{
    int item = cc_drag_idx;
    if(item < 0) return;
    cc_drag_x = x;
    cc_drag_y = y;
    int r = 0, c = 0;
    int valid = cc_drag_map(x, y, &r, &c);
    cc_drag_set_target(valid, r, c, 0);
    int was_valid = cc_drag_target_valid;
    int tp = cc_drag_target_page, tr = cc_drag_target_row,
        tc = cc_drag_target_col;
    cc_drag_idx = -1;
    cc_drag_target_valid = 0;
    cc_drag_edge_dir = 0;
    if(was_valid && item >= 0 && item < CC_NFEAT) {
        cc_feat_page[item] = tp;
        cc_feat_row[item] = tr;
        cc_feat_col[item] = tc;
        int maxp = 0;
        for(int i = 0; i < CC_NFEAT; i++)
            if(cc_feat_page[i] >= maxp) maxp = cc_feat_page[i] + 1;
        cc_model_pages = maxp > 1 ? maxp : 1;
        if(cc_page >= cc_model_pages) cc_page = cc_model_pages - 1;
        if(cc_page < 0) cc_page = 0;
        cc_model_write();
        shell_vibrate(14);
    } else {
        cc_drag_restore();
    }
    shell_dirty = 1;
}

static void cc_done_rect(int *x, int *y, int *w, int *h)
{
    int land = SW() > SH();
    int pad = SDP(16);
    int hy = land ? SDP(8) : SDP(32);
    int dw = SDP(78), dh = land ? SDP(28) : SDP(32);
    int dx = SW() - pad - dw;
    int dy = hy - SDP(1);
    if(x) *x = dx;
    if(y) *y = dy;
    if(w) *w = dw;
    if(h) *h = dh;
}

int vq_cc_edit_active(void) { return cc_edit_mode; }
int vq_cc_press_active(void) { return cc_press_idx >= 0; }
int vq_cc_edit_drag_active(void)
{
    return cc_drag_idx >= 0 || cc_direct_idx >= 0 || cc_press_idx >= 0;
}

void vq_cc_edit_exit(void)
{
    if(cc_drag_idx >= 0) {
        cc_drag_idx = -1;
        cc_drag_restore();
    }
    cc_edit_mode = 0;
    cc_jiggle_bucket = -1;
    cc_press_idx = -1;
    cc_press_moved = 0;
    cc_direct_idx = -1;
    cc_swipe_active = 0;
    cc_drag_target_valid = 0;
    cc_drag_edge_dir = 0;
    shell_dirty = 1;
}

int vq_cc_edit_done_hit(int x, int y)
{
    if(!cc_edit_mode) return 0;
    int dx, dy, dw, dh;
    cc_done_rect(&dx, &dy, &dw, &dh);
    return x >= dx && x < dx + dw && y >= dy && y < dy + dh;
}

int vq_cc_long_press(int x, int y)
{
    cc_model_load();
    int idx = cc_feature_at(x, y);
    if(idx < 0) return 0;
    cc_edit_mode = 1;
    cc_jiggle_bucket = -1;
    cc_press_idx = idx;
    cc_press_x = x;
    cc_press_y = y;
    cc_press_moved = 0;
    cc_direct_idx = -1;
    cc_swipe_active = 0;
    shell_vibrate(12);
    shell_dirty = 1;
    return 1;
}

void vq_cc_press_move(int x, int y)
{
    if(cc_press_idx < 0) return;
    int ddx = x - cc_press_x, ddy = y - cc_press_y;
    if(!cc_press_moved &&
       ddx * ddx + ddy * ddy > SDP(16) * SDP(16)) {
        cc_press_moved = 1;
        cc_drag_begin(cc_press_idx, x, y);
    } else if(cc_press_moved) {
        cc_drag_move(x, y);
    }
}

int vq_cc_edit_drag_handle(int ox, int oy, int x, int y)
{
    if(!cc_edit_mode) return 0;
    if(cc_drag_idx >= 0) {
        cc_drag_move(x, y);
        return 1;
    }
    if(cc_direct_idx < 0) {
        int idx = cc_feature_at(ox, oy);
        if(idx < 0) return 0;
        cc_direct_idx = idx;
        cc_press_x = ox;
        cc_press_y = oy;
        cc_press_moved = 0;
    }
    int ddx = x - cc_press_x, ddy = y - cc_press_y;
    if(!cc_press_moved &&
       ddx * ddx + ddy * ddy > SDP(16) * SDP(16)) {
        cc_press_moved = 1;
        cc_drag_begin(cc_direct_idx, x, y);
    } else if(cc_press_moved) {
        cc_drag_move(x, y);
    }
    return 1;
}

void vq_cc_page_step(int dir)
{
    cc_model_load();
    if(dir > 0) {
        if(cc_page + 1 < cc_model_pages) cc_page++;
    } else if(dir < 0 && cc_page > 0) {
        cc_page--;
    }
    shell_dirty = 1;
}

int vq_cc_page_count(void) { cc_model_load(); return cc_model_pages; }
int vq_cc_page_current(void) { return cc_page; }

int vq_cc_swipe_drag(int ox, int oy, int x, int y)
{
    if(!vq_cc_grid_hit(ox, oy)) return 0;
    if(cc_swipe_active) return 1;
    int dx = x - ox, dy = y - oy;
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    if(adx <= ady) return 0;
    if(adx >= SDP(16)) {
        cc_swipe_active = 1;
        vq_cc_page_step(dx < 0 ? 1 : -1);
    }
    return 1;
}

void vq_cc_swipe_end(void) { cc_swipe_active = 0; }

int vq_cc_touch_drop(int x, int y)
{
    if(cc_press_idx >= 0) {
        if(cc_press_moved) cc_drag_end(x, y);
        cc_press_idx = -1;
        cc_press_moved = 0;
        return 1;
    }
    if(cc_direct_idx >= 0 || cc_drag_idx >= 0) {
        if(cc_drag_idx >= 0) cc_drag_end(x, y);
        cc_direct_idx = -1;
        cc_press_moved = 0;
        return 1;
    }
    return 0;
}

int vq_cc_anim_tick(void)
{
    if(shell_screen != S_CONTROL) return 0;
    int dirty = 0;
    int64_t now = cc_now_ms();
    if(cc_drag_idx >= 0) {
        if(cc_drag_edge_dir != 0 &&
           now - cc_drag_edge_since >= CC_EDGE_DWELL_MS) {
            int switched = 0;
            if(cc_drag_edge_dir > 0) {
                if(cc_page + 1 < cc_model_pages) {
                    cc_page++;
                    switched = 1;
                } else if(cc_model_pages < CC_MAX_PAGES) {
                    cc_model_pages++;
                    cc_page = cc_model_pages - 1;
                    switched = 1;
                }
            } else if(cc_page > 0) {
                cc_page--;
                switched = 1;
            }
            cc_drag_edge_dir = 0;
            cc_drag_edge_since = now;
            if(switched) {
                int r = 0, c = 0;
                int valid = cc_drag_map(cc_drag_x, cc_drag_y, &r, &c);
                cc_drag_set_target(valid, r, c, 1);
                shell_vibrate(8);
                dirty = 1;
            }
        }
    }
    if(cc_edit_mode && cc_drag_idx < 0) {
        int bucket = (int)(now / CC_JIGGLE_MS);
        if(bucket != cc_jiggle_bucket) {
            cc_jiggle_bucket = bucket;
            dirty = 1;
        }
    }
    return dirty;
}

void vq_cc_debug_geom(int *x, int *y, int *w, int *h, int *cw, int *ch,
                      int *page, int *pages, int *edit)
{
    if(x) *x = cc_grid_x;
    if(y) *y = cc_grid_y;
    if(w) *w = cc_grid_w;
    if(h) *h = cc_grid_h;
    if(cw) *cw = cc_grid_cell_w;
    if(ch) *ch = cc_grid_cell_h;
    if(page) *page = cc_page;
    if(pages) *pages = cc_model_pages;
    if(edit) *edit = cc_edit_mode;
}

static int cc_feature_active(int idx)
{
    switch(idx) {
    case 0: return shell_wifi_on() == 1;
    case 1: return vq_bt_up() != 0;
    case 2: return torch_on() != 0;
    case 3: return shell_theme_dark != 0;
    default: return 0;
    }
}

static void cc_feature_sub(int idx, char *out, size_t n)
{
    if(!n) return;
    out[0] = 0;
    switch(idx) {
    case 0: {
        int s = shell_wifi_on();
        snprintf(out, n, "%s", s < 0 ? "Không có" : s ? "Đang bật" : "Tắt");
        break;
    }
    case 1:
        snprintf(out, n, "%s", vq_bt_up() ? "Đang bật" : "Tắt");
        break;
    case 2:
        snprintf(out, n, "%s", torch_on() ? "Đang bật" : "Tắt");
        break;
    case 3:
        snprintf(out, n, "%s", shell_theme_dark ? "Tối" : "Sáng");
        break;
    case 4:
        snprintf(out, n, "%d°", nv_rotation());
        break;
    case 5:
        snprintf(out, n, "%s", "Màn hình");
        break;
    case 6:
        snprintf(out, n, "%s", "Trợ lý AI");
        break;
    case 7:
        snprintf(out, n, "%s", "Lịch sử");
        break;
    case 8:
        snprintf(out, n, "%s", "Hệ thống");
        break;
    case 9:
        snprintf(out, n, "%s", "Tắt máy");
        break;
    default:
        break;
    }
}

static void cc_feature_icon(vqe_node_t *p, int idx, int x, int y,
                            int cw, int ch, int jiggle)
{
    int active = cc_feature_active(idx);
    char sub[32] = "";
    cc_feature_sub(idx, sub, sizeof(sub));
    int jx = 0, jy = 0;
    if(jiggle) {
        int ph = cc_jiggle_bucket;
        if(ph < 0) ph = (int)(cc_now_ms() / CC_JIGGLE_MS);
        int amp = SDP(1);
        if(amp < 1) amp = 1;
        jx = ((idx + ph) & 1) ? amp : -amp;
        jy = (((idx >> 1) + (ph >> 1)) & 1) ? (amp / 2) : -(amp / 2);
    }
    int cell_x = x + jx, cell_y = y + jy;
    int label_h = SDP(15), sub_h = SDP(12);
    int icon_sz = SDP(50);
    if(icon_sz > cw - SDP(14)) icon_sz = cw - SDP(14);
    int reserve = SDP(4) + label_h + sub_h;
    if(icon_sz > ch - reserve) icon_sz = ch - reserve;
    if(icon_sz > cw - SDP(8)) icon_sz = cw - SDP(8);
    if(icon_sz < SDP(20)) icon_sz = SDP(20);
    int total = icon_sz + reserve;
    int cx = cell_x + cw / 2;
    int iy = cell_y + (ch - total) / 2;
    if(iy < cell_y) iy = cell_y;
    int ix = cx - icon_sz / 2;
    int rad = icon_sz * 30 / 100;
    if(active) {
        vq_fill(p, ix, iy, icon_sz, icon_sz, C(CC_ACCENT), 238, rad);
    } else {
        vqe_node_t *plate = vq_fill(p, ix, iy, icon_sz, icon_sz,
                                    C(0xFFFFFF), 28, rad);
        if(plate) {
            plate->style.border = C(0xFFFFFF);
            plate->style.border_opa = 30;
            plate->style.border_w = 1;
        }
    }
    int isz = icon_sz * 50 / 100;
    if(isz < SDP(16)) isz = SDP(16);
    vq_icon(p, shell_icon_cp(CC_FEATURES[idx].icon), cx - isz / 2,
            iy + (icon_sz - isz) / 2, isz,
            active ? C(0xFFFFFF) : CC_INK);
    int ly = iy + icon_sz + SDP(3);
    vqe_node_t *lab = vq_lab(p, CC_FEATURES[idx].label, SDP(12), CC_INK,
                             VQE_TEXT_CENTER);
    if(lab) vq_text_in(lab, cell_x, ly, cw, label_h, VQE_TEXT_CENTER);
    if(sub[0]) {
        vqe_node_t *sl = vq_lab(p, sub, SDP(9),
                                active ? C(0xEDE8FF) : CC_INK2,
                                VQE_TEXT_CENTER);
        if(sl)
            vq_text_in(sl, cell_x, ly + label_h, cw, sub_h, VQE_TEXT_CENTER);
    }
    if(!cc_edit_mode) {
        vqe_node_t *hit = vq_nd(p);
        if(hit) {
            vq_box(hit, x, y, cw, ch);
            hit->style.radius = SDP(18);
            vqe_node_set_tap(hit, vq_action,
                             (void *)(intptr_t)CC_FEATURES[idx].action);
        }
    }
}

static void cc_slot_highlight(vqe_node_t *p, int x, int y, int cw, int ch)
{
    int pad = SDP(4);
    vqe_node_t *n = vq_fill(p, x + pad, y + pad, cw - 2 * pad,
                            ch - 2 * pad, C(CC_ACCENT), 36, SDP(20));
    if(n) {
        n->style.border = C(CC_ACCENT);
        n->style.border_opa = 235;
        n->style.border_w = SDP(2);
        if(n->style.border_w < 2) n->style.border_w = 2;
    }
}

static void cc_page_dots(vqe_node_t *p, int x, int y, int w)
{
    if(cc_model_pages <= 1) return;
    int nd = cc_model_pages;
    if(nd > CC_MAX_PAGES) nd = CC_MAX_PAGES;
    int dot = SDP(7), gap = SDP(6);
    int total = nd * dot + (nd - 1) * gap;
    int dx = x + (w - total) / 2;
    for(int k = 0; k < nd; k++) {
        int cur = k == cc_page;
        vq_fill(p, dx + k * (dot + gap), y, dot, dot, C(0xFFFFFF),
                cur ? 240 : 100, dot / 2);
    }
}

static void cc_float_draw(vqe_node_t *p, int idx, int cx, int cy, int icon_sz)
{
    int active = cc_feature_active(idx);
    int rad = icon_sz * 30 / 100;
    int ix = cx - icon_sz / 2;
    int iy = cy - icon_sz / 2;
    vq_fill(p, ix + SDP(2), iy + SDP(10), icon_sz, icon_sz,
            C(0x000000), 28, rad);
    vq_fill(p, ix, iy + SDP(6), icon_sz, icon_sz, C(0x000000), 52, rad);
    vq_fill(p, ix, iy, icon_sz, icon_sz,
            active ? C(CC_ACCENT) : C(0xFFFFFF),
            active ? 248 : 64, rad);
    vqe_node_t *ring = vq_fill(p, ix, iy, icon_sz, icon_sz,
                               C(0xFFFFFF), 0, rad);
    if(ring) {
        ring->style.border = C(0xFFFFFF);
        ring->style.border_opa = 90;
        ring->style.border_w = 1;
    }
    int isz = icon_sz * 50 / 100;
    vq_icon(p, shell_icon_cp(CC_FEATURES[idx].icon), cx - isz / 2,
            cy - isz / 2, isz, active ? C(0xFFFFFF) : CC_INK);
    vqe_node_t *lab = vq_lab(p, CC_FEATURES[idx].label, SDP(12), CC_INK,
                             VQE_TEXT_CENTER);
    if(lab) {
        int lw = icon_sz * 2;
        vq_text_in(lab, cx - lw / 2, iy + icon_sz + SDP(6), lw, SDP(18),
                   VQE_TEXT_CENTER);
    }
}

static void cc_build_grid(vqe_node_t *panel, int gx, int gy, int gw, int gh)
{
    if(cc_drag_idx >= 0 && cc_drag_target_valid &&
       cc_drag_target_page == cc_page) {
        int tx = gx + cc_drag_target_col * cc_grid_cell_w;
        int ty = gy + cc_drag_target_row * cc_grid_cell_h;
        cc_slot_highlight(panel, tx, ty, cc_grid_cell_w, cc_grid_cell_h);
    }
    int jig = cc_edit_mode && cc_drag_idx < 0;
    for(int i = 0; i < CC_NFEAT; i++) {
        if(cc_feat_page[i] != cc_page) continue;
        int x = gx + cc_feat_col[i] * cc_grid_cell_w;
        int y = gy + cc_feat_row[i] * cc_grid_cell_h;
        cc_feature_icon(panel, i, x, y, cc_grid_cell_w, cc_grid_cell_h, jig);
    }
    if(cc_edit_mode) {
        int dx, dy, dw, dh;
        cc_done_rect(&dx, &dy, &dw, &dh);
        int ly = dy - cc_panel_top;
        vq_fill(panel, dx, ly, dw, dh, C(CC_ACCENT), 238, dh / 2);
        vqe_node_t *dl = vq_lab(panel, "Xong", SDP(14), C(0xFFFFFF),
                                VQE_TEXT_CENTER);
        if(dl) vq_text_in(dl, dx, ly, dw, dh, VQE_TEXT_CENTER);
    }
    int dots_y = gy + gh + SDP(8);
    if(dots_y + SDP(12) < cc_panel_h)
        cc_page_dots(panel, gx, dots_y, gw);
    if(cc_drag_idx >= 0 && cc_drag_idx < CC_NFEAT) {
        int sz = SDP(62);
        int cx = cc_drag_x;
        int cy = cc_drag_y - cc_panel_top;
        if(cx < sz / 2 + SDP(6)) cx = sz / 2 + SDP(6);
        if(cx > SW() - sz / 2 - SDP(6)) cx = SW() - sz / 2 - SDP(6);
        if(cy < sz / 2 + SDP(6)) cy = sz / 2 + SDP(6);
        if(cy > cc_panel_h - sz / 2 - SDP(6))
            cy = cc_panel_h - sz / 2 - SDP(6);
        cc_float_draw(panel, cc_drag_idx, cx, cy, sz);
    }
}

vqe_node_t *vq_build_control(vqe_node_t *root)
{
    /* Reload the app backdrop when the theme or the rotated display size
     * changed: a buffer captured at the old orientation would otherwise be
     * stretched/clipped onto the rotated sheet. */
    if(cc_app_bg_active && cc_app_bg &&
       (cc_app_bg_theme != shell_theme_dark ||
        cc_app_bg_w != SW() || cc_app_bg_h != SH()))
        vq_cc_backdrop_load();
    int app_bg_on = cc_app_bg_active && cc_app_bg != NULL;
    if(app_bg_on) {
        vqe_node_t *img = vqe_image_opaque(root, cc_app_bg,
                                           cc_app_bg_w, cc_app_bg_h);
        if(img) vq_box(img, 0, 0, SW(), SH());
    } else {
        int ww = 0, wh = 0;
        const uint32_t *bg = shell_cc_backdrop(&ww, &wh);
        if(bg) {
            vqe_node_t *img = vqe_image_opaque(root, bg, ww, wh);
            if(img) vq_box(img, 0, 0, SW(), SH());
        } else {
            wallpaper_dim(root, 150);
        }
    }

    cc_model_load();
    if(cc_page >= cc_model_pages) cc_page = cc_model_pages - 1;
    if(cc_page < 0) cc_page = 0;

    shell_volume = nv_volume_stream_level(nv_volume_selected_stream());
    cc_panel_top = nv_status_height() + SDP(4);
    cc_panel_h = SH() - cc_panel_top;
    if(cc_panel_h < 1) cc_panel_h = 1;
    cc_reveal_cur = cc_panel_h;
    cc_media_load(&cc_media_now);

    /* Clipped viewport: the panel is anchored at the top of the sheet area
     * and only the viewport height changes while dragging. */
    cc_view = vq_nd(root);
    vq_box(cc_view, 0, cc_panel_top, SW(), cc_panel_h);
    cc_view->style.bg_opa = 0;

    cc_panel = vq_nd(cc_view);
    vq_box(cc_panel, 0, 0, SW(), cc_panel_h);
    cc_panel->style.bg = C(0x241C3F);
    cc_panel->style.bg_opa = app_bg_on ? 242 : 176;
    cc_panel->style.radius = SDP(28);

    int land = SW() > SH();
    int pad = SDP(16);
    int margin = SDP(16), gap = SDP(10);
    int cw = SW() - 2 * margin;

    /* Handle + header (date left, settings gear / Xong pill right). */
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
    int date_w = land ? (SW() / 4 - pad) : (SW() - 2 * pad - SDP(32));
    if(date_w < SDP(80)) date_w = SDP(80);
    vq_text_in(dl, pad, hy, date_w, dh, VQE_TEXT_LEFT);
    if(!cc_edit_mode) {
        vq_icon(cc_panel, shell_icon_cp("settings"),
                SW() - pad - SDP(22), hy + SDP(1), SDP(22), CC_INK2);
        vqe_node_t *gear = vq_nd(cc_panel);
        vq_box(gear, SW() - pad - SDP(32), hy - SDP(7),
               SDP(40), dh + SDP(12));
        gear->style.radius = SDP(12);
        vqe_node_set_tap(gear, vq_action, (void *)(intptr_t)A_SETTINGS);
    }
    int y = hy + dh + SDP(6);

    int bmask = 4095 - 40;
    int bpct = (shell_bright - 40) * 100 / bmask;
    if(bpct < 0) bpct = 0;
    if(bpct > 100) bpct = 100;
    int vpct = shell_volume;
    if(vpct < 0) vpct = 0;
    if(vpct > 100) vpct = 100;
    int pill_cx = SW() / 2, pill_y = cc_panel_h - SDP(10);

    if(land) {
        int lw = (cw - gap) * 43 / 100;
        int rw = cw - lw - gap;
        int lx = margin, rx = lx + lw + gap;

        /* Stream tabs fit in the wide landscape header, right of the date
         * and left of the gear / Xong pill. */
        int chip_x = SW() / 4 + SDP(2);
        int chip_r = SW() - pad - (cc_edit_mode ? SDP(82) : SDP(34));
        int chip_y = hy - SDP(1);
        int chip_h = SDP(28);
        if(chip_x < pad) chip_x = pad;
        if(chip_y < 0) chip_y = 0;
        if(chip_r - chip_x >= SDP(120))
            cc_vol_chips(cc_panel, chip_x, chip_y, chip_r - chip_x,
                         chip_h, SDP(6));

        int ly = y;
        cc_slider(cc_panel, lx, ly, lw, "sun", bpct, 0);
        bright_x = lx + SDP(56);
        bright_w = lw - SDP(74);
        bright_y = cc_panel_top + ly;
        bright_h = SDP(58);
        ly += SDP(58) + SDP(8);
        cc_slider(cc_panel, lx, ly, lw, "volume", vpct, 1);
        vol_x = lx + SDP(56);
        vol_w = lw - SDP(74);
        vol_y = cc_panel_top + ly;
        vol_h = SDP(58);
        ly += SDP(58) + SDP(8);
        if(cc_media_now.active) {
            cc_media_card(cc_panel, lx, ly, lw, SDP(58), &cc_media_now);
            ly += SDP(58) + SDP(8);
        }

        int grid_top = y;
        int dot_h = SDP(22);
        int avail = cc_panel_h - SDP(12) - grid_top - dot_h;
        if(avail < SDP(150)) avail = SDP(150);
        int cell_h = avail / CC_ROWS;
        if(cell_h > SDP(92)) cell_h = SDP(92);
        if(cell_h < SDP(58)) cell_h = SDP(58);
        int gh = cell_h * CC_ROWS;
        cc_grid_set(cc_panel_top, rx, grid_top, rw, gh);
        cc_build_grid(cc_panel, rx, grid_top, rw, gh);
        pill_cx = lx + lw / 2;
        pill_y = cc_panel_h - SDP(8);
    } else {
        cc_slider(cc_panel, margin, y, cw, "sun", bpct, 0);
        bright_x = margin + SDP(56);
        bright_w = cw - SDP(74);
        bright_y = cc_panel_top + y;
        bright_h = SDP(58);
        y += SDP(58) + SDP(10);

        cc_slider(cc_panel, margin, y, cw, "volume", vpct, 1);
        vol_x = margin + SDP(56);
        vol_w = cw - SDP(74);
        vol_y = cc_panel_top + y;
        vol_h = SDP(58);
        y += SDP(58) + SDP(8);

        cc_vol_chips(cc_panel, margin, y, cw, SDP(40), SDP(6));
        y += SDP(40) + SDP(12);

        if(cc_media_now.active) {
            cc_media_card(cc_panel, margin, y, cw, SDP(84), &cc_media_now);
            y += SDP(84) + SDP(12);
        }

        int area_top = y;
        int area_bottom = cc_panel_h - SDP(14);
        int area_h = area_bottom - area_top;
        if(area_h < SDP(220)) area_h = SDP(220);
        int dot_h = SDP(22);
        int cell_h = (area_h - dot_h) / CC_ROWS;
        if(cell_h > SDP(112)) cell_h = SDP(112);
        if(cell_h < SDP(64)) cell_h = SDP(64);
        int gh = cell_h * CC_ROWS;
        int grid_top = area_top;
        int leftover = area_h - gh - dot_h;
        if(leftover > 0) grid_top += leftover / 2;
        cc_grid_set(cc_panel_top, margin, grid_top, cw, gh);
        cc_build_grid(cc_panel, margin, grid_top, cw, gh);
        pill_y = cc_panel_h - SDP(10);
    }

    /* Home Indicator pill is drawn centrally by nova-ui's nv_present()
     * overlay on top of every frame (auto contrast), so the sheet no longer
     * draws a duplicate pill here. The status bar is built last so it can
     * never be covered by the sheet. */
    (void)pill_cx;
    (void)pill_y;
    vq_status_bar(root, app_bg_on ? (shell_theme_dark ? 0 : 1) : 0);
    vq_toast(root);
    return root;
}

/* ---------- settings (One UI style list sheet) ---------- */
#define SET_HEAD_H  SDP(44)
#define SET_ROW_H   SDP(40)

/* ---------- settings search ---------- */
static char vq_set_q[48];
static int vq_set_qlen;
static int vq_set_sel;
static int vq_set_search, vq_set_page, vq_set_shift;

int vq_settings_search_active(void) { return vq_set_search; }
int vq_settings_search_kb_page(void) { return vq_set_page; }

static int set_q_match(const char *s, const char *q)
{
    if(!s || !*s || !*q) return 0;
    size_t ql = strlen(q);
    for(const char *p = s; *p; p++) {
        size_t i = 0;
        while(i < ql && p[i] &&
              tolower((unsigned char)p[i]) == tolower((unsigned char)q[i]))
            i++;
        if(i == ql) return 1;
    }
    return 0;
}

static int set_q_filter(const char *label, const char *sub)
{
    if(!vq_set_q[0]) return 1;
    return set_q_match(label, vq_set_q) || set_q_match(sub, vq_set_q);
}

void vq_settings_search_begin(void)
{
    vq_set_search = 1;
    vq_set_page = 0;
    vq_set_shift = 0;
    vq_set_sel = 0;
    shell_dirty = 1;
}

void vq_settings_search_end(void)
{
    vq_set_search = 0;
    vq_set_q[0] = 0;
    vq_set_qlen = 0;
    vq_set_sel = 0;
    shell_dirty = 1;
}

static void set_q_apply(const char *text)
{
    snprintf(vq_set_q, sizeof(vq_set_q), "%s", text ? text : "");
    vq_set_qlen = (int)strlen(vq_set_q);
    vq_set_sel = 0;
    shell_dirty = 1;
}

static void set_q_clear(void)
{
    vq_set_q[0] = 0;
    vq_set_qlen = 0;
    vq_set_sel = 0;
    shell_dirty = 1;
}

static void set_q_selall(void)
{
    vq_set_sel = vq_set_qlen > 0;
    shell_dirty = 1;
}

int vq_settings_search_clipmenu(int x, int y)
{
    (void)x;
    if(!vq_set_search) return 0;
    if(y < SDP(96) || y > SDP(148)) return 0;
    vq_clipmenu_open(x, y, vq_set_q, set_q_apply, set_q_clear, set_q_selall);
    return 1;
}

void vq_settings_search_clipboard_picker(void)
{
    vq_clip_picker_open(set_q_apply);
}

void vq_settings_search_key(const struct kb_key *k)
{
    if(!k) return;
    switch(k->code) {
    case K_SHIFT:
        vq_set_shift = !vq_set_shift;
        break;
    case K_PAGE:
        vq_set_page = !vq_set_page;
        break;
    case K_CHAR: {
        char c = k->label[0];
        if(vq_set_shift && c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        vq_set_shift = 0;
        if(vq_set_sel) {
            vq_set_q[0] = 0;
            vq_set_qlen = 0;
            vq_set_sel = 0;
        }
        if(vq_set_qlen < (int)sizeof(vq_set_q) - 1) {
            vq_set_q[vq_set_qlen++] = c;
            vq_set_q[vq_set_qlen] = 0;
        }
        break;
    }
    case K_SPACE:
        if(vq_set_sel) {
            vq_set_q[0] = 0;
            vq_set_qlen = 0;
            vq_set_sel = 0;
        }
        if(vq_set_qlen < (int)sizeof(vq_set_q) - 1) {
            vq_set_q[vq_set_qlen++] = ' ';
            vq_set_q[vq_set_qlen] = 0;
        }
        break;
    case K_BACK:
        if(vq_set_sel) {
            vq_set_q[0] = 0;
            vq_set_qlen = 0;
            vq_set_sel = 0;
        } else if(vq_set_qlen > 0)
            vq_set_q[--vq_set_qlen] = 0;
        break;
    default:
        return;
    }
    shell_dirty = 1;
}

/* Long-press Backspace: drop the word before the caret (the last run of
 * non-space characters plus one separator) in the settings search box. */
int vq_settings_search_backword(void)
{
    if(!vq_set_search) return 0;
    if(vq_set_sel) {
        vq_set_q[0] = 0;
        vq_set_qlen = 0;
        vq_set_sel = 0;
        shell_dirty = 1;
        return 1;
    }
    int n = vq_set_qlen;
    while(n > 0 && vq_set_q[n - 1] == ' ') n--;
    while(n > 0 && vq_set_q[n - 1] != ' ') n--;
    if(n == vq_set_qlen) return 0;
    vq_set_qlen = n;
    vq_set_q[n] = 0;
    shell_dirty = 1;
    return 1;
}

static int set_head(vqe_node_t *card, int x, int w, int y, const char *text)
{
    if(vq_set_q[0]) return y;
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
    if(!set_q_filter(label, sub)) return y;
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
vqe_node_t *vq_sub_screen(vqe_node_t *root, const char *title);
int vq_set_head(vqe_node_t *card, int x, int w, int y, const char *text);
int vq_set_row(vqe_node_t *card, int x, int y, int w, int h,
               const char *ic, unsigned plate, const char *label,
               const char *sub, const char *value,
               int sw, int sw_on, int chev, int action, int last);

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

vqe_node_t *vq_sub_screen(vqe_node_t *root, const char *title)
{
    return sub_screen(root, title);
}

int vq_set_head(vqe_node_t *card, int x, int w, int y, const char *text)
{
    return set_head(card, x, w, y, text);
}

int vq_set_row(vqe_node_t *card, int x, int y, int w, int h,
               const char *ic, unsigned plate, const char *label,
               const char *sub, const char *value,
               int sw, int sw_on, int chev, int action, int last)
{
    return set_row(card, x, y, w, h, ic, plate, label, sub, value,
                   sw, sw_on, chev, action, last);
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
    int tz_row_y = ry;
    ry = set_row(sl, x, ry, cw, rh, "wifi", 0x2A8FA8, "Múi giờ",
                 auto_on ? "Tự động theo nhà mạng" : "Chọn tay", tz, 0, 0, 1,
                 A_SEL_TZ, 1);
    sel_anchor_set(VQ_SEL_TZ, x, SDP(120) + tz_row_y, cw, rh);
    y += 2 * rh + SDP(12);

    vq_fill(sl, x, y, cw, 3 * rh, shell_theme_dark ? C(0x1C1C1E) : pal()->card,
            255, SDP(18));
    ry = y;
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Ngày",
                 auto_on ? "Tự động · chạm để chọn ngày"
                         : "Chạm để chọn ngày", dv, 0, 0, 1, A_DATE_PICK, 0);
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Giờ",
                 auto_on ? "Tự động · chạm để chọn giờ"
                         : "Chạm để chọn giờ", hv, 0, 0, 1, A_TIME_PICK, 0);
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Phút",
                 auto_on ? "Tự động · chạm để chọn phút"
                         : "Chạm để chọn phút", NULL, 0, 0, 1,
                 A_TIME_PICK_MIN, 1);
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
    if(i >= 5) {
        int sorted[16];
        int n = vq_folder_sorted(sorted, 16);
        int pos = i - 5;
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
    static const char *paths[5] = {
        "/opt/state/home_widget", "/opt/state/home_w_weather",
        "/opt/state/home_w_calendar", "/opt/state/home_widget_folder",
        "/opt/state/home_w_wallpaper"
    };
    if(i < 0 || i > 4)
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
                            i == 2 ? "Đã tắt lịch" :
                            i == 3 ? "Đã tắt thùng chứa" :
                                     "Đã tắt hình nền")
                         : (i == 0 ? "Đã thêm đồng hồ" :
                            i == 1 ? "Đã thêm thời tiết" :
                            i == 2 ? "Đã thêm lịch" :
                            i == 3 ? "Đã thêm thùng chứa" :
                                     "Đã thêm hình nền"));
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

/* Whole-shell zoom presets: every shell control is laid out through SDP(),
 * so these scale text and controls together. */
static const int ZOOM_PCTS[] = { 100, 110, 120 };
static const char *ZOOM_NAMES[] = { "Mặc định", "Chữ lớn", "Lớn" };
#define NZOOM_LEVELS ((int)(sizeof(ZOOM_PCTS) / sizeof(ZOOM_PCTS[0])))

static int zoom_level_for(int pct)
{
    int best = 0, bd = 1000000;
    for(int i = 0; i < NZOOM_LEVELS; i++) {
        int d = ZOOM_PCTS[i] > pct ? ZOOM_PCTS[i] - pct : pct - ZOOM_PCTS[i];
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
    int autorot = 0;
    {
        FILE *af = fopen("/opt/state/auto_rotate", "r");
        if(af) {
            if(fscanf(af, "%d", &autorot) != 1)
                autorot = 0;
            fclose(af);
        }
    }
    set_row(sl, x, ry, cw, rh, "rotate", 0x2A8FA8,
            "Tự động xoay màn hình", "Theo cảm biến gia tốc",
            NULL, 1, autorot, 0, A_ACC_AUTOROT, 1);
    vq_toast(root);
    return root;
}

/* ---------- display customization (vq_settings_sub == 17) ---------- */
vqe_node_t *vq_build_display_custom(vqe_node_t *root)
{
    vqe_node_t *sl = sub_screen(root, "Tùy chỉnh");
    const shell_pal_t *P = pal();
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;
    vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
    static const char *WN[] = { "Chuẩn", "Đậm vừa", "Đậm" };

    int fam = nv_font_family_index();
    int wt = nv_font_weight();
    int it = nv_font_italic();
    int flvl = font_level_for(shell_font_scale_percent());
    char fv[64];
    snprintf(fv, sizeof(fv), "%s · %d%%", FONT_NAMES[flvl], FONT_PCTS[flvl]);

    int zlvl = zoom_level_for(shell_display_scale_percent());
    char zv[64], zs[96];
    snprintf(zv, sizeof(zv), "%d%%", ZOOM_PCTS[zlvl]);
    snprintf(zs, sizeof(zs), "%s · hiển thị nhiều nội dung hơn",
             ZOOM_NAMES[zlvl]);
    vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
    set_row(sl, x, y, cw, rh, "rotate", 0x2A8FA8,
            "Thu phóng màn hình", zs,
            zv, 0, 0, 1, A_SEL_ZOOM, 1);
    sel_anchor_set(VQ_SEL_ZOOM, x, SDP(120) + y, cw, rh);
    y += rh + SDP(12);

    /* Live preview: drawn with shell_font() so it already uses the choice. */
    int ph = SDP(104);
    vq_fill(sl, x, y, cw, ph, card, 255, SDP(18));
    vqe_node_t *big = vq_lab(sl, "Aa", SDP(34), P->ink, VQE_TEXT_LEFT);
    vq_text_in(big, x + SDP(20), y + SDP(12), SDP(90), SDP(48),
               VQE_TEXT_LEFT);
    vqe_node_t *sm = vq_lab(sl, "NovaLinux · Điện thoại",
                            SDP(14), P->ink2, VQE_TEXT_LEFT);
    vq_text_in(sm, x + SDP(20), y + SDP(62), cw - SDP(40), SDP(26),
               VQE_TEXT_LEFT);
    y += ph + SDP(12);

    vq_fill(sl, x, y, cw, 4 * rh, card, 255, SDP(18));
    int ry = y;
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x8A78D8,
                 "Phông chữ", "Shell và mọi app hệ thống",
                 nv_font_family_label(fam), 0, 0, 1, A_SEL_FONT_FAMILY, 0);
    sel_anchor_set(VQ_SEL_FONT_FAMILY, x, SDP(120) + ry - rh, cw, rh);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
                 "Cỡ chữ", "Kích thước chữ toàn hệ thống", fv, 0, 0, 1,
                 A_SEL_FONT_SCALE, 0);
    sel_anchor_set(VQ_SEL_FONT_SCALE, x, SDP(120) + ry - rh, cw, rh);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x1A73E8,
                 "Độ đậm", "Nét chữ", WN[wt], 0, 0, 1, A_SEL_FONT_WEIGHT, 0);
    sel_anchor_set(VQ_SEL_FONT_WEIGHT, x, SDP(120) + ry - rh, cw, rh);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0xE37400,
                 "Chữ nghiêng", NULL, NULL, 1, it, 0, A_FONT_ITALIC, 1);
    y += 4 * rh + SDP(12);

    vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
    set_row(sl, x, y, cw, rh, "settings", 0xD93025,
            "Đặt lại mặc định", "Roboto · 100% · Chuẩn", NULL, 0, 0, 0,
            A_FONT_RESET, 1);

    vq_toast(root);
    return root;
}

/* ---------- select-field providers (org.vqeafengine.menu look) ---------- */

/* Screen-space anchors of the select rows, refreshed on every build of the
 * display-custom and date/time sub-screens (sub_screen scroll starts at
 * SDP(120)). */
static struct { int id, x, y, w, h; } sel_anchor_tbl[8];
static int sel_anchor_n;

static void sel_anchor_set(int id, int x, int y, int w, int h)
{
    for(int i = 0; i < sel_anchor_n; i++)
        if(sel_anchor_tbl[i].id == id) {
            sel_anchor_tbl[i].x = x; sel_anchor_tbl[i].y = y;
            sel_anchor_tbl[i].w = w; sel_anchor_tbl[i].h = h;
            return;
        }
    if(sel_anchor_n < (int)(sizeof(sel_anchor_tbl) / sizeof(sel_anchor_tbl[0]))) {
        sel_anchor_tbl[sel_anchor_n].id = id;
        sel_anchor_tbl[sel_anchor_n].x = x;
        sel_anchor_tbl[sel_anchor_n].y = y;
        sel_anchor_tbl[sel_anchor_n].w = w;
        sel_anchor_tbl[sel_anchor_n].h = h;
        sel_anchor_n++;
    }
}

void vq_sel_anchor(int id, int *x, int *y, int *w, int *h)
{
    for(int i = 0; i < sel_anchor_n; i++)
        if(sel_anchor_tbl[i].id == id) {
            *x = sel_anchor_tbl[i].x; *y = sel_anchor_tbl[i].y;
            *w = sel_anchor_tbl[i].w; *h = sel_anchor_tbl[i].h;
            return;
        }
    *x = *y = *w = *h = 0;
}

int vq_sel_fill(int id, const char **labels, int *cur, int max)
{
    static char scale_buf[5][40], zoom_buf[3][40];
    *cur = -1;
    if(id == VQ_SEL_FONT_FAMILY) {
        int n = nv_font_family_count();
        if(n > max) n = max;
        for(int i = 0; i < n; i++) labels[i] = nv_font_family_label(i);
        *cur = nv_font_family_index();
        return n;
    }
    if(id == VQ_SEL_FONT_SCALE) {
        int n = NFONT_LEVELS > max ? max : NFONT_LEVELS;
        for(int i = 0; i < n; i++) {
            snprintf(scale_buf[i], sizeof(scale_buf[i]), "%s · %d%%",
                     FONT_NAMES[i], FONT_PCTS[i]);
            labels[i] = scale_buf[i];
        }
        *cur = font_level_for(shell_font_scale_percent());
        return n;
    }
    if(id == VQ_SEL_FONT_WEIGHT) {
        static const char *WN[] = { "Chuẩn", "Đậm vừa", "Đậm" };
        int n = 3 > max ? max : 3;
        for(int i = 0; i < n; i++) labels[i] = WN[i];
        *cur = nv_font_weight();
        return n;
    }
    if(id == VQ_SEL_ZOOM) {
        int n = NZOOM_LEVELS > max ? max : NZOOM_LEVELS;
        for(int i = 0; i < n; i++) {
            snprintf(zoom_buf[i], sizeof(zoom_buf[i]), "%s · %d%%",
                     ZOOM_NAMES[i], ZOOM_PCTS[i]);
            labels[i] = zoom_buf[i];
        }
        *cur = zoom_level_for(shell_display_scale_percent());
        return n;
    }
    if(id == VQ_SEL_TZ) {
        int n = NTZS > max ? max : NTZS;
        char cur_tz[32] = "";
        nv_read_str("/opt/state/tz", cur_tz, sizeof(cur_tz));
        for(int i = 0; i < n; i++) {
            labels[i] = TZS[i].label;
            if(!strcmp(TZS[i].tz, cur_tz)) *cur = i;
        }
        return n;
    }
    return 0;
}

void vq_sel_choose(int id, int idx)
{
    static const char *WN[] = { "Chuẩn", "Đậm vừa", "Đậm" };
    if(id == VQ_SEL_FONT_FAMILY) {
        nv_font_family_set(idx);
        shell_toast("Phông chữ: %s", nv_font_family_label(idx));
    } else if(id == VQ_SEL_FONT_SCALE) {
        if(idx >= 0 && idx < NFONT_LEVELS) {
            shell_set_font_scale(FONT_PCTS[idx]);
            shell_toast("Cỡ chữ: %s (%d%%)", FONT_NAMES[idx], FONT_PCTS[idx]);
        }
    } else if(id == VQ_SEL_FONT_WEIGHT) {
        if(idx >= 0 && idx < 3) {
            nv_font_weight_set(idx);
            shell_toast("Độ đậm: %s", WN[idx]);
        }
    } else if(id == VQ_SEL_ZOOM) {
        if(idx >= 0 && idx < NZOOM_LEVELS) {
            shell_set_display_scale(ZOOM_PCTS[idx]);
            shell_toast("Thu phóng: %s (%d%%)", ZOOM_NAMES[idx], ZOOM_PCTS[idx]);
        }
    } else if(id == VQ_SEL_TZ) {
        vq_tz_pick(idx);
    }
    shell_dirty = 1;
}

vqe_node_t *vq_build_widget_picker(vqe_node_t *root)
{
    vqe_node_t *sl = sub_screen(root, "Tiện ích");
    const shell_pal_t *P = pal();
    int cw = SW() - SDP(32), x = SDP(16), y = SDP(8), rh = SET_ROW_H;
    int legacy = nv_read_int("/opt/state/home_widgets", 1);
    int sorted[16];
    int nf = vq_folder_sorted(sorted, 16);
    int rows = 5 + nf;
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
                 A_WIDGET_BASE + 3, 0);
    ry = set_row(sl, x, ry, cw, rh, "wallpaper", 0x8E6BD8, "Hình nền",
                 "Xem trước & sửa hình nền, đồng bộ với ứng dụng Hình nền",
                 NULL, 1, nv_read_int("/opt/state/home_w_wallpaper", 0), 0,
                 A_WIDGET_BASE + 4, nf == 0);
    for(int j = 0; j < nf; j++) {
        int fi = sorted[j];
        ry = set_row(sl, x, ry, cw, rh, "files", 0x2A8FA8,
                     vq_folder_name(fi),
                     vq_folder_locked(fi) ? "Thùng chứa · có PIN"
                                          : "Thùng chứa",
                     NULL, 1, vq_folder_widget_is_pinned(fi), 0,
                     A_WIDGET_BASE + 5 + j, j == nf - 1);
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

/* Adapter alias ("visible name") and discoverability. Both go through
 * bluetoothctl, which talks to org.bluez.Adapter1 on hci0. The chosen name is
 * also kept in /opt/bluetooth/name so rootfs-overlay/init can re-apply it on
 * every boot instead of depending on BlueZ's settings file alone. */
static char bt_name_buf[64];
static int bt_name_len, bt_name_sel, bt_name_edit, bt_name_page, bt_name_shift;

const char *vq_bt_alias(void)
{
	static char alias[64];
	alias[0] = 0;
	FILE *p = popen("bluetoothctl show 2>/dev/null", "r");
	if(p) {
		char line[160];
		while(fgets(line, sizeof(line), p)) {
			char *a = strstr(line, "Alias:");
			if(!a)
				continue;
			char *v = a + 6;
			while(*v == ' ' || *v == '\t')
				v++;
			char *nl = strchr(v, '\n');
			if(nl)
				*nl = 0;
			snprintf(alias, sizeof(alias), "%s", v);
			break;
		}
		pclose(p);
	}
	return alias[0] ? alias : "LinuxViolet-Phone";
}

int vq_bt_discoverable(void)
{
	FILE *p = popen("bluetoothctl show 2>/dev/null", "r");
	if(!p)
		return 0;
	int disc = 0;
	char line[160];
	while(fgets(line, sizeof(line), p))
		if(strstr(line, "Discoverable: yes"))
			disc = 1;
	pclose(p);
	return disc;
}

void vq_bt_discoverable_toggle(void)
{
	int on = !vq_bt_discoverable();
	int rc = on
		? system("bluetoothctl discoverable on >/tmp/btdisc.log 2>&1; "
			 "bluetoothctl pairable on >>/tmp/btdisc.log 2>&1")
		: system("bluetoothctl discoverable off >/tmp/btdisc.log 2>&1; "
			 "bluetoothctl pairable off >>/tmp/btdisc.log 2>&1");
	(void)rc;
	shell_toast(on ? "Đã bật phát hiện" : "Đã tắt phát hiện");
	shell_dirty = 1;
}

int vq_bt_name_active(void) { return bt_name_edit; }
int vq_bt_name_kb_page(void) { return bt_name_page; }

void vq_bt_name_begin(void)
{
	snprintf(bt_name_buf, sizeof(bt_name_buf), "%s", vq_bt_alias());
	bt_name_len = (int)strlen(bt_name_buf);
	bt_name_sel = 0;
	bt_name_page = 0;
	bt_name_shift = 0;
	bt_name_edit = 1;
	shell_dirty = 1;
}

void vq_bt_name_end(void)
{
	bt_name_edit = 0;
	shell_dirty = 1;
}

void vq_bt_name_key(const struct kb_key *k)
{
	if(!k)
		return;
	switch(k->code) {
	case K_SHIFT:
		bt_name_shift = !bt_name_shift;
		break;
	case K_PAGE:
		bt_name_page = !bt_name_page;
		break;
	case K_CHAR: {
		char c = k->label[0];
		if(bt_name_shift && c >= 'a' && c <= 'z')
			c = (char)(c - 32);
		bt_name_shift = 0;
		if(c == '\'' || c == '"' || c == '\\' || c == '/' || c == '`')
			break;
		if(bt_name_sel) {
			bt_name_buf[0] = 0;
			bt_name_len = 0;
			bt_name_sel = 0;
		}
		if(bt_name_len < (int)sizeof(bt_name_buf) - 1) {
			bt_name_buf[bt_name_len++] = c;
			bt_name_buf[bt_name_len] = 0;
		}
		break;
	}
	case K_SPACE:
		if(bt_name_sel) {
			bt_name_buf[0] = 0;
			bt_name_len = 0;
			bt_name_sel = 0;
		}
		if(bt_name_len < (int)sizeof(bt_name_buf) - 1) {
			bt_name_buf[bt_name_len++] = ' ';
			bt_name_buf[bt_name_len] = 0;
		}
		break;
	case K_BACK:
		if(bt_name_sel) {
			bt_name_buf[0] = 0;
			bt_name_len = 0;
			bt_name_sel = 0;
		} else if(bt_name_len > 0)
			bt_name_buf[--bt_name_len] = 0;
		break;
	default:
		return;
	}
	shell_dirty = 1;
}

int vq_bt_name_backword(void)
{
	if(!bt_name_edit)
		return 0;
	if(bt_name_sel) {
		bt_name_buf[0] = 0;
		bt_name_len = 0;
		bt_name_sel = 0;
		shell_dirty = 1;
		return 1;
	}
	int n = bt_name_len;
	while(n > 0 && bt_name_buf[n - 1] == ' ')
		n--;
	while(n > 0 && bt_name_buf[n - 1] != ' ')
		n--;
	if(n == bt_name_len)
		return 0;
	bt_name_len = n;
	bt_name_buf[n] = 0;
	shell_dirty = 1;
	return 1;
}

void vq_bt_name_commit(void)
{
	char name[64];
	int n = 0;
	for(int i = 0; i < bt_name_len && n < (int)sizeof(name) - 1; i++) {
		char c = bt_name_buf[i];
		if(c == '\'' || c == '"' || c == '\\' || c == '/' || c == '`')
			continue;
		name[n++] = c;
	}
	while(n > 0 && name[n - 1] == ' ')
		n--;
	name[n] = 0;
	if(n == 0) {
		shell_toast("Tên không được để trống");
		return;
	}
	FILE *f = fopen("/opt/bluetooth/name", "w");
	if(f) {
		fprintf(f, "%s\n", name);
		fclose(f);
	}
	char cmd[192];
	snprintf(cmd, sizeof(cmd),
		 "bluetoothctl system-alias '%s' >/tmp/btname.log 2>&1", name);
	int rc = system(cmd);
	(void)rc;
	snprintf(bt_name_buf, sizeof(bt_name_buf), "%s", name);
	bt_name_len = n;
	bt_name_edit = 0;
	shell_toast("Đã đổi tên thành %s", name);
	shell_dirty = 1;
}

/* ---------- Bluetooth pairing prompt (system modal) ----------
 * nova-btagent registers org.bluez.Agent1 on the system bus and writes each
 * pairing request to /opt/state/bt_pair.req ("<mac> <has_passkey> <passkey>").
 * The shell shows this modal on top of whatever is on screen and answers
 * "yes"/"no" in /opt/state/bt_pair.ans; the agent then accepts or rejects the
 * request with bluetoothd and marks the device trusted. */
#define BT_PAIR_REQ "/opt/state/bt_pair.req"
#define BT_PAIR_ANS "/opt/state/bt_pair.ans"

static int btpair_active;
static char btpair_mac[24];
static char btpair_name[64];
static int btpair_has_pass, btpair_pass;
static int btpair_btn_rej[4], btpair_btn_ok[4];

int vq_btpair_active(void) { return btpair_active; }

#ifdef NOVA_SHELL_HOST
void vq_btpair_preview(const char *mac, const char *name, int has_pass, int pass)
{
	snprintf(btpair_mac, sizeof(btpair_mac), "%s", mac);
	snprintf(btpair_name, sizeof(btpair_name), "%s", name);
	btpair_has_pass = has_pass;
	btpair_pass = pass;
	btpair_active = 1;
}
#endif

static void btpair_answer(int yes)
{
	if(!btpair_active)
		return;
	FILE *f = fopen(BT_PAIR_ANS, "w");
	if(f) {
		fputs(yes ? "yes\n" : "no\n", f);
		fclose(f);
	}
	btpair_active = 0;
	shell_toast(yes ? "Đã chấp nhận ghép đối %s" : "Đã từ chối %s",
		    btpair_name[0] ? btpair_name : btpair_mac);
	shell_dirty = 1;
}

static void btpair_name_lookup(const char *mac, char *out, size_t n)
{
	out[0] = 0;
	char cmd[128];
	snprintf(cmd, sizeof(cmd),
		 "bluetoothctl info %s 2>/dev/null | sed -n \"s/^[ \\t]*Name: //p\"",
		 mac);
	FILE *p = popen(cmd, "r");
	if(!p)
		return;
	if(fgets(out, (int)n, p)) {
		char *nl = strchr(out, '\n');
		if(nl)
			*nl = 0;
	}
	pclose(p);
}

/* Cheap: one stat() per frame, so the loop can call it freely. */
int vq_btpair_poll(void)
{
#ifdef NOVA_SHELL_HOST
	return 0;
#endif
	if(btpair_active) {
		struct stat st;
		if(stat(BT_PAIR_REQ, &st) != 0 || st.st_size == 0) {
			btpair_active = 0;
			shell_dirty = 1;
		}
		return 0;
	}
	FILE *f = fopen(BT_PAIR_REQ, "r");
	if(!f)
		return 0;
	char line[128] = { 0 };
	if(!fgets(line, sizeof(line), f)) {
		fclose(f);
		return 0;
	}
	fclose(f);
	int has = 0;
	unsigned pass = 0;
	if(sscanf(line, "%23s %d %u", btpair_mac, &has, &pass) < 1)
		return 0;
	btpair_has_pass = has;
	btpair_pass = (int)pass;
	btpair_name_lookup(btpair_mac, btpair_name, sizeof(btpair_name));
	btpair_active = 1;
	shell_dirty = 1;
	return 1;
}

int vq_btpair_tap(int x, int y)
{
	if(!btpair_active)
		return 0;
	if(x >= btpair_btn_ok[0] && x < btpair_btn_ok[0] + btpair_btn_ok[2] &&
	   y >= btpair_btn_ok[1] && y < btpair_btn_ok[1] + btpair_btn_ok[3]) {
		btpair_answer(1);
		return 1;
	}
	if(x >= btpair_btn_rej[0] && x < btpair_btn_rej[0] + btpair_btn_rej[2] &&
	   y >= btpair_btn_rej[1] && y < btpair_btn_rej[1] + btpair_btn_rej[3]) {
		btpair_answer(0);
		return 1;
	}
	return 1;
}

void vq_build_btpair(vqe_node_t *root)
{
	const shell_pal_t *P = pal();
	vq_fill(root, 0, 0, SW(), SH(), C(0x000000), 180, 0);
	int cw = SW() - SDP(40), x = SDP(20);
	int h = SDP(300), y = (SH() - h) / 2;
	vqe_color_t card = shell_theme_dark ? C(0x1C1C1E) : P->card;
	vq_fill(root, x, y, cw, h, card, 255, SDP(22));
	vq_fill(root, x + SDP(20), y + SDP(22), SDP(40), SDP(40), C(0x1A73E8), 255,
		SDP(10));
	vq_icon(root, shell_icon_cp("bluetooth"), x + SDP(32), y + SDP(34),
		SDP(16), C(0xFFFFFF));
	vqe_node_t *t = vq_lab(root, "Yêu cầu ghép nối Bluetooth", SDP(17),
			       P->ink, VQE_TEXT_LEFT);
	vq_text_in(t, x + SDP(72), y + SDP(28), cw - SDP(90), SDP(28),
		   VQE_TEXT_LEFT);
	const char *nm = btpair_name[0] ? btpair_name : btpair_mac;
	vqe_node_t *d = vq_lab(root, nm, SDP(14), P->ink, VQE_TEXT_LEFT);
	vq_text_in(d, x + SDP(20), y + SDP(86), cw - SDP(40), SDP(24),
		   VQE_TEXT_LEFT);
	vqe_node_t *m = vq_lab(root, btpair_mac, SDP(12), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(m, x + SDP(20), y + SDP(112), cw - SDP(40), SDP(20),
		   VQE_TEXT_LEFT);
	char buf[96];
	if(btpair_has_pass)
		snprintf(buf, sizeof(buf),
			 "Mã xác nhận: %06d - đối chiếu với màn hình thiết bị kia",
			 btpair_pass);
	else
		snprintf(buf, sizeof(buf),
			 "Thiết bị này muốn ghép đôi. Chỉ chấp nhận nếu bạn đang cầm nó.");
	vqe_node_t *p = vq_lab(root, buf, SDP(12), P->ink2, VQE_TEXT_LEFT);
	p->flags |= VQE_FLAG_MULTILINE;
	vq_text_in(p, x + SDP(20), y + SDP(142), cw - SDP(40), SDP(46),
		   VQE_TEXT_LEFT);

	int bw = (cw - SDP(56)) / 2, bh = SDP(48);
	int by = y + h - SDP(22) - bh;
	int bx1 = x + SDP(20), bx2 = bx1 + bw + SDP(16);
	btpair_btn_rej[0] = bx1;
	btpair_btn_rej[1] = by;
	btpair_btn_rej[2] = bw;
	btpair_btn_rej[3] = bh;
	btpair_btn_ok[0] = bx2;
	btpair_btn_ok[1] = by;
	btpair_btn_ok[2] = bw;
	btpair_btn_ok[3] = bh;
	vq_fill(root, bx1, by, bw, bh,
		shell_theme_dark ? C(0x2C2C2E) : P->card_hi, 255, SDP(14));
	vqe_node_t *r1 = vq_lab(root, "Từ chối", SDP(14), P->ink,
				VQE_TEXT_CENTER);
	vq_text_in(r1, bx1, by + SDP(12), bw, SDP(24), VQE_TEXT_CENTER);
	vq_fill(root, bx2, by, bw, bh, C(0x1A73E8), 255, SDP(14));
	vqe_node_t *r2 = vq_lab(root, "Tin cậy & Ghép nối", SDP(14), C(0xFFFFFF),
				VQE_TEXT_CENTER);
	vq_text_in(r2, bx2, by + SDP(12), bw, SDP(24), VQE_TEXT_CENTER);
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

	if(bt_name_edit) {
		vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
		set_row(sl, x, y, cw, rh, "bluetooth", 0x1A73E8, "Tên thiết bị",
			"Tên máy khác thấy khi quét", bt_name_buf[0] ? bt_name_buf : "…",
			0, 0, 0, 0, 1);
		y += rh + SDP(10);
		vq_fill(sl, x, y, cw, rh * 2, card, 255, SDP(18));
		set_row(sl, x, y, cw, rh, "back", 0x5F6368, "Huỷ", NULL, NULL,
			0, 0, 0, A_BT_NAME_CANCEL, 0);
		set_row(sl, x, y + rh, cw, rh, "check", 0x1EA54C, "Lưu tên", NULL,
			NULL, 0, 0, 0, A_BT_NAME_OK, 1);
		y += rh * 2;
		struct kb_geo kg;
		vq_kb_sheet_geo(&kg, 1);
		vq_kb_draw_geo_ex(sl, &kg, bt_name_page, bt_name_shift, 0, NULL);
		vq_toast(root);
		return root;
	}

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

	/* identity: visible name + discoverability */
	vq_fill(sl, x, y, cw, rh * 2, card, 255, SDP(18));
	set_row(sl, x, y, cw, rh, "keyboard", 0x1A73E8, "Tên thiết bị",
		"Tên máy khác thấy khi quét Bluetooth", vq_bt_alias(), 0, 0, 1,
		A_BT_NAME, 0);
	set_row(sl, x, y + rh, cw, rh, "eye", 0x1A73E8,
		"Có thể được phát hiện",
		"Cho phép máy khác quét thấy và ghép đôi",
		vq_bt_discoverable() ? "Bật" : "Tắt", 1,
		vq_bt_discoverable(), 0, A_BT_DISC, 1);
	y += rh * 2 + SDP(10);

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

	char fbuf[128];
	snprintf(fbuf, sizeof(fbuf),
		 "Máy này được tìm thấy với tên \"%s\" khi bật phát hiện.",
		 vq_bt_alias());
	vqe_node_t *foot = vq_lab(sl, fbuf, SDP(11), P->ink3, VQE_TEXT_LEFT);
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
static int fold_sel;

int vq_folder_rename_active(void) { return fold_mode == 3; }

void vq_folder_rename_key(char c)
{
    if(fold_sel) {
        fold_name[0] = 0;
        fold_name_len = 0;
        fold_sel = 0;
    }
    if(fold_name_len < (int)sizeof(fold_name) - 1) {
        fold_name[fold_name_len++] = c;
        fold_name[fold_name_len] = 0;
    }
    shell_dirty = 1;
}

void vq_folder_rename_back(void)
{
    if(fold_sel) {
        fold_name[0] = 0;
        fold_name_len = 0;
        fold_sel = 0;
    } else if(fold_name_len > 0)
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

void vq_folder_clear(void)
{
    fold_name[0] = 0;
    fold_name_len = 0;
    fold_sel = 0;
    shell_dirty = 1;
}

static void vq_folder_selall(void)
{
    fold_sel = fold_name_len > 0;
    shell_dirty = 1;
}

int vq_folder_clipmenu(int x, int y)
{
    if(fold_mode != 3)
        return 0;
    int fw = SW() * 72 / 100;
    int fx = SW() / 2 - fw / 2;
    int fy = SH() * 30 / 100;
    int fh = SDP(52);
    if(x < fx || x > fx + fw || y < fy - SDP(20) || y > fy + fh + SDP(20))
        return 0;
    vq_clipmenu_open(x, y, fold_name, vq_folder_clip_apply, vq_folder_clear,
                     vq_folder_selall);
    return 1;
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

/* Long-press Backspace while renaming: drop the last word (Telex buffer
 * included) instead of a single character. */
int vq_folder_kb_backword(void)
{
    if(!vq_folder_rename_active()) return 0;
    kb_telex_end(&fold_telex);
    if(fold_sel) {
        fold_name[0] = 0;
        fold_name_len = 0;
        fold_sel = 0;
        shell_dirty = 1;
        return 1;
    }
    int n = fold_name_len;
    while(n > 0 && fold_name[n - 1] == ' ') n--;
    while(n > 0 && fold_name[n - 1] != ' ') n--;
    if(n == fold_name_len) return 0;
    fold_name_len = n;
    fold_name[n] = 0;
    shell_dirty = 1;
    return 1;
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
    fold_sel = 0;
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
    vq_kb_sheet_geo(&g, vq_folder_rename_active() ? 1 : 0);
    vq_kb_draw_geo_ex(root, &g, page, fold_kb_shift,
                      vq_folder_rename_active() ? fold_telex.active : 0, NULL);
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
        if(fold_sel && fold_name_len > 0)
            vq_fill(root, fx + SDP(8), fy + SDP(6), fw - SDP(16) - SDP(44),
                    fh - SDP(12), P->accent, 90, SDP(10));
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

/* ---------- keyboard settings pages (vq_settings_sub 27..29) ---------- */
/* Material You Expressive settings matching the reference: pastel mint page,
 * soft circular back/reset buttons, bold olive section headers, grey wrapped
 * descriptions and dark-olive switches with white check thumbs. */

static int kb_notes_expanded;

static vqe_font_t *kb_vq_bold_font(int px)
{
    int eff = px * shell_font_scale_percent() / 100;
    if(eff < 6) eff = 6;
    vqe_font_t *f = vqe_font_open_style(nv_font_family_path(nv_font_family_index()),
                                        eff, 2, (uint8_t)nv_font_italic());
    return f ? f : shell_font(px);
}

static vqe_node_t *kb_vq_label(vqe_node_t *p, const char *text, int px, uint32_t rgb,
                               int bold, int wrap, int align,
                               int x, int y, int w, int h)
{
    vqe_font_t *f = bold ? kb_vq_bold_font(px) : shell_font(px);
    vqe_node_t *n = vqe_label(p, text, f, C(rgb));
    if(!n) return NULL;
    n->style.wrap = wrap ? true : false;
    n->style.text_align = (vqe_text_align_t)align;
    vq_box(n, x, y, w, h);
    return n;
}

static const char *kb_vq_theme_name(int t)
{
    switch(t) {
    case 1: return "Lavender mơ";
    case 2: return "Peach kem";
    case 3: return "Sky mist";
    case 4: return "Olive đêm";
    default: return "Mint pastel";
    }
}

static vqe_node_t *kb_vq_hdr(vqe_node_t *root, const struct kb_palette *kp,
                             const char *title, int with_reset)
{
    vq_fill(root, 0, 0, SW(), SH(), C(kp->bg), 255, 0);
    vq_status_bar_light(root);
    int bd = SDP(38), y = SDP(44);
    int cx0 = SDP(16), cy0 = y;
    vq_fill(root, cx0, cy0, bd, bd, C(kp->card), 255, bd / 2);
    vq_icon(root, shell_icon_cp("back"), cx0 + (bd - SDP(18)) / 2,
            cy0 + (bd - SDP(18)) / 2, SDP(18), C(kp->text));
    {
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, SDP(6), y - SDP(8), SDP(56), SDP(54));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_BACK);
    }
    int tw = SW() - SDP(68) - (with_reset ? SDP(64) : SDP(20));
    kb_vq_label(root, title, SDP(20), kp->text, 1, 0, VQE_TEXT_LEFT,
                SDP(66), y, tw, bd);

    if(with_reset) {
        int rx = SW() - SDP(16) - bd;
        vq_fill(root, rx, cy0, bd, bd, C(kp->card), 255, bd / 2);
        vq_icon(root, shell_icon_cp("refresh"), rx + (bd - SDP(18)) / 2,
                cy0 + (bd - SDP(18)) / 2, SDP(18), C(kp->header));
        vqe_node_t *hit = vq_nd(root);
        vq_box(hit, rx - SDP(8), y - SDP(8), SDP(56), SDP(54));
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)A_KB_RESET);
    }

    int top = y + bd + SDP(14);
    vqe_node_t *sl = vq_nd(root);
    vq_box(sl, 0, top, SW(), SH() - top);
    sl->flags |= VQE_FLAG_SCROLL;
    settings_view = sl;
    return sl;
}

static int kb_vq_sec_hdr(vqe_node_t *sl, const struct kb_palette *kp,
                         int x, int y, int w, const char *text)
{
    kb_vq_label(sl, text, SDP(13), kp->header, 1, 0, VQE_TEXT_LEFT,
                x + SDP(2), y, w - SDP(4), SDP(26));
    return y + SDP(34);
}

static int kb_vq_sw_row(vqe_node_t *sl, const struct kb_palette *kp,
                        int x, int y, int w,
                        const char *title, const char *sub, int on, int slot)
{
    int rh = SDP(106);
    kb_vq_label(sl, title, SDP(14), kp->text, 1, 0, VQE_TEXT_LEFT,
                x + SDP(2), y + SDP(6), w - SDP(66), SDP(24));
    kb_vq_label(sl, sub, SDP(12), kp->desc, 0, 1, VQE_TEXT_LEFT,
                x + SDP(2), y + SDP(32), w - SDP(66), SDP(56));

    int pw = SDP(38), ph = SDP(22);
    int px = x + w - pw - SDP(2), py = y + (rh - ph) / 2 - SDP(2);
    vq_fill(sl, px, py, pw, ph, C(on ? kp->olive_bg : kp->off_bg), 255, ph / 2);
    int kw = ph - SDP(4);
    int kx = on ? px + pw - kw - SDP(2) : px + SDP(2);
    vq_fill(sl, kx, py + SDP(2), kw, kw, C(0xFFFFFF), 255, kw / 2);
    if(on)
        vq_icon(sl, shell_icon_cp("check"), kx + (kw - SDP(11)) / 2,
                py + SDP(2) + (kw - SDP(11)) / 2, SDP(11), C(kp->olive_bg));

    vqe_node_t *hit = vq_nd(sl);
    vq_box(hit, x, y, w, rh);
    vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)(A_KB_TOGGLE_BASE + slot));
    return y + rh;
}

static int kb_vq_card_row(vqe_node_t *card, const struct kb_palette *kp,
                          int cx, int cy, int cw, int rh,
                          unsigned icon_cp, const char *title, const char *sub,
                          const char *val, int chev, int action, int last)
{
    int ps = SDP(30);
    vq_fill(card, cx + SDP(10), cy + (rh - ps) / 2, ps, ps, C(kp->bg), 255, SDP(10));
    vq_icon(card, icon_cp, cx + SDP(10) + (ps - SDP(17)) / 2,
            cy + (rh - SDP(17)) / 2, SDP(17), C(kp->accent));
    int tx = cx + SDP(10) + ps + SDP(10);
    int rz = SDP(64);
    kb_vq_label(card, title, SDP(14), kp->text, 1, 0, VQE_TEXT_LEFT,
                tx, cy + (sub ? SDP(7) : (rh - SDP(22)) / 2),
                cw - tx + cx - rz - SDP(10), SDP(22));
    if(sub)
        kb_vq_label(card, sub, SDP(11), kp->desc, 0, 0, VQE_TEXT_LEFT,
                    tx, cy + SDP(28), cw - tx + cx - rz - SDP(10), SDP(18));
    if(val)
        kb_vq_label(card, val, SDP(12), kp->accent, 0, 0, VQE_TEXT_RIGHT,
                    cx, cy + (rh - SDP(18)) / 2, cw - SDP(34), SDP(18));
    if(chev)
        vq_icon(card, shell_icon_cp("chevron_right"),
                cx + cw - SDP(22), cy + (rh - SDP(12)) / 2, SDP(12), C(kp->desc));
    if(!last)
        vq_fill(card, tx, cy + rh - 1, cw - (tx - cx) - SDP(14), 1,
                C(kp->desc), 30, 0);
    vqe_node_t *hit = vq_nd(card);
    vq_box(hit, cx, cy, cw, rh);
    vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)action);
    return cy + rh;
}

static vqe_node_t *kb_vq_build_main(vqe_node_t *root)
{
    struct kb_palette kp;
    kb_theme_palette(kb_theme_current(), &kp);
    vqe_node_t *sl = kb_vq_hdr(root, &kp, "Cài đặt bàn phím", 1);
    int x = SDP(20), w = SW() - SDP(40), y = SDP(10);

    y = kb_vq_sec_hdr(sl, &kp, x, y, w, "Công cụ viết");
    y = kb_vq_sw_row(sl, &kp, x, y, w, "Bật công cụ viết",
                     "Hiển thị nút cây đũa thần trên thanh bàn phím và mở bảng công cụ soạn thảo nhanh ngay trên bàn phím.",
                     kb_pref_get("kb_ai_tools", 1) != 0, 0);
    y = kb_vq_sw_row(sl, &kp, x, y, w, "Hiện nút menu bàn phím",
                     "Hiển thị nút lưới ở góc trái thanh công cụ để mở cài đặt, chủ đề, ký tự và chế độ một tay.",
                     kb_pref_get("kb_menu_key", 1) != 0, 1);

    y += SDP(8);
    y = kb_vq_sec_hdr(sl, &kp, x, y, w, "Giọng nói & Nhập liệu");
    y = kb_vq_sw_row(sl, &kp, x, y, w, "Bật nhập liệu bằng giọng nói",
                     "Hiện nút micro trên huy hiệu hoa mặt trời để nhập bằng giọng nói Whisper ngoại tuyến trên máy.",
                     kb_pref_get("kb_voice_key", 1) != 0, 3);
    y = kb_vq_sw_row(sl, &kp, x, y, w, "Gõ tắt Telex tiếng Việt",
                     "Bật Telex mặc định khi mở bàn phím. Nhấn phím VI/EN ngay trên bàn phím để đổi tức thời trong ô đang gõ.",
                     kb_pref_get("kb_vi", 0) != 0, 2);

    y += SDP(8);
    y = kb_vq_sec_hdr(sl, &kp, x, y, w, "UI & Keyboard");
    y = kb_vq_sw_row(sl, &kp, x, y, w, "Diện mạo Expressive",
                     "Phím viên thuốc bo tròn, góc trên bàn phím bo cong và nút thanh công cụ dạng hoa mặt trời. Tắt để dùng góc vuông cổ điển.",
                     kb_expressive_enabled(), 4);
    y = kb_vq_sw_row(sl, &kp, x, y, w, "Gợi ý số và ký hiệu phụ",
                     "Hiển thị số 1–0 và ký hiệu nhỏ phía trên các phím chữ để gõ nhanh không cần chuyển trang.",
                     kb_hints_enabled(), 5);

    y += SDP(10);
    y = kb_vq_sec_hdr(sl, &kp, x, y, w, "Chủ đề & bố cục");
    int cw = w, rh = SDP(56);
    vq_fill(sl, x, y, cw, 3 * rh, C(kp.card), 255, SDP(20));
    int ry = y;
    int th = kb_theme_current();
    int oh = kb_pref_get("kb_onehand", 0);
    static const char *ohn[3] = { "Tắt", "Tay trái", "Tay phải" };
    ry = kb_vq_card_row(sl, &kp, x, ry, cw, rh, 0xE40A, "Chủ đề bàn phím",
                        NULL, kb_vq_theme_name(th), 1, A_KB_THEME_PAGE, 0);
    ry = kb_vq_card_row(sl, &kp, x, ry, cw, rh, 0xE312, "Bố cục một tay",
                        NULL, ohn[oh >= 0 && oh <= 2 ? oh : 0], 1, A_KB_ONEHAND_CYCLE, 0);
    kb_vq_card_row(sl, &kp, x, ry, cw, rh, 0xEF76, "Bản cập nhật",
                   NULL, "Có gì mới", 1, A_KB_UPDATES_PAGE, 1);
    y += 3 * rh + SDP(22);

    kb_vq_label(sl, "Nova Keyboard " NOVA_KB_COMPONENT_VERSION, SDP(12),
                kp.desc, 0, 0, VQE_TEXT_CENTER, 0, y, SW(), SDP(22));
    y += SDP(44);
    vq_fill(sl, 0, y, SW(), SDP(40), C(0), 0, 0);
    vq_toast(root);
    return root;
}

static vqe_node_t *kb_vq_build_theme(vqe_node_t *root)
{
    struct kb_palette kp;
    kb_theme_palette(kb_theme_current(), &kp);
    vqe_node_t *sl = kb_vq_hdr(root, &kp, "Chủ đề bàn phím", 0);
    static const char *descs[5] = {
        "Bạc hà dịu mắt, phím trắng và phím chức năng lavender (mặc định).",
        "Nền lavender pastel với phím chức năng xanh bạc hà tươi sáng.",
        "Nền đào kem ấm áp với phím chức năng xanh mint nhẹ.",
        "Nền xanh trời nhẹ và phím chức năng lavender mềm.",
        "Nền olive tối dịu ánh sáng, phù hợp dùng vào ban đêm."
    };
    int x = SDP(16), cw = SW() - SDP(32), y = SDP(12);
    int ch = SDP(128), gap = SDP(14);
    for(int i = 0; i < 5; i++) {
        struct kb_palette tp;
        kb_theme_palette(i, &tp);
        int sel = kb_theme_current() == i;
        vqe_node_t *tcn = vq_fill(sl, x, y, cw, ch, C(kp.card), 255, SDP(22));
        if(sel && tcn) { tcn->style.border_w = SDP(2); tcn->style.border = C(kp.olive_bg); tcn->style.border_opa = 255; }

        /* Mini keyboard preview strip */
        int pw = SDP(108), ph = SDP(76);
        int px = x + SDP(14), py = y + (ch - ph) / 2;
        vq_fill(sl, px, py, pw, ph, C(tp.bg), 255, SDP(14));
        for(int r = 0; r < 3; r++) {
            int ky = py + SDP(10) + r * SDP(22);
            for(int c = 0; c < 4; c++) {
                uint32_t kc = (r == 2 && (c == 0 || c == 3)) ? tp.special : tp.key;
                vq_fill(sl, px + SDP(10) + c * SDP(23), ky, SDP(19), SDP(16),
                        C(kc), 255, SDP(8));
            }
        }
        int tx = px + pw + SDP(14);
        int tw = cw - (tx - x) - SDP(52);
        kb_vq_label(sl, kb_vq_theme_name(i), SDP(14), kp.text, 1, 0, VQE_TEXT_LEFT,
                    tx, y + SDP(24), tw, SDP(24));
        kb_vq_label(sl, descs[i], SDP(11), kp.desc, 0, 1, VQE_TEXT_LEFT,
                    tx, y + SDP(52), tw, SDP(48));

        int rr = SDP(11);
        int rcx = x + cw - SDP(28), rcy = y + ch / 2;
        if(sel) {
            vq_fill(sl, rcx - rr, rcy - rr, rr * 2, rr * 2, C(kp.olive_bg), 255, rr);
            vq_icon(sl, shell_icon_cp("check"), rcx - SDP(7), rcy - SDP(7),
                    SDP(14), C(0xFFFFFF));
        } else {
            vq_fill(sl, rcx - rr, rcy - rr, rr * 2, rr * 2, C(kp.off_bg), 160, rr);
        }
        vqe_node_t *hit = vq_nd(sl);
        vq_box(hit, x, y, cw, ch);
        vqe_node_set_tap(hit, vq_action, (void *)(intptr_t)(A_KB_TOGGLE_BASE + 8 + i));
        y += ch + gap;
    }
    kb_vq_label(sl, "Nova Keyboard " NOVA_KB_COMPONENT_VERSION, SDP(12),
                kp.desc, 0, 0, VQE_TEXT_CENTER, 0, y + SDP(10), SW(), SDP(22));
    y += SDP(60);
    vq_fill(sl, 0, y, SW(), SDP(30), C(0), 0, 0);
    vq_toast(root);
    return root;
}

static vqe_node_t *kb_vq_build_updates(vqe_node_t *root)
{
    struct kb_palette kp;
    kb_theme_palette(kb_theme_current(), &kp);
    vqe_node_t *sl = kb_vq_hdr(root, &kp, "Bản cập nhật", 1);
    int x = SDP(16), cw = SW() - SDP(32), y = SDP(12);

    y = kb_vq_sec_hdr(sl, &kp, x, y, cw, "Thao tác");
    int rh = SDP(62);
    vq_fill(sl, x, y, cw, 3 * rh, C(kp.card), 255, SDP(20));
    int ry = y;
    ry = kb_vq_card_row(sl, &kp, x, ry, cw, rh, 0xEF76, "Trạng thái phiên bản",
                        "Bàn phím hệ thống, cập nhật cùng bản ROM NovaLinux",
                        NULL, 1, A_KB_TOGGLE_BASE + 14, 0);
    ry = kb_vq_card_row(sl, &kp, x, ry, cw, rh, 0xE873, "Ghi chú phiên bản",
                        kb_notes_expanded ? "Chạm để thu gọn chi tiết" :
                                            "Chạm để mở chi tiết thay đổi",
                        NULL, 1, A_KB_TOGGLE_BASE + 15, 0);
    kb_vq_card_row(sl, &kp, x, ry, cw, rh, 0xE5D5, "Đặt lại cài đặt mặc định",
                   "Khôi phục chủ đề Mint pastel và tuỳ chọn ban đầu",
                   NULL, 1, A_KB_RESET, 1);
    y += 3 * rh + SDP(18);

    y = kb_vq_sec_hdr(sl, &kp, x, y, cw, "Có gì mới");
    int base_h = SDP(214);
    int extra_h = kb_notes_expanded ? SDP(116) : 0;
    vq_fill(sl, x, y, cw, base_h + extra_h, C(kp.card), 255, SDP(20));
    /* Version badge pill */
    int bx = x + SDP(18), by = y + SDP(18);
    vq_fill(sl, bx, by, SDP(64), SDP(24), C(kp.special), 255, SDP(12));
    kb_vq_label(sl, NOVA_KB_COMPONENT_VERSION, SDP(11), kp.text, 1, 0,
                VQE_TEXT_CENTER, bx, by, SDP(64), SDP(24));
    kb_vq_label(sl, "Nova Keyboard", SDP(15), kp.text, 1, 0, VQE_TEXT_LEFT,
                bx + SDP(74), by, cw - SDP(120), SDP(24));

    static const char *bul[6] = {
        "Giao diện Material You Expressive: nền bạc hà pastel, phím viên thuốc trắng và phím chức năng màu lavender.",
        "Thanh công cụ 5 biểu tượng với micro trên huy hiệu hoa mặt trời; vị trí logic Clipboard và mic Whisper không đổi.",
        "Bảng menu bàn phím mới với Cài đặt, Công cụ viết, Soạn thảo ký tự, Chủ đề, Một tay và Bản cập nhật.",
        "Giữ nguyên 100% tính năng hiện có: gõ tắt Telex tiếng Việt, lịch sử bộ nhớ tạm và nhập giọng nói Whisper.",
        "Tuỳ chọn mới lưu an toàn trong /opt/state (không mất sau khi khởi động lại) và đồng bộ giữa mọi ứng dụng.",
        "Chế độ một tay thu gọn bàn phím sang trái hoặc phải với vùng chạm khớp chính xác trên mọi trang phím."
    };
    int yy = by + SDP(36);
    for(int i = 0; i < 6; i++) {
        if(i >= 4 && !kb_notes_expanded) break;
        if(i == 4) {
            kb_vq_label(sl, "Chi tiết kỹ thuật", SDP(12), kp.header, 1, 0,
                        VQE_TEXT_LEFT, bx, yy + SDP(4), cw - SDP(36), SDP(22));
            yy += SDP(28);
        }
        vq_fill(sl, bx + SDP(3), yy + SDP(8), SDP(6), SDP(6), C(kp.accent), 255, SDP(3));
        kb_vq_label(sl, bul[i], SDP(12), kp.text, 0, 1, VQE_TEXT_LEFT,
                    bx + SDP(16), yy, cw - SDP(52), SDP(44));
        yy += (i < 4 ? SDP(44) : SDP(44));
    }
    y += base_h + extra_h + SDP(22);
    kb_vq_label(sl, "Nova Keyboard " NOVA_KB_COMPONENT_VERSION, SDP(12),
                kp.desc, 0, 0, VQE_TEXT_CENTER, 0, y, SW(), SDP(22));
    y += SDP(48);
    vq_fill(sl, 0, y, SW(), SDP(30), C(0), 0, 0);
    vq_toast(root);
    return root;
}

vqe_node_t *vq_build_kb_settings(vqe_node_t *root)
{
    if(vq_settings_sub == 28) return kb_vq_build_theme(root);
    if(vq_settings_sub == 29) return kb_vq_build_updates(root);
    return kb_vq_build_main(root);
}

int vq_kb_settings_parent(int sub)
{
    if(sub == 28 || sub == 29) return 27;
    if(sub == 27) return 0;
    return vq_faceid_settings_parent(sub);
}

void vq_kb_settings_toggle(int slot)
{
    static const char *names[6] = {
        "kb_ai_tools", "kb_menu_key", "kb_vi", "kb_voice_key",
        "kb_expressive", "kb_hints"
    };
    static const int defs[6] = { 1, 1, 0, 1, 1, 1 };
    if(slot >= 0 && slot < 6) {
        int on = !kb_pref_get(names[slot], defs[slot]);
        kb_pref_set(names[slot], on);
        if(slot == 2)
            shell_toast(on ? "Telex tiếng Việt mặc định: bật"
                          : "Telex tiếng Việt mặc định: tắt");
        shell_dirty = 1;
        return;
    }
    if(slot >= 8 && slot < 13) {
        kb_pref_set("kb_theme", slot - 8);
        shell_toast("Chủ đề: %s", kb_vq_theme_name(slot - 8));
        shell_dirty = 1;
        return;
    }
    if(slot == 14) {
        shell_toast("Nova Keyboard %s — bản đi kèm ROM hệ thống",
                    NOVA_KB_COMPONENT_VERSION);
        shell_dirty = 1;
        return;
    }
    if(slot == 15) {
        kb_notes_expanded = !kb_notes_expanded;
        if(settings_view) settings_view->scroll_y = 0;
        shell_dirty = 1;
    }
}

void vq_kb_settings_action(int action)
{
    if(action == A_KB_SETTINGS) {
        vq_settings_sub = 27;
        shell_screen = S_SETTINGS;
    } else if(action == A_KB_THEME_PAGE) {
        vq_settings_sub = 28;
        shell_screen = S_SETTINGS;
    } else if(action == A_KB_UPDATES_PAGE) {
        vq_settings_sub = 29;
        shell_screen = S_SETTINGS;
    } else if(action == A_KB_RESET) {
        kb_prefs_reset_defaults();
        shell_toast("Đã đặt lại cài đặt bàn phím");
    } else if(action == A_KB_ONEHAND_CYCLE) {
        int v = kb_pref_get("kb_onehand", 0);
        v = (v + 1) % 3;
        kb_pref_set("kb_onehand", v);
        static const char *nm[3] = { "Tắt", "Tay trái", "Tay phải" };
        shell_toast("Bàn phím một tay: %s", nm[v]);
    }
    shell_dirty = 1;
}

#ifdef NOVA_SHELL_HOST
void vq_kb_settings_host_preview(int sub)
{
    shell_screen = S_SETTINGS;
    vq_settings_sub = sub;
}

static vqe_node_t *kb_host_find_node_for_action(vqe_node_t *n, int act)
{
    if(!n) return NULL;
    if(n->on_tap && n->user == (void *)(intptr_t)act)
        return n;
    for(vqe_node_t *c = n->first; c; c = c->next) {
        vqe_node_t *r = kb_host_find_node_for_action(c, act);
        if(r) return r;
    }
    return NULL;
}

static vqe_node_t *kb_host_find_label(vqe_node_t *n, const char *txt)
{
    if(!n) return NULL;
    if(n->text[0] && !strcmp(n->text, txt)) return n;
    for(vqe_node_t *c = n->first; c; c = c->next) {
        vqe_node_t *r = kb_host_find_label(c, txt);
        if(r) return r;
    }
    return NULL;
}

static void kb_host_clean_dir(const char *dir)
{
    static const char *files[] = {
        "kb_theme", "kb_expressive", "kb_hints", "kb_onehand",
        "kb_ai_tools", "kb_menu_key", "kb_voice_key", "kb_vi"
    };
    char p[360];
    for(unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", dir, files[i]);
        unlink(p);
    }
    rmdir(dir);
}

int vq_kb_settings_host_test(void)
{
    int fails = 0, checks = 0;
#define KBC(cond) do { checks++; if(!(cond)) { \
    fprintf(stderr, "KB_SETTINGS_TEST FAIL line %d: %s\n", __LINE__, #cond); fails++; } } while(0)

    char dir[128];
    snprintf(dir, sizeof(dir), "/tmp/nova-kb-set-test-%d", (int)getpid());
    kb_host_clean_dir(dir);
    mkdir(dir, 0755);
    setenv("NOVA_STATE_DIR", dir, 1);
    unsetenv("NOVA_KB_PANEL_TEST_KEEP");

    /* Root list contains the Ban phim row and tapping it opens sub 27. */
    shell_screen = S_SETTINGS;
    vq_settings_sub = 0;
    shell_rebuild();
    vqe_layout(vq_root(), SW(), SH());
    vqe_node_t *lbl = kb_host_find_label(vq_root(), "Bàn phím");
    KBC(lbl != NULL);

    vq_kb_settings_action(A_KB_SETTINGS);
    KBC(vq_settings_sub == 27 && shell_screen == S_SETTINGS);
    shell_rebuild();
    vqe_layout(vq_root(), SW(), SH());
    KBC(kb_host_find_label(vq_root(), "Diện mạo Expressive") != NULL);

    /* Real node tap on Expressive switch row toggles and persists pref. */
    vqe_node_t *row = kb_host_find_node_for_action(vq_root(), A_KB_TOGGLE_BASE + 4);
    KBC(row != NULL);
    if(row) {
        row->on_tap(row, row->user);
        KBC(kb_pref_get("kb_expressive", 1) == 0);
        shell_rebuild();
        vqe_layout(vq_root(), SW(), SH());
        vqe_node_t *row2 = kb_host_find_node_for_action(vq_root(), A_KB_TOGGLE_BASE + 4);
        KBC(row2 != NULL);
        if(row2) {
            row2->on_tap(row2, row2->user);
            KBC(kb_pref_get("kb_expressive", 1) == 1);
        }
    }

    /* Telex toggle writes kb_vi in isolated state dir. */
    vq_kb_settings_toggle(2);
    KBC(kb_pref_get("kb_vi", 0) == 1);
    char vif[180], vibuf[8] = "";
    snprintf(vif, sizeof(vif), "%s/kb_vi", dir);
    FILE *vf = fopen(vif, "r");
    KBC(vf != NULL);
    if(vf) { if(fgets(vibuf, sizeof(vibuf), vf)) {} fclose(vf); }
    KBC(vibuf[0] == '1');
    vq_kb_settings_toggle(2);
    KBC(kb_pref_get("kb_vi", 1) == 0);

    /* Theme selection via card tap changes active theme. */
    vq_settings_sub = 28;
    shell_rebuild();
    vqe_layout(vq_root(), SW(), SH());
    vqe_node_t *tc = kb_host_find_node_for_action(vq_root(), A_KB_TOGGLE_BASE + 8 + 3);
    KBC(tc != NULL);
    if(tc) {
        tc->on_tap(tc, tc->user);
        KBC(kb_theme_current() == 3);
    }
    KBC(vq_kb_settings_parent(28) == 27);

    /* Updates page expand toggle + Back parent chain. */
    vq_settings_sub = 29;
    shell_rebuild();
    vqe_layout(vq_root(), SW(), SH());
    vqe_node_t *expn = kb_host_find_node_for_action(vq_root(), A_KB_TOGGLE_BASE + 15);
    KBC(expn != NULL);
    if(expn) {
        expn->on_tap(expn, expn->user);
        KBC(kb_notes_expanded == 1);
        shell_rebuild();
        vqe_layout(vq_root(), SW(), SH());
        expn = kb_host_find_node_for_action(vq_root(), A_KB_TOGGLE_BASE + 15);
        KBC(expn != NULL);
        if(expn) expn->on_tap(expn, expn->user);
        KBC(kb_notes_expanded == 0);
    }
    KBC(vq_kb_settings_parent(29) == 27);
    KBC(vq_kb_settings_parent(27) == 0);

    /* One-handed cycle and reset defaults. */
    kb_prefs_reset_defaults();
    KBC(kb_pref_get("kb_theme", -1) == 0 && kb_pref_get("kb_onehand", -1) == 0);
    vq_kb_settings_action(A_KB_ONEHAND_CYCLE);
    KBC(kb_pref_get("kb_onehand", 0) == 1);
    vq_kb_settings_action(A_KB_ONEHAND_CYCLE);
    KBC(kb_pref_get("kb_onehand", 0) == 2);
    vq_kb_settings_action(A_KB_ONEHAND_CYCLE);
    KBC(kb_pref_get("kb_onehand", 9) == 0);

    unsetenv("NOVA_STATE_DIR");
    kb_host_clean_dir(dir);
    printf("KB_SETTINGS_TEST: %d passed, %d failed\n", checks - fails, fails);
    return fails ? 1 : 0;
#undef KBC
}
#endif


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
    if(vq_settings_sub == 17)
        return vq_build_display_custom(root);
    if(vq_settings_sub >= 20 && vq_settings_sub <= 25)
        return vq_build_faceid_settings(root);
    if(vq_settings_sub >= 27 && vq_settings_sub <= 29)
        return vq_build_kb_settings(root);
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
    if(vq_set_search) {
        vq_fill(root, SDP(32), SDP(104), SW() - SDP(64), SDP(36), card_col,
                255, SDP(12));
        if(vq_set_sel && vq_set_qlen > 0)
            vq_fill(root, SDP(36), SDP(108), SW() - SDP(72) - SDP(56),
                    SDP(28), P->accent, 80, SDP(8));
        char qd[64];
        snprintf(qd, sizeof(qd), "%s_", vq_set_q);
        vqe_node_t *ql = vq_lab(root, qd, SDP(13), P->ink, VQE_TEXT_LEFT);
        vq_text_in(ql, SDP(40), SDP(106), SW() - SDP(140), SDP(26),
                   VQE_TEXT_LEFT);
        vqe_node_t *xh = vq_nd(root);
        vq_box(xh, SW() - SDP(92), SDP(102), SDP(52), SDP(40));
        vqe_node_set_tap(xh, vq_action,
                         (void *)(intptr_t)A_SET_SEARCH_CLOSE);
    } else {
        vqe_node_t *ph = vq_lab(root, "Tìm kiếm cài đặt", SDP(13), P->ink2,
                                VQE_TEXT_LEFT);
        vq_text_in(ph, SDP(64), SDP(106), SW() - SDP(88), SDP(26),
                   VQE_TEXT_LEFT);
        vqe_node_t *sh = vq_nd(root);
        vq_box(sh, SDP(32), SDP(100), SW() - SDP(64), SDP(42));
        vqe_node_set_tap(sh, vq_action, (void *)(intptr_t)A_SET_SEARCH);
    }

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
    vqe_node_t *list_card = vq_fill(sl, x, y, cw, SDP(4000), card_col, 255, SDP(18));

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
    {
        int tt_on = nv_true_tone_enabled();
        int tt_lux = nv_ambient_lux();
        char ttv[48];
        if(tt_lux >= 0)
            snprintf(ttv, sizeof(ttv), "%d lux", tt_lux);
        else
            snprintf(ttv, sizeof(ttv), "Không có cảm biến");
        ry = set_row(sl, x, ry, cw, SET_ROW_H, "sun", 0xE37400,
                     "True Tone", "Tự chỉnh màu theo ánh sáng môi trường",
                     ttv, 1, tt_on, 0, A_TRUE_TONE, 0);
    }
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "settings", 0x8A78D8,
                 "Tùy chỉnh hiển thị", "Phông chữ, cỡ chữ, độ đậm, nghiêng",
                 NULL, 0, 0, 1, A_DISPLAY_CUSTOM, 0);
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
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "keyboard", 0x385E0B,
                 "Bàn phím", "Giao diện, Telex, một tay, giọng nói",
                 NULL, 0, 0, 1, A_KB_SETTINGS, 1);

    ry = set_head(sl, x, cw, ry, "Bảo mật");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "face", 0x1A73E8,
                 "Face ID & Mật mã",
                 "Mở khóa, ứng dụng và mật mã",
                 vq_faceid_enrolled() ? "Đã thiết lập" : "Chưa thiết lập",
                 0, 0, 1, A_FACEID_OPEN, 1);

    ry = set_head(sl, x, cw, ry, "Màn hình chính");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "home", 0x8158C8,
                 "Màn hình chính", NULL, NULL, 0, 0, 1, A_HOME_SETTINGS, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "clock", 0xE37400,
                 "Ngày & giờ", NULL, NULL, 0, 0, 1, A_DT_SETTINGS, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "settings", 0x8A78D8,
                 "Trợ năng", NULL, NULL, 0, 0, 1, A_ACC_SCREEN, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "settings", 0x5F6368,
                 "Tùy chọn nhà phát triển", NULL, NULL, 0, 0, 1,
                 A_DEV_SETTINGS, 1);

    ry = set_head(sl, x, cw, ry, "Hiệu năng");
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "chip", 0xD93025,
                 "Chế độ CPU", NULL, cpu, 0, 0, 1, A_CPU, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "vibration", 0x8A78D8,
                 "Phản hồi rung", NULL, NULL, 1, shell_haptics, 0,
                 A_HAPTIC, 0);
    ry = set_row(sl, x, ry, cw, SET_ROW_H, "power", 0x5F6368,
                 "Ngủ sâu", NULL, NULL, 1, shell_deepsleep, 0, A_DEEP, 1);

    /* footer card: about this build */
    int list_h = ry - y;
    if(list_card) vqe_node_set_size(list_card, cw, list_h);
    int fy = y + list_h + SDP(12);
    vq_fill(sl, SDP(28), fy, SW() - SDP(56), SET_ROW_H, card_col, 255,
            SDP(18));
    set_row(sl, SDP(28), fy, SW() - SDP(56), SET_ROW_H, "info",
            0x1A73E8, "Về NovaLinux", NULL, "NovaLinux violet",
            0, 0, 1, A_INFO, 1);
    /* Bottom breathing room for the scrolled list. */
    vq_fill(sl, 0, fy + SET_ROW_H, SW(), SDP(20), C(0), 0, 0);

    if(vq_set_search) {
        struct kb_geo g;
        vq_kb_sheet_geo(&g, 1);
        vq_kb_draw_geo_ex(root, &g, vq_set_page, vq_set_shift, 0, NULL);
    }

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

static int appinfo_from = S_HOME;

void vq_appinfo_open(int ai)
{
	if(ai < 0 || ai >= napps) return;
	if(shell_screen == S_HOME || shell_screen == S_APPS)
		appinfo_from = shell_screen;
	else
		appinfo_from = S_HOME;
	vq_appinfo_ai = ai;
	vq_ctx_open = 0;
	shell_screen = S_APPINFO;
	shell_dirty = 1;
}

int vq_appinfo_back_target(void)
{
	return appinfo_from == S_APPS ? S_APPS : S_HOME;
}

/* Clean two-column info row: left label, right value. Unlike set_row(), the
 * value column never overlaps the label for long timestamps/packages. */
static int appinfo_kv_row(vqe_node_t *card, int x, int y, int w, int h,
                          const char *label, const char *value, int last)
{
	const shell_pal_t *P = pal();
	int pad = SDP(16);
	int lx = x + pad, lw = w * 38 / 100 - pad;
	int vx = x + w * 38 / 100, vw = w * 62 / 100 - pad;
	vqe_node_t *l = vq_lab(card, label, SDP(13), P->ink2, VQE_TEXT_LEFT);
	vq_text_in(l, lx, y, lw, h, VQE_TEXT_LEFT);
	vqe_node_t *v = vq_lab(card, value && value[0] ? value : "-",
			       SDP(13), P->ink, VQE_TEXT_RIGHT);
	vq_text_in(v, vx, y, vw, h, VQE_TEXT_RIGHT);
	if(!last)
		vq_line(card, x + pad, y + h - 1, w - 2 * pad);
	return y + h;
}

static void appinfo_section_label(vqe_node_t *sl, int x, int y, int w,
                                  const char *txt)
{
	const shell_pal_t *P = pal();
	vqe_node_t *l = vq_lab(sl, txt, SDP(11), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(l, x + SDP(6), y, w - SDP(12), SDP(20), VQE_TEXT_LEFT);
}

vqe_node_t *vq_build_appinfo(vqe_node_t *root)
{
	const shell_pal_t *P = pal();
	if(vq_appinfo_ai < 0 || vq_appinfo_ai >= napps) vq_appinfo_ai = 0;
	struct sapp *a = &apps[vq_appinfo_ai];
	int builtin = !strcmp(a->exec, "@builtin");
	/* System apps: shell built-ins and default apps preloaded from the
	 * image (VQEAF Store, ...). They have no uninstall action. */
	int sysapp = builtin || shell_app_is_system(a->id);
	const char *apps_root = getenv("NOVA_APPS_DIR");
	if(!apps_root || !*apps_root) apps_root = "/opt/apps";
	char dir[520], conf[560];
	snprintf(dir, sizeof(dir), "%.420s/%.31s", apps_root, a->id);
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

	int top = SDP(98);
	vqe_node_t *sl = vq_nd(root);
	vq_box(sl, 0, top, SW(), SH() - top);
	sl->flags |= VQE_FLAG_SCROLL | VQE_FLAG_CLIP;
	appinfo_view = sl;

	int cw = SW() - SDP(32), x = SDP(16), y = SDP(8);
	int rh = SDP(50);

	/* Read metadata first so the hero card can show version/size chips. */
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

	/* 1. Hero card: icon plate, name, package id and summary chips. */
	int hero_h = SDP(124);
	int ps = SDP(68), px = x + SDP(20), py = y + SDP(20);
	vq_fill(sl, x, y, cw, hero_h, card_col, 255, SDP(22));
	unsigned tint = vq_tint(a->name);
	vq_fill(sl, px, py, ps, ps, C(tint), 255, SDP(20));
	int isz = SDP(38);
	vq_app_icon(sl, vq_appinfo_ai, px + (ps - isz) / 2, py + (ps - isz) / 2,
		    isz, C(0xFFFFFF));
	vqe_node_t *nl = vq_lab(sl, a->name, SDP(18), P->ink, VQE_TEXT_LEFT);
	vq_text_in(nl, x + SDP(102), y + SDP(20), cw - SDP(122), SDP(26), VQE_TEXT_LEFT);
	vqe_node_t *idl = vq_lab(sl, a->id, SDP(12), P->ink3, VQE_TEXT_LEFT);
	vq_text_in(idl, x + SDP(102), y + SDP(47), cw - SDP(122), SDP(20), VQE_TEXT_LEFT);

	/* Status + size chips at the bottom of the hero card. */
	char chip1[40];
	if(sysapp) snprintf(chip1, sizeof(chip1), "Ứng dụng hệ thống");
	else snprintf(chip1, sizeof(chip1), "Phiên bản %s", ver);
	int cw1 = SDP(26) + (int)strlen(chip1) * SDP(6);
	if(cw1 > cw - SDP(150)) cw1 = cw - SDP(150);
	int cy1 = y + SDP(88), chh = SDP(24);
	vq_fill(sl, x + SDP(102), cy1, cw1, chh, P->card_hi, 255, chh / 2);
	vqe_node_t *c1l = vq_lab(sl, chip1, SDP(11), P->ink2, VQE_TEXT_CENTER);
	vq_text_in(c1l, x + SDP(102), cy1, cw1, chh, VQE_TEXT_CENTER);

	int cw2 = SDP(24) + (int)strlen(size) * SDP(7);
	int c2x = x + SDP(102) + cw1 + SDP(8);
	if(c2x + cw2 < x + cw - SDP(14)) {
		vq_fill(sl, c2x, cy1, cw2, chh, P->card_hi, 255, chh / 2);
		vqe_node_t *c2l = vq_lab(sl, size, SDP(11), P->ink2, VQE_TEXT_CENTER);
		vq_text_in(c2l, c2x, cy1, cw2, chh, VQE_TEXT_CENTER);
	}
	y += hero_h + SDP(14);

	/* 2. Quick actions near the top: Mở ứng dụng and Gỡ cài đặt pills, so
	 * uninstall no longer sits off-screen below 25 rows of placeholders. */
	if(!sysapp) {
		int act_h = SDP(70);
		vq_fill(sl, x, y, cw, act_h, card_col, 255, SDP(22));
		int gap = SDP(10), bw = (cw - SDP(28) - gap) / 2, bh = SDP(44);
		int bx1 = x + SDP(14), bx2 = bx1 + bw + gap, by = y + SDP(13);

		vq_fill(sl, bx1, by, bw, bh, P->card_hi, 255, bh / 2);
		vq_icon(sl, shell_icon_cp("play"), bx1 + SDP(16), by + (bh - SDP(17)) / 2,
			SDP(17), P->accent);
		vqe_node_t *o1 = vq_lab(sl, "Mở ứng dụng", SDP(13), P->ink, VQE_TEXT_LEFT);
		vq_text_in(o1, bx1 + SDP(42), by, bw - SDP(50), bh, VQE_TEXT_LEFT);
		vqe_node_t *h1 = vq_nd(sl);
		vq_box(h1, bx1, by, bw, bh);
		vqe_node_set_tap(h1, vq_action, (void *)(intptr_t)A_APP_LAUNCH);

		vq_fill(sl, bx2, by, bw, bh, C(0xE5484D), 255, bh / 2);
		vq_icon(sl, shell_icon_cp("delete"), bx2 + SDP(16), by + (bh - SDP(17)) / 2,
			SDP(17), C(0xFFFFFF));
		vqe_node_t *o2 = vq_lab(sl, "Gỡ cài đặt", SDP(13), C(0xFFFFFF), VQE_TEXT_LEFT);
		vq_text_in(o2, bx2 + SDP(42), by, bw - SDP(50), bh, VQE_TEXT_LEFT);
		vqe_node_t *h2 = vq_nd(sl);
		vq_box(h2, bx2, by, bw, bh);
		vqe_node_set_tap(h2, vq_action, (void *)(intptr_t)A_APP_UNINSTALL);
		y += act_h + SDP(14);
	} else {
		appinfo_section_label(sl, x, y, cw, "TRẠNG THÁI");
		y += SDP(24);
		vq_fill(sl, x, y, cw, 2 * rh, card_col, 255, SDP(20));
		appinfo_kv_row(sl, x, y, cw, rh, "Loại ứng dụng", "Hệ thống", 0);
		appinfo_kv_row(sl, x, y + rh, cw, rh, "Khả năng gỡ", "Không thể gỡ", 1);
		y += 2 * rh + SDP(14);
	}

	/* 3. App information card. */
	appinfo_section_label(sl, x, y, cw, "THÔNG TIN");
	y += SDP(24);
	int n = builtin ? 4 : 6;
	vq_fill(sl, x, y, cw, n * rh, card_col, 255, SDP(20));
	int ry = y;
	ry = appinfo_kv_row(sl, x, ry, cw, rh, "Phiên bản", ver, 0);
	ry = appinfo_kv_row(sl, x, ry, cw, rh, "Package", a->id, 0);
	ry = appinfo_kv_row(sl, x, ry, cw, rh, "Dung lượng", size, 0);
	ry = appinfo_kv_row(sl, x, ry, cw, rh, "Nguồn cài đặt", src, builtin);
	if(!builtin) {
		ry = appinfo_kv_row(sl, x, ry, cw, rh, "Cài đặt lúc", when, 0);
		appinfo_kv_row(sl, x, ry, cw, rh, "Cập nhật lần cuối", upd, 1);
	}
	y += n * rh + SDP(14);

	/* 4. Permissions card (fixed row-count math so cards never overlap). */
	appinfo_section_label(sl, x, y, cw, "QUYỀN ỨNG DỤNG");
	y += SDP(24);
	char perms[32][48];
	int np = manifest_perms(dir, perms, 32);
	static const char *GRP[] = { "Vị trí", "Lưu trữ", "Điện thoại",
				     "Tin nhắn & danh bạ", "Quyền khác" };
	int counts[5] = { 0, 0, 0, 0, 0 };
	for(int i = 0; i < np; i++) {
		const char *g = perm_group(perms[i]);
		for(int k = 0; k < 5; k++)
			if(!strcmp(g, GRP[k])) counts[k]++;
	}
	int ngr = 0;
	for(int k = 0; k < 5; k++)
		if(counts[k]) ngr++;
	int prows = ngr ? ngr : 1;
	vq_fill(sl, x, y, cw, prows * rh, card_col, 255, SDP(20));
	if(!ngr) {
		appinfo_kv_row(sl, x, y, cw, rh, "Quyền truy cập", "Không khai báo", 1);
	} else {
		int py2 = y, drawn = 0;
		for(int k = 0; k < 5; k++) {
			if(!counts[k]) continue;
			char val[24];
			snprintf(val, sizeof(val), "%d quyền", counts[k]);
			appinfo_kv_row(sl, x, py2, cw, rh, GRP[k], val,
				       drawn == ngr - 1);
			py2 += rh;
			drawn++;
		}
	}
	y += prows * rh + SDP(14);

	/* 5. Close button at the bottom. */
	vq_fill(sl, x, y, cw, rh, card_col, 255, SDP(20));
	vqe_node_t *cl = vq_lab(sl, "Đóng", SDP(14), P->accent, VQE_TEXT_CENTER);
	vq_text_in(cl, x, y, cw, rh, VQE_TEXT_CENTER);
	vqe_node_t *hc = vq_nd(sl);
	vq_box(hc, x, y, cw, rh);
	vqe_node_set_tap(hc, vq_action, (void *)(intptr_t)A_APP_BACK);

	if(shell_theme_dark) vq_status_bar(root, 1);
	else vq_status_bar_light(root);
	return root;
}

void shell_attach(vqe_display_t *d)
{
    g_disp = d;
}

vqe_node_t *vq_root(void) { return g_root; }

void shell_rebuild(void)
{
    cc_gen++;
    qeaf_forget_all();
    vq_apply_theme();
    cc_reset_nodes();
    vq_feedback_sync_view(vq_shell_view_id());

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

    if(vq_shield_active()) {
        vq_build_shield(ns);
    } else if(vq_btpair_active()) {
        vq_build_btpair(ns);
    } else if(vq_faceid_gate_active()) {
        vq_build_faceid_gate(ns);
    } else switch(shell_screen) {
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
    case S_PHONE:    vq_build_phone(ns);    break;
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
    case S_PHONE:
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
#ifdef NOVA_SHELL_HOST
    if(getenv("SHELL_KB_VQ_DEMO")) {
        int page = getenv("SHELL_KB_VQ_PAGE") ? atoi(getenv("SHELL_KB_VQ_PAGE")) : 0;
        int shift = getenv("SHELL_KB_VQ_SHIFT") ? atoi(getenv("SHELL_KB_VQ_SHIFT")) : 0;
        int vi = getenv("SHELL_KB_VQ_VI") ? atoi(getenv("SHELL_KB_VQ_VI")) : 1;
        vq_fill(ns, 0, 0, SW(), SH(), C(0xF6F7F2), 255, 0);
        vqe_node_t *hd = vq_lab(ns, "Nova Messenger", SDP(24), C(0x243318), VQE_TEXT_LEFT);
        vq_text_in(hd, SDP(32), SDP(140), SDP(600), SDP(40), VQE_TEXT_LEFT);
        vq_fill(ns, SDP(32), SDP(220), SDP(640), SDP(84), C(0xFFFFFF), 255, SDP(22));
        vq_fill(ns, SW() - SDP(32) - SDP(640), SDP(324), SDP(640), SDP(84), C(0xE4DFFC), 255, SDP(22));
        struct kb_geo g;
        kb_layout(page, SDP(24), 1, &g);
        vq_kb_draw_geo_ex(ns, &g, page, shift, vi, NULL);
        ns->style.bg = C(0xF6F7F2);
        ns->style.bg_opa = 255;
    }
#endif
#ifdef NOVA_SHELL_HOST
    if(getenv("SHELL_KB_SCROLL") && settings_view) {
        int dy = atoi(getenv("SHELL_KB_SCROLL"));
        for(vqe_node_t *c = settings_view->first; c; c = c->next)
            if(c->flags & VQE_FLAG_ABS) c->abs_dy -= (int16_t)dy;
        vqe_layout(ns, SW(), SH());
    }
#endif
    g_root = ns;
    shell_dirty = 0;
}
