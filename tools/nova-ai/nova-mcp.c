/* nova-mcp - MCP (Model Context Protocol) server for Nova AI / NovaLinux.
 *
 * Exposes the OS + device tool table in ai_tools.c to any MCP client as
 * JSON-RPC 2.0: initialize, ping, tools/list, tools/call, resources/list,
 * resources/read, prompts/list.
 *
 * Transports (message framing is auto-detected per message):
 *   --stdio                 newline-delimited JSON on stdin/stdout
 *   --listen [[host:]port]  TCP, default 127.0.0.1:7331 (one child per client)
 *                           accepts Streamable HTTP POST (application/json)
 *                           and raw newline-delimited JSON-RPC
 *   --daemon                with --listen: detach and log to /dev/null
 * Debug helpers:
 *   --list-tools            print the MCP tools array and exit
 *   --call NAME [ARGS_JSON] run one tool and print its text result
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "ai_http.h"
#include "ai_json.h"
#include "ai_mcp.h"
#include "ai_tools.h"

struct mconn {
	int fd;
	int sock;
	char buf[4096];
	int pos, len;
};

static int mc_getc(struct mconn *c, int timeout_ms)
{
	for (;;) {
		if (c->pos < c->len)
			return (unsigned char)c->buf[c->pos++];
		if (timeout_ms > 0) {
			struct pollfd pf = { c->fd, POLLIN, 0 };
			int pr = poll(&pf, 1, timeout_ms);
			if (pr == 0)
				return -2;
			if (pr < 0) {
				if (errno == EINTR)
					continue;
				return -1;
			}
		}
		ssize_t n = c->sock ? recv(c->fd, c->buf, sizeof(c->buf), 0)
				    : read(c->fd, c->buf, sizeof(c->buf));
		if (n == 0)
			return -1;
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		c->pos = 0;
		c->len = (int)n;
	}
}

/* returns line length, -1 EOF, -2 timeout */
static int mc_line(struct mconn *c, char *out, int cap, int timeout_ms)
{
	int n = 0;
	int ch;
	while ((ch = mc_getc(c, timeout_ms)) >= 0) {
		if (ch == '\n') {
			if (n > 0 && out[n - 1] == '\r')
				n--;
			if (cap > 0)
				out[n < cap ? n : cap - 1] = 0;
			return n;
		}
		if (n + 1 < cap)
			out[n++] = (char)ch;
	}
	if (ch == -2)
		return n > 0 ? n : -2;
	if (n > 0) {
		if (n > 0 && out[n - 1] == '\r')
			n--;
		if (cap > 0)
			out[n < cap ? n : cap - 1] = 0;
		return n;
	}
	return -1;
}

/* Read one JSON-RPC message: either a bare JSON line or a
 * "Content-Length: N" framed body (MCP SDK framing). 0 = ok, -1 EOF. */
static int read_message(struct mconn *c, struct aj_buf *msg, int timeout_ms)
{
	char line[1024];
	for (;;) {
		int n = mc_line(c, line, sizeof(line), timeout_ms);
		if (n < 0)
			return -1;
		if (n == 0)
			continue;
		if (!strncasecmp(line, "Content-Length:", 15)) {
			long len = atol(line + 15);
			if (len <= 0 || len > 1024 * 1024)
				return -1;
			for (;;) {
				int m = mc_line(c, line, sizeof(line), timeout_ms);
				if (m <= 0)
					break;
			}
			aj_b_clear(msg);
			for (long i = 0; i < len; i++) {
				int ch = mc_getc(c, timeout_ms);
				if (ch < 0)
					return -1;
				aj_b_putc(msg, (char)ch);
			}
			return 0;
		}
		aj_b_clear(msg);
		aj_b_puts(msg, line);
		return 0;
	}
}

static int write_all(int fd, const char *s, size_t n)
{
	size_t off = 0;
	while (off < n) {
		ssize_t w = send(fd, s + off, n - off, MSG_NOSIGNAL);
		if (w <= 0) {
			if (w < 0 && errno == EINTR)
				continue;
			return -1;
		}
		off += (size_t)w;
	}
	return 0;
}

