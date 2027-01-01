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
#include <sys/stat.h>
#include <sys/select.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <drm/drm_fourcc.h>
#include "nova-ui.h"
#include "font8x16.h"
#include "nova-gesture.h"
#include "nova-home-indicator.h"
#include "nova-xlit.h"
#ifdef NOVA_UI_GLES
#include "vqg_gles.h"
#endif

#ifndef NOVA_UI_NO_TTF
#ifndef NOVA_FONT_FILE
#define NOVA_FONT_FILE "/usr/share/fonts/Roboto.ttf"
#endif
#ifndef NOVA_ICON_FONT_FILE
#define NOVA_ICON_FONT_FILE "/usr/share/fonts/MaterialIcons.ttf"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "vendor/stb_truetype.h"
#endif

static struct nv_fb fb = { .fd = -1 };
static int use_drm;
static int ui_live;
static int g_rot;          /* requested rotation, degrees */
#define ROT_FILE "/opt/state/rotation"

/* DRM dumb buffers created by drm_init(); tracked so nv_ui_release() can
 * unmap, RMFB and DESTROY_DUMB them instead of leaking kernel objects on
 * every app handoff/rotation. */
struct ui_drm_buf {
	uint8_t *map;
	size_t size;
	uint32_t handle;
	uint32_t fb_id;
};
static struct ui_drm_buf ui_bufs[4];
static int ui_nbufs;

static void drm_track_buf(uint8_t *map, size_t size, uint32_t handle)
{
	if (ui_nbufs >= (int)(sizeof(ui_bufs) / sizeof(ui_bufs[0])))
		return;
	struct ui_drm_buf *b = &ui_bufs[ui_nbufs++];
	b->map = map;
	b->size = size;
	b->handle = handle;
	b->fb_id = 0;
}

static struct ui_drm_buf *drm_buf_handle(uint32_t handle)
{
	for (int i = 0; i < ui_nbufs; i++)
		if (ui_bufs[i].handle == handle)
			return &ui_bufs[i];
	return NULL;
}

static void drm_free_bufs(int fd)
{
	for (int i = 0; i < ui_nbufs; i++) {
		struct ui_drm_buf *b = &ui_bufs[i];
		if (b->fb_id && fd >= 0) {
			unsigned id = b->fb_id;
			ioctl(fd, DRM_IOCTL_MODE_RMFB, &id);
		}
		if (b->map && b->map != MAP_FAILED)
			munmap(b->map, b->size);
		if (b->handle && fd >= 0) {
			struct drm_mode_destroy_dumb dd;
			memset(&dd, 0, sizeof(dd));
			dd.handle = b->handle;
			ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
		}
		b->map = NULL;
		b->size = 0;
		b->handle = 0;
		b->fb_id = 0;
	}
	ui_nbufs = 0;
}

static const char *bl_paths[] = {
	"/sys/class/backlight/panel0-backlight/brightness",
	"/sys/class/backlight/backlight/brightness", NULL };

const struct nv_fb *nv_fb(void) { return &fb; }

static int rot_norm(int deg)
{
	deg %= 360;
	if (deg < 0)
		deg += 360;
	return deg == 90 || deg == 180 || deg == 270 ? deg : 0;
}

int nv_rotation(void) { return fb.rot; }

/* raw panel touch -> logical canvas, inverse of the present-time rotation.
 * The raw panel is always pw x ph; fb.w/fb.h are the rotated logical size.
 * nv_ui_init()/nv_set_rotation() rebuild the display, call
 * ng_set_screen(fb.w, fb.h) and then every zone/threshold below is derived
 * from these rotated dimensions, so edge coordinates stay in display space. */
void nv_touch_map(int *x, int *y)
{
	int rx = *x, ry = *y;
	switch (fb.rot) {
	case 90:
		*x = ry;
		*y = fb.h - 1 - rx;
		break;
	case 180:
		*x = fb.w - 1 - rx;
		*y = fb.h - 1 - ry;
		break;
	case 270:
		*x = fb.w - 1 - ry;
		*y = rx;
		break;
	}
	if (fb.w > 0 && fb.h > 0) {
		if (*x < 0) *x = 0;
		if (*x >= fb.w) *x = fb.w - 1;
		if (*y < 0) *y = 0;
		if (*y >= fb.h) *y = fb.h - 1;
	}
}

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
	if (rgb == 0) {
		/* Black clears are the common large fill (video letterbox and
		 * whole-screen redraws); use libc's vectorized memset instead of
		 * a scalar per-pixel store loop. */
		size_t bytes = (size_t)w * (fb.rgb565 ? 2 : 4);
		for (int j = 0; j < h; j++) {
			uint8_t *row = fb.mem + (size_t)(y + j) * fb.stride
				       + (size_t)x * (fb.rgb565 ? 2 : 4);
			memset(row, 0, bytes);
		}
	} else if (fb.rgb565) {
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

void nv_blit_rgb(int x, int y, int w, int h, const uint8_t *rgb, int sw, int sh,
		 int cx, int cy, int cw, int ch)
{
	if (!rgb || w <= 0 || h <= 0 || sw <= 0 || sh <= 0)
		return;
	int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
	if (x0 < cx) x0 = cx;
	if (y0 < cy) y0 = cy;
	if (x1 > cx + cw) x1 = cx + cw;
	if (y1 > cy + ch) y1 = cy + ch;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > fb.w) x1 = fb.w;
	if (y1 > fb.h) y1 = fb.h;
	if (x0 >= x1 || y0 >= y1)
		return;
	int up = w > sw || h > sh;
	/* Precomputed column table for the scaled path: source byte offsets
	 * and horizontal weights. This removes two 32-bit divisions per
	 * output pixel, which dominated the cost on ARM. */
	int ncols = x1 - x0;
	int *ctab = NULL;
	if (up) {
		ctab = (int *)malloc((size_t)ncols * 4 * sizeof(int));
		if (!ctab)
			up = 0;
	}
	if (up) {
		for (int i = 0; i < ncols; i++) {
			int fp = (int)(((long)(x0 + i - x) * sw << 8) / w);
			int sx = fp >> 8, fx = fp & 255;
			int sx2 = sx + 1 < sw ? sx + 1 : sx;
			ctab[i * 4 + 0] = sx * 3;
			ctab[i * 4 + 1] = sx2 * 3;
			ctab[i * 4 + 2] = 256 - fx;
			ctab[i * 4 + 3] = fx;
		}
	}
	/* Separable scaling for the 32bpp path: horizontally scale each needed
	 * source row once into a scratch line and blend vertically. Source rows
	 * are reused by ~3 destination rows, so this cuts the work by 3x. */
	uint8_t *ha = NULL, *hb = NULL;
	int ka = -1, kb = -1;
	if (up && !fb.rgb565) {
		ha = (uint8_t *)malloc((size_t)ncols * 3);
		hb = (uint8_t *)malloc((size_t)ncols * 3);
		if (!ha || !hb) {
			free(ha); free(hb);
			ha = hb = NULL;
		}
	}
	for (int yy = y0; yy < y1; yy++) {
		int sy = (int)((long)(yy - y) * sh / h);
		int sy2 = sy;
		int fy = 0;
		if (up) {
			int fp = (int)(((long)(yy - y) * sh << 8) / h);
			sy = fp >> 8;
			fy = fp & 255;
			sy2 = sy + 1 < sh ? sy + 1 : sy;
		}
		int wy0 = 256 - fy, wy1 = fy;
		const uint8_t *srow = rgb + (size_t)sy * sw * 3;
		const uint8_t *srow2 = rgb + (size_t)sy2 * sw * 3;
		if (fb.rgb565) {
			uint16_t *drow = (uint16_t *)(fb.mem + (size_t)yy * fb.stride);
			for (int i = 0; i < ncols; i++) {
				int r, g, b;
				if (!up) {
					int sx = (int)((long)(x0 + i - x) * sw / w);
					const uint8_t *p = srow + (size_t)sx * 3;
					r = p[0]; g = p[1]; b = p[2];
				} else {
					const uint8_t *p00 = srow + ctab[i * 4];
					const uint8_t *p10 = srow + ctab[i * 4 + 1];
					const uint8_t *p01 = srow2 + ctab[i * 4];
					const uint8_t *p11 = srow2 + ctab[i * 4 + 1];
					int w00 = ctab[i * 4 + 2] * wy0, w10 = ctab[i * 4 + 3] * wy0;
					int w01 = ctab[i * 4 + 2] * wy1, w11 = ctab[i * 4 + 3] * wy1;
					r = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) >> 16;
					g = (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) >> 16;
					b = (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) >> 16;
				}
				drow[x0 + i] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
			}
		} else if (!up) {
			uint32_t *drow = (uint32_t *)(fb.mem + (size_t)yy * fb.stride);
			for (int i = 0; i < ncols; i++) {
				int sx = (int)((long)(x0 + i - x) * sw / w);
				const uint8_t *p = srow + (size_t)sx * 3;
				drow[x0 + i] = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
			}
		} else if (!ha) {
			uint32_t *drow = (uint32_t *)(fb.mem + (size_t)yy * fb.stride);
			for (int i = 0; i < ncols; i++) {
				const uint8_t *p00 = srow + ctab[i * 4];
				const uint8_t *p10 = srow + ctab[i * 4 + 1];
				const uint8_t *p01 = srow2 + ctab[i * 4];
				const uint8_t *p11 = srow2 + ctab[i * 4 + 1];
				int w00 = ctab[i * 4 + 2] * wy0, w10 = ctab[i * 4 + 3] * wy0;
				int w01 = ctab[i * 4 + 2] * wy1, w11 = ctab[i * 4 + 3] * wy1;
				int r = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) >> 16;
				int g = (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) >> 16;
				int b = (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) >> 16;
				drow[x0 + i] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
			}
		} else {
			/* Refresh the cached horizontal lines for sy / sy2. */
			if (ka != sy) {
				if (kb == sy) {
					uint8_t *tp = ha; ha = hb; hb = tp;
					int tk = ka; ka = kb; kb = tk;
				} else {
					const uint8_t *src = rgb + (size_t)sy * sw * 3;
					for (int i = 0; i < ncols; i++) {
						const uint8_t *p0 = src + ctab[i * 4];
						const uint8_t *p1 = src + ctab[i * 4 + 1];
						int wx0 = ctab[i * 4 + 2], wx1 = ctab[i * 4 + 3];
						ha[i * 3 + 0] = (uint8_t)((p0[0] * wx0 + p1[0] * wx1) >> 8);
						ha[i * 3 + 1] = (uint8_t)((p0[1] * wx0 + p1[1] * wx1) >> 8);
						ha[i * 3 + 2] = (uint8_t)((p0[2] * wx0 + p1[2] * wx1) >> 8);
					}
					ka = sy;
				}
			}
			if (sy2 != sy && kb != sy2) {
				if (ka == sy2) {
					uint8_t *tp = ha; ha = hb; hb = tp;
					int tk = ka; ka = kb; kb = tk;
				} else {
					const uint8_t *src = rgb + (size_t)sy2 * sw * 3;
					for (int i = 0; i < ncols; i++) {
						const uint8_t *p0 = src + ctab[i * 4];
						const uint8_t *p1 = src + ctab[i * 4 + 1];
						int wx0 = ctab[i * 4 + 2], wx1 = ctab[i * 4 + 3];
						hb[i * 3 + 0] = (uint8_t)((p0[0] * wx0 + p1[0] * wx1) >> 8);
						hb[i * 3 + 1] = (uint8_t)((p0[1] * wx0 + p1[1] * wx1) >> 8);
						hb[i * 3 + 2] = (uint8_t)((p0[2] * wx0 + p1[2] * wx1) >> 8);
					}
					kb = sy2;
				}
			}
			const uint8_t *top = ha;
			const uint8_t *bot = (sy2 == sy) ? ha : hb;
			uint32_t *drow = (uint32_t *)(fb.mem + (size_t)yy * fb.stride) + x0;
			for (int i = 0; i < ncols; i++) {
				int r = (top[i * 3 + 0] * wy0 + bot[i * 3 + 0] * wy1) >> 8;
				int g = (top[i * 3 + 1] * wy0 + bot[i * 3 + 1] * wy1) >> 8;
				int b = (top[i * 3 + 2] * wy0 + bot[i * 3 + 2] * wy1) >> 8;
				*drow++ = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
			}
		}
	}
	free(ctab);
	free(ha);
	free(hb);
}

void nv_frame(int x, int y, int w, int h, int t, uint32_t rgb)
{
	nv_fill(x, y, w, t, rgb);
	nv_fill(x, y + h - t, w, t, rgb);
	nv_fill(x, y, t, h, rgb);
	nv_fill(x + w - t, y, t, h, rgb);
}

/* ---------------- QEAFIVELS design tokens ---------------- */

#define THEME_FILE "/opt/state/theme"

struct nv_theme_t nv_theme_state;

static const struct nv_theme_t theme_dark = {
	.bg = 0x0f1317, .surface = 0x171c22, .surface_hi = 0x20262e,
	.surface_lo = 0x0b0e12, .border = 0x2c353f, .divider = 0x232b34,
	.text = 0xf2f5f7, .text2 = 0xa7b3be, .text3 = 0x71808c,
	.accent = 0x2bb095, .accent_hi = 0x43cfb2, .accent_soft = 0x14352f,
	.on_accent = 0x032019, .danger = 0xff5d5d, .warn = 0xf3b34d,
	.success = 0x37c994, .info = 0x4cb8ff, .scrim = 0x07090c,
	.dark = 1,
};

static const struct nv_theme_t theme_light = {
	.bg = 0xf4f6f7, .surface = 0xffffff, .surface_hi = 0xeef2f4,
	.surface_lo = 0xe6ebee, .border = 0xcfd9e0, .divider = 0xdae2e8,
	.text = 0x151f29, .text2 = 0x53626e, .text3 = 0x83919c,
	.accent = 0x128f79, .accent_hi = 0x2bb095, .accent_soft = 0xd8efe9,
	.on_accent = 0xffffff, .danger = 0xd64040, .warn = 0xa87312,
	.success = 0x148a5d, .info = 0x0f7cc7, .scrim = 0xdfe6ea,
	.dark = 0,
};

