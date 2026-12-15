#define _DEFAULT_SOURCE 1
#include "host_shim.h"
#include "nova-kb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint32_t *pixels;
static struct nv_fb FB;
static int rotation_deg;

int nv_ui_init(void)
{
    if(!pixels) {
        FB.w = 1080;
        FB.h = 2340;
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

void nv_present(void)
{
    const char *shot = getenv("NOVA_SHOT");
    if(!shot) return;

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
}

void nv_backlight(int level) { (void)level; }

int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }

int nv_wait(int ms)
{
    usleep((useconds_t)ms * 1000);
    return 0;
}

int nv_gesture_kind(void) { return NV_GESTURE_NONE; }

int nv_gesture_strip_height(void) { return 170; }
int nv_back_strip_width(void) { return 90; }
int nv_status_strip_height(void) { return 150; }

void nv_capture_region(int x, int y, int w, int h)
{
    (void)x; (void)y; (void)w; (void)h;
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

/* Keyboard stubs: the host preview never opens a text field. */
void kb_layout(int page, int bottom, int toolbar, struct kb_geo *g)
{
    (void)page; (void)bottom; (void)toolbar;
    if(g) *g = (struct kb_geo){0};
}
void kb_draw(const struct kb_geo *g, int page, int shift, int vi, kb_icon_fn icon)
{
    (void)g; (void)page; (void)shift; (void)vi; (void)icon;
}
void kb_draw_toolbar(const struct kb_geo *g, kb_icon_fn icon)
{
    (void)g; (void)icon;
}
const struct kb_key *kb_hit(const struct kb_geo *g, int page, int x, int y)
{
    (void)g; (void)page; (void)x; (void)y;
    return NULL;
}
int kb_tool_hit(const struct kb_geo *g, int x, int y)
{
    (void)g; (void)x; (void)y;
    return -1;
}
void kb_key_box(const struct kb_geo *g, int page, int row, int idx,
                int *x, int *y, int *w, int *h)
{
    (void)g; (void)page; (void)row; (void)idx;
    if(x) *x = 0;
    if(y) *y = 0;
    if(w) *w = 0;
    if(h) *h = 0;
}
const struct kb_row *kb_rows(int page)
{
    (void)page;
    return NULL;
}
void kb_telex_key(struct kb_telex *t, char *text, int *len, int cap, char c)
{
    (void)t;
    if(len && *len < cap - 1) {
        text[*len] = c;
        text[++(*len)] = 0;
    }
}
void kb_telex_backspace(struct kb_telex *t, char *text, int *len, int cap)
{
    (void)t; (void)cap;
    if(len && *len > 0)
        text[--(*len)] = 0;
}
void kb_telex_end(struct kb_telex *t)
{
    (void)t;
}

/* OS volume HUD stubs (real implementation lives in nova-ui.c). */
int nv_volume_level(void) { return nv_read_int("/opt/state/volume", 50); }
int nv_volume_call_level(void) { return nv_read_int("/opt/state/volume_call", 50); }
int nv_volume_alarm_level(void) { return nv_read_int("/opt/state/volume_alarm", 50); }
int nv_volume_muted(void) { return 0; }
int nv_volume_dnd(void) { return 0; }
int nv_volume_tick(void) { return 0; }
int nv_volume_active(void) { return 0; }
