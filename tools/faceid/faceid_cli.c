/* Real camera Face ID provider CLI, packaged as `nova-camera --faceid` and
 * exposed on the OS as `/usr/bin/nova-faceid`.
 *
 * Backends:
 *   status   - READY backend=uvc|internal or UNAVAILABLE
 *   enroll   - capture N frames, detect face + liveness, write NOVAFACE template
 *   verify   - capture N frames, compare against primary/alternate template
 *   selftest - deterministic synthetic-face test (host build/device smoke)
 *
 * Diagnostic `--image FILE` (repeatable) bypasses camera capture.
 */
#include "faceid.h"
#include "cam.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* stb_image implementation lives in cam.c (STB_IMAGE_IMPLEMENTATION). */
extern unsigned char *stbi_load(char const *filename, int *x, int *y,
                                int *channels_in_file, int desired_channels);
extern void stbi_image_free(void *retval_from_stbi_load);

#define MAX_IMAGES 8
#define DEFAULT_SAMPLES 3
#define LIVENESS_DIFF_MIN 50   /* mean abs luma diff * 100 */

typedef struct {
    char backend[16];
    char device[64];
    char cmd[300];
    int ready;
} faceid_provider_t;

static const char *capture_cmd_from_config(void)
{
    static char buf[300];
    buf[0] = 0;
    const char *env = getenv("NOVA_FACEID_CAPTURE_CMD");
    if(env && *env) {
        snprintf(buf, sizeof(buf), "%s", env);
        return buf;
    }
    FILE *f = fopen("/opt/state/faceid_capture_cmd", "r");
    if(!f) return NULL;
    if(!fgets(buf, sizeof(buf), f)) {
        fclose(f);
        return NULL;
    }
    fclose(f);
    size_t n = strlen(buf);
    while(n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' '))
        buf[--n] = 0;
    return n > 0 ? buf : NULL;
}

static int probe_provider(faceid_provider_t *p)
{
    memset(p, 0, sizeof(*p));
    const char *cmd = capture_cmd_from_config();
    if(cmd && *cmd) {
        snprintf(p->backend, sizeof(p->backend), "internal");
        snprintf(p->cmd, sizeof(p->cmd), "%s", cmd);
        p->ready = 1;
        return 1;
    }
    char paths[8][32], names[8][32];
    int n = cam_scan(paths, names, 8);
    if(n > 0) {
        snprintf(p->backend, sizeof(p->backend), "uvc");
        snprintf(p->device, sizeof(p->device), "%s", paths[0]);
        p->ready = 1;
        return 1;
    }
    return 0;
}

static int load_frame_file(const char *path, void *ctx,
                           int (*cb)(const uint8_t *, int, int, void *))
{
    int w = 0, h = 0, ch = 0;
    unsigned char *rgb = stbi_load(path, &w, &h, &ch, 3);
    if(!rgb) return -1;
    int r = cb(rgb, w, h, ctx);
    stbi_image_free(rgb);
    return r;
}

typedef int (*frame_cb_t)(const uint8_t *, int, int, void *);

/* Capture `want` frames and call cb on each. Returns frames delivered or
 * negative when the provider/camera is unavailable. */
static int capture_frames(char **images, int n_images, int want,
                          frame_cb_t cb, void *ctx)
{
    if(n_images > 0) {
        int got = 0;
        for(int i = 0; i < n_images && got < want; i++) {
            if(load_frame_file(images[i], ctx, cb) < 0)
                return -2;
            got++;
        }
        return got;
    }
    faceid_provider_t p;
    if(!probe_provider(&p)) return -2;
    int got = 0;
    if(!strcmp(p.backend, "internal")) {
        for(int i = 0; i < want; i++) {
            char tmp[256];
            snprintf(tmp, sizeof(tmp), "/tmp/nova-faceid-%d-%d.img",
                     (int)getpid(), i);
            setenv("NOVA_FACEID_FRAME", tmp, 1);
            int rc = system(p.cmd);
            if(rc == 0 && load_frame_file(tmp, ctx, cb) >= 0)
                got++;
            unlink(tmp);
        }
        return got;
    }
    if(cam_open(p.device) != 0) return -2;
    if(cam_start() != 0) {
        cam_close();
        return -2;
    }
    time_t deadline = time(NULL) + 6;
    int attempts = 0;
    while(got < want && attempts < 60 && time(NULL) <= deadline) {
        attempts++;
        const void *data = NULL;
        int len = 0;
        int r = cam_frame(500, &data, &len);
        if(r <= 0) continue;
        const unsigned char *rgb = NULL;
        int w = 0, h = 0;
        if(cam_decode(data, len, &rgb, &w, &h)) {
            if(cb(rgb, w, h, ctx) >= 0)
                got++;
        }
    }
    cam_stop();
    cam_close();
    return got;
}

