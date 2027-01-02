/* nova-iot - NovaLinux IoT console for ESP32 / ESP32-S3 / ESP32-C6.
 *
 * One app for the three ways an ESP32 board reaches the phone:
 *   Wi-Fi      UDP discovery on :4210 + TCP console (port 4210 by default)
 *   Bluetooth  classic SPP over RFCOMM + BLE GATT (service FFE0)
 *   USB Type-C CDC-ACM / USB-UART bridge on ttyACM* / ttyUSB* (8N1)
 *
 * Screens: device list (filter chips + scan + manual add), console
 * (status, connect/disconnect, save, resize/delete, USB reset, EOL
 * selector, line log, command input on the shared keyboard), add-device
 * form and diagnostics (Wi-Fi, Bluetooth, USB, wire protocol, models).
 *
 * The transport code lives in iot_core.c / iot_link.c / iot_wifi.c /
 * iot_bt.c / iot_usb.c; this file is only the touch UI.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>

#ifdef _WIN32
/* The host preview harness compiles this file with MinGW, which has no
 * POSIX suspend helpers; device builds use the real calls. */
#ifndef SIGSTOP
#define SIGSTOP 19
#endif
static void sys_sync(void) {}
static void sys_sleep_ms(int ms) { (void)ms; }
static void sys_exit(int code) { exit(code); }
#else
static void sys_sync(void) { sync(); }
static void sys_sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }
static void sys_exit(int code) { _exit(code); }
#endif

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "nova-kb-voice.h"
#include "nova-clipboard.h"
#include "iot.h"

#define MAX_DEVS        24
#define CARD_H          78      /* dp */
#define CARD_GAP        10
#define APP_BAR_H       46
#define TABS_H          38
#define FILTER_CHIP_H   34
#define ACTION_H        46

#define KB_VI_PATH      "/opt/state/kb_vi"
#define DBG_DIR         "/opt/state/debug"

enum { V_DEVICES, V_DIAG, V_CONSOLE, V_ADD };
enum { F_ADDR = 0, F_PORT = 1, F_NAME = 2 };

/* ---------- layout state ---------- */

static int ui_u, margin, sbh, gbot;
static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int vtext(int band_y, int band_h, int s)
{
	return band_y + (band_h - 16 * s) / 2;
}

static void text_cx(int cx, int y, int s, uint32_t rgb, const char *t)
{
	nv_text(cx - nv_textw(s, t) / 2, y, s, rgb, t);
}

/* Fit `src` into `maxw` pixels at text scale s: clip UTF-8 safely, then
 * trim and add an ellipsis when it still does not fit. */
static void trunc_to(char *buf, int bufsz, int s, int maxw, const char *src)
{
	if (bufsz <= 0)
		return;
	if (!src)
		src = "";
	if (maxw < 0)
		maxw = 0;
	snprintf(buf, (size_t)bufsz, "%s", src);
	int n = (int)strlen(buf);
	if ((int)strlen(src) > n) {
		/* the byte cut may have split a multi-byte sequence */
		while (n > 0 && ((unsigned char)buf[n - 1] & 0xC0) == 0x80)
			n--;
		if (n > 0 && (unsigned char)buf[n - 1] >= 0xC0)
			n--;
		buf[n] = 0;
	}
	if (nv_textw(s, buf) <= maxw)
		return;
	const char *dots = "...";
	int limit = maxw - nv_textw(s, dots);
	if (limit < 0)
		limit = 0;
	while (n > 0) {
		buf[n] = 0;
		if (nv_textw(s, buf) <= limit)
			break;
		n--;
		while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80)
			n--;
	}
	buf[n] = 0;
	int bl = (int)strlen(buf);
	int dl = (int)strlen(dots);
	if (bl + dl < bufsz)
		memcpy(buf + bl, dots, (size_t)dl + 1);
}

/* Keep the tail of `src` (newest typed characters) inside maxw. */
static void tail_fit(const char *src, int s, int maxw, char *out, int cap)
{
	int n = (int)strlen(src);
	int start = 0;
	while (start < n) {
		if (nv_textw(s, src + start) <= maxw)
			break;
		unsigned char c = (unsigned char)src[start];
		start += c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
	}
	snprintf(out, (size_t)cap, "%s", src + start);
}

static void app_str(char *out, int cap, const char *s)
{
	size_t l = strlen(out);
	if (l + 1 < (size_t)cap)
		snprintf(out + l, (size_t)cap - l, "%s", s);
}

/* ---------- toast ---------- */

static char toast_msg[160];
static long long toast_until;

static void toast(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(toast_msg, sizeof(toast_msg), fmt, ap);
	va_end(ap);
	toast_until = now_ms() + 2600;
}

/* ---------- persistent state ---------- */

static struct iot_device devs[MAX_DEVS];
static int ndevs;
static int dev_scroll;
static int diag_scroll;
static int diag_content_h;
static int filter = -1;         /* -1 all, IOT_WIFI, 2 = Bluetooth, IOT_USB */
static int g_eol = IOT_EOL_LF;
static int view = V_DEVICES;
static int running = 1;
static int cur_dev = -1;

static char state_dir[200] = "/opt/state";
static char dev_path[260] = "/opt/state/iot_devices";
static char set_path[260] = "/opt/state/iot_settings";

static void init_paths(void)
{
	const char *env = getenv("NOVA_IOT_STATE_DIR");
	if (env && *env)
		snprintf(state_dir, sizeof(state_dir), "%s", env);
	snprintf(dev_path, sizeof(dev_path), "%s/iot_devices", state_dir);
	snprintf(set_path, sizeof(set_path), "%s/iot_settings", state_dir);
}

static void load_state(void)
{
	int n = iot_devices_load(dev_path, devs, MAX_DEVS);
	ndevs = n > 0 ? n : 0;
	if (ndevs > MAX_DEVS)
		ndevs = MAX_DEVS;
	g_eol = IOT_EOL_LF;
	iot_settings_load(set_path, &g_eol);
	if (g_eol < IOT_EOL_LF || g_eol > IOT_EOL_CR)
		g_eol = IOT_EOL_LF;
}

/* ---------- shared keyboard state ---------- */

static int kb_open, kb_page, kb_shift, kb_vi;
static int kb_clip_open, kb_clip_offset;
static int kb_sel_all;              /* field-wide selection (clipboard panel) */
static struct kb_geo kb_g;
static struct kb_telex tl;

static void save_kb_vi(void)
{
	FILE *f = fopen(KB_VI_PATH, "w");
	if (!f)
		return;
	fprintf(f, "%d\n", kb_vi);
	fclose(f);
}

static void kb_open_for_input(void)
{
	kb_open = 1;
	kb_page = 0;
	kb_shift = 0;
	kb_clip_open = 0;
	kb_clip_offset = 0;
	kb_telex_end(&tl);
}

static void kb_close(void)
{
	kb_open = 0;
	kb_clip_open = 0;
	kb_telex_end(&tl);
}

/* ---------- device list helpers ---------- */

static int dev_matches(const struct iot_device *d)
{
	if (filter < 0)
		return 1;
	if (filter == 2)
		return d->transport == IOT_BT_SPP || d->transport == IOT_BLE;
	return d->transport == filter;
}

static int visible_count(void)
{
	int n = 0;
	for (int i = 0; i < ndevs; i++)
		if (dev_matches(&devs[i]))
			n++;
	return n;
}

static int visible_index(int k)
{
	int n = 0;
	for (int i = 0; i < ndevs; i++) {
		if (!dev_matches(&devs[i]))
			continue;
		if (n == k)
			return i;
		n++;
	}
	return -1;
}

static unsigned transport_cp(int t)
{
	switch (t) {
	case IOT_WIFI: return 0xE63E;    /* wifi */
	case IOT_BT_SPP:
	case IOT_BLE: return 0xE1A7;     /* bluetooth */
	case IOT_USB: return 0xE1E0;     /* usb */
	default: return 0xE322;          /* memory */
	}
}

static uint32_t transport_hue(int t)
{
	switch (t) {
	case IOT_WIFI: return nv_theme()->info;
	case IOT_BT_SPP:
	case IOT_BLE: return 0x5b8cff;
	case IOT_USB: return 0x9a6bff;
	default: return NV_DIM;
	}
}

static void device_addr_port(const struct iot_device *d, char *out, int cap)
{
	if (d->transport == IOT_WIFI)
		snprintf(out, (size_t)cap, "%s:%d", d->address, d->port);
	else if (d->transport == IOT_BT_SPP)
		snprintf(out, (size_t)cap, "%s · kênh %d", d->address, d->port);
	else if (d->transport == IOT_USB)
		snprintf(out, (size_t)cap, "%s · %d", d->address, d->port);
	else
		snprintf(out, (size_t)cap, "%s", d->address);
}

static void device_sub(const struct iot_device *d, char *out, int cap)
{
	char ap[160];
	device_addr_port(d, ap, sizeof(ap));
	if (d->detail[0])
		snprintf(out, (size_t)cap, "%s · %s", ap, d->detail);
	else
		snprintf(out, (size_t)cap, "%s", ap);
}

/* ---------- USB hot-plug refresh ---------- */

static int usb_refresh(void)
{
	struct iot_device tmp[MAX_DEVS];
	int n = iot_usb_enumerate(tmp, MAX_DEVS);
	int changed = 0;
	for (int i = 0; i < n; i++)
		tmp[i].saved = 0;
	for (int k = 0; k < ndevs;) {
		struct iot_device *d = &devs[k];
		if (d->transport != IOT_USB) {
			k++;
			continue;
		}
		int found = -1;
		for (int i = 0; i < n; i++)
			if (!strcmp(tmp[i].address, d->address)) {
				found = i;
				break;
			}
		if (found < 0) {
			if (d->saved) {
				k++;
				continue;
			}
			/* unplugged and not saved: drop the record */
			if (cur_dev == k) {
				if (view == V_CONSOLE)
					view = V_DEVICES;
				cur_dev = -1;
			} else if (cur_dev > k) {
				cur_dev--;
			}
			memmove(&devs[k], &devs[k + 1],
				(size_t)(ndevs - k - 1) * sizeof(devs[0]));
			ndevs--;
			changed = 1;
			continue;
		}
		struct iot_device *t = &tmp[found];
		if (!d->saved) {
			if (strcmp(d->name, t->name)) {
				snprintf(d->name, sizeof(d->name), "%s", t->name);
				changed = 1;
			}
			if (strcmp(d->detail, t->detail)) {
				snprintf(d->detail, sizeof(d->detail), "%s",
					 t->detail);
				changed = 1;
			}
			if (d->model != t->model) {
				d->model = t->model;
				changed = 1;
			}
			d->port = t->port;
		} else {
			if (!d->detail[0] && t->detail[0]) {
				snprintf(d->detail, sizeof(d->detail), "%s",
					 t->detail);
				changed = 1;
			}
			if (d->model == IOT_M_UNKNOWN && t->model != IOT_M_UNKNOWN) {
				d->model = t->model;
				changed = 1;
			}
		}
		t->address[0] = 0;      /* consumed */
		k++;
	}
	for (int i = 0; i < n; i++) {
		if (!tmp[i].address[0] || ndevs >= MAX_DEVS)
			continue;
		devs[ndevs++] = tmp[i];
		changed = 1;
	}
	return changed;
}

