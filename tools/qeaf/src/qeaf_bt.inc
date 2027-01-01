/* ABI v14 host-brokered Bluetooth for the LinuxViolet runtime.
 *
 * Included by qeaf_host.c before the frozen function tables. Scanning uses a
 * raw HCI socket (Classic inquiry + LE active scan, no BlueZ/D-Bus): each scan
 * handle runs a bounded discovery thread and queues "AA:BB:CC:DD:EE:FF\tName"
 * rows for bt_scan_poll(). RFCOMM connections use AF_BLUETOOTH sockets with a
 * non-blocking connect state machine. Every call requires bt.use.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define QS_BTPROTO_HCI 1
#define QS_BTPROTO_RFCOMM 3
#define QS_HCIDEVUP _IOW('H', 201, int)
#define QS_HCI_RAW 0

struct qs_sockaddr_hci {
    sa_family_t hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

struct qs_sockaddr_rc {
    sa_family_t rc_family;
    unsigned char rc_bdaddr[6];
    unsigned char rc_channel;
};

#define QS_BT_SCAN_QMAX 64
#define QS_BT_SCAN_WINDOW_MS 6000u

typedef struct {
    char addr[18];
    char name[64];
} qs_bt_dev_t;

typedef struct {
    int used;
    int done;
    volatile int stop;
    int fd;
    pthread_t thread;
    int thread_started;
    pthread_mutex_t mu;
    qs_bt_dev_t q[QS_BT_SCAN_QMAX];
    int head;
    int nq;
    char filter[64];
} qs_bt_scan_slot_t;

static qs_bt_scan_slot_t g_qs_bt_scan[QEAF_BT_MAX_SCANS];

typedef struct {
    int used;
    int fd;
    int state;
} qs_bt_conn_t;

static qs_bt_conn_t g_qs_bt_conn[QEAF_BT_MAX_CONNECTIONS];

static int qs_bt_errno(int err)
{
    switch (err) {
    case EAGAIN:
#if defined(EWOULDBLOCK) && EWOULDBLOCK != EAGAIN
    case EWOULDBLOCK:
#endif
    case EINPROGRESS:
    case EALREADY:
        return QEAF_BT_ERR_AGAIN;
    case ECONNREFUSED:
        return QEAF_BT_ERR_REFUSED;
    case ENOTCONN:
    case ECONNRESET:
    case ECONNABORTED:
    case EPIPE:
    case ESHUTDOWN:
        return QEAF_BT_ERR_CLOSED;
    case ENETUNREACH:
    case EHOSTUNREACH:
    case ENETDOWN:
    case ENODEV:
    case EAFNOSUPPORT:
    case EPROTONOSUPPORT:
    case EOPNOTSUPP:
        return QEAF_BT_ERR_UNAVAILABLE;
    default:
        return QEAF_BT_ERR_GENERIC;
    }
}

static int qs_bt_parse_addr(const char *text, unsigned char out[6])
{
    unsigned v[6];
    int n = 0;
    const char *p = text;
    if (text == NULL) return -1;
    for (;;) {
        unsigned val = 0;
        int digits = 0;
        while (*p != 0 && *p != ':' && *p != '-') {
            int d;
            if (*p >= '0' && *p <= '9') d = *p - '0';
            else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
            else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
            else return -1;
            val = (val << 4) | (unsigned)d;
            if (++digits > 2) return -1;
            p++;
        }
        if (digits == 0 || n >= 6) return -1;
        v[n++] = val;
        if (*p == 0) break;
        p++;
    }
    if (n != 6) return -1;
    for (int i = 0; i < 6; i++) out[i] = (unsigned char)v[5 - i];
    return 0;
}

static void qs_bt_addr_str(const unsigned char *b, char out[18])
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (int i = 5; i >= 0; i--) {
        out[o++] = hex[(b[i] >> 4) & 0x0f];
        out[o++] = hex[b[i] & 0x0f];
        if (i > 0) out[o++] = ':';
    }
    out[o] = 0;
}

static void qs_bt_push(qs_bt_scan_slot_t *sl, const unsigned char bd[6],
                       const char *name)
{
    char addr[18];
    qs_bt_addr_str(bd, addr);
    while (name != NULL && *name == ' ') name++;
    if (sl->filter[0] != 0) {
        if (name == NULL || name[0] == 0) return;
        if (qs_strcasestr(name, sl->filter) == NULL) return;
    }
    pthread_mutex_lock(&sl->mu);
    for (int i = 0; i < sl->nq; i++) {
        qs_bt_dev_t *d = &sl->q[(sl->head + i) % QS_BT_SCAN_QMAX];
        if (strcmp(d->addr, addr) == 0) {
            if (d->name[0] == 0 && name != NULL && name[0] != 0)
                snprintf(d->name, sizeof(d->name), "%s", name);
            pthread_mutex_unlock(&sl->mu);
            return;
        }
    }
    if (sl->nq < QS_BT_SCAN_QMAX) {
        qs_bt_dev_t *d = &sl->q[(sl->head + sl->nq) % QS_BT_SCAN_QMAX];
        memset(d, 0, sizeof(*d));
        snprintf(d->addr, sizeof(d->addr), "%s", addr);
        if (name != NULL) snprintf(d->name, sizeof(d->name), "%s", name);
        sl->nq++;
    }
    pthread_mutex_unlock(&sl->mu);
}

/* Picks a device name (AD type 0x08 complete / 0x09 shortened) out of EIR or
 * LE advertising data. */
