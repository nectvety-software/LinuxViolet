/* iot_bt.c - Bluetooth transports for nova-iot.
 *
 * Two drivers live here, both talking to the kernel directly (no BlueZ
 * daemon, no D-Bus):
 *
 *   IOT_BT_SPP  classic SPP over an RFCOMM socket (ESP32, ESP32-S3 boards
 *               that expose SPP).  Uses the kernel BTPROTO_RFCOMM socket.
 *   IOT_BLE     BLE GATT central over the raw HCI socket: active LE scan,
 *               LE create connection, ATT MTU exchange, primary service /
 *               characteristic discovery and Write Command / Notification
 *               on the NovaIoT service FFE0 (RX FFE1, TX FFE2).
 *
 * Discovery (classic inquiry + LE scan) uses the same HCI channel as the
 * existing tools/bt/hal/qeaf_bt_hal.c.  On violet the WCN3990 controller
 * needs its firmware TLV loaded first; when hci0 is missing or the
 * firmware did not come up, every entry point fails with a readable
 * message that the UI shows (see docs/iot.md).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "iot.h"

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BTPROTO_HCI 1
#define BTPROTO_RFCOMM 3

#define HCIDEVUP   _IOW('H', 201, int)
#define HCIDEVDOWN _IOW('H', 202, int)

struct sockaddr_hci {
	sa_family_t hci_family;
	unsigned short hci_dev;
	unsigned short hci_channel;
};

struct sockaddr_rc {
	sa_family_t rc_family;
	uint8_t rc_bdaddr[6];
	uint8_t rc_channel;
};

#define HCI_CHANNEL_RAW 0

#define H4_CMD 0x01
#define H4_ACL 0x02
#define H4_EVT 0x04

/* HCI opcodes */
#define OP_INQUIRY         0x0401
#define OP_INQUIRY_CANCEL  0x0402
#define OP_DISCONNECT      0x0406
#define OP_LE_SCAN_PARAMS  0x200b
#define OP_LE_SCAN_ENABLE  0x200c
#define OP_LE_CREATE_CONN  0x200d

/* HCI events */
#define EV_INQUIRY_COMPLETE     0x01
#define EV_INQUIRY_RESULT       0x02
#define EV_CONN_COMPLETE        0x03
#define EV_DISCONN_COMPLETE     0x05
#define EV_CMD_COMPLETE         0x0e
#define EV_CMD_STATUS           0x0f
#define EV_EXT_INQUIRY_RESULT   0x2f
#define EV_LE_META              0x3e

#define LE_CONN_COMPLETE        0x01
#define LE_ADV_REPORT           0x02
#define LE_ENH_CONN_COMPLETE    0x0a

#define MAX_SCAN_DEV 24
#define BLE_ATT_MTU_WANT 247
#define BLE_STEP_TIMEOUT_MS 3000

/* ---------- state ---------- */

static int hci_fd = -1;
static int hci_dev = 0;
static char bt_err[128] = "";

static int scan_on, scan_classic, scan_ble, scan_classic_done;
static struct iot_device scan_devs[MAX_SCAN_DEV];
static int scan_ndevs;

enum ble_state {
	BLE_IDLE = 0,
	BLE_CONNECTING,
	BLE_MTU,
	BLE_DISC_SVC,
	BLE_DISC_CHR,
	BLE_DISC_CCCD,
	BLE_CCCD_WR,
	BLE_READY,
};

struct ble_ctx {
	int active;
	struct iot_link *link;
	int state;
	uint8_t peer[6];
	char peer_str[18];
	int peer_random;        /* address type tried last */
	uint16_t handle;
	uint16_t mtu;
	uint16_t svc_start, svc_end;
	uint16_t cand_start, cand_end;   /* fallback service */
	int found_svc;
	uint16_t iter;
	int req_count;
	uint16_t wr_handle, ntf_handle, cccd_handle;
	uint8_t wr_props;
	int wr_cmd;             /* use Write Command (no response) */
	int conn_retry;
	int retry_pending;
	long long step_ms;
};

static struct ble_ctx g_ble;

static void set_err(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(bt_err, sizeof(bt_err), fmt, ap);
	va_end(ap);
}

const char *iot_bt_last_error(void)
{
	return bt_err;
}

/* ---------- small helpers ---------- */

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)(v >> 8);
}

static int bt_addr_parse(const char *s, uint8_t out[6])
{
	unsigned v[6];
	if (!s || sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2],
			 &v[3], &v[4], &v[5]) != 6)
		return -1;
	for (int i = 0; i < 6; i++) {
		if (v[i] > 0xff)
			return -1;
		out[i] = (uint8_t)v[5 - i];   /* HCI order is little endian */
	}
	return 0;
}

static void bt_addr_str(const uint8_t *b, char *out, size_t len)
{
	snprintf(out, len, "%02X:%02X:%02X:%02X:%02X:%02X",
		 b[5], b[4], b[3], b[2], b[1], b[0]);
}

/* ---------- rfkill / power ---------- */