/* ---------------- template averaging ---------------- */
static int average_templates(const fid_template_t *in, int n, fid_template_t *out)
{
    if(n <= 0 || !in || !out) return 0;
    int32_t sum[FID_TEMPLATE_LEN];
    memset(sum, 0, sizeof(sum));
    for(int k = 0; k < n; k++)
        for(int i = 0; i < FID_TEMPLATE_LEN; i++)
            sum[i] += in[k].vec[i];
    double mean[FID_TEMPLATE_LEN];
    double norm = 0.0;
    for(int i = 0; i < FID_TEMPLATE_LEN; i++) {
        mean[i] = (double)sum[i] / n;
        norm += mean[i] * mean[i];
    }
    if(norm <= 1e-6) return 0;
    norm = sqrt(norm);
    memset(out, 0, sizeof(*out));
    memcpy(out->magic, FID_TEMPLATE_MAGIC, 8);
    out->version = FID_TEMPLATE_VERSION;
    out->dim = FID_TEMPLATE_DIM;
    out->threshold = FID_MATCH_THRESHOLD;
    for(int i = 0; i < FID_TEMPLATE_LEN; i++) {
        long q = lround(mean[i] / norm * 64.0);
        if(q > 127) q = 127;
        if(q < -127) q = -127;
        out->vec[i] = (int8_t)q;
    }
    return 1;
}

/* ---------------- capture contexts ---------------- */
typedef struct {
    fid_template_t valid[8];
    int nvalid;
    int nframes;
    uint8_t prev[FID_LUMA_W * FID_LUMA_H];
    uint8_t cur[FID_LUMA_W * FID_LUMA_H];
    int have_prev;
    int max_motion;
} enroll_ctx_t;

static int enroll_frame(const uint8_t *rgb, int w, int h, void *vctx)
{
    enroll_ctx_t *c = (enroll_ctx_t *)vctx;
    c->nframes++;
    fid_luma_sig(rgb, w, h, c->cur);
    if(c->have_prev) {
        int d = fid_luma_diff(c->prev, c->cur);
        if(d > c->max_motion) c->max_motion = d;
    }
    memcpy(c->prev, c->cur, sizeof(c->prev));
    c->have_prev = 1;
    if(c->nvalid < 8) {
        fid_template_t t;
        if(fid_extract_template(rgb, w, h, &t))
            c->valid[c->nvalid++] = t;
    }
    return 0;
}

typedef struct {
    fid_template_t tpl[2];
    int ntpl;
    int nframes;
    int nvalid;
    int best_score;
    uint8_t prev[FID_LUMA_W * FID_LUMA_H];
    uint8_t cur[FID_LUMA_W * FID_LUMA_H];
    int have_prev;
    int max_motion;
} verify_ctx_t;

static int verify_frame(const uint8_t *rgb, int w, int h, void *vctx)
{
    verify_ctx_t *c = (verify_ctx_t *)vctx;
    c->nframes++;
    fid_luma_sig(rgb, w, h, c->cur);
    if(c->have_prev) {
        int d = fid_luma_diff(c->prev, c->cur);
        if(d > c->max_motion) c->max_motion = d;
    }
    memcpy(c->prev, c->cur, sizeof(c->prev));
    c->have_prev = 1;
    fid_template_t t;
    if(fid_extract_template(rgb, w, h, &t)) {
        c->nvalid++;
        for(int i = 0; i < c->ntpl; i++) {
            int sc = fid_template_match(&c->tpl[i], &t);
            if(sc > c->best_score) c->best_score = sc;
        }
    }
    return 0;
}

/* ---------------- selftest synthetic frames ---------------- */
static uint32_t rng_state = 0x12345678u;
static uint32_t rng_next(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return x;
}

