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
    int tzi = vq_tz_index();
    const char *tzv = tzi >= 0 ? vq_tz_label(tzi) : tz;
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
                 auto_on ? "Tự động theo nhà mạng" : "Chọn tay", tzv, 0, 0, 1,
                 A_DT_TZ, 1);
    y += 2 * rh + SDP(12);

    /* Date and time open the VQEAFEngine date/time picker dialogs; hour and
     * minute are one merged row. */
    vq_fill(sl, x, y, cw, 2 * rh, shell_theme_dark ? C(0x1C1C1E) : pal()->card,
            255, SDP(18));
    ry = y;
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Ngày",
                 "Chạm để chọn ngày", dv, 0, 0, 1, A_DT_DAY, 0);
    ry = set_row(sl, x, ry, cw, rh, "clock", 0xE37400, "Giờ & phút",
                 "Chạm để chọn giờ và phút", hv, 0, 0, 1, A_DT_HOUR, 1);
    y += 2 * rh + SDP(12);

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

int vq_tz_count(void) { return NTZS; }

const char *vq_tz_label(int i)
{
    if(i < 0 || i >= NTZS) return "";
    return TZS[i].label;
}

int vq_tz_index(void)
{
    char cur[32] = "";
    nv_read_str("/opt/state/tz", cur, sizeof(cur));
    if(!cur[0]) snprintf(cur, sizeof(cur), "ICT-7");
    for(int i = 0; i < NTZS; i++)
        if(!strcmp(TZS[i].tz, cur)) return i;
    return -1;
}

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
    set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
            "Tự động xoay màn hình", "Cần cảm biến gia tốc",
            "Chưa hỗ trợ", 0, 0, 0, 0, 1);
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
    char zv[64];
    snprintf(zv, sizeof(zv), "%s · %d%%", ZOOM_NAMES[zlvl], ZOOM_PCTS[zlvl]);
    vq_fill(sl, x, y, cw, rh, card, 255, SDP(18));
    set_row(sl, x, y, cw, rh, "rotate", 0x2A8FA8,
            "Thu phóng màn hình", "Mặc định hiển thị nhiều nội dung hơn",
            zv, 0, 0, 1, A_DISPLAY_ZOOM, 1);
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
                 nv_font_family_label(fam), 0, 0, 1, A_FONT_FAMILY, 0);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x5F6368,
                 "Cỡ chữ", "Kích thước chữ toàn hệ thống", fv, 0, 0, 1,
                 A_ACC_FONT, 0);
    ry = set_row(sl, x, ry, cw, rh, "settings", 0x1A73E8,
                 "Độ đậm", "Nét chữ", WN[wt], 0, 0, 1, A_FONT_WEIGHT, 0);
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
    if(vq_settings_sub == 17)
        return vq_build_display_custom(root);
    if(vq_settings_sub >= 20 && vq_settings_sub <= 25)
        return vq_build_faceid_settings(root);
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
    vq_fill(sl, x, y, cw, SDP(576 + 72 + 96 + 48 + 84 + 80), card_col, 255, SDP(18));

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
    int fy = y + SDP(576 + 72 + 96 + 48 + 84 + 80) + SDP(12);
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
	int builtin = !strcmp(a->exec, "@builtin");
	/* System apps: shell built-ins and default apps preloaded from the
	 * image (VQEAF Store, ...). They have no uninstall action and their
	 * source reads "Hệ thống". */
	int sysapp = builtin || shell_app_is_system(a->id);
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
	if(builtin) {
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
		ry = set_row(sl, x, ry, cw, rh, "settings", 0xF06A5E, "Xóa ứng dụng",
			     "Xóa ứng dụng và dữ liệu", NULL, 0, 0, 1,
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
    g_root = ns;
    shell_dirty = 0;
}