const struct nv_theme_t *nv_theme(void) { return &nv_theme_state; }
int nv_theme_is_dark(void) { return nv_theme_state.dark; }

void nv_theme_init(void)
{
	char v[16] = "";
	const char *env = getenv("NOVA_THEME");
	if (env)
		snprintf(v, sizeof(v), "%s", env);
	else
		nv_read_str(THEME_FILE, v, sizeof(v));
	nv_theme_state = (v[0] == 'l' || v[0] == 'L') ? theme_light : theme_dark;
}

void nv_theme_set_dark(int dark)
{
	nv_theme_state = dark ? theme_dark : theme_light;
	mkdir("/opt/state", 0755);
	FILE *f = fopen(THEME_FILE, "w");
	if (f) {
		fprintf(f, "%s\n", dark ? "dark" : "light");
		fclose(f);
	}
}

static int rr_sqrt(int v)
{
	if (v <= 0)
		return 0;
	int r = v;
	for (int i = 0; i < 16 && r > 1; i++) {
		int nr = (r + v / r) / 2;
		if (nr >= r)
			break;
		r = nr;
	}
	while (r * r > v)
		r--;
	return r;
}

/* horizontal inset of a rounded row at dy into a corner of radius r */
static int rr_inset(int dy, int h, int r)
{
	if (r < 1)
		return 0;
	int d = dy < r ? r - dy : (dy >= h - r ? dy - (h - r) + 1 : 0);
	if (d <= 0)
		return 0;
	return r - rr_sqrt(r * r - d * d);
}

void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb)
{
	if (w <= 0 || h <= 0)
		return;
	if (r < 0)
		r = 0;
	if (r * 2 > w)
		r = w / 2;
	if (r * 2 > h)
		r = h / 2;
	for (int j = 0; j < h; j++) {
		int inset = rr_inset(j, h, r);
		nv_fill(x + inset, y + j, w - 2 * inset, 1, rgb);
	}
}

void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb)
{
	if (w <= 0 || h <= 0 || t <= 0)
		return;
	if (r < 0)
		r = 0;
	if (r * 2 > w)
		r = w / 2;
	if (r * 2 > h)
		r = h / 2;
	if (t * 2 >= h || t * 2 >= w) {
		nv_rrect(x, y, w, h, r, rgb);
		return;
	}
	int ir = r > t ? r - t : 0;
	for (int j = 0; j < h; j++) {
		int oi = rr_inset(j, h, r);
		int ox0 = x + oi, ox1 = x + w - oi;
		if (j >= t && j < h - t) {
			int ii = rr_inset(j - t, h - 2 * t, ir);
			int ix0 = x + t + ii, ix1 = x + w - t - ii;
			if (ix0 > ox0)
				nv_fill(ox0, y + j, ix0 - ox0, 1, rgb);
			if (ox1 > ix1)
				nv_fill(ix1, y + j, ox1 - ix1, 1, rgb);
		} else {
			nv_fill(ox0, y + j, ox1 - ox0, 1, rgb);
		}
	}
}

uint32_t nv_mix(uint32_t a, uint32_t b, int t)
{
	if (t < 0)
		t = 0;
	if (t > 255)
		t = 255;
	int ar = (a >> 16) & 0xff, ag = (a >> 8) & 0xff, ab = a & 0xff;
	int br = (b >> 16) & 0xff, bg = (b >> 8) & 0xff, bb = b & 0xff;
	int r = ar + (br - ar) * t / 255;
	int g = ag + (bg - ag) * t / 255;
	int bl = ab + (bb - ab) * t / 255;
	return (uint32_t)((r << 16) | (g << 8) | bl);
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

/* ---------- Vietnamese glyphs: ASCII base + diacritics ----------
 * The 8x16 font has no Vietnamese precomposed glyphs, so a letter is drawn
 * as its base glyph with small mark cells overlaid (tone above, dot below,
 * breve/circumflex/horn/stroke for the modified vowels and d). */
static const unsigned short vn_lo[12][6] = {
	{0x0061,0x00E1,0x00E0,0x1EA3,0x00E3,0x1EA1}, /* a */
	{0x0103,0x1EAF,0x1EB1,0x1EB3,0x1EB5,0x1EB7}, /* ă */
	{0x00E2,0x1EA5,0x1EA7,0x1EA9,0x1EAB,0x1EAD}, /* â */
	{0x0065,0x00E9,0x00E8,0x1EBB,0x1EBD,0x1EB9}, /* e */
	{0x00EA,0x1EBF,0x1EC1,0x1EC3,0x1EC5,0x1EC7}, /* ê */
	{0x0069,0x00ED,0x00EC,0x1EC9,0x0129,0x1ECB}, /* i */
	{0x006F,0x00F3,0x00F2,0x1ECF,0x00F5,0x1ECD}, /* o */
	{0x00F4,0x1ED1,0x1ED3,0x1ED5,0x1ED7,0x1ED9}, /* ô */
	{0x01A1,0x1EDB,0x1EDD,0x1EDF,0x1EE1,0x1EE3}, /* ơ */
	{0x0075,0x00FA,0x00F9,0x1EE7,0x0169,0x1EE5}, /* u */
	{0x01B0,0x1EE9,0x1EEB,0x1EED,0x1EEF,0x1EF1}, /* ư */
	{0x0079,0x00FD,0x1EF3,0x1EF5,0x1EF7,0x1EF9}, /* y */
};
static const unsigned short vn_up[12][6] = {
	{0x0041,0x00C1,0x00C0,0x1EA2,0x00C3,0x1EA0},
	{0x0102,0x1EAE,0x1EB0,0x1EB2,0x1EB4,0x1EB6},
	{0x00C2,0x1EA4,0x1EA6,0x1EA8,0x1EAA,0x1EAC},
	{0x0045,0x00C9,0x00C8,0x1EBA,0x1EBC,0x1EB8},
	{0x00CA,0x1EBE,0x1EC0,0x1EC2,0x1EC4,0x1EC6},
	{0x0049,0x00CD,0x00CC,0x1EC8,0x0128,0x1ECA},
	{0x004F,0x00D3,0x00D2,0x1ECE,0x00D5,0x1ECC},
	{0x00D4,0x1ED0,0x1ED2,0x1ED4,0x1ED6,0x1ED8},
	{0x01A0,0x1EDA,0x1EDC,0x1EDE,0x1EE0,0x1EE2},
	{0x0055,0x00DA,0x00D9,0x1EE6,0x0168,0x1EE4},
	{0x01AF,0x1EE8,0x1EEA,0x1EEC,0x1EEE,0x1EF0},
	{0x0059,0x00DD,0x1EF2,0x1EF4,0x1EF6,0x1EF8},
};
static const unsigned char vn_base_tab[12] =
	{ 'a','a','a','e','e','i','o','o','o','u','u','y' };
static const unsigned char vn_mod_tab[12] =
	{ 0, 1, 2, 0, 2, 0, 0, 2, 3, 0, 3, 0 };

/* returns upper (0/1), sets base/mod/tone; -1 when not Vietnamese */
static int vn_lookup(int cp, unsigned char *base, unsigned char *mod,
		     unsigned char *tone)
{
	for (int u = 0; u < 2; u++)
		for (int r = 0; r < 12; r++)
			for (int t = 0; t < 6; t++)
				if ((u ? vn_up : vn_lo)[r][t] == cp) {
					*base = vn_base_tab[r];
					*mod = vn_mod_tab[r];
					*tone = (unsigned char)t;
					return u;
				}
	if (cp == 0x0110 || cp == 0x0111) {
		*base = 'd';
		*mod = 4;
		*tone = 0;
		return cp == 0x0110;
	}
	return -1;
}

static void draw_glyph(int x, int y, int s, uint32_t rgb, unsigned char c)
{
	const unsigned char *g = font8x16 + (size_t)c * 16;
	for (int row = 0; row < 16; row++) {
		unsigned char bits = g[row];
		for (int col = 0; col < 8; col++)
			if (bits & (0x80 >> col))
				nv_fill(x + col * s, y + row * s, s, s, rgb);
	}
}

static void mark_cells(int x, int y, int s, uint32_t rgb,
		       const signed char *cells, int n)
{
	for (int i = 0; i < n; i += 2)
		nv_fill(x + cells[i] * s, y + cells[i + 1] * s, s, s, rgb);
}

/* mod: 0 none, 1 breve, 2 circumflex, 3 horn, 4 stroke; tone 0..5 */
static void vn_marks(int x, int y, int s, uint32_t rgb, int mod, int tone,
		     int upper)
{
	static const signed char acute[] = { 3,0, 4,1, 5,2 };
	static const signed char acute_s[] = { 3,0, 4,0, 5,1 };
	static const signed char grave[] = { 5,0, 4,1, 3,2 };
	static const signed char grave_s[] = { 5,0, 4,0, 3,1 };
	static const signed char hook[] = { 3,0, 4,0, 5,1, 4,2, 3,2 };
	static const signed char hook_s[] = { 3,0, 4,0, 5,1, 4,1 };
	static const signed char tilde[] = { 2,2, 3,1, 4,1, 5,2 };
	static const signed char tilde_s[] = { 2,1, 3,0, 4,0, 5,1 };
	static const signed char breve[] = { 3,3, 4,4, 5,3 };
	static const signed char circ[] = { 4,2, 3,4, 5,4 };
	static const signed char horn[] = { 5,6, 6,5, 7,4 };
	if (mod == 1)
		mark_cells(x, y, s, rgb, breve, 6);
	else if (mod == 2)
		mark_cells(x, y, s, rgb, circ, 6);
	else if (mod == 3)
		mark_cells(x, y, s, rgb, horn, 6);
	else if (mod == 4) {
		/* Roboto puts the bar on the bowl top (đ) or mid-cap (Đ). */
		int row = upper ? 8 : 6;
		for (int c = 0; c < 8; c++)
			nv_fill(x + c * s, y + row * s, s, s, rgb);
	}
	int small = mod != 0;   /* both marks must fit above a lowercase x-height */
	switch (tone) {
	case 1: mark_cells(x, y, s, rgb, small ? acute_s : acute, small ? 6 : 6); break;
	case 2: mark_cells(x, y, s, rgb, small ? grave_s : grave, small ? 6 : 6); break;
	case 3: mark_cells(x, y, s, rgb, small ? hook_s : hook, small ? 8 : 10); break;
	case 4: mark_cells(x, y, s, rgb, small ? tilde_s : tilde, 8); break;
	case 5: /* dot below */
		mark_cells(x, y, s, rgb, (const signed char[]){ 3,13, 4,13, 3,14, 4,14 }, 8);
		break;
	}
}

/* ---------- system font size ----------
 * /opt/state/font_scale holds a percent (70..200, default 100). Both the
 * TTF and bitmap text paths scale by it, and nv_textw() always measures
 * with the same scale nv_text() draws, so centring stays correct. */
#define NV_FONT_SCALE_FILE "/opt/state/font_scale"
static int g_font_pct;

int nv_font_scale_percent(void)
{
	if (g_font_pct > 0)
		return g_font_pct;
	int pct = nv_read_int(NV_FONT_SCALE_FILE, 100);
	if (pct < 70)
		pct = 70;
	if (pct > 200)
		pct = 200;
	g_font_pct = pct;
	return pct;
}

void nv_font_scale_set(int pct)
{
	if (pct < 70)
		pct = 70;
	if (pct > 200)
		pct = 200;
	g_font_pct = pct;
	FILE *f = fopen(NV_FONT_SCALE_FILE, "w");
	if (f) {
		fprintf(f, "%d\n", pct);
		fclose(f);
	}
}

/* ---------- font family / weight / italic ----------
 * Same state files for every process: the shell writes them from
 * Settings > Display > Customize and nova-ui apps read them at startup
 * (the value is cached per process). */
#define NV_FONT_FAMILY_FILE "/opt/state/font_family"
#define NV_FONT_WEIGHT_FILE "/opt/state/font_weight"
#define NV_FONT_ITALIC_FILE "/opt/state/font_italic"

static const struct {
	const char *label;
	const char *file;
} s_font_families[] = {
	{ "Roboto", "Roboto.ttf" },
	{ "Montserrat", "Montserrat-Medium.ttf" },
	{ "Ubuntu", "Ubuntu.ttf" },
	{ "DejaVu Mono", "DejaVuSansMono.ttf" },
};
#define NV_FONT_FAMILIES ((int)(sizeof(s_font_families) / sizeof(s_font_families[0])))

static int g_font_family = -1, g_font_weight_v = -1, g_font_italic_v = -1;

int nv_font_family_count(void) { return NV_FONT_FAMILIES; }

const char *nv_font_family_label(int i)
{
	if (i < 0 || i >= NV_FONT_FAMILIES)
		i = 0;
	return s_font_families[i].label;
}

const char *nv_font_family_path(int i)
{
	static char buf[256];
	if (i < 0 || i >= NV_FONT_FAMILIES)
		i = 0;
	const char *dir = getenv("NOVA_FONT_DIR");
	if (dir && *dir) {
		snprintf(buf, sizeof(buf), "%s/%s", dir, s_font_families[i].file);
		if (access(buf, R_OK) == 0)
			return buf;
	}
	if (i == 0) {
		const char *p = getenv("NOVA_FONT_FILE");
		if (p && *p)
			return p;
	}
	snprintf(buf, sizeof(buf), "/usr/share/fonts/%s", s_font_families[i].file);
	return buf;
}

int nv_font_family_index(void)
{
	if (g_font_family >= 0)
		return g_font_family;
	int i = nv_read_int(NV_FONT_FAMILY_FILE, 0);
	if (i < 0 || i >= NV_FONT_FAMILIES)
		i = 0;
	g_font_family = i;
	return i;
}

static void font_state_write(const char *path, int v)
{
	FILE *f = fopen(path, "w");
	if (f) {
		fprintf(f, "%d\n", v);
		fclose(f);
	}
}

void nv_font_family_set(int i)
{
	if (i < 0 || i >= NV_FONT_FAMILIES)
		i = 0;
	g_font_family = i;
	font_state_write(NV_FONT_FAMILY_FILE, i);
}

int nv_font_weight(void)
{
	if (g_font_weight_v >= 0)
		return g_font_weight_v;
	int w = nv_read_int(NV_FONT_WEIGHT_FILE, 0);
	if (w < 0)
		w = 0;
	if (w > 2)
		w = 2;
	g_font_weight_v = w;
	return w;
}

void nv_font_weight_set(int w)
{
	if (w < 0)
		w = 0;
	if (w > 2)
		w = 2;
	g_font_weight_v = w;
	font_state_write(NV_FONT_WEIGHT_FILE, w);
}

int nv_font_italic(void)
{
	if (g_font_italic_v >= 0)
		return g_font_italic_v;
	g_font_italic_v = nv_read_int(NV_FONT_ITALIC_FILE, 0) ? 1 : 0;
	return g_font_italic_v;
}

void nv_font_italic_set(int on)
{
	g_font_italic_v = on ? 1 : 0;
	font_state_write(NV_FONT_ITALIC_FILE, g_font_italic_v);
}

void nv_font_reset(void)
{
	unlink(NV_FONT_FAMILY_FILE);
	unlink(NV_FONT_WEIGHT_FILE);
	unlink(NV_FONT_ITALIC_FILE);
	g_font_family = 0;
	g_font_weight_v = 0;
	g_font_italic_v = 0;
}

/* ---------- True Tone ----------
 * Warms the display when the room is dim so white stays comfortable in
 * every light. Lux comes from an IIO illuminance channel, or from
 * /opt/state/ambient_lux for a sensor daemon / host preview. Without a
 * source the UI reports the sensor as unavailable instead of pretending. */
#define NV_TRUE_TONE_FILE "/opt/state/true_tone"
#define NV_AMBIENT_LUX_FILE "/opt/state/ambient_lux"

static int g_true_tone = -1;
static int g_lux = -2;
static int64_t g_lux_ms;

static int64_t nv_mono_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int nv_true_tone_enabled(void)
{
	if (g_true_tone < 0)
		g_true_tone = nv_read_int(NV_TRUE_TONE_FILE, 0) ? 1 : 0;
	return g_true_tone;
}

void nv_true_tone_set(int on)
{
	g_true_tone = on ? 1 : 0;
	FILE *f = fopen(NV_TRUE_TONE_FILE, "w");
	if (f) {
		fprintf(f, "%d\n", g_true_tone);
		fclose(f);
	}
}

int nv_ambient_lux(void)
{
	int64_t now = nv_mono_ms();
	if (g_lux != -2 && now - g_lux_ms < 1000)
		return g_lux;
	g_lux_ms = now;
	g_lux = -1;
	int v = nv_read_int(NV_AMBIENT_LUX_FILE, -9999);
	if (v != -9999 && v >= 0) {
		g_lux = v;
		return g_lux;
	}
	for (int i = 0; i < 8; i++) {
		char p[128];
		snprintf(p, sizeof(p),
			 "/sys/bus/iio/devices/iio:device%d/in_illuminance_input", i);
		v = nv_read_int(p, -9999);
		if (v != -9999 && v >= 0) {
			g_lux = v;
			break;
		}
	}
	return g_lux;
}

static int bitmap_eff(int s)
{
	int e = (s * nv_font_scale_percent() + 50) / 100;
	return e < 1 ? 1 : e;
}

static int ttf_px(int s)
{
	int px = (16 * s * nv_font_scale_percent() + 50) / 100;
	return px < 6 ? 6 : px;
}

static int bitmap_textw(int s, const char *str)
{
	int n = 0;
	while (*str) {
		int cp = utf8_next(&str);
		unsigned char b, m, t;
		if (cp < 128 || vn_lookup(cp, &b, &m, &t) >= 0)
			n += 1;
		else
			n += (int)strlen(xlit(cp));
	}
	return n * 8 * bitmap_eff(s);
}

static void bitmap_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	s = bitmap_eff(s);
	while (*str) {
		int cp = utf8_next(&str);
		if (cp < 128) {
			draw_glyph(x, y, s, rgb, (unsigned char)cp);
			x += 8 * s;
			continue;
		}
		unsigned char b, m, t;
		int up = vn_lookup(cp, &b, &m, &t);
		if (up >= 0) {
			draw_glyph(x, y, s, rgb, (unsigned char)(up ? b - 32 : b));
			vn_marks(x, y, s, rgb, m, t, up);
			x += 8 * s;
			continue;
		}
		const char *out = xlit(cp);
		for (const char *q = out; *q; q++) {
			unsigned char c = (unsigned char)*q;
			if (c < 32 || c > 126) c = '?';
			draw_glyph(x, y, s, rgb, c);
			x += 8 * s;
		}
	}
}

