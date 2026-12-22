/* bench-frame: host benchmark for the QEAF present path without DRM.
 *
 * It includes the two production translation units textually so it can drive
 * the real code (qeaf_host_present(), rot_copy()) against a synthetic
 * framebuffer, with no ioctl, no vblank and no compositor in the way. The
 * numbers answer one question only: how many microseconds of CPU the software
 * present path spends, split by the same counters qeaf_perf.h reports on the
 * device (clear / scale / status / rotate).
 *
 *   ./bench-frame present  [frames] [portrait|landscape] [565]
 *   ./bench-frame rot      [frames] [90|180|270]
 *
 * Build: ./bench.sh
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "qeaf_host.c"
#include "../ui-kit/nova-ui.c"

#define BENCH_MAX 4096

static double g_s[BENCH_MAX];
static int g_n;

static void rec(double us)
{
    if (g_n < BENCH_MAX) g_s[g_n++] = us;
}

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static void stat_line(const char *name)
{
    if (g_n == 0) return;
    qsort(g_s, (size_t)g_n, sizeof(double), cmp_d);
    double sum = 0;
    for (int i = 0; i < g_n; i++) sum += g_s[i];
    int idx = (g_n * 95) / 100;
    if (idx >= g_n) idx = g_n - 1;
    printf("  %-10s avg=%8.2f us  p95=%8.2f us  n=%d\n",
           name, sum / g_n, g_s[idx], g_n);
    g_n = 0;
}

/* QEAF_BENCH_FULLSCREEN=1 mirrors a manifest with "fullscreen": true. */
static void bench_apply_flags(void)
{
    if (getenv("QEAF_BENCH_FULLSCREEN") != NULL) qeaf_host_set_fullscreen(1);
}

static uint8_t *xalloc(size_t n)
{
    void *p = NULL;
    if (posix_memalign(&p, 64, (n + 63) & ~(size_t)63) != 0) return NULL;
    memset(p, 0, n);
    return (uint8_t *)p;
}

/* Point the production fb struct at heap memory so present() scales into it. */
static int bind_fb(int w, int h, int rgb565)
{
    int bpp = rgb565 ? 16 : 32;
    fb.fd = -1;
    fb.drm = 0;
    fb.dbl = 0;
    fb.w = w;
    fb.h = h;
    fb.bpp = bpp;
    fb.stride = w * bpp / 8;
    fb.rgb565 = rgb565;
    fb.rot = 0;
    fb.pw = w;
    fb.ph = h;
    fb.pstride = (size_t)fb.stride;
    fb.len = (size_t)fb.stride * (size_t)h;
    fb.mem = xalloc(fb.len);
    return fb.mem != NULL;
}

static void bench_present(int frames, int landscape, int rgb565)
{
    int w = landscape ? QEAF_LANDSCAPE_H : 1080;
    int h = landscape ? QEAF_LANDSCAPE_W : 2340;
    if (landscape) { w = 2340; h = 1080; }
    if (!bind_fb(w, h, rgb565)) { fprintf(stderr, "oom\n"); exit(2); }
    qeaf_host_init(".", 0);
    if (landscape) qeaf_host_set_canvas(QEAF_LANDSCAPE_W, QEAF_LANDSCAPE_H);
    bench_apply_flags();
    /* A frame worth scaling: a diagonal gradient instead of one flat colour. */
    for (int y = 0; y < qeaf_host_canvas_h(); y++)
        for (int x = 0; x < qeaf_host_canvas_w(); x++)
            ((uint16_t *)g_canvas)[(size_t)y * qeaf_host_canvas_w() + x] =
                (uint16_t)((x * 31 + y * 17) & 0xFFFF);
    printf("present %dx%d canvas %dx%d %s\n", w, h, qeaf_host_canvas_w(),
           qeaf_host_canvas_h(), rgb565 ? "RGB565" : "XRGB8888");
    for (int i = 0; i < frames; i++) {
        uint64_t t = qeaf_perf_us();
        qeaf_host_present();
        rec((double)(qeaf_perf_us() - t));
    }
    stat_line("total");
}

static void bench_rot(int frames, int deg)
{
    /* Landscape game: logical 2340x1080 rotated into the 1080x2340 panel. */
    int lw = 2340, lh = 1080, pw = 1080, ph = 2340;
    if (deg == 180) { lw = 1080; lh = 2340; pw = 1080; ph = 2340; }
    bind_fb(lw, lh, 0);
    memset(fb.mem, 0x5a, fb.len);
    fb.rot = deg;
    fb.pw = pw;
    fb.ph = ph;
    fb.pstride = (size_t)pw * 4;
    fb.scan_len = fb.pstride * (size_t)ph;
    fb.scan[0] = xalloc(fb.scan_len);
    if (fb.scan[0] == NULL) { fprintf(stderr, "oom\n"); exit(2); }
    printf("rot %d: %dx%d -> %dx%d\n", deg, lw, lh, pw, ph);
    for (int i = 0; i < frames; i++) {
        uint64_t t = qeaf_perf_us();
        rot_copy(&fb, fb.scan[0]);
        rec((double)(qeaf_perf_us() - t));
    }
    stat_line("rot_copy");
}