/* ---------- scanning ---------- */

static int scanning;
static int scan_wifi_ok, scan_bt_ok;
static int scan_found;
static long long scan_end_ms, last_scan_redraw, last_usb_ms;
static char scan_note[110];

static void scan_stop(int announce)
{
	if (!scanning)
		return;
	if (scan_wifi_ok)
		iot_wifi_scan_end();
	if (scan_bt_ok)
		iot_bt_scan_end();
	scanning = 0;
	scan_wifi_ok = scan_bt_ok = 0;
	if (announce) {
		if (scan_found > 0)
			toast("Tìm thấy %d thiết bị mới", scan_found);
		else
			toast("Không tìm thấy thiết bị mới");
	}
}

static void scan_start(void)
{
	if (scanning)
		return;
	scan_wifi_ok = iot_wifi_scan_begin() == 0;
	scan_bt_ok = iot_bt_scan_begin(1, 1) == 0;
	scan_note[0] = 0;
	if (!scan_bt_ok) {
		const char *e = iot_bt_last_error();
		snprintf(scan_note, sizeof(scan_note), "Bluetooth: %s",
			 e && e[0] ? e : "không khả dụng");
	} else if (!scan_wifi_ok) {
		snprintf(scan_note, sizeof(scan_note),
			 "Wi-Fi: không mở được cổng quảng bá UDP");
	}
	scanning = 1;
	scan_found = 0;
	scan_end_ms = now_ms() + 12000;
	last_scan_redraw = 0;
	usb_refresh();
	toast("Đang quét Wi-Fi, Bluetooth và USB-C…");
}

/* ---------- console actions ---------- */

static struct iot_link *cur_link(int *slot_out)
{
	if (slot_out)
		*slot_out = -1;
	if (cur_dev < 0 || cur_dev >= ndevs)
		return NULL;
	const struct iot_device *d = &devs[cur_dev];
	for (int i = 0; i < IOT_MAX_LINKS; i++) {
		struct iot_link *l = iot_link_at(i);
		if (!l)
			continue;
		if (l->transport == d->transport &&
		    !strcmp(l->address, d->address) && l->port == d->port) {
			if (slot_out)
				*slot_out = i;
			return l;
		}
	}
	return NULL;
}

static int count_free_slots(void)
{
	int n = 0;
	for (int i = 0; i < IOT_MAX_LINKS; i++)
		if (!iot_link_at(i))
			n++;
	return n;
}

/* All slots busy: close the oldest idle/error link that is not the one
 * the console is showing. */
static void recycle_link_slot(void)
{
	int viewed = -1;
	cur_link(&viewed);
	struct iot_link *pick = NULL;
	for (int i = 0; i < IOT_MAX_LINKS; i++) {
		struct iot_link *l = iot_link_at(i);
		if (!l || i == viewed || l->state == IOT_LINK_ONLINE)
			continue;
		if (!pick || l->opened_ms < pick->opened_ms)
			pick = l;
	}
	if (!pick) {
		for (int i = 0; i < IOT_MAX_LINKS; i++) {
			struct iot_link *l = iot_link_at(i);
			if (l && i != viewed) {
				pick = l;
				break;
			}
		}
	}
	if (pick)
		iot_link_close(pick);
}

static void toggle_connect(void)
{
	if (cur_dev < 0 || cur_dev >= ndevs)
		return;
	struct iot_device *d = &devs[cur_dev];
	struct iot_link *l = cur_link(NULL);
	if (l && (l->state == IOT_LINK_ONLINE ||
		  l->state == IOT_LINK_CONNECTING)) {
		iot_link_close(l);
		toast("Đã ngắt kết nối");
		return;
	}
	if (l && l->state == IOT_LINK_ERROR) {
		/* retry in the same slot with a fresh log */
		iot_link_close(l);
		l = NULL;
	}
	if (count_free_slots() == 0)
		recycle_link_slot();
	if (!iot_link_start(d, g_eol, now_ms())) {
		toast("Hết chỗ kết nối — hãy ngắt bớt phiên khác");
		return;
	}
	toast("Đang kết nối %s…", d->name[0] ? d->name : d->address);
}

static void toggle_saved(void)
{
	if (cur_dev < 0 || cur_dev >= ndevs)
		return;
	struct iot_device *d = &devs[cur_dev];
	int ns = !d->saved;
	d->saved = ns;
	if (iot_devices_save(dev_path, devs, ndevs) != 0) {
		d->saved = !ns;
		toast("Không ghi được tệp thiết bị");
		return;
	}
	toast(ns ? "Đã lưu thiết bị" : "Đã bỏ lưu thiết bị");
}

static void reset_usb(void)
{
	struct iot_link *l = cur_link(NULL);
	if (!l || l->state != IOT_LINK_ONLINE || l->transport != IOT_USB) {
		toast("Chưa kết nối USB");
		return;
	}
	if (iot_usb_reset(l) == 0)
		toast("Đã phát xung reset (DTR/RTS)");
	else
		toast("Không reset được cổng nối tiếp");
}

static void delete_cur(void)
{
	if (cur_dev < 0 || cur_dev >= ndevs)
		return;
	struct iot_link *l = cur_link(NULL);
	if (l)
		iot_link_close(l);
	int was_saved = devs[cur_dev].saved;
	memmove(&devs[cur_dev], &devs[cur_dev + 1],
		(size_t)(ndevs - cur_dev - 1) * sizeof(devs[0]));
	ndevs--;
	cur_dev = -1;
	view = V_DEVICES;
	kb_close();
	if (was_saved && iot_devices_save(dev_path, devs, ndevs) != 0)
		toast("Đã xoá nhưng không ghi được tệp");
	else
		toast("Đã xoá thiết bị");
}

/* ---------- text fields + keyboard ---------- */

static char cmd_text[241];
static int cmd_len;

struct edit_field {
	char *buf;
	int *len;
	int cap;
	int vi;                 /* Telex applies to this field */
	void (*on_enter)(void);
};

static void f_addc(struct edit_field *f, char c)
{
	if (*f->len < f->cap - 1) {
		f->buf[(*f->len)++] = c;
		f->buf[*f->len] = 0;
	}
}

static void field_insert_text(struct edit_field *f, const char *s)
{
	if (!f || !s)
		return;
	kb_telex_end(&tl);
	for (; *s; s++) {
		char c = *s;
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		f_addc(f, c);
	}
}

static void cmd_send(void);

static struct edit_field field_cmd(void)
{
	struct edit_field f;
	f.buf = cmd_text;
	f.len = &cmd_len;
	f.cap = (int)sizeof(cmd_text);
	f.vi = 0;
	f.on_enter = cmd_send;
	return f;
}

static void add_enter_addr(void);
static void add_enter_port(void);
static void add_enter_name(void);

static char add_addr[IOT_DEV_ADDR];
static int add_addr_len;
static char add_port[16];
static int add_port_len;
static char add_name[IOT_DEV_NAME];
static int add_name_len;
static int add_transport = IOT_WIFI;
static int add_focus = -1;

static struct edit_field add_field(int slot)
{
	struct edit_field f;
	memset(&f, 0, sizeof(f));
	if (slot == F_ADDR) {
		f.buf = add_addr;
		f.len = &add_addr_len;
		f.cap = (int)sizeof(add_addr);
		f.vi = 0;
		f.on_enter = add_enter_addr;
	} else if (slot == F_PORT) {
		f.buf = add_port;
		f.len = &add_port_len;
		f.cap = (int)sizeof(add_port);
		f.vi = 0;
		f.on_enter = add_enter_port;
	} else {
		f.buf = add_name;
		f.len = &add_name_len;
		f.cap = (int)sizeof(add_name);
		f.vi = 1;
		f.on_enter = add_enter_name;
	}
	return f;
}

static struct edit_field *active_field(struct edit_field *storage)
{
	if (view == V_CONSOLE) {
		*storage = field_cmd();
		return storage;
	}
	if (view == V_ADD && add_focus >= 0) {
		*storage = add_field(add_focus);
		return storage;
	}
	return NULL;
}

static void field_key(struct edit_field *f, const struct kb_key *k)
{
	if (!f || !k)
		return;
	switch (k->code) {
	case K_CHAR: {
		char c = k->label[0];
		if (kb_shift && c >= 'a' && c <= 'z') {
			c = (char)(c - 32);
			kb_shift = 0;
		}
		if (f->vi && kb_vi && c >= 'a' && c <= 'z') {
			kb_telex_key(&tl, f->buf, f->len, f->cap, c);
		} else {
			kb_telex_end(&tl);
			f_addc(f, c);
		}
		break;
	}
	case K_SHIFT:
		kb_shift = !kb_shift;
		break;
	case K_BACK:
		if (f->vi && kb_vi) {
			kb_telex_backspace(&tl, f->buf, f->len, f->cap);
		} else {
			kb_telex_end(&tl);
			if (*f->len > 0) {
				int n = *f->len;
				do {
					n--;
				} while (n > 0 &&
					 ((unsigned char)f->buf[n] & 0xC0) == 0x80);
				f->buf[n] = 0;
				*f->len = n;
			}
		}
		break;
	case K_PAGE:
		kb_page = !kb_page;
		break;
	case K_LANG:
		kb_vi = !kb_vi;
		save_kb_vi();
		kb_telex_end(&tl);
		toast(kb_vi ? "Telex: tiếng Việt bật" : "Telex: tiếng Việt tắt");
		break;
	case K_SPACE:
		kb_telex_end(&tl);
		f_addc(f, ' ');
		break;
	case K_ENTER:
		kb_telex_end(&tl);
		if (f->on_enter)
			f->on_enter();
		break;
	default:
		break;
	}
}

