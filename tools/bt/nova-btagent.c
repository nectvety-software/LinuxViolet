/* nova-btagent — BlueZ pairing agent for NovaLinux.
 *
 * Registers org.bluez.Agent1 on the system bus and turns every pairing
 * request into a question for the shell: the request is written to
 * /opt/state/bt_pair.req ("<mac> <has_passkey> <passkey>"), the shell shows
 * its modal and answers "yes" or "no" in /opt/state/bt_pair.ans.
 *
 * Talks the D-Bus wire protocol directly so the binary stays static; the
 * libdbus dev files are not in the cross toolchain.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define BUS_SOCKET  "/run/dbus/system_bus_socket"
#define AGENT_PATH  "/org/bluez/nova"
#define AGENT_IFACE "org.bluez.Agent1"
#define REQ_FILE    "/opt/state/bt_pair.req"
#define ANS_FILE    "/opt/state/bt_pair.ans"

static int bus_fd = -1;
static uint32_t next_serial = 1;

struct w {
	unsigned char d[2048];
	size_t n;
};

static void w_align(struct w *w, size_t a)
{
	while (w->n % a)
		w->d[w->n++] = 0;
}

static void w_u8(struct w *w, uint8_t v) { w->d[w->n++] = v; }

static void w_u32(struct w *w, uint32_t v)
{
	w_align(w, 4);
	memcpy(w->d + w->n, &v, 4);
	w->n += 4;
}

static void w_str(struct w *w, const char *s)
{
	uint32_t l = (uint32_t)strlen(s);
	w_u32(w, l);
	memcpy(w->d + w->n, s, l);
	w->n += l;
	w->d[w->n++] = 0;
}

static void w_sig(struct w *w, char sig)
{
	w_u8(w, 1);
	w_u8(w, (uint8_t)sig);
	w_u8(w, 0);
}

static void hdr_s(struct w *w, uint8_t code, char sig, const char *val)
{
	w_align(w, 8);
	w_u8(w, code);
	w_sig(w, sig);
	w_str(w, val);
}

static void hdr_u(struct w *w, uint8_t code, uint32_t val)
{
	w_align(w, 8);
	w_u8(w, code);
	w_sig(w, 'u');
	w_u32(w, val);
}

static int write_all(const void *buf, size_t n)
{
	size_t off = 0;
	while (off < n) {
		ssize_t r = write(bus_fd, (const char *)buf + off, n - off);
		if (r <= 0) {
			if (r < 0 && errno == EINTR)
				continue;
			return -1;
		}
		off += (size_t)r;
	}
	return 0;
}

static int read_all(void *buf, size_t n)
{
	size_t off = 0;
	while (off < n) {
		ssize_t r = read(bus_fd, (char *)buf + off, n - off);
		if (r <= 0) {
			if (r < 0 && errno == EINTR)
				continue;
			return -1;
		}
		off += (size_t)r;
	}
	return 0;
}

/* type: 1 call, 2 method return, 3 error */
static int send_msg(int type, const char *path, const char *iface,
                    const char *member, const char *errname, const char *dest,
                    uint32_t reply_serial, const unsigned char *body,
                    size_t body_len, const char *signature)
{
	struct w w;
	memset(&w, 0, sizeof(w));
	w.n = 16;
	size_t fields_start = w.n;
	if (path)
		hdr_s(&w, 1, 'o', path);
	if (iface)
		hdr_s(&w, 2, 's', iface);
	if (member)
		hdr_s(&w, 3, 's', member);
	if (errname)
		hdr_s(&w, 4, 's', errname);
	if (reply_serial)
		hdr_u(&w, 5, reply_serial);
	if (dest)
		hdr_s(&w, 6, 's', dest);
	if (signature) {
		uint8_t l = (uint8_t)strlen(signature);
		w_align(&w, 8);
		w_u8(&w, 8);
		w_sig(&w, 'g');
		w_u8(&w, l);
		memcpy(w.d + w.n, signature, l);
		w.n += l;
		w.d[w.n++] = 0;
	}
	uint32_t fields_len = (uint32_t)(w.n - fields_start);
	w_align(&w, 8);
	size_t body_start = w.n;
	if (body && body_len) {
		memcpy(w.d + w.n, body, body_len);
		w.n += body_len;
	}
	uint32_t blen = (uint32_t)(w.n - body_start);
	uint32_t ser = next_serial++;
	w.d[0] = 'l';
	w.d[1] = (unsigned char)type;
	w.d[2] = 0;
	w.d[3] = 1;
	memcpy(w.d + 4, &blen, 4);
	memcpy(w.d + 8, &ser, 4);
	memcpy(w.d + 12, &fields_len, 4);
	return write_all(w.d, w.n);
}

struct msg {
	int type;
	uint32_t serial;
	uint32_t reply_serial;
	char iface[64];
	char member[64];
	char sender[128];
	char errname[128];
	unsigned char *body;
	size_t body_len;
};

