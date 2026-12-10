/* NovaLinux UI kit implementation */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <drm/drm_fourcc.h>
#include "nova-ui.h"
#include "font8x16.h"
#include "nova-xlit.h"

static struct nv_fb fb;
static int use_drm;

static const char *bl_paths[] = {
	"/sys/class/backlight/panel0-backlight/brightness",
	"/sys/class/backlight/backlight/brightness", NULL };

const struct nv_fb *nv_fb(void) { return &fb; }

static inline void putpx(int x, int y, uint32_t rgb)
{
	if (x < 0 || y < 0 || x >= fb.w || y >= fb.h)
		return;
	if (fb.rgb565) {
		uint8_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
		uint16_t v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
		*(uint16_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 2) = v;
	} else {
		*(uint32_t *)(fb.mem + (size_t)y * fb.stride + (size_t)x * 4) = rgb;
	}
}

void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > fb.w) w = fb.w - x;
	if (y + h > fb.h) h = fb.h - y;
	if (w <= 0 || h <= 0)
		return;
	if (fb.rgb565) {
		uint8_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
		uint16_t v = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
		for (int j = 0; j < h; j++) {
			uint16_t *row = (uint16_t *)(fb.mem + (size_t)(y + j) * fb.stride) + x;
			for (int i = 0; i < w; i++) row[i] = v;
		}
	} else {
		for (int j = 0; j < h; j++) {
			uint32_t *row = (uint32_t *)(fb.mem + (size_t)(y + j) * fb.stride) + x;
			for (int i = 0; i < w; i++) row[i] = rgb;
		}
	}
}

void nv_frame(int x, int y, int w, int h, int t, uint32_t rgb)
{
	nv_fill(x, y, w, t, rgb);
	nv_fill(x, y + h - t, w, t, rgb);
	nv_fill(x, y, t, h, rgb);
	nv_fill(x + w - t, y, t, h, rgb);
}

/* decode one UTF-8 codepoint, advance the pointer */
static int utf8_next(const char **pp)
{
	const unsigned char *p = (const unsigned char *)*pp;
	int cp = *p++;
	if (cp >= 0xF0) {
		cp = ((cp & 7) << 18) | ((p[0] & 0x3f) << 12) |
		     ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
		p += 3;
	} else if (cp >= 0xE0) {
		cp = ((cp & 0xf) << 12) | ((p[0] & 0x3f) << 6) | (p[1] & 0x3f);
		p += 2;
	} else if (cp >= 0xC0) {
		cp = ((cp & 0x1f) << 6) | (p[0] & 0x3f);
		p += 1;
	}
	*pp = (const char *)p;
	return cp;
}

/* non-ASCII -> ASCII replacement (the font is 8x16 ASCII only) */
static const char *xlit(int cp)
{
	for (size_t i = 0; i < sizeof(xlit_table) / sizeof(xlit_table[0]); i++)
		if (xlit_table[i].cp == cp)
			return xlit_table[i].to;
	return "?";
}

int nv_textw(int s, const char *str)
{
	int n = 0;
	while (*str) {
		int cp = utf8_next(&str);
		n += cp < 128 ? 1 : (int)strlen(xlit(cp));
	}
	return n * 8 * s;
}

void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	char one[2] = { 0, 0 };
	while (*str) {
		int cp = utf8_next(&str);
		const char *out;
		if (cp < 128) {
			one[0] = (char)cp;
			out = one;
		} else {
			out = xlit(cp);
		}
		for (const char *q = out; *q; q++) {
			unsigned char c = (unsigned char)*q;
			if (c < 32 || c > 126) c = '?';
			const unsigned char *g = font8x16 + (size_t)c * 16;
			for (int row = 0; row < 16; row++) {
				unsigned char bits = g[row];
				for (int col = 0; col < 8; col++)
					if (bits & (0x80 >> col))
						nv_fill(x + col * s, y + row * s, s, s, rgb);
			}
			x += 8 * s;
		}
	}
}

