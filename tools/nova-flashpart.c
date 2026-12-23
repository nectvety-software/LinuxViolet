/* Partitions writer/receiver for the NovaLinux recovery image: it has no dd,
   no cat and no chmod, so this one static binary does the whole flash job. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

static char buf[1 << 20];

static int recv_to(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (fd < 0) {
        perror("open out");
        return 1;
    }
    long long total = 0;
    for (;;) {
        ssize_t n = read(0, buf, sizeof buf);
        if (n < 0) {
            perror("read stdin");
            return 1;
        }
        if (n == 0) {
            break;
        }
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(fd, buf + off, (size_t)(n - off));
            if (w <= 0) {
                perror("write out");
                return 1;
            }
            off += w;
        }
        total += n;
    }
    fsync(fd);
    close(fd);
    printf("recv %s bytes=%lld\n", path, total);
    return 0;
}

static int flash(const char *src, const char *dev) {
    int in = open(src, O_RDONLY);
    if (in < 0) {
        perror("open src");
        return 1;
    }
    int out = open(dev, O_RDWR);
    if (out < 0) {
        perror("open dev");
        return 1;
    }
    long long total = 0;
    for (;;) {
        ssize_t n = read(in, buf, sizeof buf);
        if (n < 0) {
            perror("read src");
            return 1;
        }
        if (n == 0) {
            break;
        }
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w <= 0) {
                perror("write dev");
                return 1;
            }
            off += w;
        }
        total += n;
    }
    fsync(out);
    /* Read back and compare every byte with the source before reporting OK. */
    if (lseek(in, 0, SEEK_SET) < 0 || lseek(out, 0, SEEK_SET) < 0) {
        perror("seek");
        return 1;
    }
    long long checked = 0;
    static char back[1 << 20];
    for (;;) {
        ssize_t a = read(in, buf, sizeof buf);
        if (a <= 0) {
            break;
        }
        ssize_t b = read(out, back, (size_t)a);
        if (b != a) {
            printf("verify: short read got=%zd want=%zd at %lld\n", b, a, checked);
            return 1;
        }
        if (memcmp(buf, back, (size_t)a) != 0) {
            long i = 0;
            while (i < a && buf[i] == back[i]) {
                i++;
            }
            printf("verify: mismatch at offset %lld\n", checked + i);
            return 1;
        }
        checked += a;
    }
    close(in);
    close(out);
    printf("flash %s -> %s verified=%lld bytes\n", src, dev, checked);
    return 0;
}

static int bcb(const char *mode) {
    unsigned char block[2048];
    memset(block, 0, sizeof block);
    int fd = open("/dev/mmcblk0p50", O_RDWR);
    if (fd < 0) {
        perror("open misc");
        return 1;
    }
    if (!strcmp(mode, "set")) {
        strcpy((char *)block, "boot-recovery");
    }
    if (write(fd, block, sizeof block) != (ssize_t)sizeof block) {
        perror("write misc");
        return 1;
    }
    fsync(fd);
    close(fd);
    printf("bcb %s ok\n", mode);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s recv|flash|bcb|reboot ...\n", argv[0]);
        return 2;
    }
    if (!strcmp(argv[1], "recv") && argc >= 3) {
        return recv_to(argv[2]);
    }
    if (!strcmp(argv[1], "flash") && argc >= 4) {
        return flash(argv[2], argv[3]);
    }
    if (!strcmp(argv[1], "bcb") && argc >= 3) {
        return bcb(argv[2]);
    }
    if (!strcmp(argv[1], "reboot")) {
        bcb("clear");
        sync();
        reboot(RB_AUTOBOOT);
        return 0;
    }
    fprintf(stderr, "bad usage\n");
    return 2;
}