/* Consume a tap inside the shared keyboard area. Returns 1 when the tap
 * belonged to the keyboard. */
static int kb_tap(int x, int y)
{
	kb_layout(kb_page, dp(24), 1, &kb_g);
	if (y < kb_g.y)
		return 0;
	struct edit_field fs;
	struct edit_field *f = active_field(&fs);
	if (kb_clip_open) {
		int rows = kb_clip_rows(&kb_g);
		int r = kb_clip_tap(&kb_g, kb_clip_offset, x, y);
		if (r >= 0) {
			char payload[512];
			if (f && kb_clip_payload(r, payload, sizeof(payload)) == 0)
				field_insert_text(f, payload);
			kb_clip_open = 0;
		} else if (r == KB_CLIP_PREV) {
			kb_clip_offset = kb_clip_offset > rows
				? kb_clip_offset - rows : 0;
		} else if (r == KB_CLIP_NEXT) {
			if (kb_clip_offset + rows < kb_clip_total())
				kb_clip_offset += rows;
		} else if (r == KB_CLIP_CLOSE) {
			kb_clip_open = 0;
		} else if (r == KB_CLIP_SELALL) {
			/* caret is always the end here (append-only fields);
			 * keep the panel open so Copy / Cut / Paste follow */
			if (f)
				kb_edit_apply(r, f->buf, f->len, f->cap,
					      f->len, &kb_sel_all);
		} else if (r == KB_CLIP_COPY || r == KB_CLIP_CUT ||
			   r == KB_CLIP_PASTE) {
			if (f)
				kb_edit_apply(r, f->buf, f->len, f->cap,
					      f->len, &kb_sel_all);
			kb_clip_open = 0;
		}
		return 1;
	}
	if (kb_panel_tap(&kb_g, x, y)) {
		char ins[512];
		while (kb_panel_take_text(ins, sizeof(ins))) {
			if (!(view == V_ADD && add_focus == F_PORT) && f)
				field_insert_text(f, ins);
		}
		return 1;
	}
	int tool = kb_tool_hit(&kb_g, x, y);
	if (tool >= 0) {
		if (tool == 5) {
			kb_clip_open = 1;
			kb_clip_offset = 0;
		} else if (tool == 6) {
			if (view == V_ADD && add_focus == F_PORT) {
				toast("Không dùng giọng nói cho ô số");
			} else {
				int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
				if (vr < 0)
					toast("Thiếu nova-kb-voice hoặc không mở được mic");
				else if (vr == 1)
					toast("Đang nghe… chạm mic để dừng");
			}
		}
		return 1;
	}
	const struct kb_key *k = kb_hit(&kb_g, kb_page, x, y);
	if (k && f)
		field_key(f, k);
	return 1;
}

static void draw_kb_panel(void)
{
	kb_layout(kb_page, dp(24), 1, &kb_g);
	nv_fill(0, kb_g.y, W(), kb_g.h, NV_BG);
	if (kb_clip_open) {
		kb_clip_draw(&kb_g, kb_clip_offset);
		return;
	}
	kb_draw_toolbar(&kb_g, NULL);
	kb_draw(&kb_g, kb_page, kb_shift, kb_vi ? 1 : 0, NULL);
}

/* ---------- geometry ---------- */

static int appbar_y(void) { return sbh + dp(4); }
static int appbar_h(void) { return dp(APP_BAR_H); }
static int tabs_y(void) { return appbar_y() + appbar_h() + dp(6); }
static int tabs_h(void) { return dp(TABS_H); }
static int content_top(void) { return tabs_y() + tabs_h() + dp(10); }

static void tab_rect(int i, int *x, int *y, int *w, int *h)
{
	int gap = dp(8);
	int bw = (W() - 2 * margin - gap) / 2;
	*x = margin + i * (bw + gap);
	*y = tabs_y();
	*w = bw;
	*h = tabs_h();
}

/* devices view */
static int dev_chips_y(void) { return content_top(); }
static int dev_chips_h(void) { return dp(FILTER_CHIP_H); }
static int dev_actions_y(void) { return dev_chips_y() + dev_chips_h() + dp(10); }
static int dev_actions_h(void) { return dp(ACTION_H); }
static int dev_note_y(void) { return dev_actions_y() + dev_actions_h() + dp(4); }
static int dev_note_h(void)
{
	return (scanning && scan_note[0]) ? dp(22) : 0;
}
static int list_top(void)
{
	return dev_actions_y() + dev_actions_h() + dp(8) + dev_note_h();
}
static int list_bottom(void) { return H() - gbot - dp(4); }

static void scan_btn_rect(int *x, int *y, int *w, int *h)
{
	*x = margin;
	*y = dev_actions_y();
	*h = dev_actions_h();
	*w = W() - 2 * margin - dp(46) - dp(10);
}

static void add_btn_rect(int *x, int *y, int *w, int *h)
{
	*h = dev_actions_h();
	*w = dp(46);
	*y = dev_actions_y();
	*x = W() - margin - *w;
}

/* console view */
static int con_info_y(void) { return appbar_y() + appbar_h() + dp(2); }
static int con_info_h(void) { return dp(26); }
static int con_act_y(void) { return con_info_y() + con_info_h() + dp(8); }
static int con_act_h(void) { return dp(ACTION_H); }
static int con_status_y(void) { return con_act_y() + con_act_h() + dp(10); }
static int con_status_h(void) { return dp(24); }
static int con_eol_y(void) { return con_status_y() + con_status_h() + dp(6); }
static int con_eol_h(void) { return dp(30); }
static int con_log_top(void) { return con_eol_y() + con_eol_h() + dp(10); }
static int input_h(void) { return dp(46); }
static int input_y(void)
{
	if (kb_open) {
		kb_layout(kb_page, dp(24), 1, &kb_g);
		return kb_g.y - dp(52);
	}
	return list_bottom() - input_h();
}
static int con_log_bottom(void) { return input_y() - dp(8); }

/* add view */
#define ADD_CHIP_H 34
static int add_chips_y(void) { return content_top(); }
static int add_chips_h(void) { return dp(ADD_CHIP_H); }
static int add_hint_y(void) { return add_chips_y() + add_chips_h() + dp(4); }
static int add_hint_h(void) { return dp(20); }
static int add_rows_base(void) { return add_hint_y() + add_hint_h() + dp(6); }
static int add_row_y(int row) { return add_rows_base() + row * dp(72); }
static int add_box_y(int row) { return add_row_y(row) + dp(18); }
static int add_box_h(void) { return dp(48); }
static int add_row_count(void) { return add_transport == IOT_BLE ? 2 : 3; }
static int add_buttons_y(void)
{
	return add_row_y(add_row_count() - 1) + dp(74) + dp(4);
}
static int add_buttons_h(void) { return dp(46); }

/* diag view */
static int diag_bottom(void) { return H() - gbot - dp(4); }
static int diag_card_h(void) { return dp(104); }
static int diag_gap(void) { return dp(10); }
static int diag_model_h(void) { return dp(86); }

/* ---------- drawing: shared chrome ---------- */

static void draw_status(void)
{
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
}

static void draw_back_btn(void)
{
	int bsz = dp(38);
	int bx = margin;
	int by = appbar_y() + (appbar_h() - bsz) / 2;
	nv_rrect(bx, by, bsz, bsz, bsz / 2, NV_PANEL);
	nv_icon(bx + bsz / 2, by + bsz / 2, dp(22), NV_TEXT, 0xE5C4);
}

static int in_back(int x, int y)
{
	return x >= 0 && x < margin + dp(38) + dp(10) &&
	       y >= appbar_y() && y < appbar_y() + appbar_h();
}

static void draw_title_bar(const char *title)
{
	draw_back_btn();
	int tx = margin + dp(38) + dp(10);
	char out[IOT_DEV_NAME + 16];
	trunc_to(out, sizeof(out), 4, W() - tx - margin, title);
	nv_text(tx, vtext(appbar_y(), appbar_h(), 4), 4, NV_TEXT, out);
}

static void draw_tabs(void)
{
	static const char *L[2] = { "Thiết bị", "Chẩn đoán" };
	int cur = view == V_DIAG ? 1 : 0;
	for (int i = 0; i < 2; i++) {
		int x, y, w, h;
		tab_rect(i, &x, &y, &w, &h);
		int sel = i == cur;
		nv_rrect(x, y, w, h, h / 2, sel ? NV_ACCENT_SOFT : NV_PANEL);
		text_cx(x + w / 2, vtext(y, h, 3), 3, sel ? NV_ACCENT : NV_DIM,
			L[i]);
	}
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(48);
	int bottom = H() - gbot - dp(8);
	if (kb_open) {
		kb_layout(kb_page, dp(24), 1, &kb_g);
		bottom = kb_g.y - dp(10);
	}
	int y = bottom - h;
	int w = W() - 2 * margin;
	char t[160];
	trunc_to(t, sizeof(t), 2, w - dp(24), toast_msg);
	nv_rrect(margin, y, w, h, dp(12), NV_PANEL2);
	nv_rrect_outline(margin, y, w, h, dp(12), 1, NV_BORDER);
	text_cx(W() / 2, vtext(y, h, 2), 2, NV_TEXT, t);
}

/* ---------- drawing: device list ---------- */

static const char *FILTER_LABELS[4] = { "Tất cả", "Wi-Fi", "Bluetooth", "USB-C" };
static const int FILTER_VALUES[4] = { -1, IOT_WIFI, 2, IOT_USB };

static void filter_chip_rect(int i, int *x, int *y, int *w, int *h)
{
	int cx = margin;
	for (int k = 0; k < i; k++)
		cx += nv_textw(3, FILTER_LABELS[k]) + dp(24) + dp(6);
	*x = cx;
	*y = dev_chips_y();
	*h = dev_chips_h();
	*w = nv_textw(3, FILTER_LABELS[i]) + dp(24);
}

static void draw_filter_chips(void)
{
	for (int i = 0; i < 4; i++) {
		int x, y, w, h;
		filter_chip_rect(i, &x, &y, &w, &h);
		int sel = filter == FILTER_VALUES[i];
		nv_rrect(x, y, w, h, h / 2, sel ? NV_ACCENT_SOFT : NV_PANEL);
		text_cx(x + w / 2, vtext(y, h, 3), 3, sel ? NV_ACCENT : NV_DIM,
			FILTER_LABELS[i]);
	}
}

