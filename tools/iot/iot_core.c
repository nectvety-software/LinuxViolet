/* iot_core.c - pure helpers for nova-iot (no I/O beyond files passed in).
 *
 * Model database, NovaIoT/1 discovery packet codec, device persistence,
 * log ring and line framing.  Kept free of sockets/termios so the same code
 * can be exercised by the host unit tests (tests/iot_unit.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iot.h"

/* ---------- model database ---------- */

static const struct iot_model_info MODELS[] = {
	{ IOT_M_UNKNOWN, "Không xác định", "—", 0, 0, 0, 0 },
	{ IOT_M_ESP32, "ESP32", "Xtensa LX6 2 nhân · 240 MHz",
	  1, 1, 1, 0 },
	{ IOT_M_ESP32S3, "ESP32-S3", "Xtensa LX7 2 nhân · 240 MHz",
	  1, 0, 1, 1 },
	{ IOT_M_ESP32C6, "ESP32-C6", "RISC-V 1 nhân · 160 MHz · Wi-Fi 6",
	  1, 0, 1, 1 },
};

const struct iot_model_info *iot_model_info(int model)
{
	for (unsigned i = 0; i < sizeof(MODELS) / sizeof(MODELS[0]); i++)
		if (MODELS[i].id == model)
			return &MODELS[i];
	return &MODELS[0];
}

int iot_model_from_name(const char *s)
{
	if (!s)
		return IOT_M_UNKNOWN;
	/* Order matters: match the longer names before plain "ESP32". */
	if (strstr(s, "ESP32-S3") || strstr(s, "esp32-s3") ||
	    strstr(s, "ESP32S3") || strstr(s, "esp32s3"))
		return IOT_M_ESP32S3;
	if (strstr(s, "ESP32-C6") || strstr(s, "esp32-c6") ||
	    strstr(s, "ESP32C6") || strstr(s, "esp32c6"))
		return IOT_M_ESP32C6;
	if (strstr(s, "ESP32") || strstr(s, "esp32"))
		return IOT_M_ESP32;
	return IOT_M_UNKNOWN;
}

const char *iot_transport_name(int t)
{
	switch (t) {
	case IOT_WIFI: return "Wi-Fi";
	case IOT_BT_SPP: return "Bluetooth SPP";
	case IOT_BLE: return "Bluetooth LE";
	case IOT_USB: return "USB Type-C";
	default: return "?";
	}
}

const char *iot_transport_short(int t)
{
	switch (t) {
	case IOT_WIFI: return "Wi-Fi";
	case IOT_BT_SPP: return "BT SPP";
	case IOT_BLE: return "BLE";
	case IOT_USB: return "USB-C";
	default: return "?";
	}
}

/* ---------- discovery packet ---------- */

int iot_format_discover(char *buf, int cap)
{
	static const char msg[] = "NOVA-IOT/1 DISCOVER\n";
	if (cap < (int)sizeof(msg))
		return -1;
	memcpy(buf, msg, sizeof(msg));
	return (int)sizeof(msg) - 1;
}

/* key=value field inside [p, end); copies value into out. */
static int field(const char *p, const char *end, const char *key,
		 char *out, int cap)
{
	int klen = (int)strlen(key);
	while (p < end) {
		while (p < end && (*p == ' ' || *p == '\t'))
			p++;
		const char *e = p;
		while (e < end && *e != ' ' && *e != '\t')
			e++;
		if (e - p > klen && !strncmp(p, key, (size_t)klen) &&
		    p[klen] == '=') {
			int n = (int)(e - p - klen - 1);
			if (n > cap - 1)
				n = cap - 1;
			memcpy(out, p + klen + 1, (size_t)n);
			out[n] = 0;
			return 1;
		}
		p = e;
	}
	return 0;
}

