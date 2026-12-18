/* iot_link.c - link lifecycle shared by all transports.
 *
 * One link owns a transport socket/descriptor, the TX queue, the RX line
 * assembler and the log ring.  Transports implement connect/poll/write/close
 * and report progress through iot_link_mark_online()/iot_link_mark_error().
 */
#include <stdio.h>
#include <string.h>

#include "iot.h"

static struct iot_link g_links[IOT_MAX_LINKS];

static int backend_connect(struct iot_link *l, long long now)
{
	switch (l->transport) {
	case IOT_WIFI:
		return iot_wifi_connect(l, now);
	case IOT_BT_SPP:
	case IOT_BLE:
		return iot_bt_connect(l, now);
	case IOT_USB:
		return iot_usb_connect(l, now);
	default:
		return -1;
	}
}

static void backend_poll(struct iot_link *l, long long now)
{
	switch (l->transport) {
	case IOT_WIFI:
		iot_wifi_poll(l, now);
		break;
	case IOT_BT_SPP:
	case IOT_BLE:
		iot_bt_poll(l, now);
		break;
	case IOT_USB:
		iot_usb_poll(l, now);
		break;
	default:
		break;
	}
}

static int backend_write(struct iot_link *l, const uint8_t *buf, int len)
{
	switch (l->transport) {
	case IOT_WIFI:
		return iot_wifi_write(l, buf, len);
	case IOT_BT_SPP:
	case IOT_BLE:
		return iot_bt_write(l, buf, len);
	case IOT_USB:
		return iot_usb_write(l, buf, len);
	default:
		return -1;
	}
}

static void backend_close(struct iot_link *l)
{
	switch (l->transport) {
	case IOT_WIFI:
		iot_wifi_close(l);
		break;
	case IOT_BT_SPP:
	case IOT_BLE:
		iot_bt_close(l);
		break;
	case IOT_USB:
		iot_usb_close(l);
		break;
	default:
		break;
	}
}

void iot_link_reset(struct iot_link *l)
{
	if (!l)
		return;
	memset(l, 0, sizeof(*l));
	l->fd = -1;
	l->state = IOT_LINK_IDLE;
}

struct iot_link *iot_link_find(int transport, const char *address, int port,
			       int *slot_out)
{
	for (int i = 0; i < IOT_MAX_LINKS; i++) {
		struct iot_link *l = &g_links[i];
		if (!l->in_use)
			continue;
		if (l->transport == transport &&
		    (!strcmp(l->address, address ? address : "") || port == 0) &&
		    l->port == port) {
			if (slot_out)
				*slot_out = i;
			return l;
		}
	}
	return NULL;
}

struct iot_link *iot_link_start(const struct iot_device *dev, int eol,
				long long now)
{
	if (!dev)
		return NULL;
	int old = -1;
	struct iot_link *prev = iot_link_find(dev->transport, dev->address,
					      dev->port, &old);
	if (prev && prev->state != IOT_LINK_ERROR)
		iot_link_close(prev);

	struct iot_link *l = NULL;
	for (int i = 0; i < IOT_MAX_LINKS; i++)
		if (!g_links[i].in_use) {
			l = &g_links[i];
			break;
		}
	if (!l)
		return NULL;

	iot_link_reset(l);
	l->in_use = 1;
	l->transport = dev->transport;
	l->eol = eol;
	l->port = dev->port;
	l->model = dev->model;
	snprintf(l->name, sizeof(l->name), "%s",
		 dev->name[0] ? dev->name : dev->address);
	snprintf(l->address, sizeof(l->address), "%s", dev->address);
	l->state = IOT_LINK_CONNECTING;
	l->opened_ms = now;
	snprintf(l->status, sizeof(l->status), "Đang kết nối…");

	char msg[160];
	snprintf(msg, sizeof(msg), "Đang kết nối %s tới %s…",
		 iot_transport_short(dev->transport), dev->address);
	iot_log_push(l, IOT_LOG_INFO, msg);

	if (backend_connect(l, now) != 0) {
		if (l->state == IOT_LINK_CONNECTING)
			iot_link_mark_error(l, "Không mở được kết nối");
	} else if (l->state == IOT_LINK_ERROR) {
		/* backend failed synchronously and explained why */
	}
	return l;
}

void iot_link_close(struct iot_link *l)
{
	if (!l || !l->in_use)
		return;
	if (l->state == IOT_LINK_ONLINE || l->state == IOT_LINK_CONNECTING)
		iot_log_push(l, IOT_LOG_INFO, "Đã ngắt kết nối");
	backend_close(l);
	iot_link_reset(l);
}

/* Push queued TX bytes to the transport; -2 from write means "try later". */
static void flush_tx(struct iot_link *l)
{
	while (l->txlen > 0 && l->state == IOT_LINK_ONLINE) {
		int n = backend_write(l, (const uint8_t *)l->txbuf, l->txlen);
		if (n > 0) {
			if (n >= l->txlen) {
				l->txlen = 0;
			} else {
				memmove(l->txbuf, l->txbuf + n,
					(size_t)(l->txlen - n));
				l->txlen -= n;
			}
		} else if (n == -2) {
			break;
		} else {
			iot_link_mark_error(l, "Gửi dữ liệu thất bại");
			backend_close(l);
			break;
		}
	}
}

void iot_link_pump(struct iot_link *l, long long now)
{
	if (!l || !l->in_use)
		return;
	if (l->state == IOT_LINK_IDLE || l->state == IOT_LINK_ERROR)
		return;
	backend_poll(l, now);
	if (l->state == IOT_LINK_CONNECTING && now - l->opened_ms > 10000) {
		iot_link_mark_error(l, "Hết thời gian kết nối");
		backend_close(l);
		return;
	}
	if (l->state == IOT_LINK_ONLINE)
		flush_tx(l);
}

int iot_link_send_line(struct iot_link *l, const char *line)
{
	if (!l || !l->in_use || l->state != IOT_LINK_ONLINE)
		return -2;
	char out[IOT_TX_MAX];
	int n = iot_format_tx_line(l->eol, line, out, sizeof(out));
	if (n < 0)
		return -1;
	if (l->txlen + n > (int)sizeof(l->txbuf))
		return -1;
	memcpy(l->txbuf + l->txlen, out, (size_t)n);
	l->txlen += n;
	iot_log_push(l, IOT_LOG_TX, line ? line : "");
	flush_tx(l);
	return 0;
}

int iot_link_slot(const struct iot_link *l)
{
	if (!l)
		return -1;
	for (int i = 0; i < IOT_MAX_LINKS; i++)
		if (&g_links[i] == l)
			return i;
	return -1;
}

struct iot_link *iot_link_at(int slot)
{
	if (slot < 0 || slot >= IOT_MAX_LINKS)
		return NULL;
	return g_links[slot].in_use ? &g_links[slot] : NULL;
}
