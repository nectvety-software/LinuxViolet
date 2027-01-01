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
#include "nova-isp.h"
#include "faceid.h"

/* stb_image_write implementation lives in cam.c */
int stbi_write_jpg(const char *filename, int w, int h, int comp,
		   const void *data, int quality);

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

/* Built-in IMX586 CAM pipeline backend (nova-isp.c). */
static int isp_mode;
static int isp_fail;

static int open_index(int idx);

static const unsigned char *rgb;
static int rgbw, rgbh;
static int preview_ok;

static char rec_path[192];

/* iOS-style camera chrome: zoom pills, mode tabs, grid, ratio, flash. */
#define N_ZOOM 4
static const int ZOOM_PCT[N_ZOOM] = { 100, 200, 500, 1000 };
static const char *ZOOM_LBL[N_ZOOM] = { "1×", "2", "5", "10" };
static int zoom_idx;
static int cam_mode;        /* 0 = PHOTO, 1 = VIDEO */
static int ratio_idx;       /* 0 = 4:3, 1 = 1:1, 2 = 16:9 */
static int flash_on;
static int grid_on = 1;
static unsigned char thumb_rgb[72 * 96 * 3];
static int thumb_w, thumb_h, thumb_ok;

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

static int top_h(void) { return sbh + dp(46); }
static int ctl_h(void) { return dp(196); }
static int ctl_y(void) { return H() - dp(18) - ctl_h(); }
static int preview_h(void) { return ctl_y(); }

static int zoom_row_y(void) { return ctl_y() + dp(10); }
static int mode_row_y(void) { return ctl_y() + dp(50); }
static int btn_cy(void) { return ctl_y() + dp(126); }

static int shutter_cx(void) { return W() / 2; }
static int shutter_r(void) { return dp(34); }
static int flip_cx(void) { return W() - dp(54); }
static int thumb_cx(void) { return dp(54); }
static int side_r(void) { return dp(26); }

/* ---------------- preview ---------------- */

/* Crop-to-fill preview: zoom (digital), the selected aspect ratio and the
 * portrait panel are all served from one source rectangle. */
