#define _DEFAULT_SOURCE 1
#include "host_shim.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "nova-home-indicator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Private stb_truetype copy (static linkage) so host previews exercise the
 * real nova-kb.c drawing calls with TTF text and Material Icons. */
#ifndef STBTT_DEF
#define STBTT_DEF static
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "vendor/stb_truetype.h"

struct nv_theme_t;
const struct nv_theme_t *nv_theme(void);
void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb);
uint32_t nv_mix(uint32_t a, uint32_t b, int t);
int nv_textw(int s, const char *str);
void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp);

static uint32_t *pixels;
static struct nv_fb FB;
static int rotation_deg;

int nv_ui_init(void)
{
    if(!pixels) {
        FB.w = 1080;
        FB.h = 2340;
        if(getenv("NOVA_HOST_LAND") && atoi(getenv("NOVA_HOST_LAND"))) {
            FB.w = 2340;
            FB.h = 1080;
            rotation_deg = 90;
        }
        FB.bpp = 32;
        FB.stride = FB.w * 4;
        FB.len = (size_t)FB.stride * (size_t)FB.h;
        pixels = (uint32_t *)calloc(1, FB.len);
        if(!pixels) return -1;
    }
    FB.mem = (uint8_t *)pixels;
    return 0;
}

void nv_ui_release(void) { }

const struct nv_fb *nv_fb(void) { return &FB; }

void gal_fb(gal_fb_t *out)
{
    if (!out) return;
    out->mem = FB.mem;
    out->w = FB.w;
    out->h = FB.h;
    out->stride = FB.bpp > 0 ? (int32_t)(FB.stride / (FB.bpp / 8)) : FB.w;
}

#ifdef NOVA_HOST_SDL
/* host_sdl.c: interactive window backend (SDL2). */
void nv_present_sdl(void);
int  nv_poll_sdl(int *x, int *y);
void nv_wait_sdl(int ms);
#endif

