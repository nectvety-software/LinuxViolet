/* nova-media: system media session daemon for NovaLinux.
 *
 * Producer apps (music/video) open sessions and publish metadata, playback
 * state and supported actions. System UI controllers watch the active session
 * and send commands; the daemon routes each command to the owning app. This
 * keeps every consumer away from another app's player and gives the OS one
 * canonical "now playing" snapshot.
 *
 * Usage: nova-media [--socket PATH] [--state DIR] [--quiet]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_CLIENTS 24
#define MAX_SESSIONS 8
#define MAX_CUSTOM 4
#define LINE_MAX 1024

#define ACT_PLAY   (1u << 0)
#define ACT_PAUSE  (1u << 1)
#define ACT_NEXT   (1u << 2)
#define ACT_PREV   (1u << 3)
#define ACT_SEEK   (1u << 4)
#define ACT_CUSTOM (1u << 5)

struct session {
	int used;
	int id;
	pid_t pid;
	char app[48];
	char title[128];
	char artist[96];
	char album[96];
	char art[256];
	long dur_ms;
	long pos_ms;
	long utc;
	long anchor_ms;
	int playing;            /* 1 play, 0 pause, -1 stop */
	unsigned actions;
	char custom[MAX_CUSTOM][2][48];
	int ncustom;
	unsigned long seq;
	int owner;              /* client index, -1 if detached */
};

struct client {
	int fd;
	int role;               /* 0 unknown, 1 producer, 2 controller */
	int producing;
	int watching;
	int session;            /* session index for producers */
	char in[2048];
	int inlen;
};

static struct session sessions[MAX_SESSIONS];
static struct client clients[MAX_CLIENTS];
static unsigned long seq_next;
static int session_next = 1;
static const char *sock_path = "/run/nova-media.sock";
static const char *state_dir = "/opt/state";
static int quiet;
static volatile sig_atomic_t running = 1;

static long mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void on_signal(int sig)
{
	(void)sig;
	running = 0;
}

static void copy_clean(char *dst, size_t len, const char *src)
{
	size_t o = 0;
	if (!src)
		src = "";
	for (; *src && o + 1 < len; src++) {
		char c = *src;
		dst[o++] = (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
	}
	dst[o] = 0;
}

static long session_pos(const struct session *s, long now)
{
	long p = s->pos_ms;
	if (s->playing == 1)
		p += now - s->anchor_ms;
	if (p < 0)
		p = 0;
	if (s->dur_ms > 0 && p > s->dur_ms)
		p = s->dur_ms;
	return p;
}

static const char *state_name(const struct session *s)
{
	return s->playing == 1 ? "play" : s->playing == 0 ? "pause" : "stop";
}

static void actions_csv(const struct session *s, char *buf, size_t len)
{
	buf[0] = 0;
	const struct { unsigned bit; const char *name; } map[] = {
		{ ACT_PLAY, "play" }, { ACT_PAUSE, "pause" }, { ACT_NEXT, "next" },
		{ ACT_PREV, "prev" }, { ACT_SEEK, "seek" }, { ACT_CUSTOM, "custom" },
	};
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		if (!(s->actions & map[i].bit))
			continue;
		if (buf[0])
			strncat(buf, ",", len - strlen(buf) - 1);
		strncat(buf, map[i].name, len - strlen(buf) - 1);
	}
}

static void custom_csv(const struct session *s, char *buf, size_t len)
{
	buf[0] = 0;
	for (int i = 0; i < s->ncustom; i++) {
		char one[110];
		snprintf(one, sizeof(one), "%s%s:%s", i ? "|" : "",
			 s->custom[i][0], s->custom[i][1]);
		strncat(buf, one, len - strlen(buf) - 1);
	}
}

static int active_index(void)
{
	int best = -1;
	for (int i = 0; i < MAX_SESSIONS; i++) {
		if (!sessions[i].used)
			continue;
		if (best < 0) {
			best = i;
			continue;
		}
		int bp = sessions[best].playing == 1;
		int ip = sessions[i].playing == 1;
		if (ip != bp) {
			if (ip)
				best = i;
		} else if (sessions[i].seq > sessions[best].seq) {
			best = i;
		}
	}
	return best;
}

