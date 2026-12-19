/* nova-camera - USB (UVC) camera app: live preview, JPEG photos, AVI video.
 *
 * The built-in sensors of violet need the Android CamX HAL and are not
 * supported; this app drives any UVC webcam on /dev/video*.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "cam.h"
#include "faceid.h"

#define MAX_CAMS 8
#define SAVE_DIR "/opt/state/DCIM"

static int ui_u = 3;
static int margin, sbh;
static int running = 1;

static char toast_msg[128];
static int64_t toast_until;

static char cams_path[MAX_CAMS][32];
static char cams_name[MAX_CAMS][32];
static int ncams;
static int cam_i = -1;
static int64_t rescan_at;

static int open_index(int idx);

static const unsigned char *rgb;
static int rgbw, rgbh;
static int preview_ok;

static char rec_path[192];

static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void toast(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(toast_msg, sizeof(toast_msg), fmt, ap);
	va_end(ap);
	toast_until = now_ms() + 3000;
}

static void trunc(char *dst, size_t dlen, const char *src, int maxpx, int s)
{
	int maxc = maxpx / (8 * s);
	if (maxc < 1)
		maxc = 1;
	snprintf(dst, dlen, "%.*s", maxc, src);
}

static void circle(int cx, int cy, int r, uint32_t col)
{
	if (r < 1)
		return;
	for (int dy = -r; dy <= r; dy++) {
		int dx = 0;
		while ((dx + 1) * (dx + 1) + dy * dy <= r * r)
			dx++;
		nv_fill(cx - dx, cy + dy, 2 * dx + 1, 1, col);
	}
}

static void rrect(int x, int y, int w, int h, int r, uint32_t col)
{
	if (r < 1) {
		nv_fill(x, y, w, h, col);
		return;
	}
	nv_fill(x + r, y, w - 2 * r, h, col);
	nv_fill(x, y + r, r, h - 2 * r, col);
	nv_fill(x + w - r, y + r, r, h - 2 * r, col);
	circle(x + r, y + r, r, col);
	circle(x + w - r, y + r, r, col);
	circle(x + r, y + h - r, r, col);
	circle(x + w - r, y + h - r, r, col);
}

/* ---------------- layout ---------------- */

static int top_h(void) { return sbh + dp(44); }
static int ctl_h(void) { return dp(96); }
static int ctl_y(void) { return H() - dp(24) - ctl_h(); }
static int preview_y(void) { return top_h(); }
static int preview_h(void) { return ctl_y() - top_h(); }

static int shutter_cx(void) { return W() / 2; }
static int ctl_cy(void) { return ctl_y() + ctl_h() / 2; }
static int shutter_r(void) { return dp(30); }
static int rec_cx(void) { return W() - dp(64); }
static int sw_cx(void) { return dp(64); }

/* ---------------- preview ---------------- */

static void blit_rgb(void)
{
	if (!preview_ok || !rgb || rgbw <= 0 || rgbh <= 0)
		return;
	int ax = 0, ay = preview_y(), aw = W(), ah = preview_h();
	int dw = aw, dh = aw * rgbh / rgbw;
	if (dh > ah) {
		dh = ah;
		dw = ah * rgbw / rgbh;
	}
	int ox = ax + (aw - dw) / 2;
	int oy = ay + (ah - dh) / 2;
	const struct nv_fb *fb = nv_fb();
	for (int y = 0; y < dh; y++) {
		int sy = y * rgbh / dh;
		const unsigned char *s = rgb + (size_t)sy * rgbw * 3;
		if (fb->rgb565) {
			uint16_t *row = (uint16_t *)(fb->mem + (size_t)(oy + y) * fb->stride) + ox;
			for (int x = 0; x < dw; x++) {
				const unsigned char *p = s + (size_t)(x * rgbw / dw) * 3;
				row[x] = (uint16_t)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
			}
		} else {
			uint32_t *row = (uint32_t *)(fb->mem + (size_t)(oy + y) * fb->stride) + ox;
			for (int x = 0; x < dw; x++) {
				const unsigned char *p = s + (size_t)(x * rgbw / dw) * 3;
				row[x] = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
			}
		}
	}
}

/* ---------------- ui ---------------- */

#define DBG_DIR "/opt/state/debug"

/* tools/debug.py talks to the launcher; support the same screen request
 * here so the camera UI can be captured over SSH as well. */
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
	for (int y = 0; y < f->h; y++) {
		if (f->rgb565) {
			const uint16_t *row = (const uint16_t *)(f->mem + (size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint16_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(((v >> 11) & 0x1f) * 255 / 31),
					(unsigned char)(((v >> 5) & 0x3f) * 255 / 63),
					(unsigned char)((v & 0x1f) * 255 / 31) };
				fwrite(p, 1, 3, fp);
			}
		} else {
			const uint32_t *row = (const uint32_t *)(f->mem + (size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint32_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(v >> 16),
					(unsigned char)(v >> 8),
					(unsigned char)v };
				fwrite(p, 1, 3, fp);
			}
		}
	}
	fclose(fp);
}

