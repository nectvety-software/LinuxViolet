/* Minimal Android BCB writer + reboot for NovaLinux (no dd/reboot binary). */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: nova-bcb set|clear|show|reboot\n");
        return 2;
    }
    unsigned char buf[2048];
    memset(buf, 0, sizeof buf);
    int fd = open("/dev/mmcblk0p50", O_RDWR);
    if (fd < 0) {
        perror("open misc");
        return 1;
    }
    if (!strcmp(argv[1], "show")) {
        if (read(fd, buf, sizeof buf) != (ssize_t)sizeof buf) {
            perror("read misc");
            return 1;
        }
        printf("bcb=%.64s\n", buf);
        close(fd);
        return 0;
    }
    if (!strcmp(argv[1], "set")) {
        strcpy((char *)buf, "boot-recovery");
    } else if (!strcmp(argv[1], "clear") || !strcmp(argv[1], "reboot")) {
        memset(buf, 0, sizeof buf);
    } else {
        fprintf(stderr, "unknown mode %s\n", argv[1]);
        return 2;
    }
    if (write(fd, buf, sizeof buf) != (ssize_t)sizeof buf) {
        perror("write misc");
        return 1;
    }
    fsync(fd);
    close(fd);
    printf("misc %s ok\n", argv[1]);
    if (!strcmp(argv[1], "reboot")) {
        sync();
        reboot(RB_AUTOBOOT);
    }
    return 0;
}