static void send_str(int fd, const char *text)
{
	if (fd < 0 || !text)
		return;
	int off = 0, len = (int)strlen(text);
	while (off < len) {
		int n = (int)send(fd, text + off, len - off, MSG_NOSIGNAL);
		if (n <= 0) {
			if (errno == EINTR)
				continue;
			return;
		}
		off += n;
	}
}

static void snapshot_line(int ai, char *buf, int len)
{
	if (ai < 0) {
		snprintf(buf, len, "NONE\n");
		return;
	}
	struct session *s = &sessions[ai];
	char actions[64], custom[512];
	actions_csv(s, actions, sizeof(actions));
	custom_csv(s, custom, sizeof(custom));
	long pos = session_pos(s, mono_ms());
	snprintf(buf, len, "SNAP\t%d\t%s\t%s\t%s\t%s\t%s\t%ld\t%ld\t%u\t%s\t%s\t%s\n",
		 s->id, s->app, state_name(s), s->title, s->artist, s->album,
		 pos, s->dur_ms, s->actions, actions, s->art, custom);
}

static void broadcast(void)
{
	int ai = active_index();
	char line[LINE_MAX];
	snapshot_line(ai, line, sizeof(line));
	for (int i = 0; i < MAX_CLIENTS; i++) {
		if (clients[i].fd >= 0 && clients[i].watching)
			send_str(clients[i].fd, line);
	}
}

static int write_snapshot(void)
{
	int ai = active_index();
	char path[256], tmp[260];
	snprintf(path, sizeof(path), "%s/media", state_dir);
	snprintf(tmp, sizeof(tmp), "%s/media.tmp", state_dir);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	if (ai < 0) {
		fprintf(f, "STATE=none\n");
	} else {
		struct session *s = &sessions[ai];
		long pos = session_pos(s, mono_ms());
		fprintf(f, "TITLE=%s\nARTIST=%s\nALBUM=%s\n", s->title, s->artist, s->album);
		fprintf(f, "POS=%ld\nDUR=%ld\n", pos / 1000, s->dur_ms / 1000);
		fprintf(f, "STATE=%s\nAPP=%s\nID=%d\nART=%s\n",
			state_name(s), s->app, s->id, s->art);
	}
	fclose(f);
	rename(tmp, path);
	return 0;
}

static void changed(void)
{
	seq_next++;
	broadcast();
	write_snapshot();
}

static struct session *session_of_client(int ci)
{
	int si = clients[ci].session;
	if (si < 0 || si >= MAX_SESSIONS || !sessions[si].used)
		return NULL;
	return &sessions[si];
}

static void drop_client(int ci, const char *why)
{
	(void)why;
	struct client *c = &clients[ci];
	if (c->fd >= 0)
		close(c->fd);
	c->fd = -1;
	if (c->producing && c->session >= 0 && c->session < MAX_SESSIONS &&
	    sessions[c->session].used) {
		memset(&sessions[c->session], 0, sizeof(sessions[0]));
		changed();
	}
	c->producing = 0;
	c->role = 0;
	c->watching = 0;
	c->session = -1;
	c->inlen = 0;
}

static void reply(int ci, const char *text)
{
	send_str(clients[ci].fd, text);
}

static int parse_actions(const char *csv)
{
	unsigned a = 0;
	char buf[LINE_MAX];
	snprintf(buf, sizeof(buf), "%s", csv ? csv : "");
	for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
		if (!strcmp(tok, "play")) a |= ACT_PLAY;
		else if (!strcmp(tok, "pause")) a |= ACT_PAUSE;
		else if (!strcmp(tok, "next")) a |= ACT_NEXT;
		else if (!strcmp(tok, "prev")) a |= ACT_PREV;
		else if (!strcmp(tok, "seek")) a |= ACT_SEEK;
		else if (!strcmp(tok, "custom")) a |= ACT_CUSTOM;
	}
	return (int)a;
}

