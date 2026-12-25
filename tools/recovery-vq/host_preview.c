/* Host preview for the VQGraphies recovery screen: renders each screen to a
 * PPM so the layout can be checked without the phone. */
#define main rv_device_main
#include "recovery_vq.c"
#undef main

static struct nv_fb g_fb;

const struct nv_fb *nv_fb(void) { return &g_fb; }
void nv_present(void) {}
int nv_ui_init(void) { return 0; }
int nv_poll(int *x, int *y) { if(x) *x = 0; if(y) *y = 0; return 0; }
void nv_backlight(int level) { (void)level; }

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "recovery.ppm";
    int want = argc > 2 ? atoi(argv[2]) : SC_MAIN;
    W = 1080;
    H = 2340;
    shadow = (uint32_t *)calloc((size_t)W * (size_t)H, 4);
    g_fb.w = W;
    g_fb.h = H;
    g_fb.bpp = 32;
    g_fb.stride = W * 4;
    g_fb.mem = (uint8_t *)shadow;
    disp = vqe_display_create(W, H, shadow);
    vqe_display_set_flush(disp, present, NULL);
    vqe_display_set_clear(disp, false);
    qeaf_theme_t dark = qeaf_theme_dark();
    qeaf_theme_use(&dark);
    qeaf_font_dir(getenv("NOVA_FONT_DIR") ? getenv("NOVA_FONT_DIR")
                                          : "/mnt/d/os-system/LinuxViolet/tools/vqgraphies/engine/fonts");
    qeaf_scale(W * 100 / 720);
    qeaf_animations(false);

    image_n = 3;
    snprintf(images[0].name, sizeof(images[0].name), "boot-gallery5.img");
    snprintf(images[0].path, sizeof(images[0].path), "/opt/state/boot-gallery5.img");
    images[0].size = 47943680ULL;
    snprintf(images[1].name, sizeof(images[1].name), "boot-qeaf0.img");
    snprintf(images[1].path, sizeof(images[1].path), "/opt/state/boot-qeaf0.img");
    images[1].size = 28692480ULL;
    snprintf(images[2].name, sizeof(images[2].name), "boot-recovery-qeaf.img");
    snprintf(images[2].path, sizeof(images[2].path), "/opt/state/boot-recovery-qeaf.img");
    images[2].size = 48009216ULL;
    load_parts();
    screen = want;
    pending = 0;
    snprintf(logtext, sizeof(logtext), "nova-flash: boot = /dev/mmcblk0p76 (64 MiB)\n  8 / 27 MiB\n 16 / 27 MiB\n 27 / 27 MiB\nVERIFIED: written and read back\n");
    result_ok = 1;
    rebuild();

    FILE *f = fopen(out, "wb");
    if(!f) return 1;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for(size_t i = 0; i < (size_t)W * (size_t)H; i++) {
        uint32_t p = shadow[i];
        unsigned char rgb[3] = { (unsigned char)((p >> 16) & 0xff),
                                 (unsigned char)((p >> 8) & 0xff),
                                 (unsigned char)(p & 0xff) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}