static void draw_scan_buttons(void)
{
	int x, y, w, h;
	scan_btn_rect(&x, &y, &w, &h);
	uint32_t bg = scanning ? NV_PANEL2 : NV_ACCENT;
	uint32_t fg = scanning ? NV_TEXT : NV_ON_ACCENT;
	const char *label = scanning ? "Dừng quét" : "Quét thiết bị";
	unsigned cp = scanning ? 0xE047 : 0xE8B6;
	int tw = nv_textw(3, label);
	int iw = dp(20);
	int gap = dp(8);
	int total = iw + gap + tw;
	int sx = x + (w - total) / 2;
	nv_rrect(x, y, w, h, h / 2, bg);
	nv_icon(sx + iw / 2, y + h / 2, iw, fg, cp);
	nv_text(sx + iw + gap, vtext(y, h, 3), 3, fg, label);

	add_btn_rect(&x, &y, &w, &h);
	nv_rrect(x, y, w, h, h / 2, NV_PANEL2);
	nv_icon(x + w / 2, y + h / 2, dp(22), NV_ACCENT, 0xE145);
}

static int dev_max_scroll(void)
{
	int n = visible_count();
	int ch = n * dp(CARD_H + CARD_GAP) - (n ? dp(CARD_GAP) : 0);
	int vh = list_bottom() - list_top();
	int m = ch - vh;
	return m > 0 ? m : 0;
}

static void dev_scroll_clamp(void)
{
	int m = dev_max_scroll();
	if (dev_scroll > m)
		dev_scroll = m;
	if (dev_scroll < 0)
		dev_scroll = 0;
}

static void diag_scroll_clamp(void)
{
	int vh = diag_bottom() - content_top();
	int m = diag_content_h - vh;
	if (m < 0)
		m = 0;
	if (diag_scroll > m)
		diag_scroll = m;
	if (diag_scroll < 0)
		diag_scroll = 0;
}

static int model_chip_w(const struct iot_device *d)
{
	if (d->model == IOT_M_UNKNOWN)
		return 0;
	return nv_textw(2, iot_model_info(d->model)->name) + dp(16);
}

static void draw_model_chip(int right, int y, int h, const struct iot_device *d)
{
	if (d->model == IOT_M_UNKNOWN)
		return;
	const char *mn = iot_model_info(d->model)->name;
	int mw = nv_textw(2, mn);
	int cw = mw + dp(16);
	nv_rrect(right - cw, y, cw, h, h / 2, NV_ACCENT_SOFT);
	nv_text(right - cw + (cw - mw) / 2, vtext(y, h, 2), 2, NV_ACCENT, mn);
}

static void draw_device_card(int idx, int y)
{
	const struct iot_device *d = &devs[idx];
	int x = margin, w = W() - 2 * margin, h = dp(CARD_H);
	nv_rrect(x, y, w, h, dp(18), NV_PANEL);

	int r = dp(20);
	int cx = x + dp(14) + r, cy = y + h / 2;
	nv_rrect(cx - r, cy - r, 2 * r, 2 * r, r, NV_PANEL2);
	nv_icon(cx, cy, dp(24), transport_hue(d->transport),
		transport_cp(d->transport));

	int tx = x + dp(14) + 2 * r + dp(12);
	int right = x + w - dp(14);
	int chipw = model_chip_w(d);
	if (chipw > w / 2) {
		chipw = 0;
	} else if (chipw > 0) {
		draw_model_chip(right, y + dp(12), dp(24), d);
		chipw += dp(6);
	}

	char nm[IOT_DEV_NAME];
	trunc_to(nm, sizeof(nm), 3, right - chipw - tx,
		 d->name[0] ? d->name : d->address);
	nv_text(tx, y + dp(16), 3, NV_TEXT, nm);

	char sub[220], out[220];
	device_sub(d, sub, sizeof(sub));
	int subw = right - tx;
	if (d->saved) {
		const char *tag = "Đã lưu";
		int tw = nv_textw(2, tag);
		nv_text(right - tw, y + dp(43), 2, NV_FAINT, tag);
		subw -= tw + dp(10);
	}
	trunc_to(out, sizeof(out), 2, subw, sub);
	nv_text(tx, y + dp(43), 2, NV_DIM, out);
}

static void draw_devices_empty(int top, int bottom)
{
	int cx = W() / 2;
	int cy = top + (bottom - top) / 2 - dp(30);
	int r = dp(30);
	nv_rrect(cx - r, cy - r, 2 * r, 2 * r, r, NV_PANEL);
	nv_icon(cx, cy, dp(32), NV_DIM, 0xE322);
	nv_text_center(cy + dp(42), 4, NV_TEXT,
		       scanning ? "Đang quét thiết bị…" : "Chưa có thiết bị");
	if (filter >= 0 && !scanning) {
		nv_text_center(cy + dp(76), 2, NV_FAINT,
			       "Không có thiết bị trong mục này");
	} else {
		nv_text_center(cy + dp(76), 2, NV_FAINT,
			       "Bấm Quét thiết bị hoặc cắm board vào cổng USB-C");
		nv_text_center(cy + dp(96), 2, NV_FAINT,
			       "Bạn cũng có thể thêm thủ công bằng nút +");
	}
}

static void draw_devices(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	int top = list_top(), bottom = list_bottom();
	int view_h = bottom - top;
	int n = visible_count();
	dev_scroll_clamp();

	for (int k = 0; k < n; k++) {
		int y = top + k * dp(CARD_H + CARD_GAP) - dev_scroll;
		if (y >= bottom)
			break;
		if (y + dp(CARD_H) <= top)
			continue;
		int idx = visible_index(k);
		if (idx >= 0)
			draw_device_card(idx, y);
	}
	if (n > 0) {
		int ch = n * dp(CARD_H + CARD_GAP) - dp(CARD_GAP);
		if (ch > view_h) {
			int sbs = view_h * view_h / ch;
			if (sbs < dp(30))
				sbs = dp(30);
			int sby = top + dev_scroll * (view_h - sbs) / (ch - view_h);
			nv_rrect(W() - dp(6), sby, dp(4), sbs, dp(2), NV_ACCENT);
		}
	}
	/* cards may spill while scrolling: wipe above and below the list */
	nv_fill(0, 0, W(), top, NV_BG);
	nv_fill(0, bottom, W(), H() - bottom, NV_BG);

	draw_status();
	nv_text(margin, vtext(appbar_y(), appbar_h(), 4), 4, NV_TEXT, "IoT");
	{
		const char *ver = "NovaIoT/1";
		int vw = nv_textw(2, ver);
		nv_text(W() - margin - vw, vtext(appbar_y(), appbar_h(), 2), 2,
			NV_FAINT, ver);
	}
	draw_tabs();
	draw_filter_chips();
	draw_scan_buttons();
	if (scanning && scan_note[0]) {
		char out[160];
		trunc_to(out, sizeof(out), 2, W() - 2 * margin - dp(4),
			 scan_note);
		nv_text(margin + dp(4), vtext(dev_note_y(), dp(22), 2), 2,
			NV_WARN, out);
	}
	if (n == 0)
		draw_devices_empty(top, bottom);
}

/* ---------- drawing: console ---------- */

static void eol_chip_rect(int i, int *x, int *y, int *w, int *h)
{
	static const char *L[3] = { "LF", "CRLF", "CR" };
	int cx = margin + nv_textw(2, "Kết thúc dòng:") + dp(12);
	for (int k = 0; k < i; k++)
		cx += nv_textw(2, L[k]) + dp(18) + dp(6);
	*x = cx;
	*y = con_eol_y() + (con_eol_h() - dp(28)) / 2;
	*w = nv_textw(2, L[i]) + dp(18);
	*h = dp(28);
}

