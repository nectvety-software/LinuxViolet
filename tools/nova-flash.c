/* Write a boot/recovery image to its partition from the running system,
 * without recovery: chunked copy, fsync, then byte-for-byte read-back. */
#include <fcntl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHUNK (1024 * 1024)

struct target {
    const char *name;
    const char *node;
};

static struct target targets[] = {
    { "boot", "/dev/mmcblk0p76" },
    { "recovery", "/dev/mmcblk0p77" },
};

static int copy_in(int src, int dst, off_t size, unsigned char *buf)
{
    off_t done = 0;
    while (done < size) {
        size_t want = (size - done) > CHUNK ? CHUNK : (size_t)(size - done);
        ssize_t r = read(src, buf, want);
        if (r <= 0) {
            perror("read image");
            return -1;
        }
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(dst, buf + off, (size_t)(r - off));
            if (w <= 0) {
                perror("write partition");
                return -1;
            }
            off += w;
        }
        done += r;
        if ((done % (8 * CHUNK)) == 0 || done == size)
            printf("  %lld / %lld MiB\n", (long long)(done >> 20),
                   (long long)(size >> 20));
    }
    return 0;
}

static int verify(int src, int dst, off_t size, unsigned char *a, unsigned char *b)
{
    off_t done = 0;
    if (lseek(src, 0, SEEK_SET) != 0 || lseek(dst, 0, SEEK_SET) != 0) {
        perror("lseek");
        return -1;
    }
    while (done < size) {
        size_t want = (size - done) > CHUNK ? CHUNK : (size_t)(size - done);
        ssize_t r1 = read(src, a, want);
        ssize_t r2 = read(dst, b, want);
        if (r1 != (ssize_t)want || r2 != (ssize_t)want) {
            fprintf(stderr, "short read during verify at %lld\n", (long long)done);
            return -1;
        }
        if (memcmp(a, b, want)) {
            fprintf(stderr, "MISMATCH at offset %lld\n", (long long)done);
            return -1;
        }
        done += want;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: nova-flash <img> <boot|recovery> --yes\n");
        return 2;
    }
    struct target *t = NULL;
    for (size_t i = 0; i < sizeof targets / sizeof targets[0]; i++)
        if (!strcmp(argv[2], targets[i].name))
            t = &targets[i];
    if (!t) {
        fprintf(stderr, "unknown target %s\n", argv[2]);
        return 2;
    }
    int yes = 0;
    for (int i = 3; i < argc; i++)
        if (!strcmp(argv[i], "--yes"))
            yes = 1;
    if (!yes) {
        fprintf(stderr, "refusing without --yes\n");
        return 2;
    }

    int src = open(argv[1], O_RDONLY);
    if (src < 0) {
        perror("open image");
        return 1;
    }
    struct stat st;
    if (fstat(src, &st) < 0) {
        perror("fstat");
        return 1;
    }
    int dst = open(t->node, O_RDWR);
    if (dst < 0) {
        perror("open partition");
        return 1;
    }
    unsigned long long partsz = 0;
    ioctl(dst, BLKGETSIZE64, &partsz);
    printf("nova-flash: %s = %s (%llu MiB), image %lld MiB\n", t->name, t->node,
           partsz >> 20, (long long)(st.st_size >> 20));
    if ((unsigned long long)st.st_size > partsz) {
        fprintf(stderr, "image larger than partition, refusing\n");
        return 1;
    }

    unsigned char *a = malloc(CHUNK), *b = malloc(CHUNK);
    if (!a || !b) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    if (copy_in(src, dst, st.st_size, a) < 0)
        return 1;
    if (fsync(dst) < 0) {
        perror("fsync");
        return 1;
    }
    if (verify(src, dst, st.st_size, a, b) < 0)
        return 1;
    fsync(dst);
    close(dst);
    close(src);
    printf("VERIFIED: %s (%s) written and read back byte for byte\n", t->name,
           t->node);
    return 0;
}