static int write_all_fd(int fd, int sock, const char *s, size_t n)
{
	if (sock)
		return write_all(fd, s, n);
	size_t off = 0;
	while (off < n) {
		ssize_t w = write(fd, s + off, n - off);
		if (w <= 0) {
			if (w < 0 && errno == EINTR)
				continue;
			return -1;
		}
		off += (size_t)w;
	}
	return 0;
}

/* ---------- stdio / raw JSON-lines transport ---------- */

static void serve_fd(int fd, int sock, const char *pre, int prelen)
{
	struct mconn *c = (struct mconn *)calloc(1, sizeof(*c));
	if (!c)
		return;
	c->fd = fd;
	c->sock = sock;
	if (pre && prelen > 0) {
		int take = prelen < (int)sizeof(c->buf) ? prelen : (int)sizeof(c->buf);
		memcpy(c->buf, pre, (size_t)take);
		c->len = take;
	}
	struct aj_buf msg, out;
	aj_b_init(&msg);
	aj_b_init(&out);
	while (read_message(c, &msg, 0) == 0) {
		if (msg.oom) {
			aj_b_clear(&out);
			aj_b_puts(&out, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":"
					"{\"code\":-32603,\"message\":\"Out of memory\"}}");
		} else if (!mcp_handle(msg.s ? msg.s : "", &out)) {
			continue;
		}
		aj_b_putc(&out, '\n');
		if (write_all_fd(sock ? fd : 1, sock, out.s, out.len) != 0)
			break;
	}
	aj_b_free(&msg);
	aj_b_free(&out);
	free(c);
}

/* ---------- Streamable HTTP transport (POST /mcp) ---------- */

static void http_reply(int fd, int code, const char *reason, const char *ctype,
		       const char *extra, const char *body, size_t blen)
{
	struct aj_buf h;
	aj_b_init(&h);
	aj_b_printf(&h, "HTTP/1.1 %d %s\r\n", code, reason);
	if (ctype)
		aj_b_printf(&h, "Content-Type: %s\r\n", ctype);
	aj_b_printf(&h, "Content-Length: %zu\r\n", blen);
	if (extra)
		aj_b_puts(&h, extra);
	aj_b_puts(&h, "Connection: close\r\n\r\n");
	write_all(fd, h.s, h.len);
	if (body && blen)
		write_all(fd, body, blen);
	aj_b_free(&h);
}

/* Read one HTTP request. Returns body length (>=0) or -1. */
static int http_read_request(int fd, const char *pre, int prelen,
			     char *method, size_t mcap, struct aj_buf *body)
{
	struct aj_buf raw;
	aj_b_init(&raw);
	if (pre && prelen > 0)
		aj_b_putn(&raw, pre, (size_t)prelen);
	char hdr_end = 0;
	size_t scan_from = 0;
	char tmp[2048];
	for (;;) {
		/* locate end of headers */
		char *h = raw.s;
		size_t hn = raw.len;
		if (!hdr_end && hn >= 4) {
			for (size_t i = scan_from; i + 1 < hn; i++) {
				if (h[i] == '\n' && h[i + 1] == '\n') {
					hdr_end = (i >= 1 && h[i - 1] == '\r') ? 1 : 2;
					scan_from = i + 2;
					break;
				}
				if (i + 3 < hn && h[i] == '\r' && h[i + 1] == '\n' &&
				    h[i + 2] == '\r' && h[i + 3] == '\n') {
					hdr_end = 1;
					scan_from = i + 4;
					break;
				}
			}
		}
		if (hdr_end) {
			size_t hlen = scan_from;
			long clen = 0;
			int bad = 0;
			/* method */
			size_t ml = 0;
			while (ml < hlen && h[ml] != ' ' && h[ml] != '\r' &&
			       h[ml] != '\n' && ml + 1 < mcap) {
				method[ml] = h[ml];
				ml++;
			}
			method[ml] = 0;
			/* headers */
			size_t p = ml;
			while (p < hlen) {
				size_t e = p;
				while (e < hlen && h[e] != '\n')
					e++;
				size_t le = e;
				if (le > p && h[le - 1] == '\r')
					le--;
				if (le > p && !strncasecmp(h + p, "Content-Length:", 15)) {
					const char *v = h + p + 15;
					while (v < h + le && (*v == ' ' || *v == '\t'))
						v++;
					clen = atol(v);
					if (clen < 0 || clen > 1024 * 1024)
						bad = 1;
				}
				p = e + 1;
			}
			if (bad) {
				aj_b_free(&raw);
				return -1;
			}
			while (raw.len < hlen + (size_t)clen) {
				struct pollfd pf = { fd, POLLIN, 0 };
				int pr = poll(&pf, 1, 5000);
				if (pr <= 0)
					break;
				ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
				if (n <= 0) {
					if (n < 0 && errno == EINTR)
						continue;
					break;
				}
				aj_b_putn(&raw, tmp, (size_t)n);
			}
			aj_b_clear(body);
			if (clen > 0 && raw.len > hlen) {
				size_t have = raw.len - hlen;
				if (have > (size_t)clen)
					have = (size_t)clen;
				aj_b_putn(body, h + hlen, have);
			}
			aj_b_free(&raw);
			return (int)body->len;
		}
		struct pollfd pf = { fd, POLLIN, 0 };
		int pr = poll(&pf, 1, 5000);
		if (pr <= 0)
			break;
		ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			break;
		}
		aj_b_putn(&raw, tmp, (size_t)n);
		if (raw.len > 64 * 1024)
			break;
	}
	aj_b_free(&raw);
	return -1;
}