static void set_custom(struct session *s, const char *id, const char *label)
{
	if (!id || !id[0] || !strcmp(id, "-")) {
		s->ncustom = 0;
		return;
	}
	for (int i = 0; i < s->ncustom; i++)
		if (!strcmp(s->custom[i][0], id)) {
			copy_clean(s->custom[i][1], sizeof(s->custom[i][1]), label);
			return;
		}
	if (s->ncustom < MAX_CUSTOM) {
		copy_clean(s->custom[s->ncustom][0], sizeof(s->custom[0][0]), id);
		copy_clean(s->custom[s->ncustom][1], sizeof(s->custom[0][1]), label);
		s->ncustom++;
	}
}

static int cmd_allowed(const struct session *s, const char *verb)
{
	if (!strcmp(verb, "next")) return (s->actions & ACT_NEXT) != 0;
	if (!strcmp(verb, "prev")) return (s->actions & ACT_PREV) != 0;
	if (!strcmp(verb, "seek")) return (s->actions & ACT_SEEK) != 0;
	if (!strcmp(verb, "action")) return (s->actions & ACT_CUSTOM) != 0;
	if (!strcmp(verb, "play")) return (s->actions & (ACT_PLAY | ACT_PAUSE)) != 0;
	if (!strcmp(verb, "pause")) return (s->actions & (ACT_PAUSE | ACT_PLAY)) != 0;
	if (!strcmp(verb, "toggle")) return (s->actions & (ACT_PLAY | ACT_PAUSE)) != 0;
	return 0;
}

static void controller_cmd(int ci, char *rest)
{
	char *sp = strchr(rest, ' ');
	char *verb = sp ? sp + 1 : "";
	char verb_name[32];
	if (sp)
		*sp = 0;
	snprintf(verb_name, sizeof(verb_name), "%s", verb);
	char *arg = strchr(verb_name, ' ');
	if (arg)
		*arg = 0;
	int ai;
	if (!strcmp(rest, "active"))
		ai = active_index();
	else
		ai = atoi(rest) > 0 ? -2 : -1;
	if (ai == -2) {
		int want = atoi(rest);
		ai = -1;
		for (int i = 0; i < MAX_SESSIONS; i++)
			if (sessions[i].used && sessions[i].id == want)
				ai = i;
	}
	if (ai < 0 || ai >= MAX_SESSIONS || !sessions[ai].used) {
		reply(ci, "ERR no-session\n");
		return;
	}
	struct session *s = &sessions[ai];
	if (!verb[0] || !cmd_allowed(s, verb_name)) {
		reply(ci, "ERR unsupported\n");
		return;
	}
	if (s->owner < 0 || clients[s->owner].fd < 0) {
		reply(ci, "ERR no-owner\n");
		return;
	}
	char line[LINE_MAX];
	snprintf(line, sizeof(line), "CMD %s\n", verb);
	send_str(clients[s->owner].fd, line);
	reply(ci, "OK\n");
}

static void controller_list(int ci)
{
	char line[512];
	for (int i = 0; i < MAX_SESSIONS; i++) {
		if (!sessions[i].used)
			continue;
		snprintf(line, sizeof(line), "SESSION\t%d\t%s\t%s\t%s\n",
			 sessions[i].id, sessions[i].app, state_name(&sessions[i]),
			 sessions[i].title);
		send_str(clients[ci].fd, line);
	}
	send_str(clients[ci].fd, "END\n");
}

