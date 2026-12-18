/* novalinux boot screen - DRM/KMS framebuffer splash shown by /init before
 * the VQE shell takes over.  Big Ubuntu-font wordmark, three status tiles
 * (mobile network, Wi-Fi, driver/firmware) and a small scrolling boot log.
 *
 * Device mode:
 *   /usr/bin/nova-boot
 *     reads /run/boot-log, /run/boot-st.{mobile,wifi,fw}, exits when
 *     /run/boot-ready appears.
 * Host preview (no DRM):
 *   nova-boot --preview out.ppm --log sample.log --font fonts/Ubuntu.ttf
 *     [--preview-mobile ok|loading|warn] [--preview-wifi ...]
 *     [--preview-fw ...] [--preview-time-ms 1200]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <math.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <linux/fb.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <drm/drm_fourcc.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../vqg/engine/vendor/stb_truetype.h"
#pragma GCC diagnostic pop

#ifndef NOVA_BOOT_FONT
#define NOVA_BOOT_FONT "/usr/share/fonts/Ubuntu.ttf"
#endif
#ifndef NOVA_BOOT_FALLBACK_FONT
#define NOVA_BOOT_FALLBACK_FONT "/usr/share/fonts/Roboto.ttf"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define COL_ORANGE 0xE95420u
#define COL_TEXT   0xF6F3FAu
#define COL_MUTED  0x9A96ADu
#define COL_DIM    0x6E6B84u
#define COL_OK     0x3DDC84u
#define COL_WARN   0xFF5A52u

#define MAX_LOG_LINES 64
#define LOG_LINE_LEN  240
#define LOG_VISIBLE   5

/* ---------- framebuffer ---------- */
static struct {
    int fd, w, h, bpp, stride, rgb565, drm;
    uint8_t *mem;
    size_t len;
    uint32_t drm_fb_id;
} fb;

static uint32_t *bg_buf;
static float g_scale = 3.0f;

static int S(float dp)
{
    return (int)(dp * g_scale + 0.5f);
}

static void backlight_on(void)
{
    static const char *paths[] = {
        "/sys/class/backlight/panel0-backlight/brightness",
        "/sys/class/backlight/backlight/brightness", NULL
    };
    for (int i = 0; paths[i]; i++) {
        int f = open(paths[i], O_WRONLY);
        if (f < 0) continue;
        (void)!write(f, "2400", 4);
        close(f);
        return;
    }
}

static inline uint32_t get_px(int x, int y)
{
    if (fb.rgb565) {
        uint16_t v = *(uint16_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 2);
        return ((uint32_t)((v >> 11) & 0x1f) << 19) |
               ((uint32_t)((v >> 5) & 0x3f) << 10) |
               ((uint32_t)(v & 0x1f) << 3);
    }
    return *(uint32_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 4) & 0xFFFFFFu;
}

static inline void put_px(int x, int y, uint32_t rgb)
{
    if (x < 0 || y < 0 || x >= fb.w || y >= fb.h) return;
    if (fb.rgb565) {
        uint8_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
        uint16_t v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        *(uint16_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 2) = v;
    } else {
        *(uint32_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 4) =
            0xFF000000u | (rgb & 0xFFFFFFu);
    }
}

static inline void blend_px(int x, int y, uint32_t rgb, int a)
{
    if (a <= 0 || x < 0 || y < 0 || x >= fb.w || y >= fb.h) return;
    if (a >= 255) {
        put_px(x, y, rgb);
        return;
    }
    uint32_t dst = get_px(x, y);
    int dr = (dst >> 16) & 0xff, dg = (dst >> 8) & 0xff, db = dst & 0xff;
    int sr = (rgb >> 16) & 0xff, sg = (rgb >> 8) & 0xff, sb = rgb & 0xff;
    int r = dr + (sr - dr) * a / 255;
    int g = dg + (sg - dg) * a / 255;
    int b = db + (sb - db) * a / 255;
    put_px(x, y, (uint32_t)((r << 16) | (g << 8) | b));
}

static void fill_rect(int x, int y, int w, int h, uint32_t rgb, int alpha)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fb.w) w = fb.w - x;
    if (y + h > fb.h) h = fb.h - y;
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    if (alpha >= 255 && !fb.rgb565) {
        uint32_t *row;
        for (int j = 0; j < h; j++) {
            row = (uint32_t *)(fb.mem + (size_t)(y + j) * fb.stride) + x;
            for (int i = 0; i < w; i++) row[i] = 0xFF000000u | rgb;
        }
    } else {
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++)
                blend_px(x + i, y + j, rgb, alpha);
    }
}

/* Signed distance to a rounded rectangle (negative inside). */
static float rrect_sdf(float px, float py, float x, float y,
                       float w, float h, float r)
{
    float hw = w * 0.5f, hh = h * 0.5f;
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    float qx = fabsf(px - (x + hw)) - (hw - r);
    float qy = fabsf(py - (y + hh)) - (hh - r);
    float ox = qx > 0 ? qx : 0;
    float oy = qy > 0 ? qy : 0;
    float outside = sqrtf(ox * ox + oy * oy);
    float inside = fminf(fmaxf(qx, qy), 0);
    return outside + inside - r;
}

