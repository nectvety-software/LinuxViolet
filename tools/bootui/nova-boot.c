/* novalinux boot terminal - black-background terminal shown by /init before
 * the VQE shell takes over.  It renders the /run/boot-log stream (connection
 * bring-up + /usr/bin/nova-drives HAL compatibility checks) with ANSI-like
 * severity colors, then exits when /run/boot-ready appears.
 *
 * The framebuffer is double-buffered through DRM/KMS dumb buffers and updated
 * with atomic page flips + vblank wait, so log updates never tear or flicker
 * while the display is scanning out.
 *
 * Device mode:
 *   /usr/bin/nova-boot
 *     reads /run/boot-log, /run/boot-st.{mobile,wifi,fw}, exits when
 *     /run/boot-ready appears.
 * Host preview (no DRM):
 *   nova-boot --preview out.ppm --log sample.log --font fonts/DejaVuSansMono.ttf
 *     [--preview-mobile ok|loading|warn] [--preview-wifi ...]
 *     [--preview-fw ...] [--preview-ready] [--preview-time-ms 1200]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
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
#define NOVA_BOOT_FONT "/usr/share/fonts/DejaVuSansMono.ttf"
#endif
#ifndef NOVA_BOOT_FALLBACK_FONT
#define NOVA_BOOT_FALLBACK_FONT "/usr/share/fonts/Roboto.ttf"
#endif

/* Terminal palette on a pure black background. */
#define COL_BG     0x000000u
#define COL_TEXT   0xDCE3EAu
#define COL_BRIGHT 0xF5F7FAu
#define COL_DIM    0x7D8896u
#define COL_LINE   0x2A323Cu
#define COL_GREEN  0x4ADE80u
#define COL_YELLOW 0xFBBF24u
#define COL_RED    0xFF6B6Bu
#define COL_CYAN   0x5BC0EBu
#define COL_ORANGE 0xE95420u

#define MAX_LOG_LINES 96
#define LOG_LINE_LEN  256

/* Slow "hacker terminal" reveal pacing: a line is typed 24 characters per
 * 24 ms tick, then held for 45 ms before the next line starts. */
#define TYPE_TICK_MS        24
#define TYPE_CHARS_PER_TICK 24
#define LINE_PAUSE_MS       45

/* ---------- framebuffer ---------- */
static struct {
    int fd, w, h, bpp, stride, rgb565, drm, dbl;
    uint8_t *mem;
    uint8_t *mem2;
    size_t len;
    uint32_t drm_fb_id;
    uint32_t drm_fb_id2;
    uint32_t crtc_id;
} fb;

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
        for (int j = 0; j < h; j++) {
            uint32_t *row = (uint32_t *)(fb.mem + (size_t)(y + j) * fb.stride) + x;
            for (int i = 0; i < w; i++) row[i] = 0xFF000000u | rgb;
        }
    } else {
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++)
                blend_px(x + i, y + j, rgb, alpha);
    }
}

static void clear_screen(void)
{
    for (int y = 0; y < fb.h; y++) {
        if (fb.rgb565) {
            memset(fb.mem + (size_t)y * fb.stride, 0, (size_t)fb.w * 2);
        } else {
            /* XRGB8888: the X byte is ignored by DRM scanout; zero is black. */
            memset(fb.mem + (size_t)y * fb.stride, 0, (size_t)fb.w * 4);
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
#define GLYPH_CACHE 1024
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
    /* DejaVu Sans Mono covers Vietnamese, but keep Roboto as a per-glyph
     * fallback for any precomposed glyph the mono face lacks. */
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
static void draw_text(int x, int y, int px, uint32_t rgb,
                      const char *str, int alpha)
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
                    blend_px(x + g->xoff + i, baseline + g->yoff + j, rgb, a);
                }
            }
        }
        x += g->adv;
    }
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
static int reveal_line;          /* lines completely revealed */
static size_t reveal_bytes;      /* bytes of log_lines[reveal_line] typed */
static long reveal_last_tick;
static long reveal_line_done_at;
static char st_mobile[16] = "loading";
static char st_wifi[16] = "loading";
static char st_fw[16] = "loading";
static long last_log_sig = -1;

