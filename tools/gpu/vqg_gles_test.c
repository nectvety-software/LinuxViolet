/* vqg_gles_test.c - headless VQE render test for the CPU and GLES backends.
 *
 * Builds a representative VQE scene (rounded cards, gradient, border, text,
 * bar/slider/switch/checkbox/arc/chart widgets and mask/ARGB images) and
 * renders N frames to an offscreen 720x1560 canvas. Run on the phone with
 * VQG_BACKEND=gles to exercise Mesa Zink -> Vulkan loader -> Turnip KGSL;
 * without it the CPU renderer is used (fallback contract).
 */
#include "vqe.h"
#include "vqg_gles.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 720
#define H 1560

static uint32_t fb[W * H];
static uint16_t mask32[32 * 32];
static uint32_t icon64[64 * 64];
static uint32_t badge96[96 * 96];
static uint32_t wall[360 * 780];

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void make_images(void)
{
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            int dx = x - 16, dy = y - 16;
            int d2 = dx * dx + dy * dy;
            mask32[y * 32 + x] = (d2 > 150 && d2 < 230) ? 0 : 0xFFFF;
        }
    }
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            int dx = x - 32, dy = y - 32;
            int d2 = dx * dx + dy * dy;
            uint32_t a = d2 < 30 * 30 ? 255u : (d2 < 32 * 32 ? 120u : 0u);
            icon64[y * 64 + x] = (a << 24) | ((uint32_t)(x * 4) << 16) |
                                 ((uint32_t)(y * 4) << 8) | 0xC0u;
        }
    }
    for (int y = 0; y < 96; y++) {
        for (int x = 0; x < 96; x++) {
            int border = x < 4 || y < 4 || x >= 92 || y >= 92;
            badge96[y * 96 + x] = border ? 0xFFFFFFFFu :
                (0xFF000000u | ((uint32_t)(40 + x) << 16) |
                 ((uint32_t)(120 + y) << 8) | 180u);
        }
    }
    for (int y = 0; y < 780; y++) {
        for (int x = 0; x < 360; x++) {
            unsigned r = (unsigned)(x * 255 / 359);
            unsigned g = (unsigned)(y * 255 / 779);
            unsigned b = (unsigned)(((x + y) * 255) / 1138);
            /* soft diagonal bands + a grid so scaling/rotation bugs show */
            if ((x % 40 == 0) || (y % 40 == 0)) { r = 230; g = 230; b = 230; }
            wall[y * 360 + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

static vqe_node_t *card(vqe_node_t *root, int x, int y, int w, int h,
                        int radius, uint32_t bg, uint32_t bg2, int gradient)
{
    vqe_node_t *n = vqe_node_new(root);
    n->style.bg = vqe_hex(bg & 0xFFFFFF);
    n->style.bg2 = vqe_hex(bg2 & 0xFFFFFF);
    n->style.bg_opa = 255;
    n->style.gradient = gradient != 0;
    n->style.radius = (int16_t)radius;
    n->style.border = vqe_hex(0xFFFFFF);
    n->style.border_w = gradient ? 0 : 2;
    n->style.border_opa = 90;
    n->style.shadow_w = gradient ? 0 : 18;
    n->style.shadow_opa = gradient ? 0 : 110;
    n->style.shadow_dy = 6;
    vqe_node_set_size(n, w, h);
    vqe_node_set_pos(n, (int16_t)x, (int16_t)y);
    return n;
}

static vqe_node_t *label(vqe_node_t *parent, const char *fmt, int x, int y,
                         int w, int h, int px, uint32_t ink, int align)
{
    static char text[256];
    snprintf(text, sizeof(text), "%s", fmt);
    vqe_font_t *f = vqe_font_open("/usr/share/fonts/Roboto.ttf", px);
    if (!f) f = vqe_font_open("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", px);
    vqe_node_t *n = vqe_label(parent, text, f, vqe_hex(ink & 0xFFFFFF));
    n->style.text_align = align ? VQE_TEXT_CENTER : VQE_TEXT_LEFT;
    vqe_node_set_size(n, w, h);
    vqe_node_set_pos(n, (int16_t)x, (int16_t)y);
    return n;
}

int main(int argc, char **argv)
{
    int frames = 60;
    const char *out = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc)
            out = argv[++i];
    }
    if (frames < 1) frames = 1;
    make_images();

    vqe_node_t *root = vqe_node_new(NULL);
    vqe_style_init(&root->style);
    root->style.bg = vqe_hex(0x0C1016);
    root->style.bg_opa = 255;
    vqe_node_set_size(root, W, H);

    /* Opaque wallpaper image (mode 3), 360x780 scaled 2x. */
    vqe_image_opaque(root, wall, 360, 780);
    root->last->w = W;
    root->last->h = H;
    vqe_node_set_size(root->last, W, H);
    vqe_node_set_pos(root->last, 0, 0);

    card(root, 24, 36, 672, 180, 30, 0x1B2C55, 0x246B78, 1);
    vqe_node_t *t = label(root, "Adreno 612 - Turnip KGSL", 56, 72, 560, 48,
                          36, 0xFFFFFF, 0);
    (void)t;
    label(root, "Mesa Zink -> Vulkan loader -> Turnip (VQE GPU backend)",
          56, 130, 600, 34, 19, 0xD7E6FF, 0);

    card(root, 24, 244, 324, 210, 24, 0x182230, 0, 0);
    label(root, "Render", 48, 266, 200, 30, 18, 0x9FB4CC, 0);
    label(root, "GPU pipeline OK", 48, 306, 272, 40, 27, 0xFFFFFF, 0);
    vqe_node_t *sw = vqe_switch(root);
    sw->style.accent = vqe_hex(0x2ECB8C);
    sw->style.track = vqe_hex(0x334255);
    sw->style.knob = vqe_hex(0xFFFFFF);
    vqe_node_set_checked(sw, true);
    vqe_node_set_size(sw, 76, 42);
    vqe_node_set_pos(sw, 244, 360);

    card(root, 372, 244, 324, 210, 24, 0x182230, 0, 0);
    label(root, "Thermals", 396, 266, 200, 30, 18, 0x9FB4CC, 0);
    label(root, "45 C", 396, 306, 200, 44, 30, 0xFFFFFF, 0);
    vqe_node_t *bar = vqe_bar(root);
    bar->style.track = vqe_hex(0x334255);
    bar->style.accent = vqe_hex(0xFFB84D);
    vqe_node_set_range(bar, 0, 100);
    vqe_node_set_value(bar, 64);
    vqe_node_set_size(bar, 260, 12);
    vqe_node_set_pos(bar, 396, 392);

    card(root, 24, 478, 672, 210, 24, 0x182230, 0, 0);
    label(root, "Controls", 48, 500, 260, 30, 18, 0x9FB4CC, 0);
    vqe_node_t *sl = vqe_slider(root);
    sl->style.track = vqe_hex(0x334255);
    sl->style.accent = vqe_hex(0x78A0FF);
    sl->style.knob = vqe_hex(0xFFFFFF);
    vqe_node_set_range(sl, 0, 100);
    vqe_node_set_value(sl, 58);
    vqe_node_set_size(sl, 420, 40);
    vqe_node_set_pos(sl, 48, 556);
    vqe_node_t *cb = vqe_checkbox(root, "Hardware acceleration", NULL, true);
    cb->style.accent = vqe_hex(0x78A0FF);
    cb->style.border = vqe_hex(0x99AACC);
    cb->style.text = vqe_hex(0xFFFFFF);
    vqe_node_set_size(cb, 240, 44);
    vqe_node_set_pos(cb, 480, 552);

    card(root, 24, 712, 324, 344, 24, 0x182230, 0, 0);
    label(root, "FPS", 48, 734, 160, 30, 18, 0x9FB4CC, 0);
    vqe_node_t *arc = vqe_arc(root);
    arc->style.track = vqe_hex(0x2A3646);
    arc->style.accent = vqe_hex(0x2ECB8C);
    arc->style.border_w = 14;
    vqe_node_set_range(arc, 0, 100);
    vqe_node_set_value(arc, 72);
    vqe_node_set_size(arc, 220, 220);
    vqe_node_set_pos(arc, 76, 784);

    card(root, 372, 712, 324, 344, 24, 0x182230, 0, 0);
    label(root, "Frame time", 396, 734, 220, 30, 18, 0x9FB4CC, 0);
    vqe_node_t *ch = vqe_chart(root);
    ch->style.track = vqe_hex(0x334255);
    ch->style.accent = vqe_hex(0xFF6E64);
    vqe_node_set_range(ch, 0, 100);
    for (int i = 0; i < 20; i++)
        vqe_node_add_point(ch, 30 + (i * 37 + (i % 5) * 19) % 65);
    vqe_node_set_size(ch, 272, 220);
    vqe_node_set_pos(ch, 396, 790);

    card(root, 24, 1080, 672, 180, 24, 0x182230, 0, 0);
    label(root, "Icons", 48, 1100, 180, 30, 18, 0x9FB4CC, 0);
    vqe_node_t *mi = vqe_image_mask(root, mask32, 32, 32,
                                    vqe_hex(0xFFD166), 2);
    vqe_node_set_pos(mi, 60, 1150);
    vqe_node_t *ri = vqe_image_rgba(root, icon64, 64, 64, 2);
    vqe_node_set_pos(ri, 200, 1148);
    vqe_node_t *oi = vqe_image_rgba(root, badge96, 96, 96, 1);
    vqe_node_set_pos(oi, 400, 1124);
    label(root, "mask  ARGB  opaque", 48, 1210, 400, 28, 16, 0xAAB8C8, 0);

    vqe_node_t *btn = vqe_button(root, "Apply", NULL, vqe_hex(0x78A0FF),
                                 VQE_WHITE, 20);
    btn->style.w = 300;
    btn->style.h = 64;
    vqe_node_set_pos(btn, 210, 1300);

    vqe_display_t *disp = vqe_display_create(W, H, fb);
    if (!disp) return 2;
    vqe_display_set_root(disp, root);
    vqe_display_set_clear(disp, false);

    double t0 = now_ms();
    for (int i = 0; i < frames; i++)
        vqe_display_refresh(disp);
    double t1 = now_ms();

    int nonblack = 0;
    for (int i = 0; i < W * H; i++)
        if (fb[i] & 0xFFFFFF) nonblack++;

    printf("backend=%s renderer=%s frames=%d avg_ms=%.3f fps=%.1f nonblack=%d\n",
           vqg_backend_name(vqg_backend_requested()), vqg_gles_renderer(),
           frames, (t1 - t0) / frames, frames * 1000.0 / (t1 - t0), nonblack);

    if (out) {
        FILE *f = fopen(out, "wb");
        if (!f) {
            perror(out);
            return 3;
        }
        fprintf(f, "P6\n%d %d\n255\n", W, H);
        for (int i = 0; i < W * H; i++) {
            uint32_t p = fb[i];
            unsigned char rgb[3] = { (unsigned char)(p >> 16),
                                     (unsigned char)(p >> 8),
                                     (unsigned char)p };
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
    vqe_display_free(disp);
    vqg_gles_shutdown();
    return nonblack > 1000 ? 0 : 1;
}
