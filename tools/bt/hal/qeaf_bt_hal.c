/* qeaf_bt_hal - see qeaf_bt_hal.h. Raw HCI socket + rfkill, no BlueZ. */
#include "qeaf_bt_hal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

/* ---- kernel ABI bits (no BlueZ headers needed) ---- */

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BTPROTO_HCI 1

#define HCIDEVUP   _IOW('H', 201, int)
#define HCIDEVDOWN _IOW('H', 202, int)

struct sockaddr_hci {
	sa_family_t hci_family;
	unsigned short hci_dev;
	unsigned short hci_channel;   /* 0 = raw */
};

#define HCI_CHANNEL_RAW 0

/* HCI packet types */
#define H4_CMD  0x01
#define H4_ACL  0x02
#define H4_SCO  0x03
#define H4_EVT  0x04

/* opcodes used here */
#define OP_INQUIRY              0x0401
#define OP_CREATE_CONN          0x0405
#define OP_DISCONNECT           0x0406
#define OP_WRITE_PIN_TYPE       0x040a
#define OP_IO_CAP_REPLY         0x042b
#define OP_USER_CONF_REPLY      0x042c
#define OP_PIN_REPLY            0x040d
#define OP_LINK_KEY_NEG_REPLY   0x040c
#define OP_AUTH_REQUESTED       0x0411
#define OP_WRITE_SSP_MODE       0x040e
#define OP_LE_SCAN_PARAMS       0x200b
#define OP_LE_SCAN_ENABLE       0x200c

/* events */
#define EV_INQUIRY_COMPLETE     0x01
#define EV_INQUIRY_RESULT       0x02
#define EV_CONN_COMPLETE        0x03
#define EV_DISCONN_COMPLETE     0x05
#define EV_AUTH_COMPLETE        0x06
#define EV_PIN_CODE_REQ         0x16
#define EV_LINK_KEY_REQ         0x17
#define EV_USER_CONF_REQ        0x2c
#define EV_EXT_INQUIRY_RESULT   0x2f
#define EV_IO_CAP_REQ           0x31
#define EV_LE_META              0x3e

/* ---- state ---- */

#define MAX_DEV 16

static int hci_fd = -1;
static int hci_dev = 0;
static char last_error[160] = "no error";
static volatile int stop_scan;
static bt_device_t connected[MAX_DEV];
static uint16_t connected_handle[MAX_DEV];
static int nconnected;

static void set_err(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(last_error, sizeof(last_error), fmt, ap);
	va_end(ap);
}

const char *bt_hal_last_error(void)
{
	return last_error;
}

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- rfkill ---- */

static int rfkill_set(int block, int verbose)
{
	int found = 0;
	for (int i = 0; i < 8; i++) {
		char dir[64], type[32] = "", path[80];
		snprintf(dir, sizeof(dir), "/sys/class/rfkill/rfkill%d", i);
		snprintf(path, sizeof(path), "%s/type", dir);
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		if (!fgets(type, sizeof(type), f))
			type[0] = 0;
		fclose(f);
		if (strncmp(type, "bluetooth", 9))
			continue;
		found = 1;
		snprintf(path, sizeof(path), "%s/soft", dir);
		int fd = open(path, O_WRONLY);
		if (fd < 0) {
			if (verbose)
				set_err("rfkill: cannot open %s: %s", path, strerror(errno));
			continue;
		}
		if (write(fd, block ? "1" : "0", 1) != 1 && verbose)
			set_err("rfkill: write %s failed: %s", path, strerror(errno));
		close(fd);
	}
	return found;
}

/* ---- HCI socket ---- */

static int hci_open(void)
{
	if (hci_fd >= 0)
		return 0;
	int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
	if (fd < 0) {
		set_err("socket(AF_BLUETOOTH): %s", strerror(errno));
		return -1;
	}
	struct sockaddr_hci a;
	memset(&a, 0, sizeof(a));
	a.hci_family = AF_BLUETOOTH;
	a.hci_dev = (unsigned short)hci_dev;
	a.hci_channel = HCI_CHANNEL_RAW;
	if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
		set_err("bind(hci%d): %s", hci_dev, strerror(errno));
		close(fd);
		return -1;
	}
	hci_fd = fd;
	return 0;
}

