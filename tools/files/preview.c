/* Host-side preview for nova-files.
 *
 * Mocks the nova-ui surface with an in-memory 1080x2340 canvas and dumps the
 * file UI to PPM, so the layout can be reviewed without the device.
 *
 * Build (from the repo root, on Linux/WSL):
 *   gcc -O1 -I tools/ui-kit -I tools/camera -o out/files-preview tools/files/preview.c -lm
 *   ./out/files-preview
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "nova-ui.h"

#define PW 1080
#define PH 2340
#define MAXD 2340

static uint32_t canvas[MAXD][MAXD];
static struct nv_fb mock_fb = { .w = PW, .h = PH, .bpp = 32, .stride = PW * 4 };

const struct nv_fb *nv_fb(void) { return &mock_fb; }
void nv_present(void) {}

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

/* [x0,x1) covered by row yy of a rounded rect */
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

int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_gesture_kind(void) { return 0; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}

/* nova-status.c (linked into this preview) reads the theme tokens and the
 * battery/network sysfs. Mock them with plausible host values. */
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
	if (strstr(path, "status")) { snprintf(buf, len, "Discharging"); return 0; }
	if (strstr(path, "operstate")) { snprintf(buf, len, "up"); return 0; }
	buf[0] = 0;
	return -1;
}

/* The app is included into this translation unit so its static draw helpers
 * can be called directly. Its main() is renamed. */
#define main nova_files_main
#include "main.c"
#undef main

static void dump(const char *name)
{
	char path[256];
	snprintf(path, sizeof(path), "out/files-preview/%s", name);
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
	nv_ui_init();
	ui_u = (PW < PH ? PW : PH) / 360;
	if (ui_u < 1) ui_u = 1;
	margin = dp(16);
	sbh = dp(24);

	const char *root = getenv("NOVA_PREVIEW_ROOT");
	if (!root || !*root)
		root = "/mnt/d/os-system/LinuxViolet";
	snprintf(cwd, sizeof(cwd), "%s", root);
	load_dir();
	tab = TAB_FILES;
	scroll_px = 0;
	draw_list();
	dump("files.ppm");

	snprintf(cwd, sizeof(cwd), "%s/build", root);
	load_dir();
	scroll_px = 0;
	draw_list();
	dump("files_sub.ppm");

	nfav = 3;
	snprintf(fav_paths[0], 512, "%s/docs", root);
	snprintf(fav_paths[1], 512, "%s/tools", root);
	snprintf(fav_paths[2], 512, "%s/build", root);
	tab = TAB_FAV;
	scroll_px = 0;
	draw_list();
	dump("files_fav.ppm");

	nrec = 4;
	for (int i = 0; i < nrec; i++)
		snprintf(rec_paths[i], 512, "%s", fav_paths[i % 3]);
	tab = TAB_RECENT;
	scroll_px = 0;
	draw_list();
	dump("files_recent.ppm");

	tab = TAB_SETTINGS;
	show_hidden = 1;
	draw_list();
	dump("files_settings.ppm");

	/* Same screens in the light theme: the app takes every surface and ink
	 * from nv_theme(), so this must be the only switch needed. */
	nv_theme_set_dark(0);
	show_hidden = 0;
	tab = TAB_FILES;
	snprintf(cwd, sizeof(cwd), "%s", root);
	load_dir();
	draw_list();
	dump("files_light.ppm");
	tab = TAB_SETTINGS;
	draw_list();
	dump("files_light_settings.ppm");
	return 0;
}
