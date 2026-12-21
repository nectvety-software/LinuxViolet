/* gles_backend_test.c - host harness for vqg_gles.c.
 *
 * Renders a few primitives through the GLES backend and writes the read-back
 * frame as PPM. Run with VQG_BACKEND=gles on a Mesa llvmpipe host; without it
 * the CPU default must return "not handled" so callers keep the CPU path.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "vqg_gles.h"

#define W 720
#define H 1560

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "gles-backend.ppm";
    static uint32_t fb[W * H];

    if (vqg_backend_requested() == VQG_BACKEND_CPU) {
        /* Default: CPU backend, the GLES hooks are inert and present fails. */
        if (vqg_gles_init(W, H) != 0 || vqg_gles_ready())
            return 1;
        if (vqg_gles_present(fb, W) != -1)
            return 1;
        printf("cpu default OK (fallback contract)\n");
        return 0;
    }

    if (vqg_gles_init(W, H) != 0 || !vqg_gles_ready()) {
        fprintf(stderr, "gles init failed\n");
        return 1;
    }
    printf("renderer %s\n", vqg_gles_renderer());
    vqg_gles_begin();
    vqg_gles_fill_rect(0, 0, W, H, 0xFF101418);
    vqg_gles_fill_rect(40, 40, 300, 160, 0xFF78A0FF);
    vqg_gles_fill_rect(400, 300, 280, 400, 0xFF2ECB8C);
    vqg_gles_fill_rect(40, 900, 640, 8, 0xFFFF6E64);

    /* 64x64 alpha mask: gradient ring, drawn tinted. */
    static uint8_t mask[64 * 64];
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            int dx = x - 32, dy = y - 32;
            int d = dx * dx + dy * dy;
            mask[y * 64 + x] = (uint8_t)(d < 900 ? 255 - d / 4 : 0);
        }
    }
    vqg_gles_draw_a8(200, 1100, 64, 64, mask, 0xFFFFD166);

    if (vqg_gles_present(fb, W) != 0) {
        fprintf(stderr, "present failed\n");
        return 1;
    }
    int non_black = 0;
    for (int i = 0; i < W * H; i++)
        if (fb[i] & 0xFFFFFF)
            non_black++;

    FILE *f = fopen(out, "wb");
    if (!f) {
        perror(out);
        return 1;
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) {
        uint32_t p = fb[i];
        unsigned char rgb[3] = { (unsigned char)(p >> 16), (unsigned char)(p >> 8),
                                 (unsigned char)p };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("wrote %s non_black=%d\n", out, non_black);
    vqg_gles_shutdown();
    return non_black > W * H / 2 ? 0 : 1;
}
