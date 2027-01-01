/* ABI v13 host-brokered HTTP/HTTPS and gRPC for the LinuxViolet runtime.
 *
 * Included by qeaf_host.c before the frozen function tables. The host owns
 * up to QEAF_HTTP_SERVICE_MAX HTTP handles and QEAF_GRPC_MAX_CALLS gRPC calls
 * per app; each runs on a worker thread so module calls stay non-blocking.
 * HTTP/1.1 uses the runtime's POSIX sockets and OpenSSL for TLS. gRPC unary
 * uses TLS with ALPN "h2" and a small HTTP/2 + HPACK client (see
 * hpack_huffman.h, generated from the RFC 7541 Appendix B table).
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

#include "hpack_huffman.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define QS_URL_MAX 1024
#define QS_HDR_MAX 4096
#define QS_RESP_HDR_MAX 8192

typedef struct {
    int tls;
    char host[256];
    int port;
    char path[QS_URL_MAX];
} qs_url_t;

static int qs_strnicmp_n(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return (int)ca - (int)cb;
    }
    return 0;
}

static const char *qs_strcasestr(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (n == 0) return hay;
    for (const char *p = hay; *p != 0; p++)
        if (qs_strnicmp_n(p, needle, n) == 0) return p;
    return NULL;
}

/* Cracks an http:// or https:// URL into TLS flag, host, port and path+query.
 * Returns 0 on success. */
static int qs_url_parse(const char *url, qs_url_t *u)
{
    if (url == NULL) return -1;
    size_t len = strlen(url);
    if (len == 0 || len >= QS_URL_MAX) return -1;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c >= 0x7f) return -1;
    }
    memset(u, 0, sizeof(*u));
    const char *p;
    if (strncmp(url, "https://", 8) == 0) {
        u->tls = 1; u->port = 443; p = url + 8;
    } else if (strncmp(url, "http://", 7) == 0) {
        u->tls = 0; u->port = 80; p = url + 7;
    } else {
        return -1;
    }
    const char *auth = p;
    while (*p != 0 && *p != '/' && *p != '?' && *p != '#') p++;
    size_t alen = (size_t)(p - auth);
    if (alen == 0 || alen >= 300) return -1;
    if (memchr(auth, '@', alen) != NULL) return -1;
    const char *host = auth, *host_end = p, *colon = NULL;
    for (const char *q = auth; q < p; q++) {
        if (*q == ':') { colon = q; break; }
    }
    if (colon != NULL) {
        host_end = colon;
        if (colon + 1 >= p) return -1;
        int port = 0;
        for (const char *q = colon + 1; q < p; q++) {
            if (*q < '0' || *q > '9') return -1;
            port = port * 10 + (*q - '0');
            if (port > 65535) return -1;
        }
        if (port < 1) return -1;
        u->port = port;
    }
    size_t hlen = (size_t)(host_end - host);
    if (hlen == 0 || hlen >= sizeof(u->host)) return -1;
    memcpy(u->host, host, hlen);
    u->host[hlen] = 0;
    size_t plen = 0;
    if (*p == 0 || *p == '#') {
        u->path[0] = '/';
        u->path[1] = 0;
    } else {
        if (*p == '?') u->path[plen++] = '/';
        while (*p != 0 && *p != '#') {
            if (plen + 1 >= sizeof(u->path)) return -1;
            u->path[plen++] = *p++;
        }
        u->path[plen] = 0;
    }
    return 0;
}

typedef struct {
    int fd;
    SSL_CTX *ctx;
    SSL *ssl;
} qs_conn_t;

static void qs_conn_close(qs_conn_t *c)
{
    if (c->ssl != NULL) {
        SSL_shutdown(c->ssl);
        SSL_free(c->ssl);
    }
    if (c->ctx != NULL) SSL_CTX_free(c->ctx);
    if (c->fd >= 0) close(c->fd);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

static int qs_tcp_connect(const char *host, int port)
{
    char ps[16];
    struct addrinfo hints, *res = NULL;
    snprintf(ps, sizeof(ps), "%d", port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, ps, &hints, &res) != 0 || res == NULL) return -1;
    int fd = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        int s = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (s < 0) continue;
        int flags = fcntl(s, F_GETFL, 0);
        if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0) {
            close(s);
            continue;
        }
        int rc = connect(s, ai->ai_addr, ai->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            uint64_t deadline = host_monotonic_ms() + 15000u;
            rc = -1;
            for (;;) {
                struct pollfd p;
                uint64_t now = host_monotonic_ms();
                int left = deadline > now ? (int)(deadline - now) : 0;
                p.fd = s;
                p.events = POLLOUT;
                p.revents = 0;
                int pr = poll(&p, 1, left);
                if (pr < 0 && errno == EINTR) continue;
                if (pr <= 0) break;
                int so = 0;
                socklen_t sl = sizeof(so);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, &so, &sl) != 0 || so != 0) break;
                rc = 0;
                break;
            }
        }
        if (rc == 0) {
            if (fcntl(s, F_SETFL, flags & ~O_NONBLOCK) < 0) {
                close(s);
                continue;
            }
            struct timeval tv;
            tv.tv_sec = 15;
            tv.tv_usec = 0;
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
            fd = s;
            break;
        }
        close(s);
    }
    freeaddrinfo(res);
    return fd;
}

/* Opens a connection; 0 on success. On failure *tls_fail is 1 for a TLS
 * handshake/verification failure and 0 for a network failure. When h2_req is
 * set, "h2" is requested via ALPN and *alpn_ok tells whether it was chosen. */
static int qs_conn_open(qs_conn_t *c, const qs_url_t *u, int h2_req,
                        int *tls_fail, int *alpn_ok)
{
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    *tls_fail = 0;
    if (alpn_ok != NULL) *alpn_ok = 0;
    int fd = qs_tcp_connect(u->host, u->port);
    if (fd < 0) return -1;
    c->fd = fd;
    if (!u->tls) return 0;
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (c->ctx == NULL) {
        *tls_fail = 1;
        qs_conn_close(c);
        return -1;
    }
    SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_default_verify_paths(c->ctx);
    if (h2_req) {
        static const unsigned char alpn[] = { 2, 'h', '2' };
        SSL_CTX_set_alpn_protos(c->ctx, alpn, sizeof(alpn));
    }
    c->ssl = SSL_new(c->ctx);
    if (c->ssl == NULL) {
        *tls_fail = 1;
        qs_conn_close(c);
        return -1;
    }
    SSL_set_fd(c->ssl, fd);
    SSL_set_tlsext_host_name(c->ssl, u->host);
    SSL_set1_host(c->ssl, u->host);
    if (SSL_connect(c->ssl) != 1 || SSL_get_verify_result(c->ssl) != X509_V_OK) {
        *tls_fail = 1;
        qs_conn_close(c);
        return -1;
    }
    if (h2_req && alpn_ok != NULL) {
        const unsigned char *proto = NULL;
        unsigned int plen = 0;
        SSL_get0_alpn_selected(c->ssl, &proto, &plen);
        *alpn_ok = (plen == 2 && proto != NULL && memcmp(proto, "h2", 2) == 0);
    }
    return 0;
}