static void handle_line(int ci, char *line)
{
	struct client *c = &clients[ci];
	if (c->role == 0) {
		/* handshake */
		if (!strncmp(line, "HELLO PRODUCER", 14)) {
			char app[48] = "app";
			char *sp = strchr(line, ' ');
			sp = sp ? strchr(sp + 1, ' ') : NULL;
			if (sp)
				copy_clean(app, sizeof(app), sp + 1);
			int si = -1;
			for (int i = 0; i < MAX_SESSIONS; i++)
				if (!sessions[i].used) {
					si = i;
					break;
				}
			if (si < 0) {
				reply(ci, "ERR sessions-full\n");
				drop_client(ci, "full");
				return;
			}
			memset(&sessions[si], 0, sizeof(sessions[0]));
			sessions[si].used = 1;
			sessions[si].id = session_next++;
			sessions[si].pid = getpid();
			copy_clean(sessions[si].app, sizeof(sessions[si].app), app);
			sessions[si].playing = -1;
			sessions[si].actions = ACT_PLAY | ACT_PAUSE | ACT_NEXT | ACT_PREV |
					       ACT_SEEK | ACT_CUSTOM;
			sessions[si].seq = ++seq_next;
			sessions[si].owner = ci;
			c->role = 1;
			c->producing = 1;
			c->session = si;
			reply(ci, "OK\n");
			if (!quiet)
				fprintf(stderr, "nova-media: session %d (%s)\n",
					sessions[si].id, app);
			changed();
			return;
		}
		if (!strcmp(line, "HELLO CONTROLLER")) {
			c->role = 2;
			c->watching = 0;
			c->session = -1;
			reply(ci, "OK\n");
			return;
		}
		reply(ci, "ERR hello-required\n");
		return;
	}

	if (c->producing) {
		struct session *s = session_of_client(ci);
		if (!s)
			return;
		if (!strncmp(line, "META ", 5)) {
			char *key = line + 5, *val = strchr(key, ' ');
			if (!val)
				return;
			*val++ = 0;
			if (!strcmp(key, "title"))
				copy_clean(s->title, sizeof(s->title), val);
			else if (!strcmp(key, "artist"))
				copy_clean(s->artist, sizeof(s->artist), val);
			else if (!strcmp(key, "album"))
				copy_clean(s->album, sizeof(s->album), val);
			else if (!strcmp(key, "art"))
				copy_clean(s->art, sizeof(s->art), val);
			else if (!strcmp(key, "dur"))
				s->dur_ms = atol(val);
			else
				return;
		} else if (!strncmp(line, "POS ", 4)) {
			char *ms = line + 4, *utc = strchr(ms, ' ');
			if (utc)
				*utc++ = 0;
			s->pos_ms = atol(ms);
			s->utc = utc ? atol(utc) : 0;
			s->anchor_ms = mono_ms();
		} else if (!strncmp(line, "STATE ", 6)) {
			const char *v = line + 6;
			s->pos_ms = session_pos(s, mono_ms());
			s->anchor_ms = mono_ms();
			if (!strcmp(v, "play"))
				s->playing = 1;
			else if (!strcmp(v, "pause"))
				s->playing = 0;
			else
				s->playing = -1;
		} else if (!strncmp(line, "ACTIONS ", 8)) {
			s->actions = (unsigned)parse_actions(line + 8);
		} else if (!strncmp(line, "CUSTOM ", 7)) {
			char *id = line + 7, *label = strchr(id, ' ');
			if (label)
				*label++ = 0;
			set_custom(s, id, label);
		} else if (!strncmp(line, "PING", 4)) {
			reply(ci, "PONG\n");
			return;
		} else if (!strncmp(line, "CLOSE", 5)) {
			drop_client(ci, "close");
			return;
		} else {
			return;
		}
		s->seq = ++seq_next;
		changed();
		return;
	}

	/* controllers */
	if (!strcmp(line, "GET")) {
		char snap[LINE_MAX];
		snapshot_line(active_index(), snap, sizeof(snap));
		reply(ci, snap);
	} else if (!strcmp(line, "LIST")) {
		controller_list(ci);
	} else if (!strcmp(line, "WATCH")) {
		char snap[LINE_MAX];
		c->watching = 1;
		snapshot_line(active_index(), snap, sizeof(snap));
		reply(ci, snap);
	} else if (!strncmp(line, "CMD ", 4)) {
		controller_cmd(ci, line + 4);
	} else if (!strcmp(line, "QUIT")) {
		drop_client(ci, "quit");
	}
}

