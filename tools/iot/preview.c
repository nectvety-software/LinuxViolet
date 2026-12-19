/* Host-side preview for nova-iot.
 *
 * Mocks the nova-ui surface with an in-memory 1080x2340 canvas, stubs the
 * transport layer with sample data and dumps the app screens to PPM so the
 * layout can be reviewed without the device.
 *
 * Build (from the repo root, on Linux/WSL/Windows-MSYS):
 *   gcc -O1 -I tools/ui-kit -I tools/iot -o out/iot-preview-bin \
 *       tools/iot/preview.c tools/ui-kit/nova-kb.c tools/iot/iot_core.c -lm
 *   ./out/iot-preview-bin
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "nova-clipboard.h"
#include "iot.h"

#define PW 1080
#define PH 2340
#define MAXD 2340

static uint32_t canvas[MAXD][MAXD];
static struct nv_fb mock_fb = { .w = PW, .h = PH, .bpp = 32, .stride = PW * 4 };

const struct nv_fb *nv_fb(void) { return &mock_fb; }
void nv_present(void) {}
void nv_splash_draw(const char *title, const char *subtitle,
                    unsigned icon_cp, int percent)
{
	(void)title; (void)subtitle; (void)icon_cp; (void)percent;
}

void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > mock_fb.w) w = mock_fb.w - x;
	if (y + h > mock_fb.h) h = mock_fb.h - y;
	if (w <= 0 || h <= 0)
		return;
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++)
			canvas[y + j][x + i] = rgb;
}

static int misqrt(int v)
{
	int r = 0;
	while ((r + 1) * (r + 1) <= v)
		r++;
	return r;
}

static void mr_span(int yy, int x, int y, int w, int h, int r, int *x0, int *x1)
{
	(void)y;
	if (yy < 0 || yy >= h || w <= 0) {
		*x0 = *x1 = 0;
		return;
	}
	int ins = 0;
	if (yy < r) {
		int dy = r - yy - 1;
		ins = r - misqrt(r * r - dy * dy);
	} else if (yy >= h - r) {
		int dy = yy - (h - r);
		ins = r - misqrt(r * r - dy * dy);
	}
	*x0 = x + ins;
	*x1 = x + w - ins;
}

void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb)
{
	if (w <= 0 || h <= 0)
		return;
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	for (int yy = 0; yy < h; yy++) {
		int x0, x1;
		mr_span(yy, 0, 0, w, h, r, &x0, &x1);
		nv_fill(x + x0, y + yy, x1 - x0, 1, rgb);
	}
}

void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb)
{
	if (w <= 0 || h <= 0 || t <= 0)
		return;
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	int ir = r - t > 0 ? r - t : 0;
	for (int yy = 0; yy < h; yy++) {
		int o0, o1;
		mr_span(yy, 0, 0, w, h, r, &o0, &o1);
		int i0, i1;
		mr_span(yy - t, 0, 0, w - 2 * t, h - 2 * t, ir, &i0, &i1);
		i0 += t;
		i1 += t;
		if (i1 <= i0) {
			nv_fill(x + o0, y + yy, o1 - o0, 1, rgb);
			continue;
		}
		nv_fill(x + o0, y + yy, i0 - o0, 1, rgb);
		nv_fill(x + i1, y + yy, o1 - i1, 1, rgb);
	}
}

uint32_t nv_mix(uint32_t a, uint32_t b, int t)
{
	if (t < 0) t = 0;
	if (t > 255) t = 255;
	int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
	int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
	int r = ar + (br - ar) * t / 255;
	int g = ag + (bg - ag) * t / 255;
	int bl = ab + (bb - ab) * t / 255;
	return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

#define STB_TRUETYPE_IMPLEMENTATION
#include "../ui-kit/preview-ttf.h"

/* Text is blended over whatever the app already painted, the way the device
 * does it, so a preview shows the same anti-aliased edges. */
