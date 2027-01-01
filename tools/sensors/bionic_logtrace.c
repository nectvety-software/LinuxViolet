/* Debug shim: mirror Android logcat and non-trivial QRTR traffic, and dump crash PCs. */
#include <signal.h>
#include <stdint.h>
#include <dlfcn.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>

/* ---- async-signal-safe raw syscall helpers ---- */
static long raw_syscall4(long nr, long a, long b, long c, long d) {
    register long x0 asm("x0") = a;
    register long x1 asm("x1") = b;
    register long x2 asm("x2") = c;
    register long x3 asm("x3") = d;
    register long x8 asm("x8") = nr;
    asm volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x8) : "memory");
    return x0;
}
static void sh_write(const char *s, long n) { raw_syscall4(64, 2, (long)s, n, 0); }
static void sh_puts(const char *s) { long n = 0; while (s[n]) n++; sh_write(s, n); }
static void sh_hex(uint64_t v) {
    char b[19];
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 16; i++) {
        int d = (int)((v >> (60 - 4 * i)) & 0xf);
        b[2 + i] = d < 10 ? '0' + d : 'a' + d - 10;
    }
    b[18] = 0;
    sh_write(b, 18);
}
static void sh_dec(uint64_t v) {
    char b[24]; int i = 23; b[i] = 0;
    if (!v) b[--i] = '0';
    while (v) { b[--i] = '0' + (v % 10); v /= 10; }
    sh_puts(b + i);
}

struct map_ent { uint64_t lo, hi, foff; int exec; char name[96]; };
static struct map_ent maps[1024];
static int n_maps;
static char mapbuf[131072];

static void load_maps(void) {
    n_maps = 0;
    long fd = raw_syscall4(56, -100, (long)"/proc/self/maps", 0, 0);
    if (fd < 0) return;
    long r = raw_syscall4(63, fd, (long)mapbuf, sizeof(mapbuf) - 1, 0);
    raw_syscall4(57, fd, 0, 0, 0);
    if (r <= 0) return;
    mapbuf[r] = 0;
    long pos = 0;
    while (pos < r && n_maps < 1024) {
        long end = pos;
        while (end < r && mapbuf[end] != '\n') end++;
        /* parse: lo-hi perms offset ... name */
        uint64_t lo = 0, hi = 0, off = 0;
        long p = pos;
        while (p < end && mapbuf[p] >= '0' && mapbuf[p] <= '9' || (p < end && mapbuf[p] >= 'a' && mapbuf[p] <= 'f')) {
            char c = mapbuf[p++];
            lo = lo * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
        }
        p++; /* '-' */
        while (p < end) {
            char c = mapbuf[p++];
            if (c == ' ') break;
            hi = hi * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
        }
        p += 5; /* perms + space */
        while (p < end) {
            char c = mapbuf[p++];
            if (c == ' ') break;
            off = off * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
        }
        maps[n_maps].lo = lo; maps[n_maps].hi = hi;
        maps[n_maps].foff = off; maps[n_maps].exec = 0; maps[n_maps].name[0] = 0;
        /* check perms string around first space: e.g. 7f..-7f.. r-xp */
        int sp1 = 0;
        for (long q = pos; q < end && sp1 < 1; q++) {
            if (mapbuf[q] == ' ') sp1++;
            if (mapbuf[q] == ' ') {
                if (q + 2 < end && mapbuf[q + 2] == 'x') maps[n_maps].exec = 1;
            }
        }
        /* find pathname after offset (5th field) */
        int fields = 0; long q = pos; int in_f = 0;
        long nstart = -1;
        for (; q < end; q++) {
            if (mapbuf[q] != ' ' && mapbuf[q] != '\t') {
                if (!in_f) { fields++; in_f = 1; }
                if (fields == 6 && nstart < 0) nstart = q;
            } else in_f = 0;
        }
        if (nstart >= 0) {
            int k = 0;
            for (long z = nstart; z < end && k < 95; z++) maps[n_maps].name[k++] = mapbuf[z];
            maps[n_maps].name[k] = 0;
        }
        n_maps++;
        pos = end + 1;
    }
}

static void crash_handler(int sig, siginfo_t *si, void *uctx) {
    char *uc = (char *)uctx;
    load_maps();
    sh_puts("\n=== SHIM CRASH sig=");
    sh_dec(sig);
    sh_puts(" code=");
    sh_dec(si->si_code);
    sh_puts(" addr=");
    sh_hex((uint64_t)si->si_addr);
    sh_puts(" ===\n");
    /* dump ucontext qwords from offset 128..512 and resolve code pointers */
    for (int off = 128; off < 512; off += 8) {
        uint64_t v = *(uint64_t *)(uc + off);
        for (int i = 0; i < n_maps; i++) {
            if (v >= maps[i].lo && v < maps[i].hi) {
                sh_puts("  UC+");
                sh_dec(off);
                sh_puts(" = ");
                sh_hex(v);
                sh_puts("  ");
                if (maps[i].name[0]) sh_puts(maps[i].name); else sh_puts("[anon]");
                sh_puts("+0x");
                uint64_t fo = maps[i].foff + (v - maps[i].lo);
                char hb[17]; hb[16] = 0;
                for (int j = 0; j < 16; j++) {
                    int d = (int)((fo >> (60 - 4 * j)) & 0xf);
                    hb[j] = d < 10 ? '0' + d : 'a' + d - 10;
                }
                sh_write(hb, 16);
                sh_puts(maps[i].exec ? " (X)\n" : "\n");
                break;
            }
        }
    }
    /* also scan stack from uc sp candidate (offset 312 for Bionic arm64 mcontext regs[31]) */
    sh_puts("=== end crash dump ===\n");
    raw_syscall4(94, 128 + sig, 0, 0, 0); /* exit_group */
    for (;;) {}
}