/* dwc3-msm role as seen by the controller: "peripheral" means the USB-C
 * port is owned by the RNDIS gadget (PC cable), so an OTG webcam cannot
 * enumerate until the cable is unplugged. */
static const char *usb_role(void)
{
	static char m[24];
	if (nv_read_str("/sys/devices/platform/soc/a600000.ssusb/mode", m, sizeof(m)) < 0)
		return "";
	return m;
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(40);
	int y = ctl_y() - dp(12) - h;
	int w = W() - 2 * margin;
	rrect(margin, y, w, h, dp(8), NV_PANEL2);
	nv_text_center(y + h / 2, 2, NV_TEXT, toast_msg);
}

static void draw(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	if (preview_ok)
		blit_rgb();
	else {
		const char *msg = cam_is_open() ? "Starting camera..." : "No USB camera";
		nv_text_center(preview_y() + preview_h() / 2 - dp(20), 3, NV_DIM, msg);
		if (!cam_is_open()) {
			nv_text_center(preview_y() + preview_h() / 2 + dp(20), 1, NV_DIM,
				       "Plug a UVC webcam into the USB-C port");
			const char *role = usb_role();
			if (!strcmp(role, "peripheral"))
				nv_text_center(preview_y() + preview_h() / 2 + dp(34), 1,
					       NV_WARN, "USB port in PC mode - unplug the cable to use OTG");
		}
	}

	/* top bar */
	nv_fill(0, 0, W(), top_h(), NV_BG);
	nv_fill(0, top_h() - dp(1), W(), dp(1), NV_DIVIDER);
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
	nv_text(margin, sbh + dp(12), 3, NV_TEXT, "<");
	nv_text_center(sbh + dp(12) + dp(16), 2, NV_TEXT, "Camera");
	if (cam_is_open()) {
		char info[64];
		snprintf(info, sizeof(info), "%dx%d %s %dfps", cam_width(), cam_height(),
			 cam_is_mjpeg() ? "MJPEG" : "YUYV", cam_fps());
		nv_text_right(W() - margin, sbh + dp(18), 1, NV_DIM, info);
	}
	if (cam_is_recording()) {
		int secs = cam_record_seconds();
		char t[32];
		snprintf(t, sizeof(t), "REC %02d:%02d", secs / 60, secs % 60);
		nv_text_right(W() - margin, sbh + dp(2), 1, NV_DANGER, t);
	}

	/* controls */
	nv_fill(0, ctl_y(), W(), H() - ctl_y(), NV_BG);
	int cy = ctl_cy();
	circle(shutter_cx(), cy, shutter_r(), NV_TEXT);
	circle(shutter_cx(), cy, shutter_r() - dp(4), NV_BG);
	circle(shutter_cx(), cy, shutter_r() - dp(9), cam_is_recording() ? 0x555c66 : NV_TEXT);

	if (cam_is_recording()) {
		int r = dp(22);
		int sq = dp(16);
		circle(rec_cx(), cy, r, NV_DANGER);
		nv_fill(rec_cx() - sq / 2, cy - sq / 2, sq, sq, NV_BG);
	} else {
		circle(rec_cx(), cy, dp(22), NV_DANGER);
		circle(rec_cx(), cy, dp(16), NV_BG);
	}
	nv_text(rec_cx() - dp(12), cy + dp(30), 1, NV_DIM, "REC");
	if (ncams > 1) {
		circle(sw_cx(), cy, dp(22), NV_PANEL2);
		nv_text(sw_cx() - dp(12), cy - dp(8), 2, NV_TEXT, "SW");
	}
	if (cam_i >= 0 && cam_i < ncams) {
		char nm[40];
		trunc(nm, sizeof(nm), cams_name[cam_i], W() / 2, 1);
		nv_text_center(sbh + dp(30), 1, NV_DIM, nm);
	}
	draw_toast();
	nv_present();
	debug_frame();
}

/* ---------------- capture ---------------- */

static void make_path(const char *prefix, const char *ext, char *out, int n)
{
	mkdir(SAVE_DIR, 0755);
	time_t t = time(NULL);
	struct tm tmv;
	localtime_r(&t, &tmv);
	char ts[32];
	strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tmv);
	snprintf(out, n, "%s/%s_%s.%s", SAVE_DIR, prefix, ts, ext);
}

