/* GPU Lab - QEAF graphics benchmark sample.
 *
 * Draws a fixed, repeatable mixed workload every tick so QEAF_PERF=1
 * measurements can be compared across builds:
 *   phase 0: 2D rects + text through the v6 API
 *   phase 1: 300 depth-tested flat triangles (qeaf_game3d.h)
 *   phase 2: triangle + billboard-ish blits through blit_pixels
 * Each phase lasts 120 frames, then the app exits (on_tick returns 1).
 *
 * Freestanding: no libc, only the qeaf_app_api_v6 table.
 */
#include "qeaf_api.h"
#include "qeaf_native_abi.h"
#include "qeaf_game.h"
#include "qeaf_game3d.h"

#define W 720
#define H 1560
#define PHASE_FRAMES 30
#define NPHASES 3

static const qeaf_app_api_v6 *g_api;
static uint16_t g_color[W * H];
static qeaf_g_fix g_depth[W * H];
static uint16_t g_tile[64 * 64];
static qeaf_g3_renderer_t g_r;
static uint32_t g_frame;
static uint32_t g_seed = 0x2545F491u;

static uint32_t rnd(void)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}

static void log_line(const char *text)
{
    if (g_api != NULL && g_api->log_utf8 != NULL)
        g_api->log_utf8(text);
}

void *create(const qeaf_app_api_v6 *api)
{
    if (api == NULL)
        return NULL;
    g_api = api;
    return (void *)&g_api;
}

int start(void *handle)
{
    (void)handle;
    for (int i = 0; i < W * H; i++) {
        g_color[i] = (uint16_t)((i * 7) & 0xFFFF);
        g_depth[i] = 0;
    }
    for (int i = 0; i < 64 * 64; i++)
        g_tile[i] = (uint16_t)(i * 31);

    g_r.w = W;
    g_r.h = H;
    g_r.color = g_color;
    g_r.depth = g_depth;
    g_r.ambient = 64;
    g_r.fog = 0;

    log_line("gpulab: start");
    return 0;
}

static void phase_2d(void)
{
    if (g_api->fill_rounded_rect == NULL)
        return;
    for (int i = 0; i < 200; i++) {
        int x = (int)(rnd() % W);
        int y = (int)(rnd() % H);
        int w = 20 + (int)(rnd() % 120);
        int h = 20 + (int)(rnd() % 120);
        (void)g_api->fill_rounded_rect(x, y, w, h, 12, (uint16_t)rnd());
    }
    if (g_api->draw_text_ex != NULL)
        for (int i = 0; i < 40; i++)
            (void)g_api->draw_text_ex((int32_t)(rnd() % W), (int32_t)(rnd() % H),
                                      "GPU Lab 0123", QEAF_TEXT_SIZE_BODY,
                                      QEAF_TEXT_WEIGHT_REGULAR, 0xFFFF, 0);
}

static void phase_3d(void)
{
    qeaf_g3_clear(&g_r, 0x0000, 0xFFFF);
    for (int i = 0; i < 400; i++) {
        qeaf_g3_pt_t a = { (int32_t)(rnd() % W), (int32_t)(rnd() % H), 1 << 16 };
        qeaf_g3_pt_t b = { a.x + (int32_t)(rnd() % 160),
                           a.y + (int32_t)(rnd() % 160), 1 << 16 };
        qeaf_g3_pt_t c = { a.x - (int32_t)(rnd() % 160),
                           a.y + (int32_t)(rnd() % 160), 1 << 16 };
        (void)qeaf_g3_fill_triangle(&g_r, a, b, c, (uint16_t)rnd());
    }
    for (int i = 0; i < 100; i++) {
        qeaf_g3_pt_t a = { (int32_t)(rnd() % W), (int32_t)(rnd() % H), 1 << 16 };
        qeaf_g3_pt_t b = { a.x + (int32_t)(rnd() % 120),
                           a.y + (int32_t)(rnd() % 120), 1 << 16 };
        qeaf_g3_pt_t c = { a.x - (int32_t)(rnd() % 120),
                           a.y + (int32_t)(rnd() % 120), 1 << 16 };
        (void)qeaf_g3_fill_triangle_aa(&g_r, a, b, c, (uint16_t)rnd());
    }
    if (g_api != NULL)
        (void)qeaf_g3_present(g_api, &g_r, 0, 0);
}

static void phase_blit(void)
{
    if (g_api->blit_pixels == NULL)
        return;
    for (int i = 0; i < 120; i++)
        (void)g_api->blit_pixels((int32_t)(rnd() % (W - 64)),
                                 (int32_t)(rnd() % (H - 64)), 64, 64, 64, g_tile);
}

int on_tick(void *handle, uint64_t now_ms, uint32_t dt_ms)
{
    (void)handle;
    (void)now_ms;
    (void)dt_ms;
    uint32_t phase = g_frame / PHASE_FRAMES;
    if (phase >= NPHASES) {
        log_line("gpulab: done");
        return 1;
    }
    if (g_frame % PHASE_FRAMES == 0)
        log_line(phase == 0 ? "gpulab: phase 2d"
                 : phase == 1 ? "gpulab: phase 3d"
                              : "gpulab: phase blit");
    switch (phase) {
    case 0: phase_2d(); break;
    case 1: phase_3d(); break;
    default: phase_blit(); break;
    }
    g_frame++;
    return 0;
}

int stop(void *handle)
{
    (void)handle;
    log_line("gpulab: stop");
    return 0;
}

void destroy(void *handle)
{
    (void)handle;
    g_api = NULL;
}