__attribute__((constructor)) static void init_shim(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, 0);
    sigaction(SIGBUS, &sa, 0);
    sigaction(SIGABRT, &sa, 0);
    sigaction(SIGILL, &sa, 0);
    load_maps();
}

void *dlopen(const char *filename, int flag) {
    static void *(*real)(const char *, int);
    if (!real) real = dlsym(RTLD_NEXT, "dlopen");
    fprintf(stderr, "DLOPEN(\"%s\", 0x%x)\n", filename ? filename : "(null)", flag);
    void *r = real(filename, flag);
    if (!r) fprintf(stderr, "DLOPEN FAIL: %s\n", dlerror());
    else fprintf(stderr, "DLOPEN OK -> %p\n", r);
    return r;
}

int open(const char *path, int flags, ...) {
    static int (*real)(const char *, int, mode_t);
    if (!real) real = dlsym(RTLD_NEXT, "open");
    va_list ap; va_start(ap, flags); mode_t m = va_arg(ap, int); va_end(ap);
    int r = real(path, flags, m);
    if (r >= 0 || (path && strstr(path, "sensor") != 0))
        fprintf(stderr, "OPEN(\"%s\", 0x%x) -> %d\n", path ? path : "", flags, r);
    return r;
}

int openat(int dirfd, const char *path, int flags, ...) {
    static int (*real)(int, const char *, int, mode_t);
    if (!real) real = dlsym(RTLD_NEXT, "openat");
    va_list ap; va_start(ap, flags); mode_t m = va_arg(ap, int); va_end(ap);
    int r = real(dirfd, path, flags, m);
    if (r >= 0 || (path && strstr(path, "sensor") != 0))
        fprintf(stderr, "OPENAT(\"%s\", 0x%x) -> %d\n", path ? path : "", flags, r);
    return r;
}

int property_get(const char *key, char *value, const char *default_value) {
    static int (*real)(const char *, char *, const char *);
    if (!real) real = dlsym(RTLD_NEXT, "property_get");
    if (value) value[0] = 0;
    int r = real(key, value, default_value);
    /* Without /dev/__properties__, bionic property_get can leave value unset. */
    if (r <= 0 || (value && !value[0])) {
        const char *dv = default_value ? default_value : "";
        if (value) {
            size_t i = 0;
            for (; dv[i] && i < 91; i++) value[i] = dv[i];
            value[i] = 0;
        }
        r = (int)strlen(dv);
    }
    fprintf(stderr, "PROP_GET(\"%s\") = \"%s\" (rc=%d)\n", key ? key : "", value ? value : "", r);
    return r;
}

int __android_log_buf_print(int bufID, int prio, const char *tag,
                            const char *fmt, ...) {
    (void)bufID; (void)prio;
    va_list ap;
    fprintf(stderr, "[%s] ", tag ? tag : "?");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return 0;
}

int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
    (void)prio;
    va_list ap;
    fprintf(stderr, "ALOG[%s] ", tag ? tag : "?");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return 0;
}

int __android_log_vprint(int prio, const char *tag, const char *fmt, void *ap_) {
    (void)prio;
    va_list *ap = (va_list *)ap_;
    fprintf(stderr, "ALOGV[%s] ", tag ? tag : "?");
    vfprintf(stderr, fmt, *ap);
    fputc('\n', stderr);
    return 0;
}

int __android_log_write(int prio, const char *tag, const char *text) {
    (void)prio;
    fprintf(stderr, "ALOGW[%s] %s\n", tag ? tag : "?", text ? text : "");
    return 0;
}

/* Do NOT override pthread_condattr_setclock: libqmi_cci uses CLOCK_MONOTONIC
 * deadlines for type-1 signals and REALTIME deadlines for other signals. */

static void hex(const char *dir, const void *buf, ssize_t n) {
    const unsigned char *p = buf;
    fprintf(stderr, "QRTR %s (%zd):", dir, n);
    for (ssize_t i = 0; i < n && i < 128; i++) fprintf(stderr, " %02x", p[i]);
    fputc('\n', stderr);
}

int poll(struct pollfd *fds, nfds_t nfds, int timeout) {
    static int (*real)(struct pollfd *, nfds_t, int);
    if (!real) real = dlsym(RTLD_NEXT, "poll");
    return real(fds, nfds, timeout);
}