/* Reference implementation of the three rotations, straight from the
 * definition rot_copy must satisfy, used to check the NEON path on aarch64. */
static int bench_verify(int deg)
{
    int lw = 2340, lh = 1080, pw = 1080, ph = 2340;
    if (deg == 180) { lw = 1080; lh = 2340; pw = 1080; ph = 2340; }
    bind_fb(lw, lh, 0);
    for (int i = 0; i < lw * lh; i++) ((uint32_t *)fb.mem)[i] = (uint32_t)i;
    fb.rot = deg;
    fb.pw = pw;
    fb.ph = ph;
    fb.pstride = (size_t)pw * 4;
    fb.scan_len = fb.pstride * (size_t)ph;
    fb.scan[0] = xalloc(fb.scan_len);
    if (fb.scan[0] == NULL) { fprintf(stderr, "oom\n"); return 2; }
    memset(fb.scan[0], 0xee, fb.scan_len);
    rot_copy(&fb, fb.scan[0]);
    uint32_t *d = (uint32_t *)fb.scan[0];
    size_t dp = fb.pstride / 4;
    for (int y = 0; y < lh; y++) {
        for (int x = 0; x < lw; x++) {
            int X, Y;
            if (deg == 90) { X = lh - 1 - y; Y = x; }
            else if (deg == 180) { X = lw - 1 - x; Y = lh - 1 - y; }
            else { X = y; Y = lw - 1 - x; }
            uint32_t want = (uint32_t)((size_t)y * lw + x);
            uint32_t got = d[(size_t)Y * dp + X];
            if (got != want) {
                printf("  rot %d MISMATCH at src(%d,%d) -> dst(%d,%d): "
                       "got %u want %u\n", deg, x, y, X, Y, got, want);
                return 1;
            }
        }
    }
    printf("  rot %d OK (%dx%d -> %dx%d)\n", deg, lw, lh, pw, ph);
    return 0;
}

/* Write the presented framebuffer so two builds of the present path can be
 * compared byte for byte (the canvas snapshot ignores the scaled output). */
static int bench_dump(const char *path, int landscape, int rgb565)
{
    int w = landscape ? 2340 : 1080;
    int h = landscape ? 1080 : 2340;
    if (!bind_fb(w, h, rgb565)) return 2;
    qeaf_host_init(".", 0);
    if (landscape) qeaf_host_set_canvas(QEAF_LANDSCAPE_W, QEAF_LANDSCAPE_H);
    bench_apply_flags();
    for (int y = 0; y < qeaf_host_canvas_h(); y++)
        for (int x = 0; x < qeaf_host_canvas_w(); x++)
            ((uint16_t *)g_canvas)[(size_t)y * qeaf_host_canvas_w() + x] =
                (uint16_t)((x * 31 + y * 17) & 0xFFFF);
    qeaf_host_present();
    FILE *f = fopen(path, "wb");
    if (f == NULL) return 2;
    fwrite(fb.mem, 1, fb.len, f);
    fclose(f);
    printf("dump %s %dx%d %zu bytes\n", path, w, h, fb.len);
    return 0;
}

int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "present";
    int frames = argc > 2 ? atoi(argv[2]) : 60;
    if (strcmp(what, "dump") == 0) {
        int landscape = argc > 3 && strcmp(argv[3], "landscape") == 0;
        int rgb565 = argc > 4 && strcmp(argv[4], "565") == 0;
        return bench_dump(argv[2], landscape, rgb565);
    }
    if (frames < 1) frames = 1;
    if (strcmp(what, "verify") == 0) {
        int rc = 0;
        rc |= bench_verify(90);
        rc |= bench_verify(180);
        rc |= bench_verify(270);
        return rc;
    }
    if (strcmp(what, "rot") == 0) {
        int deg = argc > 3 ? atoi(argv[3]) : 90;
        bench_rot(frames, deg);
        return 0;
    }
    int landscape = argc > 3 && strcmp(argv[3], "landscape") == 0;
    int rgb565 = argc > 4 && strcmp(argv[4], "565") == 0;
    bench_present(frames, landscape, rgb565);
    return 0;
}