void nv_text_center(int y, int s, uint32_t rgb, const char *str)
{
	int x = (fb.w - nv_textw(s, str)) / 2;
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
	int x = xr - nv_textw(s, str);
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_backlight(int level)
{
	char b[16];
	int n = snprintf(b, sizeof(b), "%d", level);
	for (int i = 0; bl_paths[i]; i++) {
		int f = open(bl_paths[i], O_WRONLY);
		if (f < 0) continue;
		write(f, b, n);
		close(f);
		return;
	}
}

void nv_present(void)
{
	if (!use_drm)
		return;
	if (fb.dbl) {
		static int flip_reported;
		struct drm_mode_crtc_page_flip pf;
		int rc = -1;
		memset(&pf, 0, sizeof(pf));
		pf.crtc_id = fb.pf_crtc;
		pf.fb_id = fb.drm_fb_id;
		/* a flip already queued makes the next one fail with EBUSY */
		for (int try = 0; try < 12; try++) {
			rc = ioctl(fb.fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf);
			if (rc == 0 || errno != EBUSY)
				break;
			usleep(2000);
		}
		if (!flip_reported) {
			flip_reported = 1;
			fprintf(stderr, "flip: %s\n", rc == 0 ? "ok" : strerror(errno));
		}
		if (rc == 0) {
			uint8_t *m = fb.mem;
			fb.mem = fb.mem2;
			fb.mem2 = m;
			uint32_t id = fb.drm_fb_id;
			fb.drm_fb_id = fb.drm_fb_id2;
			fb.drm_fb_id2 = id;
			/* The flip commits at the next vblank. Wait for it before
			 * drawing into what is still the displayed buffer, or a
			 * fast redraw shows half-updated frames (flicker). */
			union drm_wait_vblank vbl;
			memset(&vbl, 0, sizeof(vbl));
			vbl.request.type = _DRM_VBLANK_RELATIVE;
			vbl.request.sequence = 1;
			ioctl(fb.fd, DRM_IOCTL_WAIT_VBLANK, &vbl);
			return;
		}
	}
	struct drm_mode_fb_dirty_cmd d;
	memset(&d, 0, sizeof(d));
	d.fb_id = fb.drm_fb_id;
	ioctl(fb.fd, DRM_IOCTL_MODE_DIRTYFB, &d);
}

/* Direct KMS setup on /dev/dri/card0: connector -> mode -> dumb fb -> crtc. */
static int drm_init(void)
{
	int fd = open("/dev/dri/card0", O_RDWR);
	if (fd < 0)
		return -1;
	ioctl(fd, DRM_IOCTL_SET_MASTER, 0);

	struct drm_mode_card_res res;
	memset(&res, 0, sizeof(res));
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
		goto fail;

	uint32_t conns[32], crtcs[32];
	memset(conns, 0, sizeof(conns));
	memset(crtcs, 0, sizeof(crtcs));
	uint32_t nconn = res.count_connectors, ncrtc = res.count_crtcs;
	if (nconn > 32) nconn = 32;
	if (ncrtc > 32) ncrtc = 32;
	res.connector_id_ptr = (uint64_t)(uintptr_t)conns;
	res.count_connectors = nconn;
	res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
	res.count_crtcs = ncrtc;
	res.fb_id_ptr = 0; res.count_fbs = 0;
	res.encoder_id_ptr = 0; res.count_encoders = 0;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0)
		goto fail;

	uint32_t conn_id = 0, crtc_id = 0;
	struct drm_mode_modeinfo mode;
	memset(&mode, 0, sizeof(mode));
	for (uint32_t i = 0; i < res.count_connectors; i++) {
		struct drm_mode_get_connector c;
		struct drm_mode_modeinfo modes[8];
		uint32_t encs[8];
		memset(&c, 0, sizeof(c));
		memset(modes, 0, sizeof(modes));
		memset(encs, 0, sizeof(encs));
		c.connector_id = conns[i];
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0)
			continue;
		if (c.connection != 1 || c.count_modes == 0)
			continue;
		c.modes_ptr = (uint64_t)(uintptr_t)modes;
		c.count_modes = 8;
		c.encoders_ptr = (uint64_t)(uintptr_t)encs;
		c.count_encoders = 8;
		c.props_ptr = 0; c.count_props = 0;
		c.prop_values_ptr = 0;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) < 0)
			continue;
		uint32_t enc_ids[8];
		uint32_t nenc = c.count_encoders > 8 ? 8 : c.count_encoders;
		memcpy(enc_ids, encs, sizeof(uint32_t) * nenc);
		if (c.encoder_id) {
			enc_ids[0] = c.encoder_id;
			nenc = 1;
		}
		for (uint32_t x = 0; x < nenc && !crtc_id; x++) {
			struct drm_mode_get_encoder e;
			memset(&e, 0, sizeof(e));
			e.encoder_id = enc_ids[x];
			if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) < 0)
				continue;
			uint32_t crt = e.crtc_id;
			if (!crt) {
				for (uint32_t k = 0; k < res.count_crtcs; k++) {
					if (e.possible_crtcs & (1u << k)) { crt = crtcs[k]; break; }
				}
			}
			if (!crt)
				continue;
			conn_id = c.connector_id;
			crtc_id = crt;
			mode = modes[0];
		}
		if (crtc_id)
			break;
	}
	if (!conn_id || !crtc_id) {
		fprintf(stderr, "drm: no usable connector/crtc\n");
		goto fail;
	}
	fprintf(stderr, "drm: conn=%u crtc=%u mode=%s %ux%u\n", conn_id, crtc_id,
		mode.name, mode.hdisplay, mode.vdisplay);

	struct drm_mode_create_dumb cd;
	memset(&cd, 0, sizeof(cd));
	cd.width = mode.hdisplay;
	cd.height = mode.vdisplay;
	cd.bpp = 32;
	if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0)
		goto fail;

	struct drm_mode_map_dumb md;
	memset(&md, 0, sizeof(md));
	md.handle = cd.handle;
	if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0)
		goto fail;
	uint8_t *mem = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
	if (mem == MAP_FAILED)
		goto fail;

	struct drm_mode_fb_cmd2 f;
	memset(&f, 0, sizeof(f));
	f.width = cd.width;
	f.height = cd.height;
	f.pixel_format = DRM_FORMAT_XRGB8888;
	f.handles[0] = cd.handle;
	f.pitches[0] = cd.pitch;
	if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0)
		goto fail;

	/* second buffer so page flips never draw into the scanned-out fb */
	struct drm_mode_create_dumb cd2;
	memset(&cd2, 0, sizeof(cd2));
	cd2.width = mode.hdisplay;
	cd2.height = mode.vdisplay;
	cd2.bpp = 32;
	uint8_t *mem2 = NULL;
	struct drm_mode_fb_cmd2 f2;
	memset(&f2, 0, sizeof(f2));
	if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd2) == 0) {
		struct drm_mode_map_dumb md2;
		memset(&md2, 0, sizeof(md2));
		md2.handle = cd2.handle;
		if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md2) == 0)
			mem2 = mmap(NULL, cd2.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md2.offset);
		if (mem2 == MAP_FAILED) mem2 = NULL;
		f2.width = cd2.width;
		f2.height = cd2.height;
		f2.pixel_format = DRM_FORMAT_XRGB8888;
		f2.handles[0] = cd2.handle;
		f2.pitches[0] = cd2.pitch;
		if (!mem2 || ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f2) < 0)
			mem2 = NULL;
	}

	struct drm_mode_crtc crt;
	memset(&crt, 0, sizeof(crt));
	crt.crtc_id = crtc_id;
	crt.fb_id = f.fb_id;
	crt.set_connectors_ptr = (uint64_t)(uintptr_t)&conn_id;
	crt.count_connectors = 1;
	crt.mode_valid = 1;
	crt.mode = mode;
	if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &crt) < 0)
		goto fail;

	fb.fd = fd;
	fb.mem = mem;
	fb.w = cd.width;
	fb.h = cd.height;
	fb.stride = cd.pitch;
	fb.len = cd.size;
	fb.bpp = 32;
	fb.rgb565 = 0;
	fb.drm = 1;
	fb.drm_fb_id = f.fb_id;
	fb.pf_crtc = crtc_id;
	if (mem2) {
		fb.dbl = 1;
		/* draw into the buffer that is not being scanned out: avoids
		 * tearing on the first frame after a modeset */
		fb.mem = mem2;
		fb.mem2 = mem;
		fb.drm_fb_id = f2.fb_id;
		fb.drm_fb_id2 = f.fb_id;
	}
	use_drm = 1;
	return 0;
