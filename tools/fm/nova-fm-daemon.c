#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define FM_PORT 17850
#define FM_DEVICE "/dev/radio0"
static int radio_fd = -1;

static int tuner_present(void) {
    struct stat st;
    return stat(FM_DEVICE, &st) == 0;
}
static int set_frequency(unsigned khz) {
    struct v4l2_frequency f;
    if (radio_fd < 0) return -ENODEV;
    if (khz < 87500 || khz > 108000) return -EINVAL;
    memset(&f, 0, sizeof(f));
    f.tuner = 0;
    f.type = V4L2_TUNER_RADIO;
    f.frequency = khz * 16U;
    if (ioctl(radio_fd, VIDIOC_S_FREQUENCY, &f) < 0) return -errno;
    return 0;
}
static void handle_command(int fd, char *cmd) {
    char reply[128];
    unsigned khz = 0;
    int rc = 0;
    if (!strcmp(cmd, "STATUS")) {
        snprintf(reply, sizeof(reply), "OK TUNER=%d\n", tuner_present());
    } else if (!strcmp(cmd, "POWER 1")) {
        if (!tuner_present()) {
            snprintf(reply, sizeof(reply), "ERR NO_TUNER\n");
        } else if (radio_fd >= 0) {
            snprintf(reply, sizeof(reply), "OK POWER=1\n");
        } else {
            radio_fd = open(FM_DEVICE, O_RDWR | O_CLOEXEC);
            if (radio_fd < 0) snprintf(reply, sizeof(reply), "ERR OPEN=%d\n", errno);
            else snprintf(reply, sizeof(reply), "OK POWER=1\n");
        }
    } else if (!strcmp(cmd, "POWER 0")) {
        if (radio_fd >= 0) close(radio_fd);
        radio_fd = -1;
        snprintf(reply, sizeof(reply), "OK POWER=0\n");
    } else if (sscanf(cmd, "TUNE %u", &khz) == 1) {
        rc = set_frequency(khz);
        if (rc) snprintf(reply, sizeof(reply), "ERR TUNE=%d\n", -rc);
        else snprintf(reply, sizeof(reply), "OK FREQ=%u\n", khz);
    } else if (!strcmp(cmd, "SCAN")) {
        snprintf(reply, sizeof(reply), "ERR SEEK_UNSUPPORTED\n");
    } else if (!strcmp(cmd, "MUTE 0") || !strcmp(cmd, "MUTE 1")) {
        snprintf(reply, sizeof(reply), "ERR AUDIO_ROUTE_PENDING\n");
    } else {
        snprintf(reply, sizeof(reply), "ERR BAD_COMMAND\n");
    }
    fprintf(stderr, "nova-fm-daemon: reply=%s", reply);
    (void)send(fd, reply, strlen(reply), MSG_NOSIGNAL);
}
int main(void) {
    int server = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    struct sockaddr_in addr;
    if (server < 0) { perror("socket"); return 1; }
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(FM_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind"); close(server); return 1;
    }
    if (listen(server, 4) < 0) { perror("listen"); close(server); return 1; }
    fprintf(stderr, "nova-fm-daemon: listening 127.0.0.1:%d tuner=%d\n",
            FM_PORT, tuner_present());
    for (;;) {
        int client = accept(server, NULL, NULL);
        if (client < 0) { if (errno == EINTR) continue; perror("accept"); break; }
        char cmd[96];
        ssize_t n = recv(client, cmd, sizeof(cmd) - 1, 0);
        if (n > 0) {
            cmd[n] = '\0';
            char *nl = strchr(cmd, '\n'); if (nl) *nl = '\0';
            fprintf(stderr, "nova-fm-daemon: command=%s\\n", cmd);
            handle_command(client, cmd);
        }
        close(client);
    }
    if (radio_fd >= 0) close(radio_fd);
    close(server);
    return 0;
}