int iot_parse_hello(const char *pkt, int len, struct iot_device *dev)
{
	if (!pkt || len <= 0 || !dev)
		return 0;
	static const char prefix[] = "NOVA-IOT/1 HELLO";
	int plen = (int)sizeof(prefix) - 1;
	if (len < plen || strncmp(pkt, prefix, (size_t)plen) != 0)
		return 0;

	memset(dev, 0, sizeof(*dev));
	dev->port = IOT_DEFAULT_TCP_PORT;
	dev->model = IOT_M_UNKNOWN;

	const char *p = pkt + plen;
	const char *end = pkt + len;
	char v[IOT_DEV_ADDR];

	if (field(p, end, "name", dev->name, sizeof(dev->name))) {
		/* keep the name printable, no line breaks */
		for (char *c = dev->name; *c; c++)
			if (*c == '\n' || *c == '\r' || *c == '|')
				*c = ' ';
	}
	if (field(p, end, "ip", dev->address, sizeof(dev->address))) {
		/* address from the packet; the caller may replace it with the
		 * datagram source address when they differ (NAT/soft-AP) */
	}
	if (field(p, end, "model", v, sizeof(v)))
		dev->model = iot_model_from_name(v);
	if (field(p, end, "port", v, sizeof(v))) {
		int port = atoi(v);
		if (port > 0 && port < 65536)
			dev->port = port;
	}
	if (field(p, end, "fw", v, sizeof(v)))
		snprintf(dev->detail, sizeof(dev->detail), "fw %.64s", v);
	if (!dev->name[0]) {
		if (field(p, end, "mac", v, sizeof(v)))
			snprintf(dev->name, sizeof(dev->name), "NovaIoT %.38s", v);
		else
			snprintf(dev->name, sizeof(dev->name), "NovaIoT");
	}
	return 1;
}

/* ---------- persistence ---------- */

static const char *transport_token(int t)
{
	switch (t) {
	case IOT_WIFI: return "wifi";
	case IOT_BT_SPP: return "spp";
	case IOT_BLE: return "ble";
	case IOT_USB: return "usb";
	default: return "wifi";
	}
}

static int transport_from_token(const char *s)
{
	if (!strcmp(s, "wifi")) return IOT_WIFI;
	if (!strcmp(s, "spp")) return IOT_BT_SPP;
	if (!strcmp(s, "ble")) return IOT_BLE;
	if (!strcmp(s, "usb")) return IOT_USB;
	return -1;
}

/* Copy src into dst, replacing the field separator and line breaks. */
static void clean_field(char *dst, int cap, const char *src)
{
	int i = 0;
	for (; src && src[i] && i < cap - 1; i++) {
		char c = src[i];
		if (c == '|' || c == '\n' || c == '\r')
			c = ' ';
		dst[i] = c;
	}
	dst[i] = 0;
	while (i > 0 && dst[i - 1] == ' ')
		dst[--i] = 0;
}

int iot_devices_load(const char *path, struct iot_device *out, int max)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	int n = 0;
	char line[512];
	while (n < max && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!line[0] || line[0] == '#')
			continue;
		/* transport|name|address|port|model|detail */
		char *part[6] = { 0 };
		int np = 0;
		char *p = line;
		while (np < 6) {
			part[np++] = p;
			char *bar = strchr(p, '|');
			if (!bar)
				break;
			*bar = 0;
			p = bar + 1;
		}
		if (np < 5)
			continue;
		int t = transport_from_token(part[0]);
		if (t < 0 || !part[2][0])
			continue;
		struct iot_device *d = &out[n];
		memset(d, 0, sizeof(*d));
		d->transport = t;
		snprintf(d->name, sizeof(d->name), "%s", part[1]);
		snprintf(d->address, sizeof(d->address), "%s", part[2]);
		d->port = atoi(part[3]);
		if (d->port <= 0)
			d->port = t == IOT_USB ? IOT_DEFAULT_BAUD
				  : t == IOT_BT_SPP ? IOT_DEFAULT_RFCOMM
				  : IOT_DEFAULT_TCP_PORT;
		d->model = atoi(part[4]);
		if (d->model < IOT_M_UNKNOWN || d->model > IOT_M_ESP32C6)
			d->model = IOT_M_UNKNOWN;
		if (np >= 6)
			snprintf(d->detail, sizeof(d->detail), "%s", part[5]);
		if (!d->name[0])
			snprintf(d->name, sizeof(d->name), "%.47s", d->address);
		d->saved = 1;
		n++;
	}
	fclose(f);
	return n;
}

int iot_devices_save(const char *path, const struct iot_device *devs, int n)
{
	char tmp[300];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	int written = 0;
	for (int i = 0; i < n; i++) {
		const struct iot_device *d = &devs[i];
		if (!d->saved)
			continue;
		char nm[IOT_DEV_NAME], ad[IOT_DEV_ADDR], de[IOT_DEV_DETAIL];
		clean_field(nm, sizeof(nm), d->name);
		clean_field(ad, sizeof(ad), d->address);
		clean_field(de, sizeof(de), d->detail);
		fprintf(f, "%s|%s|%s|%d|%d|%s\n", transport_token(d->transport),
			nm, ad, d->port, d->model, de);
		written++;
	}
	fflush(f);
	int bad = ferror(f);
	fclose(f);
	if (bad) {
		remove(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0)
		return -1;
	return written;
}

int iot_settings_load(const char *path, int *eol)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	char line[128];
	int got = -1;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "eol=", 4)) {
			int v = atoi(line + 4);
			if (v >= IOT_EOL_LF && v <= IOT_EOL_CR)
				got = v;
		}
	}
	fclose(f);
	if (got >= 0 && eol)
		*eol = got;
	return got;
}