static int qs_write_all(qs_conn_t *c, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    while (len > 0) {
        int n;
        if (c->ssl != NULL) {
            int chunk = len > (1u << 30) ? (1 << 30) : (int)len;
            n = SSL_write(c->ssl, p, chunk);
            if (n <= 0) return -1;
        } else {
            ssize_t w = send(c->fd, p, len, MSG_NOSIGNAL);
            if (w < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            if (w == 0) return -1;
            n = (int)w;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int qs_read_some(qs_conn_t *c, void *buf, size_t cap)
{
    if (cap == 0) return 0;
    for (;;) {
        if (c->ssl != NULL) {
            int chunk = cap > (1u << 30) ? (1 << 30) : (int)cap;
            int n = SSL_read(c->ssl, buf, chunk);
            if (n > 0) return n;
            int e = SSL_get_error(c->ssl, n);
            if (e == SSL_ERROR_ZERO_RETURN) return 0;
            if (e == SSL_ERROR_SYSCALL && errno == EINTR) continue;
            return -1;
        } else {
            ssize_t n = recv(c->fd, buf, cap, 0);
            if (n >= 0) return (int)n;
            if (errno == EINTR) continue;
            return -1;
        }
    }
}

/* ---------- HTTP/1.1 ---------- */

typedef struct {
    qs_conn_t *c;
    unsigned char buf[8192];
    size_t pos, len;
} qs_reader_t;

/* Returns the next byte (0..255), or -1 at EOF/error. */
static int qs_rd_get(qs_reader_t *r)
{
    if (r->pos >= r->len) {
        int n = qs_read_some(r->c, r->buf, sizeof(r->buf));
        if (n <= 0) return -1;
        r->pos = 0;
        r->len = (size_t)n;
    }
    return r->buf[r->pos++];
}

/* Reads one CRLF/LF line without the terminator. 0 ok, -1 EOF/error,
 * -2 line longer than the buffer. */
static int qs_rd_line(qs_reader_t *r, char *out, size_t cap)
{
    size_t n = 0;
    for (;;) {
        int ch = qs_rd_get(r);
        if (ch < 0) return -1;
        if (ch == '\n') {
            if (n > 0 && out[n - 1] == '\r') n--;
            if (n >= cap) return -2;
            out[n] = 0;
            return 0;
        }
        if (n + 1 >= cap) return -2;
        out[n++] = (char)ch;
    }
}

/* Looks up a response header value in a raw CRLF header block. Returns the
 * length of the trimmed value copied to out (NUL-terminated) or 0 when absent. */
static int qs_find_header(const char *block, const char *name, char *out, size_t cap)
{
    size_t name_len = strlen(name);
    const char *p = block;
    while (p != NULL && *p != 0) {
        const char *line_end = strchr(p, '\n');
        const char *stop = line_end != NULL ? line_end : p + strlen(p);
        if ((size_t)(stop - p) > name_len && p[name_len] == ':' &&
            qs_strnicmp_n(p, name, name_len) == 0) {
            const char *v = p + name_len + 1;
            while (v < stop && (*v == ' ' || *v == '\t')) v++;
            while (stop > v && (stop[-1] == '\r' || stop[-1] == ' ' || stop[-1] == '\t'))
                stop--;
            size_t n = (size_t)(stop - v);
            if (n + 1 > cap) n = cap > 0 ? cap - 1 : 0;
            if (n > 0) memcpy(out, v, n);
            if (cap > 0) out[n] = 0;
            return (int)n;
        }
        p = line_end != NULL ? line_end + 1 : NULL;
    }
    return 0;
}

/* Reads one response header block (status line + headers). 1xx interim
 * responses are skipped. 0 ok, or a negative QEAF_HTTP_SVC_ERR_*. */
static int qs_http_read_head(qs_reader_t *r, char *out, size_t cap, int *status)
{
    if (cap == 0) return QEAF_HTTP_SVC_ERR_HTTP;
    for (;;) {
        size_t used = 0;
        out[0] = 0;
        for (;;) {
            char line[1024];
            int rc = qs_rd_line(r, line, sizeof(line));
            if (rc == -1) return QEAF_HTTP_SVC_ERR_NET;
            if (rc == -2) return QEAF_HTTP_SVC_ERR_HTTP;
            if (line[0] == 0) break;
            size_t ll = strlen(line);
            if (used + ll + 2 >= cap) return QEAF_HTTP_SVC_ERR_HTTP;
            memcpy(out + used, line, ll);
            used += ll;
            out[used++] = '\r';
            out[used++] = '\n';
            out[used] = 0;
        }
        if (used == 0) return QEAF_HTTP_SVC_ERR_HTTP;
        if (strncmp(out, "HTTP/", 5) != 0) return QEAF_HTTP_SVC_ERR_HTTP;
        const char *sp = strchr(out, ' ');
        if (sp == NULL) return QEAF_HTTP_SVC_ERR_HTTP;
        int code = 0;
        for (int i = 1; i <= 3; i++) {
            char ch = sp[i];
            if (ch < '0' || ch > '9') return QEAF_HTTP_SVC_ERR_HTTP;
            code = code * 10 + (ch - '0');
        }
        if (code < 100 || code > 599) return QEAF_HTTP_SVC_ERR_HTTP;
        if (code < 200 && code != 101) continue;
        *status = code;
        return 0;
    }
}

/* Reads a redirect Location value into out. 0 ok, -1 invalid/too long. */
static int qs_resolve_url(const qs_url_t *base, const char *loc, char *out, size_t cap)
{
    while (*loc == ' ' || *loc == '\t') loc++;
    char origin[400];
    int def = base->tls ? 443 : 80;
    int n;
    if (base->port != def)
        n = snprintf(origin, sizeof(origin), "%s://%s:%d",
                     base->tls ? "https" : "http", base->host, base->port);
    else
        n = snprintf(origin, sizeof(origin), "%s://%s",
                     base->tls ? "https" : "http", base->host);
    if (n < 0 || n >= (int)sizeof(origin)) return -1;
    if (strncmp(loc, "http://", 7) == 0 || strncmp(loc, "https://", 8) == 0)
        n = snprintf(out, cap, "%s", loc);
    else if (loc[0] == '/' && loc[1] == '/')
        n = snprintf(out, cap, "%s:%s", base->tls ? "https" : "http", loc);
    else if (loc[0] == '/')
        n = snprintf(out, cap, "%s%s", origin, loc);
    else {
        int dir_len = (int)strlen(base->path);
        while (dir_len > 0 && base->path[dir_len - 1] != '/') dir_len--;
        n = snprintf(out, cap, "%s%.*s%s", origin, dir_len, base->path, loc);
    }
    if (n < 0 || n >= (int)cap) return -1;
    return 0;
}

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    int fail;
} qs_strbuf_t;

static void qs_sb_add(qs_strbuf_t *b, const char *s, size_t n)
{
    if (b->fail) return;
    if (b->len + n + 1 > b->cap) {
        b->fail = 1;
        return;
    }
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = 0;
}

static void qs_sb_puts(qs_strbuf_t *b, const char *s)
{
    qs_sb_add(b, s, strlen(s));
}

static void qs_sb_printf(qs_strbuf_t *b, const char *fmt, ...)
{
    char tmp[QS_URL_MAX + 256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof(tmp)) {
        b->fail = 1;
        return;
    }
    qs_sb_add(b, tmp, (size_t)n);
}

typedef struct {
    volatile int phase;   /* 0 free, 1 running, 2 ready, 3 failed */
    int error;
    int status;
    int method;
    size_t read_pos;
    size_t body_len;
    size_t resp_len;
    char url[QS_URL_MAX];
    char headers[QS_HDR_MAX];
    char resp_headers[QS_RESP_HDR_MAX];
    unsigned char body[QEAF_HTTP_SERVICE_MAX_IO];
    unsigned char resp[QEAF_HTTP_SERVICE_MAX_IO];
    pthread_t thread;
    int thread_started;
} qeaf_web_slot_t;

static qeaf_web_slot_t g_qs_web[QEAF_HTTP_SERVICE_MAX];

static int qs_http_read_body(qeaf_web_slot_t *s, qs_reader_t *r, int status)
{
    char v[128];
    s->resp_len = 0;
    if (s->method == QEAF_HTTP_SVC_HEAD || status == 204 || status == 304) return 0;
    if (qs_find_header(s->resp_headers, "Transfer-Encoding", v, sizeof(v)) > 0 &&
        qs_strcasestr(v, "chunked") != NULL) {
        for (;;) {
            char line[256];
            if (qs_rd_line(r, line, sizeof(line)) != 0) return QEAF_HTTP_SVC_ERR_HTTP;
            char *semi = strchr(line, ';');
            if (semi != NULL) *semi = 0;
            errno = 0;
            char *end = NULL;
            unsigned long size = strtoul(line, &end, 16);
            while (end != NULL && (*end == ' ' || *end == '\t')) end++;
            if (end == NULL || end == line || *end != 0 || errno != 0)
                return QEAF_HTTP_SVC_ERR_HTTP;
            if (size == 0) {
                for (;;) {
                    if (qs_rd_line(r, line, sizeof(line)) != 0) return QEAF_HTTP_SVC_ERR_HTTP;
                    if (line[0] == 0) break;
                }
                return 0;
            }
            if (size > sizeof(s->resp) - s->resp_len) return QEAF_HTTP_SVC_ERR_TOO_LARGE;
            for (unsigned long i = 0; i < size; i++) {
                int ch = qs_rd_get(r);
                if (ch < 0) return QEAF_HTTP_SVC_ERR_NET;
                s->resp[s->resp_len++] = (unsigned char)ch;
            }
            if (qs_rd_get(r) < 0 || qs_rd_get(r) < 0) return QEAF_HTTP_SVC_ERR_HTTP;
        }
    }
    int n = qs_find_header(s->resp_headers, "Content-Length", v, sizeof(v));
    if (n > 0) {
        unsigned long long len = 0;
        for (int i = 0; i < n; i++) {
            if (v[i] < '0' || v[i] > '9') return QEAF_HTTP_SVC_ERR_HTTP;
            len = len * 10 + (unsigned)(v[i] - '0');
            if (len > sizeof(s->resp)) return QEAF_HTTP_SVC_ERR_TOO_LARGE;
        }
        while (s->resp_len < (size_t)len) {
            int ch = qs_rd_get(r);
            if (ch < 0) return QEAF_HTTP_SVC_ERR_NET;
            s->resp[s->resp_len++] = (unsigned char)ch;
        }
        return 0;
    }
    for (;;) {
        int ch = qs_rd_get(r);
        if (ch < 0) return 0;
        if (s->resp_len >= sizeof(s->resp)) return QEAF_HTTP_SVC_ERR_TOO_LARGE;
        s->resp[s->resp_len++] = (unsigned char)ch;
    }
}

static int qs_http_run(qeaf_web_slot_t *s)
{
    static const char *const verbs[] = {
        "", "GET", "POST", "PUT", "DELETE", "PATCH", "HEAD", "OPTIONS"
    };
    char url[QS_URL_MAX];
    char hdr[QS_RESP_HDR_MAX];
    int status = 0;
    int redirected = 0;
    if (s->method < QEAF_HTTP_SVC_GET || s->method > QEAF_HTTP_SVC_OPTIONS)
        return QEAF_HTTP_SVC_ERR_ARG;
    snprintf(url, sizeof(url), "%s", s->url);
    for (;;) {
        qs_url_t u;
        if (qs_url_parse(url, &u) != 0) return QEAF_HTTP_SVC_ERR_ARG;
        qs_conn_t c;
        int tls_fail = 0;
        if (qs_conn_open(&c, &u, 0, &tls_fail, NULL) != 0)
            return tls_fail ? QEAF_HTTP_SVC_ERR_TLS : QEAF_HTTP_SVC_ERR_NET;
        char head[QS_HDR_MAX + QS_URL_MAX + 512];
        qs_strbuf_t b;
        b.buf = head;
        b.cap = sizeof(head);
        b.len = 0;
        b.fail = 0;
        qs_sb_printf(&b, "%s %s HTTP/1.1\r\n", verbs[s->method], u.path);
        int have_host = s->headers[0] != 0 && qs_strcasestr(s->headers, "Host:") != NULL;
        if (!have_host) {
            int def = u.tls ? 443 : 80;
            if (u.port != def) qs_sb_printf(&b, "Host: %s:%d\r\n", u.host, u.port);
            else qs_sb_printf(&b, "Host: %s\r\n", u.host);
        }
        qs_sb_puts(&b, "User-Agent: QEAF/1.0\r\nAccept-Encoding: identity\r\nConnection: close\r\n");
        if (s->headers[0] != 0) {
            size_t hl = strlen(s->headers);
            qs_sb_add(&b, s->headers, hl);
            if (hl < 2 || s->headers[hl - 2] != '\r' || s->headers[hl - 1] != '\n')
                qs_sb_puts(&b, "\r\n");
        }
        if (s->body_len > 0 || s->method == QEAF_HTTP_SVC_POST ||
            s->method == QEAF_HTTP_SVC_PUT || s->method == QEAF_HTTP_SVC_PATCH)
            qs_sb_printf(&b, "Content-Length: %zu\r\n", s->body_len);
        qs_sb_puts(&b, "\r\n");
        int err = 0;
        if (b.fail || qs_write_all(&c, head, b.len) != 0 ||
            (s->body_len > 0 && qs_write_all(&c, s->body, s->body_len) != 0))
            err = QEAF_HTTP_SVC_ERR_NET;
        qs_reader_t r;
        memset(&r, 0, sizeof(r));
        r.c = &c;
        if (err == 0) err = qs_http_read_head(&r, hdr, sizeof(hdr), &status);
        if (err == 0 && (status == 301 || status == 302 || status == 303 ||
                         status == 307 || status == 308) && redirected < 5) {
            char loc[QS_URL_MAX], next[QS_URL_MAX];
            if (qs_find_header(hdr, "Location", loc, sizeof(loc)) > 0 &&
                qs_resolve_url(&u, loc, next, sizeof(next)) == 0) {
                qs_conn_close(&c);
                snprintf(url, sizeof(url), "%s", next);
                redirected++;
                if (status == 303 || ((status == 301 || status == 302) &&
                                      s->method == QEAF_HTTP_SVC_POST)) {
                    s->method = QEAF_HTTP_SVC_GET;
                    s->body_len = 0;
                }
                continue;
            }
        }
        if (err != 0) {
            qs_conn_close(&c);
            return err;
        }
        snprintf(s->resp_headers, sizeof(s->resp_headers), "%s", hdr);
        err = qs_http_read_body(s, &r, status);
        qs_conn_close(&c);
        if (err != 0) return err;
        s->status = status;
        return 0;
    }
}

static void *qs_web_worker(void *param)
{
    qeaf_web_slot_t *s = (qeaf_web_slot_t *)param;
    int err = qs_http_run(s);
    s->error = err;
    __atomic_store_n(&s->phase, err == 0 ? 2 : 3, __ATOMIC_RELEASE);
    return NULL;
}

static int QEAF_APP_CALL api_http_start(int method, const char *url,
                                        const char *headers, const void *body,
                                        size_t body_len)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_HTTP_SVC_ERR_PERM;
    if (method < QEAF_HTTP_SVC_GET || method > QEAF_HTTP_SVC_OPTIONS ||
        url == NULL || url[0] == 0 || strlen(url) >= QS_URL_MAX ||
        body_len > QEAF_HTTP_SERVICE_MAX_IO || (body_len > 0 && body == NULL))
        return QEAF_HTTP_SVC_ERR_ARG;
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)
        return QEAF_HTTP_SVC_ERR_ARG;
    if (headers != NULL && strlen(headers) >= QS_HDR_MAX)
        return QEAF_HTTP_SVC_ERR_ARG;
    int slot = -1;
    for (int i = 0; i < (int)QEAF_HTTP_SERVICE_MAX; i++) {
        if (__atomic_load_n(&g_qs_web[i].phase, __ATOMIC_ACQUIRE) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return QEAF_HTTP_SVC_ERR_LIMIT;
    qeaf_web_slot_t *s = &g_qs_web[slot];
    memset(s, 0, sizeof(*s));
    s->method = method;
    s->body_len = body_len;
    snprintf(s->url, sizeof(s->url), "%s", url);
    if (headers != NULL) snprintf(s->headers, sizeof(s->headers), "%s", headers);
    if (body_len > 0) memcpy(s->body, body, body_len);
    __atomic_store_n(&s->phase, 1, __ATOMIC_RELEASE);
    if (pthread_create(&s->thread, NULL, qs_web_worker, s) != 0) {
        __atomic_store_n(&s->phase, 0, __ATOMIC_RELEASE);
        return QEAF_HTTP_SVC_ERR_GENERIC;
    }
    s->thread_started = 1;
    return slot + 1;
}

static qeaf_web_slot_t *qs_web_slot(int handle)
{
    if (handle < 1 || handle > (int)QEAF_HTTP_SERVICE_MAX) return NULL;
    qeaf_web_slot_t *s = &g_qs_web[handle - 1];
    return __atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) != 0 ? s : NULL;
}

static int QEAF_APP_CALL api_http_poll(int handle)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_HTTP_SVC_ERR_PERM;
    qeaf_web_slot_t *s = qs_web_slot(handle);
    if (s == NULL) return QEAF_HTTP_SVC_ERR_ARG;
    int phase = __atomic_load_n(&s->phase, __ATOMIC_ACQUIRE);
    if (phase == 2) return 1;
    if (phase == 3) return s->error;
    return 0;
}

static int QEAF_APP_CALL api_http_status(int handle)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_HTTP_SVC_ERR_PERM;
    qeaf_web_slot_t *s = qs_web_slot(handle);
    if (s == NULL) return QEAF_HTTP_SVC_ERR_ARG;
    int phase = __atomic_load_n(&s->phase, __ATOMIC_ACQUIRE);
    if (phase == 3) return s->error;
    if (phase != 2) return QEAF_HTTP_SVC_ERR_AGAIN;
    return s->status;
}

