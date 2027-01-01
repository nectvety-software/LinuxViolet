/* nova-ui primitives on a plain pixel buffer (xem nova_ui_x11.h).
 * Nguồn gốc các đoạn vẽ chữ/icon/theme: tools/ui-kit/nova-ui.c của OS
 * (cùng hằng số, cùng công thức) — chỉ thay đích ghi từ fb DRM sang
 * bộ đệm RGB32 trong bộ nhớ. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#include "nova-ui.h"
#include "nova_ui_x11.h"
#include "nova-volume-hud.h"

#ifndef NOVA_FONT_FILE
#define NOVA_FONT_FILE "/usr/share/fonts/Roboto.ttf"
#endif
#ifndef NOVA_ICON_FONT_FILE
#define NOVA_ICON_FONT_FILE "/usr/share/fonts/MaterialIcons.ttf"
#endif

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "vendor/stb_truetype.h"

static struct nv_fb fb = { .fd = -1 };
static uint32_t *pixbuf;

struct nv_theme_t nv_theme_state;

const struct nv_fb *nv_fb(void) { return &fb; }

void nvx_init(int w, int h)
{
    if (pixbuf)
        free(pixbuf);
    pixbuf = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    fb.fd = -1;
    fb.w = w;
    fb.h = h;
    fb.bpp = 32;
    fb.stride = w * 4;
    fb.rgb565 = 0;
    fb.mem = (uint8_t *)pixbuf;
    fb.len = (size_t)w * (size_t)h * 4;
    nv_theme_init();
}

uint32_t *nvx_pixels(void) { return pixbuf; }

/* OS volume HUD for the X11 Firefox session: the shared nova-volume-hud.h
 * renderer paints into the same full-screen pixbuf as the OS, using the
 * shared /opt/state/volume_state levels/selected stream/mute state. */
void nvx_volume_hud_bounds(int expanded, int *x, int *y, int *w, int *h)
{
    nvh_bounds(nv_fb(), expanded, x, y, w, h);
}

void nvx_volume_hud_draw(int expanded)
{
    nvh_draw(nv_fb(), expanded);
}

/* ---------------- theme (giống nova-ui.c) ---------------- */

#define THEME_FILE "/opt/state/theme"

static const struct nv_theme_t theme_dark = {
    .bg = 0x0f1317, .surface = 0x171c22, .surface_hi = 0x20262e,
    .surface_lo = 0x0b0e12, .border = 0x2c353f, .divider = 0x232b34,
    .text = 0xf2f5f7, .text2 = 0xa7b3be, .text3 = 0x71808c,
    .accent = 0x2bb095, .accent_hi = 0x43cfb2, .accent_soft = 0x14352f,
    .on_accent = 0x032019, .danger = 0xff5d5d, .warn = 0xf3b34d,
    .success = 0x37c994, .info = 0x4cb8ff, .scrim = 0x07090c,
    .dark = 1,
};

static const struct nv_theme_t theme_light = {
    .bg = 0xf4f6f7, .surface = 0xffffff, .surface_hi = 0xeef2f4,
    .surface_lo = 0xe6ebee, .border = 0xcfd9e0, .divider = 0xdae2e8,
    .text = 0x151f29, .text2 = 0x53626e, .text3 = 0x83919c,
    .accent = 0x128f79, .accent_hi = 0x2bb095, .accent_soft = 0xd8efe9,
    .on_accent = 0xffffff, .danger = 0xd64040, .warn = 0xa87312,
    .success = 0x148a5d, .info = 0x0f7cc7, .scrim = 0xdfe6ea,
    .dark = 0,
};

const struct nv_theme_t *nv_theme(void) { return &nv_theme_state; }
int nv_theme_is_dark(void) { return nv_theme_state.dark; }

int nv_read_int(const char *path, int def)
{
    FILE *f = fopen(path, "r");
    if (!f) return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}

int nv_read_str(const char *path, char *buf, int len)
{
    FILE *f = fopen(path, "r");
    if (!f) { buf[0] = 0; return -1; }
    if (!fgets(buf, len, f)) { fclose(f); buf[0] = 0; return -1; }
    fclose(f);
    int n = (int)strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return 0;
}

void nv_theme_init(void)
{
    char v[16] = "";
    const char *env = getenv("NOVA_THEME");
    if (env)
        snprintf(v, sizeof(v), "%s", env);
    else
        nv_read_str(THEME_FILE, v, sizeof(v));
    nv_theme_state = (v[0] == 'l' || v[0] == 'L') ? theme_light : theme_dark;
}