static void draw_ellipse(uint8_t *rgb, int w, int h, int cx, int cy,
                         int rx, int ry, int r, int g, int b)
{
    for(int y = cy - ry; y <= cy + ry; y++) {
        if(y < 0 || y >= h) continue;
        for(int x = cx - rx; x <= cx + rx; x++) {
            if(x < 0 || x >= w) continue;
            int dx = x - cx, dy = y - cy;
            if((long)dx * dx * ry * ry + (long)dy * dy * rx * rx <=
               (long)rx * rx * ry * ry) {
                uint8_t *p = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3;
                p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b;
            }
        }
    }
}

static void draw_rect(uint8_t *rgb, int w, int h, int x0, int y0,
                      int x1, int y1, int r, int g, int b)
{
    for(int y = y0; y < y1; y++) {
        if(y < 0 || y >= h) continue;
        for(int x = x0; x < x1; x++) {
            if(x < 0 || x >= w) continue;
            uint8_t *p = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3;
            p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b;
        }
    }
}

static void make_test_face(uint8_t *rgb, int w, int h, int variant, int frame)
{
    for(int y = 0; y < h; y++) {
        for(int x = 0; x < w; x++) {
            uint8_t *p = rgb + ((size_t)y * (size_t)w + (size_t)x) * 3;
            int v = (x * 3 + y) / 17;
            if(variant == 0) {
                p[0] = (uint8_t)(22 + v % 12);
                p[1] = (uint8_t)(38 + v % 16);
                p[2] = (uint8_t)(58 + v % 18);
            } else {
                p[0] = (uint8_t)(42 + v % 12);
                p[1] = (uint8_t)(42 + v % 10);
                p[2] = (uint8_t)(30 + v % 12);
            }
        }
    }
    if(variant == 0) {
        draw_ellipse(rgb, w, h, 160, 124, 48, 58, 224, 172, 146);
        draw_ellipse(rgb, w, h, 142, 108, 6, 4, 35, 24, 20);
        draw_ellipse(rgb, w, h, 178, 108, 6, 4, 35, 24, 20);
        draw_rect(rgb, w, h, 148, 146, 172, 151, 120, 58, 58);
        draw_ellipse(rgb, w, h, 160, 86, 50, 22, 36, 26, 24);
    } else {
        draw_ellipse(rgb, w, h, 154, 132, 38, 48, 206, 156, 128);
        draw_ellipse(rgb, w, h, 141, 118, 5, 5, 35, 25, 22);
        draw_ellipse(rgb, w, h, 169, 118, 5, 5, 35, 25, 22);
        draw_rect(rgb, w, h, 146, 150, 164, 155, 120, 58, 58);
        draw_ellipse(rgb, w, h, 150, 92, 44, 26, 70, 54, 38);
    }
    int delta = (frame % 3) * 3 - 3;
    for(int i = 0; i < w * h * 3; i++) {
        int noise = (int)(rng_next() % 5) - 2;
        int v = (int)rgb[i] + delta + noise;
        rgb[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}

static int cmd_selftest(void)
{
    const int w = 320, h = 240;
    uint8_t *rgb = malloc((size_t)w * (size_t)h * 3);
    if(!rgb) return 2;
    fid_template_t a[3], b[3];
    int na = 0, nb = 0;
    rng_state = 0x12345678u;
    for(int f = 0; f < 3; f++) {
        make_test_face(rgb, w, h, 0, f);
        if(fid_extract_template(rgb, w, h, &a[na])) na++;
    }
    for(int f = 0; f < 3; f++) {
        make_test_face(rgb, w, h, 1, f);
        if(fid_extract_template(rgb, w, h, &b[nb])) nb++;
    }
    free(rgb);
    if(na < 2 || nb < 2) {
        fprintf(stderr, "selftest: face detection failed a=%d b=%d\n", na, nb);
        return 1;
    }
    fid_template_t ta, tb;
    if(!average_templates(a, na, &ta) || !average_templates(b, nb, &tb)) {
        fprintf(stderr, "selftest: average failed\n");
        return 1;
    }
    int same = fid_template_match(&ta, &a[0]);
    int diff = fid_template_match(&ta, &tb);
    uint8_t buf[FID_TEMPLATE_BYTES];
    fid_template_t rt;
    if(fid_template_to_bytes(&ta, buf, sizeof(buf)) != FID_TEMPLATE_BYTES ||
       !fid_template_from_bytes(buf, sizeof(buf), &rt) ||
       fid_template_match(&ta, &rt) != 1000 ||
       fid_template_from_bytes(buf, 10, &rt)) {
        fprintf(stderr, "selftest: template serialization failed\n");
        return 1;
    }
    int motion = 0;
    rng_state = 0x9e3779b9u;
    uint8_t s1[FID_LUMA_W * FID_LUMA_H], s2[FID_LUMA_W * FID_LUMA_H];
    uint8_t *f1 = malloc((size_t)w * (size_t)h * 3);
    uint8_t *f2 = malloc((size_t)w * (size_t)h * 3);
    if(!f1 || !f2) { free(f1); free(f2); return 2; }
    make_test_face(f1, w, h, 0, 0);
    make_test_face(f2, w, h, 0, 1);
    fid_luma_sig(f1, w, h, s1);
    fid_luma_sig(f2, w, h, s2);
    motion = fid_luma_diff(s1, s2);
    free(f1); free(f2);
    if(same < FID_MATCH_THRESHOLD || diff >= FID_MATCH_THRESHOLD || motion < LIVENESS_DIFF_MIN) {
        fprintf(stderr,
                "selftest failed same=%d diff=%d motion=%d threshold=%d\n",
                same, diff, motion, FID_MATCH_THRESHOLD);
        return 1;
    }
    printf("FACEID_SELFTEST_PASS same=%d diff=%d motion=%d threshold=%d\n",
           same, diff, motion, FID_MATCH_THRESHOLD);
    return 0;
}

/* ---------------- CLI ---------------- */
static void usage(void)
{
    fprintf(stderr,
        "usage: nova-faceid status\n"
        "       nova-faceid enroll --out FILE [--samples N] [--image FILE]...\n"
        "       nova-faceid verify --template FILE [--alt FILE] [--samples N] [--image FILE]...\n"
        "       nova-faceid selftest\n");
}

int faceid_cli_main(int argc, char **argv)
{
    if(argc < 2) {
        usage();
        return 2;
    }
    const char *cmd = argv[1];
    if(!strcmp(cmd, "selftest"))
        return cmd_selftest();
    if(!strcmp(cmd, "status")) {
        faceid_provider_t p;
        int ready = probe_provider(&p);
        int json = 0;
        for(int i = 2; i < argc; i++)
            if(!strcmp(argv[i], "--json")) json = 1;
        if(json) {
            if(ready)
                printf("{\"ready\":true,\"backend\":\"%s\",\"device\":\"%s\",\"capture_cmd\":\"%s\"}\n",
                       p.backend, p.device, p.cmd);
            else
                printf("{\"ready\":false,\"reason\":\"no_camera_driver\"}\n");
        } else {
            if(ready) {
                if(p.device[0])
                    printf("READY backend=%s device=%s\n", p.backend, p.device);
                else
                    printf("READY backend=%s capture_cmd=%s\n", p.backend, p.cmd);
            } else {
                printf("UNAVAILABLE reason=no_camera_driver\n");
            }
        }
        return ready ? 0 : 1;
    }
    if(!strcmp(cmd, "enroll")) {
        const char *out = NULL;
        char *images[MAX_IMAGES];
        int n_images = 0, samples = DEFAULT_SAMPLES, json = 0;
        for(int i = 2; i < argc; i++) {
            if(!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
            else if(!strcmp(argv[i], "--samples") && i + 1 < argc) samples = atoi(argv[++i]);
            else if(!strcmp(argv[i], "--image") && i + 1 < argc) {
                if(n_images < MAX_IMAGES) images[n_images++] = argv[++i];
            } else if(!strcmp(argv[i], "--json")) json = 1;
            else { fprintf(stderr, "unknown option: %s\n", argv[i]); return 2; }
        }
        if(!out) { usage(); return 2; }
        if(samples < 1) samples = 1;
        if(samples > 6) samples = 6;
        int want = n_images > 0 ? n_images : samples;
        enroll_ctx_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        int got = capture_frames(images, n_images, want, enroll_frame, &ctx);
        if(got < 0) {
            if(json) printf("{\"ok\":false,\"error\":\"unavailable\"}\n");
            else fprintf(stderr, "UNAVAILABLE reason=no_camera_driver\n");
            return 2;
        }
        int need = want >= 2 ? 2 : 1;
        if(ctx.nframes >= 2 && ctx.max_motion < LIVENESS_DIFF_MIN) {
            if(json) printf("{\"ok\":false,\"error\":\"liveness\",\"motion\":%d}\n", ctx.max_motion);
            else fprintf(stderr, "ENROLL_FAIL liveness motion=%d\n", ctx.max_motion);
            return 1;
        }
        if(ctx.nvalid < need) {
            if(json) printf("{\"ok\":false,\"error\":\"no_face\",\"valid\":%d}\n", ctx.nvalid);
            else fprintf(stderr, "ENROLL_FAIL no_face valid=%d/%d\n", ctx.nvalid, ctx.nframes);
            return 1;
        }
        fid_template_t avg;
        if(!average_templates(ctx.valid, ctx.nvalid, &avg) || !fid_write_template(out, &avg)) {
            if(json) printf("{\"ok\":false,\"error\":\"write\"}\n");
            else fprintf(stderr, "ENROLL_FAIL write %s\n", out);
            return 2;
        }
        if(json)
            printf("{\"ok\":true,\"valid\":%d,\"frames\":%d,\"motion\":%d,\"threshold\":%d}\n",
                   ctx.nvalid, ctx.nframes, ctx.max_motion, avg.threshold);
        else
            printf("ENROLL_OK valid=%d frames=%d motion=%d threshold=%d\n",
                   ctx.nvalid, ctx.nframes, ctx.max_motion, avg.threshold);
        return 0;
    }
    if(!strcmp(cmd, "verify")) {
        const char *tpl = NULL, *alt = NULL;
        char *images[MAX_IMAGES];
        int n_images = 0, samples = DEFAULT_SAMPLES, json = 0;
        for(int i = 2; i < argc; i++) {
            if(!strcmp(argv[i], "--template") && i + 1 < argc) tpl = argv[++i];
            else if(!strcmp(argv[i], "--alt") && i + 1 < argc) alt = argv[++i];
            else if(!strcmp(argv[i], "--samples") && i + 1 < argc) samples = atoi(argv[++i]);
            else if(!strcmp(argv[i], "--image") && i + 1 < argc) {
                if(n_images < MAX_IMAGES) images[n_images++] = argv[++i];
            } else if(!strcmp(argv[i], "--json")) json = 1;
            else { fprintf(stderr, "unknown option: %s\n", argv[i]); return 2; }
        }
        if(!tpl) { usage(); return 2; }
        if(samples < 1) samples = 1;
        if(samples > 6) samples = 6;
        verify_ctx_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.best_score = -1000;
        if(!fid_read_template(tpl, &ctx.tpl[ctx.ntpl])) {
            if(json) printf("{\"ok\":false,\"error\":\"bad_template\"}\n");
            else fprintf(stderr, "VERIFY_FAIL bad_template\n");
            return 2;
        }
        ctx.ntpl++;
        if(alt && fid_read_template(alt, &ctx.tpl[ctx.ntpl])) ctx.ntpl++;
        int want = n_images > 0 ? n_images : samples;
        int got = capture_frames(images, n_images, want, verify_frame, &ctx);
        if(got < 0) {
            if(json) printf("{\"ok\":false,\"error\":\"unavailable\"}\n");
            else fprintf(stderr, "UNAVAILABLE reason=no_camera_driver\n");
            return 2;
        }
        if(ctx.nframes >= 2 && ctx.max_motion < LIVENESS_DIFF_MIN) {
            if(json) printf("{\"ok\":false,\"error\":\"liveness\",\"motion\":%d}\n", ctx.max_motion);
            else fprintf(stderr, "NO_MATCH reason=liveness motion=%d\n", ctx.max_motion);
            return 1;
        }
        if(ctx.nvalid < 1) {
            if(json) printf("{\"ok\":false,\"error\":\"no_face\"}\n");
            else fprintf(stderr, "NO_MATCH reason=no_face\n");
            return 1;
        }
        int threshold = ctx.tpl[0].threshold;
        if(ctx.best_score >= threshold) {
            if(json) printf("{\"ok\":true,\"match\":true,\"score\":%d,\"threshold\":%d,\"motion\":%d}\n",
                            ctx.best_score, threshold, ctx.max_motion);
            else printf("MATCH score=%d threshold=%d motion=%d\n",
                        ctx.best_score, threshold, ctx.max_motion);
            return 0;
        }
        if(json) printf("{\"ok\":true,\"match\":false,\"score\":%d,\"threshold\":%d,\"motion\":%d}\n",
                        ctx.best_score, threshold, ctx.max_motion);
        else fprintf(stderr, "NO_MATCH score=%d threshold=%d motion=%d\n",
                     ctx.best_score, threshold, ctx.max_motion);
        return 1;
    }
    usage();
    return 2;
}