static void qs_bt_parse_name(const unsigned char *ad, int len, char *out, size_t cap)
{
    out[0] = 0;
    for (int i = 0; i < len;) {
        int l = ad[i];
        if (l < 1 || i + l >= len) break;
        unsigned char type = ad[i + 1];
        if ((type == 0x08 || type == 0x09) && l > 1) {
            int n = l - 1;
            if (n > (int)cap - 1) n = (int)cap - 1;
            memcpy(out, ad + i + 2, (size_t)n);
            out[n] = 0;
            for (int k = 0; k < n; k++) {
                if ((unsigned char)out[k] < 0x20 || (unsigned char)out[k] >= 0x7f)
                    out[k] = '?';
            }
            return;
        }
        i += l + 1;
    }
}

static int qs_hci_send(int fd, uint16_t op, const void *param, int plen)
{
    unsigned char buf[300];
    if (plen > (int)sizeof(buf) - 4) return -1;
    buf[0] = 0x01;
    buf[1] = (unsigned char)(op & 0xff);
    buf[2] = (unsigned char)(op >> 8);
    buf[3] = (unsigned char)plen;
    if (plen > 0) memcpy(buf + 4, param, (size_t)plen);
    ssize_t n = write(fd, buf, (size_t)(4 + plen));
    return n == 4 + plen ? 0 : -1;
}

static void qs_bt_scan_event(qs_bt_scan_slot_t *sl, const unsigned char *ev, int n)
{
    if (n < 3 || ev[0] != 0x04) return;
    int code = ev[1];
    if (code == 0x02) { /* Inquiry Result */
        int num = ev[3];
        for (int i = 0; i < num; i++) {
            const unsigned char *p = ev + 4 + i * 14;
            if (p + 14 > ev + n) break;
            qs_bt_push(sl, p, "");
        }
    } else if (code == 0x2f) { /* Extended Inquiry Result */
        int num = ev[3];
        for (int i = 0; i < num; i++) {
            const unsigned char *p = ev + 4 + i * 255;
            char name[64];
            if (p + 14 > ev + n) break;
            int eir = n - (int)(p + 18 - ev);
            if (eir < 0) eir = 0;
            if (eir > 240) eir = 240;
            qs_bt_parse_name(p + 14, eir, name, sizeof(name));
            qs_bt_push(sl, p, name);
        }
    } else if (code == 0x3e && n >= 5 && ev[3] == 0x02) { /* LE Advertising Report */
        int num = ev[4];
        int off = 5;
        for (int i = 0; i < num && off + 10 <= n; i++) {
            int dlen = ev[off + 8];
            if (off + 10 + dlen > n) break;
            char name[64];
            qs_bt_parse_name(ev + off + 9, dlen, name, sizeof(name));
            qs_bt_push(sl, ev + off + 2, name);
            off += 10 + dlen;
        }
    }
}