/* ---------- Roboto (stb_truetype) ----------
 * The glyph cache is keyed by (codepoint, em px).  Coverage is blended over
 * whatever the app already painted, so text works on every surface. */
#ifndef NOVA_UI_NO_TTF
typedef struct {
	int cp, px, style;
	int advance, w, h, xoff, yoff;
	unsigned char *bm;
} ttf_glyph_t;

#define TTF_GLYPHS 768
static stbtt_fontinfo ttf;
static unsigned char *ttf_data;
static stbtt_fontinfo ttf_fallback;
static unsigned char *ttf_fallback_data;
static int ttf_fallback_state;                 /* 0 untried, 1 ok, -1 failed */
static ttf_glyph_t ttf_cache[TTF_GLYPHS];
static int ttf_nglyph, ttf_next, ttf_state;   /* 0 untried, 1 ok, -1 failed */

/* Fonts such as Ubuntu lack Vietnamese precomposed glyphs; keep Roboto as a
 * per-glyph fallback so those characters never render as '?'. */
static void ttf_load_fallback(void)
{
	if (ttf_fallback_state)
		return;
	ttf_fallback_state = -1;
	const char *path = nv_font_family_path(0);
	FILE *f = (path && *path) ? fopen(path, "rb") : NULL;
	if (!f)
		return;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0 || len > 8 * 1024 * 1024) {
		fclose(f);
		return;
	}
	ttf_fallback_data = (unsigned char *)malloc((size_t)len);
	if (!ttf_fallback_data || fread(ttf_fallback_data, 1, (size_t)len, f) != (size_t)len ||
	    !stbtt_InitFont(&ttf_fallback, ttf_fallback_data, 0)) {
		free(ttf_fallback_data);
		ttf_fallback_data = NULL;
		fclose(f);
		return;
	}
	fclose(f);
	ttf_fallback_state = 1;
}

static int ttf_load(void)
{
	if (ttf_state)
		return ttf_state > 0;
	ttf_state = -1;
	const char *path = nv_font_family_path(nv_font_family_index());
	FILE *f = (path && *path) ? fopen(path, "rb") : NULL;
	if (!f) {
		path = getenv("NOVA_FONT_FILE");
		if (!path || !*path)
			path = NOVA_FONT_FILE;
		f = fopen(path, "rb");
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
	ttf_data = (unsigned char *)malloc((size_t)len);
	if (!ttf_data) {
		fclose(f);
		return 0;
	}
	if (fread(ttf_data, 1, (size_t)len, f) != (size_t)len ||
	    !stbtt_InitFont(&ttf, ttf_data, 0)) {
		free(ttf_data);
		ttf_data = NULL;
		fclose(f);
		return 0;
	}
	fclose(f);
	ttf_state = 1;
	ttf_load_fallback();
	return 1;
}

static void ttf_blend(int x, int y, uint32_t rgb, int a)
{
	if (a <= 0 || x < 0 || y < 0 || x >= fb.w || y >= fb.h)
		return;
	if (a > 255) a = 255;
	if (fb.rgb565) {
		uint16_t *p = (uint16_t *)(fb.mem + (size_t)y * fb.stride) + x;
		uint16_t v = *p;
		int r = ((v >> 11) & 0x1f) << 3, g = ((v >> 5) & 0x3f) << 2, b = (v & 0x1f) << 3;
		int cr = (rgb >> 16) & 0xff, cg = (rgb >> 8) & 0xff, cb = rgb & 0xff;
		r += (cr - r) * a / 255;
		g += (cg - g) * a / 255;
		b += (cb - b) * a / 255;
		*p = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
	} else {
		uint32_t *p = (uint32_t *)(fb.mem + (size_t)y * fb.stride) + x;
		*p = nv_mix(*p & 0xffffff, rgb & 0xffffff, a);
	}
}

static ttf_glyph_t *ttf_glyph(int cp, int px)
{
	int style = nv_font_weight() * 2 + (nv_font_italic() ? 1 : 0);
	for (int i = 0; i < ttf_nglyph; i++) {
		ttf_glyph_t *g = &ttf_cache[i];
		if (g->cp == cp && g->px == px && g->style == style)
			return g;
	}
	ttf_glyph_t *g;
	if (ttf_nglyph < TTF_GLYPHS) {
		g = &ttf_cache[ttf_nglyph++];
	} else {
		g = &ttf_cache[ttf_next++ % TTF_GLYPHS];
		free(g->bm);
	}
	memset(g, 0, sizeof(*g));
	g->cp = cp;
	g->px = px;
	g->style = style;

	stbtt_fontinfo *face = &ttf;
	int gi = stbtt_FindGlyphIndex(face, cp);
	if (!gi && ttf_fallback_state > 0) {
		int fg = stbtt_FindGlyphIndex(&ttf_fallback, cp);
		if (fg) {
			face = &ttf_fallback;
			gi = fg;
		}
	}
	if (!gi)
		gi = stbtt_FindGlyphIndex(face, '?');
	if (!gi)
		gi = stbtt_FindGlyphIndex(face, ' ');
	float scale = stbtt_ScaleForPixelHeight(face, (float)px);
	int adv = 0, lsb = 0;
	stbtt_GetGlyphHMetrics(face, gi, &adv, &lsb);
	g->advance = (int)(adv * scale + 0.5f);
	/* Synthetic weight widens the cell like a real bold face; italic adds
	 * the shear overhang so the next glyph does not collide. */
	int weight = nv_font_weight();
	if (weight == 1)
		g->advance += (px + 12) / 24;
	else if (weight >= 2)
		g->advance += (px + 6) / 12;
	if (nv_font_italic())
		g->advance += (px + 8) / 16;
	unsigned char *bm = stbtt_GetGlyphBitmap(face, 0, scale, gi, &g->w, &g->h,
						 &g->xoff, &g->yoff);
	if (bm && g->w > 0 && g->h > 0) {
		g->bm = (unsigned char *)malloc((size_t)g->w * g->h);
		if (g->bm)
			memcpy(g->bm, bm, (size_t)g->w * g->h);
	}
	if (bm)
		stbtt_FreeBitmap(bm, NULL);
	return g;
}

static int ttf_textw(int s, const char *str)
{
	if (!ttf_load())
		return bitmap_textw(s, str);
	int px = ttf_px(s);
	int x = 0;
	while (*str) {
		int cp = utf8_next(&str);
		x += ttf_glyph(cp, px)->advance;
	}
	return x;
}

static void ttf_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	if (!ttf_load()) {
		bitmap_text(x, y, s, rgb, str);
		return;
	}
	int px = ttf_px(s);
	float scale = stbtt_ScaleForPixelHeight(&ttf, (float)px);
	int asc = 0, desc = 0, gap = 0;
	stbtt_GetFontVMetrics(&ttf, &asc, &desc, &gap);
	int baseline = y + (int)(asc * scale + 0.5f);
	int weight = nv_font_weight();
	int shear = nv_font_italic() ? (px * 22 + 50) / 100 : 0;
	while (*str) {
		int cp = utf8_next(&str);
		ttf_glyph_t *g = ttf_glyph(cp, px);
		if (g->bm) {
			int denom = g->h > 1 ? g->h - 1 : 1;
			for (int j = 0; j < g->h; j++) {
				const unsigned char *row = g->bm + (size_t)j * g->w;
				int sx = shear ? (g->h - 1 - j) * shear / denom : 0;
				for (int i = 0; i < g->w; i++) {
					if (!row[i])
						continue;
					int gx = x + g->xoff + i + sx;
					int gy = baseline + g->yoff + j;
					ttf_blend(gx, gy, rgb, row[i]);
					if (weight > 0)
						ttf_blend(gx + 1, gy, rgb, row[i]);
					if (weight > 1)
						ttf_blend(gx + 2, gy, rgb, row[i]);
				}
			}
		}
		x += g->advance;
	}
}
#else
static int ttf_textw(int s, const char *str) { return bitmap_textw(s, str); }
static void ttf_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	bitmap_text(x, y, s, rgb, str);
}
#endif

int nv_textw(int s, const char *str)
{
	return ttf_textw(s, str);
}

void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	ttf_text(x, y, s, rgb, str);
}

/* ---------- Material Icons (separate stb_truetype face) ---------- */
#ifndef NOVA_UI_NO_TTF
static stbtt_fontinfo icon_ttf;
static unsigned char *icon_data;
static int icon_state;		/* 0 untried, 1 ok, -1 failed */

static int icon_load(void)
{
	if (icon_state)
		return icon_state > 0;
	icon_state = -1;
	const char *path = getenv("NOVA_ICON_FONT_FILE");
	if (!path || !*path)
		path = NOVA_ICON_FONT_FILE;
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0 || len > 8 * 1024 * 1024) {
		fclose(f);
		return 0;
	}
	icon_data = (unsigned char *)malloc((size_t)len);
	if (!icon_data) {
		fclose(f);
		return 0;
	}
	if (fread(icon_data, 1, (size_t)len, f) != (size_t)len ||
	    !stbtt_InitFont(&icon_ttf, icon_data, 0)) {
		free(icon_data);
		icon_data = NULL;
		fclose(f);
		return 0;
	}
	fclose(f);
	icon_state = 1;
	return 1;
}
#endif