void nv_theme_set_dark(int dark)
{
    nv_theme_state = dark ? theme_dark : theme_light;
    FILE *f = fopen(THEME_FILE, "w");
    if (f) {
        fprintf(f, "%s\n", dark ? "dark" : "light");
        fclose(f);
    }
}

/* ---------------- pixel primitives ---------------- */

static inline void putpx(int x, int y, uint32_t rgb)
{
    if (x < 0 || y < 0 || x >= fb.w || y >= fb.h)
        return;
    *(uint32_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 4) = rgb;
}

void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fb.w) w = fb.w - x;
    if (y + h > fb.h) h = fb.h - y;
    if (w <= 0 || h <= 0)
        return;
    for (int j = 0; j < h; j++) {
        uint32_t *row = (uint32_t *)(fb.mem + (size_t)(y + j) * fb.stride) + x;
        for (int i = 0; i < w; i++)
            row[i] = rgb;
    }
}

static int rr_sqrt(int v)
{
    if (v <= 0) return 0;
    int r = v;
    for (int i = 0; i < 16 && r > 1; i++) {
        int nr = (r + v / r) / 2;
        if (nr >= r) break;
        r = nr;
    }
    while (r * r > v) r--;
    return r;
}

static int rr_inset(int dy, int h, int r)
{
    if (r < 1) return 0;
    int d = dy < r ? r - dy : (dy >= h - r ? dy - (h - r) + 1 : 0);
    if (d <= 0) return 0;
    return r - rr_sqrt(r * r - d * d);
}

void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb)
{
    if (w <= 0 || h <= 0) return;
    if (r < 0) r = 0;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int j = 0; j < h; j++) {
        int inset = rr_inset(j, h, r);
        nv_fill(x + inset, y + j, w - 2 * inset, 1, rgb);
    }
}

void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb)
{
    if (w <= 0 || h <= 0 || t <= 0) return;
    if (r < 0) r = 0;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (t * 2 >= h || t * 2 >= w) {
        nv_rrect(x, y, w, h, r, rgb);
        return;
    }
    int ir = r > t ? r - t : 0;
    for (int j = 0; j < h; j++) {
        int oi = rr_inset(j, h, r);
        int ox0 = x + oi, ox1 = x + w - oi;
        if (j >= t && j < h - t) {
            int ii = rr_inset(j - t, h - 2 * t, ir);
            int ix0 = x + t + ii, ix1 = x + w - t - ii;
            if (ix0 > ox0) nv_fill(ox0, y + j, ix0 - ox0, 1, rgb);
            if (ox1 > ix1) nv_fill(ix1, y + j, ox1 - ix1, 1, rgb);
        } else {
            nv_fill(ox0, y + j, ox1 - ox0, 1, rgb);
        }
    }
}

uint32_t nv_mix(uint32_t a, uint32_t b, int t)
{
    if (t < 0) t = 0;
    if (t > 255) t = 255;
    int ar = (a >> 16) & 0xff, ag = (a >> 8) & 0xff, ab = a & 0xff;
    int br = (b >> 16) & 0xff, bg = (b >> 8) & 0xff, bb = b & 0xff;
    int r = ar + (br - ar) * t / 255;
    int g = ag + (bg - ag) * t / 255;
    int bl = ab + (bb - ab) * t / 255;
    return (uint32_t)((r << 16) | (g << 8) | bl);
}

/* ---------------- text ---------------- */

static int utf8_next(const char **pp)
{
    const unsigned char *p = (const unsigned char *)*pp;
    int cp = *p++;
    if (cp >= 0xF0) {
        cp = ((cp & 7) << 18) | ((p[0] & 0x3f) << 12) |
             ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
        p += 3;
    } else if (cp >= 0xE0) {
        cp = ((cp & 0xf) << 12) | ((p[0] & 0x3f) << 6) | (p[1] & 0x3f);
        p += 2;
    } else if (cp >= 0xC0) {
        cp = ((cp & 0x1f) << 6) | (p[0] & 0x3f);
        p += 1;
    }
    *pp = (const char *)p;
    return cp;
}

#define NV_FONT_SCALE_FILE "/opt/state/font_scale"
static int g_font_pct;

int nv_font_scale_percent(void)
{
    if (g_font_pct > 0) return g_font_pct;
    int pct = nv_read_int(NV_FONT_SCALE_FILE, 100);
    if (pct < 70) pct = 70;
    if (pct > 200) pct = 200;
    g_font_pct = pct;
    return pct;
}