void nv_present(void)
{
#ifdef NOVA_HOST_SDL
    nv_present_sdl();
    return;
#else
    if(FB.mem && FB.w > 0 && FB.h > 0) {
        nv_hi_config_t hc;
        nv_hi_config_default(&hc);
        nv_hi_draw_fb(FB.mem, FB.w, FB.h, FB.stride, 0, &hc);
    }
    const char *shot = getenv("NOVA_SHOT");
    if(!shot) return;
    const char *skip_s = getenv("NOVA_SHOT_SKIP");
    if(skip_s && *skip_s) {
        static int presents;
        int skip = atoi(skip_s);
        if(presents++ < skip) return;
    }

    FILE *f = fopen(shot, "wb");
    if(!f) return;
    fprintf(f, "P6\n%d %d\n255\n", FB.w, FB.h);
    for(int y = 0; y < FB.h; y++) {
        const uint32_t *row = (const uint32_t *)(FB.mem + (size_t)y * (size_t)FB.stride);
        for(int x = 0; x < FB.w; x++) {
            uint32_t v = row[x];
            unsigned char rgb[3] = {
                (unsigned char)((v >> 16) & 0xFF),
                (unsigned char)((v >> 8) & 0xFF),
                (unsigned char)(v & 0xFF)
            };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    exit(0);
#endif
}

void nv_backlight(int level) { (void)level; }

int nv_poll(int *x, int *y)
{
#ifdef NOVA_HOST_SDL
    return nv_poll_sdl(x, y);
#else
    (void)x;
    (void)y;
    return 0;
#endif
}

int nv_wait(int ms)
{
#ifdef NOVA_HOST_SDL
    nv_wait_sdl(ms);
    return 0;
#else
    usleep((useconds_t)ms * 1000);
    return 0;
#endif
}

int nv_gesture_kind(void) { return NV_GESTURE_NONE; }

int nv_gesture_strip_height(void) { return 170; }
int nv_back_strip_width(void) { return 90; }
int nv_status_strip_height(void) { return 150; }

void nv_capture_region(int x, int y, int w, int h)
{
    (void)x; (void)y; (void)w; (void)h;
}

void nv_capture_long_press(int on)
{
    (void)on;
}

void nv_capture_down_event(int on)
{
    (void)on;
}

void nv_drag_origin(int *x, int *y)
{
    if(x) *x = 0;
    if(y) *y = 0;
}

void nv_drag_velocity(int *x, int *y)
{
    if(x) *x = 0;
    if(y) *y = 0;
}

int nv_read_int(const char *path, int def)
{
    FILE *f = fopen(path, "r");
    if(!f) return def;
    int v = def;
    if(fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}

int nv_read_str(const char *path, char *buf, int len)
{
    if(!buf || len <= 0) return 0;
    buf[0] = 0;
    FILE *f = fopen(path, "r");
    if(!f) return 0;
    if(!fgets(buf, len, f)) buf[0] = 0;
    fclose(f);
    char *nl = strchr(buf, '\n');
    if(nl) *nl = 0;
    return (int)strlen(buf);
}

/* ---------- font customization (mirror of nova-ui.c) ---------- */
#define HOST_FONT_FAMILY_FILE "/opt/state/font_family"
#define HOST_FONT_WEIGHT_FILE "/opt/state/font_weight"
#define HOST_FONT_ITALIC_FILE "/opt/state/font_italic"

static const struct { const char *label, *file; } host_families[] = {
    { "Roboto", "Roboto.ttf" },
    { "Montserrat", "Montserrat-Medium.ttf" },
    { "Ubuntu", "Ubuntu.ttf" },
    { "DejaVu Mono", "DejaVuSansMono.ttf" },
};
#define HOST_NFAMILIES ((int)(sizeof(host_families) / sizeof(host_families[0])))

int nv_font_family_count(void) { return HOST_NFAMILIES; }

const char *nv_font_family_label(int i)
{
    if(i < 0 || i >= HOST_NFAMILIES) i = 0;
    return host_families[i].label;
}

const char *nv_font_family_path(int i)
{
    static char buf[256];
    if(i < 0 || i >= HOST_NFAMILIES) i = 0;
    const char *env = getenv("NOVA_FONT_FAMILY");
    if(env && *env) i = atoi(env) % HOST_NFAMILIES;
    const char *dir = getenv("NOVA_FONT_DIR");
    if(dir && *dir) {
        snprintf(buf, sizeof(buf), "%s/%s", dir, host_families[i].file);
        if(access(buf, R_OK) == 0) return buf;
    }
    if(i == 0) {
        const char *p = getenv("NOVA_FONT_FILE");
        if(p && *p) return p;
    }
    snprintf(buf, sizeof(buf), "/usr/share/fonts/%s", host_families[i].file);
    return buf;
}

int nv_font_family_index(void)
{
    const char *env = getenv("NOVA_FONT_FAMILY");
    if(env && *env) return atoi(env) % HOST_NFAMILIES;
    return nv_read_int(HOST_FONT_FAMILY_FILE, 0) % HOST_NFAMILIES;
}

void nv_font_family_set(int i)
{
    FILE *f = fopen(HOST_FONT_FAMILY_FILE, "w");
    if(f) { fprintf(f, "%d\n", i); fclose(f); }
}

int nv_font_weight(void)
{
    const char *env = getenv("NOVA_FONT_WEIGHT");
    int w = env && *env ? atoi(env) : nv_read_int(HOST_FONT_WEIGHT_FILE, 0);
    return w < 0 ? 0 : w > 2 ? 2 : w;
}

void nv_font_weight_set(int w)
{
    FILE *f = fopen(HOST_FONT_WEIGHT_FILE, "w");
    if(f) { fprintf(f, "%d\n", w); fclose(f); }
}

int nv_font_italic(void)
{
    const char *env = getenv("NOVA_FONT_ITALIC");
    int on = env && *env ? atoi(env) : nv_read_int(HOST_FONT_ITALIC_FILE, 0);
    return on ? 1 : 0;
}

void nv_font_italic_set(int on)
{
    FILE *f = fopen(HOST_FONT_ITALIC_FILE, "w");
    if(f) { fprintf(f, "%d\n", on ? 1 : 0); fclose(f); }
}

void nv_font_reset(void)
{
    unlink(HOST_FONT_FAMILY_FILE);
    unlink(HOST_FONT_WEIGHT_FILE);
    unlink(HOST_FONT_ITALIC_FILE);
}

/* True Tone: host preview reads env overrides first, then the state files. */
int nv_true_tone_enabled(void)
{
    const char *e = getenv("NOVA_TRUE_TONE");
    if(e && *e) return atoi(e) ? 1 : 0;
    return nv_read_int("/opt/state/true_tone", 0) ? 1 : 0;
}

void nv_true_tone_set(int on)
{
    FILE *f = fopen("/opt/state/true_tone", "w");
    if(f) { fprintf(f, "%d\n", on ? 1 : 0); fclose(f); }
}

int nv_ambient_lux(void)
{
    const char *e = getenv("NOVA_AMBIENT_LUX");
    if(e && *e) return atoi(e);
    return nv_read_int("/opt/state/ambient_lux", -1);
}

void nv_set_rotation(int deg) { rotation_deg = deg % 360; }
int nv_rotation(void) { return rotation_deg; }

/* Shared nova-ui.h drawing primitives implemented over the host pixel
 * buffer so real components (nova-kb.c, etc.) render unmodified on host.
 * Palette values mirror nova-ui.c theme_dark / theme_light. */
int nv_theme_is_dark(void);
int nv_font_scale_percent(void);

struct nv_theme_t {
    uint32_t bg, surface, surface_hi, surface_lo, border, divider;
    uint32_t text, text2, text3;
    uint32_t accent, accent_hi, accent_soft, on_accent;
    uint32_t danger, warn, success, info, scrim;
    int dark;
};

static struct nv_theme_t host_theme_dark = {
    .bg = 0x0f1317, .surface = 0x171c22, .surface_hi = 0x20262e,
    .surface_lo = 0x0b0e12, .border = 0x2c353f, .divider = 0x232b34,
    .text = 0xf2f5f7, .text2 = 0xa7b3be, .text3 = 0x71808c,
    .accent = 0x2bb095, .accent_hi = 0x43cfb2, .accent_soft = 0x14352f,
    .on_accent = 0x032019, .danger = 0xff5d5d, .warn = 0xf3b34d,
    .success = 0x37c994, .info = 0x4cb8ff, .scrim = 0x07090c,
    .dark = 1,
};
static struct nv_theme_t host_theme_light = {
    .bg = 0xf4f6f7, .surface = 0xffffff, .surface_hi = 0xeef2f4,
    .surface_lo = 0xe6ebee, .border = 0xcfd9e0, .divider = 0xdae2e8,
    .text = 0x151f29, .text2 = 0x53626e, .text3 = 0x83919c,
    .accent = 0x128f79, .accent_hi = 0x2bb095, .accent_soft = 0xd8efe9,
    .on_accent = 0xffffff, .danger = 0xd64040, .warn = 0xa87312,
    .success = 0x148a5d, .info = 0x0f7cc7, .scrim = 0xdfe6ea,
    .dark = 0,
};

const struct nv_theme_t *nv_theme(void)
{
    return nv_theme_is_dark() ? &host_theme_dark : &host_theme_light;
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

static void host_blend(int x, int y, uint32_t rgb, int a)
{
    if (a <= 0 || x < 0 || y < 0 || x >= FB.w || y >= FB.h)
        return;
    if (a > 255) a = 255;
    uint32_t *p = (uint32_t *)(FB.mem + (size_t)y * (size_t)FB.stride) + x;
    *p = nv_mix(*p & 0xffffff, rgb & 0xffffff, a);
}

void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
    if (w <= 0 || h <= 0 || !FB.mem) return;
    int x0 = x < 0 ? 0 : x, x1 = x + w > FB.w ? FB.w : x + w;
    int y0 = y < 0 ? 0 : y, y1 = y + h > FB.h ? FB.h : y + h;
    rgb &= 0xffffff;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = (uint32_t *)(FB.mem + (size_t)yy * (size_t)FB.stride);
        for (int xx = x0; xx < x1; xx++) row[xx] = rgb;
    }
}

static int host_rr_sqrt(int v)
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

static int host_rr_inset(int dy, int h, int r)
{
    if (r < 1) return 0;
    int d = dy < r ? r - dy : (dy >= h - r ? dy - (h - r) + 1 : 0);
    if (d <= 0) return 0;
    return r - host_rr_sqrt(r * r - d * d);
}

void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb)
{
    if (w <= 0 || h <= 0) return;
    if (r < 0) r = 0;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int j = 0; j < h; j++) {
        int inset = host_rr_inset(j, h, r);
        nv_fill(x + inset, y + j, w - 2 * inset, 1, rgb);
    }
}