static void seed_log(void)
{
    static const char *seed[] = {
        "[INFO] Khởi động NovaLinux cho violet",
        "[INFO] Đang chờ nhật ký khởi động...",
    };
    nlog = 0;
    for (size_t i = 0; i < sizeof(seed) / sizeof(seed[0]); i++)
        snprintf(log_lines[nlog++], LOG_LINE_LEN, "%s", seed[i]);
}

static int read_log(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    long sig = (long)st.st_mtime ^ ((long)st.st_size << 13) ^ (long)st.st_ino;
    if (sig == last_log_sig) return 0;
    last_log_sig = sig;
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
        int rewritten = (nlog == 0 || n < nlog ||
                         strcmp(log_lines[0], tmp[0]) != 0);
        memcpy(log_lines, tmp, sizeof(tmp[0]) * (size_t)n);
        nlog = n;
        if (rewritten) {
            reveal_line = 0;
            reveal_bytes = 0;
            reveal_last_tick = 0;
            reveal_line_done_at = 0;
        }
    }
    return 1;
}

static size_t utf8_advance_chars(const char *s, size_t off, int chars)
{
    size_t len = strlen(s);
    while (chars > 0 && off < len) {
        unsigned char c = (unsigned char)s[off];
        size_t n = 1;
        if ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        if (off + n > len) n = len - off;
        off += n;
        chars--;
    }
    return off;
}

/* Advance the typewriter reveal by one step. Returns non-zero if the
 * visible output changed (so the caller should repaint). */