static void draw_console(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	if (cur_dev < 0 || cur_dev >= ndevs) {
		view = V_DEVICES;
		draw_devices();
		return;
	}
	struct iot_device *d = &devs[cur_dev];
	struct iot_link *l = cur_link(NULL);

	draw_title_bar(d->name[0] ? d->name : d->address);

	/* info row: transport chip, address, model chip */
	{
		int iy = con_info_y(), ih = con_info_h();
		const char *ts = iot_transport_short(d->transport);
		int tw = nv_textw(2, ts);
		int chip_w = dp(10) + dp(16) + dp(5) + tw + dp(10);
		nv_rrect(margin, iy, chip_w, ih, ih / 2, NV_PANEL2);
		nv_icon(margin + dp(10) + dp(8), iy + ih / 2, dp(16),
			transport_hue(d->transport), transport_cp(d->transport));
		nv_text(margin + dp(10) + dp(16) + dp(5), vtext(iy, ih, 2), 2,
			NV_TEXT, ts);

		int right = W() - margin;
		int chipw = model_chip_w(d);
		if (chipw > dp(70)) {
			chipw = 0;
		} else if (chipw > 0) {
			int mh = dp(24);
			draw_model_chip(right, iy + (ih - mh) / 2, mh, d);
			chipw += dp(6);
		}
		int ax = margin + chip_w + dp(8);
		char ap[160], out[160];
		device_addr_port(d, ap, sizeof(ap));
		trunc_to(out, sizeof(out), 2, right - chipw - ax, ap);
		nv_text(ax, vtext(iy, ih, 2), 2, NV_DIM, out);
	}

	/* action row: connect + square buttons */
	int ay = con_act_y(), ah = con_act_h(), sq = ah, gap = dp(8);
	int n_sq = d->transport == IOT_USB ? 3 : 2;
	int cw = W() - 2 * margin - n_sq * sq - n_sq * gap;
	{
		const char *label;
		uint32_t bg, fg;
		if (!l || l->state == IOT_LINK_ERROR) {
			label = l ? "Kết nối lại" : "Kết nối";
			bg = NV_ACCENT;
			fg = NV_ON_ACCENT;
		} else if (l->state == IOT_LINK_CONNECTING) {
			label = "Huỷ kết nối";
			bg = NV_PANEL2;
			fg = NV_TEXT;
		} else {
			label = "Ngắt kết nối";
			bg = NV_PANEL2;
			fg = NV_DANGER;
		}
		nv_rrect(margin, ay, cw, ah, ah / 2, bg);
		text_cx(margin + cw / 2, vtext(ay, ah, 3), 3, fg, label);
	}
	for (int i = 0; i < n_sq; i++) {
		int bx = margin + cw + gap + i * (sq + gap);
		int is_save = i == 0;
		int is_reset = d->transport == IOT_USB && i == 1;
		uint32_t bg = NV_PANEL2, ic = NV_DIM;
		unsigned cp = 0;
		if (is_save) {
			bg = d->saved ? NV_ACCENT_SOFT : NV_PANEL2;
			ic = d->saved ? NV_ACCENT : NV_DIM;
			cp = 0xE161;
		} else if (is_reset) {
			ic = (l && l->state == IOT_LINK_ONLINE) ? NV_TEXT : NV_FAINT;
			cp = 0xE042;
		} else {
			ic = NV_DANGER;
			cp = 0xE872;
		}
		nv_rrect(bx, ay, sq, sq, sq / 2, bg);
		nv_icon(bx + sq / 2, ay + sq / 2, dp(22), ic, cp);
	}

	/* status row */
	{
		int sy = con_status_y(), sh = con_status_h();
		uint32_t dotc = NV_FAINT;
		const char *st = "Chưa kết nối";
		uint32_t stc = NV_DIM;
		if (l) {
			st = l->status[0] ? l->status : "";
			if (l->state == IOT_LINK_ONLINE) {
				dotc = NV_DONE;
			} else if (l->state == IOT_LINK_CONNECTING) {
				dotc = NV_WARN;
			} else if (l->state == IOT_LINK_ERROR) {
				dotc = NV_DANGER;
				stc = NV_DANGER;
			}
		}
		int dr = dp(5);
		int dcx = margin + dr, dcy = sy + sh / 2;
		nv_rrect(dcx - dr, dcy - dr, 2 * dr, 2 * dr, dr, dotc);
		int stx = margin + 2 * dr + dp(8);
		char out[160];
		trunc_to(out, sizeof(out), 2, W() - margin - stx, st);
		nv_text(stx, vtext(sy, sh, 2), 2, stc, out);
	}

	/* EOL selector row */
	{
		int ey = con_eol_y(), eh = con_eol_h();
		nv_text(margin, vtext(ey, eh, 2), 2, NV_DIM, "Kết thúc dòng:");
		static const char *L[3] = { "LF", "CRLF", "CR" };
		int last_x = margin;
		for (int i = 0; i < 3; i++) {
			int x, y, w, h;
			eol_chip_rect(i, &x, &y, &w, &h);
			int sel = g_eol == i;
			nv_rrect(x, y, w, h, h / 2,
				 sel ? NV_ACCENT_SOFT : NV_PANEL);
			text_cx(x + w / 2, vtext(y, h, 2), 2,
				sel ? NV_ACCENT : NV_DIM, L[i]);
			last_x = x + w;
		}
		if (l) {
			char cnt[48];
			snprintf(cnt, sizeof(cnt), "TX %ld · RX %ld",
				 l->tx_bytes, l->rx_bytes);
			int cw2 = nv_textw(2, cnt);
			if (W() - margin - last_x - dp(10) >= cw2)
				nv_text(W() - margin - cw2, vtext(ey, eh, 2), 2,
					NV_FAINT, cnt);
		}
	}

	/* log well */
	{
		int pads = dp(10);
		int ly = con_log_top(), lh = con_log_bottom() - ly;
		int lw = W() - 2 * margin;
		if (lh < dp(40))
			lh = dp(40);
		nv_rrect(margin, ly, lw, lh, dp(14), NV_PANEL3);
		int line_h = dp(20);
		int rows = (lh - 2 * pads + dp(2)) / line_h;
		int any = 0;
		if (l && rows > 0) {
			int prefix_w = nv_textw(2, "RX") + dp(8);
			int text_w = lw - 2 * pads - prefix_w;
			for (int r = 0; r < rows; r++) {
				int back = rows - 1 - r;
				int dir = 0;
				char text[IOT_LOG_TEXT + 8];
				if (iot_log_at(l, back, &dir, text, sizeof(text)) != 0)
					continue;
				any = 1;
				int y = ly + pads + r * line_h;
				const char *tag;
				uint32_t tagc, tc;
				switch (dir) {
				case IOT_LOG_TX:
					tag = "TX"; tagc = NV_ACCENT; tc = NV_TEXT;
					break;
				case IOT_LOG_RX:
					tag = "RX"; tagc = NV_BLUE; tc = NV_TEXT;
					break;
				case IOT_LOG_ERR:
					tag = "!!"; tagc = NV_DANGER; tc = NV_DANGER;
					break;
				default:
					tag = "--"; tagc = NV_FAINT; tc = NV_DIM;
					break;
				}
				int ty = y + (line_h - 16 * 2) / 2;
				nv_text(margin + pads, ty, 2, tagc, tag);
				char out[IOT_LOG_TEXT + 8];
				trunc_to(out, sizeof(out), 2, text_w, text);
				nv_text(margin + pads + prefix_w, ty, 2, tc, out);
			}
		}
		if (!any) {
			int cx = W() / 2;
			int cy = ly + lh / 2;
			int r = dp(24);
			nv_rrect(cx - r, cy - dp(58), 2 * r, 2 * r, r, NV_PANEL);
			nv_icon(cx, cy - dp(58) + r, dp(26), NV_FAINT, 0xEB8E);
			nv_text_center(cy - dp(14), 3,
				       l ? NV_DIM : NV_TEXT,
				       l ? "Chưa có dữ liệu" : "Chưa kết nối");
			nv_text_center(cy + dp(14), 2, NV_FAINT,
				       l ? "Lệnh và phản hồi sẽ hiện ở đây"
					 : "Bấm Kết nối để mở phiên với thiết bị");
		}
	}

	/* command input row */
	{
		int iy = input_y(), ih = input_h();
		int sbw = ih;
		int bw = W() - 2 * margin - sbw - dp(10);
		nv_rrect(margin, iy, bw, ih, ih / 2, NV_PANEL2);
		if (kb_open)
			nv_rrect_outline(margin, iy, bw, ih, ih / 2, dp(2),
					 NV_ACCENT);
		int tx = margin + dp(18);
		int maxw = bw - dp(36);
		char out[320];
		if (cmd_len > 0) {
			char tmp[320];
			snprintf(tmp, sizeof(tmp), "%s_", cmd_text);
			tail_fit(tmp, 3, maxw, out, sizeof(out));
			nv_text(tx, vtext(iy, ih, 3), 3, NV_TEXT, out);
		} else {
			trunc_to(out, sizeof(out), 3, maxw, "Nhập lệnh…");
			nv_text(tx, vtext(iy, ih, 3), 3, NV_FAINT, out);
		}
		int sx = W() - margin - sbw;
		int online = l && l->state == IOT_LINK_ONLINE;
		nv_rrect(sx, iy, sbw, sbw, sbw / 2, online ? NV_ACCENT : NV_PANEL2);
		nv_icon(sx + sbw / 2, iy + sbw / 2, dp(22),
			online ? NV_ON_ACCENT : NV_FAINT, 0xE163);
	}

	if (kb_open)
		draw_kb_panel();
}

static void cmd_send(void)
{
	if (cmd_len == 0)
		return;
	struct iot_link *l = cur_link(NULL);
	if (!l || l->state != IOT_LINK_ONLINE) {
		toast("Chưa kết nối thiết bị");
		return;
	}
	int rc = iot_link_send_line(l, cmd_text);
	if (rc == 0) {
		cmd_len = 0;
		cmd_text[0] = 0;
	} else if (rc == -2) {
		toast("Chưa kết nối thiết bị");
	} else {
		toast("Không gửi được lệnh");
	}
}

/* ---------- drawing + actions: add device ---------- */

static const char *ADD_TRANSPORT_LABELS[4] = { "Wi-Fi", "BT SPP", "BLE", "USB-C" };
static const int ADD_TRANSPORT_VALUES[4] = { IOT_WIFI, IOT_BT_SPP, IOT_BLE, IOT_USB };

static void add_chip_rect(int i, int *x, int *y, int *w, int *h)
{
	int cx = margin;
	for (int k = 0; k < i; k++)
		cx += nv_textw(3, ADD_TRANSPORT_LABELS[k]) + dp(24) + dp(6);
	*x = cx;
	*y = add_chips_y();
	*h = add_chips_h();
	*w = nv_textw(3, ADD_TRANSPORT_LABELS[i]) + dp(24);
}

static const char *add_hint(void)
{
	switch (add_transport) {
	case IOT_WIFI: return "IP của board ESP32 · cổng TCP mặc định 4210";
	case IOT_BT_SPP: return "Địa chỉ MAC · kênh RFCOMM (mặc định 1)";
	case IOT_BLE: return "Địa chỉ MAC BLE · GATT FFE0 (ghi FFE1, nhận FFE2)";
	default: return "Cổng ttyACM / ttyUSB · 8N1 · tự phát xung reset DTR/RTS";
	}
}

static const char *add_addr_label(void)
{
	if (add_transport == IOT_WIFI)
		return "Địa chỉ IPv4";
	if (add_transport == IOT_USB)
		return "Cổng nối tiếp";
	return "Địa chỉ MAC";
}

static const char *add_port_label(void)
{
	if (add_transport == IOT_WIFI)
		return "Cổng TCP";
	if (add_transport == IOT_USB)
		return "Tốc độ baud (8N1)";
	return "Kênh RFCOMM";
}

static const char *add_port_placeholder(void)
{
	if (add_transport == IOT_WIFI)
		return "4210";
	if (add_transport == IOT_USB)
		return "115200";
	return "1";
}

static int add_field_row(int slot)
{
	if (slot == F_ADDR)
		return 0;
	if (slot == F_PORT)
		return 1;
	return add_transport == IOT_BLE ? 1 : 2;
}

static void add_field_draw(int slot, int row, const char *label,
			   const char *value, const char *placeholder)
{
	int ly = add_row_y(row), by = add_box_y(row), bh = add_box_h();
	int lw = W() - 2 * margin;
	nv_text(margin + dp(4), vtext(ly, dp(18), 2), 2, NV_DIM, label);
	nv_rrect(margin, by, lw, bh, dp(14), NV_PANEL2);
	if (add_focus == slot)
		nv_rrect_outline(margin, by, lw, bh, dp(14), dp(2), NV_ACCENT);
	int tx = margin + dp(16);
	int maxw = lw - dp(32);
	char out[320];
	if (value[0]) {
		char tmp[320];
		if (add_focus == slot)
			snprintf(tmp, sizeof(tmp), "%s_", value);
		else
			snprintf(tmp, sizeof(tmp), "%s", value);
		tail_fit(tmp, 3, maxw, out, sizeof(out));
		nv_text(tx, vtext(by, bh, 3), 3, NV_TEXT, out);
	} else {
		trunc_to(out, sizeof(out), 3, maxw, placeholder);
		nv_text(tx, vtext(by, bh, 3), 3, NV_FAINT, out);
	}
}