static int rfkill_state(int *soft, int *hard)
{
	int found = 0, s = 0, h = 0;
	for (int i = 0; i < 8; i++) {
		char dir[64], type[32] = "", path[96];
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
		f = fopen(path, "r");
		if (f) {
			if (fgetc(f) == '1')
				s = 1;
			fclose(f);
		}
		snprintf(path, sizeof(path), "%s/hard", dir);
		f = fopen(path, "r");
		if (f) {
			if (fgetc(f) == '1')
				h = 1;
			fclose(f);
		}
	}
	if (soft)
		*soft = s;
	if (hard)
		*hard = h;
	return found;
}

static void rfkill_unblock(void)
{
	for (int i = 0; i < 8; i++) {
		char dir[64], type[32] = "", path[96];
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
		snprintf(path, sizeof(path), "%s/soft", dir);
		f = fopen(path, "w");
		if (f) {
			fputc('0', f);
			fclose(f);
		}
	}
}

/* blocking control socket for HCIDEVUP: the ioctl may wait for firmware */
static int hci_devup(void)
{
	if (access("/sys/class/bluetooth/hci0", F_OK) != 0) {
		set_err("Không có bộ điều khiển Bluetooth (hci0)");
		return -1;
	}
	int ctl = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
	if (ctl < 0) {
		set_err("socket HCI: %s", strerror(errno));
		return -1;
	}
	if (ioctl(ctl, HCIDEVUP, hci_dev) < 0 && errno != EALREADY) {
		set_err("Bật hci%d thất bại: %s", hci_dev, strerror(errno));
		close(ctl);
		return -1;
	}
	close(ctl);
	return 0;
}