static const char *base_name(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

static void take_photo(void)
{
	if (!cam_is_open()) {
		toast("No camera");
		return;
	}
	if (cam_is_recording()) {
		toast("Stop recording first");
		return;
	}
	char path[192];
	make_path("IMG", "jpg", path, sizeof(path));
	int ok = cam_save_still(path);
	if (!ok)
		ok = cam_save_preview(path);
	if (ok)
		toast("Saved %s", base_name(path));
	else
		toast("Photo failed");
}

static void toggle_record(void)
{
	if (!cam_is_open()) {
		toast("No camera");
		return;
	}
	if (cam_is_recording()) {
		cam_record_stop();
		toast("Saved %s", base_name(rec_path));
		return;
	}
	make_path("VID", "avi", rec_path, sizeof(rec_path));
	if (cam_record_start(rec_path))
		toast("Recording %s", base_name(rec_path));
	else
		toast("Cannot record");
}

/* ---------------- input ---------------- */

static void tap(int x, int y)
{
	if (y < top_h() && x < dp(64)) {
		running = 0;
		return;
	}
	if (y < ctl_y() - dp(8) || y >= H() - dp(24))
		return;
	int cy = ctl_cy();
	int dx = x - shutter_cx(), dy = y - cy;
	if (dx * dx + dy * dy <= shutter_r() * shutter_r() * 2) {
		take_photo();
		return;
	}
	dx = x - rec_cx();
	if (dx * dx + dy * dy <= dp(22) * dp(22) * 2) {
		toggle_record();
		return;
	}
	if (ncams > 1) {
		dx = x - sw_cx();
		if (dx * dx + dy * dy <= dp(22) * dp(22) * 2) {
			if (cam_is_recording())
				cam_record_stop();
			cam_close();
			int start = cam_i >= 0 ? cam_i : -1;
			for (int k = 1; k <= ncams; k++) {
				if (open_index((start + k + ncams) % ncams))
					break;
			}
			return;
		}
	}
}

static void suspend_app(const char *dest)
{
	if (!strcmp(dest, "control"))
		nv_save_backdrop();
	FILE *f = fopen("/opt/state/after_app", "w");
	if (f) {
		fprintf(f, "%s\n", dest);
		fclose(f);
	}
	sync();
	nv_ui_release();
	raise(SIGSTOP);
	for (int i = 0; i < 60; i++) {
		if (nv_ui_init() == 0)
			break;
		usleep(100 * 1000);
		if (i == 59)
			_exit(1);
	}
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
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
	case NV_GESTURE_APP_PREV:
		suspend_app("prev");
		break;
	case NV_GESTURE_APP_NEXT:
		suspend_app("next");
		break;
	case NV_GESTURE_BACK:
		running = 0;
		break;
	default:
		break;
	}
}

/* ---------------- camera lifecycle ---------------- */

static int pump(void)
{
	const void *data;
	int len;
	int r = cam_frame(30, &data, &len);
	if (r < 0) {
		if (cam_is_recording())
			cam_record_stop();
		cam_close();
		cam_i = -1;
		preview_ok = 0;
		toast("Camera disconnected");
		rescan_at = now_ms() + 1000;
		return 0;
	}
	if (r == 0)
		return 0;
	if (cam_decode(data, len, &rgb, &rgbw, &rgbh))
		preview_ok = 1;
	if (cam_is_recording())
		cam_record_frame(data, len);
	return 1;
}

/* open+capture one node; a device can pass the scan and still refuse to
 * stream, so callers walk the list until one works */
static int open_index(int idx)
{
	if (cam_open(cams_path[idx]) < 0)
		return 0;
	if (cam_start() < 0) {
		cam_close();
		return 0;
	}
	cam_i = idx;
	preview_ok = 0;
	return 1;
}

static void rescan(void)
{
	ncams = cam_scan(cams_path, cams_name, MAX_CAMS);
	rescan_at = now_ms() + 2000;
	if (ncams == 0) {
		cam_i = -1;
		return;
	}
	int first = (cam_i >= 0 && cam_i < ncams) ? cam_i : 0;
	for (int k = 0; k < ncams; k++) {
		if (open_index((first + k) % ncams))
			return;
	}
	cam_i = -1;
}

static void scan_report(void)
{
	char paths[MAX_CAMS][32], names[MAX_CAMS][32];
	int n = cam_scan(paths, names, MAX_CAMS);
	const char *role = usb_role();
	printf("usb role: %s\n", role[0] ? role : "?");
	printf("cameras: %d\n", n);
	for (int i = 0; i < n; i++) {
		printf("%s  %s", paths[i], names[i]);
		if (cam_open(paths[i]) == 0) {
			printf("  %dx%d %s %dfps", cam_width(), cam_height(),
			       cam_is_mjpeg() ? "MJPEG" : "YUYV", cam_fps());
			if (cam_start() == 0) {
				const void *data;
				int len;
				if (cam_frame(1000, &data, &len) == 1)
					printf("  frame %d bytes", len);
				cam_stop();
			}
			cam_close();
		}
		printf("\n");
	}
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "--scan")) {
		scan_report();
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "--faceid"))
		return faceid_cli_main(argc - 1, argv + 1);
	if (nv_ui_init() < 0)
		return 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = dp(24);
	nv_splash_draw("Camera", "Đang tìm camera...", 0xE412, 20);
	rescan();
	draw();
	while (running) {
		int got = cam_is_open() ? pump() : 0;
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			tap(x, y);
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;   /* power key */
		}
		if (!cam_is_open() && now_ms() >= rescan_at)
			rescan();
		if (!got && !cam_is_open())
			nv_wait(60);
		draw();
	}
	if (cam_is_recording())
		cam_record_stop();
	cam_close();
	return 0;
}