static void draw_rrect(float x, float y, float w, float h, float r,
                       uint32_t rgb, int alpha, float stroke)
{
    if (w <= 0 || h <= 0 || alpha <= 0) return;
    int x0 = (int)floorf(x - 1), y0 = (int)floorf(y - 1);
    int x1 = (int)ceilf(x + w + 1), y1 = (int)ceilf(y + h + 1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > fb.w) x1 = fb.w;
    if (y1 > fb.h) y1 = fb.h;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            float sd = rrect_sdf(px + 0.5f, py + 0.5f, x, y, w, h, r);
            float cov = 0.5f - sd;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            if (stroke > 0) {
                float inner = 0.5f - (sd + stroke);
                if (inner < 0) inner = 0;
                if (inner > 1) inner = 1;
                cov -= inner;
                if (cov <= 0) continue;
            }
            int a = (int)(cov * alpha + 0.5f);
            blend_px(px, py, rgb, a);
        }
    }
}

static void draw_circle_soft(float cx, float cy, float rad,
                             uint32_t rgb, int alpha)
{
    int x0 = (int)floorf(cx - rad - 1), y0 = (int)floorf(cy - rad - 1);
    int x1 = (int)ceilf(cx + rad + 1), y1 = (int)ceilf(cy + rad + 1);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > fb.w) x1 = fb.w;
    if (y1 > fb.h) y1 = fb.h;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            float d = sqrtf(dx * dx + dy * dy);
            float cov = rad - d + 0.5f;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            blend_px(px, py, rgb, (int)(cov * alpha + 0.5f));
        }
    }
}

/* ---------- TTF text (stb_truetype with a small glyph cache) ---------- */
static unsigned char *font_data;
static stbtt_fontinfo font;
static int font_ok;
static unsigned char *fallback_data;
static stbtt_fontinfo fallback_font;
static int fallback_ok;

typedef struct {
    int cp, px;
    int adv, w, h, xoff, yoff;
    unsigned char *bm;
} glyph_t;
#define GLYPH_CACHE 768
static glyph_t glyphs[GLYPH_CACHE];
static int nglyphs, next_glyph;

static int face_load(const char *path, stbtt_fontinfo *face,
                     unsigned char **data_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "nova-boot: cannot open font %s: %s\n", path, strerror(errno));
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 8 * 1024 * 1024) {
        fclose(f);
        return -1;
    }
    unsigned char *data = (unsigned char *)malloc((size_t)len);
    if (!data || fread(data, 1, (size_t)len, f) != (size_t)len) {
        free(data);
        fclose(f);
        return -1;
    }
    fclose(f);
    if (!stbtt_InitFont(face, data, 0)) {
        fprintf(stderr, "nova-boot: invalid font %s\n", path);
        free(data);
        return -1;
    }
    *data_out = data;
    return 0;
}

static int font_load(const char *path, const char *fallback_path)
{
    if (face_load(path, &font, &font_data) != 0)
        return -1;
    font_ok = 1;
    /* Ubuntu covers Latin but not every Vietnamese precomposed glyph in the
     * variable Debian cut; fall back per glyph to the OS Roboto face. */
    if (fallback_path && *fallback_path &&
        face_load(fallback_path, &fallback_font, &fallback_data) == 0)
        fallback_ok = 1;
    return 0;
}

static int utf8_next(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    int c = *s++;
    if (c < 0x80) {
        *ps = (const char *)s;
        return c;
    }
    int need = 0, cp = 0;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; need = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; need = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; need = 3; }
    else { *ps = (const char *)s; return '?'; }
    for (int i = 0; i < need; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *ps = (const char *)s;
            return '?';
        }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *ps = (const char *)(s + need);
    return cp;
}

static glyph_t *get_glyph(int cp, int px)
{
    for (int i = 0; i < nglyphs; i++)
        if (glyphs[i].cp == cp && glyphs[i].px == px)
            return &glyphs[i];
    glyph_t *g;
    if (nglyphs < GLYPH_CACHE) {
        g = &glyphs[nglyphs++];
    } else {
        g = &glyphs[next_glyph++ % GLYPH_CACHE];
        free(g->bm);
    }
    memset(g, 0, sizeof(*g));
    g->cp = cp;
    g->px = px;
    if (!font_ok) return g;
    stbtt_fontinfo *face = &font;
    int gi = stbtt_FindGlyphIndex(face, cp);
    if (!gi && fallback_ok && stbtt_FindGlyphIndex(&fallback_font, cp)) {
        face = &fallback_font;
        gi = stbtt_FindGlyphIndex(face, cp);
    }
    if (!gi) gi = stbtt_FindGlyphIndex(face, '?');
    if (!gi) gi = stbtt_FindGlyphIndex(face, ' ');
    float scale = stbtt_ScaleForPixelHeight(face, (float)px);
    int adv = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(face, gi, &adv, &lsb);
    g->adv = (int)(adv * scale + 0.5f);
    unsigned char *bm = stbtt_GetGlyphBitmap(face, 0, scale, gi,
                                             &g->w, &g->h, &g->xoff, &g->yoff);
    if (bm && g->w > 0 && g->h > 0) {
        g->bm = (unsigned char *)malloc((size_t)g->w * (size_t)g->h);
        if (g->bm) memcpy(g->bm, bm, (size_t)g->w * (size_t)g->h);
    }
    if (bm) stbtt_FreeBitmap(bm, NULL);
    return g;
}