static int reveal_advance(long now_ms)
{
    if (reveal_line >= nlog) return 0;
    const char *line = log_lines[reveal_line];
    size_t len = strlen(line);
    if (reveal_bytes < len) {
        if (!reveal_last_tick || now_ms - reveal_last_tick >= TYPE_TICK_MS) {
            reveal_last_tick = now_ms;
            reveal_bytes = utf8_advance_chars(line, reveal_bytes,
                                              TYPE_CHARS_PER_TICK);
            if (reveal_bytes >= len)
                reveal_line_done_at = now_ms;
            return 1;
        }
        return 0;
    }
    if (!reveal_line_done_at)
        reveal_line_done_at = now_ms;
    if (now_ms - reveal_line_done_at >= LINE_PAUSE_MS) {
        reveal_line++;
        reveal_bytes = 0;
        reveal_line_done_at = 0;
        reveal_last_tick = now_ms;
        return 1;
    }
    return 0;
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

static int status_state(const char *s)
{
    if (!strcmp(s, "ok")) return 1;
    if (!strcmp(s, "warn")) return 2;
    return 0;
}

static uint32_t status_color(int kind)
{
    if (kind == 1) return COL_GREEN;
    if (kind == 2) return COL_RED;
    return COL_YELLOW;
}

static const char *status_label(const char *s)
{
    if (!strcmp(s, "ok")) return "OK";
    if (!strcmp(s, "warn")) return "LỖI";
    return "ĐANG...";
}

/* Map a log prefix to (color, marker length). */
static uint32_t log_marker_color(const char *line, int *prefix_len)
{
    if (!strncmp(line, "[ OK ]", 6)) { *prefix_len = 6; return COL_GREEN; }
    if (!strncmp(line, "[WARN]", 6)) { *prefix_len = 6; return COL_YELLOW; }
    if (!strncmp(line, "[FAIL]", 6)) { *prefix_len = 6; return COL_RED; }
    if (!strncmp(line, "[DEF ]", 6)) { *prefix_len = 6; return COL_CYAN; }
    if (!strncmp(line, "[INFO]", 6)) { *prefix_len = 6; return COL_DIM; }
    *prefix_len = 0;
    return COL_TEXT;
}

static void draw_log_line(int x, int y, int px, const char *line, int maxw,
                          size_t upto, int cursor)
{
    char part[LOG_LINE_LEN];
    size_t len = strlen(line);
    if (upto > len) upto = len;
    if (upto >= sizeof(part)) upto = sizeof(part) - 1;
    memcpy(part, line, upto);
    part[upto] = 0;

    char buf[LOG_LINE_LEN];
    int avail = maxw - (cursor ? px / 2 + 4 : 0);
    if (avail < 10) avail = maxw;
    truncate_text(part, px, avail, buf, sizeof(buf));
    int plen = 0;
    uint32_t mcol = log_marker_color(buf, &plen);
    if (plen > 0) {
        char tag[16];
        snprintf(tag, sizeof(tag), "%.*s", plen, buf);
        draw_text(x, y, px, mcol, tag, 255);
        int tw = text_width(tag, px);
        const char *rest = buf + plen;
        uint32_t tcol = mcol == COL_DIM ? COL_DIM : COL_TEXT;
        if (*rest)
            draw_text(x + tw, y, px, tcol, rest, 230);
    } else {
        draw_text(x, y, px, COL_TEXT, buf, 230);
    }
    if (cursor) {
        int tw = text_width(buf, px);
        int cw = px / 2;
        if (cw < 4) cw = 4;
        int ch = px - px / 6;
        int cx = x + tw + 3;
        if (cx + cw > x + maxw) cx = x + maxw - cw;
        if (cx < x) cx = x;
        fill_rect(cx, y + px / 6, cw, ch, COL_GREEN, 240);
    }
}

/* ---------- render ---------- */
static void render(int ready)
{
    clear_screen();
    int mx = S(14.0f);
    int maxw = fb.w - 2 * mx;
    int header_font = S(10.0f);
    int header_h = S(17.0f);
    int header_y = S(15.0f);
    int div_y = header_y + header_h + S(4.0f);

    /* Terminal header. */
    const char *prompt = "nova@violet:~$ ";
    const char *cmd = "nova-boot --check-drivers";
    draw_text(mx, header_y, header_font, COL_GREEN, prompt, 255);
    int px0 = mx + text_width(prompt, header_font);
    draw_text(px0, header_y, header_font, COL_BRIGHT, cmd, 255);
    int px1 = px0 + text_width(cmd, header_font);
    const char *tagline = "  · NovaLinux terminal · SM6150";
    if (px1 + text_width(tagline, header_font) < fb.w - mx)
        draw_text(px1, header_y, header_font, COL_DIM, tagline, 210);
    fill_rect(mx, div_y, maxw, 1, COL_LINE, 255);

    /* Footer geometry. */
    int footer_font = S(8.8f);
    int footer_div_y = fb.h - S(34.0f);
    int footer_y = footer_div_y + S(5.0f);
    int log_top = div_y + S(6.0f);
    int log_bottom = footer_div_y - S(4.0f);
    int log_font = S(9.3f);
    int line_h = S(15.5f);
    int max_lines = (log_bottom - log_top) / line_h;
    if (max_lines < 1) max_lines = 1;

    int typing = (reveal_line < nlog);
    int visible_total = reveal_line + (typing ? 1 : 0);
    if (visible_total > nlog) visible_total = nlog;
    if (nlog <= 0) {
        draw_text(mx, log_top, log_font, COL_DIM,
                  "Đang chờ nhật ký khởi động...", 220);
    } else if (visible_total > 0) {
        int first = visible_total > max_lines ? visible_total - max_lines : 0;
        for (int i = first; i < visible_total; i++) {
            int y = log_top + (i - first) * line_h;
            if (y + line_h > log_bottom + line_h) break;
            if (i < reveal_line) {
                draw_log_line(mx, y, log_font, log_lines[i], maxw,
                              strlen(log_lines[i]), 0);
            } else {
                draw_log_line(mx, y, log_font, log_lines[i], maxw,
                              reveal_bytes, 1);
            }
        }
    }

    fill_rect(mx, footer_div_y, maxw, 1, COL_LINE, 255);

    /* Connection / boot-status footer. */
    int x = mx;
    const char *pre = "kết nối  ";
    draw_text(x, footer_y, footer_font, COL_DIM, pre, 220);
    x += text_width(pre, footer_font);

    static const char *names[3] = { "modem ", "wifi ", "firmware " };
    const char *vals[3] = { st_mobile, st_wifi, st_fw };
    for (int i = 0; i < 3; i++) {
        if (i > 0) {
            draw_text(x, footer_y, footer_font, COL_DIM, "· ", 200);
            x += text_width("· ", footer_font);
        }
        draw_text(x, footer_y, footer_font, COL_DIM, names[i], 220);
        x += text_width(names[i], footer_font);
        draw_text(x, footer_y, footer_font,
                  status_color(status_state(vals[i])),
                  status_label(vals[i]), 255);
        x += text_width(status_label(vals[i]), footer_font);
    }

    const char *done = ready ? "[ OK ] Hoàn tất" : "Đang khởi động...";
    uint32_t done_col = ready ? COL_GREEN : COL_YELLOW;
    int dw = text_width(done, footer_font);
    int dx = fb.w - mx - dw;
    if (dx > x + S(8.0f))
        draw_text(dx, footer_y, footer_font, done_col, done, 255);
}

/* ---------- DRM / fb setup ---------- */
static void wait_vblank(void)
{
    union drm_wait_vblank vbl;
    memset(&vbl, 0, sizeof(vbl));
    vbl.request.type = _DRM_VBLANK_RELATIVE;
    vbl.request.sequence = 1;
    (void)ioctl(fb.fd, DRM_IOCTL_WAIT_VBLANK, &vbl);
}

static void ui_present(void)
{
    if (!fb.drm) return;
    if (fb.dbl) {
        static int reported;
        struct drm_mode_crtc_page_flip pf;
        int rc = -1;
        memset(&pf, 0, sizeof(pf));
        pf.crtc_id = fb.crtc_id;
        pf.fb_id = fb.drm_fb_id;
        /* A flip already queued makes the next one fail with EBUSY. */
        for (int try = 0; try < 12; try++) {
            rc = ioctl(fb.fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf);
            if (rc == 0 || errno != EBUSY)
                break;
            usleep(2000);
        }
        if (!reported) {
            reported = 1;
            fprintf(stderr, "nova-boot: drm %dx%d double=%d flip=%s\n",
                    fb.w, fb.h, fb.dbl, rc == 0 ? "ok" : strerror(errno));
        }
        if (rc == 0) {
            uint8_t *m = fb.mem;
            fb.mem = fb.mem2;
            fb.mem2 = m;
            uint32_t id = fb.drm_fb_id;
            fb.drm_fb_id = fb.drm_fb_id2;
            fb.drm_fb_id2 = id;
            /* Wait for the flip to commit before drawing into what is still
             * the scanned-out page; otherwise a fast redraw flickers. */
            wait_vblank();
            return;
        }
        /* Page flips unavailable: copy the back page to the front page. */
        if (fb.mem2 && fb.len) {
            memcpy(fb.mem2, fb.mem, fb.len);
            struct drm_mode_fb_dirty_cmd d;
            memset(&d, 0, sizeof(d));
            d.fb_id = fb.drm_fb_id2;
            (void)ioctl(fb.fd, DRM_IOCTL_MODE_DIRTYFB, &d);
            return;
        }
    }
    struct drm_mode_fb_dirty_cmd d;
    memset(&d, 0, sizeof(d));
    d.fb_id = fb.drm_fb_id;
    (void)ioctl(fb.fd, DRM_IOCTL_MODE_DIRTYFB, &d);
}

static void fill_dumb(uint8_t *mem, int pitch, int w, int h, uint32_t rgb)
{
    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)(mem + (size_t)y * pitch);
        for (int x = 0; x < w; x++) row[x] = 0xFF000000u | rgb;
    }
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

    /* Second dumb buffer for flicker-free page flips. */
    struct drm_mode_create_dumb cd2;
    struct drm_mode_fb_cmd2 f2;
    uint8_t *mem2 = NULL;
    memset(&cd2, 0, sizeof(cd2));
    memset(&f2, 0, sizeof(f2));
    cd2.width = mode.hdisplay;
    cd2.height = mode.vdisplay;
    cd2.bpp = 32;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd2) == 0) {
        struct drm_mode_map_dumb md2;
        memset(&md2, 0, sizeof(md2));
        md2.handle = cd2.handle;
        if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md2) == 0) {
            mem2 = mmap(NULL, cd2.size, PROT_READ | PROT_WRITE,
                        MAP_SHARED, fd, md2.offset);
            if (mem2 == MAP_FAILED) mem2 = NULL;
        }
        if (mem2) {
            f2.width = cd2.width;
            f2.height = cd2.height;
            f2.pixel_format = DRM_FORMAT_XRGB8888;
            f2.handles[0] = cd2.handle;
            f2.pitches[0] = cd2.pitch;
            if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f2) < 0) {
                munmap(mem2, cd2.size);
                mem2 = NULL;
            }
        }
    }

    /* Both pages start black so the modeset never flashes a white frame. */
    fill_dumb(mem, cd.pitch, cd.width, cd.height, COL_BG);
    if (mem2) fill_dumb(mem2, cd2.pitch, cd2.width, cd2.height, COL_BG);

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
    fb.w = cd.width;
    fb.h = cd.height;
    fb.stride = cd.pitch;
    fb.len = cd.size;
    fb.bpp = 32;
    fb.rgb565 = 0;
    fb.drm = 1;
    fb.crtc_id = crtc_id;
    if (mem2) {
        /* Buffer f.fb_id is displayed; draw into mem2/f2 first. */
        fb.dbl = 1;
        fb.mem = mem2;
        fb.drm_fb_id = f2.fb_id;
        fb.mem2 = mem;
        fb.drm_fb_id2 = f.fb_id;
    } else {
        fb.dbl = 0;
        fb.mem = mem;
        fb.drm_fb_id = f.fb_id;
        fb.mem2 = NULL;
        fb.drm_fb_id2 = 0;
    }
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
    int pready = 0;
    (void)argc;
    (void)argv;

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
        else if (!strcmp(argv[i], "--preview-ready")) pready = 1;
        else if (!strcmp(argv[i], "--preview-time-ms") && i + 1 < argc)
            (void)argv[++i];
    }
    if (font_load(font_path, fallback_path) != 0) {
        /* Without the terminal font keep booting: /init ignores our exit. */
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
        reveal_line = nlog;
        reveal_bytes = 0;
        g_scale = (float)fb.w / 360.0f;
        int ready = pready ||
            (pm && pw && pf && !strcmp(pm, "ok") &&
             !strcmp(pw, "ok") && !strcmp(pf, "ok"));
        render(ready);
        int rc = write_ppm(preview);
        if (rc != 0) fprintf(stderr, "nova-boot: cannot write %s: %s\n",
                             preview, strerror(errno));
        free(fb.mem);
        return rc == 0 ? 0 : 1;
    }

    if (fb_init() != 0) {
        fprintf(stderr, "nova-boot: no framebuffer/DRM\n");
        return 1;
    }
    g_scale = (float)fb.w / 360.0f;
    read_log(log_path);
    read_status(st_prefix);
    int ready = access(ready_path, F_OK) == 0;
    render(ready && reveal_line >= nlog);
    ui_present();

    int final_shown = 0;
    while (1) {
        long now = now_ms();
        int changed = read_log(log_path);
        changed |= read_status(st_prefix);
        if (access(ready_path, F_OK) == 0)
            ready = 1;
        if (reveal_advance(now))
            changed = 1;
        int done = ready && reveal_line >= nlog;
        if (changed || (done && !final_shown)) {
            render(done);
            ui_present();
            if (done) final_shown = 1;
        }
        if (final_shown) {
            /* Keep the final frame on screen before handing DRM over. */
            usleep(250 * 1000);
            break;
        }
        usleep(20 * 1000);
    }
    return 0;
}