void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb)
{
    if (w <= 0 || h <= 0 || t <= 0) return;
    for (int j = 0; j < h; j++) {
        int inset = host_rr_inset(j, h, r);
        int rw = w - 2 * inset;
        if (rw <= 0) continue;
        if (j < t || j >= h - t) {
            nv_fill(x + inset, y + j, rw, 1, rgb);
        } else {
            nv_fill(x + inset, y + j, t, 1, rgb);
            nv_fill(x + inset + rw - t, y + j, t, 1, rgb);
        }
    }
}

/* stb_truetype text helpers mirroring nova-ui.c's ttf_px / advance / blend. */
static unsigned char *host_ttf_data;
static stbtt_fontinfo host_ttf;
static int host_ttf_state;
static stbtt_fontinfo host_icon_ttf;
static unsigned char *host_icon_data;
static int host_icon_state;

static int host_utf8_next(const char **pp)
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

static unsigned char *host_read_file(const char *path)
{
    if (!path || !*path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 8 * 1024 * 1024) { fclose(f); return NULL; }
    unsigned char *buf = (unsigned char *)malloc((size_t)len);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)len, f);
    fclose(f);
    if (got != (size_t)len) { free(buf); return NULL; }
    return buf;
}

static int host_ttf_load(void)
{
    if (host_ttf_state) return host_ttf_state > 0;
    host_ttf_state = -1;
    const char *path = nv_font_family_path(nv_font_family_index());
    host_ttf_data = host_read_file(path);
    if (!host_ttf_data) {
        path = getenv("NOVA_FONT_FILE");
        if (!path || !*path) path = NOVA_FONT_FILE;
        host_ttf_data = host_read_file(path);
    }
    if (!host_ttf_data || !stbtt_InitFont(&host_ttf, host_ttf_data, 0)) {
        host_ttf_state = -1;
        return 0;
    }
    host_ttf_state = 1;
    return 1;
}