static int QEAF_APP_CALL api_http_header(int handle, const char *name,
                                         char *out, size_t cap)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_HTTP_SVC_ERR_PERM;
    if (name == NULL || out == NULL || cap == 0) return QEAF_HTTP_SVC_ERR_ARG;
    qeaf_web_slot_t *s = qs_web_slot(handle);
    if (s == NULL) return QEAF_HTTP_SVC_ERR_ARG;
    if (__atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) != 2) return QEAF_HTTP_SVC_ERR_AGAIN;
    return qs_find_header(s->resp_headers, name, out, cap);
}

static int QEAF_APP_CALL api_http_read(int handle, void *buffer, size_t cap)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_HTTP_SVC_ERR_PERM;
    qeaf_web_slot_t *s = qs_web_slot(handle);
    if (s == NULL || (buffer == NULL && cap > 0)) return QEAF_HTTP_SVC_ERR_ARG;
    if (__atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) != 2) return QEAF_HTTP_SVC_ERR_AGAIN;
    size_t left = s->resp_len - s->read_pos;
    if (left == 0) return 0;
    size_t take = cap < left ? cap : left;
    if (take > QEAF_HTTP_SERVICE_MAX_IO) take = QEAF_HTTP_SERVICE_MAX_IO;
    memcpy(buffer, s->resp + s->read_pos, take);
    s->read_pos += take;
    return (int)take;
}

