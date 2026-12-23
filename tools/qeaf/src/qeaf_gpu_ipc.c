/* qeaf_gpu_ipc.c - spawn/request/reap for the QEAF GPU helper. */
#include "qeaf_gpu_ipc.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define HELPER_PATH "/usr/bin/qeaf-gpu-helper"
#define IPC_TIMEOUT_MS 5000

static pid_t s_child = -1;
static int s_in = -1;
static int s_out = -1;
static void (*s_old_pipe)(int);

static int helper_spawn(void)
{
    int in[2], out[2];
    if (pipe(in) != 0)
        return -1;
    if (pipe(out) != 0) {
        close(in[0]);
        close(in[1]);
        return -1;
    }
    pid_t p = fork();
    if (p < 0) {
        close(in[0]);
        close(in[1]);
        close(out[0]);
        close(out[1]);
        return -1;
    }
    if (p == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        close(in[0]);
        close(in[1]);
        close(out[0]);
        close(out[1]);
        execl(HELPER_PATH, "qeaf-gpu-helper", (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    s_child = p;
    s_in = in[1];
    s_out = out[0];
    /* A dead helper must give EPIPE, not kill the runtime. */
    s_old_pipe = signal(SIGPIPE, SIG_IGN);
    return 0;
}

static int read_line(char *reply, size_t cap)
{
    size_t n = 0;
    while (n + 1 < cap) {
        struct pollfd pfd = { s_out, POLLIN, 0 };
        int rc = poll(&pfd, 1, IPC_TIMEOUT_MS);
        if (rc <= 0)
            return -1;
        char c;
        ssize_t r = read(s_out, &c, 1);
        if (r <= 0)
            return -1;
        if (c == '\n') {
            reply[n] = 0;
            return 0;
        }
        reply[n++] = c;
    }
    reply[cap - 1] = 0;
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
    if (len <= 0 || write(s_in, line, (size_t)len) != len)
        return -7;
    if (read_line(reply, cap) != 0)
        return -7;
    if (strncmp(reply, "OK", 2) == 0)
        return 0;
    if (strncmp(reply, "ERR ", 4) == 0)
        return atoi(reply + 4);
    return -7;
}

void qeaf_gpu_ipc_shutdown(void)
{
    if (s_child < 0)
        return;
    const char quit[] = "QUIT\n";
    (void)!write(s_in, quit, sizeof(quit) - 1);
    close(s_in);
    close(s_out);
    int st;
    (void)waitpid(s_child, &st, 0);
    s_child = -1;
    s_in = s_out = -1;
    signal(SIGPIPE, s_old_pipe ? s_old_pipe : SIG_DFL);
}