static int text_width(const char *str, int px)
{
    if (!font_ok) return (int)strlen(str) * (px * 3 / 5);
    int x = 0;
    const char *p = str;
    while (*p) {
        int cp = utf8_next(&p);
        x += get_glyph(cp, px)->adv;
    }
    return x;
}

/* y is the line-box top; glyph baseline is derived from the font ascender. */
static void draw_text_raw(int x, int y, int px, uint32_t rgb,
                          const char *str, int alpha, int extra_bold)
{
    if (!font_ok) {
        int w = (int)strlen(str) * (px * 3 / 5);
        fill_rect(x, y + px / 5, w, px * 3 / 5, rgb, alpha);
        return;
    }
    float scale = stbtt_ScaleForPixelHeight(&font, (float)px);
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(&font, &asc, &desc, &gap);
    int baseline = y + (int)(asc * scale + 0.5f);
    const char *p = str;
    while (*p) {
        int cp = utf8_next(&p);
        glyph_t *g = get_glyph(cp, px);
        if (g->bm) {
            for (int j = 0; j < g->h; j++) {
                const unsigned char *row = g->bm + (size_t)j * g->w;
                for (int i = 0; i < g->w; i++) {
                    if (!row[i]) continue;
                    int a = (int)(row[i] * (long)alpha / 255);
                    int gx = x + g->xoff + i, gy = baseline + g->yoff + j;
                    blend_px(gx, gy, rgb, a);
                    for (int b = 1; b <= extra_bold; b++)
                        blend_px(gx + b, gy, rgb, a);
                }
            }
        }
        x += g->adv + extra_bold;
    }
}

static void draw_text(int x, int y, int px, uint32_t rgb, const char *str, int alpha)
{
    draw_text_raw(x, y, px, rgb, str, alpha, 0);
}

static void draw_text_center(int cx, int y, int px, uint32_t rgb,
                             const char *str, int alpha)
{
    int w = text_width(str, px);
    draw_text(cx - w / 2, y, px, rgb, str, alpha);
}

static void truncate_text(const char *in, int px, int maxw,
                          char *out, size_t outsz)
{
    if (outsz < 2) return;
    if (text_width(in, px) <= maxw) {
        snprintf(out, outsz, "%s", in);
        return;
    }
    int ell = text_width("...", px);
    int limit = maxw - ell;
    if (limit < 0) limit = 0;
    const char *p = in;
    size_t o = 0;
    int used = 0;
    while (*p) {
        const char *start = p;
        int cp = utf8_next(&p);
        int adv = get_glyph(cp, px)->adv;
        if (used + adv > limit) break;
        size_t n = (size_t)(p - start);
        if (o + n + 4 >= outsz) break;
        memcpy(out + o, start, n);
        o += n;
        used += adv;
    }
    memcpy(out + o, "...", 4);
}

/* ---------- boot state and log ---------- */
static char log_lines[MAX_LOG_LINES][LOG_LINE_LEN];
static int nlog;
static char st_mobile[16] = "loading";
static char st_wifi[16] = "loading";
static char st_fw[16] = "loading";

static void seed_log(void)
{
    static const char *seed[] = {
        "Khởi động NovaLinux cho violet",
        "Gắn hệ thống tệp ảo",
        "Gắn USB gadget (RNDIS)",
        "Gắn userdata /opt",
        "Nạp firmware modem",
    };
    nlog = 0;
    for (size_t i = 0; i < sizeof(seed) / sizeof(seed[0]); i++) {
        snprintf(log_lines[nlog++], LOG_LINE_LEN, "%s", seed[i]);
    }
}

static int read_log(const char *path)
{
    struct stat st;
    static long last_sig = -1;
    if (stat(path, &st) != 0) {
        if (!nlog) seed_log();
        return 0;
    }
    long sig = (long)st.st_mtime ^ ((long)st.st_size << 13) ^ (long)st.st_ino;
    if (sig == last_sig) return 0;
    last_sig = sig;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char tmp[MAX_LOG_LINES][LOG_LINE_LEN];
    int n = 0;
    char line[LOG_LINE_LEN];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        if (n < MAX_LOG_LINES) {
            snprintf(tmp[n], LOG_LINE_LEN, "%s", line);
            n++;
        } else {
            memmove(tmp[0], tmp[1], sizeof(tmp[0]) * (MAX_LOG_LINES - 1));
            snprintf(tmp[MAX_LOG_LINES - 1], LOG_LINE_LEN, "%s", line);
        }
    }
    fclose(f);
    if (n > 0) {
        memcpy(log_lines, tmp, sizeof(tmp[0]) * (size_t)n);
        nlog = n;
    }
    return 1;
}