static int QEAF_APP_CALL api_http_close(int handle)
{
    qeaf_web_slot_t *s = qs_web_slot(handle);
    if (s == NULL) return QEAF_HTTP_SVC_ERR_ARG;
    if (s->thread_started) {
        pthread_join(s->thread, NULL);
        s->thread_started = 0;
    }
    memset(s, 0, sizeof(*s));
    return 0;
}

/* ---------- gRPC unary (TLS + HTTP/2 + minimal HPACK) ---------- */

typedef struct {
    volatile int phase;
    int error;
    int grpc_status;
    size_t resp_len;
    unsigned char *resp_out;
    size_t resp_cap;
    size_t req_len;
    char url[QS_URL_MAX];
    char metadata[QS_HDR_MAX];
    char message[256];
    unsigned char req[QEAF_GRPC_MAX_IO];
    pthread_t thread;
    int thread_started;
} qeaf_grpc_slot_t;

static qeaf_grpc_slot_t g_qs_grpc[QEAF_GRPC_MAX_CALLS];

static const struct { const char *n; const char *v; } qs_hpack_static[62] = {
    { NULL, NULL },
    { ":authority", "" }, { ":method", "GET" }, { ":method", "POST" },
    { ":path", "/" }, { ":path", "/index.html" }, { ":scheme", "http" },
    { ":scheme", "https" }, { ":status", "200" }, { ":status", "204" },
    { ":status", "206" }, { ":status", "304" }, { ":status", "400" },
    { ":status", "404" }, { ":status", "500" }, { "accept-charset", "" },
    { "accept-encoding", "gzip, deflate" }, { "accept-language", "" },
    { "accept-ranges", "" }, { "accept", "" },
    { "access-control-allow-origin", "" }, { "age", "" }, { "allow", "" },
    { "authorization", "" }, { "cache-control", "" },
    { "content-disposition", "" }, { "content-encoding", "" },
    { "content-language", "" }, { "content-length", "" },
    { "content-location", "" }, { "content-range", "" }, { "content-type", "" },
    { "cookie", "" }, { "date", "" }, { "etag", "" }, { "expect", "" },
    { "expires", "" }, { "from", "" }, { "host", "" }, { "if-match", "" },
    { "if-modified-since", "" }, { "if-none-match", "" }, { "if-range", "" },
    { "if-unmodified-since", "" }, { "last-modified", "" }, { "link", "" },
    { "location", "" }, { "max-forwards", "" }, { "proxy-authenticate", "" },
    { "proxy-authorization", "" }, { "range", "" }, { "referer", "" },
    { "refresh", "" }, { "retry-after", "" }, { "server", "" },
    { "set-cookie", "" }, { "strict-transport-security", "" },
    { "transfer-encoding", "" }, { "user-agent", "" }, { "vary", "" },
    { "via", "" }, { "www-authenticate", "" }
};

static int qs_hp_int(unsigned char *buf, size_t cap, size_t *pos,
                     unsigned prefix, uint64_t val)
{
    unsigned max = (1u << prefix) - 1u;
    if (*pos >= cap) return -1;
    if (val < max) {
        buf[(*pos)++] = (unsigned char)val;
        return 0;
    }
    buf[(*pos)++] = (unsigned char)max;
    val -= max;
    while (val >= 128) {
        if (*pos >= cap) return -1;
        buf[(*pos)++] = (unsigned char)((val & 0x7f) | 0x80);
        val >>= 7;
    }
    if (*pos >= cap) return -1;
    buf[(*pos)++] = (unsigned char)val;
    return 0;
}

