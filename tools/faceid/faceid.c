#include "faceid.h"

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int rgb_skin(int r, int g, int b)
{
    int y = (77 * r + 150 * g + 29 * b) >> 8;
    int cb = 128 + ((-43 * r - 85 * g + 128 * b) >> 8);
    int cr = 128 + ((128 * r - 107 * g - 21 * b) >> 8);
    return y > 35 && cb >= 77 && cb <= 127 && cr >= 133 && cr <= 173 &&
           r > g && r > b;
}

int fid_detect_face(const uint8_t *rgb, int w, int h, fid_box_t *out)
{
    if(!rgb || !out || w < 8 || h < 8) return 0;
    int aw = w > 160 ? 160 : w;
    int ah = (int)((long)h * aw / w);
    if(ah < 8) ah = 8;
    if(ah > 160) ah = 160;
    size_t n = (size_t)aw * (size_t)ah;
    uint8_t *mask = calloc(n, 1);
    uint8_t *seen = calloc(n, 1);
    int *stack = malloc(n * sizeof(int));
    if(!mask || !seen || !stack) {
        free(mask); free(seen); free(stack);
        return 0;
    }
    for(int y = 0; y < ah; y++) {
        int sy = (int)((long)y * h / ah);
        for(int x = 0; x < aw; x++) {
            int sx = (int)((long)x * w / aw);
            const uint8_t *p = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3;
            if(rgb_skin(p[0], p[1], p[2]))
                mask[(size_t)y * (size_t)aw + (size_t)x] = 1;
        }
    }
    int best_area = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    for(int y = 0; y < ah; y++) {
        for(int x = 0; x < aw; x++) {
            size_t idx = (size_t)y * (size_t)aw + (size_t)x;
            if(!mask[idx] || seen[idx]) continue;
            int sp = 0, area = 0;
            int x0 = x, x1 = x, y0 = y, y1 = y;
            stack[sp++] = (int)idx;
            seen[idx] = 1;
            while(sp > 0) {
                int cur = stack[--sp];
                int cx = cur % aw, cy = cur / aw;
                area++;
                if(cx < x0) x0 = cx;
                if(cx > x1) x1 = cx;
                if(cy < y0) y0 = cy;
                if(cy > y1) y1 = cy;
                const int dx[4] = {1, -1, 0, 0};
                const int dy[4] = {0, 0, 1, -1};
                for(int k = 0; k < 4; k++) {
                    int nx = cx + dx[k], ny = cy + dy[k];
                    if(nx < 0 || nx >= aw || ny < 0 || ny >= ah) continue;
                    size_t ni = (size_t)ny * (size_t)aw + (size_t)nx;
                    if(mask[ni] && !seen[ni]) {
                        seen[ni] = 1;
                        stack[sp++] = (int)ni;
                    }
                }
            }
            if(area > best_area) {
                best_area = area;
                bx0 = x0; by0 = y0; bx1 = x1; by1 = y1;
            }
        }
    }
    free(mask); free(seen); free(stack);
    if(best_area < 25) return 0;
    int bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
    if(bw < 6 || bh < 6) return 0;
    if(bw * 100 < bh * 45 || bh * 100 < bw * 45) return 0;
    if(best_area * 100 < bw * bh * 18) return 0;
    double sx = (double)w / aw, sy = (double)h / ah;
    double fx0 = bx0 * sx, fx1 = (bx1 + 1) * sx;
    double fy0 = by0 * sy, fy1 = (by1 + 1) * sy;
    double fw = fx1 - fx0, fh = fy1 - fy0;
    double cx = (fx0 + fx1) * 0.5, cy = (fy0 + fy1) * 0.5;
    double side = (fw > fh ? fw : fh) * 1.30;
    if(side < 8.0) return 0;
    int ix = (int)(cx - side * 0.5), iy = (int)(cy - side * 0.5);
    int is = (int)side;
    if(ix < 0) ix = 0;
    if(iy < 0) iy = 0;
    if(ix + is > w) is = w - ix;
    if(iy + is > h) is = h - iy;
    if(is < 8) return 0;
    out->x = ix; out->y = iy; out->w = is; out->h = is;
    return 1;
}

