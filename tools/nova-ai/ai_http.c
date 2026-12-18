/* ai_http.c - see ai_http.h */
#include "ai_http.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "ai_json.h"

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int ah_parse_url(const char *url, struct ah_url *u)
{
	memset(u, 0, sizeof(*u));
	if (!url || !*url)
		return -1;
	const char *p = url;
	if (!strncmp(p, "http://", 7))
		p += 7;
	else if (!strncmp(p, "https://", 8))
		return -1;
	const char *slash = strchr(p, '/');
	size_t hl = slash ? (size_t)(slash - p) : strlen(p);
	if (hl == 0 || hl >= sizeof(u->host))
		return -1;
	const char *colon = memchr(p, ':', hl);
	u->port = 80;
	if (colon) {
		size_t n = (size_t)(colon - p);
		if (n >= sizeof(u->host))
			return -1;
		memcpy(u->host, p, n);
		u->host[n] = 0;
		u->port = atoi(colon + 1);
		if (u->port <= 0 || u->port > 65535)
			return -1;
	} else {
		memcpy(u->host, p, hl);
		u->host[hl] = 0;
	}
	if (slash)
		snprintf(u->path, sizeof(u->path), "%s", slash);
	else
		snprintf(u->path, sizeof(u->path), "/");
	return 0;
}

int ah_connect(const char *host, int port, int timeout_ms)
{
	struct addrinfo hints, *res = NULL, *ai;
	char ps[16];
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	snprintf(ps, sizeof(ps), "%d", port);
	if (getaddrinfo(host, ps, &hints, &res) != 0)
		return -1;
	int fd = -1;
	for (ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0)
			continue;
		int fl = fcntl(fd, F_GETFL, 0);
		fcntl(fd, F_SETFL, fl | O_NONBLOCK);
		int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
		if (rc != 0 && errno == EINPROGRESS) {
			struct pollfd pfd = { fd, POLLOUT, 0 };
			int pr = poll(&pfd, 1, timeout_ms > 0 ? timeout_ms : 3000);
			if (pr > 0) {
				int soerr = 0;
				socklen_t sl = sizeof(soerr);
				getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
				rc = soerr == 0 ? 0 : -1;
			} else {
				rc = -1;
			}
		}
		if (rc == 0) {
			fcntl(fd, F_SETFL, fl);
			break;
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	return fd;
}

void ah_close(int fd)
{
	if (fd >= 0)
		close(fd);
}

static int send_all(int fd, const char *data, size_t len)
{
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				struct pollfd pfd = { fd, POLLOUT, 0 };
				if (poll(&pfd, 1, 5000) <= 0)
					return -1;
				continue;
			}
			return -1;
		}
		off += (size_t)n;
	}
	return 0;
}

/* ---------- reader ---------- */

static int rd_fill(struct ah_reader *r)
{
	for (;;) {
		if (r->abort_cb && r->abort_cb(r->abort_ud)) {
			r->err = 1;
			r->eof = 1;
			return -1;
		}
		struct pollfd pfd = { r->fd, POLLIN, 0 };
		int pr = poll(&pfd, 1, 200);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			r->err = 1;
			r->eof = 1;
			return -1;
		}
		if (pr == 0) {
			if (r->timeout_ms > 0 &&
			    now_ms() - r->start_ms > r->timeout_ms) {
				r->err = 1;
				r->eof = 1;
				return -1;
			}
			continue;
		}
		ssize_t n = recv(r->fd, r->buf, sizeof(r->buf), 0);
		if (n == 0) {
			r->eof = 1;
			return -1;
		}
		if (n < 0) {
			if (errno == EINTR)
				continue;
			r->err = 1;
			r->eof = 1;
			return -1;
		}
		r->bpos = 0;
		r->blen = (int)n;
		r->start_ms = now_ms();
		return 0;
	}
}

static int raw_getc(struct ah_reader *r)
{
	if (r->bpos >= r->blen) {
		if (rd_fill(r) < 0)
			return -1;
	}
	return (unsigned char)r->buf[r->bpos++];
}