static int qs_hp_str(unsigned char *buf, size_t cap, size_t *pos,
                     const char *s, size_t len)
{
    if (len > 0x7fffffffu) return -1;
    if (qs_hp_int(buf, cap, pos, 7, len) != 0) return -1;
    if (*pos + len > cap) return -1;
    if (len > 0) memcpy(buf + *pos, s, len);
    *pos += len;
    return 0;
}

/* Literal header field without indexing, new name (0x00 prefix). */
static int qs_hp_lit(unsigned char *buf, size_t cap, size_t *pos,
                     const char *name, const char *val)
{
    if (*pos >= cap) return -1;
    buf[(*pos)++] = 0x00;
    if (qs_hp_str(buf, cap, pos, name, strlen(name)) != 0) return -1;
    return qs_hp_str(buf, cap, pos, val, strlen(val));
}

static int qs_hp_dec_int(const unsigned char *p, size_t len, size_t *pos,
                         unsigned prefix, uint64_t *out)
{
    if (*pos >= len) return -1;
    unsigned max = (1u << prefix) - 1u;
    uint64_t v = p[(*pos)++] & max;
    if (v < max) {
        *out = v;
        return 0;
    }
    unsigned shift = 0;
    for (;;) {
        if (*pos >= len || shift > 56) return -1;
        unsigned char b = p[(*pos)++];
        v += (uint64_t)(b & 0x7f) << shift;
        if ((b & 0x80) == 0) break;
        shift += 7;
    }
    *out = v;
    return 0;
}

static int qs_huff_decode(const unsigned char *in, size_t inlen, char *out, size_t cap)
{
    uint64_t acc = 0;
    int nbits = 0;
    size_t o = 0;
    for (size_t i = 0; i < inlen; i++) {
        for (int b = 7; b >= 0; b--) {
            acc = (acc << 1) | (uint64_t)((in[i] >> b) & 1u);
            nbits++;
            int found = 0;
            for (int sym = 0; sym < 256; sym++) {
                if (qeaf_huff_sym[sym].bits == nbits && qeaf_huff_sym[sym].code == acc) {
                    if (o + 1 >= cap) return -1;
                    out[o++] = (char)sym;
                    acc = 0;
                    nbits = 0;
                    found = 1;
                    break;
                }
            }
            if (!found && nbits > 30) return -1;
        }
    }
    if (nbits > 7) return -1;
    out[o] = 0;
    return (int)o;
}

static int qs_hp_dec_str(const unsigned char *p, size_t len, size_t *pos,
                         char *out, size_t cap)
{
    if (*pos >= len || cap == 0) return -1;
    int huff = (p[*pos] & 0x80) != 0;
    uint64_t slen = 0;
    if (qs_hp_dec_int(p, len, pos, 7, &slen) != 0) return -1;
    if (slen > (uint64_t)(len - *pos)) return -1;
    const unsigned char *src = p + *pos;
    *pos += (size_t)slen;
    if (huff) return qs_huff_decode(src, (size_t)slen, out, cap);
    size_t n = (size_t)slen;
    if (n + 1 > cap) n = cap - 1;
    if (n > 0) memcpy(out, src, n);
    out[n] = 0;
    return (int)n;
}

typedef struct {
    char *dn[64];
    char *dv[64];
    int ndyn;
    size_t dyn_size;
    size_t max_size;
    int status;
    char grpc_status[32];
    char grpc_message[512];
} qs_h2_headers_t;

static void qs_h2_headers_init(qs_h2_headers_t *h)
{
    memset(h, 0, sizeof(*h));
    h->max_size = 4096;
}

static void qs_h2_headers_free(qs_h2_headers_t *h)
{
    for (int i = 0; i < h->ndyn; i++) {
        free(h->dn[i]);
        free(h->dv[i]);
    }
    h->ndyn = 0;
    h->dyn_size = 0;
}

static void qs_h2_evict(qs_h2_headers_t *h)
{
    while (h->dyn_size > h->max_size && h->ndyn > 0) {
        h->ndyn--;
        h->dyn_size -= strlen(h->dn[h->ndyn]) + strlen(h->dv[h->ndyn]) + 32;
        free(h->dn[h->ndyn]);
        free(h->dv[h->ndyn]);
    }
}

static const char *qs_h2_lookup(const qs_h2_headers_t *h, uint64_t idx,
                                const char **val)
{
    if (idx == 0) return NULL;
    if (idx <= 61) {
        if (val != NULL) *val = qs_hpack_static[idx].v;
        return qs_hpack_static[idx].n;
    }
    idx -= 62;
    if (idx < (uint64_t)h->ndyn) {
        if (val != NULL) *val = h->dv[idx];
        return h->dn[idx];
    }
    return NULL;
}

static void qs_h2_add_dyn(qs_h2_headers_t *h, const char *name, const char *val)
{
    size_t sz = strlen(name) + strlen(val) + 32;
    if (sz > h->max_size) {
        for (int i = 0; i < h->ndyn; i++) {
            free(h->dn[i]);
            free(h->dv[i]);
        }
        h->ndyn = 0;
        h->dyn_size = 0;
        return;
    }
    if (h->ndyn == 64) {
        h->ndyn--;
        h->dyn_size -= strlen(h->dn[h->ndyn]) + strlen(h->dv[h->ndyn]) + 32;
        free(h->dn[h->ndyn]);
        free(h->dv[h->ndyn]);
    }
    memmove(&h->dn[1], &h->dn[0], (size_t)h->ndyn * sizeof(char *));
    memmove(&h->dv[1], &h->dv[0], (size_t)h->ndyn * sizeof(char *));
    h->dn[0] = strdup(name);
    h->dv[0] = strdup(val);
    if (h->dn[0] == NULL || h->dv[0] == NULL) {
        free(h->dn[0]);
        free(h->dv[0]);
        return;
    }
    h->ndyn++;
    h->dyn_size += strlen(h->dn[0]) + strlen(h->dv[0]) + 32;
    qs_h2_evict(h);
}

static int qs_hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void qs_h2_field(qs_h2_headers_t *h, const char *name, const char *val)
{
    if (strcmp(name, ":status") == 0) {
        if (h->status == 0) h->status = atoi(val);
    } else if (strcmp(name, "grpc-status") == 0) {
        snprintf(h->grpc_status, sizeof(h->grpc_status), "%s", val);
    } else if (strcmp(name, "grpc-message") == 0) {
        size_t o = 0;
        for (size_t i = 0; val[i] != 0 && o + 1 < sizeof(h->grpc_message); i++) {
            int hi = val[i] == '%' ? qs_hexval((unsigned char)val[i + 1]) : -1;
            int lo = hi >= 0 ? qs_hexval((unsigned char)val[i + 2]) : -1;
            if (hi >= 0 && lo >= 0) {
                h->grpc_message[o++] = (char)((hi << 4) | lo);
                i += 2;
            } else {
                h->grpc_message[o++] = val[i];
            }
        }
        h->grpc_message[o] = 0;
    }
}

