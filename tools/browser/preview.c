/* Host preview for nova-browser: mocks nova-ui on an in-memory canvas and
 * snapshots the start page / a list view / a rendered page to PPM.
 *   gcc -O1 -I../ui-kit preview.c -o preview && ./preview
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "nova-ui.h"

#define PW 1080
#define PH 2340

static uint32_t canvas[PH][PW];
static struct nv_fb mock_fb = { .w = PW, .h = PH, .bpp = 32, .stride = PW * 4 };

const struct nv_fb *nv_fb(void) { return &mock_fb; }
void nv_present(void) {}

void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > PW) w = PW - x;
	if (y + h > PH) h = PH - y;
	if (w <= 0 || h <= 0)
		return;
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++)
			canvas[y + j][x + i] = rgb;
}

void nv_frame(int x, int y, int w, int h, int t, uint32_t rgb)
{
	nv_fill(x, y, w, t, rgb);
	nv_fill(x, y + h - t, w, t, rgb);
	nv_fill(x, y, t, h, rgb);
	nv_fill(x + w - t, y, t, h, rgb);
}

#include "../ui-kit/font8x16.h"

int nv_textw(int s, const char *str) { return (int)strlen(str) * 8 * s; }

void nv_text(int x, int y, int s, uint32_t rgb, const char *str)
{
	for (const char *p = str; *p; p++) {
		unsigned char c = (unsigned char)*p;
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

void nv_text_center(int y, int s, uint32_t rgb, const char *str)
{
	int x = (PW - nv_textw(s, str)) / 2;
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
	int x = xr - nv_textw(s, str);
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_backlight(int level) { (void)level; }
int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_gesture_kind(void) { return 0; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
int nv_read_int(const char *path, int def) { (void)path; return def; }
int nv_read_str(const char *path, char *buf, int len)
{ (void)path; if (len) buf[0] = 0; return -1; }

#define main browser_main
#include "main.c"
#undef main

static void dump(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); return; }
	fprintf(f, "P6\n%d %d\n255\n", PW, PH);
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			uint32_t c = canvas[y][x];
			unsigned char rgb[3] = { (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff };
			fwrite(rgb, 1, 3, f);
		}
	fclose(f);
	printf("ppm: %s\n", path);
}

int main(int argc, char **argv)
{
	ui_u = 3;
	margin = dp(16);
	sbh = dp(24);

	/* optional: render a real HTML file through the app's sanitize+parse */
	if (argc > 1) {
		FILE *f = fopen(argv[1], "rb");
		static char html[1048576], clean[1048576];
		int n = f ? (int)fread(html, 1, sizeof(html) - 1, f) : 0;
		if (f)
			fclose(f);
		html[n] = 0;
		int cn = sanitize_html(html, clean, sizeof(clean));
		parse_page(clean, (size_t)cn);
		view = V_PAGE;
		draw();
		dump("page.ppm");
		return 0;
	}

	/* seed shortcuts and tabs without touching /opt on the host */
	nbmarks = 7;
	static const char *bm[][2] = {
		{ "YouTube", "https://youtube.com/" }, { "Facebook", "https://facebook.com/" },
		{ "VnExpress", "https://vnexpress.net/" }, { "Shopee", "https://shopee.vn/" },
		{ "Wikipedia", "https://wikipedia.org/" }, { "Google", "https://www.google.com/" },
		{ "Canva", "https://canva.com/" },
	};
	for (int i = 0; i < nbmarks; i++) {
		snprintf(bmarks[i].name, sizeof(bmarks[i].name), "%s", bm[i][0]);
		snprintf(bmarks[i].url, sizeof(bmarks[i].url), "%s", bm[i][1]);
		bmarks[i].col = bmark_cols[i % 12];
	}
	nhist = 3;
	snprintf(hist[0], sizeof(hist[0]), "https://vnexpress.net/");
	snprintf(hist[1], sizeof(hist[1]), "https://wikipedia.org/");
	snprintf(hist[2], sizeof(hist[2]), "https://www.google.com/");

	view = V_HOME;
	draw(); dump("home.ppm");

	list_kind = 0;
	view = V_LIST;
	draw(); dump("list.ppm");

	return 0;
}
