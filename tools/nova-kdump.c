/* Print the tail of /dev/kmsg that matches a keyword (default "NOVA"). */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    const char *key = argc > 1 ? argv[1] : "NOVA";
    char buf[8192];
    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/kmsg");
        return 1;
    }
    int hits = 0;
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n < 0) {
            if (errno == EAGAIN)
                break;
            perror("read /dev/kmsg");
            return 1;
        }
        if (n == 0)
            break;
        buf[n] = 0;
        if (strstr(buf, key)) {
            char *nl = strchr(buf, '\n');
            if (nl)
                *nl = 0;
            printf("%s\n", buf);
            hits++;
        }
    }
    printf("-- %d lines matching %s\n", hits, key);
    return 0;
}