static int qs_hpack_decode(qs_h2_headers_t *h, const unsigned char *p, size_t len)
{
    size_t pos = 0;
    while (pos < len) {
        unsigned char b = p[pos];
        char name[256], val[1024];
        if (b & 0x80) {
            uint64_t idx = 0;
            if (qs_hp_dec_int(p, len, &pos, 7, &idx) != 0) return -1;
            const char *v = NULL;
            const char *n = qs_h2_lookup(h, idx, &v);
            if (n == NULL) return -1;
            qs_h2_field(h, n, v != NULL ? v : "");
        } else if ((b & 0xC0) == 0x40 || (b & 0xF0) == 0x00 || (b & 0xF0) == 0x10) {
            int index = (b & 0xC0) == 0x40;
            uint64_t idx = 0;
            if (qs_hp_dec_int(p, len, &pos, index ? 6 : 4, &idx) != 0) return -1;
            if (idx != 0) {
                const char *v = NULL;
                const char *n = qs_h2_lookup(h, idx, &v);
                if (n == NULL) return -1;
                snprintf(name, sizeof(name), "%s", n);
            } else if (qs_hp_dec_str(p, len, &pos, name, sizeof(name)) < 0) {
                return -1;
            }
            if (qs_hp_dec_str(p, len, &pos, val, sizeof(val)) < 0) return -1;
            qs_h2_field(h, name, val);
            if (index) qs_h2_add_dyn(h, name, val);
        } else if ((b & 0xE0) == 0x20) {
            uint64_t sz = 0;
            if (qs_hp_dec_int(p, len, &pos, 5, &sz) != 0) return -1;
            h->max_size = sz > 65536 ? 65536 : (size_t)sz;
            qs_h2_evict(h);
        } else {
            return -1;
        }
    }
    return 0;
}

static int qs_h2_send(qs_conn_t *c, int type, int flags, uint32_t sid,
                      const unsigned char *payload, size_t len)
{
    if (len > 0xffffffu) return -1;
    unsigned char h[9];
    h[0] = (unsigned char)(len >> 16);
    h[1] = (unsigned char)(len >> 8);
    h[2] = (unsigned char)len;
    h[3] = (unsigned char)type;
    h[4] = (unsigned char)flags;
    h[5] = (unsigned char)((sid >> 24) & 0x7f);
    h[6] = (unsigned char)(sid >> 16);
    h[7] = (unsigned char)(sid >> 8);
    h[8] = (unsigned char)sid;
    if (qs_write_all(c, h, 9) != 0) return -1;
    if (len > 0 && qs_write_all(c, payload, len) != 0) return -1;
    return 0;
}