fail:
	close(fd);
	return -2;
}

static int fbdev_init(void)
{
	fb.fd = open("/dev/fb0", O_RDWR);
	if (fb.fd < 0)
		return -1;
	struct fb_var_screeninfo var;
	struct fb_fix_screeninfo fix;
	if (ioctl(fb.fd, FBIOGET_VSCREENINFO, &var) == 0 &&
	    ioctl(fb.fd, FBIOGET_FSCREENINFO, &fix) == 0) {
		fb.w = var.xres;
		fb.h = var.yres;
		fb.bpp = var.bits_per_pixel;
		fb.stride = fix.line_length;
		fb.len = fix.smem_len;
		fb.rgb565 = (fb.bpp == 16);
		fb.mem = mmap(NULL, fb.len, PROT_READ | PROT_WRITE, MAP_SHARED, fb.fd, 0);
		if (fb.mem != MAP_FAILED && (fb.bpp == 32 || fb.bpp == 16)) {
			ioctl(fb.fd, FBIOBLANK, 0);
			return 0;
		}
	}
	close(fb.fd);
	return -1;
}

/* ---------- input ---------- */
#define MAX_FD 8
static int in_fd[MAX_FD];
static int in_n;
static int tcur_x, tcur_y, tactive;
static int cur_slot;