void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp)
{
#ifndef NOVA_UI_NO_TTF
	if (size <= 0 || !icon_load())
		return;
	int gi = stbtt_FindGlyphIndex(&icon_ttf, (int)cp);
	if (!gi)
		return;
	float scale = stbtt_ScaleForMappingEmToPixels(&icon_ttf, (float)size);
	int w = 0, h = 0, xoff = 0, yoff = 0;
	unsigned char *bm = stbtt_GetGlyphBitmap(&icon_ttf, 0, scale, gi,
						&w, &h, &xoff, &yoff);
	if (!bm)
		return;
	int x0 = cx - w / 2, y0 = cy - h / 2;
	for (int j = 0; j < h; j++) {
		const unsigned char *row = bm + (size_t)j * w;
		for (int i = 0; i < w; i++)
			if (row[i])
				ttf_blend(x0 + i, y0 + j, rgb, row[i]);
	}
	stbtt_FreeBitmap(bm, NULL);
#else
	(void)cx; (void)cy; (void)size; (void)rgb; (void)cp;
#endif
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

/* Backlight scale comes from the panel's max_brightness (4095 on violet's
 * panel0-backlight, but other kernels expose 0..255). Shell state always
 * speaks the 0..4095 scale; nv_backlight() scales and clamps to the actual
 * hardware maximum and skips duplicate writes. */
static int bl_max = -1;
static int bl_last_raw = -1;

static int backlight_max_for(const char *path)
{
	char mp[256];
	const char *slash = strrchr(path, '/');
	if (!slash)
		return 4095;
	snprintf(mp, sizeof(mp), "%.*s/max_brightness",
		 (int)(slash - path), path);
	FILE *f = fopen(mp, "r");
	int mx = 0;
	if (f) {
		if (fscanf(f, "%d", &mx) != 1)
			mx = 0;
		fclose(f);
	}
	return mx > 0 ? mx : 4095;
}

void nv_backlight(int level)
{
	if (level < 0)
		level = 0;
	if (level > 4095)
		level = 4095;
	if (bl_max < 0) {
		bl_max = 4095;
		for (int i = 0; bl_paths[i]; i++) {
			if (access(bl_paths[i], F_OK) == 0) {
				bl_max = backlight_max_for(bl_paths[i]);
				break;
			}
		}
	}
	long scaled = (long)level * (long)bl_max / 4095;
	if (scaled < 0)
		scaled = 0;
	if (scaled > bl_max)
		scaled = bl_max;
	if (scaled == bl_last_raw)
		return;
	char b[24];
	int n = snprintf(b, sizeof(b), "%ld", scaled);
	for (int i = 0; bl_paths[i]; i++) {
		int f = open(bl_paths[i], O_WRONLY);
		if (f < 0) continue;
		ssize_t wr = write(f, b, (size_t)n);
		close(f);
		if (wr == n)
			bl_last_raw = (int)scaled;
		return;
	}
}

/* Rotate the logical canvas (fb.mem) into a physical scanout buffer. */
static void rot_copy(const struct nv_fb *f, uint8_t *dst)
{
	const uint32_t *s = (const uint32_t *)f->mem;
	uint32_t *d = (uint32_t *)dst;
	int lw = f->w, lh = f->h;
	size_t sp = f->stride / 4, dp = f->pstride / 4;

	switch (f->rot) {
	case 90:   /* (x,y) -> (lh-1-y, x) */
		for (int y = 0; y < lh; y++) {
			const uint32_t *sr = s + (size_t)y * sp;
			int px = lh - 1 - y;
			for (int x = 0; x < lw; x++)
				d[(size_t)x * dp + px] = sr[x];
		}
		break;
	case 180:  /* (x,y) -> (lw-1-x, lh-1-y) */
		for (int y = 0; y < lh; y++) {
			const uint32_t *sr = s + (size_t)y * sp;
			uint32_t *dr = d + (size_t)(lh - 1 - y) * dp;
			for (int x = 0; x < lw; x++)
				dr[lw - 1 - x] = sr[x];
		}
		break;
	case 270:  /* (x,y) -> (y, lw-1-x) */
		for (int y = 0; y < lh; y++) {
			const uint32_t *sr = s + (size_t)y * sp;
			for (int x = 0; x < lw; x++)
				d[(size_t)(lw - 1 - x) * dp + y] = sr[x];
		}
		break;
	}
}

static int page_flip(uint32_t fb_id)
{
	struct drm_mode_crtc_page_flip pf;
	int rc = -1;
	memset(&pf, 0, sizeof(pf));
	pf.crtc_id = fb.pf_crtc;
	pf.fb_id = fb_id;
	for (int try = 0; try < 12; try++) {
		rc = ioctl(fb.fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf);
		if (rc == 0 || errno != EBUSY)
			break;
		usleep(2000);
	}
	return rc;
}

static void wait_vblank(void)
{
	union drm_wait_vblank vbl;
	memset(&vbl, 0, sizeof(vbl));
	vbl.request.type = _DRM_VBLANK_RELATIVE;
	vbl.request.sequence = 1;
	ioctl(fb.fd, DRM_IOCTL_WAIT_VBLANK, &vbl);
}

void nv_present(void)
{
	if (!use_drm)
		return;
	/* System overlay: Home Indicator pill (auto contrast, safe-area geometry),
	 * drawn above every app/shell frame and below the volume HUD. */
	if (fb.mem && fb.w > 0 && fb.h > 0 && (fb.bpp == 32 || fb.bpp == 16)) {
		nv_hi_config_t hc;
		nv_hi_config_default(&hc);
		nv_hi_draw_fb(fb.mem, fb.w, fb.h, fb.stride, fb.rgb565, &hc);
	}
	/* The OS volume HUD is painted here so every app shows the same one
	 * without wiring anything; apps may still call nv_volume_draw()
	 * explicitly beforehand (same pixels, drawn twice in that case). */
	nv_volume_draw();
#ifdef NOVA_UI_GLES
	/* Optional GPU composition/present backend: upload the finished logical
	 * canvas to Zink/Turnip and read it back. Falls back to the CPU pixels
	 * unchanged when VQG_BACKEND!=gles or EGL/GLES initialization fails. */
	if (fb.mem && fb.w > 0 && fb.h > 0 && fb.bpp == 32 && !fb.rgb565 &&
	    (fb.stride % 4) == 0)
		(void)vqg_gles_blit_frame((uint32_t *)fb.mem, fb.w, fb.h,
					 fb.stride / 4);
#endif
	if (fb.rot) {
		if (!fb.scan[0])
			return;
		static int flip_reported;
		int t = fb.scan[1] ? 1 - fb.cur : fb.cur;
		rot_copy(&fb, fb.scan[t]);
		if (fb.scan[1]) {
			int rc = page_flip(fb.scan_id[t]);
			if (!flip_reported) {
				flip_reported = 1;
				fprintf(stderr, "flip: %s (rot %d)\n",
					rc == 0 ? "ok" : strerror(errno), fb.rot);
			}
			if (rc == 0) {
				wait_vblank();
				fb.cur = t;
				return;
			}
		}
		struct drm_mode_fb_dirty_cmd d;
		memset(&d, 0, sizeof(d));
		d.fb_id = fb.scan_id[fb.cur];
		ioctl(fb.fd, DRM_IOCTL_MODE_DIRTYFB, &d);
		return;
	}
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

void nv_save_backdrop(void)
{
	if (!use_drm || !fb.mem || fb.w <= 0 || fb.h <= 0 || fb.bpp != 32 ||
	    fb.rgb565 || fb.stride <= 0)
		return;
	/* Displayed logical canvas: with rotation, fb.mem is the logical
	 * canvas copied into the scan buffer at present; with unrotated
	 * double buffering, present() swaps mem/mem2 so the scanned-out
	 * frame is fb.mem2. */
	const uint32_t *src = (const uint32_t *)(fb.rot ? fb.mem :
				((fb.dbl && fb.mem2) ? fb.mem2 : fb.mem));
	size_t sp = (size_t)fb.stride / 4;
	int w = fb.w, h = fb.h;
	FILE *f = fopen("/run/nova_cc_backdrop.tmp", "wb");
	if (!f)
		return;
	static const char magic[8] = { 'N', 'V', 'C', 'C', 'B', '1', 0, 0 };
	fwrite(magic, 1, 8, f);
	int32_t hdr[3] = { w, h, g_rot };
	fwrite(hdr, sizeof(int32_t), 3, f);
	uint8_t *row = (uint8_t *)malloc((size_t)w * 4);
	if (row) {
		for (int y = 0; y < h; y++) {
			const uint32_t *sr = src + (size_t)y * sp;
			uint32_t *dr = (uint32_t *)row;
			for (int x = 0; x < w; x++)
				dr[x] = 0xFF000000u | (sr[x] & 0x00FFFFFFu);
			fwrite(row, 1, (size_t)w * 4, f);
		}
	}
	fclose(f);
	if (!row) {
		unlink("/run/nova_cc_backdrop.tmp");
		return;
	}
	free(row);
	rename("/run/nova_cc_backdrop.tmp", "/run/nova_cc_backdrop");
}

static void init_fill_bg(uint8_t *mem, int pitch, int w, int h, int bpp,
                         uint32_t rgb)
{
	if (!mem || pitch <= 0 || w <= 0 || h <= 0)
		return;
	rgb &= 0x00FFFFFFu;
	if (bpp == 16) {
		uint16_t v = (uint16_t)((((rgb >> 16) & 0xFF) >> 3) << 11 |
					(((rgb >> 8) & 0xFF) >> 2) << 5 |
					((rgb & 0xFF) >> 3));
		for (int y = 0; y < h; y++) {
			uint16_t *row = (uint16_t *)(mem + (size_t)y *
						    (size_t)pitch);
			for (int x = 0; x < w; x++)
				row[x] = v;
		}
		return;
	}
	uint32_t px = 0xFF000000u | rgb;
	for (int y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *)(mem + (size_t)y * (size_t)pitch);
		for (int x = 0; x < w; x++)
			row[x] = px;
	}
}

/* Direct KMS setup on /dev/dri/card0: connector -> mode -> dumb fb -> crtc. */
static int drm_init(void)
{
	int stage = 0;
	int fd = open("/dev/dri/card0", O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "drm: open fail errno=%d\n", errno);
		return -1;
	}
	stage = 1;
	if (ioctl(fd, DRM_IOCTL_SET_MASTER, 0) < 0)
		fprintf(stderr, "drm: set_master errno=%d\n", errno);
	stage = 2;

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

	int rot = g_rot;
	int lw = mode.hdisplay, lh = mode.vdisplay;
	if (rot == 90 || rot == 270) {
		lw = mode.vdisplay;
		lh = mode.hdisplay;
	}

	stage = 3;
	struct drm_mode_create_dumb cd;
	memset(&cd, 0, sizeof(cd));
	cd.width = mode.hdisplay;
	cd.height = mode.vdisplay;
	cd.bpp = 32;
	if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd) < 0)
		goto fail;
	drm_track_buf(NULL, cd.size, cd.handle);

	stage = 4;
	struct drm_mode_map_dumb md;
	memset(&md, 0, sizeof(md));
	md.handle = cd.handle;
	if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0)
		goto fail;
	stage = 5;
	uint8_t *mem = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
	if (mem == MAP_FAILED)
		goto fail;
	{
		struct ui_drm_buf *b = drm_buf_handle(cd.handle);
		if (b) b->map = mem;
	}

	stage = 6;
	struct drm_mode_fb_cmd2 f;
	memset(&f, 0, sizeof(f));
	f.width = cd.width;
	f.height = cd.height;
	f.pixel_format = DRM_FORMAT_XRGB8888;
	f.handles[0] = cd.handle;
	f.pitches[0] = cd.pitch;
	if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f) < 0)
		goto fail;
	{
		struct ui_drm_buf *b = drm_buf_handle(cd.handle);
		if (b) b->fb_id = f.fb_id;
	}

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
		drm_track_buf(NULL, cd2.size, cd2.handle);
		struct drm_mode_map_dumb md2;
		memset(&md2, 0, sizeof(md2));
		md2.handle = cd2.handle;
		if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md2) == 0)
			mem2 = mmap(NULL, cd2.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md2.offset);
		if (mem2 == MAP_FAILED) mem2 = NULL;
		if (mem2) {
			struct ui_drm_buf *b = drm_buf_handle(cd2.handle);
			if (b) b->map = mem2;
		}
		f2.width = cd2.width;
		f2.height = cd2.height;
		f2.pixel_format = DRM_FORMAT_XRGB8888;
		f2.handles[0] = cd2.handle;
		f2.pitches[0] = cd2.pitch;
		if (!mem2 || ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &f2) < 0) {
			mem2 = NULL;
		} else {
			struct ui_drm_buf *b = drm_buf_handle(cd2.handle);
			if (b) b->fb_id = f2.fb_id;
		}
	}

	/* rotation needs a separate logical canvas in the rotated dimensions */
	uint8_t *lmem = NULL;
	size_t llen = 0;
	int lpitch = 0;
	if (rot) {
		struct drm_mode_create_dumb cd3;
		memset(&cd3, 0, sizeof(cd3));
		cd3.width = lw;
		cd3.height = lh;
		cd3.bpp = 32;
		struct drm_mode_map_dumb md3;
		memset(&md3, 0, sizeof(md3));
		if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd3) != 0)
			goto fail;
		drm_track_buf(NULL, cd3.size, cd3.handle);
		md3.handle = cd3.handle;
		if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md3) != 0)
			goto fail;
		lmem = mmap(NULL, cd3.size, PROT_READ | PROT_WRITE,
			    MAP_SHARED, fd, md3.offset);
		if (lmem == MAP_FAILED) {
			lmem = NULL;
			goto fail;
		}
		llen = cd3.size;
		lpitch = cd3.pitch;
		{
			struct ui_drm_buf *b = drm_buf_handle(cd3.handle);
			if (b) b->map = lmem;
		}
	}

	/* Pre-fill both pages with the active theme background instead of a
	 * stark white frame: the modeset can briefly show one page before the
	 * app's first splash/frame, and the shell launch card uses the same
	 * theme background, so the handoff is seamless and never flashes white. */
	uint32_t boot_bg = nv_theme_state.bg;
	init_fill_bg(mem, cd.pitch, cd.width, cd.height, 32, boot_bg);
	if (mem2) init_fill_bg(mem2, cd2.pitch, cd2.width, cd2.height, 32, boot_bg);
	if (lmem) init_fill_bg(lmem, lpitch, lw, lh, 32, boot_bg);

	stage = 7;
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
	fb.bpp = 32;
	fb.rgb565 = 0;
	fb.drm = 1;
	fb.drm_fb_id = f.fb_id;
	fb.pf_crtc = crtc_id;
	fb.pw = mode.hdisplay;
	fb.ph = mode.vdisplay;
	fb.pstride = cd.pitch;
	fb.scan_len = cd.size;
	if (rot) {
		fb.rot = rot;
		fb.w = lw;
		fb.h = lh;
		fb.stride = lpitch;
		fb.len = llen;
		fb.mem = lmem;
		fb.mem2 = NULL;
		fb.dbl = 0;          /* mem is always the logical canvas */
		fb.scan[0] = mem;
		fb.scan[1] = mem2;
		fb.scan_id[0] = f.fb_id;
		fb.scan_id[1] = mem2 ? f2.fb_id : f.fb_id;
		fb.cur = 0;
	} else {
		fb.mem = mem;
		fb.w = cd.width;
		fb.h = cd.height;
		fb.stride = cd.pitch;
		fb.len = cd.size;
		if (mem2) {
			fb.dbl = 1;
			/* draw into the buffer that is not being scanned out: avoids
			 * tearing on the first frame after a modeset */
			fb.mem = mem2;
			fb.mem2 = mem;
			fb.drm_fb_id = f2.fb_id;
			fb.drm_fb_id2 = f.fb_id;
		}
	}
	use_drm = 1;
	return 0;
