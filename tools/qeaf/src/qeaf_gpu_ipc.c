/* qeaf_gpu_ipc.c - spawn/request/reap for the QEAF GPU helper. */
#include "qeaf_gpu_ipc.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define HELPER_PATH "/usr/bin/qeaf-gpu-helper"
#define IPC_TIMEOUT_MS 5000

static pid_t s_child = -1;
static int s_sock = -1;
static void (*s_old_pipe)(int);

static int helper_spawn(void)
{
    int sv[2];
    /* SEQPACKET socketpair: message boundaries for the line protocol and a
     * channel that can carry SCM_RIGHTS for dma-buf fds (WSI W1). */
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) != 0)
        return -1;
    pid_t p = fork();
    if (p < 0) {
        close(sv[0]);
        close(sv[1]);
        return -1;
    }
    if (p == 0) {
        dup2(sv[0], 0);
        dup2(sv[0], 1);
        close(sv[0]);
        close(sv[1]);
        execl(HELPER_PATH, "qeaf-gpu-helper", (char *)NULL);
        _exit(127);
    }
    close(sv[0]);
    s_child = p;
    s_sock = sv[1];
    /* A dead helper must give EPIPE, not kill the runtime. */
    s_old_pipe = signal(SIGPIPE, SIG_IGN);
    return 0;
}

static int read_line(char *reply, size_t cap)
{
    /* SOCK_SEQPACKET is record-oriented: a 1-byte read discards the rest of
     * the datagram, so the reply must be read in one recv() call. */
    struct pollfd pfd = { s_sock, POLLIN, 0 };
    int rc = poll(&pfd, 1, IPC_TIMEOUT_MS);
    if (rc <= 0)
        return -1;
    ssize_t n = recv(s_sock, reply, cap - 1, 0);
    if (n <= 0)
        return -1;
    reply[n] = 0;
    char *nl = strchr(reply, '\n');
    if (nl)
        *nl = 0;
    return 0;
}

int qeaf_gpu_ipc_request(const char *cmd, char *reply, size_t cap)
{
    if (cmd == NULL || reply == NULL || cap < 8)
        return -3;
    reply[0] = 0;
    if (s_child < 0 && helper_spawn() != 0)
        return -8;
    char line[192];
    int len = snprintf(line, sizeof(line), "%s\n", cmd);
    if (len <= 0 || write(s_sock, line, (size_t)len) != len)
        return -7;
    if (read_line(reply, cap) != 0)
        return -7;
    if (strncmp(reply, "OK", 2) == 0)
        return 0;
    if (strncmp(reply, "ERR ", 4) == 0)
        return atoi(reply + 4);
    return -7;
}

int qeaf_gpu_ipc_request_fd(const char *cmd, int *fd_out, uint32_t *size_out)
{
    if (cmd == NULL || fd_out == NULL)
        return -3;
    *fd_out = -1;
    if (size_out)
        *size_out = 0;
    if (s_child < 0 && helper_spawn() != 0)
        return -8;
    char line[192];
    int len = snprintf(line, sizeof(line), "%s\n", cmd);
    if (len <= 0 || write(s_sock, line, (size_t)len) != len)
        return -7;
    char buf[192];
    struct iovec io = { buf, sizeof(buf) - 1 };
    char cbuf[CMSG_SPACE(sizeof(int))];
    struct msghdr mh;
    memset(&mh, 0, sizeof(mh));
    mh.msg_iov = &io;
    mh.msg_iovlen = 1;
    mh.msg_control = cbuf;
    mh.msg_controllen = sizeof(cbuf);
    struct pollfd pfd = { s_sock, POLLIN, 0 };
    if (poll(&pfd, 1, IPC_TIMEOUT_MS) <= 0)
        return -7;
    ssize_t n = recvmsg(s_sock, &mh, 0);
    if (n <= 0)
        return -7;
    buf[n] = 0;
    int fd = -1;
    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm != NULL;
         cm = CMSG_NXTHDR(&mh, cm)) {
        if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS)
            memcpy(&fd, CMSG_DATA(cm), sizeof(int));
    }
    if (fd < 0)
        return -7;
    *fd_out = fd;
    if (size_out)
        (void)sscanf(buf, "OK %u", size_out);
    return 0;
}

void qeaf_gpu_ipc_shutdown(void)
{
    if (s_child < 0)
        return;
    const char quit[] = "QUIT\n";
    (void)!write(s_sock, quit, sizeof(quit) - 1);
    close(s_sock);
    int st;
    (void)waitpid(s_child, &st, 0);
    s_child = -1;
    s_sock = -1;
    signal(SIGPIPE, s_old_pipe ? s_old_pipe : SIG_DFL);
}