/* per-slot state for multi-finger recognition */
#define MAX_SLOTS 10
static int slot_x[MAX_SLOTS], slot_y[MAX_SLOTS], slot_on[MAX_SLOTS];
static int multi_touch;   /* >1 finger seen: suppress taps */
static int three_track;   /* 3-finger swipe being measured */
static int three_fired;
static int three_sx, three_sy;

static int active_fingers(void)
{
	int n = 0;
	for (int i = 0; i < MAX_SLOTS; i++)
		if (slot_on[i])
			n++;
	return n;
}

/* gesture state: start point captured on the first SYN of a touch, classified
 * on release so taps and drags never fire a navigation gesture by accident */
static int g_down;
static int g_sx, g_sy;
static long long g_cross;
static int g_kind;

/* long press -> drag state */
static int g_long;
static long long g_t0;
static int g_lastx, g_lasty;

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void input_scan(void)
{
	for (int i = 0; i < in_n; i++)
		close(in_fd[i]);
	in_n = 0;
	for (int i = 0; i < 10 && in_n < MAX_FD; i++) {
		char path[64];
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK);
		if (fd < 0) continue;
		char name[128] = "";
		if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0) {
			close(fd); continue;
		}
		in_fd[in_n] = fd;
		in_n++;
	}
}

/* region where touches stream as drags (sliders) */
static int g_cap_x, g_cap_y, g_cap_w, g_cap_h;
static int g_capture;

void nv_capture_region(int x, int y, int w, int h)
{
	g_cap_x = x;
	g_cap_y = y;
	g_cap_w = w;
	g_cap_h = h;
}

static int in_capture(int x, int y)
{
	return g_cap_w > 0 && x >= g_cap_x && x < g_cap_x + g_cap_w &&
	       y >= g_cap_y && y < g_cap_y + g_cap_h;
}

static void gesture_begin(void)
{
	g_down = 1;
	g_sx = tcur_x;
	g_sy = tcur_y;
	g_cross = 0;
	g_long = 0;
	g_capture = in_capture(tcur_x, tcur_y);
	g_t0 = now_ms();
	g_lastx = tcur_x;
	g_lasty = tcur_y;
}

int nv_gesture_strip_height(void) { return 170; }
int nv_back_strip_width(void) { return 90; }
int nv_status_strip_height(void) { return 150; }

