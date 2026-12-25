/* gallery_bridge.c - C glue between the Rust nova-gallery app and the OS
 * framebuffer / outline-font / image-decode stack.
 *
 * Device build links tools/ui-kit/nova-ui.c (DRM + evdev + OS font settings);
 * host preview links tools/shell/host_shim.c (PPM screenshot + same font
 * settings). Both expose the same nv_* symbols.
 */
#define _DEFAULT_SOURCE 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "vqe.h"
#include "vqe_internal.h"

#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "vendor/stb_image_write.h"

#ifndef GALLERY_HOST
typedef struct {
    void *mem;
    int32_t w, h, stride;
} gal_fb_t;

void gal_fb(gal_fb_t *out)
{
    const struct nv_fb *f = nv_fb();
    if (!out || !f) return;
    out->mem = f->mem;
    out->w = f->w;
    out->h = f->h;
    out->stride = (int32_t)(f->stride / (f->bpp / 8));
}
#endif

int gal_init(void) { return nv_ui_init(); }
void gal_release(void) { nv_ui_release(); }
void gal_present(void) { nv_present(); }
int gal_poll(int *x, int *y) { return nv_poll(x, y); }
int gal_wait(int ms) { return nv_wait(ms); }
int gal_gesture_kind(void) { return nv_gesture_kind(); }

static int32_t scaled_px(int32_t px)
{
    int pct = nv_font_scale_percent();
    if (pct < 70) pct = 70;
    if (pct > 200) pct = 200;
    int v = px * pct / 100;
    return v < 6 ? 6 : v;
}

/* Opens the OS-selected font family, falling back to the other installed
 * families and finally Roboto when the chosen family is not installed. The
 * OS settings list families whose font file may be missing from the image
 * (e.g. Ubuntu), which used to leave every label in the app without glyphs. */
static vqe_font_t *open_os_font(int32_t px)
{
    int size = scaled_px(px);
    uint8_t weight = (uint8_t)nv_font_weight();
    uint8_t italic = (uint8_t)nv_font_italic();
    const char *path = nv_font_family_path(nv_font_family_index());
    vqe_font_t *font = NULL;
    if (path && *path)
        font = vqe_font_open_style(path, size, weight, italic);
    for (int i = 0; !font && i < nv_font_family_count(); i++) {
        const char *p = nv_font_family_path(i);
        if (p && *p && (!path || strcmp(p, path)))
            font = vqe_font_open_style(p, size, weight, italic);
    }
    if (!font)
        font = vqe_font_open_style("/usr/share/fonts/Roboto.ttf", size,
                                   weight, italic);
    return font;
}

/* Draw outline TrueType text directly into the live framebuffer using the
 * OS font family / size / weight / italic settings. */
void gal_text(uint32_t *fb, int32_t w, int32_t h, int32_t stride,
              const char *text, int32_t x, int32_t y, int32_t px,
              uint32_t rgb, int32_t align, int32_t max_w)
{
    if (!fb || !text || !*text || w <= 0 || h <= 0) return;
    vqe_font_t *font = open_os_font(px);
    if (!font) return;
    vqe_canvas_t c;
    vqe__canvas_init(&c, fb, w, h);
    vqe__canvas_set_stride(&c, stride);
    c.clip = (vqe_area_t){ 0, 0, w - 1, h - 1 };
    vqe_area_t box = { x, y, x + (max_w > 0 ? max_w : w - x) - 1, y + scaled_px(px) * 2 };
    vqe_color_t col = vqe_hex(rgb);
    vqe__canvas_text_ex(&c, font, text, box, col,
                        (vqe_text_align_t)align, 0, 0, true);
}

int32_t gal_text_width(const char *text, int32_t px)
{
    vqe_font_t *font = open_os_font(px);
    if (!font || !text) return 0;
    return vqe_font_width(font, text, 100000);
}

/* stb_image decode: JPEG / PNG / WebP / BMP / GIF -> RGBA8888. */
uint8_t *gal_image_load(const char *path, int32_t *w, int32_t *h)
{
    int n = 0;
    unsigned char *px = stbi_load(path, w, h, &n, 4);
    if (!px) return NULL;
    /* EXIF orientation is not applied by stb_image; camera JPEGs from
     * novacam are already written in display orientation. */
    return px;
}

void gal_image_free(uint8_t *px) { stbi_image_free(px); }

int gal_image_save_png(const char *path, const uint8_t *rgba, int w, int h)
{
    return stbi_write_png(path, w, h, 4, rgba, w * 4);
}

/* OS status bar: apps draw it themselves on the logical canvas (nova-status.c).
 * Returns the real status bar height in pixels for safe-area layout. */
int gal_status_height(void)
{
    return nv_status_height();
}

void gal_draw_statusbar(uint32_t fg, uint32_t dim)
{
    struct nv_status_info si;
    nv_status_collect(&si);
    nv_status_bar(&si, fg, dim);
}

/* Hand off to the shell: write /opt/state/after_app, release DRM and suspend
 * until resumed (same contract as tools/gallery/main.c:suspend_app). */