static int read_status_file(const char *prefix, const char *key,
                            char *out, size_t outsz)
{
    char path[256];
    snprintf(path, sizeof(path), "%s%s", prefix, key);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char buf[32] = "";
    if (fgets(buf, sizeof(buf), f))
        buf[strcspn(buf, "\r\n")] = 0;
    fclose(f);
    if (!buf[0]) return 0;
    if (strcmp(buf, "ok") && strcmp(buf, "loading") && strcmp(buf, "warn"))
        return 0;
    if (strcmp(out, buf) == 0) return 0;
    snprintf(out, outsz, "%s", buf);
    return 1;
}

static int read_status(const char *prefix)
{
    int ch = 0;
    ch |= read_status_file(prefix, "mobile", st_mobile, sizeof(st_mobile));
    ch |= read_status_file(prefix, "wifi", st_wifi, sizeof(st_wifi));
    ch |= read_status_file(prefix, "fw", st_fw, sizeof(st_fw));
    return ch;
}

/* ---------- background and drawing ---------- */
static void build_bg(void)
{
    bg_buf = (uint32_t *)malloc((size_t)fb.w * (size_t)fb.h * 4);
    if (!bg_buf) return;
    float sc = (float)fb.w / 360.0f;
    for (int y = 0; y < fb.h; y++) {
        float fy = (float)y / (float)(fb.h - 1);
        float r = 5.0f + 7.0f * fy;
        float g = 7.0f + 11.0f * fy;
        float b = 11.0f + 17.0f * fy;
        for (int x = 0; x < fb.w; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float dx = (px - fb.w * 0.5f) / (sc * 235.0f);
            float dy = (py - fb.h * 0.245f) / (sc * 235.0f);
            float d2 = dx * dx + dy * dy;
            float pr = r, pg = g, pb = b;
            if (d2 < 1.0f) {
                float k = 1.0f - d2;
                k *= k;
                pr += 233.0f * 0.15f * k;
                pg += 84.0f * 0.13f * k;
                pb += 32.0f * 0.09f * k;
            }
            dx = (px - fb.w * 0.94f) / (sc * 270.0f);
            dy = (py - fb.h * 0.76f) / (sc * 270.0f);
            d2 = dx * dx + dy * dy;
            if (d2 < 1.0f) {
                float k = 1.0f - d2;
                k *= k;
                pr += 108.0f * 0.10f * k;
                pg += 58.0f * 0.08f * k;
                pb += 148.0f * 0.14f * k;
            }
            if (pr > 255.0f) pr = 255.0f;
            if (pg > 255.0f) pg = 255.0f;
            if (pb > 255.0f) pb = 255.0f;
            bg_buf[(size_t)y * fb.w + x] =
                0xFF000000u | ((uint32_t)pr << 16) |
                ((uint32_t)pg << 8) | (uint32_t)pb;
        }
    }
}

static void copy_bg(void)
{
    int row = fb.w * 4;
    if (!bg_buf) {
        fill_rect(0, 0, fb.w, fb.h, 0x05070C, 255);
        return;
    }
    if (!fb.rgb565 && fb.stride == row) {
        memcpy(fb.mem, bg_buf, (size_t)fb.w * fb.h * 4);
        return;
    }
    for (int y = 0; y < fb.h; y++) {
        if (fb.rgb565) {
            uint16_t *d = (uint16_t *)(fb.mem + (size_t)y * fb.stride);
            const uint32_t *s = bg_buf + (size_t)y * fb.w;
            for (int x = 0; x < fb.w; x++) {
                uint32_t v = s[x];
                d[x] = (uint16_t)(((((v >> 16) & 0xff) >> 3) << 11) |
                                  ((((v >> 8) & 0xff) >> 2) << 5) |
                                  (((v & 0xff) >> 3)));
            }
        } else {
            memcpy(fb.mem + (size_t)y * fb.stride,
                   bg_buf + (size_t)y * fb.w, (size_t)row);
        }
    }
}

static int state_kind(const char *s)
{
    if (!strcmp(s, "ok")) return 1;
    if (!strcmp(s, "warn")) return 2;
    return 0;
}

static uint32_t state_color(int kind)
{
    if (kind == 1) return COL_OK;
    if (kind == 2) return COL_WARN;
    return COL_ORANGE;
}

static const char *state_label(int kind, int which)
{
    /* which: 0 mobile, 1 wifi, 2 fw */
    if (kind == 1) return which == 0 ? "Sẵn sàng" : which == 1 ? "Đã kết nối" : "Sẵn sàng";
    if (kind == 2) return which == 0 ? "Không có modem" : which == 1 ? "Không khả dụng" : "Thiếu firmware";
    return which == 0 ? "Đang dò" : which == 1 ? "Đang kết nối" : "Đang nạp";
}