static int hci_devup(int up)
{
	if (hci_open() != 0)
		return -1;
	if (ioctl(hci_fd, up ? HCIDEVUP : HCIDEVDOWN, hci_dev) < 0) {
		if (errno == EALREADY)
			return 0;
		set_err("ioctl %s hci%d: %s", up ? "HCIDEVUP" : "HCIDEVDOWN",
			hci_dev, strerror(errno));
		return -1;
	}
	return 0;
}

static int hci_send(uint16_t op, const void *param, int plen)
{
	uint8_t buf[300];
	if (plen > (int)sizeof(buf) - 4) {
		set_err("command too long");
		return -1;
	}
	buf[0] = H4_CMD;
	buf[1] = op & 0xff;
	buf[2] = op >> 8;
	buf[3] = (uint8_t)plen;
	if (plen)
		memcpy(buf + 4, param, plen);
	if (write(hci_fd, buf, 4 + plen) != 4 + plen) {
		set_err("write HCI op 0x%04x: %s", op, strerror(errno));
		return -1;
	}
	return 0;
}

/* read one event packet (0x04 ...), returns payload length or -1 */
static int hci_read_evt(uint8_t *buf, int len, int timeout_ms)
{
	struct pollfd p = { hci_fd, POLLIN, 0 };
	int pr = poll(&p, 1, timeout_ms);
	if (pr < 0) {
		set_err("poll: %s", strerror(errno));
		return -1;
	}
	if (pr == 0)
		return -1;
	int n = (int)read(hci_fd, buf, len);
	if (n <= 0) {
		set_err("read HCI: %s", strerror(errno));
		return -1;
	}
	if (buf[0] != H4_EVT)
		return -1;
	return n;
}

int bt_hal_init(void)
{
	char path[64];
	snprintf(path, sizeof(path), "/sys/class/bluetooth/hci%d", hci_dev);
	if (access(path, F_OK) != 0) {
		set_err("hci%d not present (driver/firmware not loaded?)", hci_dev);
		return -1;
	}
	if (hci_open() != 0)
		return -1;
	return 0;
}

void bt_hal_cleanup(void)
{
	stop_scan = 1;
	if (hci_fd >= 0)
		close(hci_fd);
	hci_fd = -1;
	nconnected = 0;
}

int bt_hal_set_power(bool enable)
{
	rfkill_set(!enable, 1);
	if (enable)
		return hci_devup(1);
	return hci_devup(0);
}

int bt_hal_is_powered(void)
{
	if (hci_open() != 0)
		return -1;
	return 1;   /* the HCI device exists and the socket is bound */
}

/* ---- address helpers ---- */

static int addr_parse(const char *s, uint8_t out[6])
{
	unsigned v[6];
	if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
		set_err("bad MAC address '%s'", s);
		return -1;
	}
	for (int i = 0; i < 6; i++)           /* HCI wants little endian */
		out[i] = (uint8_t)v[5 - i];
	return 0;
}

static void addr_str(const uint8_t *b, char *out, size_t len)
{
	snprintf(out, len, "%02X:%02X:%02X:%02X:%02X:%02X",
		 b[5], b[4], b[3], b[2], b[1], b[0]);
}

/* ---- scanning ---- */

static void report(bt_device_cb cb, bt_device_t *d)
{
	if (d->battery == 0 && !d->connected)
		d->battery = -1;
	for (int i = 0; i < nconnected; i++)
		if (!strcmp(connected[i].address, d->address))
			d->connected = 1;
	if (cb)
		cb(d);
}

