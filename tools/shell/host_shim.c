#define _DEFAULT_SOURCE 1
#include "host_shim.h"
#include "nova-kb.h"
#include "nova-home-indicator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

/* nova-status.c links against these; the shell renders through VQE, so the
 * shared drawing entry points are never called on the host preview. */
void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
    (void)x; (void)y; (void)w; (void)h; (void)rgb;
}

void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb)
{
    (void)x; (void)y; (void)w; (void)h; (void)r; (void)t; (void)rgb;
}

void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
    (void)x; (void)y; (void)s; (void)rgb; (void)str;
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
    (void)xr; (void)y; (void)s; (void)rgb; (void)str;
}

/* nova-kb.c links against these drawing symbols; the host preview never
 * opens a text field, so they are only link stubs. */
const struct nv_theme_t *nv_theme(void) { return NULL; }
void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb)
{
    (void)x; (void)y; (void)w; (void)h; (void)r; (void)rgb;
}
uint32_t nv_mix(uint32_t a, uint32_t b, int t)
{
    (void)b;
    return (t <= 0) ? a : a;
}
int nv_textw(int s, const char *str)
{
    return (str ? (int)strlen(str) : 0) * 8 * s;
}
void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp)
{
    (void)cx; (void)cy; (void)size; (void)rgb; (void)cp;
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

int nv_theme_is_dark(void) { return 1; }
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