static void icon_mobile(float cx, float cy, float sz, uint32_t col, int alpha)
{
    float bw = sz * 0.135f, gap = sz * 0.075f;
    float total = bw * 4 + gap * 3;
    float base = cy + sz * 0.46f;
    static const float hgt[4] = { 0.34f, 0.52f, 0.72f, 0.95f };
    for (int i = 0; i < 4; i++) {
        float h = sz * hgt[i];
        float x = cx - total * 0.5f + i * (bw + gap);
        draw_rrect(x, base - h, bw, h, bw * 0.5f, col, alpha, 0);
    }
}

static void icon_wifi(float cx, float cy, float sz, uint32_t col, int alpha)
{
    float bx = cx, by = cy + sz * 0.42f;
    draw_circle_soft(bx, by - sz * 0.02f, sz * 0.085f, col, alpha);
    float th = sz * 0.085f;
    int x0 = (int)floorf(cx - sz * 0.55f), x1 = (int)ceilf(cx + sz * 0.55f);
    int y0 = (int)floorf(by - sz * 0.62f), y1 = (int)ceilf(by - sz * 0.06f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > fb.w) x1 = fb.w;
    if (y1 > fb.h) y1 = fb.h;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            float dx = px + 0.5f - bx, dy = (by - sz * 0.02f) - (py + 0.5f);
            if (dy <= 0) continue;
            float r = sqrtf(dx * dx + dy * dy);
            float ang = atan2f(fabsf(dx), dy);
            if (ang > 0.82f) continue;
            float acov = (0.82f - ang) * 8.0f;
            if (acov > 1) acov = 1;
            for (int i = 0; i < 3; i++) {
                float ri = sz * (0.26f + 0.23f * i);
                float cov = th * 0.5f - fabsf(r - ri) + 0.5f;
                if (cov <= 0) continue;
                if (cov > 1) cov = 1;
                blend_px(px, py, col, (int)(cov * acov * alpha + 0.5f));
                break;
            }
        }
    }
}

static void icon_firmware(float cx, float cy, float sz, uint32_t col, int alpha)
{
    float box = sz * 0.56f;
    float x = cx - box * 0.5f, y = cy - box * 0.5f;
    float r = sz * 0.09f;
    float stroke = sz * 0.075f;
    draw_rrect(x, y, box, box, r, col, alpha, stroke);
    float inner = sz * 0.20f;
    draw_rrect(cx - inner * 0.5f, cy - inner * 0.5f, inner, inner,
               inner * 0.20f, col, alpha, 0);
    float pw = sz * 0.075f, plen = sz * 0.15f;
    for (int i = 0; i < 3; i++) {
        float off = (i - 1) * sz * 0.19f;
        draw_rrect(cx + off - pw * 0.5f, y - plen, pw, plen, pw * 0.5f,
                   col, alpha, 0);
        draw_rrect(cx + off - pw * 0.5f, y + box, pw, plen, pw * 0.5f,
                   col, alpha, 0);
        draw_rrect(x - plen, cy + off - pw * 0.5f, plen, pw, pw * 0.5f,
                   col, alpha, 0);
        draw_rrect(x + box, cy + off - pw * 0.5f, plen, pw, pw * 0.5f,
                   col, alpha, 0);
    }
}

static void draw_status_card(float x, float y, float w, float h, int which,
                             const char *state, long now_ms)
{
    int kind = state_kind(state);
    uint32_t col = state_color(kind);
    int pulse = 255;
    if (kind == 0)
        pulse = 195 + (int)(60.0 * (0.5 + 0.5 * sin((double)now_ms / 240.0 + which)));
    float r = S(20.0f);
    draw_rrect(x, y, w, h, r, 0xFFFFFF, 16, 0);
    draw_rrect(x, y, w, h, r, 0xFFFFFF, 34, S(1.0f));

    float cx = x + w * 0.5f;
    float icy = y + S(39.0f);
    float isz = S(34.0f);
    if (which == 0) icon_mobile(cx, icy, isz, col, pulse);
    else if (which == 1) icon_wifi(cx, icy, isz, col, pulse);
    else icon_firmware(cx, icy, isz, col, pulse);

    const char *name = which == 0 ? "Di động" : which == 1 ? "Wi-Fi" : "Driver / Firmware";
    int lpx = S(which == 2 ? 10.0f : 11.0f);
    while (text_width(name, lpx) > w - S(12.0f) && lpx > S(6.0f)) lpx--;
    draw_text_center((int)cx, (int)(y + S(78.0f)), lpx, COL_TEXT, name, 238);

    const char *st = state_label(kind, which);
    int spx = S(9.0f);
    while (text_width(st, spx) > w - S(10.0f) && spx > S(6.0f)) spx--;
    draw_text_center((int)cx, (int)(y + S(101.0f)), spx, col, st, 235);
}

