/* NovaLinux media session client implementation (see nova-media.h). */
#define _GNU_SOURCE
#include "nova-media.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define LINE_MAX 1024

struct nv_media {
	int fd;
	int dead;
	char app[48];
	char in[LINE_MAX];
	int inlen;
};

static int send_all(int fd, const char *buf, int len)
{
	int off = 0;
	while (off < len) {
		int n = (int)write(fd, buf + off, len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		off += n;
	}
	return 0;
}

static int send_line(int fd, const char *line)
{
	char buf[LINE_MAX];
	int n = snprintf(buf, sizeof(buf), "%s\n", line);
	if (n < 2 || n >= (int)sizeof(buf))
		return -1;
	return send_all(fd, buf, n);
}

static int read_line(int fd, char *out, int len, int timeout_ms)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	int off = 0;
	while (off < len - 1) {
		if (poll(&p, 1, off ? 50 : timeout_ms) <= 0)
			break;
		char c;
		int n = (int)read(fd, &c, 1);
		if (n <= 0)
			break;
		if (c == '\n')
			break;
		out[off++] = c;
	}
	out[off] = 0;
	return off;
}

static int connect_daemon(void)
{
	struct sockaddr_un sa;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", NV_MEDIA_SOCKET);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

struct nv_media *nv_media_open(const char *app)
{
	char line[LINE_MAX], reply[LINE_MAX];
	int fd = connect_daemon();
	if (fd < 0)
		return NULL;
	snprintf(line, sizeof(line), "HELLO PRODUCER %s", app ? app : "app");
	if (send_line(fd, line) < 0 || read_line(fd, reply, sizeof(reply), 400) <= 0 ||
	    strncmp(reply, "OK", 2)) {
		close(fd);
		return NULL;
	}
	struct nv_media *m = calloc(1, sizeof(*m));
	if (!m) {
		close(fd);
		return NULL;
	}
	m->fd = fd;
	snprintf(m->app, sizeof(m->app), "%s", app ? app : "app");
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	return m;
}

static int send_field(struct nv_media *m, const char *fmt, const char *value)
{
	char line[LINE_MAX];
	if (!m || m->dead)
		return -1;
	int n = snprintf(line, sizeof(line), fmt, value ? value : "");
	if (n < 0 || n >= (int)sizeof(line))
		return -1;
	if (send_line(m->fd, line) < 0) {
		m->dead = 1;
		return -1;
	}
	return 0;
}

int nv_media_meta(struct nv_media *m, const char *key, const char *value)
{
	char fmt[32];
	snprintf(fmt, sizeof(fmt), "META %s %%s", key);
	return send_field(m, fmt, value);
}

int nv_media_num(struct nv_media *m, const char *key, long value)
{
	char line[96], text[32];
	if (!m || m->dead)
		return -1;
	snprintf(text, sizeof(text), "%ld", value);
	if (!strcmp(key, "pos"))
		snprintf(line, sizeof(line), "POS %s 0", text);
	else
		snprintf(line, sizeof(line), "META %s %s", key, text);
	if (send_line(m->fd, line) < 0) {
		m->dead = 1;
		return -1;
	}
	return 0;
}

int nv_media_state(struct nv_media *m, int playing, long pos_ms, long utc)
{
	char line[96];
	if (!m || m->dead)
		return -1;
	snprintf(line, sizeof(line), "POS %ld %ld", pos_ms, utc);
	if (send_line(m->fd, line) < 0) {
		m->dead = 1;
		return -1;
	}
	snprintf(line, sizeof(line), "STATE %s", playing > 0 ? "play" :
		 playing == 0 ? "pause" : "stop");
	if (send_line(m->fd, line) < 0) {
		m->dead = 1;
		return -1;
	}
	return 0;
}

int nv_media_actions(struct nv_media *m, unsigned actions)
{
	char line[96], csv[64] = "";
	const struct { unsigned bit; const char *name; } map[] = {
		{ NV_MEDIA_ACT_PLAY, "play" }, { NV_MEDIA_ACT_PAUSE, "pause" },
		{ NV_MEDIA_ACT_NEXT, "next" }, { NV_MEDIA_ACT_PREV, "prev" },
		{ NV_MEDIA_ACT_SEEK, "seek" }, { NV_MEDIA_ACT_CUSTOM, "custom" },
	};
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		if (!(actions & map[i].bit))
			continue;
		if (csv[0])
			strncat(csv, ",", sizeof(csv) - strlen(csv) - 1);
		strncat(csv, map[i].name, sizeof(csv) - strlen(csv) - 1);
	}
	if (!m || m->dead)
		return -1;
	snprintf(line, sizeof(line), "ACTIONS %s", csv);
	if (send_line(m->fd, line) < 0) {
		m->dead = 1;
		return -1;
	}
	return 0;
}

