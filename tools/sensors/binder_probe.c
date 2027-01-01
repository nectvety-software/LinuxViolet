#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/sysmacros.h>

#define BINDER_VERSION _IOWR('b', 9, int)

int main(void) {
    const char *names[] = {"binder", "hwbinder", "vndbinder"};
    for (int minor = 0; minor < 4; minor++) {
        char path[128];
        snprintf(path, sizeof(path), "/tmp/btest_%d", minor);
        unlink(path);
        if (mknod(path, S_IFCHR | 0600, makedev(495, minor)) != 0) {
            perror("mknod");
            continue;
        }
        int fd = open(path, O_RDWR | O_NONBLOCK);
        if (fd < 0) {
            perror("open");
            continue;
        }
        int ver = -1;
        int rc = ioctl(fd, BINDER_VERSION, &ver);
        printf("minor %d: open ok, BINDER_VERSION rc=%d ver=%d errno=%d\n", minor, rc, ver, rc < 0 ? errno : 0);
        close(fd);
        unlink(path);
    }
    return 0;
}