static void render(long now_ms)
{
    copy_bg();
    int w = fb.w;
    int cx = w / 2;

    /* Brand mark: large Ubuntu wordmark with a soft dark shadow. */
    const char *logo = "NovaLinux";
    int logo_px = S(67.0f);
    while (text_width(logo, logo_px) > w * 88 / 100 && logo_px > S(28.0f))
        logo_px -= 2;
    int lw = text_width(logo, logo_px);
    int lx = cx - lw / 2;
    int ly = S(122.0f);
    int bold = S(1.2f);
    draw_text_raw(lx + S(2.0f), ly + S(3.0f), logo_px, 0x000000, logo, 110, bold);
    draw_text_raw(lx, ly, logo_px, COL_TEXT, logo, 255, bold);

    int bar_w = S(46.0f), bar_h = S(3.0f);
    draw_rrect(cx - bar_w * 0.5f, S(226.0f), bar_w, bar_h,
               bar_h * 0.5f, COL_ORANGE, 245, 0);
    draw_text_center(cx, S(240.0f), S(11.0f), COL_MUTED,
                     "Linux cho Redmi Note 7 Pro · violet", 230);

    /* Animated twelve-dot spinner. */
    float srad = S(15.0f);
    int scy = S(303.0f);
    for (int k = 0; k < 12; k++) {
        double a = (double)now_ms / 1000.0 * 2.2 + k * (2.0 * M_PI / 12.0);
        float dx = (float)cos(a) * srad, dy = (float)sin(a) * srad;
        int al = 30 + 215 * k / 11;
        draw_circle_soft(cx + dx, scy + dy, S(1.65f), COL_ORANGE, al);
    }

    /* Three feature tiles: mobile network, Wi-Fi, driver/firmware. */
    float mx = S(22.0f), gap = S(10.0f);
    float card_w = (w - 2 * mx - 2 * gap) / 3.0f;
    float card_y = S(350.0f), card_h = S(134.0f);
    draw_status_card(mx, card_y, card_w, card_h, 0, st_mobile, now_ms);
    draw_status_card(mx + card_w + gap, card_y, card_w, card_h, 1, st_wifi, now_ms);
    draw_status_card(mx + 2 * (card_w + gap), card_y, card_w, card_h, 2, st_fw, now_ms);

    /* Divider and small boot log. */
    fill_rect(S(28.0f), S(512.0f), w - 2 * S(28.0f), S(1.0f), 0xFFFFFF, 26);
    draw_circle_soft(S(32.0f), S(532.0f), S(3.2f), COL_ORANGE, 235);
    draw_text(S(42.0f), S(523.0f), S(8.6f), COL_MUTED,
              "NHẬT KÝ KHỞI ĐỘNG", 225);

    int line_h = S(21.0f);
    int log_x = S(29.0f);
    int log_y = S(550.0f);
    int log_maxw = w - log_x * 2;
    int lpx = S(9.2f);
    if (nlog <= 0) {
        draw_text(log_x, log_y, lpx, COL_DIM, "Đang chờ nhật ký khởi động...", 190);
    } else {
        int first = nlog > LOG_VISIBLE ? nlog - LOG_VISIBLE : 0;
        int shown = nlog - first;
        for (int i = 0; i < shown; i++) {
            int is_last = (first + i == nlog - 1);
            int yy = log_y + i * line_h;
            uint32_t col = is_last ? COL_TEXT : COL_MUTED;
            int al = is_last ? 235 : 170;
            draw_circle_soft(log_x + S(3.0f), yy + S(6.2f), S(1.9f),
                             is_last ? COL_ORANGE : COL_DIM, is_last ? 240 : 170);
            char line[LOG_LINE_LEN];
            truncate_text(log_lines[first + i], lpx, log_maxw - S(14.0f),
                          line, sizeof(line));
            draw_text(log_x + S(12.0f), yy, lpx, col, line, al);
        }
    }

    /* Indeterminate progress bar. */
    float tw = S(232.0f), th = S(3.2f);
    float tx = cx - tw * 0.5f, ty = S(700.0f);
    draw_rrect(tx, ty, tw, th, th * 0.5f, 0xFFFFFF, 28, 0);
    float seg = S(76.0f);
    float ph = (float)(now_ms % 1900) / 1900.0f;
    float pos = 0.5f - 0.5f * cosf(ph * 2.0f * (float)M_PI);
    draw_rrect(tx + pos * (tw - seg), ty, seg, th, th * 0.5f,
               COL_ORANGE, 240, 0);

    draw_text_center(cx, S(733.0f), S(8.2f), COL_DIM,
                     "NovaLinux 0.1 · Alpine Linux · SM6150", 185);
}

/* ---------- DRM / fb setup ---------- */
static void ui_present(void)
{
    if (!fb.drm) return;
    struct drm_mode_fb_dirty_cmd d;
    memset(&d, 0, sizeof(d));
    d.fb_id = fb.drm_fb_id;
    ioctl(fb.fd, DRM_IOCTL_MODE_DIRTYFB, &d);
}