static void draw_add(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	draw_title_bar("Thêm thiết bị");

	for (int i = 0; i < 4; i++) {
		int cx, cy, cw, ch;
		add_chip_rect(i, &cx, &cy, &cw, &ch);
		int sel = ADD_TRANSPORT_VALUES[i] == add_transport;
		nv_rrect(cx, cy, cw, ch, ch / 2, sel ? NV_ACCENT_SOFT : NV_PANEL);
		text_cx(cx + cw / 2, vtext(cy, ch, 3), 3,
			sel ? NV_ACCENT : NV_DIM, ADD_TRANSPORT_LABELS[i]);
	}
	{
		int hy = add_hint_y(), hh = add_hint_h();
		char out[160];
		trunc_to(out, sizeof(out), 2, W() - 2 * margin - dp(4), add_hint());
		nv_text(margin + dp(4), vtext(hy, hh, 2), 2, NV_DIM, out);
	}

	const char *aph = add_transport == IOT_WIFI ? "192.168.4.1" :
			  add_transport == IOT_USB ? "/dev/ttyACM0" :
			  "AA:BB:CC:DD:EE:FF";
	add_field_draw(F_ADDR, add_field_row(F_ADDR), add_addr_label(),
		       add_addr, aph);
	if (add_transport != IOT_BLE)
		add_field_draw(F_PORT, add_field_row(F_PORT), add_port_label(),
			       add_port, add_port_placeholder());
	add_field_draw(F_NAME, add_field_row(F_NAME), "Tên hiển thị (tuỳ chọn)",
		       add_name, "ESP32 phòng khách");

	{
		int by = add_buttons_y(), bh = add_buttons_h();
		int bw = (W() - 2 * margin - dp(12)) / 2;
		nv_rrect(margin, by, bw, bh, bh / 2, NV_PANEL2);
		text_cx(margin + bw / 2, vtext(by, bh, 3), 3, NV_TEXT, "Huỷ");
		int rx = margin + bw + dp(12);
		const char *go = "Lưu & kết nối";
		int gsz = 3;
		int gw = nv_textw(gsz, go);
		if (gw > bw - dp(16)) {
			gsz = 2;
			gw = nv_textw(gsz, go);
		}
		nv_rrect(rx, by, bw, bh, bh / 2, NV_ACCENT);
		nv_text(rx + (bw - gw) / 2, vtext(by, bh, gsz), gsz, NV_ON_ACCENT,
			go);
		if (!kb_open)
			nv_text_center(by + bh + dp(16), 2, NV_FAINT,
				       "Thiết bị được lưu để kết nối lại lần sau");
	}
	if (kb_open)
		draw_kb_panel();
}

static void add_focus_field(int slot)
{
	add_focus = slot;
	kb_open_for_input();
	kb_page = slot == F_PORT ? 1 : 0;
}

static void add_focus_next(int slot)
{
	if (slot == F_ADDR) {
		add_focus_field(add_transport == IOT_BLE ? F_NAME : F_PORT);
	} else if (slot == F_PORT && add_transport != IOT_BLE) {
		add_focus_field(F_NAME);
	} else {
		kb_close();
	}
}

static void add_enter_addr(void) { add_focus_next(F_ADDR); }
static void add_enter_port(void) { add_focus_next(F_PORT); }
static void add_enter_name(void) { kb_close(); }

static void open_add(void)
{
	scan_stop(0);
	add_transport = IOT_WIFI;
	add_addr[0] = 0;
	add_addr_len = 0;
	snprintf(add_port, sizeof(add_port), "4210");
	add_port_len = (int)strlen(add_port);
	add_name[0] = 0;
	add_name_len = 0;
	add_focus = -1;
	kb_close();
	view = V_ADD;
}

static void close_add(void)
{
	kb_close();
	add_focus = -1;
	view = V_DEVICES;
}

static void add_set_transport(int t)
{
	if (add_transport == t)
		return;
	add_transport = t;
	add_addr[0] = 0;
	add_addr_len = 0;
	const char *def = t == IOT_WIFI ? "4210" : t == IOT_BT_SPP ? "1" :
			  t == IOT_USB ? "115200" : "";
	snprintf(add_port, sizeof(add_port), "%s", def);
	add_port_len = (int)strlen(add_port);
	kb_telex_end(&tl);
}

static void trim_copy(char *dst, int cap, const char *src)
{
	if (cap <= 0)
		return;
	while (*src == ' ' || *src == '\t')
		src++;
	snprintf(dst, (size_t)cap, "%s", src);
	int n = (int)strlen(dst);
	while (n > 0 && (dst[n - 1] == ' ' || dst[n - 1] == '\t'))
		dst[--n] = 0;
}

static int parse_int(const char *s, int def)
{
	char t[24];
	trim_copy(t, sizeof(t), s ? s : "");
	if (!t[0])
		return def;
	char *end = NULL;
	long v = strtol(t, &end, 10);
	if (end == t || (end && *end))
		return -1;
	if (v < -2147483647L || v > 2147483647L)
		return -1;
	return (int)v;
}

/* Accepts "AA:BB:CC:DD:EE:FF" (short groups allowed) and rewrites the
 * canonical upper-case form the HCI code expects. */
static int norm_mac(const char *in, char *out, int cap)
{
	unsigned v[6];
	if (sscanf(in, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4],
		   &v[5]) != 6)
		return -1;
	for (int i = 0; i < 6; i++)
		if (v[i] > 0xff)
			return -1;
	snprintf(out, (size_t)cap, "%02X:%02X:%02X:%02X:%02X:%02X", v[0], v[1],
		 v[2], v[3], v[4], v[5]);
	return 0;
}

static void add_submit(void)
{
	char addr[IOT_DEV_ADDR];
	trim_copy(addr, sizeof(addr), add_addr);
	if (!addr[0]) {
		toast("Nhập địa chỉ thiết bị");
		return;
	}
	int port = 0;
	if (add_transport == IOT_WIFI) {
		port = parse_int(add_port, IOT_DEFAULT_TCP_PORT);
		if (port < 1 || port > 65535) {
			toast("Cổng TCP phải trong khoảng 1–65535");
			return;
		}
	} else if (add_transport == IOT_BT_SPP) {
		port = parse_int(add_port, IOT_DEFAULT_RFCOMM);
		if (port < 1 || port > 30) {
			toast("Kênh RFCOMM phải trong khoảng 1–30");
			return;
		}
	} else if (add_transport == IOT_USB) {
		port = parse_int(add_port, IOT_DEFAULT_BAUD);
		if (port < 300 || port > 4000000) {
			toast("Tốc độ baud không hợp lệ");
			return;
		}
	}
	if (add_transport == IOT_BT_SPP || add_transport == IOT_BLE) {
		char mac[24];
		if (norm_mac(addr, mac, sizeof(mac)) != 0) {
			toast("Địa chỉ MAC cần dạng AA:BB:CC:DD:EE:FF");
			return;
		}
		snprintf(addr, sizeof(addr), "%s", mac);
	}
	if (add_transport == IOT_USB && strncmp(addr, "/dev/", 5) != 0) {
		char tmp[IOT_DEV_ADDR];
		snprintf(tmp, sizeof(tmp), "/dev/%.60s", addr);
		snprintf(addr, sizeof(addr), "%s", tmp);
	}
	for (int i = 0; i < ndevs; i++) {
		if (devs[i].transport == add_transport &&
		    !strcmp(devs[i].address, addr) && devs[i].port == port) {
			cur_dev = i;
			view = V_CONSOLE;
			kb_close();
			add_focus = -1;
			toast("Thiết bị đã có trong danh sách");
			return;
		}
	}
	if (ndevs >= MAX_DEVS) {
		toast("Danh sách đã đầy (%d thiết bị)", MAX_DEVS);
		return;
	}
	struct iot_device nd;
	memset(&nd, 0, sizeof(nd));
	nd.transport = add_transport;
	snprintf(nd.address, sizeof(nd.address), "%s", addr);
	nd.port = port;
	char nm[IOT_DEV_NAME];
	trim_copy(nm, sizeof(nm), add_name);
	trunc_to(nd.name, sizeof(nd.name), 1, 1 << 20, nm[0] ? nm : addr);
	nd.model = iot_model_from_name(nd.name);
	nd.saved = 1;
	devs[ndevs] = nd;
	int idx = ndevs++;
	cur_dev = idx;
	view = V_CONSOLE;
	kb_close();
	add_focus = -1;
	if (iot_devices_save(dev_path, devs, ndevs) != 0) {
		devs[idx].saved = 0;
		toast("Đã thêm nhưng không lưu được tệp");
	} else {
		toast("Đã thêm thiết bị");
	}
	toggle_connect();
}

/* ---------- drawing: diagnostics ---------- */

static void model_features(const struct iot_model_info *m, char *out, int cap)
{
	out[0] = 0;
	if (m->wifi)
		app_str(out, cap, "Wi-Fi");
	if (m->bt_classic) {
		if (out[0])
			app_str(out, cap, " · ");
		app_str(out, cap, "BT cổ điển");
	}
	if (m->ble) {
		if (out[0])
			app_str(out, cap, " · ");
		app_str(out, cap, "BLE");
	}
	if (out[0])
		app_str(out, cap, " · ");
	app_str(out, cap, m->usb_cdc ? "USB-C gốc (CDC)" : "USB-C qua cầu UART");
}