static void *qs_bt_scan_thread(void *param)
{
    qs_bt_scan_slot_t *sl = (qs_bt_scan_slot_t *)param;
    int fd = sl->fd;
    (void)ioctl(fd, QS_HCIDEVUP, 0);
    /* Classic inquiry (~10 s) + LE active scan. The loop below stops early
     * after QS_BT_SCAN_WINDOW_MS or when the user stops the scan. */
    static const unsigned char inq[5] = { 0x08, 0x00, 0x00, 0x00, 0x00 };
    static const unsigned char esp[7] = { 0x01, 0x60, 0x00, 0x60, 0x00, 0x00, 0x00 };
    static const unsigned char een[2] = { 0x01, 0x00 };
    if (qs_hci_send(fd, 0x0401, inq, 5) == 0) {
        (void)qs_hci_send(fd, 0x200b, esp, 7);
        (void)qs_hci_send(fd, 0x200c, een, 2);
        uint64_t deadline = host_monotonic_ms() + QS_BT_SCAN_WINDOW_MS;
        unsigned char ev[512];
        while (!sl->stop && host_monotonic_ms() < deadline) {
            struct pollfd p;
            p.fd = fd;
            p.events = POLLIN;
            p.revents = 0;
            int pr = poll(&p, 1, 200);
            if (pr <= 0) continue;
            ssize_t n = read(fd, ev, sizeof(ev));
            if (n <= 0) continue;
            if (ev[0] == 0x04 && ev[1] == 0x01) break; /* Inquiry Complete */
            qs_bt_scan_event(sl, ev, (int)n);
        }
        static const unsigned char off[2] = { 0x00, 0x00 };
        (void)qs_hci_send(fd, 0x200c, off, 2);
        (void)qs_hci_send(fd, 0x0402, NULL, 0); /* Inquiry Cancel */
    }
    if (fd >= 0) close(fd);
    pthread_mutex_lock(&sl->mu);
    sl->fd = -1;
    sl->done = 1;
    pthread_mutex_unlock(&sl->mu);
    return NULL;
}

static int QEAF_APP_CALL api_bt_scan_start(const char *name_filter)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (name_filter != NULL && strlen(name_filter) >= 64) return QEAF_BT_ERR_ARG;
    int slot = -1;
    for (int i = 0; i < (int)QEAF_BT_MAX_SCANS; i++) {
        if (!g_qs_bt_scan[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return QEAF_BT_ERR_LIMIT;
    if (access("/sys/class/bluetooth/hci0", F_OK) != 0) return QEAF_BT_ERR_UNAVAILABLE;
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, QS_BTPROTO_HCI);
    if (fd < 0) return QEAF_BT_ERR_UNAVAILABLE;
    struct qs_sockaddr_hci a;
    memset(&a, 0, sizeof(a));
    a.hci_family = AF_BLUETOOTH;
    a.hci_dev = 0;
    a.hci_channel = QS_HCI_RAW;
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return QEAF_BT_ERR_UNAVAILABLE;
    }
    qs_bt_scan_slot_t *sl = &g_qs_bt_scan[slot];
    memset(sl, 0, sizeof(*sl));
    pthread_mutex_init(&sl->mu, NULL);
    sl->used = 1;
    sl->fd = fd;
    if (name_filter != NULL && name_filter[0] != 0)
        snprintf(sl->filter, sizeof(sl->filter), "%s", name_filter);
    if (pthread_create(&sl->thread, NULL, qs_bt_scan_thread, sl) != 0) {
        close(fd);
        pthread_mutex_destroy(&sl->mu);
        memset(sl, 0, sizeof(*sl));
        return QEAF_BT_ERR_GENERIC;
    }
    sl->thread_started = 1;
    return slot + 1;
}