static int qs_h2_recv(qs_conn_t *c, int *type, int *flags, uint32_t *sid,
                      unsigned char **payload, size_t *plen)
{
    unsigned char h[9];
    *payload = NULL;
    *plen = 0;
    size_t got = 0;
    while (got < sizeof(h)) {
        int n = qs_read_some(c, h + got, sizeof(h) - got);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    size_t len = ((size_t)h[0] << 16) | ((size_t)h[1] << 8) | h[2];
    if (len > (16u << 20)) return -1;
    *type = h[3];
    *flags = h[4];
    *sid = ((uint32_t)(h[5] & 0x7f) << 24) | ((uint32_t)h[6] << 16) |
           ((uint32_t)h[7] << 8) | h[8];
    *plen = len;
    if (len > 0) {
        unsigned char *pl = (unsigned char *)malloc(len);
        if (pl == NULL) return -1;
        got = 0;
        while (got < len) {
            int n = qs_read_some(c, pl + got, len - got);
            if (n <= 0) {
                free(pl);
                return -1;
            }
            got += (size_t)n;
        }
        *payload = pl;
    }
    return 0;
}

/* Strips HTTP/2 PADDED and PRIORITY framing from a HEADERS/DATA payload.
 * Returns 0 ok; off and plen describe the application bytes. */
static int qs_h2_strip(int flags, const unsigned char *pl, size_t pn,
                       size_t *off, size_t *plen)
{
    size_t o = 0, e = pn;
    if (flags & 0x8) {
        if (pn < 1 || (size_t)pl[0] + 1 > pn) return -1;
        o = 1;
        e = pn - (size_t)pl[0];
    }
    if (flags & 0x20) {
        if (e - o < 5) return -1;
        o += 5;
    }
    if (e < o) return -1;
    *off = o;
    *plen = e - o;
    return 0;
}

static int qs_grpc_run(qeaf_grpc_slot_t *s)
{
    qs_url_t u;
    if (qs_url_parse(s->url, &u) != 0 || !u.tls) return QEAF_GRPC_ERR_ARG;
    size_t flen = 5 + s->req_len;
    unsigned char *frame = (unsigned char *)malloc(flen > 0 ? flen : 1);
    unsigned char *hblk = (unsigned char *)malloc(65536);
    unsigned char *body = (unsigned char *)malloc(QEAF_GRPC_MAX_IO + 16);
    if (frame == NULL || hblk == NULL || body == NULL) {
        free(frame);
        free(hblk);
        free(body);
        return QEAF_GRPC_ERR_GENERIC;
    }
    frame[0] = 0;
    frame[1] = (unsigned char)((s->req_len >> 24) & 0xff);
    frame[2] = (unsigned char)((s->req_len >> 16) & 0xff);
    frame[3] = (unsigned char)((s->req_len >> 8) & 0xff);
    frame[4] = (unsigned char)(s->req_len & 0xff);
    if (s->req_len > 0) memcpy(frame + 5, s->req, s->req_len);

    qs_conn_t c;
    int tls_fail = 0, alpn_ok = 0, err = 0;
    qs_h2_headers_t h;
    qs_h2_headers_init(&h);
    size_t hblk_len = 0;
    int hblk_expect = 0;
    size_t body_len = 0;
    uint64_t deadline = host_monotonic_ms() + 20000u;

    if (qs_conn_open(&c, &u, 1, &tls_fail, &alpn_ok) != 0) {
        err = tls_fail ? QEAF_GRPC_ERR_TLS : QEAF_GRPC_ERR_NET;
        goto done;
    }
    if (!alpn_ok) {
        err = QEAF_GRPC_ERR_PROTO;
        goto done_c;
    }

    static const char preface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    if (qs_write_all(&c, preface, sizeof(preface) - 1) != 0 ||
        qs_h2_send(&c, 0x4, 0, 0, NULL, 0) != 0) {
        err = QEAF_GRPC_ERR_NET;
        goto done_c;
    }
    {
        unsigned char inc[4] = { 0x00, 0x10, 0x00, 0x00 }; /* +1048576 */
        if (qs_h2_send(&c, 0x8, 0, 0, inc, 4) != 0) {
            err = QEAF_GRPC_ERR_NET;
            goto done_c;
        }
    }
    {
        size_t hp = 0;
        char auth[300];
        if (u.port != 443) snprintf(auth, sizeof(auth), "%s:%d", u.host, u.port);
        else snprintf(auth, sizeof(auth), "%s", u.host);
        if (qs_hp_lit(hblk, 65536, &hp, ":method", "POST") != 0 ||
            qs_hp_lit(hblk, 65536, &hp, ":scheme", "https") != 0 ||
            qs_hp_lit(hblk, 65536, &hp, ":path", u.path) != 0 ||
            qs_hp_lit(hblk, 65536, &hp, ":authority", auth) != 0 ||
            qs_hp_lit(hblk, 65536, &hp, "content-type", "application/grpc") != 0 ||
            qs_hp_lit(hblk, 65536, &hp, "te", "trailers") != 0) {
            err = QEAF_GRPC_ERR_GENERIC;
            goto done_c;
        }
        const char *m = s->metadata;
        while (*m != 0) {
            const char *eol = strchr(m, '\n');
            size_t ll = eol != NULL ? (size_t)(eol - m) : strlen(m);
            while (ll > 0 && (m[ll - 1] == '\r' || m[ll - 1] == ' ' || m[ll - 1] == '\t'))
                ll--;
            const char *colon = (const char *)memchr(m, ':', ll);
            if (colon != NULL) {
                size_t nl = (size_t)(colon - m);
                while (nl > 0 && (m[nl - 1] == ' ' || m[nl - 1] == '\t')) nl--;
                const char *val = colon + 1;
                const char *end = m + ll;
                while (val < end && (*val == ' ' || *val == '\t')) val++;
                if (nl > 0 && nl < 100 && m[0] != ':') {
                    char nm[100], vbuf[1024];
                    for (size_t i = 0; i < nl; i++) {
                        char ch = m[i];
                        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
                        nm[i] = ch;
                    }
                    nm[nl] = 0;
                    size_t vl = (size_t)(end - val);
                    if (vl >= sizeof(vbuf)) vl = sizeof(vbuf) - 1;
                    memcpy(vbuf, val, vl);
                    vbuf[vl] = 0;
                    if (strcmp(nm, "te") != 0 && strcmp(nm, "content-type") != 0 &&
                        strcmp(nm, "host") != 0 && strcmp(nm, "connection") != 0) {
                        if (qs_hp_lit(hblk, 65536, &hp, nm, vbuf) != 0) {
                            err = QEAF_GRPC_ERR_GENERIC;
                            goto done_c;
                        }
                    }
                }
            }
            if (eol == NULL) break;
            m = eol + 1;
        }
        if (qs_h2_send(&c, 0x1, 0x4, 1, hblk, hp) != 0) {
            err = QEAF_GRPC_ERR_NET;
            goto done_c;
        }
    }
    {
        size_t off = 0;
        int64_t peer_window = 65535;
        int64_t peer_initial = 65535;
        size_t max_frame = 16384;
        int end_sent = 0;
        int done_stream = 0;
        if (flen == 0) {
            if (qs_h2_send(&c, 0x0, 0x1, 1, NULL, 0) != 0) {
                err = QEAF_GRPC_ERR_NET;
                goto done_c;
            }
            end_sent = 1;
        }
        while (!done_stream) {
            while (off < flen && peer_window > 0 && !end_sent) {
                size_t chunk = flen - off;
                if (chunk > max_frame) chunk = max_frame;
                if ((int64_t)chunk > peer_window) chunk = (size_t)peer_window;
                int last = off + chunk == flen;
                if (qs_h2_send(&c, 0x0, last ? 0x1 : 0x0, 1, frame + off, chunk) != 0) {
                    err = QEAF_GRPC_ERR_NET;
                    break;
                }
                off += chunk;
                peer_window -= (int64_t)chunk;
                if (last) end_sent = 1;
            }
            if (err != 0) break;
            if (host_monotonic_ms() > deadline) {
                err = QEAF_GRPC_ERR_NET;
                break;
            }
            int type = 0, flags = 0;
            uint32_t sid = 0;
            unsigned char *pl = NULL;
            size_t pn = 0;
            if (qs_h2_recv(&c, &type, &flags, &sid, &pl, &pn) != 0) {
                err = QEAF_GRPC_ERR_NET;
                break;
            }
            int ferr = 0;
            switch (type) {
            case 0x4: /* SETTINGS */
                if (!(flags & 0x1) && pn % 6 == 0) {
                    for (size_t i = 0; i + 6 <= pn; i += 6) {
                        unsigned id = ((unsigned)pl[i] << 8) | pl[i + 1];
                        uint32_t v = ((uint32_t)pl[i + 2] << 24) | ((uint32_t)pl[i + 3] << 16) |
                                     ((uint32_t)pl[i + 4] << 8) | pl[i + 5];
                        if (id == 4) {
                            peer_window += (int64_t)v - peer_initial;
                            peer_initial = v;
                        } else if (id == 5 && v >= 16384 && v <= 16777215) {
                            max_frame = v;
                        }
                    }
                    if (qs_h2_send(&c, 0x4, 0x1, 0, NULL, 0) != 0) ferr = QEAF_GRPC_ERR_NET;
                }
                break;
            case 0x6: /* PING */
                if (!(flags & 0x1) && pn == 8 && qs_h2_send(&c, 0x6, 0x1, 0, pl, 8) != 0)
                    ferr = QEAF_GRPC_ERR_NET;
                break;
            case 0x8: /* WINDOW_UPDATE */
                if (pn >= 4 && sid == 0) {
                    uint32_t inc = ((uint32_t)pl[0] << 24) | ((uint32_t)pl[1] << 16) |
                                   ((uint32_t)pl[2] << 8) | pl[3];
                    peer_window += (int64_t)(inc & 0x7fffffffu);
                }
                break;
            case 0x1: /* HEADERS */
            case 0x9: /* CONTINUATION */
                if (sid == 1) {
                    if (type == 0x1) {
                        size_t offp = 0, plen2 = 0;
                        if (hblk_expect) {
                            ferr = QEAF_GRPC_ERR_PROTO;
                            break;
                        }
                        if (qs_h2_strip(flags, pl, pn, &offp, &plen2) != 0 ||
                            plen2 > 65536) {
                            ferr = QEAF_GRPC_ERR_PROTO;
                            break;
                        }
                        hblk_len = 0;
                        if (plen2 > 0) memcpy(hblk, pl + offp, plen2);
                        hblk_len = plen2;
                    } else {
                        if (!hblk_expect || hblk_len + pn > 65536) {
                            ferr = QEAF_GRPC_ERR_PROTO;
                            break;
                        }
                        if (pn > 0) memcpy(hblk + hblk_len, pl, pn);
                        hblk_len += pn;
                    }
                    if (flags & 0x4) {
                        hblk_expect = 0;
                        if (qs_hpack_decode(&h, hblk, hblk_len) != 0)
                            ferr = QEAF_GRPC_ERR_PROTO;
                    } else {
                        hblk_expect = 1;
                    }
                    if (flags & 0x1) done_stream = 1;
                }
                break;
            case 0x0: /* DATA */
                if (sid == 1) {
                    size_t offp = 0, plen2 = 0;
                    if (qs_h2_strip(flags, pl, pn, &offp, &plen2) != 0) {
                        ferr = QEAF_GRPC_ERR_PROTO;
                        break;
                    }
                    if (body_len + plen2 > QEAF_GRPC_MAX_IO + 5u) {
                        ferr = QEAF_GRPC_ERR_TOO_LARGE;
                    } else {
                        if (plen2 > 0) memcpy(body + body_len, pl + offp, plen2);
                        body_len += plen2;
                        if (pn > 0) {
                            unsigned char inc[4] = {
                                (unsigned char)(pn >> 24), (unsigned char)(pn >> 16),
                                (unsigned char)(pn >> 8), (unsigned char)pn
                            };
                            if (qs_h2_send(&c, 0x8, 0, 0, inc, 4) != 0 ||
                                qs_h2_send(&c, 0x8, 0, 1, inc, 4) != 0)
                                ferr = QEAF_GRPC_ERR_NET;
                        }
                    }
                    if (flags & 0x1) done_stream = 1;
                }
                break;
            case 0x2: /* RST_STREAM */
                if (sid == 1) err = QEAF_GRPC_ERR_PROTO;
                done_stream = 1;
                break;
            case 0x7: /* GOAWAY */
                if (!done_stream) {
                    err = QEAF_GRPC_ERR_PROTO;
                    done_stream = 1;
                }
                break;
            default:
                break;
            }
            free(pl);
            if (ferr != 0) {
                err = ferr;
                break;
            }
            if (err != 0) break;
        }
    }
    if (err == 0) {
        if (body_len >= 5) {
            if (body[0] != 0) {
                err = QEAF_GRPC_ERR_PROTO;
            } else {
                size_t msg_len = ((size_t)body[1] << 24) | ((size_t)body[2] << 16) |
                                 ((size_t)body[3] << 8) | body[4];
                if (body_len < 5 + msg_len) err = QEAF_GRPC_ERR_PROTO;
                else if (msg_len > s->resp_cap) err = QEAF_GRPC_ERR_TOO_LARGE;
                else {
                    if (msg_len > 0 && s->resp_out != NULL)
                        memcpy(s->resp_out, body + 5, msg_len);
                    s->resp_len = msg_len;
                }
            }
        } else if (body_len > 0) {
            err = QEAF_GRPC_ERR_PROTO;
        } else {
            s->resp_len = 0;
        }
    }
    if (err == 0) {
        int gs;
        if (h.grpc_status[0] != 0) {
            int v = 0;
            for (const char *p = h.grpc_status; *p >= '0' && *p <= '9'; p++)
                v = v * 10 + (*p - '0');
            gs = v;
        } else if (h.status == 404) gs = 12;
        else if (h.status == 401) gs = 16;
        else if (h.status == 403) gs = 7;
        else if (h.status == 429 || h.status == 502 || h.status == 503 || h.status == 504)
            gs = 14;
        else if (h.status == 200) gs = 0;
        else gs = 2;
        s->grpc_status = gs;
        size_t ml = strlen(h.grpc_message);
        if (ml >= sizeof(s->message)) ml = sizeof(s->message) - 1;
        memcpy(s->message, h.grpc_message, ml);
        s->message[ml] = 0;
    }
done_c:
    qs_conn_close(&c);
done:
    qs_h2_headers_free(&h);
    free(frame);
    free(hblk);
    free(body);
    return err;
}

static void *qs_grpc_worker(void *param)
{
    qeaf_grpc_slot_t *s = (qeaf_grpc_slot_t *)param;
    int err = qs_grpc_run(s);
    s->error = err;
    __atomic_store_n(&s->phase, err == 0 ? 2 : 3, __ATOMIC_RELEASE);
    return NULL;
}

static qeaf_grpc_slot_t *qs_grpc_slot(int handle)
{
    if (handle < 1 || handle > (int)QEAF_GRPC_MAX_CALLS) return NULL;
    qeaf_grpc_slot_t *s = &g_qs_grpc[handle - 1];
    return __atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) != 0 ? s : NULL;
}