static int recv_msg(struct msg *m)
{
	unsigned char h[16];
	memset(m, 0, sizeof(*m));
	if (read_all(h, 16) < 0)
		return -1;
	if (h[0] != 'l')
		return -1;
	m->type = h[1];
	uint32_t body_len, ser, flen;
	memcpy(&body_len, h + 4, 4);
	memcpy(&ser, h + 8, 4);
	memcpy(&flen, h + 12, 4);
	m->serial = ser;
	if (flen > 1024)
		return -1;
	unsigned char fields[1024];
	if (flen && read_all(fields, flen) < 0)
		return -1;
	size_t pad = (8 - ((16 + flen) % 8)) % 8;
	if (pad) {
		unsigned char skip[8];
		if (read_all(skip, pad) < 0)
			return -1;
	}
	m->body_len = body_len;
	if (body_len) {
		if (body_len > 65536)
			return -1;
		m->body = malloc(body_len);
		if (!m->body)
			return -1;
		if (read_all(m->body, body_len) < 0)
			return -1;
	}
	size_t i = 0;
	while (i < flen) {
		i = (i + 7) & ~(size_t)7;
		if (i >= flen)
			break;
		uint8_t code = fields[i++];
		if (i >= flen)
			break;
		uint8_t slen = fields[i++];
		char sig = (slen && i + slen <= flen) ? (char)fields[i] : '?';
		i += (size_t)slen + 1;
		if (sig == 's' || sig == 'o') {
			i = (i + 3) & ~(size_t)3;
			if (i + 4 > flen)
				break;
			uint32_t l;
			memcpy(&l, fields + i, 4);
			i += 4;
			if (i + l + 1 > flen)
				break;
			char tmp[128];
			size_t c = l < sizeof(tmp) - 1 ? l : sizeof(tmp) - 1;
			memcpy(tmp, fields + i, c);
			tmp[c] = 0;
			i += l + 1;
			if (code == 2)
				snprintf(m->iface, sizeof(m->iface), "%s", tmp);
			else if (code == 3)
				snprintf(m->member, sizeof(m->member), "%s", tmp);
			else if (code == 4)
				snprintf(m->errname, sizeof(m->errname), "%s", tmp);
			else if (code == 7)
				snprintf(m->sender, sizeof(m->sender), "%s", tmp);
		} else if (sig == 'u') {
			i = (i + 3) & ~(size_t)3;
			if (i + 4 > flen)
				break;
			uint32_t v;
			memcpy(&v, fields + i, 4);
			i += 4;
			if (code == 5)
				m->reply_serial = v;
		} else if (sig == 'g') {
			if (i >= flen)
				break;
			uint8_t l = fields[i++];
			i += (size_t)l + 1;
		} else {
			break;
		}
	}
	return 0;
}

/* First string argument of a body ("o" or "s"). */
static int body_first_str(const unsigned char *b, size_t n, char *out,
                          size_t outsz)
{
	if (n < 4)
		return -1;
	uint32_t l;
	memcpy(&l, b, 4);
	if (l > n - 4 - 1)
		return -1;
	size_t c = l < outsz - 1 ? l : outsz - 1;
	memcpy(out, b + 4, c);
	out[c] = 0;
	return 0;
}

/* Body of RequestConfirmation: "ou" (device object path, passkey). */
static int body_ou(const unsigned char *b, size_t n, char *path, size_t pathsz,
                   uint32_t *val)
{
	if (body_first_str(b, n, path, pathsz) < 0)
		return -1;
	uint32_t l;
	memcpy(&l, b, 4);
	size_t off = (4 + l + 1 + 3) & ~(size_t)3;
	if (off + 4 > n)
		return -1;
	memcpy(val, b + off, 4);
	return 0;
}

/* "/org/bluez/hci0/dev_20_A9_9B_8D_CA_F4" -> "20:A9:9B:8D:CA:F4" */
static int mac_from_path(const char *path, char *out, size_t outsz)
{
	const char *d = strstr(path, "/dev_");
	if (!d)
		return -1;
	d += 5;
	size_t n = 0;
	for (const char *p = d; *p && *p != '/'; p++) {
		if (n + 1 >= outsz)
			return -1;
		out[n++] = (*p == '_') ? ':' : *p;
	}
	out[n] = 0;
	return n == 17 ? 0 : -1;
}

static void ask_shell(const char *mac, int has_passkey, uint32_t passkey)
{
	unlink(ANS_FILE);
	FILE *f = fopen(REQ_FILE, "w");
	if (!f)
		return;
	fprintf(f, "%s %d %u\n", mac, has_passkey, passkey);
	fclose(f);
	chmod(REQ_FILE, 0644);
}

static void clear_req(void)
{
	unlink(REQ_FILE);
	unlink(ANS_FILE);
}

/* Wait for the shell's answer, then tell it to stop showing the modal. */
static int wait_answer(void)
{
	int ok = 0;
	for (int i = 0; i < 300; i++) {
		usleep(100000);
		struct stat st;
		if (stat(REQ_FILE, &st) != 0) {
			/* Shell timed the request out. */
			return 0;
		}
		FILE *a = fopen(ANS_FILE, "r");
		if (a) {
			char buf[16] = { 0 };
			if (fgets(buf, sizeof(buf), a) && !strncmp(buf, "yes", 3))
				ok = 1;
			fclose(a);
			break;
		}
	}
	clear_req();
	return ok;
}