void pv_blend(int x, int y, uint32_t rgb, int a)
{
	if (x < 0 || y < 0 || x >= mock_fb.w || y >= mock_fb.h)
		return;
	uint32_t bg = canvas[y][x];
	int r = (bg >> 16) & 255, g = (bg >> 8) & 255, b = bg & 255;
	int fr = (rgb >> 16) & 255, fg = (rgb >> 8) & 255, fb = rgb & 255;
	r += (fr - r) * a / 255;
	g += (fg - g) * a / 255;
	b += (fb - b) * a / 255;
	canvas[y][x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void nv_text_center(int y, int s, uint32_t rgb, const char *str)
{
	int x = (mock_fb.w - nv_textw(s, str)) / 2;
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
	int x = xr - nv_textw(s, str);
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

/* Material Icons glyphs through stb_truetype, centred like nova-ui does. */
static stbtt_fontinfo pv_ifont;
static unsigned char *pv_idata;
static int pv_istate;

static int pvi_load(void)
{
	if (pv_istate)
		return pv_istate > 0;
	pv_istate = -1;
	static const char *cand[] = {
		"tools/ui-kit/fonts/MaterialIcons-Regular.ttf",
		"../ui-kit/fonts/MaterialIcons-Regular.ttf",
		"../../tools/ui-kit/fonts/MaterialIcons-Regular.ttf",
		"/usr/share/fonts/MaterialIcons.ttf",
	};
	const char *path = getenv("NOVA_ICON_FONT_FILE");
	if (path && !*path)
		path = NULL;
	FILE *f = NULL;
	if (path) {
		f = fopen(path, "rb");
	} else {
		for (int i = 0; i < (int)(sizeof(cand) / sizeof(cand[0])) && !f; i++)
			f = fopen(cand[i], "rb");
	}
	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0 || len > 8 * 1024 * 1024) {
		fclose(f);
		return 0;
	}
	pv_idata = (unsigned char *)malloc((size_t)len);
	if (!pv_idata || fread(pv_idata, 1, (size_t)len, f) != (size_t)len ||
	    !stbtt_InitFont(&pv_ifont, pv_idata, 0)) {
		free(pv_idata);
		pv_idata = NULL;
		fclose(f);
		return 0;
	}
	fclose(f);
	pv_istate = 1;
	return 1;
}

void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp)
{
	if (size <= 0 || !pvi_load())
		return;
	float scale = stbtt_ScaleForPixelHeight(&pv_ifont, (float)size);
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	stbtt_GetCodepointBitmapBox(&pv_ifont, (int)cp, scale, scale, &x0, &y0,
				    &x1, &y1);
	int gw = 0, gh = 0, gx = 0, gy = 0;
	unsigned char *bm = stbtt_GetCodepointBitmap(&pv_ifont, 0, scale, (int)cp,
						     &gw, &gh, &gx, &gy);
	if (!bm)
		return;
	int penx = cx - (x0 + x1) / 2;
	int basey = cy - (y0 + y1) / 2;
	for (int j = 0; j < gh; j++)
		for (int i = 0; i < gw; i++) {
			int a = bm[j * gw + i];
			if (a)
				pv_blend(penx + gx + i, basey + gy + j, rgb, a);
		}
	stbtt_FreeBitmap(bm, NULL);
}

int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_gesture_kind(void) { return 0; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
void nv_drain_input(void) {}
void nv_save_backdrop(void) {}
int nv_gesture_strip_height(void) { return 170; }
int nv_back_strip_width(void) { return 90; }
int nv_status_strip_height(void) { return 150; }

/* Status bar mocks. tools/ui-kit/nova-status.c pulls in POSIX sockets that
 * MinGW does not ship, so the preview links these instead; the layout
 * mirrors the real strip (clock left, signal/Wi-Fi/battery right). */
int nv_status_height(void)
{
	const struct nv_fb *f = nv_fb();
	int u = (f->w < f->h ? f->w : f->h) / 360;
	return 24 * (u < 1 ? 1 : u);
}

void nv_status_collect(struct nv_status_info *si)
{
	memset(si, 0, sizeof(*si));
	si->cap = 87;
	si->charging = 0;
	si->wifi = 1;
	si->wifi_bars = 3;
	si->bars = 3;
}

void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim)
{
	const struct nv_fb *f = nv_fb();
	if (!f || f->w <= 0)
		return;
	int u = (f->w < f->h ? f->w : f->h) / 360;
	if (u < 1)
		u = 1;
	int h = nv_status_height();
	int cy = h / 2;
	int cell = 18 * u;
	int ps = u > 1 ? u - 1 : 1;
	char pc[16];
	nv_text(16 * u, cy - 8 * u, u, fg, "14:30");
	if (si->cap >= 0)
		snprintf(pc, sizeof(pc), "%d%%", si->cap > 100 ? 100 : si->cap);
	else
		snprintf(pc, sizeof(pc), "--");
	int xr = f->w - 16 * u;
	int tr = xr - cell - 4 * u;
	nv_text_right(tr, cy - 8 * ps, ps, fg, pc);
	nv_icon(xr - cell / 2, cy, cell, fg, 0xE1A4);
	int wcx = tr - nv_textw(ps, pc) - 8 * u - cell / 2;
	nv_icon(wcx, cy, cell, si->wifi ? NV_ACCENT : dim, 0xE63E);
	nv_icon(wcx - cell - 4 * u, cy, cell, fg, 0xE20B);
}

/* The status mocks above replaced nova-status.c; the theme tokens and
 * battery/network sysfs readers below are still needed by the UI code. */
struct nv_theme_t nv_theme_state;
static const struct nv_theme_t preview_theme_dark = {
	.bg = 0x0f1317, .surface = 0x171c22, .surface_hi = 0x20262e,
	.surface_lo = 0x0b0e12, .border = 0x2c353f, .divider = 0x232b34,
	.text = 0xf2f5f7, .text2 = 0xa7b3be, .text3 = 0x71808c,
	.accent = 0x2bb095, .accent_hi = 0x43cfb2, .accent_soft = 0x14352f,
	.on_accent = 0x032019, .danger = 0xff5d5d, .warn = 0xf3b34d,
	.success = 0x37c994, .info = 0x4cb8ff, .scrim = 0x07090c, .dark = 1
};
static const struct nv_theme_t preview_theme_light = {
	.bg = 0xf4f6f7, .surface = 0xffffff, .surface_hi = 0xeef2f4,
	.surface_lo = 0xe6ebee, .border = 0xcfd9e0, .divider = 0xdae2e8,
	.text = 0x151f29, .text2 = 0x53626e, .text3 = 0x83919c,
	.accent = 0x128f79, .accent_hi = 0x2bb095, .accent_soft = 0xd8efe9,
	.on_accent = 0xffffff, .danger = 0xd64040, .warn = 0xa87312,
	.success = 0x148a5d, .info = 0x0f7cc7, .scrim = 0xdfe6ea, .dark = 0
};
const struct nv_theme_t *nv_theme(void) { return &nv_theme_state; }
int nv_theme_is_dark(void) { return nv_theme_state.dark; }
void nv_theme_set_dark(int dark)
{
	nv_theme_state = dark ? preview_theme_dark : preview_theme_light;
}

int nv_read_int(const char *path, int def)
{
	if (strstr(path, "capacity")) return 87;
	if (strstr(path, "voltage_now")) return 4100000;
	if (strstr(path, "current_now")) return 500000;
	return def;
}

int nv_read_str(const char *path, char *buf, int len)
{
	if (!len) return -1;
	if (strstr(path, "status")) { snprintf(buf, (size_t)len, "Discharging"); return 0; }
	if (strstr(path, "operstate")) { snprintf(buf, (size_t)len, "up"); return 0; }
	buf[0] = 0;
	return -1;
}

/* Clipboard stubs for nova-kb.c (the preview does not open the panel). */
int nv_clip_count(void) { return 0; }
int nv_clip_kind(int idx) { (void)idx; return -1; }
int nv_clip_label(int idx, char *out, size_t cap)
{
	(void)idx;
	if (cap) out[0] = 0;
	return -1;
}
int nv_clip_text(int idx, char *out, size_t cap)
{
	(void)idx;
	if (cap) out[0] = 0;
	return -1;
}
int nv_clip_paths(int idx, char *out, size_t cap)
{
	(void)idx;
	if (cap) out[0] = 0;
	return -1;
}

/* ---------- transport stubs (sample data instead of real sockets) ---------- */

static struct iot_link pv_link;
static int pv_link_on;

struct iot_link *iot_link_at(int slot)
{
	return (slot == 0 && pv_link_on) ? &pv_link : NULL;
}

struct iot_link *iot_link_start(const struct iot_device *d, int eol,
				long long now)
{
	(void)d; (void)eol; (void)now;
	return NULL;
}
void iot_link_close(struct iot_link *l) { (void)l; pv_link_on = 0; }
void iot_link_pump(struct iot_link *l, long long now) { (void)l; (void)now; }
int iot_link_send_line(struct iot_link *l, const char *line)
{
	if (l && line)
		iot_log_push(l, IOT_LOG_TX, line);
	return 0;
}

int iot_wifi_scan_begin(void) { return 0; }
int iot_wifi_scan_poll(struct iot_device *out, int max, int *count,
		       long long now)
{
	(void)out; (void)max; (void)count; (void)now;
	return 0;
}
void iot_wifi_scan_end(void) {}
int iot_wifi_diag(char *iface, int ifcap, char *ip, int ipcap, int *up)
{
	snprintf(iface, (size_t)ifcap, "wlan0");
	snprintf(ip, (size_t)ipcap, "192.168.1.57");
	if (up) *up = 1;
	return 0;
}

int iot_bt_scan_begin(int want_classic, int want_ble)
{
	(void)want_classic; (void)want_ble;
	return -1;
}
int iot_bt_scan_poll(struct iot_device *out, int max, int *count,
		     long long now)
{
	(void)out; (void)max; (void)count; (void)now;
	return 0;
}
int iot_bt_scan_active(void) { return 0; }
void iot_bt_scan_end(void) {}
int iot_bt_power_on(void) { return -1; }
const char *iot_bt_last_error(void)
{
	return "Không có bộ điều khiển Bluetooth (hci0)";
}
int iot_bt_diag(char *state, int scap, int *hci_present, int *rfkill_soft,
		int *rfkill_hard)
{
	if (state && scap > 0)
		snprintf(state, (size_t)scap,
			 "Không có hci0 (driver/firmware WCN3990 chưa nạp)");
	if (hci_present) *hci_present = 0;
	if (rfkill_soft) *rfkill_soft = 0;
	if (rfkill_hard) *rfkill_hard = 0;
	return -1;
}

int iot_usb_enumerate(struct iot_device *out, int max)
{
	(void)out; (void)max;
	return 0;
}
int iot_usb_reset(struct iot_link *l) { (void)l; return -1; }
int iot_usb_diag(char *drivers, int dcap, char *ports, int pcap, char *role,
		 int rcap)
{
	snprintf(drivers, (size_t)dcap, "cdc_acm, usbserial");
	snprintf(ports, (size_t)pcap, "ttyACM0 (ESP32-S3) · ttyUSB0 (CP2102)");
	snprintf(role, (size_t)rcap, "host");
	return 0;
}

/* The app is included into this translation unit so its static helpers can
 * be called directly. Its main() is renamed. */
#define main nova_iot_main
#include "main.c"
#undef main

/* ---------- sample screens ---------- */

static void seed_devices(void)
{
	struct iot_device *d;
	memset(devs, 0, sizeof(devs));
	ndevs = 0;

	d = &devs[ndevs++];
	d->transport = IOT_WIFI;
	snprintf(d->name, sizeof(d->name), "ESP32-S3 phòng khách");
	snprintf(d->address, sizeof(d->address), "192.168.1.23");
	d->port = 4210;
	d->model = IOT_M_ESP32S3;
	d->saved = 1;
	snprintf(d->detail, sizeof(d->detail), "fw 1.4.2");

	d = &devs[ndevs++];
	d->transport = IOT_WIFI;
	snprintf(d->name, sizeof(d->name), "ESP32-C6 cảm biến");
	snprintf(d->address, sizeof(d->address), "192.168.1.41");
	d->port = 4210;
	d->model = IOT_M_ESP32C6;
	snprintf(d->detail, sizeof(d->detail), "NovaIoT UDP :4210");

	d = &devs[ndevs++];
	d->transport = IOT_BLE;
	snprintf(d->name, sizeof(d->name), "ESP32-C6 BLE");
	snprintf(d->address, sizeof(d->address), "A4:CF:12:6B:90:3E");
	d->model = IOT_M_ESP32C6;
	d->rssi = -58;
	snprintf(d->detail, sizeof(d->detail), "BLE · dịch vụ FFE0");

	d = &devs[ndevs++];
	d->transport = IOT_BT_SPP;
	snprintf(d->name, sizeof(d->name), "ESP32 điều khiển relay");
	snprintf(d->address, sizeof(d->address), "30:AE:A4:1F:22:9C");
	d->port = 1;
	d->model = IOT_M_ESP32;
	d->rssi = -67;
	snprintf(d->detail, sizeof(d->detail), "BT cổ điển · SPP");

	d = &devs[ndevs++];
	d->transport = IOT_USB;
	snprintf(d->name, sizeof(d->name), "ESP32-S3 USB CDC");
	snprintf(d->address, sizeof(d->address), "/dev/ttyACM0");
	d->port = 115200;
	d->model = IOT_M_ESP32S3;
	snprintf(d->detail, sizeof(d->detail), "ESP32 USB Serial/JTAG · 303A:1001");

	d = &devs[ndevs++];
	d->transport = IOT_USB;
	snprintf(d->name, sizeof(d->name), "ESP32 CP2102");
	snprintf(d->address, sizeof(d->address), "/dev/ttyUSB0");
	d->port = 115200;
	d->model = IOT_M_ESP32;
	d->saved = 1;
	snprintf(d->detail, sizeof(d->detail), "CP2102/CP2102N · 10C4:EA60");
}

static void seed_link(void)
{
	memset(&pv_link, 0, sizeof(pv_link));
	pv_link_on = 1;
	pv_link.in_use = 1;
	pv_link.transport = IOT_WIFI;
	pv_link.state = IOT_LINK_ONLINE;
	pv_link.eol = IOT_EOL_LF;
	snprintf(pv_link.name, sizeof(pv_link.name), "ESP32-S3 phòng khách");
	snprintf(pv_link.address, sizeof(pv_link.address), "192.168.1.23");
	pv_link.port = 4210;
	pv_link.model = IOT_M_ESP32S3;
	snprintf(pv_link.status, sizeof(pv_link.status), "Đã kết nối");
	iot_log_push(&pv_link, IOT_LOG_INFO, "Đang kết nối Wi-Fi tới 192.168.1.23…");
	iot_log_push(&pv_link, IOT_LOG_INFO, "Đã kết nối ESP32-S3 phòng khách (Wi-Fi)");
	iot_log_push(&pv_link, IOT_LOG_TX, "status");
	iot_log_push(&pv_link, IOT_LOG_RX,
		     "OK uptime=1482s heap=214560 wifi_rssi=-52 temp=28.5");
	iot_log_push(&pv_link, IOT_LOG_TX, "led 2 1");
	iot_log_push(&pv_link, IOT_LOG_RX, "OK led=2 state=on");
	iot_log_push(&pv_link, IOT_LOG_TX, "gpio read 4");
	iot_log_push(&pv_link, IOT_LOG_RX, "OK gpio4=1");
	iot_log_push(&pv_link, IOT_LOG_TX, "reboot");
	iot_log_push(&pv_link, IOT_LOG_ERR, "LỖI: thiết bị khởi động lại");
	pv_link.tx_bytes = 27;
	pv_link.rx_bytes = 138;
}

static void dump(const char *name)
{
	char path[256];
	snprintf(path, sizeof(path), "out/iot-preview/%s", name);
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "cannot write %s\n", path);
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", PW, PH);
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			uint32_t v = canvas[y][x];
			unsigned char p[3] = { (unsigned char)(v >> 16),
					       (unsigned char)(v >> 8),
					       (unsigned char)v };
			fwrite(p, 1, 3, f);
		}
	fclose(f);
	printf("png-source: %s\n", path);
}