static int QEAF_APP_CALL api_bt_scan_poll(int scan, char *out, size_t cap)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (scan < 1 || scan > (int)QEAF_BT_MAX_SCANS || !g_qs_bt_scan[scan - 1].used)
        return QEAF_BT_ERR_ARG;
    if (out == NULL || cap < 20) return QEAF_BT_ERR_ARG;
    qs_bt_scan_slot_t *sl = &g_qs_bt_scan[scan - 1];
    pthread_mutex_lock(&sl->mu);
    if (sl->nq > 0) {
        qs_bt_dev_t *d = &sl->q[sl->head];
        int n = snprintf(out, cap, "%s\t%s", d->addr, d->name);
        sl->head = (sl->head + 1) % QS_BT_SCAN_QMAX;
        sl->nq--;
        pthread_mutex_unlock(&sl->mu);
        if (n < 0) return QEAF_BT_ERR_GENERIC;
        return n >= (int)cap ? (int)cap - 1 : n;
    }
    int done = sl->done;
    pthread_mutex_unlock(&sl->mu);
    return done ? QEAF_BT_ERR_DONE : 0;
}

static int QEAF_APP_CALL api_bt_scan_stop(int scan)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (scan < 1 || scan > (int)QEAF_BT_MAX_SCANS || !g_qs_bt_scan[scan - 1].used)
        return QEAF_BT_ERR_ARG;
    qs_bt_scan_slot_t *sl = &g_qs_bt_scan[scan - 1];
    sl->stop = 1;
    if (sl->thread_started) {
        pthread_join(sl->thread, NULL);
        sl->thread_started = 0;
    }
    pthread_mutex_destroy(&sl->mu);
    memset(sl, 0, sizeof(*sl));
    return 0;
}

static int QEAF_APP_CALL api_bt_open(const char *address, uint16_t channel)
{
    unsigned char bd[6];
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (qs_bt_parse_addr(address, bd) != 0) return QEAF_BT_ERR_ARG;
    if (channel == 0) channel = 1;
    if (channel > 30) return QEAF_BT_ERR_ARG;
    int slot = -1;
    for (int i = 0; i < (int)QEAF_BT_MAX_CONNECTIONS; i++) {
        if (!g_qs_bt_conn[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return QEAF_BT_ERR_LIMIT;
    int fd = socket(AF_BLUETOOTH, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC,
                    QS_BTPROTO_RFCOMM);
    if (fd < 0) return qs_bt_errno(errno);
    struct qs_sockaddr_rc sa;
    memset(&sa, 0, sizeof(sa));
    sa.rc_family = AF_BLUETOOTH;
    memcpy(sa.rc_bdaddr, bd, 6);
    sa.rc_channel = (unsigned char)channel;
    int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    int state = QEAF_BT_OPEN;
    if (rc != 0) {
        if (errno == EINPROGRESS) {
            state = QEAF_BT_CONNECTING;
        } else {
            int err = qs_bt_errno(errno);
            close(fd);
            return err;
        }
    }
    g_qs_bt_conn[slot].used = 1;
    g_qs_bt_conn[slot].fd = fd;
    g_qs_bt_conn[slot].state = state;
    return slot + 1;
}

static int QEAF_APP_CALL api_bt_state(int conn)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (conn < 1 || conn > (int)QEAF_BT_MAX_CONNECTIONS || !g_qs_bt_conn[conn - 1].used)
        return QEAF_BT_ERR_ARG;
    qs_bt_conn_t *c = &g_qs_bt_conn[conn - 1];
    if (c->state != QEAF_BT_CONNECTING) return c->state;
    struct pollfd p;
    p.fd = c->fd;
    p.events = POLLOUT;
    p.revents = 0;
    if (poll(&p, 1, 0) <= 0) return QEAF_BT_CONNECTING;
    int so = 0;
    socklen_t sl = sizeof(so);
    if (getsockopt(c->fd, SOL_SOCKET, SO_ERROR, &so, &sl) != 0) so = errno;
    if (so == 0) {
        c->state = QEAF_BT_OPEN;
    } else {
        close(c->fd);
        c->fd = -1;
        c->state = qs_bt_errno(so);
    }
    return c->state;
}

static int QEAF_APP_CALL api_bt_send(int conn, const void *data, size_t len)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (conn < 1 || conn > (int)QEAF_BT_MAX_CONNECTIONS || !g_qs_bt_conn[conn - 1].used)
        return QEAF_BT_ERR_ARG;
    if (len > QEAF_BT_MAX_IO) len = QEAF_BT_MAX_IO;
    if (len > 0 && data == NULL) return QEAF_BT_ERR_ARG;
    if (len == 0) return 0;
    qs_bt_conn_t *c = &g_qs_bt_conn[conn - 1];
    if (c->state < 0) return c->state;
    if (c->state != QEAF_BT_OPEN) return QEAF_BT_ERR_STATE;
    ssize_t n = send(c->fd, data, len, MSG_NOSIGNAL);
    if (n < 0) return qs_bt_errno(errno);
    return (int)n;
}

static int QEAF_APP_CALL api_bt_recv(int conn, void *buffer, size_t cap)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (conn < 1 || conn > (int)QEAF_BT_MAX_CONNECTIONS || !g_qs_bt_conn[conn - 1].used)
        return QEAF_BT_ERR_ARG;
    if (cap > QEAF_BT_MAX_IO) cap = QEAF_BT_MAX_IO;
    if (cap > 0 && buffer == NULL) return QEAF_BT_ERR_ARG;
    if (cap == 0) return 0;
    qs_bt_conn_t *c = &g_qs_bt_conn[conn - 1];
    if (c->state < 0) return c->state;
    if (c->state != QEAF_BT_OPEN) return QEAF_BT_ERR_STATE;
    ssize_t n = recv(c->fd, buffer, cap, 0);
    if (n >= 0) return (int)n;
    return qs_bt_errno(errno);
}

