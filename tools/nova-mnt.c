/* Device helper: mkdir -p, ext4 probe, PPM shrink and base64 dump.
   The NovaLinux initramfs ships no coreutils and no image tooling. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>

static int mkdirp(const char *path) {
    char buf[512];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(buf, 0755) != 0 && errno != EEXIST) return 1;
        *p = '/';
    }
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) return 1;
    return 0;
}

static int dump_b64(const char *path) {
    static const char tab[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror("open");
        return 1;
    }
    unsigned char buf[3];
    size_t n;
    while ((n = fread(buf, 1, 3, f)) > 0) {
        unsigned v = (unsigned)buf[0] << 16;
        if (n > 1) v |= (unsigned)buf[1] << 8;
        if (n > 2) v |= buf[2];
        putchar(tab[(v >> 18) & 63]);
        putchar(tab[(v >> 12) & 63]);
        putchar(n > 1 ? tab[(v >> 6) & 63] : '=');
        putchar(n > 2 ? tab[v & 63] : '=');
    }
    fclose(f);
    putchar('\n');
    return 0;
}

static int shrink(const char *in, const char *out, int n) {
    FILE *f = fopen(in, "rb");
    if (!f) {
        perror("open in");
        return 1;
    }
    char magic[3] = {0};
    int w = 0, h = 0, maxv = 0;
    if (fscanf(f, "%2s %d %d %d", magic, &w, &h, &maxv) != 4 || strcmp(magic, "P6")) {
        printf("bad ppm\n");
        return 1;
    }
    fgetc(f);
    size_t row = (size_t)w * 3;
    unsigned char *src = malloc(row);
    int ow = w / n, oh = h / n;
    if (ow > 512) ow = 512;
    FILE *o = fopen(out, "wb");
    if (!o || !src) {
        printf("alloc/open out failed\n");
        return 1;
    }
    fprintf(o, "P6\n%d %d\n255\n", ow, oh);
    unsigned long acc[3 * 512];
    unsigned char line[3 * 512];
    for (int y = 0; y < oh; y++) {
        memset(acc, 0, sizeof acc);
        for (int k = 0; k < n; k++) {
            if (fread(src, 1, row, f) != row) break;
            for (int x = 0; x < ow; x++)
                for (int c = 0; c < 3; c++)
                    acc[x * 3 + c] += src[(size_t)x * n * 3 + c];
        }
        for (int i = 0; i < ow * 3; i++)
            line[i] = (unsigned char)(acc[i] / n);
        fwrite(line, 1, (size_t)ow * 3, o);
    }
    fclose(o);
    fclose(f);
    free(src);
    printf("shrink %s -> %s %dx%d\n", in, out, ow, oh);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s mkdirp PATH | mount DEV DIR | shrink IN OUT N | b64 FILE\n", argv[0]);
        return 2;
    }
    if (!strcmp(argv[1], "mkdirp")) {
        int rc = mkdirp(argv[2]);
        printf("mkdirp %s %s\n", argv[2], rc ? strerror(errno) : "ok");
        return rc;
    }
    if (!strcmp(argv[1], "mount") && argc >= 4) {
        mkdirp(argv[3]);
        int rc = mount(argv[2], argv[3], "ext4", 0, NULL);
        printf("mount %s -> %s rc=%d %s\n", argv[2], argv[3], rc,
               rc ? strerror(errno) : "ok");
        return rc ? 1 : 0;
    }
    if (!strcmp(argv[1], "shrink") && argc >= 5) {
        int n = atoi(argv[4]);
        return shrink(argv[2], argv[3], n < 1 ? 1 : n);
    }
    if (!strcmp(argv[1], "b64")) {
        return dump_b64(argv[2]);
    }
    fprintf(stderr, "bad usage\n");
    return 2;
}