int iot_settings_save(const char *path, int eol)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return -1;
	fprintf(f, "eol=%d\n", eol);
	fclose(f);
	return 0;
}

/* ---------- log ring ---------- */

static void copy_utf8(char *dst, int cap, const char *src)
{
	if (cap <= 0)
		return;
	snprintf(dst, (size_t)cap, "%s", src);
	/* do not leave a split UTF-8 sequence at the cut */
	int n = (int)strlen(dst);
	if ((int)strlen(src) <= n)
		return;
	/* drop trailing continuation bytes, then an incomplete lead byte */
	while (n > 0 && ((unsigned char)dst[n - 1] & 0xC0) == 0x80)
		n--;
	if (n > 0 && ((unsigned char)dst[n - 1] & 0xC0) == 0xC0)
		n--;
	dst[n] = 0;
}

void iot_log_push(struct iot_link *l, int dir, const char *text)
{
	if (!l)
		return;
	int idx = l->log_count % IOT_LOG_LINES;
	l->log[idx].dir = (uint8_t)dir;
	copy_utf8(l->log[idx].text, IOT_LOG_TEXT, text ? text : "");
	l->log_count++;
}

int iot_log_at(const struct iot_link *l, int back, int *dir, char *out, int cap)
{
	if (!l || back < 0 || back >= l->log_count || back >= IOT_LOG_LINES)
		return -1;
	int idx = (l->log_count - 1 - back) % IOT_LOG_LINES;
	if (dir)
		*dir = l->log[idx].dir;
	if (out && cap > 0)
		snprintf(out, (size_t)cap, "%s", l->log[idx].text);
	return 0;
}

int iot_format_tx_line(int eol, const char *line, char *dst, int cap)
{
	static const char *EOL[] = { "\n", "\r\n", "\r" };
	if (eol < IOT_EOL_LF || eol > IOT_EOL_CR)
		eol = IOT_EOL_LF;
	int n = snprintf(dst, (size_t)cap, "%s%s", line ? line : "", EOL[eol]);
	if (n < 0 || n >= cap)
		return -1;
	return n;
}

void iot_link_rx_bytes(struct iot_link *l, const char *data, int len)
{
	if (!l || !data || len <= 0)
		return;
	l->rx_bytes += len;
	for (int i = 0; i < len; i++) {
		char c = data[i];
		if (c == '\n') {
			if (l->rxlen > 0 && l->rxbuf[l->rxlen - 1] == '\r')
				l->rxlen--;
			if (l->rxlen > 0) {
				l->rxbuf[l->rxlen] = 0;
				iot_log_push(l, IOT_LOG_RX, l->rxbuf);
			}
			l->rxlen = 0;
		} else if (l->rxlen < IOT_LINE_MAX - 1) {
			l->rxbuf[l->rxlen++] = c;
		} else {
			/* overlong line: flush what we have as one entry */
			l->rxbuf[l->rxlen] = 0;
			iot_log_push(l, IOT_LOG_RX, l->rxbuf);
			l->rxlen = 0;
			if (c != '\r')
				l->rxbuf[l->rxlen++] = c;
		}
	}
}

void iot_link_mark_online(struct iot_link *l, long long now)
{
	if (!l)
		return;
	l->state = IOT_LINK_ONLINE;
	l->connected_ms = now;
	snprintf(l->status, sizeof(l->status), "Đã kết nối");
	char msg[128];
	snprintf(msg, sizeof(msg), "Đã kết nối %s (%s)",
		 l->name[0] ? l->name : l->address, iot_transport_short(l->transport));
	iot_log_push(l, IOT_LOG_INFO, msg);
}

void iot_link_mark_error(struct iot_link *l, const char *msg)
{
	if (!l)
		return;
	l->state = IOT_LINK_ERROR;
	snprintf(l->status, sizeof(l->status), "%s",
		 msg && msg[0] ? msg : "Lỗi kết nối");
	iot_log_push(l, IOT_LOG_ERR, l->status);
}
