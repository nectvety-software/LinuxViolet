/* iot_wifi.c - Wi-Fi transport: UDP discovery + TCP console.
 *
 * Discovery broadcasts "NOVA-IOT/1 DISCOVER\n" to 255.255.255.255:4210
 * every 400 ms while a scan runs; devices answer with a HELLO datagram
 * (see iot.h).  The console is a plain TCP stream to <ip>:<port> (4210 by
 * default) with non-blocking connect and line-assembled receive.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "iot.h"

static int scan_fd = -1;
static long long scan_last_tx;

static int send_discover(int fd)
{
	char msg[64];
	int n = iot_format_discover(msg, sizeof(msg));
	struct sockaddr_in to;
	memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET;
	to.sin_port = htons(IOT_DISCOVERY_PORT);
	to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
	return sendto(fd, msg, (size_t)n, 0, (struct sockaddr *)&to,
		      sizeof(to)) == n ? 0 : -1;
}

int iot_wifi_scan_begin(void)
{
	iot_wifi_scan_end();
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	int on = 1;
	setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	struct sockaddr_in me;
	memset(&me, 0, sizeof(me));
	me.sin_family = AF_INET;
	me.sin_port = 0;
	me.sin_addr.s_addr = htonl(INADDR_ANY);
	if (bind(fd, (struct sockaddr *)&me, sizeof(me)) < 0) {
		close(fd);
		return -1;
	}
	scan_fd = fd;
	send_discover(fd);
	scan_last_tx = 0;
	return 0;
}

int iot_wifi_scan_poll(struct iot_device *out, int max, int *count,
		       long long now)
{
	if (scan_fd < 0 || !out || !count)
		return 0;
	if (scan_last_tx == 0 || now - scan_last_tx >= 400) {
		send_discover(scan_fd);
		scan_last_tx = now;
	}
	int added = 0;
	for (;;) {
		char buf[512];
		struct sockaddr_in from;
		socklen_t flen = sizeof(from);
		ssize_t n = recvfrom(scan_fd, buf, sizeof(buf) - 1, 0,
				     (struct sockaddr *)&from, &flen);
		if (n <= 0) {
			if (n < 0 && (errno == EINTR))
				continue;
			break;
		}
		struct iot_device d;
		if (!iot_parse_hello(buf, (int)n, &d))
			continue;
		d.transport = IOT_WIFI;
		char src[INET_ADDRSTRLEN];
		if (inet_ntop(AF_INET, &from.sin_addr, src, sizeof(src)))
			snprintf(d.address, sizeof(d.address), "%s", src);
		if (!d.address[0])
			continue;
		if (!d.detail[0])
			snprintf(d.detail, sizeof(d.detail), "NovaIoT UDP :%d",
				 IOT_DISCOVERY_PORT);
		d.saved = 0;
		int dup = 0;
		for (int i = 0; i < *count; i++) {
			if (out[i].transport == IOT_WIFI &&
			    !strcmp(out[i].address, d.address) &&
			    out[i].port == d.port) {
				/* refresh the record, keep a user-chosen model */
				if (out[i].model == IOT_M_UNKNOWN)
					out[i].model = d.model;
				if (d.name[0])
					snprintf(out[i].name, sizeof(out[i].name),
						 "%s", d.name);
				if (d.detail[0])
					snprintf(out[i].detail,
						 sizeof(out[i].detail), "%s",
						 d.detail);
				dup = 1;
				break;
			}
		}
		if (dup || *count >= max)
			continue;
		out[*count] = d;
		(*count)++;
		added++;
	}
	return added;
}

void iot_wifi_scan_end(void)
{
	if (scan_fd >= 0)
		close(scan_fd);
	scan_fd = -1;
}

/* ---------- console link ---------- */

static int resolve_ipv4(const char *host, struct in_addr *out)
{
	if (inet_pton(AF_INET, host, out) == 1)
		return 0;
	struct addrinfo hints, *res = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
		return -1;
	*out = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
	freeaddrinfo(res);
	return 0;
}