fail:
	fprintf(stderr, "drm: init fail stage=%d errno=%d (%s)\n", stage, errno,
		strerror(errno));
	drm_free_bufs(fd);
	close(fd);
	return -2;
}

static int fbdev_init(void)
{
	fb.fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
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
			init_fill_bg(fb.mem, (int)fb.stride, fb.w, fb.h, fb.bpp,
				     nv_theme_state.bg);
			ioctl(fb.fd, FBIOBLANK, 0);
			return 0;
		}
		if (fb.mem && fb.mem != MAP_FAILED)
			munmap(fb.mem, fb.len);
	}
	close(fb.fd);
	fb.fd = -1;
	fb.mem = NULL;
	fb.len = 0;
	return -1;
}

/* ---------- input ---------- */
#define MAX_FD 8
static int in_fd[MAX_FD];
static int in_n;
static int ax_min[MAX_FD], ax_max[MAX_FD], ay_min[MAX_FD], ay_max[MAX_FD];
static int tcur_x, tcur_y, tactive;
static int cur_slot;

/* per-slot state for multi-finger recognition */
#define MAX_SLOTS 10
static int slot_x[MAX_SLOTS], slot_y[MAX_SLOTS], slot_on[MAX_SLOTS];
static int raw_x[MAX_SLOTS], raw_y[MAX_SLOTS];   /* panel coordinates */
static int multi_touch;   /* >1 finger seen: suppress taps */
/* Multi-finger taps: a finger that lands, stays put and lifts again (no
 * pinch, no three-finger swipe) is still a press of whatever is under it,
 * so two keys can be typed at once or two buttons held in a game. Each
 * candidate is queued and returned as an ordinary NV_EV_TAP. */
#define NV_TAP_Q 16
static int tap_q_x[NV_TAP_Q], tap_q_y[NV_TAP_Q];
static int tap_q_h, tap_q_t;
static int finger_moved[MAX_SLOTS];
static int finger_sx[MAX_SLOTS], finger_sy[MAX_SLOTS];
static long long finger_t0[MAX_SLOTS];
static int multi_blocked;   /* pinch / three-finger gesture owns the touch */
static int three_track;   /* 3-finger swipe being measured */
static int three_fired;
static int three_sx, three_sy;

/* two-finger pinch: absolute spread ratio since the gesture began */
static int pinch_on, pinch_d2, pinch_d0, pinch_last;

static int active_fingers(void)
{
	int n = 0;
	for (int i = 0; i < MAX_SLOTS; i++)
		if (slot_on[i])
			n++;
	return n;
}

static void tap_q_push(int x, int y)
{
	int n = (tap_q_t + 1) % NV_TAP_Q;
	if (n == tap_q_h)   /* full: drop the oldest pending tap */
		tap_q_h = (tap_q_h + 1) % NV_TAP_Q;
	tap_q_x[tap_q_t] = x;
	tap_q_y[tap_q_t] = y;
	tap_q_t = n;
}

static int tap_q_pop(int *x, int *y)
{
	if (tap_q_h == tap_q_t)
		return 0;
	*x = tap_q_x[tap_q_h];
	*y = tap_q_y[tap_q_h];
	tap_q_h = (tap_q_h + 1) % NV_TAP_Q;
	return 1;
}

/* Run once per event batch (after the SYN frame): capture where each new
 * finger landed, then flag it moved once it leaves that point by more than
 * the drag slop. Doing it at the frame boundary keeps the start point from
 * being taken between the X and Y updates, whose zero-initialised half
 * would make every finger look like it jumped. */
static void fingers_update(void)
{
	for (int i = 0; i < MAX_SLOTS; i++) {
		if (!slot_on[i] || finger_moved[i])
			continue;
		if (finger_sx[i] < 0) {
			finger_sx[i] = slot_x[i];
			finger_sy[i] = slot_y[i];
			continue;
		}
		int dx = slot_x[i] - finger_sx[i];
		int dy = slot_y[i] - finger_sy[i];
		if (dx * dx + dy * dy >= NV_DRAG_SLOP * NV_DRAG_SLOP)
			finger_moved[i] = 1;
	}
}

/* nova-gesture.c is optional in tools that do not link it; fallbacks keep
 * the built-in classifier below working. */
__attribute__((weak)) void ng_begin(int x, int y, long long t, int fingers)
{ (void)x; (void)y; (void)t; (void)fingers; }
__attribute__((weak)) void ng_move(int x, int y, long long t)
{ (void)x; (void)y; (void)t; }
__attribute__((weak)) int ng_end(int x, int y, long long t)
{ (void)x; (void)y; (void)t; return 0; }
__attribute__((weak)) int ng_zone(void) { return 0; }
__attribute__((weak)) int ng_peek(long long t) { (void)t; return 0; }
__attribute__((weak)) int ng_commit_distance(int zone) { (void)zone; return 0; }
__attribute__((weak)) int ng_hold_ms(void) { return 0; }
__attribute__((weak)) int ng_bottom_height(void) { return 0; }
__attribute__((weak)) int ng_top_height(void) { return 0; }
__attribute__((weak)) int ng_edge_width(void) { return 0; }
__attribute__((weak)) void ng_set_multitouch(int m) { (void)m; }
__attribute__((weak)) void ng_set_screen(int w, int h) { (void)w; (void)h; }

/* gesture state: start point captured on the first SYN of a touch, classified
 * on release so taps and drags never fire a navigation gesture by accident */
static int g_down;
static int g_sx, g_sy;
static long long g_cross;
static int g_kind;
static int g_nav_fired;   /* live Recent Apps already emitted for this touch */

/* long press -> drag state */
static int g_long;
static long long g_t0;
static int g_lastx, g_lasty;

/* Release velocity: the last few pointer samples give the finger speed at
 * the moment it lifts, used by kinetic scrolling and sheet settling. */
static long long now_ms(void);
static int g_vel_x, g_vel_y;
static struct { int x, y; long long t; } g_hist[8];
static int g_hist_n, g_hist_i;

static void vel_reset(void)
{
	g_hist_n = 0;
	g_hist_i = 0;
	g_vel_x = g_vel_y = 0;
}

static void vel_push(int x, int y)
{
	long long t = now_ms();
	int last = (g_hist_i + 7) % 8;
	if (g_hist_n > 0 && g_hist[last].x == x && g_hist[last].y == y)
		return;

	g_hist[g_hist_i].x = x;
	g_hist[g_hist_i].y = y;
	g_hist[g_hist_i].t = t;
	g_hist_i = (g_hist_i + 1) % 8;
	if (g_hist_n < 8) g_hist_n++;

	int newest = (g_hist_i + 7) % 8;
	int idx = newest, n = 0;
	while (n < g_hist_n - 1 && g_hist[newest].t - g_hist[idx].t < 120) {
		idx = (idx + 7) % 8;
		n++;
	}
	long long dt = g_hist[newest].t - g_hist[idx].t;
	if (dt > 0) {
		g_vel_x = (int)((long long)(g_hist[newest].x - g_hist[idx].x) * 1000 / dt);
		g_vel_y = (int)((long long)(g_hist[newest].y - g_hist[idx].y) * 1000 / dt);
	} else {
		g_vel_x = g_vel_y = 0;
	}
}

void nv_drag_origin(int *x, int *y)
{
	if (x) *x = g_sx;
	if (y) *y = g_sy;
}

void nv_drag_velocity(int *x, int *y)
{
	if (x) *x = g_vel_x;
	if (y) *y = g_vel_y;
}

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void read_abs_range(int fd, int code, int *mn, int *mx)
{
	struct input_absinfo ai;
	memset(&ai, 0, sizeof(ai));
	if (ioctl(fd, EVIOCGABS(code), &ai) == 0 && ai.maximum > ai.minimum) {
		*mn = ai.minimum;
		*mx = ai.maximum;
	} else {
		*mn = 0;
		*mx = 0;
	}
}

static void input_close(void)
{
	for (int i = 0; i < in_n; i++) {
		close(in_fd[i]);
		in_fd[i] = -1;
	}
	in_n = 0;
}

static void input_scan(void)
{
	input_close();
	for (int i = 0; i < 10 && in_n < MAX_FD; i++) {
		char path[64];
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		char name[128] = "";
		if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0) {
			close(fd); continue;
		}
		int k = in_n;
		read_abs_range(fd, ABS_MT_POSITION_X, &ax_min[k], &ax_max[k]);
		if (ax_max[k] <= ax_min[k])
			read_abs_range(fd, ABS_X, &ax_min[k], &ax_max[k]);
		read_abs_range(fd, ABS_MT_POSITION_Y, &ay_min[k], &ay_max[k]);
		if (ay_max[k] <= ay_min[k])
			read_abs_range(fd, ABS_Y, &ay_min[k], &ay_max[k]);
		in_fd[k] = fd;
		in_n++;
	}
}

/* The touch panel may report raw axes in its own range (typically
 * 0..1079/0..2339, sometimes 0..4095). Scale into physical panel pixels
 * before nv_touch_map() rotates it into the logical canvas. */
static int axis_scale(int v, int mn, int mx, int out_sz)
{
	if (mx <= mn || out_sz <= 1) return v;
	if (v < mn) v = mn;
	if (v > mx) v = mx;
	return (int)(((long long)(v - mn) * (out_sz - 1) +
		      (mx - mn) / 2) / (mx - mn));
}

static void panel_dims(int *pw, int *ph)
{
	int w = fb.pw > 0 ? fb.pw
		: ((fb.rot == 90 || fb.rot == 270) ? fb.h : fb.w);
	int h = fb.ph > 0 ? fb.ph
		: ((fb.rot == 90 || fb.rot == 270) ? fb.w : fb.h);
	if (w <= 0) w = 1080;
	if (h <= 0) h = 2340;
	*pw = w;
	*ph = h;
}

/* region where touches stream as drags (sliders) */
static int g_cap_x, g_cap_y, g_cap_w, g_cap_h;
static int g_capture, g_capture_long, g_capture_down;

void nv_capture_region(int x, int y, int w, int h)
{
	g_cap_x = x;
	g_cap_y = y;
	g_cap_w = w;
	g_cap_h = h;
}

void nv_capture_long_press(int on)
{
	g_capture_long = on ? 1 : 0;
}

void nv_capture_down_event(int on)
{
	g_capture_down = on ? 1 : 0;
}

static int in_capture(int x, int y)
{
	return g_cap_w > 0 && x >= g_cap_x && x < g_cap_x + g_cap_w &&
	       y >= g_cap_y && y < g_cap_y + g_cap_h;
}

static void input_reset_state(void)
{
	for (int i = 0; i < MAX_SLOTS; i++) {
		slot_x[i] = slot_y[i] = slot_on[i] = 0;
		raw_x[i] = raw_y[i] = 0;
	}
	for (int i = 0; i < MAX_FD; i++)
		ax_min[i] = ax_max[i] = ay_min[i] = ay_max[i] = 0;
	tcur_x = tcur_y = 0;
	tactive = 0;
	cur_slot = 0;
	multi_touch = three_track = three_fired = 0;
	three_sx = three_sy = 0;
	pinch_on = pinch_d2 = pinch_d0 = pinch_last = 0;
	g_down = 0;
	g_sx = g_sy = 0;
	g_cross = 0;
	g_kind = NV_GESTURE_NONE;
	g_nav_fired = 0;
	g_long = 0;
	g_t0 = 0;
	g_lastx = g_lasty = 0;
	g_cap_x = g_cap_y = g_cap_w = g_cap_h = 0;
	g_capture = 0;
	g_capture_long = 0;
	g_capture_down = 0;
	vel_reset();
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
	vel_reset();
	ng_begin(g_sx, g_sy, g_t0, 1);
}

/* Live gesture strips in logical display pixels. They come from NovaGesture
 * (which derives them from the rotated screen), not from fixed panel pixels,
 * so landscape/portrait rotation and the 1080x2340 -> 2340x1080 swap are
 * handled automatically. */
int nv_gesture_strip_height(void)
{
	int v = ng_bottom_height();
	return v > 0 ? v : 170;
}
int nv_back_strip_width(void)
{
	int v = ng_edge_width();
	return v > 0 ? v : 90;
}
int nv_status_strip_height(void)
{
	int v = ng_top_height();
	return v > 0 ? v : 150;
}
static int commit_threshold(int zone, int fallback)
{
	int v = ng_commit_distance(zone);
	return v > 0 ? v : fallback;
}
static int recent_hold_ms_value(void)
{
	int v = ng_hold_ms();
	return v > 0 ? v : NG_RECENT_HOLD_MS;
}