ssize_t recv(int fd, void *buf, size_t len, int flags) {
    static ssize_t (*real)(int, void *, size_t, int);
    if (!real) real = dlsym(RTLD_NEXT, "recv");
    ssize_t r = real(fd, buf, len, flags);
    if (r > 0) hex("RX-recv", buf, r);
    return r;
}

int bind(int fd, const struct sockaddr *addr, socklen_t addrlen) {
    static int (*real)(int, const struct sockaddr *, socklen_t);
    if (!real) real = dlsym(RTLD_NEXT, "bind");
    int r = real(fd, addr, addrlen);
    if (addr && addr->sa_family == 42) {
        const unsigned int *a = (const unsigned int *)addr;
        fprintf(stderr, "  bind node=%u port=%u rc=%d\n", a[1], a[2], r);
    }
    return r;
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags,
               const struct sockaddr *addr, socklen_t addrlen) {
    static ssize_t (*real)(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
    if (!real) real = dlsym(RTLD_NEXT, "sendto");
    /* Skip 20-byte NEW_LOOKUP control frames */
    if (!(len == 20 && buf && (*(const unsigned int *)buf) == 10)) {
        if (addr && addr->sa_family == 42) {
            const unsigned int *a = (const unsigned int *)addr;
            fprintf(stderr, "  sendto fd=%d dst node=%u port=%u len=%zu\n", fd, a[1], a[2], len);
        }
        hex("TX", buf, (ssize_t)len);
    }
    return real(fd, buf, len, flags, addr, addrlen);
}

int socket(int domain, int type, int protocol) {
    static int (*real)(int, int, int);
    if (!real) real = dlsym(RTLD_NEXT, "socket");
    int fd = real(domain, type, protocol);
    if (domain == 42) fprintf(stderr, "  socket(42,type=%d,proto=%d) -> fd=%d\n", type, protocol, fd);
    return fd;
}

static int is_boring_ctrl(const unsigned char *p, ssize_t r) {
    if (r != 20) return 0;
    unsigned int cmd = p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned int)p[3] << 24);
    return cmd == 4 || cmd == 5; /* NEW_SERVER / DEL_SERVER */
}

ssize_t recvfrom(int fd, void *buf, size_t len, int flags,
                 struct sockaddr *addr, socklen_t *addrlen) {
    static ssize_t (*real)(int, void *, size_t, int, struct sockaddr *, socklen_t *);
    if (!real) real = dlsym(RTLD_NEXT, "recvfrom");
    ssize_t r = real(fd, buf, len, flags, addr, addrlen);
    if (r > 0 && !is_boring_ctrl(buf, r)) {
        fprintf(stderr, "  recvfrom EXIT fd=%d r=%zd\n", fd, r);
        hex("RX", buf, r);
    }
    return r;
}

ssize_t sendmsg(int fd, const struct msghdr *m, int flags) {
    static ssize_t (*real)(int, const struct msghdr *, int);
    if (!real) real = dlsym(RTLD_NEXT, "sendmsg");
    if (m && m->msg_name && ((struct sockaddr *)m->msg_name)->sa_family == 42) {
        const unsigned int *a = (const unsigned int *)m->msg_name;
        size_t first_len = m->msg_iovlen >= 1 ? m->msg_iov[0].iov_len : 0;
        int boring = first_len == 20 && m->msg_iov[0].iov_base &&
                     (*(const unsigned int *)m->msg_iov[0].iov_base) == 10;
        if (!boring) {
            fprintf(stderr, "  sendmsg fd=%d dst node=%u port=%u iov=%zu\n",
                    fd, a[1], a[2], (size_t)m->msg_iovlen);
            for (size_t i = 0; i < m->msg_iovlen && i < 4; i++)
                hex("TX-iov", m->msg_iov[i].iov_base, (ssize_t)m->msg_iov[i].iov_len);
        }
    }
    return real(fd, m, flags);
}

ssize_t recvmsg(int fd, struct msghdr *m, int flags) {
    static ssize_t (*real)(int, struct msghdr *, int);
    if (!real) real = dlsym(RTLD_NEXT, "recvmsg");
    ssize_t r = real(fd, m, flags);
    if (r > 0 && m && m->msg_iovlen >= 1) {
        unsigned char *b0 = m->msg_iov[0].iov_base;
        size_t l0 = m->msg_iov[0].iov_len;
        int boring = r == 20 && l0 >= 20 && b0 && is_boring_ctrl(b0, 20);
        if (!boring) {
            if (m->msg_name && ((struct sockaddr *)m->msg_name)->sa_family == 42) {
                const unsigned int *a = (const unsigned int *)m->msg_name;
                fprintf(stderr, "  recvmsg fd=%d r=%zd from node=%u port=%u iovlen=%zu l0=%zu\n",
                        fd, r, a[1], a[2], (size_t)m->msg_iovlen, l0);
            } else {
                fprintf(stderr, "  recvmsg fd=%d r=%zd iovlen=%zu l0=%zu\n",
                        fd, r, (size_t)m->msg_iovlen, l0);
            }
            for (size_t i = 0; i < m->msg_iovlen && i < 4; i++)
                hex("RX-iov", m->msg_iov[i].iov_base, (ssize_t)m->msg_iov[i].iov_len);
        }
    }
    return r;
}
