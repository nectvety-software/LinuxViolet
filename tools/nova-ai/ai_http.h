/* ai_http.h - minimal HTTP/1.1 client + SSE/chunked reader for Nova AI.
 *
 * Only what the app needs: a request with a body, a response body, and a
 * line-oriented decoded body stream for server-sent events (so tokens can
 * be rendered while the model is still writing).  No TLS; the endpoint is
 * localhost or the LAN relay (tools/ai_relay.py).
 */
#ifndef AI_HTTP_H
#define AI_HTTP_H

#include <stddef.h>

struct ah_url {
	char host[80];
	int port;
	char path[512];
};

/* Accepts "host:port", "host", "http://host:port/path". Returns 0 ok. */
int ah_parse_url(const char *url, struct ah_url *u);

/* Connect with timeout. Returns fd or -1. The socket is left blocking;
 * readers poll with their own timeouts. */
int ah_connect(const char *host, int port, int timeout_ms);
void ah_close(int fd);

/* Buffered, optionally chunk-decoded response body reader. */
struct ah_reader {
	int fd;
	int chunked;
	int eof, err;
	long chunk_rem;
	int chunk_state;        /* 0 size line, 1 data, 2 CRLF, 3 done */
	char buf[2048];
	int bpos, blen;
	int timeout_ms;         /* 0 = wait forever between bytes */
	long long start_ms;
	int (*abort_cb)(void *ud);
	void *abort_ud;
};

int ah_reader_getc(struct ah_reader *r);
/* Read up to max decoded bytes; returns bytes (>0), 0 on EOF/err. */
int ah_reader_read(struct ah_reader *r, char *out, int max);
/* Read one line without the trailing \n / \r. Returns length, or -1 when
 * EOF/error happened before any byte. */
int ah_read_line(struct ah_reader *r, char *line, int cap);

struct ah_resp {
	int status;
	char *body;
	size_t len;
};

/* One-shot request; resp->body is malloc'd (NUL terminated) when status
 * is set. Returns 0 when an HTTP response was read (any status). */
int ah_request(const char *url, const char *method, const char *headers,
	       const char *body, size_t blen, struct ah_resp *resp,
	       int timeout_ms);
void ah_resp_free(struct ah_resp *r);
int ah_get(const char *url, struct ah_resp *resp, int timeout_ms);

/* POST and keep the body open as a stream. */
struct ah_stream {
	struct ah_reader r;
	int fd;
	int status;
};
int ah_post_stream(const char *url, const char *body, size_t blen,
		   struct ah_stream *st, int timeout_ms);
/* Same, with a cancel callback polled every 200 ms (also while waiting
 * for the response headers). Returns non-zero from abort_cb to stop. */
int ah_post_stream_cb(const char *url, const char *body, size_t blen,
		      struct ah_stream *st, int timeout_ms,
		      int (*abort_cb)(void *), void *abort_ud);
int ah_stream_line(struct ah_stream *st, char *line, int cap);
void ah_stream_close(struct ah_stream *st);

/* TCP server helper for nova-mcp --listen. */
int ah_listen_tcp(const char *host, int port);

#endif