static int host_ttf_px(int s)
{
    int px = (16 * s * nv_font_scale_percent() + 50) / 100;
    return px < 6 ? 6 : px;
}

int nv_textw(int s, const char *str)
{
    if (!str) return 0;
    if (!host_ttf_load()) return (int)strlen(str) * 8 * s;
    int px = host_ttf_px(s);
    float scale = stbtt_ScaleForPixelHeight(&host_ttf, (float)px);
    int weight = nv_font_weight();
    int x = 0;
    while (*str) {
        int cp = host_utf8_next(&str);
        int gi = stbtt_FindGlyphIndex(&host_ttf, cp);
        if (!gi) gi = stbtt_FindGlyphIndex(&host_ttf, '?');
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&host_ttf, gi, &adv, &lsb);
        x += (int)(adv * scale + 0.5f);
        if (weight == 1) x += (px + 12) / 24;
        else if (weight >= 2) x += (px + 6) / 12;
        if (nv_font_italic()) x += (px + 8) / 16;
    }
    return x;
}

void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
    if (!str || !*str) return;
    if (!host_ttf_load()) return;
    int px = host_ttf_px(s);
    float scale = stbtt_ScaleForPixelHeight(&host_ttf, (float)px);
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(&host_ttf, &asc, &desc, &gap);
    int baseline = y + (int)(asc * scale + 0.5f);
    int weight = nv_font_weight();
    int shear = nv_font_italic() ? (px * 22 + 50) / 100 : 0;
    while (*str) {
        int cp = host_utf8_next(&str);
        int gi = stbtt_FindGlyphIndex(&host_ttf, cp);
        if (!gi) gi = stbtt_FindGlyphIndex(&host_ttf, '?');
        int adv = 0, lsb = 0, gw = 0, gh = 0, gxoff = 0, gyoff = 0;
        stbtt_GetGlyphHMetrics(&host_ttf, gi, &adv, &lsb);
        unsigned char *bm = stbtt_GetGlyphBitmap(&host_ttf, 0, scale, gi,
                                                 &gw, &gh, &gxoff, &gyoff);
        if (bm) {
            int denom = gh > 1 ? gh - 1 : 1;
            for (int j = 0; j < gh; j++) {
                const unsigned char *row = bm + (size_t)j * gw;
                int sx = shear ? (gh - 1 - j) * shear / denom : 0;
                for (int i = 0; i < gw; i++) {
                    if (!row[i]) continue;
                    int gx = x + gxoff + i + sx;
                    int gy = baseline + gyoff + j;
                    host_blend(gx, gy, rgb, row[i]);
                    if (weight > 0) host_blend(gx + 1, gy, rgb, row[i]);
                    if (weight > 1) host_blend(gx + 2, gy, rgb, row[i]);
                }
            }
            stbtt_FreeBitmap(bm, NULL);
        }
        x += (int)(adv * scale + 0.5f);
        if (weight == 1) x += (px + 12) / 24;
        else if (weight >= 2) x += (px + 6) / 12;
        if (nv_font_italic()) x += (px + 8) / 16;
    }
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
    nv_text(xr - nv_textw(s, str), y, s, rgb, str);
}