static int gesture_classify(int x, int y)
{
	if (!g_down)
		return NV_GESTURE_NONE;
	int w = fb.w > 0 ? fb.w : 1080;
	int h = fb.h > 0 ? fb.h : 2340;
	int dx = x - g_sx, dy = y - g_sy;
	int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
	const int edge = nv_back_strip_width();
	const int top = nv_status_strip_height();
	const int bot = nv_gesture_strip_height();

	if (g_sy < top && dy >= 240 && ady > 2 * adx)
		return NV_GESTURE_NOTIF;
	if (g_sy >= h - bot && dy <= -260 && ady > 2 * adx) {
		if (g_cross && now_ms() - g_cross >= 350)
			return NV_GESTURE_RECENTS;
		return NV_GESTURE_HOME;
	}
	if (g_sy > top && g_sy < h - bot) {
		if (g_sx < edge && dx >= 220 && adx > 2 * ady)
			return NV_GESTURE_BACK;
		if (g_sx > w - edge && dx <= -220 && adx > 2 * ady)
			return NV_GESTURE_BACK;
	}
	if (adx >= 220 && adx > 2 * ady && g_sx >= edge && g_sx <= w - edge)
		return dx < 0 ? NV_GESTURE_PAGE_NEXT : NV_GESTURE_PAGE_PREV;
	if (ady >= 220 && ady > 2 * adx && g_sy > top && g_sy < h - bot)
		return dy < 0 ? NV_GESTURE_SCROLL_UP : NV_GESTURE_SCROLL_DOWN;
	return NV_GESTURE_NONE;
}

int nv_gesture_kind(void)
{
	return g_kind;
}

static int finish_touch(void)
{
	if (multi_touch) {     /* multi-finger contact never presses anything */
		multi_touch = 0;
		three_track = 0;
		three_fired = 0;
		g_down = 0;
		g_long = 0;
		g_capture = 0;
		tactive = 0;
		return 0;
	}
	if (g_capture) {       /* scroll/slider: drags stream, still tap if still */
		int dx = tcur_x - g_sx, dy = tcur_y - g_sy;
		int moved = dx * dx + dy * dy >= NV_DRAG_SLOP * NV_DRAG_SLOP;
		g_capture = 0;
		g_down = 0;
		tactive = 0;
		return moved ? NV_EV_DROP : NV_EV_TAP;
	}
	if (g_long) {          /* end of a drag: report the drop, not a tap */
		g_long = 0;
		g_down = 0;
		tactive = 0;
		return NV_EV_DROP;
	}
	int kind = gesture_classify(tcur_x, tcur_y);
	g_down = 0;
	tactive = 0;
	if (kind != NV_GESTURE_NONE) {
		g_kind = kind;
		return NV_EV_GESTURE;
	}
	return NV_EV_TAP;
}