static int gesture_classify(int x, int y)
{
	if (!g_down)
		return NV_GESTURE_NONE;
	/* NovaGesture Core owns touches that start in its activation zones. */
	if (ng_zone() != 0) {
		switch (ng_end(x, y, now_ms())) {
		case NG_HOME: return NV_GESTURE_HOME;
		case NG_RECENTS: return NV_GESTURE_RECENTS;
		case NG_BACK: return NV_GESTURE_BACK;
		case NG_NOTIF: return NV_GESTURE_NOTIF;
		case NG_APP_SWITCH: return NV_GESTURE_APP_SWITCH;
		case NG_PREV_APP: return NV_GESTURE_APP_PREV;
		case NG_NEXT_APP: return NV_GESTURE_APP_NEXT;
		default: return NV_GESTURE_NONE;
		}
	}
	int w = fb.w > 0 ? fb.w : 1080;
	int h = fb.h > 0 ? fb.h : 2340;
	int dx = x - g_sx, dy = y - g_sy;
	int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
	const int edge = nv_back_strip_width();
	const int top = nv_status_strip_height();
	const int bot = nv_gesture_strip_height();
	const int cm_side = commit_threshold(NG_ZONE_LEFT, 220);
	const int cm_top = commit_threshold(NG_ZONE_TOP, 240);
	const int cm_bot = commit_threshold(NG_ZONE_BOTTOM, 260);

	if (g_sy < top && dy >= cm_top && ady > 2 * adx)
		return NV_GESTURE_NOTIF;
	if (g_sy >= h - bot && dy <= -cm_bot && ady > 2 * adx) {
		if (g_cross && now_ms() - g_cross >= recent_hold_ms_value())
			return NV_GESTURE_RECENTS;
		return NV_GESTURE_HOME;
	}
	if (g_sy > top && g_sy < h - bot) {
		if (g_sx < edge && dx >= cm_side && adx > 2 * ady)
			return NV_GESTURE_BACK;
		if (g_sx > w - edge && dx <= -cm_side && adx > 2 * ady)
			return NV_GESTURE_BACK;
		/* Middle-screen horizontal swipe: page change only when the app/
		 * carousel has not captured the region; never Back. */
		if (adx >= cm_side && adx > 2 * ady &&
		    g_sx >= edge && g_sx <= w - edge)
			return dx < 0 ? NV_GESTURE_PAGE_NEXT : NV_GESTURE_PAGE_PREV;
		/* Middle-screen vertical swipe: content scroll, not a system
		 * navigation action; delivered to the app/scroll handler. */
		if (ady >= cm_side && ady > 2 * adx)
			return dy < 0 ? NV_GESTURE_SCROLL_UP : NV_GESTURE_SCROLL_DOWN;
	}
	return NV_GESTURE_NONE;
}

int nv_gesture_kind(void)
{
	return g_kind;
}

static int finish_touch(void)
{
	if (g_hist_n > 0) {
		int newest = (g_hist_i + 7) % 8;
		if (now_ms() - g_hist[newest].t > 100)
			g_vel_x = g_vel_y = 0;
	}
	if (g_nav_fired) {     /* live Recent Apps already delivered on hold */
		g_nav_fired = 0;
		g_capture = 0;
		g_long = 0;
		g_down = 0;
		tactive = 0;
		return 0;
	}
	if (multi_touch) {     /* multi-finger contact never presses anything */
		/* If a drag was already streaming (slider/sheet/scroll), release
		 * it cleanly instead of leaving the app stuck mid-drag. */
		int was_drag = g_capture || g_long;
		multi_touch = 0;
		three_track = 0;
		three_fired = 0;
		g_down = 0;
		g_long = 0;
		g_capture = 0;
		tactive = 0;
		ng_set_multitouch(1);
		return was_drag ? NV_EV_DROP : 0;
	}
	if (g_capture) {       /* scroll/slider: drags stream, still tap if still */
		int dx = tcur_x - g_sx, dy = tcur_y - g_sy;
		int moved = dx * dx + dy * dy >= NV_DRAG_SLOP * NV_DRAG_SLOP;
		int was_long = g_long;
		g_capture = 0;
		g_long = 0;
		g_down = 0;
		tactive = 0;
		return (moved || was_long) ? NV_EV_DROP : NV_EV_TAP;
	}
	if (g_long) {          /* end of a drag: report the drop, not a tap */
		g_long = 0;
		g_down = 0;
		tactive = 0;
		return NV_EV_DROP;
	}
	int kind = gesture_classify(tcur_x, tcur_y);
	int dx = tcur_x - g_sx, dy = tcur_y - g_sy;
	int moved = dx * dx + dy * dy >= NV_DRAG_SLOP * NV_DRAG_SLOP;
	g_down = 0;
	tactive = 0;
	if (kind != NV_GESTURE_NONE) {
		g_kind = kind;
		return NV_EV_GESTURE;
	}
	/* A finger that moved past the slop without completing a navigation
	 * gesture (e.g. a short failed top-edge pull) is not a tap. */
	if (moved)
		return 0;
	return NV_EV_TAP;
}