void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp)
{
    if (size <= 0) return;
    if (!host_icon_state) {
        host_icon_state = -1;
        const char *path = getenv("NOVA_ICON_FONT_FILE");
        if (!path || !*path) path = NOVA_ICON_FONT_FILE;
        host_icon_data = host_read_file(path);
        if (host_icon_data && stbtt_InitFont(&host_icon_ttf, host_icon_data, 0))
            host_icon_state = 1;
    }
    if (host_icon_state != 1) return;
    int gi = stbtt_FindGlyphIndex(&host_icon_ttf, (int)cp);
    if (!gi) return;
    float scale = stbtt_ScaleForMappingEmToPixels(&host_icon_ttf, (float)size);
    int w = 0, h = 0, xoff = 0, yoff = 0;
    unsigned char *bm = stbtt_GetGlyphBitmap(&host_icon_ttf, 0, scale, gi,
                                             &w, &h, &xoff, &yoff);
    if (!bm) return;
    int x0 = cx - w / 2, y0 = cy - h / 2;
    for (int j = 0; j < h; j++) {
        const unsigned char *row = bm + (size_t)j * w;
        for (int i = 0; i < w; i++)
            if (row[i])
                host_blend(x0 + i, y0 + j, rgb, row[i]);
    }
    stbtt_FreeBitmap(bm, NULL);
}

/* OS volume HUD stubs (real implementation lives in nova-ui.c / nova-volume.c). */
static int host_volume = 50, host_vol_selected = 0, host_vol_muted = 0, host_vol_dnd = 0;
int nv_volume_level(void) { return host_volume; }
int nv_volume_ring_level(void) { return host_volume; }
int nv_volume_call_level(void) { return host_volume; }
int nv_volume_alarm_level(void) { return host_volume; }
int nv_volume_stream_level(int stream) { (void)stream; return host_volume; }
int nv_volume_muted(void) { return host_vol_muted; }
int nv_volume_dnd(void) { return host_vol_dnd; }
int nv_volume_tick(void) { return 0; }
int nv_volume_active(void) { return 0; }
int nv_volume_holding(void) { return 0; }
int nv_volume_selected_stream(void) { return host_vol_selected; }
int nv_volume_route_stream(void) { return host_vol_selected; }
int nv_volume_set_stream(int stream, int level) { return nv_volume_set_stream_ex(stream, level, 0); }
int nv_volume_set_stream_ex(int stream, int level, int flags) {
    (void)flags;
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    host_vol_selected = stream;
    host_volume = level;
    return host_volume;
}
int nv_volume_select_stream(int stream) { host_vol_selected = stream; return 0; }
void nv_volume_set_override(int stream) { (void)stream; }
void nv_volume_set_active(int stream, int active) { (void)stream; (void)active; }
int nv_volume_stream_active(int stream) { (void)stream; return 0; }
int nv_volume_step(int delta) { return nv_volume_set_stream(host_vol_selected, host_volume + delta); }
void nv_drain_input(void) { }

int nv_theme_is_dark(void)
{
    const char *t = getenv("NOVA_THEME");
    return !(t && (*t == 'l' || *t == 'L'));
}
int ng_commit_distance(int zone) { (void)zone; return 180; }

/* OS font scale (mirrors nova-ui.c, /opt/state/font_scale). */
int nv_font_scale_percent(void)
{
    int pct = nv_read_int("/opt/state/font_scale", 100);
    if (pct < 70) pct = 70;
    if (pct > 200) pct = 200;
    return pct;
}

int nv_pinch_dist2(void) { return 0; }
int nv_pinch_base_dist2(void) { return 0; }

/* OS status bar stubs for host preview (no /sys battery/wifi). */
int nv_status_height(void) { return 105; }
void nv_status_collect(struct nv_status_info *si) {
    if (si) { si->cap = 100; si->charging = 0; si->wifi = 1; si->wifi_bars = 4; si->bars = 4; }
}
void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim) {
    (void)si; (void)fg; (void)dim;
}
void nv_save_backdrop(void) { }