int nv_poll(int *cx, int *cy)
{
	int got = 0;
	for (int i = 0; i < in_n; i++) {
		struct input_event ev;
		while (read(in_fd[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
			if (ev.type == EV_ABS) {
				if (ev.code == ABS_MT_SLOT) {
					cur_slot = ev.value;
					if (cur_slot < 0 || cur_slot >= MAX_SLOTS)
						cur_slot = 0;
				} else if (ev.code == ABS_MT_TRACKING_ID) {
					if (ev.value == -1) {
						slot_on[cur_slot] = 0;
						if (tactive) {
							*cx = tcur_x; *cy = tcur_y;
							got = finish_touch();
						}
					} else {
						slot_on[cur_slot] = 1;
						tactive = 1;
					}
				} else if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
					tcur_x = ev.value;
					slot_x[cur_slot] = ev.value;
					if (ev.code == ABS_X) tactive = 1;
				} else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
					tcur_y = ev.value;
					slot_y[cur_slot] = ev.value;
					/* remember when the bottom-edge upward swipe
					 * becomes a home gesture; a later hold turns it
					 * into recents */
					if (g_down && !g_cross) {
						int h = fb.h > 0 ? fb.h : 2340;
						if (g_sy >= h - nv_gesture_strip_height() && tcur_y <= g_sy - 260)
							g_cross = now_ms();
					}
				}
			} else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
				if (tactive && !g_down && active_fingers() < 2 &&
				    !multi_touch)
					gesture_begin();
			} else if (ev.type == EV_KEY) {
				if (ev.code == BTN_TOUCH) {
					if (ev.value == 0) {
						/* all fingers up: drop slot state even if
						 * a tracking-id release was missed */
						for (int i = 0; i < MAX_SLOTS; i++)
							slot_on[i] = 0;
						if (tactive) {
							*cx = tcur_x; *cy = tcur_y;
							got = finish_touch();
						}
					} else if (ev.value == 1) tactive = 1;
				} else if (ev.value == 1) {
					*cx = ev.code; got = 2;
				}
			}
		}
	}
	/* Three fingers swiping are a screenshot gesture (any direction, so it
	 * works whatever way the user flicks).  Any multi-finger contact also
	 * suppresses taps: a second fingertip landing mid-press must not
	 * activate the control under the first one. */
	int nf = active_fingers();
	if (nf == 0) {
		multi_touch = 0;
		three_track = 0;
		three_fired = 0;
	} else if (nf >= 2) {
		multi_touch = 1;
	}
	if (!got && nf >= 3) {
		int sx = 0, sy = 0;
		for (int i = 0; i < MAX_SLOTS; i++)
			if (slot_on[i]) {
				sx += slot_x[i];
				sy += slot_y[i];
			}
		int mx = sx / nf, my = sy / nf;
		if (!three_track) {
			three_track = 1;
			three_fired = 0;
			three_sx = mx;
			three_sy = my;
			g_down = 0;      /* not a tap or a navigation swipe */
			g_long = 0;
			g_capture = 0;
		} else if (!three_fired) {
			int dx = mx - three_sx, dy = my - three_sy;
			if (dx < 0) dx = -dx;
			if (dy < 0) dy = -dy;
			if (dx >= 200 || dy >= 200) {
				three_fired = 1;
				*cx = mx;
				*cy = my;
				return NV_EV_SCREENSHOT;
			}
		}
	}

	/* a held finger becomes a drag; evaluated even without new events */
	if (!got && g_down && g_capture) {
		/* slider: stream every move, no long-press needed */
		if (tcur_x != g_lastx || tcur_y != g_lasty) {
			g_lastx = tcur_x;
			g_lasty = tcur_y;
			*cx = tcur_x;
			*cy = tcur_y;
			got = NV_EV_DRAG;
		}
		return got;
	}
	if (!got && g_down) {
		long long now = now_ms();
		int adx = tcur_x - g_sx, ady = tcur_y - g_sy;
		if (adx < 0) adx = -adx;
		if (ady < 0) ady = -ady;
		if (!g_long) {
			if (now - g_t0 >= NV_LONG_MS && adx < NV_DRAG_SLOP &&
			    ady < NV_DRAG_SLOP) {
				g_long = 1;
				g_lastx = tcur_x;
				g_lasty = tcur_y;
				*cx = tcur_x;
				*cy = tcur_y;
				got = NV_EV_LONG;
			}
		} else if (tcur_x != g_lastx || tcur_y != g_lasty) {
			g_lastx = tcur_x;
			g_lasty = tcur_y;
			*cx = tcur_x;
			*cy = tcur_y;
			got = NV_EV_DRAG;
		}
	}
	return got;
}

int nv_wait(int ms)
{
	if (in_n == 0) { usleep(ms * 1000); return 0; }
	fd_set rf;
	FD_ZERO(&rf);
	int maxfd = 0;
	for (int i = 0; i < in_n; i++) {
		FD_SET(in_fd[i], &rf);
		if (in_fd[i] > maxfd) maxfd = in_fd[i];
	}
	struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
	return select(maxfd + 1, &rf, NULL, NULL, &tv);
}

void nv_drain_input(void)
{
	int x, y;
	while (nv_poll(&x, &y))
		;
}

int nv_ui_init(void)
{
	if (fbdev_init() < 0 && drm_init() < 0)
		return -1;
	input_scan();
	return 0;
}

void nv_ui_release(void)
{
	if (fb.drm && fb.fd >= 0)
		ioctl(fb.fd, DRM_IOCTL_DROP_MASTER, 0);
	if (fb.mem && fb.mem != MAP_FAILED)
		munmap(fb.mem, fb.len);
	if (fb.mem2)
		munmap(fb.mem2, fb.len);
	if (fb.fd >= 0)
		close(fb.fd);
	memset(&fb, 0, sizeof(fb));
	fb.fd = -1;
	use_drm = 0;
}

int nv_read_int(const char *path, int def)
{
	FILE *f = fopen(path, "r");
	if (!f) return def;
	int v = def;
	if (fscanf(f, "%d", &v) != 1) v = def;
	fclose(f);
	return v;
}

int nv_read_str(const char *path, char *buf, int len)
{
	FILE *f = fopen(path, "r");
	if (!f) { buf[0] = 0; return -1; }
	if (!fgets(buf, len, f)) { fclose(f); buf[0] = 0; return -1; }
	fclose(f);
	int n = strlen(buf);
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
	return 0;
}