static int hci_open(void)
{
	if (hci_fd >= 0)
		return 0;
	if (access("/sys/class/bluetooth/hci0", F_OK) != 0) {
		set_err("Không có bộ điều khiển Bluetooth (hci0)");
		return -1;
	}
	int fd = socket(AF_BLUETOOTH,
			SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, BTPROTO_HCI);
	if (fd < 0) {
		set_err("socket HCI: %s", strerror(errno));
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

static void hci_close_if_idle(void)
{
	if (hci_fd >= 0 && !scan_on && !g_ble.active) {
		close(hci_fd);
		hci_fd = -1;
	}
}

int iot_bt_power_on(void)
{
	rfkill_unblock();
	return hci_devup();
}

static int hci_cmd(uint16_t op, const void *param, int plen)
{
	if (hci_open() != 0)
		return -1;
	uint8_t buf[300];
	if (plen < 0 || plen > (int)sizeof(buf) - 4)
		return -1;
	buf[0] = H4_CMD;
	buf[1] = (uint8_t)(op & 0xff);
	buf[2] = (uint8_t)(op >> 8);
	buf[3] = (uint8_t)plen;
	if (plen)
		memcpy(buf + 4, param, (size_t)plen);
	ssize_t n = write(hci_fd, buf, (size_t)(4 + plen));
	if (n != 4 + plen) {
		set_err("Gửi lệnh HCI 0x%04x thất bại: %s", op, strerror(errno));
		return -1;
	}
	return 0;
}

/* ---------- scan table ---------- */

static void scan_add(int transport, const char *addr, const char *name,
		     int rssi, int model, int port, const char *detail)
{
	for (int i = 0; i < scan_ndevs; i++) {
		struct iot_device *d = &scan_devs[i];
		if (d->transport != transport || strcmp(d->address, addr))
			continue;
		if (name && name[0] && strlen(name) > strlen(d->name))
			snprintf(d->name, sizeof(d->name), "%s", name);
		if (rssi < 0)
			d->rssi = rssi;
		if (d->model == IOT_M_UNKNOWN && model != IOT_M_UNKNOWN)
			d->model = model;
		if (detail && detail[0] && !d->detail[0])
			snprintf(d->detail, sizeof(d->detail), "%s", detail);
		return;
	}
	if (scan_ndevs >= MAX_SCAN_DEV)
		return;
	struct iot_device *d = &scan_devs[scan_ndevs++];
	memset(d, 0, sizeof(*d));
	d->transport = transport;
	snprintf(d->address, sizeof(d->address), "%s", addr);
	snprintf(d->name, sizeof(d->name), "%s",
		 name && name[0] ? name : addr);
	snprintf(d->detail, sizeof(d->detail), "%s",
		 detail && detail[0] ? detail : iot_transport_short(transport));
	d->rssi = rssi;
	d->model = model;
	d->port = port;
	d->saved = 0;
}

/* Parse a name out of EIR / advertising data (type 0x08/0x09). */
static int ad_name(const uint8_t *p, int len, char *out, int cap)
{
	int i = 0, found = 0;
	while (i < len) {
		int l = p[i];
		if (l == 0 || i + 1 + l > len)
			break;
		uint8_t type = p[i + 1];
		if ((type == 0x09 || type == 0x08) && l > 1) {
			int n = l - 1;
			if (n > cap - 1)
				n = cap - 1;
			memcpy(out, p + i + 2, (size_t)n);
			out[n] = 0;
			for (int k = 0; k < n; k++)
				if ((unsigned char)out[k] < 0x20)
					out[k] = ' ';
			found = 1;
			if (type == 0x09)
				break;
		}
		i += l + 1;
	}
	return found;
}

static void scan_on_event(const uint8_t *ev, int n)
{
	if (n < 3)
		return;
	uint8_t code = ev[1];
	if (code == EV_INQUIRY_RESULT && scan_classic) {
		int num = ev[3];
		for (int i = 0; i < num; i++) {
			const uint8_t *p = ev + 4 + i * 14;
			if (p + 14 > ev + n)
				break;
			char addr[18];
			bt_addr_str(p, addr, sizeof(addr));
			scan_add(IOT_BT_SPP, addr, NULL, 0, IOT_M_UNKNOWN,
				 IOT_DEFAULT_RFCOMM, "BT cổ điển · SPP");
		}
	} else if (code == EV_EXT_INQUIRY_RESULT && scan_classic) {
		/* Num_Responses(1) BD_ADDR(6) PSRM(1) Reserved(1)
		 * Class(3) Clock(2) RSSI(1) EIR(240) */
		if (n < 18)
			return;
		char addr[18];
		bt_addr_str(ev + 4, addr, sizeof(addr));
		int rssi = (int8_t)ev[17];
		char name[32] = "";
		int plen = ev[2];
		int eir_len = plen - 15;
		if (eir_len > 240)
			eir_len = 240;
		if (eir_len > 0 && 18 + eir_len <= n)
			ad_name(ev + 18, eir_len, name, sizeof(name));
		scan_add(IOT_BT_SPP, addr, name[0] ? name : NULL, rssi,
			 iot_model_from_name(name), IOT_DEFAULT_RFCOMM,
			 "BT cổ điển · SPP");
	} else if (code == EV_LE_META && n >= 5 && ev[3] == LE_ADV_REPORT) {
		int num = ev[4];
		int off = 5;
		for (int i = 0; i < num && off + 10 <= n; i++) {
			int evt_type = ev[off];
			/* addr_type at off+1, addr at off+2..7 */
			int dlen = ev[off + 8];
			if (off + 9 + dlen + 1 > n)
				break;
			const uint8_t *data = ev + off + 9;
			int rssi = (int8_t)ev[off + 9 + dlen];
			struct iot_adv_info ai;
			iot_ble_parse_adv(data, dlen, &ai);
			char addr[18];
			bt_addr_str(ev + off + 2, addr, sizeof(addr));
			/* connectable advertising only: ADV_IND, ADV_DIRECT_IND,
			 * SCAN_RSP (merges the name into the ADV_IND entry) */
			if (scan_ble && (evt_type == 0x00 || evt_type == 0x01 ||
					 evt_type == 0x04)) {
				int model = iot_model_from_name(ai.name);
				char detail[48] = "BLE";
				if (ai.has_service_ffe0)
					snprintf(detail, sizeof(detail),
						 "BLE · dịch vụ FFE0");
				const char *nm = ai.name[0] ? ai.name : NULL;
				if (!nm && ai.has_service_ffe0)
					nm = "NovaIoT BLE";
				scan_add(IOT_BLE, addr, nm, rssi, model, 0,
					 detail);
			}
			off += 10 + dlen;
		}
	}
}

/* ---------- BLE central ---------- */

static int ble_send_att(const uint8_t *att, int len)
{
	if (hci_fd < 0 || g_ble.handle == 0)
		return -1;
	uint8_t pkt[600];
	int n = iot_hci_build_acl(pkt, (int)sizeof(pkt), g_ble.handle, att, len);
	if (n < 0)
		return -1;
	ssize_t w = write(hci_fd, pkt, (size_t)n);
	if (w != n) {
		set_err("Ghi ACL thất bại: %s", strerror(errno));
		return -1;
	}
	return 0;
}

static void ble_fail(struct iot_link *l, const char *msg)
{
	if (l)
		iot_link_mark_error(l, msg);
	if (g_ble.handle && hci_fd >= 0) {
		uint8_t p[3];
		put16(p, g_ble.handle);
		p[2] = 0x13;    /* remote user terminated connection */
		(void)hci_cmd(OP_DISCONNECT, p, 3);
	}
	g_ble.active = 0;
	g_ble.state = BLE_IDLE;
	g_ble.link = NULL;
	hci_close_if_idle();
}

static void ble_send_create_conn(const uint8_t *peer, int random, long long now)
{
	uint8_t p[25];
	memset(p, 0, sizeof(p));
	put16(p + 0, 0x0060);   /* scan interval 60 ms */
	put16(p + 2, 0x0060);   /* scan window 60 ms   */
	p[4] = 0x00;            /* initiator filter: address */
	p[5] = (uint8_t)(random ? 1 : 0);
	memcpy(p + 6, peer, 6);
	p[12] = 0x00;           /* own address type: public */
	put16(p + 13, 0x0018);  /* conn interval min 30 ms */
	put16(p + 15, 0x0028);  /* conn interval max 50 ms */
	put16(p + 17, 0x0000);  /* latency */
	put16(p + 19, 0x01f4);  /* supervision timeout 5 s */
	put16(p + 21, 0x0000);  /* CE length min */
	put16(p + 23, 0x0000);  /* CE length max */
	uint8_t off[2] = { 0x00, 0x00 };
	(void)hci_cmd(OP_LE_SCAN_ENABLE, off, 2);
	(void)hci_cmd(OP_LE_CREATE_CONN, p, sizeof(p));
	g_ble.step_ms = now;
}

static void ble_start_svc_disc(void)
{
	uint8_t att[8];
	g_ble.state = BLE_DISC_SVC;
	g_ble.iter = 0x0001;
	g_ble.req_count = 0;
	g_ble.found_svc = 0;
	g_ble.svc_start = g_ble.svc_end = 0;
	g_ble.cand_start = g_ble.cand_end = 0;
	g_ble.wr_handle = g_ble.ntf_handle = g_ble.cccd_handle = 0;
	int n = iot_att_encode_read_by_group(att, 0x0001, 0xffff);
	ble_send_att(att, n);
}

static void ble_start_chr_disc(void)
{
	uint8_t att[8];
	g_ble.state = BLE_DISC_CHR;
	g_ble.iter = g_ble.svc_start;
	g_ble.req_count = 0;
	int n = iot_att_encode_read_by_type(att, g_ble.svc_start, g_ble.svc_end,
					    0x2803);
	ble_send_att(att, n);
}

static void ble_start_cccd_disc(void)
{
	uint8_t att[6];
	g_ble.state = BLE_DISC_CCCD;
	g_ble.iter = (uint16_t)(g_ble.ntf_handle + 1);
	uint16_t end = (uint16_t)(g_ble.ntf_handle + 4);
	if (end > g_ble.svc_end)
		end = g_ble.svc_end;
	int n = iot_att_encode_find_info(att, g_ble.iter, end);
	ble_send_att(att, n);
}

static void ble_cccd_write(struct iot_link *l, long long now)
{
	(void)l;
	uint8_t v[2] = { 0x01, 0x00 };   /* notifications enabled */
	uint8_t att[8];
	int n = iot_att_encode_write_req(att, g_ble.cccd_handle, v, 2);
	g_ble.state = BLE_CCCD_WR;
	g_ble.step_ms = now;
	ble_send_att(att, n);
}

static void ble_finish_chars(struct iot_link *l, long long now)
{
	if (!g_ble.wr_handle) {
		ble_fail(l, "BLE: không tìm thấy đặc trưng ghi (FFE1)");
		return;
	}
	if (g_ble.ntf_handle && g_ble.cccd_handle == 0) {
		ble_start_cccd_disc();
		return;
	}
	if (g_ble.cccd_handle) {
		ble_cccd_write(l, now);
		return;
	}
	g_ble.state = BLE_READY;
	g_ble.active = 1;
	iot_link_mark_online(l, now);
	char msg[128];
	snprintf(msg, sizeof(msg),
		 "BLE GATT sẵn sàng · ghi 0x%04X%s · thông báo 0x%04X · MTU %u",
		 g_ble.wr_handle, g_ble.wr_cmd ? " (cmd)" : "",
		 g_ble.ntf_handle, g_ble.mtu);
	iot_log_push(l, IOT_LOG_INFO, msg);
}

static int ble_pick_service_ready(void)
{
	if (g_ble.svc_start)
		return 1;
	if (g_ble.cand_start) {
		g_ble.svc_start = g_ble.cand_start;
		g_ble.svc_end = g_ble.cand_end;
		return 1;
	}
	return 0;
}

static void ble_on_att(struct iot_link *l, const uint8_t *att, int len,
		      long long now)
{
	uint8_t op = att[0];

	if (op == IOT_ATT_OP_NOTIFY || op == IOT_ATT_OP_INDICATE) {
		uint16_t handle = 0;
		const uint8_t *val = NULL;
		int vlen = 0;
		if (iot_att_parse_notify(att, len, &handle, &val, &vlen)) {
			if (vlen > 0)
				iot_link_rx_bytes(l, (const char *)val, vlen);
			if (op == IOT_ATT_OP_INDICATE) {
				uint8_t cf[2];
				int n = iot_att_encode_confirm(cf);
				ble_send_att(cf, n);
			}
		}
		return;
	}
	if (op == IOT_ATT_OP_ERROR_RSP) {
		uint16_t req = 0, handle = 0;
		uint8_t code = 0;
		(void)iot_att_parse_error(att, len, &req, &handle, &code);
		switch (g_ble.state) {
		case BLE_MTU:
			ble_start_svc_disc();
			break;
		case BLE_DISC_SVC:
			if (ble_pick_service_ready()) {
				ble_start_chr_disc();
				g_ble.step_ms = now;
			} else {
				ble_fail(l, "BLE: không tìm thấy dịch vụ GATT");
			}
			break;
		case BLE_DISC_CHR:
			ble_finish_chars(l, now);
			break;
		case BLE_DISC_CCCD:
			g_ble.cccd_handle = 0;
			g_ble.state = BLE_READY;
			g_ble.active = 1;
			iot_link_mark_online(l, now);
			iot_log_push(l, IOT_LOG_INFO,
				     "BLE GATT sẵn sàng (không bật được thông báo)");
			break;
		case BLE_CCCD_WR:
			ble_finish_chars(l, now);
			break;
		default:
			break;
		}
		return;
	}
	if (op == IOT_ATT_OP_MTU_RSP) {
		if (g_ble.state == BLE_MTU && len >= 3) {
			uint16_t m = le16(att + 1);
			if (m >= 23 && m < BLE_ATT_MTU_WANT)
				g_ble.mtu = m;
			ble_start_svc_disc();
			g_ble.step_ms = now;
		}
		return;
	}
	if (op == IOT_ATT_OP_READ_BY_GROUP_RSP &&
	    g_ble.state == BLE_DISC_SVC) {
		struct iot_att_group g[8];
		int ng = iot_att_parse_groups(att, len, g, 8);
		int last_end = 0;
		for (int i = 0; i < ng; i++) {
			if (g[i].uuid == IOT_BLE_SVC_NOVA &&
			    !g_ble.svc_start) {
				g_ble.svc_start = g[i].start;
				g_ble.svc_end = g[i].end;
			} else if (g[i].uuid != 0x1800 && g[i].uuid != 0x1801 &&
				   !g_ble.cand_start) {
				g_ble.cand_start = g[i].start;
				g_ble.cand_end = g[i].end;
			}
			last_end = g[i].end;
		}
		g_ble.req_count++;
		if (ng == 0 || last_end >= 0xffff || g_ble.req_count >= 16 ||
		    last_end + 1 <= g_ble.iter) {
			if (ble_pick_service_ready()) {
				ble_start_chr_disc();
				g_ble.step_ms = now;
			} else {
				ble_fail(l, "BLE: không tìm thấy dịch vụ GATT");
			}
			return;
		}
		g_ble.iter = (uint16_t)(last_end + 1);
		uint8_t req[8];
		int n = iot_att_encode_read_by_group(req, g_ble.iter, 0xffff);
		g_ble.step_ms = now;
		ble_send_att(req, n);
		return;
	}
	if (op == IOT_ATT_OP_READ_BY_TYPE_RSP && g_ble.state == BLE_DISC_CHR) {
		struct iot_att_char c[12];
		int nc = iot_att_parse_chars(att, len, c, 12);
		int last_decl = 0;
		for (int i = 0; i < nc; i++) {
			uint8_t p = c[i].props;
			if (c[i].uuid == IOT_BLE_CHR_RX && !g_ble.wr_handle) {
				g_ble.wr_handle = c[i].value_handle;
				g_ble.wr_props = p;
				/* prefer Write Without Response when offered */
				g_ble.wr_cmd = (p & 0x04) ? 1
					       : ((p & 0x08) ? 0 : 1);
			} else if (c[i].uuid == IOT_BLE_CHR_TX &&
				   !g_ble.ntf_handle) {
				g_ble.ntf_handle = c[i].value_handle;
			} else if (!g_ble.wr_handle && (p & 0x0c) &&
				   c[i].uuid != 0) {
				g_ble.wr_handle = c[i].value_handle;
				g_ble.wr_props = p;
				g_ble.wr_cmd = (p & 0x04) ? 1 : 0;
			}
			if (!g_ble.ntf_handle && (p & 0x30) && c[i].uuid != 0) {
				/* kept as fallback via separate pass below */
			}
			last_decl = c[i].decl_handle;
		}
		/* explicit second pass: fallback notify characteristic */
		if (!g_ble.ntf_handle) {
			for (int i = 0; i < nc; i++) {
				if ((c[i].props & 0x30) && c[i].uuid != 0 &&
				    c[i].value_handle != g_ble.wr_handle) {
					g_ble.ntf_handle = c[i].value_handle;
					break;
				}
			}
		}
		g_ble.req_count++;
		if (nc == 0 || last_decl >= g_ble.svc_end ||
		    g_ble.req_count >= 16 || last_decl + 1 <= g_ble.iter) {
			ble_finish_chars(l, now);
			return;
		}
		g_ble.iter = (uint16_t)(last_decl + 1);
		uint8_t req[8];
		int n = iot_att_encode_read_by_type(req, g_ble.iter,
						    g_ble.svc_end, 0x2803);
		g_ble.step_ms = now;
		ble_send_att(req, n);
		return;
	}
	if (op == IOT_ATT_OP_FIND_INFO_RSP && g_ble.state == BLE_DISC_CCCD) {
		int fmt = len >= 2 ? att[1] : 0;
		int found = 0;
		if (fmt == 1) {
			for (int off = 2; off + 4 <= len; off += 4) {
				uint16_t h = le16(att + off);
				uint16_t u = le16(att + off + 2);
				if (u == IOT_BLE_CCCD_UUID) {
					g_ble.cccd_handle = h;
					found = 1;
					break;
				}
			}
		}
		if (found)
			ble_cccd_write(l, now);
		else
			ble_finish_chars(l, now);
		return;
	}
	if (op == IOT_ATT_OP_WRITE_RSP && g_ble.state == BLE_CCCD_WR) {
		g_ble.state = BLE_READY;
		g_ble.active = 1;
		iot_link_mark_online(l, now);
		char msg[128];
		snprintf(msg, sizeof(msg),
			 "BLE GATT sẵn sàng · ghi 0x%04X%s · thông báo 0x%04X · MTU %u",
			 g_ble.wr_handle, g_ble.wr_cmd ? " (cmd)" : "",
			 g_ble.ntf_handle, g_ble.mtu);
		iot_log_push(l, IOT_LOG_INFO, msg);
		return;
	}
}

static void ble_on_event(const uint8_t *ev, int n, long long now)
{
	if (n < 4 || !g_ble.active)
		return;
	uint8_t code = ev[1];
	struct iot_link *l = g_ble.link;
	if (code == EV_LE_META) {
		uint8_t sub = ev[3];
		if (sub == LE_CONN_COMPLETE || sub == LE_ENH_CONN_COMPLETE) {
			if (g_ble.state != BLE_CONNECTING || n < 12)
				return;
			uint8_t status = ev[4];
			if (status != 0) {
				if ((status == 0x3e || status == 0x3b) &&
				    !g_ble.peer_random) {
					/* retry with a random peer address */
					g_ble.peer_random = 1;
					ble_send_create_conn(g_ble.peer, 1, now);
					return;
				}
				char msg[96];
				snprintf(msg, sizeof(msg),
					 "Không kết nối được BLE (mã 0x%02x)",
					 status);
				ble_fail(l, msg);
				return;
			}
			g_ble.handle = le16(ev + 5);
			g_ble.mtu = 23;
			g_ble.state = BLE_MTU;
			g_ble.step_ms = now;
			uint8_t att[4];
			int an = iot_att_encode_mtu_req(att, BLE_ATT_MTU_WANT);
			ble_send_att(att, an);
		}
		return;
	}
	if (code == EV_DISCONN_COMPLETE && n >= 6) {
		uint16_t h = le16(ev + 4);
		if (g_ble.handle && h == g_ble.handle && l) {
			g_ble.handle = 0;
			ble_fail(l, "Thiết bị BLE đã ngắt kết nối");
		}
		return;
	}
	if (code == EV_CMD_COMPLETE && n >= 7) {
		uint16_t op = le16(ev + 4);
		uint8_t status = ev[6];
		if (op == OP_LE_CREATE_CONN && status != 0 &&
		    g_ble.state == BLE_CONNECTING && l) {
			char msg[96];
			snprintf(msg, sizeof(msg),
				 "Không tạo được kết nối BLE (mã 0x%02x)",
				 status);
			ble_fail(l, msg);
		}
		return;
	}
	if (code == EV_CMD_STATUS && n >= 7) {
		uint16_t op = le16(ev + 5);
		uint8_t status = ev[3];
		if (op == OP_LE_CREATE_CONN && status != 0 &&
		    g_ble.state == BLE_CONNECTING) {
			if (status == 0x0c && !g_ble.retry_pending &&
			    !g_ble.conn_retry) {
				/* Scan Enable off raced the command; try once more */
				g_ble.conn_retry = 1;
				g_ble.retry_pending = 1;
				g_ble.step_ms = now;
			} else if (l) {
				char msg[96];
				snprintf(msg, sizeof(msg),
					 "BLE từ chối lệnh tạo kết nối (mã 0x%02x)",
					 status);
				ble_fail(l, msg);
			}
		}
		return;
	}
	if (code == H4_ACL) {
		uint16_t h = 0;
		const uint8_t *att = NULL;
		int alen = 0;
		if (!iot_hci_parse_acl(ev, n, &h, &att, &alen))
			return;
		if (h != g_ble.handle || !l)
			return;
		if (alen > 0)
			ble_on_att(l, att, alen, now);
	}
}

static void ble_tick(long long now)
{
	if (!g_ble.active)
		return;
	struct iot_link *l = g_ble.link;
	if (g_ble.state == BLE_CONNECTING) {
		if (g_ble.retry_pending &&
		    now - g_ble.step_ms >= 200) {
			g_ble.retry_pending = 0;
			ble_send_create_conn(g_ble.peer, g_ble.peer_random, now);
		}
		return;
	}
	if (g_ble.state == BLE_READY || !l)
		return;
	if (now - g_ble.step_ms > BLE_STEP_TIMEOUT_MS) {
		if (g_ble.state == BLE_MTU) {
			ble_start_svc_disc();
			g_ble.step_ms = now;
		} else if (g_ble.state == BLE_DISC_SVC) {
			if (ble_pick_service_ready()) {
				ble_start_chr_disc();
				g_ble.step_ms = now;
			} else {
				ble_fail(l, "BLE: thiết bị không phản hồi GATT");
			}
		} else if (g_ble.state == BLE_DISC_CHR) {
			ble_finish_chars(l, now);
			if (g_ble.state == BLE_DISC_CHR || g_ble.state == BLE_MTU)
				g_ble.step_ms = now;
		} else if (g_ble.state == BLE_DISC_CCCD) {
			g_ble.cccd_handle = 0;
			ble_finish_chars(l, now);
		} else if (g_ble.state == BLE_CCCD_WR) {
			ble_fail(l, "BLE: không bật được thông báo");
		}
	}
}

static int ble_start(struct iot_link *l, long long now)
{
	if (g_ble.active)
		ble_fail(g_ble.link, "Đã thay bằng kết nối BLE mới");
	uint8_t peer[6];
	if (bt_addr_parse(l->address, peer) != 0) {
		iot_link_mark_error(l, "Địa chỉ MAC không hợp lệ");
		return -1;
	}
	if (iot_bt_power_on() != 0) {
		iot_link_mark_error(l, bt_err[0] ? bt_err
						 : "Bluetooth chưa sẵn sàng");
		return -1;
	}
	if (scan_on)
		iot_bt_scan_end();
	if (hci_open() != 0) {
		iot_link_mark_error(l, bt_err[0] ? bt_err
						 : "Không mở được HCI");
		return -1;
	}
	memset(&g_ble, 0, sizeof(g_ble));
	g_ble.active = 1;
	g_ble.link = l;
	g_ble.state = BLE_CONNECTING;
	memcpy(g_ble.peer, peer, 6);
	bt_addr_str(peer, g_ble.peer_str, sizeof(g_ble.peer_str));
	g_ble.step_ms = now;
	l->fd = -1;
	l->priv = &g_ble;
	ble_send_create_conn(peer, 0, now);
	return 0;
}

/* ---------- HCI event pump ---------- */

static void hci_drain(long long now)
{
	if (hci_fd < 0)
		return;
	uint8_t pkt[600];
	for (int guard = 0; guard < 64; guard++) {
		ssize_t n = read(hci_fd, pkt, sizeof(pkt));
		if (n <= 1)
			break;
		if (pkt[0] == H4_EVT) {
			if (scan_on)
				scan_on_event(pkt, (int)n);
			if (g_ble.active)
				ble_on_event(pkt, (int)n, now);
		} else if (pkt[0] == H4_ACL) {
			if (g_ble.active)
				ble_on_event(pkt, (int)n, now);
		}
	}
}

/* ---------- classic SPP over RFCOMM ---------- */

static int rfcomm_start(struct iot_link *l, long long now)
{
	uint8_t bd[6];
	if (bt_addr_parse(l->address, bd) != 0) {
		iot_link_mark_error(l, "Địa chỉ MAC không hợp lệ");
		return -1;
	}
	if (iot_bt_power_on() != 0) {
		iot_link_mark_error(l, bt_err[0] ? bt_err
						 : "Bluetooth chưa sẵn sàng");
		return -1;
	}
	int fd = socket(AF_BLUETOOTH,
			SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC,
			BTPROTO_RFCOMM);
	if (fd < 0) {
		iot_link_mark_error(l, "RFCOMM không khả dụng (thiếu driver?)");
		return -1;
	}
	struct sockaddr_rc sa;
	memset(&sa, 0, sizeof(sa));
	sa.rc_family = AF_BLUETOOTH;
	memcpy(sa.rc_bdaddr, bd, 6);
	sa.rc_channel = (uint8_t)(l->port > 0 ? l->port : IOT_DEFAULT_RFCOMM);
	l->fd = fd;
	int rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
	if (rc == 0) {
		iot_link_mark_online(l, now);
		return 0;
	}
	if (errno == EINPROGRESS)
		return 0;
	int e = errno;
	close(fd);
	l->fd = -1;
	char msg[96];
	snprintf(msg, sizeof(msg), "Không kết nối SPP được (lỗi %d)", e);
	iot_link_mark_error(l, msg);
	return -1;
}

static void rfcomm_poll(struct iot_link *l, long long now)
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
		char msg[96];
		snprintf(msg, sizeof(msg), "Không kết nối SPP được (lỗi %d)", err);
		iot_link_mark_error(l, msg);
		return;
	}
	if (l->state != IOT_LINK_ONLINE)
		return;
	char buf[512];
	for (;;) {
		ssize_t n = read(l->fd, buf, sizeof(buf));
		if (n > 0) {
			l->last_rx_ms = now;
			iot_link_rx_bytes(l, buf, (int)n);
			continue;
		}
		if (n == 0) {
			close(l->fd);
			l->fd = -1;
			iot_link_mark_error(l, "Thiết bị đã đóng kết nối SPP");
			return;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			return;
		close(l->fd);
		l->fd = -1;
		iot_link_mark_error(l, "Mất kết nối SPP");
		return;
	}
}

/* ---------- public driver entry points ---------- */

int iot_bt_connect(struct iot_link *l, long long now)
{
	if (l->transport == IOT_BLE)
		return ble_start(l, now);
	if (l->transport == IOT_BT_SPP)
		return rfcomm_start(l, now);
	iot_link_mark_error(l, "Kiểu Bluetooth không hỗ trợ");
	return -1;
}

void iot_bt_poll(struct iot_link *l, long long now)
{
	if (l->transport == IOT_BT_SPP) {
		rfcomm_poll(l, now);
		return;
	}
	if (l->transport == IOT_BLE) {
		if (g_ble.active && g_ble.link == l) {
			hci_drain(now);
			ble_tick(now);
		}
	}
}

int iot_bt_write(struct iot_link *l, const uint8_t *buf, int len)
{
	if (l->transport == IOT_BT_SPP) {
		if (l->fd < 0)
			return -1;
		ssize_t n = send(l->fd, buf, (size_t)len, MSG_NOSIGNAL);
		if (n > 0)
			return (int)n;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return -2;
		return -1;
	}
	/* BLE: chunk into Write Command / Write Request PDUs */
	if (g_ble.state != BLE_READY || !g_ble.wr_handle)
		return -1;
	int chunk = (int)g_ble.mtu - 3;
	if (chunk < 1)
		chunk = 1;
	if (chunk > 244)
		chunk = 244;
	int sent = 0;
	while (sent < len) {
		int n = len - sent;
		if (n > chunk)
			n = chunk;
		uint8_t att[256];
		int alen = g_ble.wr_cmd
			? iot_att_encode_write_cmd(att, g_ble.wr_handle,
						   buf + sent, n)
			: iot_att_encode_write_req(att, g_ble.wr_handle,
						   buf + sent, n);
		if (ble_send_att(att, alen) != 0)
			return -1;
		sent += n;
	}
	return sent;
}

void iot_bt_close(struct iot_link *l)
{
	if (l->transport == IOT_BLE) {
		if (g_ble.active && g_ble.link == l) {
			if (g_ble.handle && hci_fd >= 0) {
				uint8_t p[3];
				put16(p, g_ble.handle);
				p[2] = 0x13;
				(void)hci_cmd(OP_DISCONNECT, p, 3);
			}
			g_ble.active = 0;
			g_ble.state = BLE_IDLE;
			g_ble.link = NULL;
			g_ble.handle = 0;
		}
		l->priv = NULL;
		hci_close_if_idle();
		return;
	}
	if (l->fd >= 0)
		close(l->fd);
	l->fd = -1;
}

int iot_bt_scan_begin(int want_classic, int want_ble)
{
	if (g_ble.active) {
		set_err("Đang kết nối BLE");
		return -1;
	}
	if (iot_bt_power_on() != 0)
		return -1;
	if (hci_open() != 0) {
		if (!bt_err[0])
			set_err("Không mở được HCI");
		return -1;
	}
	scan_ndevs = 0;
	scan_on = 1;
	scan_classic = want_classic;
	scan_ble = want_ble;
	scan_classic_done = !want_classic;
	bt_err[0] = 0;
	if (want_classic) {
		uint8_t inq[5] = { 0x33, 0x8b, 0x9e, 0x05, 0x00 };
		if (hci_cmd(OP_INQUIRY, inq, sizeof(inq)) != 0) {
			iot_bt_scan_end();
			return -1;
		}
	}
	if (want_ble) {
		/* active scan, 60 ms interval/window, public, no filter */
		uint8_t esp[7] = { 0x01, 0x60, 0x00, 0x60, 0x00, 0x00, 0x00 };
		uint8_t een[2] = { 0x01, 0x00 };
		if (hci_cmd(OP_LE_SCAN_PARAMS, esp, sizeof(esp)) != 0 ||
		    hci_cmd(OP_LE_SCAN_ENABLE, een, sizeof(een)) != 0) {
			iot_bt_scan_end();
			return -1;
		}
	}
	return 0;
}

int iot_bt_scan_poll(struct iot_device *out, int max, int *count,
		     long long now)
{
	if (!scan_on || !out || !count)
		return 0;
	hci_drain(now);
	int added = 0;
	for (int i = 0; i < scan_ndevs; i++) {
		struct iot_device *d = &scan_devs[i];
		int found = -1;
		for (int k = 0; k < *count; k++) {
			if (out[k].transport == d->transport &&
			    !strcmp(out[k].address, d->address)) {
				found = k;
				break;
			}
		}
		if (found >= 0) {
			struct iot_device *o = &out[found];
			if (strlen(d->name) > strlen(o->name) &&
			    strcmp(o->name, o->address))
				snprintf(o->name, sizeof(o->name), "%s", d->name);
			if (d->rssi < 0)
				o->rssi = d->rssi;
			if (o->model == IOT_M_UNKNOWN && d->model != IOT_M_UNKNOWN)
				o->model = d->model;
			if (d->detail[0] && strcmp(o->detail, d->detail))
				snprintf(o->detail, sizeof(o->detail), "%s",
					 d->detail);
			o->port = d->port;
			continue;
		}
		if (*count >= max)
			continue;
		out[*count] = *d;
		(*count)++;
		added++;
	}
	return added;
}

int iot_bt_scan_active(void)
{
	return scan_on;
}

void iot_bt_scan_end(void)
{
	if (scan_on) {
		if (hci_fd >= 0) {
			if (scan_ble) {
				uint8_t off[2] = { 0x00, 0x00 };
				(void)hci_cmd(OP_LE_SCAN_ENABLE, off, 2);
			}
			if (scan_classic && !scan_classic_done)
				(void)hci_cmd(OP_INQUIRY_CANCEL, NULL, 0);
		}
		scan_on = 0;
	}
	hci_close_if_idle();
}

int iot_bt_diag(char *state, int scap, int *hci_present, int *rfkill_soft,
		int *rfkill_hard)
{
	int present = access("/sys/class/bluetooth/hci0", F_OK) == 0;
	int soft = 0, hard = 0;
	rfkill_state(&soft, &hard);
	if (hci_present)
		*hci_present = present;
	if (rfkill_soft)
		*rfkill_soft = soft;
	if (rfkill_hard)
		*rfkill_hard = hard;
	if (state && scap > 0) {
		if (!present)
			snprintf(state, (size_t)scap,
				 "Không có hci0 (driver/firmware WCN3990 chưa nạp)");
		else if (hard)
			snprintf(state, (size_t)scap,
				 "Bị chặn bởi công tắc rfkill (hard)");
		else if (soft)
			snprintf(state, (size_t)scap,
				 "Đang tắt (rfkill soft)");
		else
			snprintf(state, (size_t)scap,
				 "hci0 hiện diện · có thể thử quét");
	}
	return present ? 0 : -1;
}