static int QEAF_APP_CALL api_bt_close(int conn)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (conn < 1 || conn > (int)QEAF_BT_MAX_CONNECTIONS || !g_qs_bt_conn[conn - 1].used)
        return QEAF_BT_ERR_ARG;
    if (g_qs_bt_conn[conn - 1].fd >= 0) close(g_qs_bt_conn[conn - 1].fd);
    memset(&g_qs_bt_conn[conn - 1], 0, sizeof(g_qs_bt_conn[conn - 1]));
    g_qs_bt_conn[conn - 1].fd = -1;
    return 0;
}

static int QEAF_APP_CALL api_bt_info(char *out, size_t cap)
{
    if (!(g_granted & QEAF_PERM_BT_USE)) return QEAF_BT_ERR_PERM;
    if (out == NULL || cap == 0) return QEAF_BT_ERR_ARG;
    const char *text = access("/sys/class/bluetooth/hci0", F_OK) == 0
                           ? "Bluetooth adapter ready"
                           : "Bluetooth adapter unavailable";
    size_t n = strlen(text);
    if (n + 1 > cap) n = cap - 1;
    memcpy(out, text, n);
    out[n] = 0;
    return (int)n;
}

static void qs_bt_reset(void)
{
    for (int i = 0; i < (int)QEAF_BT_MAX_SCANS; i++) {
        qs_bt_scan_slot_t *sl = &g_qs_bt_scan[i];
        if (!sl->used) continue;
        sl->stop = 1;
        if (sl->thread_started) {
            pthread_join(sl->thread, NULL);
            sl->thread_started = 0;
        }
        pthread_mutex_destroy(&sl->mu);
        memset(sl, 0, sizeof(*sl));
    }
    for (int i = 0; i < (int)QEAF_BT_MAX_CONNECTIONS; i++) {
        if (g_qs_bt_conn[i].used && g_qs_bt_conn[i].fd >= 0)
            close(g_qs_bt_conn[i].fd);
        memset(&g_qs_bt_conn[i], 0, sizeof(g_qs_bt_conn[i]));
        g_qs_bt_conn[i].fd = -1;
    }
}
