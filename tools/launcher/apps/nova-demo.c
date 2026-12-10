/* Nova Demo - fullscreen NovaApp sample: dashboard, tap counter, exit button.
 * Uses only the shared ui-kit so it works on any product that ships it. */
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include "nova-ui.h"

/* quick local helpers: linear blend + rounded rectangle */
static uint32_t mix(uint32_t a, uint32_t b, int t, int n)
{
	if (n <= 0) n = 1;
	int ar = (a >> 16) & 0xff, ag = (a >> 8) & 0xff, ab = a & 0xff;
	int br = (b >> 16) & 0xff, bg = (b >> 8) & 0xff, bb = b & 0xff;
	return (uint32_t)(((ar + (br - ar) * t / n) & 0xff) << 16 |
			  ((ag + (bg - ag) * t / n) & 0xff) << 8 |
			  ((ab + (bb - ab) * t / n) & 0xff));
}

static void disc(int cx, int cy, int r, uint32_t col)
{
	int x = r, y = 0, err = 1 - r;
	while (x >= y) {
		nv_fill(cx - x, cy + y, 2 * x + 1, 1, col);
		nv_fill(cx - x, cy - y, 2 * x + 1, 1, col);
		nv_fill(cx - y, cy + x, 2 * y + 1, 1, col);
		nv_fill(cx - y, cy - x, 2 * y + 1, 1, col);
		y++;
		if (err < 0) {
			err += 2 * y + 1;
		} else {
			x--;
			err += 2 * (y - x) + 1;
		}
	}
}

static void rrect(int x, int y, int w, int h, int r, uint32_t col)
{
	if (r * 2 > w) r = w / 2;
	if (r * 2 > h) r = h / 2;
	nv_fill(x + r, y, w - 2 * r, h, col);
	nv_fill(x, y + r, r, h - 2 * r, col);
	nv_fill(x + w - r, y + r, r, h - 2 * r, col);
	disc(x + r, y + r, r, col);
	disc(x + w - r - 1, y + r, r, col);
	disc(x + r, y + h - r - 1, r, col);
	disc(x + w - r - 1, y + h - r - 1, r, col);
}

/* bright blue-violet wallpaper with a soft diagonal glow */
static void wallpaper(int w, int h)
{
	for (int y = 0; y < h; y++) {
		uint32_t bg = mix(0x1a2a6a, 0x3a1a5a, y, h);
		nv_fill(0, y, w, 1, bg);
		int gx = ((y * 3) % (w + 900)) - 450;
		nv_fill(gx, y, 360, 1, mix(bg, 0x5a3ac0, 45, 100));
		nv_fill(gx + 110, y, 150, 1, mix(bg, 0x7a4ae0, 65, 100));
	}
}

int main(void)
{
	if (nv_ui_init() < 0)
		return 1;

	/* a fresh DRM modeset can reset the panel backlight: restore the level
	 * the launcher saved before handing the display over */
	int lvl = nv_read_int("/opt/state/brightness", 0);
	if (lvl >= 256)
		nv_backlight(lvl);

	int taps = 0;
	int done = 0;
	int tick = 0;
	int redraw = 1;

	while (!done) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == 1) {
			taps++;
			int h = nv_fb()->h, w = nv_fb()->w;
			if (y > h - 260 && x > w / 3 && x < 2 * w / 3)
				done = 1;
			redraw = 1;
		} else if (ev == 2 && x == 116) {
			done = 1;
		}
		if (redraw) {
			int w = nv_fb()->w, h = nv_fb()->h;
			int m = w * 16 / 360;          /* 16 dp gutter */
			char b[64];
			wallpaper(w, h);

			nv_text_center(m, 7, NV_ACCENT, "Nova Demo");
			nv_text_center(m + 130, 3, NV_DIM, "A NovaApp running fullscreen");

			time_t t = time(NULL);
			struct tm tm;
			localtime_r(&t, &tm);
			snprintf(b, sizeof(b), "%02d:%02d", tm.tm_hour, tm.tm_min);
			nv_text_center(m + 220, 12, NV_TEXT, b);
			static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
						    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
			snprintf(b, sizeof(b), "%02d %s %d", tm.tm_mday, mo[tm.tm_mon],
				 tm.tm_year + 1900);
			nv_text_center(m + 430, 3, NV_BLUE, b);

			/* tap counter card */
			int cy = m + 500, chh = 300;
			rrect(m, cy, w - 2 * m, chh, 40, NV_BORDER);
			rrect(m + 3, cy + 3, w - 2 * m - 6, chh - 6, 37, NV_PANEL);
			nv_text(m + 30, cy + 26, 2, NV_DIM, "TAPS");
			snprintf(b, sizeof(b), "%d", taps);
			nv_text(m + 30, cy + 80, 10, NV_BLUE, b);
			nv_text_right(w - m - 30, cy + chh - 60, 2, NV_DIM,
				      "tap anywhere to count");

			/* info card */
			int iy = cy + chh + m;
			rrect(m, iy, w - 2 * m, 200, 40, NV_BORDER);
			rrect(m + 3, iy + 3, w - 2 * m - 6, 194, 37, NV_PANEL);
			snprintf(b, sizeof(b), "Display %dx%d", w, h);
			nv_text(m + 30, iy + 30, 3, NV_TEXT, b);
			nv_text(m + 30, iy + 90, 2, NV_DIM,
				"Fullscreen app over the NovaLinux launcher");
			nv_text(m + 30, iy + 130, 2, NV_DIM,
				"Exit with the button below or POWER key");

			/* exit button */
			int bw = w / 3, bx = w / 3, by = h - 280;
			rrect(bx, by, bw, 160, 40, NV_DANGER);
			rrect(bx + 3, by + 3, bw - 6, 154, 37, 0x2a0d14);
			nv_text_center(by + 52, 4, NV_DANGER, "EXIT");

			nv_present();
			redraw = 0;
		}
		if (!nv_wait(500)) {
			tick++;
			if (tick % 2 == 0) redraw = 1;
		}
	}
	return 0;
}