static int drm_init(void)
{
    int fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0) return -1;
    ioctl(fd, DRM_IOCTL_SET_MASTER, 0);

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
        goto fail;
    uint32_t conns[32], crtcs[32];
    memset(conns, 0, sizeof(conns));
    memset(crtcs, 0, sizeof(crtcs));
    uint32_t nconn = res.count_connectors > 32 ? 32 : res.count_connectors;
    uint32_t ncrtc = res.count_crtcs > 32 ? 32 : res.count_crtcs;
    res.connector_id_ptr = (uint64_t)(uintptr_t)conns;
    res.count_connectors = nconn;
    res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
    res.count_crtcs = ncrtc;
    res.fb_id_ptr = 0; res.count_fbs = 0;
    res.encoder_id_ptr = 0; res.count_encoders = 0;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
        goto fail;

    uint32_t conn_id = 0, crtc_id = 0;
    struct drm_mode_modeinfo mode;
    memset(&mode, 0, sizeof(mode));
    for (uint32_t i = 0; i < res.count_connectors; i++) {
        struct drm_mode_get_connector c;
        struct drm_mode_modeinfo modes[8];
        uint32_t encs[8];
        memset(&c, 0, sizeof(c));
        memset(modes, 0, sizeof(modes));
        memset(encs, 0, sizeof(encs));
        c.connector_id = conns[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0)
            continue;
        if (c.connection != 1 || c.count_modes == 0)
            continue;
        c.modes_ptr = (uint64_t)(uintptr_t)modes;
        c.count_modes = 8;
        c.encoders_ptr = (uint64_t)(uintptr_t)encs;
        c.count_encoders = 8;
        c.props_ptr = 0; c.count_props = 0;
        c.prop_values_ptr = 0;
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0)
            continue;
        uint32_t enc_ids[8];
        uint32_t nenc = c.count_encoders > 8 ? 8 : c.count_encoders;
        memcpy(enc_ids, encs, sizeof(uint32_t) * nenc);
        if (c.encoder_id) {
            enc_ids[0] = c.encoder_id;
            nenc = 1;
        }
        for (uint32_t x = 0; x < nenc && !crtc_id; x++) {
            struct drm_mode_get_encoder e;
            memset(&e, 0, sizeof(e));
            e.encoder_id = enc_ids[x];
            if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) < 0)
                continue;
            uint32_t crt = e.crtc_id;
            if (!crt) {
                for (uint32_t k = 0; k < res.count_crtcs; k++) {
                    if (e.possible_crtcs & (1u << k)) {
                        crt = crtcs[k];
                        break;
                    }
                }
            }
            if (!crt) continue;
            conn_id = c.connector_id;
            crtc_id = crt;
            mode = modes[0];
        }
        if (crtc_id) break;
    }
    if (!conn_id || !crtc_id) goto fail;

    struct drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof(cd));
    cd.width = mode.hdisplay;
    cd.height = mode.vdisplay;
    cd.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0)
        goto fail;
    struct drm_mode_map_dumb md;
    memset(&md, 0, sizeof(md));
    md.handle = cd.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0)
        goto fail;
    uint8_t *mem = mmap(NULL, cd.size, PROT_READ | PROT_WRITE,
                        MAP_SHARED, fd, md.offset);
    if (mem == MAP_FAILED) goto fail;
    struct drm_mode_fb_cmd2 f;
    memset(&f, 0, sizeof(f));
    f.width = cd.width;
    f.height = cd.height;
    f.pixel_format = DRM_FORMAT_XRGB8888;
    f.handles[0] = cd.handle;
    f.pitches[0] = cd.pitch;
    if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0)
        goto fail;
    struct drm_mode_crtc crt;
    memset(&crt, 0, sizeof(crt));
    crt.crtc_id = crtc_id;
    crt.fb_id = f.fb_id;
    crt.set_connectors_ptr = (uint64_t)(uintptr_t)&conn_id;
    crt.count_connectors = 1;
    crt.mode_valid = 1;
    crt.mode = mode;
    if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crt) < 0)
        goto fail;

    fb.fd = fd;
    fb.mem = mem;
    fb.w = cd.width;
    fb.h = cd.height;
    fb.stride = cd.pitch;
    fb.len = cd.size;
    fb.bpp = 32;
    fb.rgb565 = 0;
    fb.drm = 1;
    fb.drm_fb_id = f.fb_id;
    backlight_on();
    return 0;
fail:
    fprintf(stderr, "nova-boot: drm init failed: %s\n", strerror(errno));
    close(fd);
    return -2;
}