/* Raw line (no chunk decoding): reads until \n; strips \r. -1 at EOF with
 * no bytes. */
static int raw_line(struct ah_reader *r, char *out, int cap)
{
	int n = 0;
	int c;
	while ((c = raw_getc(r)) >= 0) {
		if (c == '\n') {
			if (n > 0 && out[n - 1] == '\r')
				n--;
			if (cap > 0)
				out[n < cap ? n : cap - 1] = 0;
			return n;
		}
		if (n + 1 < cap)
			out[n++] = (char)c;
	}
	if (n > 0) {
		if (n > 0 && out[n - 1] == '\r')
			n--;
		if (cap > 0)
			out[n < cap ? n : cap - 1] = 0;
		return n;
	}
	return -1;
}

static int chunk_next(struct ah_reader *r)
{
	char line[128];
	for (;;) {
		if (r->chunk_state == 3)
			return -1;
		if (r->chunk_state == 0) {
			if (raw_line(r, line, sizeof(line)) < 0)
				return -1;
			char *p = line;
			while (*p == ' ' || *p == '\t')
				p++;
			char *end = NULL;
			long sz = strtol(p, &end, 16);
			if (end == p || sz < 0) {
				/* garbage or empty line: stop */
				r->chunk_state = 3;
				return -1;
			}
			if (sz == 0) {
				/* trailers until empty line */
				while (raw_line(r, line, sizeof(line)) > 0)
					;
				r->chunk_state = 3;
				return -1;
			}
			r->chunk_rem = sz;
			r->chunk_state = 1;
		}
		if (r->chunk_state == 1) {
			if (r->chunk_rem <= 0) {
				r->chunk_state = 2;
				continue;
			}
			int c = raw_getc(r);
			if (c < 0)
				return -1;
			r->chunk_rem--;
			return c;
		}
		if (r->chunk_state == 2) {
			raw_getc(r);
			raw_getc(r);
			r->chunk_state = 0;
		}
	}
}

int ah_reader_getc(struct ah_reader *r)
{
	if (r->eof && r->bpos >= r->blen && !r->chunked)
		return -1;
	if (r->chunked)
		return chunk_next(r);
	return raw_getc(r);
}

int ah_reader_read(struct ah_reader *r, char *out, int max)
{
	int n = 0;
	while (n < max) {
		int c = ah_reader_getc(r);
		if (c < 0)
			break;
		out[n++] = (char)c;
	}
	return n;
}

int ah_read_line(struct ah_reader *r, char *line, int cap)
{
	int n = 0;
	int c;
	while ((c = ah_reader_getc(r)) >= 0) {
		if (c == '\n') {
			if (n > 0 && line[n - 1] == '\r')
				n--;
			if (cap > 0)
				line[n < cap ? n : cap - 1] = 0;
			return n;
		}
		if (n + 1 < cap)
			line[n++] = (char)c;
	}
	if (n > 0) {
		if (n > 0 && line[n - 1] == '\r')
			n--;
		if (cap > 0)
			line[n < cap ? n : cap - 1] = 0;
		return n;
	}
	return -1;
}

/* ---------- requests ---------- */