static void diag_card(int y, const char *title, unsigned cp, uint32_t hue,
		      const char *value, const char *sub1, const char *sub2)
{
	int x = margin, w = W() - 2 * margin, h = diag_card_h();
	nv_rrect(x, y, w, h, dp(18), NV_PANEL);
	int r = dp(19);
	int cx = x + dp(14) + r, cy = y + dp(26);
	nv_rrect(cx - r, cy - r, 2 * r, 2 * r, r, NV_PANEL2);
	nv_icon(cx, cy, dp(22), hue, cp);
	int tx = cx + r + dp(12);
	int right = x + w - dp(14);
	char out[200];
	nv_text(tx, y + dp(12), 2, NV_DIM, title);
	trunc_to(out, sizeof(out), 3, right - tx, value);
	nv_text(tx, y + dp(34), 3, NV_TEXT, out);
	int sx = x + dp(16);
	int sw = w - dp(32);
	if (sub1 && sub1[0]) {
		trunc_to(out, sizeof(out), 2, sw, sub1);
		nv_text(sx, y + dp(62), 2, NV_FAINT, out);
	}
	if (sub2 && sub2[0]) {
		trunc_to(out, sizeof(out), 2, sw, sub2);
		nv_text(sx, y + dp(80), 2, NV_FAINT, out);
	}
}

static void diag_model_card(int y, const struct iot_model_info *m)
{
	int x = margin, w = W() - 2 * margin;
	nv_rrect(x, y, w, diag_model_h(), dp(18), NV_PANEL);
	int right = x + w - dp(14);
	const char *tg = m->usb_cdc ? "USB-C native" : "USB-UART";
	int tw = nv_textw(2, tg);
	int cw = tw + dp(16);
	nv_rrect(right - cw, y + dp(12), cw, dp(24), dp(12),
		 m->usb_cdc ? NV_ACCENT_SOFT : NV_PANEL2);
	nv_text(right - cw + dp(8), vtext(y + dp(12), dp(24), 2), 2,
		m->usb_cdc ? NV_ACCENT : NV_DIM, tg);
	nv_text(x + dp(16), y + dp(14), 3, NV_TEXT, m->name);
	nv_text(x + dp(16), y + dp(36), 2, NV_DIM, m->soc);
	char feat[128];
	model_features(m, feat, sizeof(feat));
	nv_text(x + dp(16), y + dp(56), 2, NV_ACCENT, feat);
}

static void draw_diag(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	int top = content_top(), bottom = diag_bottom();
	diag_scroll_clamp();

	char wif[24] = "", wip[48] = "";
	int wup = 0;
	(void)iot_wifi_diag(wif, sizeof(wif), wip, sizeof(wip), &wup);
	char bst[110] = "";
	int hci = 0, soft = 0, hard = 0;
	(void)iot_bt_diag(bst, sizeof(bst), &hci, &soft, &hard);
	char drv[140] = "", ports[140] = "", role[32] = "";
	(void)iot_usb_diag(drv, sizeof(drv), ports, sizeof(ports), role,
			   sizeof(role));

	int cy = 0;
	/* Wi-Fi */
	{
		char val[120], s1[140];
		if (wup && wif[0])
			snprintf(val, sizeof(val), "%s · %s", wif,
				 wip[0] ? wip : "chưa có IPv4");
		else if (wif[0])
			snprintf(val, sizeof(val), "%s chưa kết nối", wif);
		else
			snprintf(val, sizeof(val), "Không tìm thấy wlan0");
		snprintf(s1, sizeof(s1), "Quảng bá UDP :%d · console TCP :%d",
			 IOT_DISCOVERY_PORT, IOT_DEFAULT_TCP_PORT);
		int y = top + cy - diag_scroll;
		if (y + diag_card_h() > top && y < bottom)
			diag_card(y, "WI-FI", 0xE63E, nv_theme()->info, val, s1,
				  "NovaIoT/1 DISCOVER → HELLO");
		cy += diag_card_h() + diag_gap();
	}
	/* Bluetooth */
	{
		char s1[140];
		snprintf(s1, sizeof(s1), "hci0: %s · rfkill mềm %d · cứng %d",
			 hci ? "có" : "không", soft, hard);
		int y = top + cy - diag_scroll;
		if (y + diag_card_h() > top && y < bottom)
			diag_card(y, "BLUETOOTH", 0xE1A7, 0x5b8cff,
				  bst[0] ? bst : "Không rõ trạng thái", s1,
				  "SPP RFCOMM 1 · BLE GATT FFE0 (ghi FFE1, nhận FFE2)");
		cy += diag_card_h() + diag_gap();
	}
	/* USB Type-C */
	{
		char s1[160], s2[80];
		if (drv[0])
			snprintf(s1, sizeof(s1), "Module: %s", drv);
		else
			snprintf(s1, sizeof(s1),
				 "Chưa nạp module cdc_acm / cp210x / ch341 / ftdi_sio");
		if (role[0])
			snprintf(s2, sizeof(s2), "Vai trò cổng USB-C: %s", role);
		else
			snprintf(s2, sizeof(s2),
				 "Vai trò cổng USB-C: chưa xác định (cần host/OTG)");
		int y = top + cy - diag_scroll;
		if (y + diag_card_h() > top && y < bottom)
			diag_card(y, "USB TYPE-C", 0xE1E0, 0x9a6bff,
				  ports[0] ? ports : "Không có ttyACM / ttyUSB",
				  s1, s2);
		cy += diag_card_h() + diag_gap();
	}
	/* wire protocol */
	{
		static const char *EOLN[3] = { "LF", "CRLF", "CR" };
		char s2[80];
		snprintf(s2, sizeof(s2), "Kết thúc dòng đang chọn: %s",
			 EOLN[g_eol >= 0 && g_eol <= 2 ? g_eol : 0]);
		int y = top + cy - diag_scroll;
		if (y + diag_card_h() > top && y < bottom)
			diag_card(y, "GIAO THỨC NOVAIOT/1", 0xEB8E, NV_ACCENT,
				  "Văn bản, mỗi dòng một lệnh",
				  "Wi-Fi TCP · RFCOMM · BLE · nối tiếp 8N1", s2);
		cy += diag_card_h() + diag_gap() + dp(6);
	}
	/* supported models */
	{
		int y = top + cy - diag_scroll;
		if (y + dp(26) > top && y < bottom)
			nv_text(margin + dp(4), y + dp(2), 2, NV_DIM,
				"THIẾT BỊ HỖ TRỢ");
		cy += dp(28);
		for (int i = 1; i <= 3; i++) {
			const struct iot_model_info *m = iot_model_info(i);
			int my = top + cy - diag_scroll;
			if (my + diag_model_h() > top && my < bottom)
				diag_model_card(my, m);
			cy += diag_model_h() + diag_gap();
		}
	}
	diag_content_h = cy;
	diag_scroll_clamp();

	/* wipe spill and paint chrome */
	nv_fill(0, 0, W(), top, NV_BG);
	nv_fill(0, bottom, W(), H() - bottom, NV_BG);
	draw_status();
	nv_text(margin, vtext(appbar_y(), appbar_h(), 4), 4, NV_TEXT, "IoT");
	draw_tabs();
	{
		int vh = bottom - top;
		int m = diag_content_h - vh;
		if (m > 0) {
			int sbs = vh * vh / diag_content_h;
			if (sbs < dp(30))
				sbs = dp(30);
			int sby = top + diag_scroll * (vh - sbs) / m;
			nv_rrect(W() - dp(6), sby, dp(4), sbs, dp(2), NV_ACCENT);
		}
	}
}

/* ---------- top-level draw ---------- */

static void draw(void)
{
	if (view == V_CONSOLE)
		draw_console();
	else if (view == V_ADD)
		draw_add();
	else if (view == V_DIAG)
		draw_diag();
	else
		draw_devices();
	draw_toast();
	nv_present();
}

/* ---------- tap handling ---------- */

static void open_console(int idx)
{
	scan_stop(0);
	cur_dev = idx;
	view = V_CONSOLE;
	kb_close();
}

static void leave_console(void)
{
	kb_close();
	cur_dev = -1;
	view = V_DEVICES;
	dev_scroll_clamp();
}

static void tap_devices(int x, int y)
{
	for (int i = 0; i < 2; i++) {
		int tx, ty, tw, th;
		tab_rect(i, &tx, &ty, &tw, &th);
		if (x >= tx && x < tx + tw && y >= ty && y < ty + th) {
			view = i == 0 ? V_DEVICES : V_DIAG;
			diag_scroll = 0;
			return;
		}
	}
	for (int i = 0; i < 4; i++) {
		int cx, cy, cw, ch;
		filter_chip_rect(i, &cx, &cy, &cw, &ch);
		if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
			if (filter != FILTER_VALUES[i]) {
				filter = FILTER_VALUES[i];
				dev_scroll = 0;
			}
			return;
		}
	}
	int sx, sy, sw, sh;
	scan_btn_rect(&sx, &sy, &sw, &sh);
	if (x >= sx && x < sx + sw && y >= sy && y < sy + sh) {
		if (scanning)
			scan_stop(1);
		else
			scan_start();
		return;
	}
	int ax, ay, aw, ah;
	add_btn_rect(&ax, &ay, &aw, &ah);
	if (x >= ax && x < ax + aw && y >= ay && y < ay + ah) {
		open_add();
		return;
	}
	if (y >= list_top() && y < list_bottom()) {
		dev_scroll_clamp();
		int pitch = dp(CARD_H + CARD_GAP);
		int k = (y - list_top() + dev_scroll) / pitch;
		int n = visible_count();
		if (k >= 0 && k < n) {
			int idx = visible_index(k);
			if (idx >= 0)
				open_console(idx);
		}
	}
}

static void tap_console(int x, int y)
{
	if (cur_dev < 0 || cur_dev >= ndevs)
		return;
	struct iot_device *d = &devs[cur_dev];
	struct iot_link *l = cur_link(NULL);
	if (kb_open) {
		kb_layout(kb_page, dp(24), 1, &kb_g);
		if (y >= kb_g.y) {
			kb_tap(x, y);
			return;
		}
	}
	if (in_back(x, y)) {
		leave_console();
		return;
	}
	/* action row */
	int ay = con_act_y(), ah = con_act_h(), sq = ah, gap = dp(8);
	int n_sq = d->transport == IOT_USB ? 3 : 2;
	int cw = W() - 2 * margin - n_sq * sq - n_sq * gap;
	if (y >= ay && y < ay + ah) {
		if (x >= margin && x < margin + cw) {
			kb_close();
			toggle_connect();
			return;
		}
		for (int i = 0; i < n_sq; i++) {
			int bx = margin + cw + gap + i * (sq + gap);
			if (x < bx || x >= bx + sq)
				continue;
			if (i == 0)
				toggle_saved();
			else if (d->transport == IOT_USB && i == 1)
				reset_usb();
			else
				delete_cur();
			return;
		}
	}
	/* EOL chips */
	int ey = con_eol_y(), eh = con_eol_h();
	if (y >= ey && y < ey + eh) {
		for (int i = 0; i < 3; i++) {
			int cx, cy, cw2, ch;
			eol_chip_rect(i, &cx, &cy, &cw2, &ch);
			if (x >= cx && x < cx + cw2 && y >= cy && y < cy + ch) {
				if (g_eol != i) {
					g_eol = i;
					(void)iot_settings_save(set_path, g_eol);
					if (l)
						l->eol = g_eol;
					toast("Kết thúc dòng: %s",
					      i == 0 ? "LF" : i == 1 ? "CRLF" : "CR");
				}
				return;
			}
		}
	}
	/* input row */
	int iy = input_y(), ih = input_h();
	if (y >= iy && y < iy + ih) {
		int send_x = W() - margin - ih;
		if (x >= send_x) {
			cmd_send();
			return;
		}
		if (!kb_open)
			kb_open_for_input();
		return;
	}
	if (kb_open)
		kb_close();
}