void nv_font_scale_set(int pct)
{
    if (pct < 70) pct = 70;
    if (pct > 200) pct = 200;
    g_font_pct = pct;
    FILE *f = fopen(NV_FONT_SCALE_FILE, "w");
    if (f) {
        fprintf(f, "%d\n", pct);
        fclose(f);
    }
}

static int ttf_px(int s)
{
    int px = (16 * s * nv_font_scale_percent() + 50) / 100;
    return px < 6 ? 6 : px;
}

typedef struct {
    int cp, px;
    int advance, w, h, xoff, yoff;
    unsigned char *bm;
} ttf_glyph_t;

#define TTF_GLYPHS 1024
static stbtt_fontinfo ttf;
static unsigned char *ttf_data;
static ttf_glyph_t ttf_cache[TTF_GLYPHS];
static int ttf_nglyph, ttf_next, ttf_state;

static int ttf_load(void)
{
    if (ttf_state) return ttf_state > 0;
    ttf_state = -1;
    const char *path = getenv("NOVA_FONT_FILE");
    if (!path || !*path) path = NOVA_FONT_FILE;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 8 * 1024 * 1024) { fclose(f); return 0; }
    ttf_data = (unsigned char *)malloc((size_t)len);
    if (!ttf_data) { fclose(f); return 0; }
    if (fread(ttf_data, 1, (size_t)len, f) != (size_t)len ||
        !stbtt_InitFont(&ttf, ttf_data, 0)) {
        free(ttf_data);
        ttf_data = NULL;
        fclose(f);
        return 0;
    }
    fclose(f);
    ttf_state = 1;
    return 1;
}

static void ttf_blend(int x, int y, uint32_t rgb, int a)
{
    if (a <= 0 || x < 0 || y < 0 || x >= fb.w || y >= fb.h)
        return;
    if (a > 255) a = 255;
    uint32_t *p = (uint32_t *)(fb.mem + (size_t)y * fb.stride) + x;
    *p = nv_mix(*p & 0xffffff, rgb & 0xffffff, a);
}

static ttf_glyph_t *ttf_glyph(int cp, int px)
{
    for (int i = 0; i < ttf_nglyph; i++) {
        ttf_glyph_t *g = &ttf_cache[i];
        if (g->cp == cp && g->px == px) return g;
    }
    ttf_glyph_t *g;
    if (ttf_nglyph < TTF_GLYPHS) {
        g = &ttf_cache[ttf_nglyph++];
    } else {
        g = &ttf_cache[ttf_next++ % TTF_GLYPHS];
        free(g->bm);
    }
    memset(g, 0, sizeof(*g));
    g->cp = cp;
    g->px = px;
    float scale = stbtt_ScaleForPixelHeight(&ttf, (float)px);
    int gi = stbtt_FindGlyphIndex(&ttf, cp);
    if (!gi) gi = stbtt_FindGlyphIndex(&ttf, '?');
    if (!gi) gi = stbtt_FindGlyphIndex(&ttf, ' ');
    int adv = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(&ttf, gi, &adv, &lsb);
    g->advance = (int)(adv * scale + 0.5f);
    unsigned char *bm = stbtt_GetGlyphBitmap(&ttf, 0, scale, gi, &g->w, &g->h,
                                             &g->xoff, &g->yoff);
    if (bm && g->w > 0 && g->h > 0) {
        g->bm = (unsigned char *)malloc((size_t)g->w * g->h);
        if (g->bm) memcpy(g->bm, bm, (size_t)g->w * g->h);
    }
    if (bm) stbtt_FreeBitmap(bm, NULL);
    return g;
}

/* Vẽ chữ với cỡ pixel tường minh (px = chiều cao pixel của font, không đi qua
 * thang font_scale của hệ thống và không ghi /opt/state/font_scale). Dùng cho
 * các màn có cỡ chữ riêng cố định (khay Thẻ, ảnh Trang chủ thu nhỏ).
 * Bản _sp cộng thêm khoảng giãn chữ (px) sau mỗi ký tự — dùng cho chữ đậm
 * giả lập để bề rộng tiến gần chữ đậm thật của hệ thống. */
int nv_textw_px_sp(const char *str, int px, int sp)
{
    if (px < 6) px = 6;
    if (!ttf_load())
        return (int)strlen(str) * (px * 2 / 3);
    int x = 0, n = 0;
    while (*str) {
        int cp = utf8_next(&str);
        x += ttf_glyph(cp, px)->advance;
        n++;
    }
    if (n > 1) x += sp * (n - 1);
    return x;
}

