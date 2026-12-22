/* gles_frame_test.c - test vqg_gles_blit_frame(), the nova-ui present hook.
 * Fills a canvas with a known pattern, lets the GLES backend compose it,
 * and verifies the read-back pixels. Returns 2 when the GPU backend is not
 * requested/unavailable (CPU fallback is expected to leave pixels intact).
 */
#include "vqg_gles.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define W 320
#define H 640
static uint32_t fb[W * H];

int main(void)
{
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            unsigned r = (unsigned)(x * 255 / (W - 1));
            unsigned g = (unsigned)(y * 255 / (H - 1));
            unsigned b = ((x ^ y) & 1) ? 0xC0u : 0x30u;
            if (x == 0 || y == 0 || x == W - 1 || y == H - 1)
                fb[y * W + x] = 0x00FFFFFFu;
            else
                fb[y * W + x] = (r << 16) | (g << 8) | b;
        }
    }
    uint32_t expect[16];
    int idx[16];
    const int xs[4] = { 0, 17, 299, W - 1 };
    const int ys[4] = { 0, 33, 600, H - 1 };
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            int k = j * 4 + i;
            idx[k] = ys[j] * W + xs[i];
            expect[k] = fb[idx[k]];
        }
    if (vqg_backend_requested() != VQG_BACKEND_GLES) {
        int rc = vqg_gles_blit_frame(fb, W, H, W);
        printf("backend=cpu blit_rc=%d fallback=%s\n", rc,
               rc == -1 ? "OK" : "FAIL");
        return 2;
    }
    int rc = vqg_gles_blit_frame(fb, W, H, W);
    int bad = 0;
    for (int k = 0; k < 16; k++) {
        uint32_t a = expect[k] & 0xFFFFFF, b = fb[idx[k]] & 0xFFFFFF;
        int dr = (int)((a >> 16) & 255) - (int)((b >> 16) & 255);
        int dg = (int)((a >> 8) & 255) - (int)((b >> 8) & 255);
        int db = (int)(a & 255) - (int)(b & 255);
        if (dr < -2 || dr > 2 || dg < -2 || dg > 2 || db < -2 || db > 2)
            bad++;
    }
    printf("backend=gles renderer=%s blit_rc=%d bad_samples=%d\n",
           vqg_gles_renderer(), rc, bad);
    vqg_gles_shutdown();
    return rc == 0 && bad == 0 ? 0 : 1;
}