void gal_suspend_app(const char *dest)
{
    if (!dest || !*dest) return;
    if (!strcmp(dest, "control"))
        nv_save_backdrop();
    FILE *f = fopen("/opt/state/after_app", "w");
    if (f) {
        fprintf(f, "%s\n", dest);
        fclose(f);
    }
    sync();
    nv_ui_release();
    raise(SIGSTOP);
    for (int i = 0; i < 60; i++) {
        if (nv_ui_init() == 0)
            break;
        usleep(100 * 1000);
    }
    nv_drain_input();
}

/* ---------- OS on-screen keyboard (nova-kb.c) ---------- */

void gal_kb_geom(int page, int bottom_px, int *top_y, int *kb_h)
{
    struct kb_geo g;
    kb_layout(page, bottom_px, 0, &g);
    if (top_y) *top_y = g.y;
    if (kb_h) *kb_h = g.h;
}

void gal_kb_draw(int page, int bottom_px, int shift, int vi)
{
    /* Draw exclusively through the OS keyboard component (nova-kb.c), using
     * the exact same background + kb_draw calls as Files and Launcher. */
    struct kb_geo g;
    kb_layout(page, bottom_px, 0, &g);
    const struct nv_fb *f = nv_fb();
    if (f) nv_fill(0, g.y, f->w, g.h, NV_BG);
    kb_draw(&g, page, shift, vi, NULL);
}

int gal_kb_hit(int page, int bottom_px, int x, int y, int *code, int *ch)
{
    struct kb_geo g;
    kb_layout(page, bottom_px, 0, &g);
    const struct kb_key *k = kb_hit(&g, page, x, y);
    if (!k) return 0;
    if (code) *code = k->code;
    if (ch) *ch = (k->code == K_CHAR && k->label) ? (unsigned char)k->label[0] : 0;
    return 1;
}

void gal_kb_telex_key(void *t, char *text, int *len, int cap, char c)
{
    kb_telex_key((struct kb_telex *)t, text, len, cap, c);
}

void gal_kb_telex_backspace(void *t, char *text, int *len, int cap)
{
    kb_telex_backspace((struct kb_telex *)t, text, len, cap);
}

void gal_kb_telex_end(void *t)
{
    kb_telex_end((struct kb_telex *)t);
}

/* ---------- External video player handoff (/usr/bin/nova-video) ----------
 * Mirrors tools/files/main.c:play_external so Gallery releases DRM before the
 * player starts, follows Home/Recents/Control handoffs cleanly, and re-acquires
 * DRM only when the user returns to Gallery.
 * Returns 0 when the player finished normally and Gallery owns the screen again,
 * 1 when the shell took over after resume (Gallery should stop redrawing), or
 * -1 when the player binary is missing / could not start.
 */
int gal_play_video(const char *path)
{
#ifdef GALLERY_HOST
    (void)path;
    return -1;
#else
    const char *bin = "/usr/bin/nova-video";
    if (!path || access(bin, X_OK) != 0)
        return -1;
    unlink("/opt/state/after_app");
    nv_ui_release();
    pid_t p = fork();
    if (p == 0) {
        execl(bin, bin, path, (char *)NULL);
        _exit(127);
    }
    if (p < 0) {
        nv_ui_init();
        nv_drain_input();
        return -1;
    }
    for (;;) {
        int st = 0;
        pid_t r = waitpid(p, &st, WUNTRACED);
        if (r < 0 && errno == EINTR)
            continue;
        if (r == p && WIFSTOPPED(st)) {
            char dest[16] = "control";
            FILE *pf = fopen("/opt/state/after_app", "r");
            if (pf) {
                char line[16] = "";
                if (fgets(line, sizeof(line), pf)) {
                    char *nl = strchr(line, '\n');
                    if (nl) *nl = 0;
                    if (!strcmp(line, "home") || !strcmp(line, "recents") ||
                        !strcmp(line, "control"))
                        snprintf(dest, sizeof(dest), "%s", line);
                }
                fclose(pf);
            }
            FILE *wf = fopen("/opt/state/after_app", "w");
            if (wf) {
                fprintf(wf, "%s\n", dest);
                fclose(wf);
            }
            sync();
            raise(SIGSTOP);
            kill(p, SIGCONT);
            continue;
        }
        break;
    }

    char nx[16] = "";
    FILE *f = fopen("/opt/state/after_app", "r");
    if (f) {
        if (fgets(nx, sizeof(nx), f)) {
            char *nl = strchr(nx, '\n');
            if (nl) *nl = 0;
        }
        fclose(f);
    }
    int handoff = (!strcmp(nx, "control") || !strcmp(nx, "recents") ||
                   !strcmp(nx, "home"));
    if (handoff) {
        /* Leave the handoff destination for the shell, suspend ourselves so
         * we never steal DRM from the shell. When shell resumes us via recents
         * we fall through and re-acquire the display. */
        sync();
        raise(SIGSTOP);
    }
    unlink("/opt/state/after_app");
    for (int i = 0; i < 60; i++) {
        if (nv_ui_init() == 0)
            break;
        usleep(100 * 1000);
    }
    nv_drain_input();
    return handoff;
#endif
}