static void serve_http(int fd, const char *pre, int prelen)
{
	char method[16] = "";
	struct aj_buf body, out;
	aj_b_init(&body);
	aj_b_init(&out);
	if (http_read_request(fd, pre, prelen, method, sizeof(method), &body) < 0) {
		static const char perr[] = "{\"jsonrpc\":\"2.0\",\"id\":null,"
			"\"error\":{\"code\":-32700,\"message\":\"Parse error\"}}";
		http_reply(fd, 400, "Bad Request", "application/json", NULL,
			   perr, sizeof(perr) - 1);
		aj_b_free(&body);
		aj_b_free(&out);
		return;
	}
	if (!strcmp(method, "POST")) {
		if (!mcp_handle(body.s ? body.s : "", &out)) {
			/* notification / response-only message */
			http_reply(fd, 202, "Accepted", NULL, NULL, NULL, 0);
		} else {
			if (out.s && out.len) {
				aj_b_puts(&out, "\n");
			}
			http_reply(fd, 200, "OK", "application/json", NULL,
				   out.s ? out.s : "", out.s ? out.len : 0);
		}
	} else if (!strcmp(method, "DELETE")) {
		http_reply(fd, 200, "OK", NULL, NULL, NULL, 0);
	} else if (!strcmp(method, "OPTIONS")) {
		http_reply(fd, 204, "No Content", NULL,
			   "Allow: POST, DELETE, OPTIONS\r\n", NULL, 0);
	} else if (!strcmp(method, "GET")) {
		http_reply(fd, 405, "Method Not Allowed", "application/json",
			   "Allow: POST, DELETE, OPTIONS\r\n",
			   "{\"error\":\"GET stream not offered; use POST\"}\n", 44);
	} else {
		http_reply(fd, 405, "Method Not Allowed", NULL,
			   "Allow: POST, DELETE, OPTIONS\r\n", NULL, 0);
	}
	aj_b_free(&body);
	aj_b_free(&out);
}

/* One accepted connection: peek the first bytes to choose HTTP or raw
 * JSON-lines framing. */
static void serve_conn(int fd)
{
	char pre[2048];
	int n = 0;
	struct pollfd pf = { fd, POLLIN, 0 };
	int pr = poll(&pf, 1, 300);
	if (pr > 0) {
		ssize_t r = recv(fd, pre, sizeof(pre), 0);
		if (r > 0)
			n = (int)r;
	}
	if (n >= 4 && (!strncmp(pre, "POST", 4) || !strncmp(pre, "GET ", 4) ||
		       !strncmp(pre, "OPTI", 4) || !strncmp(pre, "DELE", 4) ||
		       !strncmp(pre, "HEAD", 4) || !strncmp(pre, "PUT ", 4)))
		serve_http(fd, n > 0 ? pre : NULL, n);
	else
		serve_fd(fd, 1, n > 0 ? pre : NULL, n);
}