static int QEAF_APP_CALL api_grpc_call(const char *url, const void *request,
                                       size_t request_len, const char *metadata,
                                       void *response, size_t response_cap)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_GRPC_ERR_PERM;
    if (url == NULL || url[0] == 0 || strlen(url) >= QS_URL_MAX ||
        request_len > QEAF_GRPC_MAX_IO || (request_len > 0 && request == NULL) ||
        (response_cap > 0 && response == NULL))
        return QEAF_GRPC_ERR_ARG;
    if (strncmp(url, "https://", 8) != 0) return QEAF_GRPC_ERR_ARG;
    if (metadata != NULL && strlen(metadata) >= QS_HDR_MAX)
        return QEAF_GRPC_ERR_ARG;
    int slot = -1;
    for (int i = 0; i < (int)QEAF_GRPC_MAX_CALLS; i++) {
        if (__atomic_load_n(&g_qs_grpc[i].phase, __ATOMIC_ACQUIRE) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return QEAF_GRPC_ERR_LIMIT;
    qeaf_grpc_slot_t *s = &g_qs_grpc[slot];
    memset(s, 0, sizeof(*s));
    snprintf(s->url, sizeof(s->url), "%s", url);
    if (metadata != NULL) snprintf(s->metadata, sizeof(s->metadata), "%s", metadata);
    if (request_len > 0) memcpy(s->req, request, request_len);
    s->req_len = request_len;
    s->resp_out = (unsigned char *)response;
    s->resp_cap = response_cap;
    __atomic_store_n(&s->phase, 1, __ATOMIC_RELEASE);
    if (pthread_create(&s->thread, NULL, qs_grpc_worker, s) != 0) {
        __atomic_store_n(&s->phase, 0, __ATOMIC_RELEASE);
        return QEAF_GRPC_ERR_GENERIC;
    }
    s->thread_started = 1;
    return slot + 1;
}

static int QEAF_APP_CALL api_grpc_poll(int handle)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_GRPC_ERR_PERM;
    qeaf_grpc_slot_t *s = qs_grpc_slot(handle);
    if (s == NULL) return QEAF_GRPC_ERR_ARG;
    int phase = __atomic_load_n(&s->phase, __ATOMIC_ACQUIRE);
    if (phase == 2) return (int)s->resp_len;
    if (phase == 3) return s->error;
    return QEAF_GRPC_ERR_AGAIN;
}

static int QEAF_APP_CALL api_grpc_status(int handle)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_GRPC_ERR_PERM;
    qeaf_grpc_slot_t *s = qs_grpc_slot(handle);
    if (s == NULL) return QEAF_GRPC_ERR_ARG;
    int phase = __atomic_load_n(&s->phase, __ATOMIC_ACQUIRE);
    if (phase == 3) return s->error;
    if (phase != 2) return QEAF_GRPC_ERR_STATE;
    return s->grpc_status;
}

static int QEAF_APP_CALL api_grpc_message(int handle, char *out, size_t cap)
{
    if (!(g_granted & QEAF_PERM_NET_INTERNET)) return QEAF_GRPC_ERR_PERM;
    if (out == NULL || cap == 0) return QEAF_GRPC_ERR_ARG;
    qeaf_grpc_slot_t *s = qs_grpc_slot(handle);
    if (s == NULL) return QEAF_GRPC_ERR_ARG;
    if (__atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) != 2) return QEAF_GRPC_ERR_STATE;
    size_t n = strlen(s->message);
    if (n + 1 > cap) n = cap - 1;
    memcpy(out, s->message, n);
    out[n] = 0;
    return (int)n;
}

static int QEAF_APP_CALL api_grpc_close(int handle)
{
    qeaf_grpc_slot_t *s = qs_grpc_slot(handle);
    if (s == NULL) return QEAF_GRPC_ERR_ARG;
    if (s->thread_started) {
        pthread_join(s->thread, NULL);
        s->thread_started = 0;
    }
    memset(s, 0, sizeof(*s));
    return 0;
}

/* Releases every v13 handle; joins worker threads so nothing writes into a
 * module after it is unloaded. Called from qeaf_host_init()/reset paths. */
static void qs_web_grpc_reset(void)
{
    for (int i = 0; i < (int)QEAF_HTTP_SERVICE_MAX; i++) {
        qeaf_web_slot_t *s = &g_qs_web[i];
        if (__atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) != 0 && s->thread_started) {
            pthread_join(s->thread, NULL);
            s->thread_started = 0;
        }
        memset(s, 0, sizeof(*s));
    }
    for (int i = 0; i < (int)QEAF_GRPC_MAX_CALLS; i++) {
        qeaf_grpc_slot_t *s = &g_qs_grpc[i];
        if (__atomic_load_n(&s->phase, __ATOMIC_ACQUIRE) != 0 && s->thread_started) {
            pthread_join(s->thread, NULL);
            s->thread_started = 0;
        }
        memset(s, 0, sizeof(*s));
    }
}