int main(void)
{
	nv_theme_state = preview_theme_dark;
	ui_u = (PW < PH ? PW : PH) / 360;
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
	snprintf(dev_path, sizeof(dev_path), "out/iot-preview/state/iot_devices");
	snprintf(set_path, sizeof(set_path), "out/iot-preview/state/iot_settings");
	kb_vi = 1;

	/* 1. device list (dark) with every transport */
	seed_devices();
	view = V_DEVICES;
	cur_dev = -1;
	filter = -1;
	kb_close();
	draw();
	dump("iot_devices.ppm");

	/* 2. device list filtered to Bluetooth */
	filter = 2;
	draw();
	dump("iot_devices_bt.ppm");
	filter = -1;

	/* 3. scanning state with a transport note (no hci0 on violet) */
	scanning = 1;
	scan_wifi_ok = 1;
	scan_bt_ok = 0;
	scan_found = 2;
	snprintf(scan_note, sizeof(scan_note),
		 "Bluetooth: Không có bộ điều khiển Bluetooth (hci0)");
	draw();
	dump("iot_devices_scanning.ppm");
	scanning = 0;
	scan_wifi_ok = 0;
	scan_note[0] = 0;

	/* 4. empty list */
	{
		int saved_ndevs = ndevs;
		ndevs = 0;
		draw();
		dump("iot_devices_empty.ppm");
		ndevs = saved_ndevs;
		filter = -1;
	}

	/* 5. console online with a log */
	seed_devices();
	cur_dev = 0;
	view = V_CONSOLE;
	seed_link();
	snprintf(cmd_text, sizeof(cmd_text), "led 2 1");
	cmd_len = (int)strlen(cmd_text);
	draw();
	dump("iot_console.ppm");

	/* 6. console with the shared keyboard open */
	kb_open = 1;
	kb_page = 0;
	kb_shift = 0;
	draw();
	dump("iot_console_kb.ppm");
	kb_open = 0;

	/* 7. console before connecting */
	cur_dev = 1;
	pv_link_on = 0;
	cmd_text[0] = 0;
	cmd_len = 0;
	draw();
	dump("iot_console_idle.ppm");

	/* 8. add-device form, with and without keyboard */
	open_add();
	add_transport = IOT_USB;
	snprintf(add_port, sizeof(add_port), "115200");
	add_port_len = (int)strlen(add_port);
	snprintf(add_name, sizeof(add_name), "ESP32-S3 bàn làm việc");
	add_name_len = (int)strlen(add_name);
	draw();
	dump("iot_add.ppm");
	add_focus = F_ADDR;
	kb_open_for_input();
	kb_page = 1;
	snprintf(add_addr, sizeof(add_addr), "AA:BB:CC:DD:EE:FF");
	add_addr_len = (int)strlen(add_addr);
	draw();
	dump("iot_add_kb.ppm");
	kb_close();
	add_focus = -1;
	view = V_DEVICES;

	/* 9. diagnostics */
	view = V_DIAG;
	diag_scroll = 0;
	draw();
	dump("iot_diag.ppm");
	diag_scroll = dp(430);
	draw();
	dump("iot_diag_models.ppm");
	diag_scroll = 0;
	view = V_DEVICES;

	/* 10. light theme: list, console, add, diag */
	nv_theme_set_dark(0);
	seed_devices();
	filter = -1;
	view = V_DEVICES;
	draw();
	dump("iot_devices_light.ppm");
	cur_dev = 0;
	view = V_CONSOLE;
	seed_link();
	snprintf(cmd_text, sizeof(cmd_text), "led 2 1");
	cmd_len = (int)strlen(cmd_text);
	draw();
	dump("iot_console_light.ppm");
	open_add();
	add_transport = IOT_WIFI;
	snprintf(add_port, sizeof(add_port), "4210");
	add_port_len = (int)strlen(add_port);
	draw();
	dump("iot_add_light.ppm");
	view = V_DIAG;
	diag_scroll = 0;
	draw();
	dump("iot_diag_light.ppm");
	return 0;
}