int nv_textw_px(const char *str, int px)
{
    return nv_textw_px_sp(str, px, 0);
}

void nv_text_px_sp(int x, int y, int px, uint32_t rgb, const char *str, int sp)
{
    if (px < 6) px = 6;
    if (!ttf_load())
        return;
    float scale = stbtt_ScaleForPixelHeight(&ttf, (float)px);
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(&ttf, &asc, &desc, &gap);
    int baseline = y + (int)(asc * scale + 0.5f);
    while (*str) {
        int cp = utf8_next(&str);
        ttf_glyph_t *g = ttf_glyph(cp, px);
        if (g->bm) {
            for (int j = 0; j < g->h; j++) {
                const unsigned char *row = g->bm + (size_t)j * g->w;
                for (int i = 0; i < g->w; i++)
                    if (row[i])
                        ttf_blend(x + g->xoff + i, baseline + g->yoff + j,
                                  rgb, row[i]);
            }
        }
        x += g->advance + sp;
    }
}

void nv_text_px(int x, int y, int px, uint32_t rgb, const char *str)
{
    nv_text_px_sp(x, y, px, rgb, str, 0);
}

int nv_textw(int s, const char *str)
{
    if (!ttf_load())
        return (int)strlen(str) * 8 * s;
    return nv_textw_px(str, ttf_px(s));
}

void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
    nv_text_px(x, y, ttf_px(s), rgb, str);
}

void nv_text_center(int y, int s, uint32_t rgb, const char *str)
{
    int x = (fb.w - nv_textw(s, str)) / 2;
    if (x < 0) x = 0;
    nv_text(x, y, s, rgb, str);
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
    int x = xr - nv_textw(s, str);
    if (x < 0) x = 0;
    nv_text(x, y, s, rgb, str);
}

/* ---------------- Material Icons ---------------- */

static stbtt_fontinfo icon_ttf;
static unsigned char *icon_data;
static int icon_state;

static int icon_load(void)
{
    if (icon_state) return icon_state > 0;
    icon_state = -1;
    const char *path = getenv("NOVA_ICON_FONT_FILE");
    if (!path || !*path) path = NOVA_ICON_FONT_FILE;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 8 * 1024 * 1024) { fclose(f); return 0; }
    icon_data = (unsigned char *)malloc((size_t)len);
    if (!icon_data) { fclose(f); return 0; }
    if (fread(icon_data, 1, (size_t)len, f) != (size_t)len ||
        !stbtt_InitFont(&icon_ttf, icon_data, 0)) {
        free(icon_data);
        icon_data = NULL;
        fclose(f);
        return 0;
    }
    fclose(f);
    icon_state = 1;
    return 1;
}

void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp)
{
    if (size <= 0 || !icon_load())
        return;
    int gi = stbtt_FindGlyphIndex(&icon_ttf, (int)cp);
    if (!gi) return;
    float scale = stbtt_ScaleForMappingEmToPixels(&icon_ttf, (float)size);
    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char *bm = stbtt_GetGlyphBitmap(&icon_ttf, 0, scale, gi,
                                             &w, &h, &xoff, &yoff);
    if (!bm) return;
    int x0 = cx - w / 2, y0 = cy - h / 2;
    for (int j = 0; j < h; j++) {
        const unsigned char *row = bm + (size_t)j * w;
        for (int i = 0; i < w; i++)
            if (row[i])
                ttf_blend(x0 + i, y0 + j, rgb, row[i]);
    }
    stbtt_FreeBitmap(bm, NULL);
}

/* Không dùng tới (nova-kb/nova-status không gọi) nhưng nova-ui.h khai báo. */
void nv_backlight(int level) { (void)level; }
void nv_present(void) {}
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
void nv_blit_rgb(int x, int y, int w, int h, const uint8_t *rgb, int sw, int sh,
                 int cx, int cy, int cw, int ch)
{
    (void)x; (void)y; (void)w; (void)h; (void)rgb; (void)sw; (void)sh;
    (void)cx; (void)cy; (void)cw; (void)ch;
}
void nv_frame(int x, int y, int w, int h, int t, uint32_t rgb)
{
    nv_fill(x, y, w, t, rgb);
    nv_fill(x, y + h - t, w, t, rgb);
    nv_fill(x, y, t, h, rgb);
    nv_fill(x + w - t, y, t, h, rgb);
}