static void usage(void)
{
	fprintf(stderr,
		"nova-mcp " MCP_SERVER_VERSION " - MCP server for Nova AI (JSON-RPC 2.0)\n"
		"usage: nova-mcp [--stdio] [--listen [[host:]port]] [--daemon]\n"
		"                [--list-tools] [--call NAME [ARGS_JSON]]\n"
		"default listen endpoint: 127.0.0.1:%d\n", MCP_DEFAULT_PORT);
}

int main(int argc, char **argv)
{
	int do_listen = 0, do_daemon = 0, do_list_tools = 0;
	const char *listen_arg = NULL;
	const char *call_name = NULL, *call_args = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--stdio")) {
			do_listen = 0;
		} else if (!strcmp(argv[i], "--listen")) {
			do_listen = 1;
			if (i + 1 < argc && argv[i + 1][0] != '-')
				listen_arg = argv[++i];
		} else if (!strcmp(argv[i], "--daemon")) {
			do_daemon = 1;
		} else if (!strcmp(argv[i], "--list-tools")) {
			do_list_tools = 1;
		} else if (!strcmp(argv[i], "--call") && i + 1 < argc) {
			call_name = argv[++i];
			if (i + 1 < argc && argv[i + 1][0] != '-')
				call_args = argv[++i];
		} else if (!strcmp(argv[i], "--version")) {
			printf("nova-mcp %s (MCP %s)\n", MCP_SERVER_VERSION,
			       MCP_PROTOCOL_VERSION);
			return 0;
		} else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
			usage();
			return 0;
		} else {
			usage();
			return 2;
		}
	}

	if (do_list_tools) {
		struct aj_buf b;
		aj_b_init(&b);
		ai_tools_mcp_list(&b);
		printf("%s\n", b.s ? b.s : "[]");
		aj_b_free(&b);
		return 0;
	}
	if (call_name) {
		struct aj_buf b;
		aj_b_init(&b);
		int rc = ai_tool_call(call_name, call_args ? call_args : "{}", &b);
		printf("%s\n", b.s ? b.s : "");
		aj_b_free(&b);
		return rc == 0 ? 0 : 1;
	}

	if (do_listen) {
		char host[80] = "127.0.0.1";
		int port = MCP_DEFAULT_PORT;
		if (listen_arg && listen_arg[0]) {
			const char *colon = strchr(listen_arg, ':');
			if (colon) {
				size_t hl = (size_t)(colon - listen_arg);
				if (hl == 0) {
					snprintf(host, sizeof(host), "127.0.0.1");
				} else if (hl < sizeof(host)) {
					memcpy(host, listen_arg, hl);
					host[hl] = 0;
				}
				port = atoi(colon + 1);
			} else {
				port = atoi(listen_arg);
			}
			if (port <= 0 || port > 65535)
				port = MCP_DEFAULT_PORT;
		}
		if (!strcmp(host, "localhost"))
			snprintf(host, sizeof(host), "127.0.0.1");
		if (do_daemon) {
			pid_t p = fork();
			if (p < 0)
				return 1;
			if (p > 0)
				return 0;
			setsid();
			p = fork();
			if (p > 0)
				_exit(0);
			if (p < 0)
				_exit(1);
			int dn = open("/dev/null", O_RDWR);
			if (dn >= 0) {
				dup2(dn, 0);
				dup2(dn, 1);
				dup2(dn, 2);
				if (dn > 2)
					close(dn);
			}
			chdir("/");
		}
		int lfd = ah_listen_tcp(host, port);
		if (lfd < 0) {
			if (errno == EADDRINUSE)
				return 0; /* already serving */
			fprintf(stderr, "nova-mcp: cannot listen on %s:%d: %s\n",
				host, port, strerror(errno));
			return 1;
		}
		signal(SIGCHLD, SIG_IGN);
		signal(SIGPIPE, SIG_IGN);
		for (;;) {
			int cfd = accept(lfd, NULL, NULL);
			if (cfd < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			pid_t p = fork();
			if (p == 0) {
				close(lfd);
				serve_conn(cfd);
				close(cfd);
				_exit(0);
			}
			close(cfd);
		}
		close(lfd);
		return 0;
	}

	/* stdio transport */
	serve_fd(0, 0, NULL, 0);
	return 0;
}