static int nv_poll_raw(int *cx, int *cy)
{
	int got = 0;
	int pw = 1080, ph = 2340;
	if (tap_q_pop(cx, cy))
		return NV_EV_TAP;
	panel_dims(&pw, &ph);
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
						int was = slot_on[cur_slot];
						int sx = slot_x[cur_slot];
						int sy = slot_y[cur_slot];
						slot_on[cur_slot] = 0;
						/* A stationary finger of a multi-finger
						 * contact still taps its own point. */
						if (was && multi_touch && !multi_blocked &&
						    !finger_moved[cur_slot] &&
						    now_ms() - finger_t0[cur_slot] < NV_LONG_MS)
							tap_q_push(sx, sy);
						/* Only end the touch once every finger
						 * is up; a secondary finger lifting must
						 * not abort an ongoing gesture. */
						if (tactive && active_fingers() == 0) {
							*cx = tcur_x; *cy = tcur_y;
							got = finish_touch();
						}
					} else {
						if (!slot_on[cur_slot]) {
							finger_moved[cur_slot] = 0;
							finger_sx[cur_slot] = -1;
							finger_sy[cur_slot] = -1;
							finger_t0[cur_slot] = now_ms();
						}
						slot_on[cur_slot] = 1;
						tactive = 1;
					}
				} else if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
					raw_x[cur_slot] = axis_scale(ev.value,
						ax_min[i], ax_max[i], pw);
					slot_x[cur_slot] = raw_x[cur_slot];
					slot_y[cur_slot] = raw_y[cur_slot];
					nv_touch_map(&slot_x[cur_slot], &slot_y[cur_slot]);
					tcur_x = slot_x[cur_slot];
					tcur_y = slot_y[cur_slot];
					if (ev.code == ABS_X) tactive = 1;
					if (g_down)
						ng_move(tcur_x, tcur_y, now_ms());
				} else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
					raw_y[cur_slot] = axis_scale(ev.value,
						ay_min[i], ay_max[i], ph);
					slot_x[cur_slot] = raw_x[cur_slot];
					slot_y[cur_slot] = raw_y[cur_slot];
					nv_touch_map(&slot_x[cur_slot], &slot_y[cur_slot]);
					tcur_x = slot_x[cur_slot];
					tcur_y = slot_y[cur_slot];
					/* remember when the bottom-edge upward swipe
					 * becomes a home gesture; a later hold turns it
					 * into recents (fallback path only; NovaGesture
					 * tracks the same crossing internally) */
					if (g_down && !g_cross &&
					    ng_zone() == 0) {
						int h = fb.h > 0 ? fb.h : 2340;
						int cm = commit_threshold(NG_ZONE_BOTTOM, 260);
						if (g_sy >= h - nv_gesture_strip_height() &&
						    tcur_y <= g_sy - cm)
							g_cross = now_ms();
					}
					if (g_down)
						ng_move(tcur_x, tcur_y, now_ms());
				}
			} else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
				if (tactive && !g_down && active_fingers() < 2 &&
				    !multi_touch) {
					gesture_begin();
					if (g_capture && g_capture_down) {
						*cx = g_sx;
						*cy = g_sy;
						got = NV_EV_DOWN;
					}
				}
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
				} else if (ev.value == 1 || ev.value == 0) {
					*cx = ev.code;
					got = ev.value == 1 ? NV_EV_KEY : NV_EV_KEYUP;
				}
			}
		}
	}
	/* Three fingers swiping are a screenshot gesture (any direction, so it
	 * works whatever way the user flicks).  Any multi-finger contact also
	 * suppresses taps: a second fingertip landing mid-press must not
	 * activate the control under the first one. */
	fingers_update();
	if (tactive) vel_push(tcur_x, tcur_y);
	int nf = active_fingers();
	if (nf == 0) {
		multi_touch = 0;
		multi_blocked = 0;
		three_track = 0;
		three_fired = 0;
	} else if (nf >= 2) {
		multi_touch = 1;
	}
	if (!got && nf >= 3) {
		multi_blocked = 1;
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

	/* Exactly two fingers is a pinch.  nv_poll returns a single event per
	 * call, so intermediate motion would be lost; instead report the
	 * absolute spread ratio against the start of the gesture and let the
	 * app scale its start zoom. */
	if (nf == 2) {
		int a = -1, b = -1;
		for (int i = 0; i < MAX_SLOTS; i++)
			if (slot_on[i]) {
				if (a < 0) a = i;
				else b = i;
			}
		int dx = slot_x[a] - slot_x[b];
		int dy = slot_y[a] - slot_y[b];
		pinch_d2 = dx * dx + dy * dy;
		if (!pinch_on) {
			pinch_on = 1;
			pinch_d0 = pinch_d2;
			pinch_last = pinch_d2;
		}
		/* Two fingers that stay put are two presses (fast typing, game
		 * buttons); only a finger that actually moves turns the contact
		 * into a pinch and takes the taps away. */
		if (finger_moved[a] || finger_moved[b])
			multi_blocked = 1;
		if (!got && pinch_d2 != pinch_last) {
			pinch_last = pinch_d2;
			*cx = (slot_x[a] + slot_x[b]) / 2;
			*cy = (slot_y[a] + slot_y[b]) / 2;
			got = NV_EV_PINCH;
		}
	} else {
		pinch_on = 0;
	}

	/* Bottom-edge live Recents: once the finger crosses the commit
	 * distance and rests for recent_hold_ms (350 ms) without movement,
	 * notify the caller immediately instead of waiting for release. */
	if (!got && g_down && !g_capture && !pinch_on && !multi_touch &&
	    active_fingers() <= 1 && !g_nav_fired &&
	    ng_zone() == NG_ZONE_BOTTOM) {
		if (ng_peek(now_ms()) == NG_RECENTS) {
			g_nav_fired = 1;
			g_kind = NV_GESTURE_RECENTS;
			*cx = tcur_x;
			*cy = tcur_y;
			return NV_EV_GESTURE;
		}
	}
	/* a held finger becomes a drag; evaluated even without new events.
	 * Two-finger contact is a pinch, never a long press or drag. */
	if (!got && g_down && g_capture && !pinch_on && !multi_touch &&
	    active_fingers() <= 1) {
		/* slider/sheet: stream every move; Control Center opts into
		 * a long-press before movement so tiles can enter edit mode. */
		if (!g_long && g_capture_long) {
			long long now = now_ms();
			int adx = tcur_x - g_sx, ady = tcur_y - g_sy;
			if (adx < 0) adx = -adx;
			if (ady < 0) ady = -ady;
			int lp = nv_read_int("/opt/state/long_press_ms", NV_LONG_MS);
			if (now - g_t0 >= lp && adx < NV_DRAG_SLOP &&
			    ady < NV_DRAG_SLOP) {
				g_long = 1;
				g_lastx = tcur_x;
				g_lasty = tcur_y;
				*cx = tcur_x;
				*cy = tcur_y;
				return NV_EV_LONG;
			}
		}
		if (tcur_x != g_lastx || tcur_y != g_lasty) {
			g_lastx = tcur_x;
			g_lasty = tcur_y;
			*cx = tcur_x;
			*cy = tcur_y;
			got = NV_EV_DRAG;
		}
		return got;
	}
	if (!got && g_down && !pinch_on && !multi_touch &&
	    active_fingers() <= 1) {
		long long now = now_ms();
		int adx = tcur_x - g_sx, ady = tcur_y - g_sy;
		if (adx < 0) adx = -adx;
		if (ady < 0) ady = -ady;
		if (!g_long) {
			int lp = nv_read_int("/opt/state/long_press_ms", NV_LONG_MS);
			if (now - g_t0 >= lp && adx < NV_DRAG_SLOP &&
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
	if (!got && tap_q_pop(cx, cy))
		return NV_EV_TAP;
	return got;
}

/* Live finger table for multi-touch consumers (games, canvases, keyboards):
 * fills ids/xs/ys with the fingers currently on the panel and returns the
 * count. Slot ids are stable for the duration of one contact. */
int nv_touch_snapshot(int *ids, int *xs, int *ys, int max)
{
	int n = 0;
	for (int i = 0; i < MAX_SLOTS && n < max; i++) {
		if (!slot_on[i])
			continue;
		if (ids) ids[n] = i;
		if (xs) xs[n] = slot_x[i];
		if (ys) ys[n] = slot_y[i];
		n++;
	}
	return n;
}

/* squared distance between the two fingers at the last pinch report */
int nv_pinch_dist2(void) { return pinch_d2; }
/* squared distance when the current two-finger contact began */
int nv_pinch_base_dist2(void) { return pinch_d0; }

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

void nv_splash_draw(const char *title, const char *subtitle,
                    unsigned icon_cp, int percent)
{
	if (!ui_live || !fb.mem || fb.w <= 0 || fb.h <= 0 || fb.bpp <= 0)
		return;
	int w = fb.w, h = fb.h;
	int u = (w < h ? w : h) / 360;
	if (u < 1) u = 1;
	nv_fill(0, 0, w, h, NV_BG);

	int tile = 92 * u;
	int tile_x = (w - tile) / 2;
	int tile_y = h * 38 / 100;
	nv_rrect(tile_x, tile_y, tile, tile, 26 * u, NV_ACCENT_SOFT);
	if (icon_cp) {
		nv_icon(w / 2, tile_y + tile / 2, 50 * u, NV_ACCENT, icon_cp);
	} else {
		int gs = 7;
		int gw = nv_textw(gs, "N");
		nv_text((w - gw) / 2, tile_y + (tile - 16 * gs) / 2,
			gs, NV_ACCENT, "N");
	}

	int y = tile_y + tile + 26 * u;
	if (title && title[0]) {
		int s = 5;
		if (nv_textw(s, title) > w - 56 * u) s = 4;
		if (nv_textw(s, title) > w - 40 * u) s = 3;
		int tw = nv_textw(s, title);
		nv_text((w - tw) / 2, y, s, NV_TEXT, title);
		y += 16 * s + 10 * u;
	}
	if (subtitle && subtitle[0]) {
		int s = 2;
		if (nv_textw(s, subtitle) > w - 48 * u) s = 1;
		int sw = nv_textw(s, subtitle);
		nv_text((w - sw) / 2, y, s, NV_DIM, subtitle);
		y += 16 * s + 28 * u;
	} else {
		y += 28 * u;
	}

	int bw = 216 * u;
	if (bw > w - 64 * u) bw = w - 64 * u;
	if (bw < 48) bw = 48;
	int bh = 4 * u;
	if (bh < 2) bh = 2;
	int bx = (w - bw) / 2;
	nv_rrect(bx, y, bw, bh, bh / 2, NV_PANEL2);
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
	if (percent > 0) {
		int fw = bw * percent / 100;
		if (fw < bh) fw = bh;
		if (fw > bw) fw = bw;
		nv_rrect(bx, y, fw, bh, bh / 2, NV_ACCENT);
	}
	nv_present();
}

int nv_ui_init(void)
{
	if (ui_live)
		nv_ui_release();
	nv_theme_init();
	memset(&fb, 0, sizeof(fb));
	fb.fd = -1;
	use_drm = 0;
	g_rot = rot_norm(nv_read_int(ROT_FILE, 0));
	if (fbdev_init() < 0 && drm_init() < 0) {
		memset(&fb, 0, sizeof(fb));
		fb.fd = -1;
		use_drm = 0;
		return -1;
	}
	ui_live = 1;
	/* Rotation update path: fb.w/fb.h are the rotated logical canvas; all
	 * gesture zones/axes are recalculated from these values and touch
	 * samples are mapped through nv_touch_map(fb.rot). */
	ng_set_screen(fb.w, fb.h);
	input_scan();
	return 0;
}

void nv_ui_release(void)
{
	if (fb.drm && fb.fd >= 0) {
		drm_free_bufs(fb.fd);
		ioctl(fb.fd, DRM_IOCTL_DROP_MASTER, 0);
	} else if (fb.mem && fb.mem != MAP_FAILED) {
		munmap(fb.mem, fb.len);
	}
	if (fb.fd >= 0)
		close(fb.fd);
	input_close();
	input_reset_state();
	memset(&fb, 0, sizeof(fb));
	fb.fd = -1;
	use_drm = 0;
	ui_live = 0;
}

static void rot_write(int deg)
{
	mkdir("/opt/state", 0755);
	FILE *f = fopen(ROT_FILE, "w");
	if (f) {
		fprintf(f, "%d\n", deg);
		fclose(f);
	}
}

void nv_set_rotation(int deg)
{
	deg = rot_norm(deg);
	int old = g_rot;
	rot_write(deg);
	if (deg == g_rot && fb.fd >= 0)
		return;
	g_rot = deg;
	if (fb.fd < 0)
		return;
	nv_ui_release();
	int ok = -1;
	for (int i = 0; i < 4 && ok < 0; i++) {
		ok = nv_ui_init();
		if (ok < 0)
			usleep(50000);
	}
	if (ok < 0) {
		fprintf(stderr, "drm: rotation %d failed, reverting to %d\n",
			deg, old);
		rot_write(old);
		g_rot = old;
		for (int i = 0; i < 4; i++) {
			if (nv_ui_init() == 0)
				break;
			usleep(50000);
		}
	}
	if (ui_live)
		nv_drain_input();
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

/* ---------------- system volume overlay ----------------
 * One shared central volume state (nova-volume.c) backs every controller:
 * physical/headset keys via nv_poll(), Control Center slider, HUD bars,
 * media apps, Browser and the QEAF host. Four streams: Media, Ring/
 * Notification, Alarm, Call. nv_present() paints this HUD last; nv_poll()
 * consumes volume keys and HUD taps/drags. Collapsed is the slim pill
 * (speaker cap, stream fill with glyph, "..." expand affordance, round
 * mute button). Tapping the pill expands the four-stream panel with mute
 * and do-not-disturb buttons.
 *
 * The HUD only holds ephemeral UI state (visibility/hold/drag). Levels,
 * mute, DND, selected stream and event seq live in /opt/state/volume_state;
 * /usr/bin/volume-set pushes the selected state to the mixer. */

enum {
	VS_MEDIA = NV_VOL_STREAM_MEDIA,
	VS_RING  = NV_VOL_STREAM_RING,
	VS_ALARM = NV_VOL_STREAM_ALARM,
	VS_CALL  = NV_VOL_STREAM_CALL,
	VS_N     = NV_VOL_STREAM_COUNT
};

static long long vol_until;
static int vol_hold;
static int vol_hold_stream = VS_MEDIA;
static long long vol_next;
static int vol_expanded;
static int vol_changed;
static int vol_dragging;
static int vol_override = -1;
static unsigned long vol_seen_seq;
static int vol_seq_init;

static int vol_unit(void)
{
	int s = fb.w < fb.h ? fb.w : fb.h;
	int u = s / 360;
	return u < 1 ? 1 : u;
}

int nv_volume_level(void) { return nv_vol_get_level(VS_MEDIA); }
int nv_volume_ring_level(void) { return nv_vol_get_level(VS_RING); }
int nv_volume_call_level(void) { return nv_vol_get_level(VS_CALL); }
int nv_volume_alarm_level(void) { return nv_vol_get_level(VS_ALARM); }
int nv_volume_stream_level(int stream) { return nv_vol_get_level(stream); }
int nv_volume_muted(void) { return nv_vol_is_muted(); }
int nv_volume_dnd(void) { return nv_vol_is_dnd(); }
int nv_volume_selected_stream(void) { return nv_vol_selected(); }
int nv_volume_route_stream(void) { return nv_vol_route_stream(); }
int nv_volume_stream_active(int stream) { return nv_vol_stream_active(stream); }

/* Persist one stream level through the central state. Hardware apply is
 * deferred during hold repeats / slider drags and run on release. */
static int vol_set_stream(int s, int v, int apply)
{
	int lvl = nv_vol_set_level(s, v, apply);
	vol_until = now_ms() + (vol_expanded ? 4000 : 1600);
	vol_changed = 1;
	return lvl;
}

static int vol_move_stream(int s, int delta, int apply)
{
	int lvl = nv_vol_adjust(s, delta, apply);
	vol_until = now_ms() + (vol_expanded ? 4000 : 1600);
	vol_changed = 1;
	return lvl;
}

int nv_volume_set_stream_ex(int stream, int level, int flags)
{
	int lvl = nv_vol_set_level(stream, level,
				   (flags & NV_VOL_SET_APPLY) ? 1 : 0);
	if ((flags & NV_VOL_SET_SHOW_HUD) && !(flags & NV_VOL_SET_QUIET)) {
		vol_until = now_ms() + (vol_expanded ? 4000 : 1600);
		vol_changed = 1;
	}
	return lvl;
}

int nv_volume_set_stream(int stream, int level)
{
	return nv_volume_set_stream_ex(stream, level,
				       NV_VOL_SET_APPLY | NV_VOL_SET_SHOW_HUD);
}

int nv_volume_select_stream(int stream)
{
	int r = nv_vol_select(stream);
	vol_changed = 1;
	return r;
}

void nv_volume_set_override(int stream)
{
	vol_override = stream < 0 ? -1 : nv_vol_clamp_stream(stream);
}

void nv_volume_set_active(int stream, int active)
{
	if (active)
		nv_vol_active_acquire(stream);
	else
		nv_vol_active_release(stream);
	/* Apply the active routing (call > alarm > ring > media) so a
	 * stream ending restores the previous path's hardware level. */
	nv_vol_apply_all();
}

int nv_volume_step(int delta)
{
	return vol_move_stream(nv_vol_selected(), delta, 1);
}

void nv_volume_key(int code, int down)
{
	if (code != 114 && code != 115)
		return;
	if (down) {
		int s = vol_expanded ? nv_vol_selected()
		      : vol_override >= 0 ? vol_override
		      : nv_vol_route_stream();
		vol_hold_stream = s;
		vol_move_stream(s, code == 115 ? 10 : -10, 1);
		vol_hold = code;
		vol_next = now_ms() + 400;
	} else {
		if (vol_hold) {
			/* Only the held stream changed during repeats: push that one
			 * control instead of re-applying all streams on release. */
			int s = vol_hold_stream;
			if (s != VS_CALL || nv_vol_call_active())
				(void)nv_vol_apply(s, nv_vol_get_level(s));
		}
		vol_hold = 0;
	}
}

int nv_volume_tick(void)
{
	int changed = 0;
	struct nv_vol_state st;
	nv_vol_state_load(&st);
	if (!vol_seq_init) {
		vol_seen_seq = st.seq;
		vol_seq_init = 1;
	} else if (st.seq != vol_seen_seq) {
		vol_seen_seq = st.seq;
		changed = 1;
	}
	if (vol_hold && now_ms() >= vol_next) {
		vol_move_stream(vol_hold_stream, vol_hold == 115 ? 10 : -10, 0);
		vol_next = now_ms() + 80;
		return 1;
	}
	if (vol_expanded && now_ms() > vol_until) {
		vol_expanded = 0;
		vol_changed = 1;
	}
	if (vol_changed) {
		vol_changed = 0;
		return 1;
	}
	return changed;
}

int nv_volume_holding(void) { return vol_hold != 0; }

int nv_volume_active(void)
{
	return now_ms() <= vol_until;
}

/* Mute silences media, ring and call together (alarm stays audible) and
 * keeps the previous levels to restore on unmute. */
static void vol_toggle_mute(void)
{
	if (!nv_vol_is_muted())
		nv_vol_set_muted(1, 1);
	else
		nv_vol_set_muted(0, 1);
	vol_changed = 1;
	vol_until = now_ms() + (vol_expanded ? 4000 : 1600);
}

/* Do-not-disturb silences Ring/Notification (and restores it after); the
 * flag itself is the state the rest of the OS can read. */
static void vol_toggle_dnd(void)
{
	if (!nv_vol_is_dnd())
		nv_vol_set_dnd(1, 1);
	else
		nv_vol_set_dnd(0, 1);
	vol_changed = 1;
	vol_until = now_ms() + 4000;
}

/* ---------- HUD geometry (shared by drawing and hit-testing) ---------- */
typedef struct { int x, y, w, h; } volrect_t;

static int vol_in(const volrect_t *r, int x, int y)
{
	return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static void vol_pill_geo(volrect_t *pill, volrect_t *mute)
{
	int u = vol_unit();
	int pw = 64 * u, ph = 244 * u;
	int x = fb.w - pw - 10 * u;
	int total = ph + 12 * u + 48 * u;
	int y = (fb.h - total) / 2;
	if (y < 0) y = 0;
	pill->x = x; pill->y = y; pill->w = pw; pill->h = ph;
	mute->x = x + (pw - 48 * u) / 2;
	mute->y = y + ph + 12 * u;
	mute->w = 48 * u; mute->h = 48 * u;
}

static void vol_panel_geo(volrect_t *card, volrect_t bars[VS_N], volrect_t *btns)
{
	int u = vol_unit();
	int cw = 328 * u, chh = 224 * u;
	int x = fb.w - cw - 12 * u;
	int y = (fb.h - chh - 64 * u) / 2;
	if (y < 0) y = 0;
	card->x = x; card->y = y; card->w = cw; card->h = chh;
	int inner = cw - 32 * u;
	int gap = 10 * u;
	int slot = (inner - (VS_N - 1) * gap) / VS_N;
	for (int i = 0; i < VS_N; i++) {
		bars[i].w = 32 * u;
		bars[i].h = 132 * u;
		bars[i].x = x + 16 * u + i * (slot + gap) + (slot - bars[i].w) / 2;
		bars[i].y = y + 42 * u;
	}
	btns->x = x; btns->y = y + chh + 12 * u; btns->w = cw; btns->h = 52 * u;
}

static int vol_level_at(const volrect_t *t, int y)
{
	int v = (t->y + t->h - y) * 100 / t->h;
	return v < 0 ? 0 : v > 100 ? 100 : v;
}

static int vol_hit_stream(int x, int y)
{
	volrect_t card, bars[VS_N], btns;
	int u = vol_unit();
	vol_panel_geo(&card, bars, &btns);
	for (int s = 0; s < VS_N; s++) {
		volrect_t t = bars[s];
		t.x -= 8 * u; t.w += 16 * u;
		t.y -= 6 * u; t.h += 12 * u;
		if (vol_in(&t, x, y))
			return s;
	}
	return -1;
}

/* Returns 1 when the tap was consumed by the volume HUD. */
int nv_volume_tap(int x, int y)
{
	if (!nv_volume_active())
		return 0;
	if (vol_expanded) {
		volrect_t card, bars[VS_N], btns;
		vol_panel_geo(&card, bars, &btns);
		int s = vol_hit_stream(x, y);
		if (s >= 0) {
			vol_dragging = 1;
			vol_set_stream(s, vol_level_at(&bars[s], y), 1);
			return 1;
		}
		if (vol_in(&btns, x, y)) {
			if (x < btns.x + btns.w / 2)
				vol_toggle_mute();
			else
				vol_toggle_dnd();
			return 1;
		}
		if (vol_in(&card, x, y)) {
			vol_until = now_ms() + 4000;
			return 1;
		}
		vol_expanded = 0;
		vol_until = now_ms() + 1600;
		vol_changed = 1;
		return 1;
	}
	{
		volrect_t pill, mute;
		vol_pill_geo(&pill, &mute);
		if (vol_in(&mute, x, y)) {
			vol_toggle_mute();
			return 1;
		}
		if (vol_in(&pill, x, y)) {
			vol_expanded = 1;
			vol_until = now_ms() + 4000;
			vol_changed = 1;
			return 1;
		}
	}
	return 0;
}

/* Slider drags in the expanded panel: persist now, apply on drop. */
int nv_volume_drag(int x, int y)
{
	if (!vol_expanded)
		return 0;
	volrect_t card, bars[VS_N], btns;
	vol_panel_geo(&card, bars, &btns);
	int s = vol_hit_stream(x, y);
	if (s >= 0) {
		vol_dragging = 1;
		vol_set_stream(s, vol_level_at(&bars[s], y), 0);
		return 1;
	}
	return vol_dragging ? 1 : 0;
}

void nv_volume_drop(void)
{
	if (vol_dragging) {
		nv_vol_apply_all();
		vol_dragging = 0;
	}
}

/* Open the expanded panel programmatically (debug/QA entry point; the
 * power/volume keys and pill taps reach the same state). */
void nv_volume_expand(void)
{
	vol_expanded = 1;
	vol_until = now_ms() + 4000;
	vol_changed = 1;
}

/* ---------- HUD icons: Google Material Icons (fonts.google.com/icons) ----------
 * Codepoints verified against tools/ui-kit/fonts/MaterialIcons-Regular.ttf
 * (the same MaterialIcons.ttf shipped at /usr/share/fonts on the device):
 *   music_note E405, notifications E7F4, alarm E855, phone_in_talk E61D,
 *   volume_off E04F, tune E429, graphic_eq E1B8,
 *   do_not_disturb_on E644. */
#define VOL_IC_MEDIA   0xE405u
#define VOL_IC_RING    0xE7F4u
#define VOL_IC_ALARM   0xE855u
#define VOL_IC_CALL    0xE61Du
#define VOL_IC_MUTE    0xE04Fu
#define VOL_IC_TUNE    0xE429u
#define VOL_IC_EQ      0xE1B8u
#define VOL_IC_DND     0xE644u

static unsigned vol_stream_icon(int stream)
{
	switch (stream) {
	case VS_RING: return VOL_IC_RING;
	case VS_ALARM: return VOL_IC_ALARM;
	case VS_CALL: return VOL_IC_CALL;
	default: return VOL_IC_MEDIA;
	}
}

static const char *vol_stream_label(int stream)
{
	switch (stream) {
	case VS_RING: return "Chuông";
	case VS_ALARM: return "Báo thức";
	case VS_CALL: return "Gọi";
	default: return "Nhạc";
	}
}

/* ---------- HUD painting ---------- */
/* Collapsed: floating vertical Volume Slider Popup. Material stream icon
 * badge at the top, vertical track + thumb, live percent, tune (expand)
 * icon at the bottom, and a round mute button below. */
static void vol_draw_collapsed(int u)
{
	volrect_t pill, mute;
	vol_pill_geo(&pill, &mute);
	int cx = pill.x + pill.w / 2;
	int s = nv_vol_selected();
	int lvl = nv_vol_get_level(s);
	int muted = nv_volume_muted();

	nv_rrect(pill.x, pill.y, pill.w, pill.h, pill.w / 2, NV_PANEL);
	nv_rrect_outline(pill.x, pill.y, pill.w, pill.h, pill.w / 2, 1, NV_BORDER);

	/* Stream badge (Material Icons font). */
	int br = 21 * u;
	int by = pill.y + 34 * u;
	nv_rrect(cx - br, by - br, 2 * br, 2 * br, br,
		 muted ? NV_PANEL2 : NV_ACCENT);
	if (muted)
		nv_rrect_outline(cx - br, by - br, 2 * br, 2 * br, br, 1,
				 NV_BORDER);
	nv_icon(cx, by, 24 * u, muted ? NV_DIM : NV_ON_ACCENT,
		vol_stream_icon(s));

	/* Vertical slider track, fill and thumb. */
	int tw = 22 * u;
	int ty0 = pill.y + 72 * u;
	int ty1 = pill.y + pill.h - 72 * u;
	nv_rrect(cx - tw / 2, ty0, tw, ty1 - ty0, tw / 2, NV_PANEL2);
	int fh = (ty1 - ty0) * lvl / 100;
	if (fh > 0)
		nv_rrect(cx - tw / 2, ty1 - fh, tw, fh, tw / 2, NV_ACCENT);
	int ky = ty1 - fh;
	if (ky < ty0) ky = ty0;
	if (ky > ty1) ky = ty1;
	int kr = 10 * u;
	nv_rrect(cx - kr, ky - kr, 2 * kr, 2 * kr, kr, NV_TEXT);
	int dr = 4 * u;
	nv_rrect(cx - dr, ky - dr, 2 * dr, 2 * dr, dr,
		 muted ? NV_DIM : NV_ACCENT);

	/* Live percentage (Roboto), adaptive on tiny panels. */
	char pct[8];
	snprintf(pct, sizeof(pct), "%d%%", lvl);
	int psz = u >= 2 ? 2 : 1;
	int ptw = nv_textw(psz, pct);
	nv_text(cx - ptw / 2, ty1 + 10 * u, psz,
		muted ? NV_DIM : NV_TEXT, pct);

	/* Material `tune` icon: tap the pill to open the four-stream dialog. */
	nv_icon(cx, pill.y + pill.h - 24 * u, 16 * u, NV_DIM, VOL_IC_TUNE);

	/* Round mute button below (Material `volume_off`). */
	int mcx = mute.x + mute.w / 2, mcy = mute.y + mute.h / 2, mr = mute.w / 2;
	nv_rrect(mcx - mr, mcy - mr, 2 * mr, 2 * mr, mr,
		 muted ? NV_ACCENT : NV_PANEL);
	if (!muted)
		nv_rrect_outline(mcx - mr, mcy - mr, 2 * mr, 2 * mr, mr, 1,
				 NV_BORDER);
	nv_icon(mcx, mcy, 20 * u, muted ? NV_ON_ACCENT : NV_TEXT, VOL_IC_MUTE);
}

/* Expanded: Volume Dialog with Material icon header, four independent
 * stream sliders (icons from Material Icons font in round badges), and
 * mute / do-not-disturb pill buttons with Material icons. */
static void vol_draw_expanded(int u)
{
	volrect_t card, bars[VS_N], btns;
	vol_panel_geo(&card, bars, &btns);
	int selected = nv_vol_selected();
	int muted = nv_volume_muted(), dnd = nv_volume_dnd();

	nv_rrect(card.x, card.y, card.w, card.h, 28 * u, NV_PANEL);
	nv_rrect_outline(card.x, card.y, card.w, card.h, 28 * u, 1, NV_BORDER);

	/* Header: graphic_eq icon + title + selected stream/percent. */
	int hs = u >= 2 ? 3 : 2;
	nv_icon(card.x + 24 * u, card.y + (u >= 2 ? 22 * u : 20 * u),
		u >= 2 ? 22 * u : 18 * u, NV_ACCENT, VOL_IC_EQ);
	nv_text(card.x + 40 * u, card.y + (u >= 2 ? 10 * u : 13 * u),
		hs, NV_TEXT, "Âm lượng");
	if (u >= 2) {
		char rt[96];
		snprintf(rt, sizeof(rt), "%s  %d%%", vol_stream_label(selected),
			 nv_vol_get_level(selected));
		int rw = nv_textw(2, rt);
		nv_text(card.x + card.w - 18 * u - rw, card.y + 15 * u, 2,
			NV_DIM, rt);
	}

	for (int s = 0; s < VS_N; s++) {
		volrect_t *t = &bars[s];
		int lvl = nv_vol_get_level(s);
		nv_rrect(t->x, t->y, t->w, t->h, t->w / 2, NV_PANEL2);
		int fh = t->h * lvl / 100;
		if (fh > 4 * u)
			nv_rrect(t->x, t->y + t->h - fh, t->w, fh, t->w / 2,
				 NV_ACCENT);
		if (s == selected)
			nv_rrect_outline(t->x - 3 * u, t->y - 3 * u, t->w + 6 * u,
					 t->h + 6 * u, t->w / 2 + 3 * u, 2,
					 NV_ACCENT);
		int cx = t->x + t->w / 2;
		int ir = 13 * u;
		int iy = t->y + t->h - 24 * u;
		nv_rrect(cx - ir, iy - ir, 2 * ir, 2 * ir, ir,
			 s == selected ? NV_PANEL : NV_PANEL2);
		nv_icon(cx, iy, 18 * u,
			s == selected ? NV_ACCENT : NV_DIM,
			vol_stream_icon(s));
		const char *lab = vol_stream_label(s);
		int lsz = nv_textw(2, lab) > t->w + 24 * u ? 1 : 2;
		int lw = nv_textw(lsz, lab);
		nv_text(cx - lw / 2, t->y + t->h + 8 * u, lsz,
			s == selected ? NV_TEXT : NV_DIM, lab);
	}

	nv_rrect(btns.x, btns.y, btns.w, btns.h, btns.h / 2, NV_PANEL);
	nv_rrect_outline(btns.x, btns.y, btns.w, btns.h, btns.h / 2, 1,
			 NV_BORDER);
	int midx = btns.x + btns.w / 2;
	nv_fill(midx, btns.y + 10 * u, 1, btns.h - 20 * u, NV_DIVIDER);
	if (muted)
		nv_rrect(btns.x + 4 * u, btns.y + 4 * u, btns.w / 2 - 8 * u,
			 btns.h - 8 * u, btns.h / 2 - 4 * u, NV_ACCENT_SOFT);
	if (dnd)
		nv_rrect(midx + 4 * u, btns.y + 4 * u, btns.w / 2 - 8 * u,
			 btns.h - 8 * u, btns.h / 2 - 4 * u, NV_ACCENT_SOFT);

	int ty = btns.y + (btns.h - 32) / 2;
	int iw = 18 * u, gap = 6 * u;
	{
		const char *lab = "Im lặng";
		int lw = nv_textw(2, lab);
		int cx = btns.x + btns.w / 4;
		int x0 = cx - (iw + gap + lw) / 2;
		uint32_t tc = muted ? NV_ACCENT : NV_TEXT;
		nv_icon(x0 + iw / 2, btns.y + btns.h / 2, iw, tc, VOL_IC_MUTE);
		nv_text(x0 + iw + gap, ty, 2, tc, lab);
	}
	{
		const char *lab = "Không làm phiền";
		int lw = nv_textw(2, lab);
		int cx = midx + btns.w / 4;
		int x0 = cx - (iw + gap + lw) / 2;
		uint32_t tc = dnd ? NV_ACCENT : NV_TEXT;
		nv_icon(x0 + iw / 2, btns.y + btns.h / 2, iw, tc, VOL_IC_DND);
		nv_text(x0 + iw + gap, ty, 2, tc, lab);
	}
}

void nv_volume_draw(void)
{
	if (!nv_volume_active())
		return;
	int u = vol_unit();
	if (vol_expanded)
		vol_draw_expanded(u);
	else
		vol_draw_collapsed(u);
}

/* ---------- input boost ----------
 * schedutil only sees the tiny wake-up load of the touch event itself and
 * reacts at 300 MHz, so the first frames after a tap are drawn at a third of
 * the speed. While the UI reacts, raise the scaling floor of both clusters to
 * their maximum for a short window and restore it afterwards; the window is
 * extended by every new input event, so continuous gestures stay boosted. */
#define NV_BOOST_MS 180
static long long boost_deadline;
static int boost_on;
static char boost_old_min[2][24];

static int boost_read(const char *path, char *buf, size_t cap)
{
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	size_t n = fread(buf, 1, cap - 1, f);
	fclose(f);
	buf[n] = 0;
	char *nl = strchr(buf, '\n');
	if (nl) *nl = 0;
	return 0;
}

static void boost_write(const char *path, const char *val)
{
	FILE *f = fopen(path, "w");
	if (!f) return;
	fputs(val, f);
	fclose(f);
}

void nv_cpu_boost(void)
{
	static const char *pmin[2] = {
		"/sys/devices/system/cpu/cpufreq/policy0/scaling_min_freq",
		"/sys/devices/system/cpu/cpufreq/policy6/scaling_min_freq",
	};
	static const char *pmax[2] = {
		"/sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq",
		"/sys/devices/system/cpu/cpufreq/policy6/scaling_max_freq",
	};
	static const char *pfloor[2] = {
		"/sys/devices/system/cpu/cpufreq/policy0/cpuinfo_min_freq",
		"/sys/devices/system/cpu/cpufreq/policy6/cpuinfo_min_freq",
	};
	long long now = now_ms();
	boost_deadline = now + NV_BOOST_MS;
	if (boost_on) return;
	for (int i = 0; i < 2; i++) {
		char hi[24], lo[24];
		boost_old_min[i][0] = 0;
		boost_read(pmin[i], boost_old_min[i], sizeof(boost_old_min[i]));
		if (boost_read(pmax[i], hi, sizeof(hi)) == 0 && hi[0]) {
			/* Self-heal: a previous app killed mid-boost leaves
			 * scaling_min_freq pinned at max. Never save that as the
			 * restore target or the CPU stays at max forever. */
			if (atoll(boost_old_min[i]) >= atoll(hi) &&
			    boost_read(pfloor[i], lo, sizeof(lo)) == 0 && lo[0])
				snprintf(boost_old_min[i],
					 sizeof(boost_old_min[i]), "%s", lo);
			boost_write(pmin[i], hi);
		}
	}
	boost_on = 1;
}

static void cpu_boost_expire(void)
{
	if (!boost_on) return;
	if (now_ms() < boost_deadline) return;
	static const char *pmin[2] = {
		"/sys/devices/system/cpu/cpufreq/policy0/scaling_min_freq",
		"/sys/devices/system/cpu/cpufreq/policy6/scaling_min_freq",
	};
	for (int i = 0; i < 2; i++)
		if (boost_old_min[i][0])
			boost_write(pmin[i], boost_old_min[i]);
	boost_on = 0;
}

/* ---------- public poll: OS volume keys + HUD touches live here ---------- */
int nv_poll(int *cx, int *cy)
{
	cpu_boost_expire();
	int ev = nv_poll_raw(cx, cy);
	if (ev)
		nv_cpu_boost();
	if (ev == NV_EV_KEY || ev == NV_EV_KEYUP) {
		int code = *cx;
		if (code == 114 || code == 115) {
			nv_volume_key(code, ev == NV_EV_KEY);
			return 0;
		}
		return ev;
	}
	if (ev == NV_EV_TAP && nv_volume_tap(*cx, *cy))
		return 0;
	if (ev == NV_EV_DRAG && nv_volume_drag(*cx, *cy))
		return 0;
	if (ev == NV_EV_DROP && vol_dragging) {
		nv_volume_drop();
		return 0;
	}
	return ev;
}