static void blit_rgb(void)
{
	if (!preview_ok || !rgb || rgbw <= 0 || rgbh <= 0)
		return;
	int aw = W(), ah = preview_h();
	if (ah <= 0)
		return;
	int cw = rgbw, ch = rgbh;
	/* aspect crop (4:3, 1:1, 16:9 relative to the panel aspect) */
	int aspect_w = 4, aspect_h = 3;
	if (ratio_idx == 1) { aspect_w = 1; aspect_h = 1; }
	else if (ratio_idx == 2) { aspect_w = 16; aspect_h = 9; }
	if (cw * aspect_h > ch * aspect_w)
		cw = ch * aspect_w / aspect_h;
	else
		ch = cw * aspect_h / aspect_w;
	/* digital zoom */
	cw = cw * 100 / ZOOM_PCT[zoom_idx];
	ch = ch * 100 / ZOOM_PCT[zoom_idx];
	if (cw < 16) cw = 16;
	if (ch < 16) ch = 16;
	int sx0 = (rgbw - cw) / 2, sy0 = (rgbh - ch) / 2;
	const struct nv_fb *fb = nv_fb();
	/* fixed-point source stepping: no per-pixel division */
	unsigned xstep = (unsigned)cw * 65536u / (unsigned)aw;
	unsigned ystep = (unsigned)ch * 65536u / (unsigned)ah;
	unsigned yf = 0;
	for (int y = 0; y < ah; y++, yf += ystep) {
		int sy = sy0 + (int)(yf >> 16);
		if (sy >= rgbh)
			sy = rgbh - 1;
		const unsigned char *s = rgb + (size_t)sy * rgbw * 3;
		if (fb->rgb565) {
			uint16_t *row = (uint16_t *)(fb->mem + (size_t)y * fb->stride);
			unsigned xf = 0;
			for (int x = 0; x < aw; x++, xf += xstep) {
				int sx = sx0 + (int)(xf >> 16);
				if (sx >= rgbw)
					sx = rgbw - 1;
				const unsigned char *p = s + (size_t)sx * 3;
				row[x] = (uint16_t)(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
			}
		} else {
			uint32_t *row = (uint32_t *)(fb->mem + (size_t)y * fb->stride);
			unsigned xf = 0;
			for (int x = 0; x < aw; x++, xf += xstep) {
				int sx = sx0 + (int)(xf >> 16);
				if (sx >= rgbw)
					sx = rgbw - 1;
				const unsigned char *p = s + (size_t)sx * 3;
				row[x] = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
			}
		}
	}
}

/* Keep a small copy of the last preview frame for the gallery thumb. */
static void grab_thumb(void)
{
	if (!preview_ok || !rgb || rgbw <= 0 || rgbh <= 0)
		return;
	int tw = 72, th = 96;
	for (int y = 0; y < th; y++) {
		int sy = y * rgbh / th;
		const unsigned char *s = rgb + (size_t)sy * rgbw * 3;
		for (int x = 0; x < tw; x++) {
			const unsigned char *p = s + (size_t)(x * rgbw / tw) * 3;
			unsigned char *d = thumb_rgb + ((size_t)y * tw + x) * 3;
			d[0] = p[0];
			d[1] = p[1];
			d[2] = p[2];
		}
	}
	thumb_w = tw;
	thumb_h = th;
	thumb_ok = 1;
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

static int text_w(const char *s, int scale) { return (int)strlen(s) * 8 * scale; }

static void pill(int x, int y, int w, int h, uint32_t bg, const char *label,
		 int scale, uint32_t fg)
{
	rrect(x, y, w, h, h / 2, bg);
	int tw = text_w(label, scale);
	nv_text(x + (w - tw) / 2, y + (h - 8 * scale) / 2, scale, fg, label);
}

static void draw_grid(void)
{
	if (!grid_on)
		return;
	uint32_t c = 0x6e6e70;
	int w = W(), h = preview_h();
	for (int i = 1; i <= 2; i++) {
		nv_fill(w * i / 3, 0, 1, h, c);
		nv_fill(0, h * i / 3, w, 1, c);
	}
}

static void draw_top_bar(void)
{
	nv_fill(0, 0, W(), top_h(), 0x000000);
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
	int y = sbh + dp(8), h = dp(28);
	int n = 6, gap = dp(6);
	int w = (W() - 2 * margin - (n - 1) * gap) / n;
	for (int i = 0; i < n; i++) {
		char buf[16] = "";
		uint32_t fg = NV_TEXT;
		if (i == 0) {
			snprintf(buf, sizeof(buf), "%s", flash_on ? "FLASH" : "FLASH");
			fg = flash_on ? 0xffd60a : NV_DIM;
		} else if (i == 1) {
			snprintf(buf, sizeof(buf), "%s",
				 ratio_idx == 0 ? "4:3" : ratio_idx == 1 ? "1:1" : "16:9");
		} else if (i == 2) {
			int mp = 0;
			if (isp_mode) {
				mp = (nisp_width() * nisp_height() +
				      500000) / 1000000;
			} else if (cam_is_open()) {
				mp = (cam_width() * cam_height() + 500000) /
				     1000000;
			}
			if (mp > 0)
				snprintf(buf, sizeof(buf), "%dM", mp);
			else
				snprintf(buf, sizeof(buf), "VGA");
		} else if (i == 3) {
			snprintf(buf, sizeof(buf), "LIVE");
			fg = NV_DIM;
		} else if (i == 4) {
			snprintf(buf, sizeof(buf), "LỌC");
			fg = NV_DIM;
		} else {
			snprintf(buf, sizeof(buf), "WB");
			fg = NV_DIM;
		}
		pill(margin + i * (w + gap), y, w, h, 0x1f1f21, buf, 1, fg);
	}
	if (cam_is_recording()) {
		int secs = cam_record_seconds();
		char t[32];
		snprintf(t, sizeof(t), "REC %02d:%02d", secs / 60, secs % 60);
		nv_text_right(W() - margin, y + h + dp(6), 1, 0xff3b30, t);
	}
}

static void draw_bottom(void)
{
	nv_fill(0, ctl_y(), W(), H() - ctl_y(), 0x000000);

	/* zoom pills */
	int py = zoom_row_y(), ph = dp(30), pw = dp(46), gap = dp(4);
	int total = N_ZOOM * pw + (N_ZOOM - 1) * gap;
	int px0 = W() / 2 - total / 2;
	for (int i = 0; i < N_ZOOM; i++) {
		int x = px0 + i * (pw + gap);
		uint32_t bg = i == zoom_idx ? 0x3a3a3c : 0x1c1c1e;
		uint32_t fg = i == zoom_idx ? 0xffd60a : 0xf2f2f7;
		pill(x, py, pw, ph, bg, ZOOM_LBL[i], 2, fg);
	}

	/* mode tabs */
	static const char *tabs[] = { "PHOTO", "VIDEO", "MORE" };
	int ty = mode_row_y(), th = dp(40);
	int tw = W() / 3;
	for (int i = 0; i < 3; i++) {
		uint32_t fg = i == cam_mode ? 0xf2f2f7 : 0x8e8e93;
		int sw = text_w(tabs[i], 2);
		nv_text(i * tw + (tw - sw) / 2, ty + (th - 16) / 2, 2, fg, tabs[i]);
	}

	/* controls row */
	int cy = btn_cy();
	if (thumb_ok) {
		int tw2 = dp(40), th2 = dp(54);
		nv_rrect(thumb_cx() - tw2 / 2 - dp(3), cy - th2 / 2 - dp(3),
			 tw2 + dp(6), th2 + dp(6), dp(9), 0x3a3a3c);
		nv_blit_rgb(thumb_cx() - tw2 / 2, cy - th2 / 2, tw2, th2,
			    thumb_rgb, thumb_w, thumb_h, 0, 0, thumb_w, thumb_h);
	} else {
		circle(thumb_cx(), cy, side_r(), 0x1c1c1e);
		nv_icon(thumb_cx(), cy, dp(22), 0x8e8e93, 0xE412);
	}

	int sr = shutter_r();
	circle(shutter_cx(), cy, sr, 0xf2f2f7);
	circle(shutter_cx(), cy, sr - dp(4), 0x000000);
	if (cam_mode == 1 && cam_is_recording()) {
		rrect(shutter_cx() - dp(11), cy - dp(11), dp(22), dp(22), dp(5),
		      0xff3b30);
	} else {
		circle(shutter_cx(), cy, sr - dp(8),
		       cam_mode == 1 ? 0xff3b30 : 0xf2f2f7);
	}

	if (ncams > 1) {
		circle(flip_cx(), cy, side_r(), 0x1c1c1e);
		nv_icon(flip_cx(), cy, dp(22), 0xf2f2f7, 0xE412);
	}
}

static int64_t t_blit, t_present;

static void draw(void)
{
	int64_t d0 = now_ms();
	nv_fill(0, 0, W(), H(), 0x000000);
	if (preview_ok) {
		blit_rgb();
	} else if (isp_mode) {
		nv_text_center(preview_h() / 2 - dp(20), 3, NV_DIM,
			       "IMX586: waiting for frame...");
	} else {
		const char *msg = cam_is_open() ? "Starting camera..." : "No USB camera";
		nv_text_center(preview_h() / 2 - dp(20), 3, NV_DIM, msg);
		if (!cam_is_open()) {
			nv_text_center(preview_h() / 2 + dp(20), 1, NV_DIM,
				       "Plug a UVC webcam into the USB-C port");
			const char *role = usb_role();
			if (!strcmp(role, "peripheral"))
				nv_text_center(preview_h() / 2 + dp(34), 1,
					       NV_WARN, "USB port in PC mode - unplug the cable to use OTG");
		}
	}
	draw_grid();
	draw_top_bar();
	draw_bottom();
	draw_toast();
	nv_present();
	int64_t d2 = now_ms();
	t_blit = d2 - d0;
	t_present = 0;
	static int64_t next_log;
	if (now_ms() > next_log) {
		next_log = now_ms() + 5000;
		printf("nova-camera: draw total=%lldms\n",
		       (long long)t_blit);
	}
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
	if (isp_mode) {
		if (nisp_frame() != 1) {
			toast("Chụp lỗi - thử lại");
			return;
		}
		const unsigned char *prgb;
		int pw, ph;
		if (nisp_photo_rgb(&prgb, &pw, &ph) < 0) {
			toast("Chụp lỗi (debayer)");
			return;
		}
		char path[192];
		make_path("IMG", "jpg", path, sizeof(path));
		if (stbi_write_jpg(path, pw, ph, 3, prgb, 92)) {
			grab_thumb();
			toast("Saved %s", base_name(path));
		} else
			toast("Photo failed");
		return;
	}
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
	if (ok) {
		grab_thumb();
		toast("Saved %s", base_name(path));
	} else
		toast("Photo failed");
}

static void toggle_record(void)
{
	if (isp_mode) {
		toast("Quay video chưa hỗ trợ (RAW10)");
		return;
	}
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
	/* top pill row: flash, aspect, resolution/grid, live, filters, WB */
	if (y >= sbh + dp(8) && y <= sbh + dp(8) + dp(28)) {
		int n = 6, gap = dp(6);
		int w = (W() - 2 * margin - (n - 1) * gap) / n;
		for (int i = 0; i < n; i++) {
			int bx = margin + i * (w + gap);
			if (x < bx || x > bx + w)
				continue;
			if (i == 0) {
				flash_on = !flash_on;
				toast(flash_on ? "Flash: bật" : "Flash: tắt");
			} else if (i == 1) {
				ratio_idx = (ratio_idx + 1) % 3;
			} else if (i == 2) {
				grid_on = !grid_on;
				toast(grid_on ? "Lưới: bật" : "Lưới: tắt");
			}
			return;
		}
		return;
	}
	/* zoom pills */
	int py = zoom_row_y(), ph = dp(30), pw = dp(46), gap = dp(4);
	int total = N_ZOOM * pw + (N_ZOOM - 1) * gap;
	int px0 = W() / 2 - total / 2;
	if (y >= py && y <= py + ph && x >= px0 && x <= px0 + total) {
		for (int i = 0; i < N_ZOOM; i++) {
			int bx = px0 + i * (pw + gap);
			if (x >= bx && x <= bx + pw) {
				zoom_idx = i;
				return;
			}
		}
		return;
	}
	/* mode tabs */
	int ty = mode_row_y(), th = dp(40);
	if (y >= ty && y <= ty + th) {
		int i = x / (W() / 3);
		if (i < 0)
			i = 0;
		if (i > 2)
			i = 2;
		if (i == 2) {
			toast("Thêm: hẹn giờ, tỷ lệ, lưới");
			return;
		}
		if (cam_is_recording())
			cam_record_stop();
		cam_mode = i;
		return;
	}
	/* controls */
	int cy = btn_cy();
	int dx = x - shutter_cx(), dy = y - cy;
	if (dx * dx + dy * dy <= shutter_r() * shutter_r() * 2) {
		if (cam_mode == 0)
			take_photo();
		else
			toggle_record();
		return;
	}
	if (ncams > 1) {
		dx = x - flip_cx();
		if (dx * dx + dy * dy <= side_r() * side_r() * 2) {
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
	dx = x - thumb_cx();
	if (dx * dx + dy * dy <= side_r() * side_r() * 2)
		toast(thumb_ok ? "Ảnh gần nhất trong /opt/state/DCIM" : "Chưa có ảnh");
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

static int pump_isp(void)
{
	nv_cpu_boost();   /* keep the governor from dropping clocks mid-debayer */
	int r = nisp_frame();
	if (r == 1) {
		nisp_preview_rgb(&rgb, &rgbw, &rgbh);
		preview_ok = 1;
		isp_fail = 0;
		return 1;
	}
	if (r < 0) {
		if (++isp_fail >= 3) {
			nisp_close();
			isp_mode = 0;
			preview_ok = 0;
			toast("IMX586: mất pipeline");
			rescan_at = now_ms() + 1000;
		}
	}
	return 0;
}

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
	if (ncams > 0 && isp_mode) {
		/* a UVC webcam appeared - prefer it over the sensor */
		nisp_close();
		isp_mode = 0;
		preview_ok = 0;
	}
	if (ncams == 0) {
		cam_i = -1;
	} else {
		int first = (cam_i >= 0 && cam_i < ncams) ? cam_i : 0;
		for (int k = 0; k < ncams; k++) {
			if (open_index((first + k) % ncams))
				return;
		}
		cam_i = -1;
	}
	/* built-in IMX586 fallback */
	if (!isp_mode && nisp_open(4000, 3000) == 0) {
		isp_mode = 1;
		isp_fail = 0;
		preview_ok = 0;
		toast("IMX586 12MP");
	}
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
	int64_t last_draw = 0;
	while (running) {
		int64_t td0 = now_ms();
		int got = isp_mode ? pump_isp() :
			  (cam_is_open() ? pump() : 0);
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			tap(x, y);
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;   /* power key */
		}
		if (!cam_is_open() && !isp_mode && now_ms() >= rescan_at)
			rescan();
		if (!got && !cam_is_open() && !isp_mode)
			nv_wait(60);
		/* SSH test hook: touch /opt/state/debug/cam_snap to shoot */
		if (access(DBG_DIR "/cam_snap", F_OK) == 0) {
			unlink(DBG_DIR "/cam_snap");
			take_photo();
		}
		/* redraw only when a new frame arrived, input was handled
		 * or a toast is showing - the ISP pipeline already blocks
		 * between frames, extra redraws just burn CPU */
		if (got || ev != 0 || toast_until > now_ms() ||
		    now_ms() - last_draw > 500)
			draw();
		last_draw = now_ms();
		if (isp_mode && (last_draw - td0) > 400)
			printf("nova-camera: loop %lldms (draw heavy)\n",
			       (long long)(last_draw - td0));
	}
	if (cam_is_recording())
		cam_record_stop();
	cam_close();
	nisp_close();
	return 0;
}