static int fb_init(void)
{
    fb.fd = open("/dev/fb0", O_RDWR);
    if (fb.fd >= 0) {
        struct fb_var_screeninfo var;
        struct fb_fix_screeninfo fix;
        if (ioctl(fb.fd, FBIOGET_VSCREENINFO, &var) == 0 &&
            ioctl(fb.fd, FBIOGET_FSCREENINFO, &fix) == 0) {
            fb.w = var.xres;
            fb.h = var.yres;
            fb.bpp = var.bits_per_pixel;
            fb.stride = fix.line_length;
            fb.len = fix.smem_len;
            fb.rgb565 = (fb.bpp == 16);
            fb.mem = mmap(NULL, fb.len, PROT_READ | PROT_WRITE,
                          MAP_SHARED, fb.fd, 0);
            if (fb.mem != MAP_FAILED && (fb.bpp == 32 || fb.bpp == 16)) {
                ioctl(fb.fd, FBIOBLANK, 0);
                backlight_on();
                return 0;
            }
        }
        close(fb.fd);
        fb.fd = -1;
    }
    return drm_init();
}

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int write_ppm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", fb.w, fb.h);
    unsigned char *row = (unsigned char *)malloc((size_t)fb.w * 3);
    if (!row) { fclose(f); return -1; }
    for (int y = 0; y < fb.h; y++) {
        for (int x = 0; x < fb.w; x++) {
            uint32_t v = get_px(x, y);
            row[x * 3 + 0] = (unsigned char)((v >> 16) & 0xff);
            row[x * 3 + 1] = (unsigned char)((v >> 8) & 0xff);
            row[x * 3 + 2] = (unsigned char)(v & 0xff);
        }
        fwrite(row, 1, (size_t)fb.w * 3, f);
    }
    free(row);
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    const char *font_path = NOVA_BOOT_FONT;
    const char *fallback_path = NOVA_BOOT_FALLBACK_FONT;
    const char *log_path = "/run/boot-log";
    const char *st_prefix = "/run/boot-st.";
    const char *ready_path = "/run/boot-ready";
    const char *preview = NULL;
    const char *pm = NULL, *pw = NULL, *pf = NULL;
    long ptime = 1250;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--font") && i + 1 < argc) font_path = argv[++i];
        else if (!strcmp(argv[i], "--fallback-font") && i + 1 < argc)
            fallback_path = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) log_path = argv[++i];
        else if (!strcmp(argv[i], "--status-prefix") && i + 1 < argc) st_prefix = argv[++i];
        else if (!strcmp(argv[i], "--ready") && i + 1 < argc) ready_path = argv[++i];
        else if (!strcmp(argv[i], "--preview") && i + 1 < argc) preview = argv[++i];
        else if (!strcmp(argv[i], "--preview-mobile") && i + 1 < argc) pm = argv[++i];
        else if (!strcmp(argv[i], "--preview-wifi") && i + 1 < argc) pw = argv[++i];
        else if (!strcmp(argv[i], "--preview-fw") && i + 1 < argc) pf = argv[++i];
        else if (!strcmp(argv[i], "--preview-time-ms") && i + 1 < argc)
            ptime = atol(argv[++i]);
    }
    if (font_load(font_path, fallback_path) != 0) {
        /* Without the Ubuntu font keep booting: /init ignores our exit. */
        return 1;
    }

    if (preview) {
        fb.w = 1080;
        fb.h = 2340;
        fb.stride = fb.w * 4;
        fb.mem = (uint8_t *)malloc((size_t)fb.stride * fb.h);
        if (!fb.mem) return 1;
        fb.bpp = 32;
        fb.len = (size_t)fb.stride * fb.h;
        if (pm) snprintf(st_mobile, sizeof(st_mobile), "%s", pm);
        if (pw) snprintf(st_wifi, sizeof(st_wifi), "%s", pw);
        if (pf) snprintf(st_fw, sizeof(st_fw), "%s", pf);
        read_log(log_path);
        if (nlog <= 0) seed_log();
        g_scale = (float)fb.w / 360.0f;
        build_bg();
        render(ptime);
        int rc = write_ppm(preview);
        if (rc != 0) fprintf(stderr, "nova-boot: cannot write %s: %s\n",
                             preview, strerror(errno));
        free(fb.mem);
        free(bg_buf);
        return rc == 0 ? 0 : 1;
    }

    if (fb_init() != 0) {
        fprintf(stderr, "nova-boot: no framebuffer/DRM\n");
        return 1;
    }
    g_scale = (float)fb.w / 360.0f;
    build_bg();
    read_log(log_path);
    read_status(st_prefix);
    render(now_ms());
    ui_present();

    long last_draw = now_ms();
    while (1) {
        long now = now_ms();
        int changed = read_log(log_path);
        changed |= read_status(st_prefix);
        if (access(ready_path, F_OK) == 0) {
            changed |= read_log(log_path);
            changed |= read_status(st_prefix);
            render(now);
            ui_present();
            usleep(120 * 1000);
            break;
        }
        if (changed || now - last_draw >= 80) {
            render(now);
            ui_present();
            last_draw = now;
        }
        usleep(50 * 1000);
    }
    return 0;
}