int iot_wifi_connect(struct iot_link *l, long long now)
{
	(void)now;
	struct in_addr ip;
	if (resolve_ipv4(l->address, &ip) != 0) {
		iot_link_mark_error(l, "Địa chỉ IP không hợp lệ");
		return -1;
	}
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		iot_link_mark_error(l, "Không tạo được socket TCP");
		return -1;
	}
	int on = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)(l->port > 0 ? l->port
						       : IOT_DEFAULT_TCP_PORT));
	sa.sin_addr = ip;
	l->fd = fd;
	int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
	if (rc == 0) {
		iot_link_mark_online(l, now);
		return 0;
	}
	if (errno == EINPROGRESS)
		return 0;
	close(fd);
	l->fd = -1;
	char msg[96];
	snprintf(msg, sizeof(msg), "Không kết nối được %s:%d", l->address,
		 l->port);
	iot_link_mark_error(l, msg);
	return -1;
}

static const char *conn_error_text(int err)
{
	switch (err) {
	case ECONNREFUSED: return "Kết nối bị từ chối (thiết bị không mở cổng)";
	case ETIMEDOUT: return "Hết thời gian kết nối";
	case ENETUNREACH:
	case EHOSTUNREACH: return "Không tới được thiết bị (sai Wi-Fi?)";
	case EACCES: return "Không có quyền kết nối";
	default: return "Không kết nối được";
	}
}

void iot_wifi_poll(struct iot_link *l, long long now)
{
	if (l->fd < 0)
		return;
	if (l->state == IOT_LINK_CONNECTING) {
		struct pollfd p = { l->fd, POLLOUT, 0 };
		if (poll(&p, 1, 0) <= 0)
			return;
		int err = 0;
		socklen_t el = sizeof(err);
		if (getsockopt(l->fd, SOL_SOCKET, SO_ERROR, &err, &el) < 0)
			err = errno;
		if (err == 0) {
			iot_link_mark_online(l, now);
			return;
		}
		close(l->fd);
		l->fd = -1;
		iot_link_mark_error(l, conn_error_text(err));
		return;
	}
	if (l->state != IOT_LINK_ONLINE)
		return;
	char buf[512];
	for (;;) {
		ssize_t n = recv(l->fd, buf, sizeof(buf), 0);
		if (n > 0) {
			l->last_rx_ms = now;
			iot_link_rx_bytes(l, buf, (int)n);
			continue;
		}
		if (n == 0) {
			close(l->fd);
			l->fd = -1;
			iot_link_mark_error(l, "Thiết bị đã đóng kết nối");
			return;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			return;
		close(l->fd);
		l->fd = -1;
		iot_link_mark_error(l, "Mất kết nối TCP");
		return;
	}
}

int iot_wifi_write(struct iot_link *l, const uint8_t *buf, int len)
{
	if (l->fd < 0)
		return -1;
	ssize_t n = send(l->fd, buf, (size_t)len, MSG_NOSIGNAL);
	if (n > 0)
		return (int)n;
	if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		return -2;
	return -1;
}

void iot_wifi_close(struct iot_link *l)
{
	if (l->fd >= 0)
		close(l->fd);
	l->fd = -1;
}

/* ---------- diagnostics ---------- */

int iot_wifi_diag(char *iface, int ifcap, char *ip, int ipcap, int *up)
{
	static const char *NAMES[] = { "wlan0", "wlan1", "wlan2", "wlan3" };
	if (up)
		*up = 0;
	if (ip && ipcap > 0)
		ip[0] = 0;
	if (iface && ifcap > 0)
		iface[0] = 0;
	int found = 0;
	for (int i = 0; i < 4 && !found; i++) {
		char path[96], st[32] = "";
		snprintf(path, sizeof(path), "/sys/class/net/%s/operstate",
			 NAMES[i]);
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		if (fgets(st, sizeof(st), f)) {
			st[strcspn(st, "\r\n")] = 0;
			if (!strcmp(st, "up") && up)
				*up = 1;
		}
		fclose(f);
		if (iface && ifcap > 0)
			snprintf(iface, (size_t)ifcap, "%s", NAMES[i]);
		found = 1;
	}
	struct ifaddrs *ifa = NULL;
	if (getifaddrs(&ifa) == 0) {
		for (struct ifaddrs *a = ifa; a; a = a->ifa_next) {
			if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET)
				continue;
			if (iface && iface[0] && strcmp(a->ifa_name, iface))
				continue;
			if (!iface || !iface[0])
				continue;
			char tmp[INET_ADDRSTRLEN] = "";
			struct sockaddr_in *sin = (struct sockaddr_in *)a->ifa_addr;
			if (inet_ntop(AF_INET, &sin->sin_addr, tmp, sizeof(tmp)) &&
			    ip && ipcap > 0)
				snprintf(ip, (size_t)ipcap, "%s", tmp);
		}
		freeifaddrs(ifa);
	}
	return found;
}