static void le_report(uint8_t *p, int len, bt_device_cb cb)
{
	/* one advertising report: event_type, addr_type, addr[6], len, data, rssi */
	if (len < 10)
		return;
	int data_len = p[8];
	if (9 + data_len + 1 > len)
		return;
	bt_device_t d;
	memset(&d, 0, sizeof(d));
	d.type = 1;
	d.battery = -1;
	addr_str(p + 2, d.address, sizeof(d.address));
	d.rssi = (int8_t)p[9 + data_len];
	const uint8_t *ad = p + 9;
	for (int i = 0; i < data_len;) {
		int l = ad[i];
		if (l < 1 || i + l >= data_len)
			break;
		if ((ad[i + 1] == 0x09 || ad[i + 1] == 0x08) && l > 1) {
			int n = l - 1;
			if (n > (int)sizeof(d.name) - 1)
				n = sizeof(d.name) - 1;
			memcpy(d.name, ad + i + 2, n);
		}
		i += l + 1;
	}
	report(cb, &d);
}

int bt_hal_start_scan(bt_device_cb on_found)
{
	if (!on_found) {
		set_err("scan needs a callback");
		return -1;
	}
	if (hci_open() != 0)
		return -1;
	if (hci_devup(1) != 0)
		return -1;
	stop_scan = 0;
	int found = 0;

	/* classic inquiry, ~5 s */
	uint8_t inq[5] = { 0x33, 0x8b, 0x9e, 0x05, 0x00 };
	if (hci_send(OP_INQUIRY, inq, sizeof(inq)) != 0)
		return -1;

	/* LE scan: active, 60 ms interval/window */
	uint8_t esp[7] = { 0x01, 0x60, 0x00, 0x60, 0x00, 0x00, 0x00 };
	uint8_t een[2] = { 0x01, 0x00 };
	(void)hci_send(OP_LE_SCAN_PARAMS, esp, sizeof(esp));
	(void)hci_send(OP_LE_SCAN_ENABLE, een, sizeof(een));

	uint8_t ev[260];
	long long deadline = now_ms() + 6000;
	while (!stop_scan && now_ms() < deadline) {
		int n = hci_read_evt(ev, sizeof(ev), 300);
		if (n < 3)
			continue;
		uint8_t code = ev[1];
		if (code == EV_INQUIRY_RESULT) {
			int num = ev[3];
			for (int i = 0; i < num; i++) {
				uint8_t *p = ev + 4 + i * 14;
				if (p + 14 > ev + n)
					break;
				bt_device_t d;
				memset(&d, 0, sizeof(d));
				d.battery = -1;
				addr_str(p, d.address, sizeof(d.address));
				report(on_found, &d);
				found++;
			}
		} else if (code == EV_EXT_INQUIRY_RESULT) {
			if (n < 17)
				continue;
			bt_device_t d;
			memset(&d, 0, sizeof(d));
			d.battery = -1;
			addr_str(ev + 4, d.address, sizeof(d.address));
			d.rssi = (int8_t)ev[12];
			/* the 240-byte name field follows the rssi byte */
			int maxn = n - 13;
			if (maxn > (int)sizeof(d.name) - 1)
				maxn = sizeof(d.name) - 1;
			if (maxn > 0) {
				memcpy(d.name, ev + 13, maxn);
				d.name[maxn] = 0;
			}
			report(on_found, &d);
			found++;
		} else if (code == EV_LE_META && ev[3] == 0x02) {
			int num = ev[4];
			int off = 5;
			for (int i = 0; i < num && off < n; i++) {
				int dlen = ev[off + 8];
				le_report(ev + off, n - off, on_found);
				found++;
				off += 10 + dlen;
			}
		} else if (code == EV_INQUIRY_COMPLETE) {
			break;
		}
	}
	uint8_t off[2] = { 0x00, 0x00 };
	(void)hci_send(OP_LE_SCAN_ENABLE, off, sizeof(off));
	return found;
}

void bt_hal_stop_scan(void)
{
	stop_scan = 1;
}

/* ---- pairing / connecting ---- */

static void conn_add(const uint8_t *bdaddr, const char *name, uint16_t handle)
{
	if (nconnected >= MAX_DEV)
		return;
	bt_device_t *d = &connected[nconnected];
	memset(d, 0, sizeof(*d));
	addr_str(bdaddr, d->address, sizeof(d->address));
	if (name)
		snprintf(d->name, sizeof(d->name), "%s", name);
	d->connected = 1;
	d->battery = -1;
	connected_handle[nconnected] = handle;
	nconnected++;
}