static void reply_ok(struct msg *m)
{
	send_msg(2, NULL, NULL, NULL, NULL, m->sender[0] ? m->sender : NULL,
	         m->serial, NULL, 0, NULL);
}

static void reply_err(struct msg *m, const char *name)
{
	send_msg(3, NULL, NULL, NULL, name,
	         m->sender[0] ? m->sender : NULL, m->serial, NULL, 0, NULL);
}

static void confirm_and_reply(struct msg *m, const char *mac, int has_passkey,
                              uint32_t passkey)
{
	ask_shell(mac, has_passkey, passkey);
	int ok = wait_answer();
	fprintf(stderr, "answer for %s: %s\n", mac, ok ? "yes" : "no");
	if (!ok) {
		reply_err(m, "org.bluez.Error.Rejected");
		return;
	}
	reply_ok(m);
	sleep(2);
	char cmd[128];
	snprintf(cmd, sizeof(cmd),
	         "/usr/bin/bluetoothctl trust %s >/dev/null 2>&1", mac);
	int rc = system(cmd);
	(void)rc;
}

static int register_agent(void)
{
	struct w b;
	memset(&b, 0, sizeof(b));
	w_str(&b, AGENT_PATH);
	w_str(&b, "DisplayYesNo");
	return send_msg(1, "/org/bluez", "org.bluez.AgentManager1",
	                "RegisterAgent", NULL, "org.bluez", 0, b.d, b.n, "os");
}

static int bus_open(void)
{
	struct sockaddr_un sa;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", BUS_SOCKET);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	bus_fd = fd;
	char auth[64];
	auth[0] = 0;
	snprintf(auth + 1, sizeof(auth) - 1, "AUTH EXTERNAL 30\r\n");
	size_t alen = strlen(auth + 1) + 1;
	if (write_all(auth, alen) < 0)
		return -1;
	char line[128];
	size_t i = 0;
	while (i + 1 < sizeof(line)) {
		char c;
		if (read_all(&c, 1) < 0)
			return -1;
		line[i++] = c;
		if (c == '\n')
			break;
	}
	line[i] = 0;
	if (strncmp(line, "OK", 2) != 0)
		return -1;
	if (write_all("BEGIN\r\n", 7) < 0)
		return -1;
	/* Hello */
	send_msg(1, "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello",
	         NULL, "org.freedesktop.DBus", 0, NULL, 0, NULL);
	struct msg m;
	if (recv_msg(&m) < 0)
		return -1;
	free(m.body);
	return 0;
}

int main(void)
{
	setvbuf(stderr, NULL, _IONBF, 0);
	for (;;) {
		if (bus_open() < 0) {
			sleep(2);
			continue;
		}
		if (register_agent() < 0) {
			sleep(2);
			close(bus_fd);
			continue;
		}
		fprintf(stderr, "pairing agent registered at %s\n", AGENT_PATH);
		for (;;) {
			struct msg m;
			if (recv_msg(&m) < 0)
				break;
			if (m.type == 1 && !strcmp(m.iface, AGENT_IFACE)) {
				char mac[24] = "";
				fprintf(stderr, "request: %s\n", m.member);
				char path[128];
				uint32_t passkey = 0;
				if (!strcmp(m.member, "RequestConfirmation")) {
					if (body_ou(m.body, m.body_len, path,
					            sizeof(path), &passkey) == 0 &&
					    mac_from_path(path, mac, sizeof(mac)) == 0)
						confirm_and_reply(&m, mac, 1, passkey);
					else
						reply_err(&m, "org.bluez.Error.Rejected");
				} else if (!strcmp(m.member, "RequestAuthorization") ||
				           !strcmp(m.member, "AuthorizeService")) {
					if (body_first_str(m.body, m.body_len, path,
					                   sizeof(path)) == 0 &&
					    mac_from_path(path, mac, sizeof(mac)) == 0)
						confirm_and_reply(&m, mac, 0, 0);
					else
						reply_err(&m, "org.bluez.Error.Rejected");
				} else if (!strcmp(m.member, "DisplayPasskey") ||
				           !strcmp(m.member, "DisplayPinCode")) {
					if (body_ou(m.body, m.body_len, path,
					            sizeof(path), &passkey) == 0 &&
					    mac_from_path(path, mac, sizeof(mac)) == 0)
						ask_shell(mac, 1, passkey);
					reply_ok(&m);
				} else if (!strcmp(m.member, "Cancel")) {
					clear_req();
					reply_ok(&m);
				} else if (!strcmp(m.member, "Release")) {
					reply_ok(&m);
				} else if (!strcmp(m.member, "RequestPinCode") ||
				           !strcmp(m.member, "RequestPasskey")) {
					reply_err(&m, "org.bluez.Error.Rejected");
				} else {
					reply_err(&m,
					          "org.freedesktop.DBus.Error.UnknownMethod");
				}
			} else if (m.type == 3) {
				fprintf(stderr, "bus error: %s\n", m.errname);
			}
			free(m.body);
		}
		close(bus_fd);
		sleep(2);
	}
	return 0;
}