int nv_media_custom(struct nv_media *m, const char *id, const char *label)
{
	char line[LINE_MAX];
	if (!m || m->dead)
		return -1;
	snprintf(line, sizeof(line), "CUSTOM %s %s", id, label ? label : "");
	if (send_line(m->fd, line) < 0) {
		m->dead = 1;
		return -1;
	}
	return 0;
}

int nv_media_poll(struct nv_media *m, char *out, int len)
{
	if (!m || m->dead || len < 2)
		return -1;
	for (;;) {
		char *nl = memchr(m->in, '\n', m->inlen);
		if (nl) {
			int line_len = (int)(nl - m->in);
			int rest = m->inlen - line_len - 1;
			m->in[line_len] = 0;
			int is_cmd = !strncmp(m->in, "CMD ", 4);
			if (is_cmd && line_len > 4) {
				snprintf(out, len, "%s", m->in + 4);
				memmove(m->in, nl + 1, rest);
				m->inlen = rest;
				return 1;
			}
			memmove(m->in, nl + 1, rest);
			m->inlen = rest;
			continue;
		}
		if (m->inlen >= (int)sizeof(m->in) - 1) {
			m->inlen = 0;
			return 0;
		}
		int n = (int)read(m->fd, m->in + m->inlen, sizeof(m->in) - m->inlen - 1);
		if (n > 0) {
			m->inlen += n;
			m->in[m->inlen] = 0;
			continue;
		}
		if (n == 0) {
			m->dead = 1;
			return -1;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			return 0;
		m->dead = 1;
		return -1;
	}
}

void nv_media_close(struct nv_media *m)
{
	if (!m)
		return;
	if (!m->dead)
		send_line(m->fd, "CLOSE");
	close(m->fd);
	free(m);
}

static int controller_cmd(const char *request, char *reply, int len)
{
	int fd = connect_daemon();
	if (fd < 0)
		return -1;
	if (send_line(fd, "HELLO CONTROLLER") < 0 ||
	    read_line(fd, reply, len, 400) <= 0 || strncmp(reply, "OK", 2)) {
		close(fd);
		return -1;
	}
	if (send_line(fd, request) < 0) {
		close(fd);
		return -1;
	}
	int n = read_line(fd, reply, len, 600);
	close(fd);
	return n > 0 ? 0 : -1;
}

int nv_media_send_cmd(const char *session, const char *cmd)
{
	char req[LINE_MAX], reply[LINE_MAX];
	if (!cmd || !cmd[0])
		return -1;
	snprintf(req, sizeof(req), "CMD %s %s", session && session[0] ? session : "active", cmd);
	if (controller_cmd(req, reply, sizeof(reply)) < 0)
		return -1;
	return strncmp(reply, "OK", 2) ? -1 : 0;
}

int nv_media_get_snapshot(char *out, int len)
{
	char reply[LINE_MAX];
	if (!out || len < 2)
		return -1;
	if (controller_cmd("GET", reply, sizeof(reply)) < 0)
		return -1;
	snprintf(out, len, "%s", reply);
	return 0;
}

int nv_media_list(char *out, int len)
{
	int fd = connect_daemon();
	char reply[LINE_MAX];
	int used = 0;
	if (fd < 0 || !out || len < 2)
		return -1;
	out[0] = 0;
	if (send_line(fd, "HELLO CONTROLLER") < 0 ||
	    read_line(fd, reply, sizeof(reply), 400) <= 0 ||
	    strncmp(reply, "OK", 2) || send_line(fd, "LIST") < 0) {
		close(fd);
		return -1;
	}
	for (int i = 0; i < 12 && used < len - 1; i++) {
		if (read_line(fd, reply, sizeof(reply), 600) <= 0)
			break;
		if (!strcmp(reply, "END"))
			break;
		used += snprintf(out + used, len - used, "%s\n", reply);
	}
	close(fd);
	return 0;
}