static void read_client(int ci)
{
	struct client *c = &clients[ci];
	for (;;) {
		if (c->inlen >= (int)sizeof(c->in) - 1) {
			drop_client(ci, "overflow");
			return;
		}
		int n = (int)read(c->fd, c->in + c->inlen, sizeof(c->in) - c->inlen - 1);
		if (n > 0) {
			c->inlen += n;
			c->in[c->inlen] = 0;
		} else if (n == 0) {
			drop_client(ci, "eof");
			return;
		} else if (errno == EINTR) {
			continue;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			break;
		} else {
			drop_client(ci, "read");
			return;
		}
	}
	for (;;) {
		char *nl = memchr(c->in, '\n', c->inlen);
		if (!nl)
			return;
		int len = (int)(nl - c->in);
		int rest = c->inlen - len - 1;
		c->in[len] = 0;
		char line[LINE_MAX];
		snprintf(line, sizeof(line), "%s", c->in);
		memmove(c->in, nl + 1, rest);
		c->inlen = rest;
		handle_line(ci, line);
		if (c->fd < 0)
			return;
	}
}

static int bind_socket(void)
{
	struct sockaddr_un sa;
	mkdir("/run", 0755);
	unlink(sock_path);
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path);
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 ||
	    listen(fd, 8) < 0) {
		close(fd);
		return -1;
	}
	chmod(sock_path, 0666);
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	return fd;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--socket") && i + 1 < argc)
			sock_path = argv[++i];
		else if (!strcmp(argv[i], "--state") && i + 1 < argc)
			state_dir = argv[++i];
		else if (!strcmp(argv[i], "--quiet"))
			quiet = 1;
		else if (!strcmp(argv[i], "--help")) {
			printf("usage: nova-media [--socket PATH] [--state DIR] [--quiet]\n");
			return 0;
		}
	}
	mkdir(state_dir, 0755);
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);

	for (int i = 0; i < MAX_CLIENTS; i++) {
		clients[i].fd = -1;
		clients[i].session = -1;
	}
	int lfd = bind_socket();
	if (lfd < 0) {
		fprintf(stderr, "nova-media: cannot bind %s: %s\n", sock_path,
			strerror(errno));
		return 1;
	}
	if (!quiet)
		fprintf(stderr, "nova-media: listening on %s\n", sock_path);

	int last_snap = 0;
	while (running) {
		struct pollfd pfd[MAX_CLIENTS + 1];
		int map[MAX_CLIENTS + 1];
		int nfd = 0;
		pfd[nfd] = (struct pollfd){ .fd = lfd, .events = POLLIN };
		map[nfd++] = -1;
		for (int i = 0; i < MAX_CLIENTS; i++) {
			if (clients[i].fd < 0)
				continue;
			pfd[nfd] = (struct pollfd){ .fd = clients[i].fd, .events = POLLIN };
			map[nfd++] = i;
		}
		int rc = poll(pfd, nfd, 1000);
		if (rc < 0 && errno != EINTR)
			break;
		for (int k = 0; k < nfd; k++) {
			if (!(pfd[k].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			if (map[k] < 0) {
				int c = accept(lfd, NULL, NULL);
				if (c < 0)
					continue;
				for (int i = 0; i < MAX_CLIENTS; i++)
					if (clients[i].fd < 0) {
						memset(&clients[i], 0, sizeof(clients[i]));
						clients[i].fd = c;
						clients[i].session = -1;
						fcntl(c, F_SETFL, fcntl(c, F_GETFL, 0) |
								   O_NONBLOCK);
						break;
					}
			} else if (clients[map[k]].fd >= 0) {
				read_client(map[k]);
			}
		}
		int ai = active_index();
		if (ai >= 0 && sessions[ai].playing == 1) {
			int now = (int)(mono_ms() / 1000);
			if (now != last_snap) {
				write_snapshot();
				last_snap = now;
			}
		}
	}

	for (int i = 0; i < MAX_CLIENTS; i++)
		if (clients[i].fd >= 0)
			close(clients[i].fd);
	close(lfd);
	unlink(sock_path);
	return 0;
}