static void tap_add(int x, int y)
{
	if (kb_open) {
		kb_layout(kb_page, dp(24), 1, &kb_g);
		if (y >= kb_g.y) {
			kb_tap(x, y);
			return;
		}
	}
	if (in_back(x, y)) {
		close_add();
		return;
	}
	for (int i = 0; i < 4; i++) {
		int cx, cy, cw, ch;
		add_chip_rect(i, &cx, &cy, &cw, &ch);
		if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
			add_set_transport(ADD_TRANSPORT_VALUES[i]);
			return;
		}
	}
	for (int slot = 0; slot < 3; slot++) {
		if (slot == F_PORT && add_transport == IOT_BLE)
			continue;
		int row = add_field_row(slot);
		int by = add_box_y(row);
		if (x >= margin && x < W() - margin &&
		    y >= by - dp(18) && y < by + add_box_h()) {
			add_focus_field(slot);
			return;
		}
	}
	int by = add_buttons_y(), bh = add_buttons_h();
	if (y >= by && y < by + bh) {
		int bw = (W() - 2 * margin - dp(12)) / 2;
		if (x >= margin && x < margin + bw) {
			close_add();
			return;
		}
		if (x >= margin + bw + dp(12) && x < W() - margin) {
			add_submit();
			return;
		}
	}
	if (kb_open) {
		kb_close();
		add_focus = -1;
	}
}

static void tap_diag(int x, int y)
{
	for (int i = 0; i < 2; i++) {
		int tx, ty, tw, th;
		tab_rect(i, &tx, &ty, &tw, &th);
		if (x >= tx && x < tx + tw && y >= ty && y < ty + th) {
			view = i == 0 ? V_DEVICES : V_DIAG;
			return;
		}
	}
}

static void tap(int x, int y)
{
	if (view == V_CONSOLE)
		tap_console(x, y);
	else if (view == V_ADD)
		tap_add(x, y);
	else if (view == V_DIAG)
		tap_diag(x, y);
	else
		tap_devices(x, y);
}

/* ---------- suspend / resume (same contract as the other apps) ---------- */

static void suspend_app(const char *dest)
{
	if (!strcmp(dest, "control"))
		nv_save_backdrop();
	FILE *f = fopen("/opt/state/after_app", "w");
	if (f) {
		fprintf(f, "%s\n", dest);
		fclose(f);
	}
	sys_sync();
	nv_ui_release();
	raise(SIGSTOP);
	for (int i = 0; i < 60; i++) {
		if (nv_ui_init() == 0)
			break;
		sys_sleep_ms(100);
		if (i == 59)
			sys_exit(1);
	}
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	gbot = nv_gesture_strip_height();
	if (gbot < dp(24))
		gbot = dp(24);
	if (gbot > dp(84))
		gbot = dp(84);
	nv_drain_input();
	draw();
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_NOTIF:
		suspend_app("control");
		break;
	case NV_GESTURE_HOME:
		suspend_app("home");
		break;
	case NV_GESTURE_RECENTS:
		suspend_app("recents");
		break;
	case NV_GESTURE_BACK:
		if (kb_open) {
			kb_close();
			add_focus = -1;
		} else if (view == V_CONSOLE) {
			leave_console();
		} else if (view == V_ADD) {
			close_add();
		} else if (view == V_DIAG) {
			view = V_DEVICES;
		} else {
			running = 0;
		}
		break;
	default:
		break;
	}
}

/* ---------- background pump ---------- */

static int tick(long long now)
{
	int changed = 0;
	if (scanning) {
		int added = 0;
		if (scan_wifi_ok)
			added += iot_wifi_scan_poll(devs, MAX_DEVS, &ndevs, now);
		if (scan_bt_ok)
			added += iot_bt_scan_poll(devs, MAX_DEVS, &ndevs, now);
		if (added > 0) {
			scan_found += added;
			changed = 1;
		}
		if (now >= scan_end_ms) {
			scan_stop(1);
			changed = 1;
		} else if (now - last_scan_redraw >= 400) {
			last_scan_redraw = now;
			changed = 1;
		}
	}
	if (now - last_usb_ms >= 1500) {
		last_usb_ms = now;
		if (usb_refresh())
			changed = 1;
	}
	for (int i = 0; i < IOT_MAX_LINKS; i++) {
		struct iot_link *l = iot_link_at(i);
		if (!l)
			continue;
		int st = l->state, lc = l->log_count;
		long rx = l->rx_bytes, tx = l->tx_bytes;
		iot_link_pump(l, now);
		if (l->state != st || l->log_count != lc || l->rx_bytes != rx ||
		    l->tx_bytes != tx)
			changed = 1;
	}
	if (toast_until && now >= toast_until) {
		toast_until = 0;
		changed = 1;
	}
	return changed;
}

/* ---------- debug channel (same shape as nova-files/weather) ---------- */

static void debug_frame(void)
{
	if (access(DBG_DIR "/want_frame", F_OK) != 0)
		return;
	unlink(DBG_DIR "/want_frame");
	const struct nv_fb *f = nv_fb();
	FILE *fp = fopen(DBG_DIR "/frame.ppm", "wb");
	if (!fp)
		return;
	fprintf(fp, "P6\n%d %d\n255\n", f->w, f->h);
	const uint8_t *base = (f->dbl && f->mem2) ? f->mem2 : f->mem;
	for (int y = 0; y < f->h; y++) {
		if (f->rgb565) {
			const uint16_t *row =
				(const uint16_t *)(base + (size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint16_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(((v >> 11) & 0x1f) * 255 / 31),
					(unsigned char)(((v >> 5) & 0x3f) * 255 / 63),
					(unsigned char)((v & 0x1f) * 255 / 31)
				};
				fwrite(p, 1, 3, fp);
			}
		} else {
			const uint32_t *row = (const uint32_t *)(base +
					(size_t)y * (size_t)f->stride);
			for (int x = 0; x < f->w; x++) {
				uint32_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(v >> 16),
					(unsigned char)(v >> 8),
					(unsigned char)v
				};
				fwrite(p, 1, 3, fp);
			}
		}
	}
	fclose(fp);
}

static void debug_cmd(void)
{
	FILE *f = fopen(DBG_DIR "/appcmd", "r");
	if (!f)
		return;
	char buf[128];
	if (fgets(buf, sizeof(buf), f)) {
		char *nl = strchr(buf, '\n');
		if (nl)
			*nl = 0;
		fclose(f);
		unlink(DBG_DIR "/appcmd");
		int x, y, dy;
		if (sscanf(buf, "tap %d %d", &x, &y) == 2) {
			tap(x, y);
			draw();
		} else if (sscanf(buf, "scroll %d", &dy) == 1) {
			if (view == V_DEVICES) {
				dev_scroll += dy;
				dev_scroll_clamp();
				draw();
			} else if (view == V_DIAG) {
				diag_scroll += dy;
				diag_scroll_clamp();
				draw();
			}
		} else if (!strcmp(buf, "quit")) {
			running = 0;
		}
		return;
	}
	fclose(f);
}

int main(void)
{
	if (nv_ui_init() < 0)
		return 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	gbot = nv_gesture_strip_height();
	if (gbot < dp(24))
		gbot = dp(24);
	if (gbot > dp(84))
		gbot = dp(84);
	nv_splash_draw("Nova IoT", "Đang khởi tạo...", 0, 15);

	init_paths();
	load_state();
	kb_vi = nv_read_int(KB_VI_PATH, 1);
	usb_refresh();
	last_usb_ms = now_ms();
	last_scan_redraw = 0;
	draw();

	int drag_last = -1;
	int voice_last = -1;
	while (running) {
		int voice_changed = 0;
		int vs = kb_voice_ui_state(NULL, 0);
		if (vs != voice_last) {
			voice_last = vs;
			voice_changed = 1;
			if (vs == KB_VOICE_LISTENING)
				toast("Đang nghe… chạm mic để dừng");
			else if (vs == KB_VOICE_TRANSCRIBING)
				toast("Đang nhận dạng…");
		}
		char vtext[512], verr[160];
		int vres = kb_voice_poll(vtext, sizeof(vtext), verr, sizeof(verr));
		if (vres == 1) {
			struct edit_field fs;
			struct edit_field *f = (view == V_ADD && add_focus == F_PORT)
						       ? NULL : active_field(&fs);
			if (f) {
				kb_telex_end(&tl);
				field_insert_text(f, vtext);
			}
			voice_changed = 1;
		} else if (vres < 0) {
			toast("%s", verr[0] ? verr : "Không nhận dạng được giọng nói.");
			voice_changed = 1;
		}
		if (voice_changed)
			draw();
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			drag_last = -1;
			tap(x, y);
			if (running)
				draw();
		} else if (ev == NV_EV_DRAG) {
			if (drag_last >= 0 && (view == V_DEVICES || view == V_DIAG)) {
				int dy = y - drag_last;
				if (view == V_DEVICES) {
					dev_scroll -= dy;
					dev_scroll_clamp();
				} else {
					diag_scroll -= dy;
					diag_scroll_clamp();
				}
				draw();
			}
			drag_last = y;
		} else if (ev == NV_EV_DROP) {
			drag_last = -1;
		} else if (ev == NV_EV_GESTURE) {
			drag_last = -1;
			gesture(nv_gesture_kind());
			if (running)
				draw();
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else {
			long long now = now_ms();
			if (tick(now))
				draw();
			else
				nv_wait(50);
			debug_cmd();
			debug_frame();
		}
	}
	scan_stop(0);
	return 0;
}