int fid_extract_template(const uint8_t *rgb, int w, int h, fid_template_t *out)
{
    if(!rgb || !out) return 0;
    fid_box_t box;
    if(!fid_detect_face(rgb, w, h, &box)) return 0;
    int hist[256] = {0};
    uint8_t gray[FID_TEMPLATE_LEN];
    for(int ty = 0; ty < FID_TEMPLATE_DIM; ty++) {
        int sy = box.y + (int)((long)(ty * 2 + 1) * box.h / (FID_TEMPLATE_DIM * 2));
        for(int tx = 0; tx < FID_TEMPLATE_DIM; tx++) {
            int sx = box.x + (int)((long)(tx * 2 + 1) * box.w / (FID_TEMPLATE_DIM * 2));
            if(sx >= w) sx = w - 1;
            if(sy >= h) sy = h - 1;
            const uint8_t *p = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3;
            int g = (77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8;
            if(g < 0) g = 0;
            if(g > 255) g = 255;
            gray[ty * FID_TEMPLATE_DIM + tx] = (uint8_t)g;
            hist[g]++;
        }
    }
    int cdf[256], total = FID_TEMPLATE_LEN, cmin = 0;
    for(int i = 0; i < 256; i++) {
        cmin += hist[i];
        cdf[i] = cmin;
    }
    int first = 0;
    while(first < 255 && hist[first] == 0) first++;
    int denom = total - cdf[first];
    if(denom <= 0) return 0;
    double mean = 0.0;
    double eqv[FID_TEMPLATE_LEN];
    for(int i = 0; i < FID_TEMPLATE_LEN; i++) {
        int e = (int)lround((double)(cdf[gray[i]] - cdf[first]) * 255.0 / denom);
        if(e < 0) e = 0;
        if(e > 255) e = 255;
        eqv[i] = (double)e;
        mean += eqv[i];
    }
    mean /= FID_TEMPLATE_LEN;
    double var = 0.0;
    for(int i = 0; i < FID_TEMPLATE_LEN; i++) {
        double d = eqv[i] - mean;
        var += d * d;
    }
    var /= FID_TEMPLATE_LEN;
    if(var < 4.0) return 0;
    double inv = 1.0 / sqrt(var);
    memset(out, 0, sizeof(*out));
    memcpy(out->magic, FID_TEMPLATE_MAGIC, 8);
    out->version = FID_TEMPLATE_VERSION;
    out->dim = FID_TEMPLATE_DIM;
    out->threshold = FID_MATCH_THRESHOLD;
    for(int i = 0; i < FID_TEMPLATE_LEN; i++) {
        double v = (eqv[i] - mean) * inv * 64.0;
        long q = lround(v);
        if(q > 127) q = 127;
        if(q < -127) q = -127;
        out->vec[i] = (int8_t)q;
    }
    return 1;
}

int fid_template_match(const fid_template_t *a, const fid_template_t *b)
{
    if(!a || !b || a->dim != FID_TEMPLATE_DIM || b->dim != FID_TEMPLATE_DIM)
        return -1000;
    double dot = 0.0, na = 0.0, nb = 0.0;
    for(int i = 0; i < FID_TEMPLATE_LEN; i++) {
        double x = a->vec[i], y = b->vec[i];
        dot += x * y;
        na += x * x;
        nb += y * y;
    }
    if(na <= 0.0 || nb <= 0.0) return -1000;
    double sim = dot / sqrt(na * nb);
    int milli = (int)lround(sim * 1000.0);
    if(milli < -1000) milli = -1000;
    if(milli > 1000) milli = 1000;
    return milli;
}

int fid_template_to_bytes(const fid_template_t *t, uint8_t *out, size_t cap)
{
    if(!t || !out || cap < FID_TEMPLATE_BYTES) return 0;
    memset(out, 0, FID_TEMPLATE_BYTES);
    memcpy(out, FID_TEMPLATE_MAGIC, 8);
    out[8] = FID_TEMPLATE_VERSION;
    out[9] = FID_TEMPLATE_DIM;
    out[10] = (uint8_t)(t->threshold & 0xff);
    out[11] = (uint8_t)((t->threshold >> 8) & 0xff);
    for(int i = 0; i < FID_TEMPLATE_LEN; i++)
        out[16 + i] = (uint8_t)t->vec[i];
    return FID_TEMPLATE_BYTES;
}

int fid_template_from_bytes(const uint8_t *in, size_t len, fid_template_t *out)
{
    if(!in || !out || len < FID_TEMPLATE_BYTES) return 0;
    if(memcmp(in, FID_TEMPLATE_MAGIC, 8) != 0) return 0;
    if(in[8] != FID_TEMPLATE_VERSION || in[9] != FID_TEMPLATE_DIM) return 0;
    uint16_t th = (uint16_t)in[10] | ((uint16_t)in[11] << 8);
    if(th == 0 || th > 1000) th = FID_MATCH_THRESHOLD;
    memset(out, 0, sizeof(*out));
    memcpy(out->magic, FID_TEMPLATE_MAGIC, 8);
    out->version = FID_TEMPLATE_VERSION;
    out->dim = FID_TEMPLATE_DIM;
    out->threshold = th;
    for(int i = 0; i < FID_TEMPLATE_LEN; i++)
        out->vec[i] = (int8_t)in[16 + i];
    return 1;
}

int fid_write_template(const char *path, const fid_template_t *t)
{
    if(!path || !t) return 0;
    uint8_t buf[FID_TEMPLATE_BYTES];
    if(!fid_template_to_bytes(t, buf, sizeof(buf))) return 0;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if(fd < 0) return 0;
    ssize_t n = write(fd, buf, sizeof(buf));
    int ok = (n == (ssize_t)sizeof(buf));
    if(ok) fsync(fd);
    close(fd);
    if(!ok) {
        unlink(tmp);
        return 0;
    }
    chmod(tmp, 0600);
    if(rename(tmp, path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

int fid_read_template(const char *path, fid_template_t *t)
{
    if(!path || !t) return 0;
    FILE *f = fopen(path, "rb");
    if(!f) return 0;
    uint8_t buf[FID_TEMPLATE_BYTES];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);
    return fid_template_from_bytes(buf, n, t);
}

int fid_is_template_file(const char *path)
{
    if(!path) return 0;
    FILE *f = fopen(path, "rb");
    if(!f) return 0;
    char m[8];
    size_t n = fread(m, 1, sizeof(m), f);
    fclose(f);
    return n == 8 && memcmp(m, FID_TEMPLATE_MAGIC, 8) == 0;
}

void fid_luma_sig(const uint8_t *rgb, int w, int h, uint8_t *out)
{
    if(!rgb || !out || w < 1 || h < 1) return;
    for(int y = 0; y < FID_LUMA_H; y++) {
        int sy = (int)((long)y * h / FID_LUMA_H);
        for(int x = 0; x < FID_LUMA_W; x++) {
            int sx = (int)((long)x * w / FID_LUMA_W);
            const uint8_t *p = rgb + ((size_t)sy * (size_t)w + (size_t)sx) * 3;
            int g = (77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8;
            out[y * FID_LUMA_W + x] = (uint8_t)(g < 0 ? 0 : g > 255 ? 255 : g);
        }
    }
}

int fid_luma_diff(const uint8_t *a, const uint8_t *b)
{
    if(!a || !b) return 0;
    int total = 0;
    for(int i = 0; i < FID_LUMA_W * FID_LUMA_H; i++) {
        int d = (int)a[i] - (int)b[i];
        total += d < 0 ? -d : d;
    }
    /* mean absolute difference * 100 (e.g. 2.5 -> 250) */
    return (total * 100) / (FID_LUMA_W * FID_LUMA_H);
}