static void conn_remove_handle(uint16_t handle)
{
	for (int i = 0; i < nconnected; i++)
		if (connected_handle[i] == handle) {
			memmove(&connected[i], &connected[i + 1],
				sizeof(connected[0]) * (nconnected - i - 1));
			memmove(&connected_handle[i], &connected_handle[i + 1],
				sizeof(connected_handle[0]) * (nconnected - i - 1));
			nconnected--;
			return;
		}
}

int bt_hal_pair_and_connect(const char *mac_addr)
{
	uint8_t bd[6];
	if (addr_parse(mac_addr, bd) != 0)
		return -1;
	if (hci_open() != 0 || hci_devup(1) != 0)
		return -1;

	uint8_t ssp = 0x01;                     /* simple pairing on */
	(void)hci_send(OP_WRITE_SSP_MODE, &ssp, 1);

	uint8_t cc[13];
	memcpy(cc, bd, 6);
	cc[6] = 0x18; cc[7] = 0xcc;             /* ACL + SCO packet types */
	cc[8] = 0x01;                          /* R1 page scan */
	cc[9] = 0x00;                          /* page scan mode */
	cc[10] = 0x00; cc[11] = 0x00;           /* clock offset */
	cc[12] = 0x01;                         /* allow role switch */
	if (hci_send(OP_CREATE_CONN, cc, sizeof(cc)) != 0)
		return -1;

	uint8_t ev[260];
	long long deadline = now_ms() + 20000;
	int auth_ok = 0, connected_ok = 0;
	while (now_ms() < deadline) {
		int n = hci_read_evt(ev, sizeof(ev), 500);
		if (n < 3)
			continue;
		uint8_t code = ev[1];
		if (code == EV_CONN_COMPLETE) {
			if (ev[3] != 0) {
				set_err("connection failed: HCI status 0x%02x", ev[3]);
				return -1;
			}
			connected_ok = 1;
			conn_add(ev + 6, NULL, (uint16_t)(ev[4] | ev[5] << 8));
			uint8_t ar[6];
			memcpy(ar, bd, 6);
			(void)hci_send(OP_AUTH_REQUESTED, ar, 6);
		} else if (code == EV_IO_CAP_REQ) {
			uint8_t rp[9];
			memcpy(rp, ev + 4, 6);
			rp[6] = 0x03;          /* NoInputNoOutput */
			rp[7] = 0x00;          /* no OOB data */
			rp[8] = 0x04;          /* dedicated bonding */
			(void)hci_send(OP_IO_CAP_REPLY, rp, sizeof(rp));
		} else if (code == EV_USER_CONF_REQ) {
			uint8_t rp[6];
			memcpy(rp, ev + 4, 6);
			(void)hci_send(OP_USER_CONF_REPLY, rp, 6);
		} else if (code == EV_LINK_KEY_REQ) {
			uint8_t rp[6];
			memcpy(rp, ev + 4, 6);
			(void)hci_send(OP_LINK_KEY_NEG_REPLY, rp, 6);
		} else if (code == EV_PIN_CODE_REQ) {
			uint8_t rp[23];
			memcpy(rp, ev + 4, 6);
			rp[6] = 4;
			memcpy(rp + 7, "0000", 4);
			memset(rp + 11, 0, 16 - 4);
			(void)hci_send(OP_PIN_REPLY, rp, 23);
		} else if (code == EV_AUTH_COMPLETE) {
			if (ev[3] == 0)
				auth_ok = 1;
			else
				set_err("authentication failed: HCI status 0x%02x", ev[3]);
			break;
		} else if (code == EV_DISCONN_COMPLETE) {
			conn_remove_handle((uint16_t)(ev[4] | ev[5] << 8));
			if (!auth_ok)
				break;
		}
	}
	if (!connected_ok) {
		set_err("connection timeout");
		return -1;
	}
	if (!auth_ok)
		return -1;
	return 0;
}

int bt_hal_get_connected_devices(bt_device_t *out, int max)
{
	int n = nconnected < max ? nconnected : max;
	if (n > 0 && out)
		memcpy(out, connected, sizeof(connected[0]) * n);
	return n;
}
