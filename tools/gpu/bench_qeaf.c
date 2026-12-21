/* bench_qeaf.c - host baseline for the QEAF CPU rasterizers.
 *
 * Drives the real header-only QEAF game/3D renderers with a mock v6 API that
 * blits into a 720x1560 RGB565 backbuffer, and reports per-workload frame
 * times (avg / min / 1% low). Runs on x86_64 with plain gcc: this is a HOST
 * baseline, not a measurement of the Redmi Note 7 Pro.
 */
#include "qeaf_api.h"
#include "qeaf_game.h"
#include "qeaf_game3d.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 720
#define H 1560
#define FRAMES 60

static uint16_t backbuf[W * H];
static uint32_t rng_state = 0x12345678u;

static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* ---------- mock ABI v6 ------------------------------------------------- */

static int m_blit(int32_t x, int32_t y, int32_t w, int32_t h, int32_t stride,
                  const uint16_t *px)
{
    if (!px || w <= 0 || h <= 0)
        return -1;
    for (int32_t j = 0; j < h; j++) {
        int32_t dy = y + j;
        if (dy < 0 || dy >= H)
            continue;
        for (int32_t i = 0; i < w; i++) {
            int32_t dx = x + i;
            if (dx < 0 || dx >= W)
                continue;
            backbuf[dy * W + dx] = px[j * stride + i];
        }
    }
    return 0;
}

static int m_fill(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius,
                  uint16_t color)
{
    (void)radius;
    if (w <= 0 || h <= 0)
        return -1;
    for (int32_t j = 0; j < h; j++) {
        int32_t dy = y + j;
        if (dy < 0 || dy >= H)
            continue;
        if (x < 0)
            x = 0;
        int32_t n = w;
        if (x + n > W)
            n = W - x;
        for (int32_t i = 0; i < n; i++)
            backbuf[dy * W + x + i] = color;
    }
    return 0;
}

static int m_text(int32_t x, int32_t y, const char *t, uint32_t size,
                  uint32_t weight, uint16_t fg, uint16_t bg)
{
    (void)weight;
    (void)bg;
    if (!t)
        return -1;
    int32_t adv = (int32_t)size / 2;
    if (adv < 1)
        adv = 1;
    for (const char *p = t; *p; p++) {
        m_fill(x, y, adv, (int32_t)size, 0, fg);
        x += adv;
    }
    return (int32_t)(t - t); /* 0 without libc */
}

static qeaf_app_api_v6 mock_api(void)
{
    qeaf_app_api_v6 api;
    memset(&api, 0, sizeof(api));
    api.size = sizeof(api);
    api.abi_version = 6;
    api.blit_pixels = m_blit;
    api.fill_rounded_rect = m_fill;
    api.draw_text_ex = m_text;
    return api;
}

/* ---------- workloads --------------------------------------------------- */

static qeaf_g3_renderer_t g_r;
static qeaf_g_fix g_depth[W * H];

typedef void (*work_fn)(void);

static void w_clear(void)
{
    qeaf_g_paint_clear(backbuf, W, H, W, 0x1234);
}

static void w_triangles(void)
{
    qeaf_g3_clear(&g_r, 0x0000, 0xFFFF);
    for (int i = 0; i < 500; i++) {
        qeaf_g3_pt_t a = { (int32_t)(rnd() % W), (int32_t)(rnd() % H), 1 << 16 };
        qeaf_g3_pt_t b = { a.x + (int32_t)(rnd() % 180), a.y + (int32_t)(rnd() % 180), 1 << 16 };
        qeaf_g3_pt_t c = { a.x - (int32_t)(rnd() % 180), a.y + (int32_t)(rnd() % 180), 1 << 16 };
        qeaf_g3_fill_triangle(&g_r, a, b, c, (uint16_t)rnd());
    }
}

static void w_triangles_aa(void)
{
    qeaf_g3_clear(&g_r, 0x0000, 0xFFFF);
    for (int i = 0; i < 150; i++) {
        qeaf_g3_pt_t a = { (int32_t)(rnd() % W), (int32_t)(rnd() % H), 1 << 16 };
        qeaf_g3_pt_t b = { a.x + (int32_t)(rnd() % 180), a.y + (int32_t)(rnd() % 180), 1 << 16 };
        qeaf_g3_pt_t c = { a.x - (int32_t)(rnd() % 180), a.y + (int32_t)(rnd() % 180), 1 << 16 };
        qeaf_g3_fill_triangle_aa(&g_r, a, b, c, (uint16_t)rnd());
    }
}

static void w_text(void)
{
    qeaf_app_api_v6 api = mock_api();
    for (int i = 0; i < 200; i++)
        api.draw_text_ex((int32_t)(rnd() % W), (int32_t)(rnd() % H),
                         "Xin chao NovaLinux 0123", 16, 0, 0xFFFF, 0x0000);
}

static void w_blit(void)
{
    static uint16_t tile[64 * 64];
    for (int i = 0; i < 64 * 64; i++)
        tile[i] = (uint16_t)rnd();
    qeaf_app_api_v6 api = mock_api();
    for (int i = 0; i < 100; i++)
        api.blit_pixels((int32_t)(rnd() % (W - 64)), (int32_t)(rnd() % (H - 64)),
                        64, 64, 64, tile);
}

static void w_present(void)
{
    qeaf_app_api_v6 api = mock_api();
    qeaf_g3_present(&api, &g_r, 0, 0);
}

/* ---------- driver ------------------------------------------------------ */

static void measure(const char *name, work_fn fn)
{
    static double samples[FRAMES];
    for (int i = 0; i < 5; i++)
        fn(); /* warm up */
    for (int i = 0; i < FRAMES; i++) {
        double t0 = now_ms();
        fn();
        samples[i] = now_ms() - t0;
    }
    double sum = 0;
    for (int i = 0; i < FRAMES; i++)
        sum += samples[i];
    double avg = sum / FRAMES;
    qsort(samples, FRAMES, sizeof(double), cmp_double);
    double best = samples[0];
    double p99 = samples[(int)(FRAMES * 0.99) >= FRAMES ? FRAMES - 1 : (int)(FRAMES * 0.99)];
    printf("%-16s avg %7.3f ms (%6.1f fps)  best %7.3f ms  p99 %7.3f ms (%6.1f fps)\n",
           name, avg, 1000.0 / avg, best, p99, 1000.0 / p99);
}

int main(void)
{
    qeaf_app_api_v6 api = mock_api();
    (void)api;

    memset(&g_r, 0, sizeof(g_r));
    g_r.w = W;
    g_r.h = H;
    g_r.color = backbuf;
    g_r.depth = g_depth;

    printf("QEAF CPU rasterizer host baseline (x86_64, %dx%d, %d frames)\n",
           W, H, FRAMES);
    printf("host is NOT the Redmi Note 7 Pro; numbers are relative, not device FPS\n\n");
    measure("clear", w_clear);
    measure("triangles x500", w_triangles);
    measure("triangles_aa150", w_triangles_aa);
    measure("text x200", w_text);
    measure("blit64 x100", w_blit);
    measure("g3_present", w_present);
    return 0;
}