static int open_request(const char *url, const char *method,
			const char *headers, const char *body, size_t blen,
			struct ah_reader *r, int *status_out)
{
	struct ah_url u;
	if (ah_parse_url(url, &u) != 0)
		return -1;
	r->fd = -1;
	r->chunk_rem = 0;
	r->start_ms = now_ms();
	struct aj_buf req;
	aj_b_init(&req);
	aj_b_printf(&req, "%s %s HTTP/1.1\r\nHost: %s:%d\r\n",
		    method, u.path, u.host, u.port);
	if (headers && *headers)
		aj_b_puts(&req, headers);
	if (body) {
		aj_b_printf(&req, "Content-Length: %lu\r\n", (unsigned long)blen);
		if (!headers || !strstr(headers, "Content-Type"))
			aj_b_puts(&req, "Content-Type: application/json\r\n");
	}
	aj_b_puts(&req, "Connection: close\r\n\r\n");
	if (body && blen)
		aj_b_putn(&req, body, blen);
	int fd = ah_connect(u.host, u.port, 5000);
	if (fd < 0) {
		aj_b_free(&req);
		return -1;
	}
	if (send_all(fd, req.s, req.len) != 0) {
		aj_b_free(&req);
		close(fd);
		return -1;
	}
	aj_b_free(&req);
	r->fd = fd;
	r->start_ms = now_ms();
	char line[1024];
	if (raw_line(r, line, sizeof(line)) < 0) {
		close(fd);
		r->fd = -1;
		return -1;
	}
	int status = 0;
	if (sscanf(line, "HTTP/%*d.%*d %d", &status) != 1 || status < 100) {
		close(fd);
		r->fd = -1;
		return -1;
	}
	/* headers */
	while (raw_line(r, line, sizeof(line)) > 0) {
		if (!strncasecmp(line, "Transfer-Encoding:", 18) &&
		    strstr(line, "chunked"))
			r->chunked = 1;
		else if (!strncasecmp(line, "Content-Length:", 15))
			/* keep reading until close; chunked flag decides */
			;
	}
	if (status_out)
		*status_out = status;
	return 0;
}

int ah_request(const char *url, const char *method, const char *headers,
	       const char *body, size_t blen, struct ah_resp *resp,
	       int timeout_ms)
{
	memset(resp, 0, sizeof(*resp));
	struct ah_reader r;
	memset(&r, 0, sizeof(r));
	r.timeout_ms = timeout_ms;
	int status = 0;
	if (open_request(url, method, headers, body, blen, &r, &status) != 0)
		return -1;
	resp->status = status;
	struct aj_buf b;
	aj_b_init(&b);
	char tmp[2048];
	int n;
	while ((n = ah_reader_read(&r, tmp, sizeof(tmp))) > 0)
		aj_b_putn(&b, tmp, (size_t)n);
	close(r.fd);
	resp->body = b.s ? b.s : strdup("");
	resp->len = b.len;
	return 0;
}

void ah_resp_free(struct ah_resp *r)
{
	free(r->body);
	r->body = NULL;
	r->len = 0;
}

int ah_get(const char *url, struct ah_resp *resp, int timeout_ms)
{
	return ah_request(url, "GET", NULL, NULL, 0, resp, timeout_ms);
}

int ah_post_stream_cb(const char *url, const char *body, size_t blen,
		      struct ah_stream *st, int timeout_ms,
		      int (*abort_cb)(void *), void *abort_ud)
{
	memset(st, 0, sizeof(*st));
	st->fd = -1;
	st->r.timeout_ms = timeout_ms;
	st->r.abort_cb = abort_cb;
	st->r.abort_ud = abort_ud;
	int status = 0;
	if (open_request(url, "POST", NULL, body, blen, &st->r, &status) != 0)
		return -1;
	st->fd = st->r.fd;
	st->status = status;
	return 0;
}

int ah_post_stream(const char *url, const char *body, size_t blen,
		   struct ah_stream *st, int timeout_ms)
{
	return ah_post_stream_cb(url, body, blen, st, timeout_ms, NULL, NULL);
}

int ah_stream_line(struct ah_stream *st, char *line, int cap)
{
	return ah_read_line(&st->r, line, cap);
}

void ah_stream_close(struct ah_stream *st)
{
	if (st->r.fd >= 0)
		close(st->r.fd);
	st->r.fd = -1;
	st->fd = -1;
}

int ah_listen_tcp(const char *host, int port)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	int on = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((unsigned short)port);
	if (!host || !*host || !strcmp(host, "0.0.0.0"))
		sa.sin_addr.s_addr = htonl(INADDR_ANY);
	else if (!strcmp(host, "localhost"))
		sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	else if (inet_pton(AF_INET, host, &sa.sin_addr) != 1) {
		close(fd);
		return -1;
	}
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		close(fd);
		return -1;
	}
	if (listen(fd, 8) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}
