/* Host-side preview renderer for the launcher.
 *
 * Mocks the nova-ui surface with an in-memory 1080x2340 canvas and snapshots
 * every screen to PPM, so layout changes can be checked without a device.
 *
 * Build (from tools/launcher, on Linux/WSL):
 *   gcc -O1 -I../ui-kit preview.c -o preview -lm && ./preview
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

static int mock_rot;
int nv_rotation(void) { return mock_rot; }
void nv_set_rotation(int deg)
{
	mock_rot = ((deg % 360) + 360) % 360;
	int landscape = mock_rot == 90 || mock_rot == 270;
	mock_fb.w = landscape ? PH : PW;
	mock_fb.h = landscape ? PW : PH;
	mock_fb.stride = mock_fb.w * 4;
}
void nv_touch_map(int *x, int *y) { (void)x; (void)y; }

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

void nv_frame(int x, int y, int w, int h, int t, uint32_t rgb)
{
	nv_fill(x, y, w, t, rgb);
	nv_fill(x, y + h - t, w, t, rgb);
	nv_fill(x, y, t, h, rgb);
	nv_fill(x + w - t, y, t, h, rgb);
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
	if (x1 > mock_fb.w) x1 = mock_fb.w;
	if (y1 > mock_fb.h) y1 = mock_fb.h;
	for (int yy = y0; yy < y1; yy++) {
		int sy = (int)((long)(yy - y) * sh / h);
		const uint8_t *srow = rgb + (size_t)sy * sw * 3;
		for (int xx = x0; xx < x1; xx++) {
			int sx = (int)((long)(xx - x) * sw / w);
			const uint8_t *p = srow + (size_t)sx * 3;
			canvas[yy][xx] = ((uint32_t)p[0] << 16) |
					 ((uint32_t)p[1] << 8) | p[2];
		}
	}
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

void nv_backlight(int level) { (void)level; }
int nv_gesture_strip_height(void) { return 170; }
int nv_back_strip_width(void) { return 90; }
int nv_status_strip_height(void) { return 150; }
void nv_capture_region(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_pinch_dist2(void) { return 1; }
int nv_pinch_base_dist2(void) { return 1; }
int nv_gesture_kind(void) { return 0; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
int nv_read_int(const char *path, int def) { (void)path; return def; }
int nv_read_str(const char *path, char *buf, int len)
{
	/* Plausible host values so settings pages render like the device. */
	const char *v = NULL;
	if (strstr(path, "cpufreq/scaling_governor")) v = "schedutil";
	else if (strstr(path, "cpu0/cpufreq/scaling_cur_freq")) v = "748800";
	else if (strstr(path, "cpu6/cpufreq/scaling_cur_freq")) v = "1209600";
	else if (strstr(path, "kgsl") && strstr(path, "gpu_model")) v = "Adreno612v1";
	else if (strstr(path, "devfreq/cur_freq")) v = "290000000";
	else if (strstr(path, "gpu_busy_percentage")) v = "12 %";
	else if (strstr(path, "battery/health")) v = "Good";
	else if (strstr(path, "battery/charge_type")) v = "Fast";
	else if (strstr(path, "battery/current_now")) v = "1220000";
	else if (strstr(path, "usb/online")) v = "1";
	if (!v) { if (len) buf[0] = 0; return -1; }
	snprintf(buf, len, "%s", v);
	return 0;
}

/* Theme tokens mirror tools/ui-kit/nova-ui.c so the preview can render both
 * themes; NOVA_THEME=light switches the host canvas. */
struct nv_theme_t nv_theme_state;
static const struct nv_theme_t mtheme_dark = {
	.bg = 0x0f1317, .surface = 0x171c22, .surface_hi = 0x20262e,
	.surface_lo = 0x0b0e12, .border = 0x2c353f, .divider = 0x232b34,
	.text = 0xf2f5f7, .text2 = 0xa7b3be, .text3 = 0x71808c,
	.accent = 0x2bb095, .accent_hi = 0x43cfb2, .accent_soft = 0x14352f,
	.on_accent = 0x032019, .danger = 0xff5d5d, .warn = 0xf3b34d,
	.success = 0x37c994, .info = 0x4cb8ff, .scrim = 0x07090c, .dark = 1
};
static const struct nv_theme_t mtheme_light = {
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
	nv_theme_state = dark ? mtheme_dark : mtheme_light;
}
void nv_theme_init(void)
{
	const char *e = getenv("NOVA_THEME");
	nv_theme_set_dark(!(e && e[0] == 'l'));
}

uint32_t nv_mix(uint32_t a, uint32_t b, int t)
{
	if (t < 0) t = 0;
	if (t > 255) t = 255;
	int r = (((a >> 16) & 255) * (255 - t) + ((b >> 16) & 255) * t + 127) / 255;
	int g = (((a >> 8) & 255) * (255 - t) + ((b >> 8) & 255) * t + 127) / 255;
	int bl = ((a & 255) * (255 - t) + (b & 255) * t + 127) / 255;
	return (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
}

static int misqrt(int v)
{
	int r = 0;
	while ((r + 1) * (r + 1) <= v)
		r++;
	return r;
}

/* [x0,x1) covered by row yy of a rounded rect */
static void mr_span(int yy, int x, int y, int w, int h, int r,
		    int *x0, int *x1)
{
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

#define main launcher_main
#include "launcher.c"
#undef main

static void dump(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); return; }
	fprintf(f, "P6\n%d %d\n255\n", mock_fb.w, mock_fb.h);
	for (int y = 0; y < mock_fb.h; y++)
		for (int x = 0; x < mock_fb.w; x++) {
			uint32_t c = canvas[y][x];
			unsigned char rgb[3] = { (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff };
			fwrite(rgb, 1, 3, f);
		}
	fclose(f);
	printf("ppm: %s\n", path);
}

static void seed(void)
{
	/* sample device data */
	si.bat_cap = 78;
	si.bat_mv = 4012;
	si.bat_temp = 29;
	si.cpu_pct = 12;
	snprintf(si.bat_status, sizeof(si.bat_status), "Discharging");
	si.mem_total_kb = 3 * 1024 * 1024;
	si.mem_free_kb = 1780 * 1024;
	snprintf(si.net_if, sizeof(si.net_if), "usb0");
	snprintf(si.net_ip, sizeof(si.net_ip), "192.168.42.129");
	snprintf(si.net_state, sizeof(si.net_state), "up\n");
	wifi_avail = 1;
	st_wifi = 1;
	bt_avail = 1;
	st_torch = 1;

	/* sample app registry */
	static const char *names[] = { "Files", "Camera", "Gallery", "Music",
				       "Terminal", "Settings", "Clock", "Notes",
				       "Maps", "Mail", "Calculator", "Weather" };
	napps = 12;
	for (int i = 0; i < napps; i++) {
		memset(&apps[i], 0, sizeof(apps[i]));
		snprintf(apps[i].id, sizeof(apps[i].id), "app%d", i);
		snprintf(apps[i].name, sizeof(apps[i].name), "%s", names[i]);
		snprintf(apps[i].icon, sizeof(apps[i].icon), "%c", names[i][0]);
	}
	dock_defaults();
	recent_push("app0");
	recent_push("app4");
	recent_push("app1");

	/* now playing demo state (normally /opt/state/media) */
	media_state_file = "/tmp/nova_media_state";
	media_ctl_file = "/tmp/nova_media_ctl";
	FILE *mf = fopen(media_state_file, "w");
	if (mf) {
		fprintf(mf, "TITLE=Midnight Drive\nARTIST=Nova Waves\n"
			    "POS=102\nDUR=245\nSTATE=play\n");
		fclose(mf);
	}

	/* sample assistant conversation */
	ai_add(0, "doc /etc/hostname");
	ai_add(1, "Reading that file now. [READ /etc/hostname]");
	ai_parse_action(ai_msgs[1].text);

	/* sample drives */
	ndrives = 4;
	static const char *dn[] = { "boot", "recovery", "userdata", "modem" };
	static const char *dd[] = { "/dev/mmcblk0p76", "/dev/mmcblk0p77",
				    "/dev/mmcblk0p87", "/dev/mmcblk0p82" };
	static const char *dm[] = { "", "", "/opt", "/modem" };
	for (int i = 0; i < ndrives; i++) {
		snprintf(drives[i].name, sizeof(drives[i].name), "%s", dn[i]);
		snprintf(drives[i].dev, sizeof(drives[i].dev), "%s", dd[i]);
		snprintf(drives[i].mnt, sizeof(drives[i].mnt), "%s", dm[i]);
		drives[i].blocks = 65536ULL * (i + 1) * 2;
	}

	/* sample music library */
	ntracks = 4;
	static const char *tn[] = { "Midnight Drive - Nova Waves",
				    "Cau Hat Dem - Linh",
				    "Pixel Rain - 8bit Kid",
				    "Gio Thoi - An Nhien" };
	for (int i = 0; i < ntracks; i++) {
		snprintf(tracks[i].path, sizeof(tracks[i].path), "/opt/music/%d.wav", i);
		track_name(&tracks[i], tn[i]);
		tracks[i].dur = 180 + i * 37;
	}
	track_sel = 0;
	music_playing = 1;
	music_pos = 42;

	/* Seed the selected track's embedded cover so the metadata-driven
	 * background can be checked without an MP3 on the host. */
	{
		int cw = 256, ch = 256;
		unsigned char *px = malloc((size_t)cw * ch * 3);
		for (int y = 0; y < ch; y++)
			for (int x = 0; x < cw; x++) {
				unsigned char *p = px + ((size_t)y * cw + x) * 3;
				int wave = (int)(7 * sin(x / 17.0 + y / 31.0) +
						 5 * sin(x / 9.0 - y / 23.0));
				p[0] = (unsigned char)(8 + wave / 2);
				p[1] = (unsigned char)(42 + y / 9 + wave);
				p[2] = (unsigned char)(83 + y / 5 + wave);
				if (x > 112 && x < 142 && y > 104 && y < 176) {
					p[0] = 204; p[1] = 108; p[2] = 52;
				}
			}
		music_cover_px = px;
		music_cover_w = cw;
		music_cover_h = ch;
		music_meta_idx = 0;
		music_palette_from_cover(px, cw, ch);
		snprintf(music_lyric, sizeof(music_lyric), "%s", "Let it breathe");
	}

	/* sample gallery: a few PNGs in a temp folder */
	gallery_root = "/tmp/nova-gallery";
	mkdir(gallery_root, 0755);
	char gsub[128];
	snprintf(gsub, sizeof(gsub), "%s/Screenshots", gallery_root);
	mkdir(gsub, 0755);
	for (int k = 0; k < 6; k++) {
		int w = 360, h = 640;
		unsigned char *px = malloc((size_t)w * h * 3);
		if (!px)
			break;
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				unsigned char *p = px + ((size_t)y * w + x) * 3;
				p[0] = (unsigned char)(40 + k * 30 + x / 8);
				p[1] = (unsigned char)(80 + y / 8);
				p[2] = (unsigned char)(140 + k * 10);
			}
		char pth[160];
		snprintf(pth, sizeof(pth), "%s/Screenshot_20261211_%02d.png", gsub, k);
		stbi_write_png(pth, w, h, 3, px, w * 3);
		free(px);
	}
	scan_photos();

}

int main(int argc, char **argv)
{
	nv_theme_init();
	seed();
	layout_init();

	printf("layout: W=%d H=%d unit=%d margin=%d col=%d\n",
	       W(), H(), ui_u, margin, col_w);

	/* optional: render a real HTML file through the browser renderer */
	if (argc > 1) {
		browser_load(argv[1]);
		screen = SCR_BROWSER;
		draw_current(0);
		dump("browser.ppm");
		return 0;
	}

	space = 0; screen = SCR_HOME; draw_current(0); dump("home.ppm");
	space = 1; draw_current(0); dump("home_apps.ppm");
	/* keyboard open with a filter query */
	kb_open = 1;
	snprintf(kb_text, sizeof(kb_text), "me");
	kb_len = 2;
	draw_current(0); dump("keyboard.ppm");
	kb_close();
	/* Vietnamese Telex: "vieejt ddang gox tieengs vieejt" */
	kb_open = 1;
	kb_vi = 1;
	kb_text[0] = 0;
	kb_len = 0;
	tl_end();
	for (const char *p = "vieejt ddang gox tieengs vieejt"; *p; p++) {
		if (*p == ' ') {
			tl_end();
			kb_insert(" ");
		} else {
			tl_key(*p);
		}
	}
	tl_end();
	printf("telex: [%s] %s\n", kb_text,
	       strcmp(kb_text, "việt đang gõ tiếng việt") ? "FAIL" : "OK");
	draw_current(0); dump("keyboard_vi.ppm");
	kb_close();

	/* more Telex edge cases: w transforms, tone placement, qu-/gi- */
	{
		static const struct {
			const char *in, *want;
		} tv[] = {
			{ "truowngf", "trường" },
			{ "ddawng", "đăng" },
			{ "hoaf", "hòa" },
			{ "quas", "quá" },
			{ "giaf", "già" },
			{ "uow", "ươ" },
			{ "vieejt", "việt" },
		};
		for (unsigned i = 0; i < sizeof(tv) / sizeof(tv[0]); i++) {
			kb_open = 1;
			kb_vi = 1;
			kb_text[0] = 0;
			kb_len = 0;
			tl_end();
			for (const char *p = tv[i].in; *p; p++)
				tl_key(*p);
			tl_end();
			printf("telex %-10s -> [%s] %s\n", tv[i].in, kb_text,
			       strcmp(kb_text, tv[i].want) ? "FAIL" : "OK");
			kb_close();
		}
	}
	{
		struct home_geo hg;
		home_geo(&hg);
		drag_kind = 1;
		drag_app = 2;
		drag_icon = app_icon_name(apps[2].name);
		drag_col = app_colors[2 % 10];
		drag_x = margin + dp(8) + (W() - 2 * margin - 2 * dp(8)) / 4 + 100;
		drag_y = hg.dock_y + dp(28);
	}
	draw_current(0); dump("home_drag.ppm");
	drag_kind = 0;
	screen = SCR_SETTINGS; draw_current(0); dump("settings.ppm");
	space = 0;
	task_type = TASK_INSTALL;
	snprintf(task_log, sizeof(task_log),
		 "wget -q -T 30 -O /tmp/app.pkg http://192.168.42.2:8000/apps/Paint.qeapp\n"
		 "sha256sum: OK\n"
		 "Extracting package...\n"
		 "Installing to /opt/apps/paint\n");
	screen = SCR_BUSY; draw_current(1); dump("busy.ppm");
	confirm_focus = 1;
	screen = SCR_CONFIRM; draw_current(0); dump("confirm.ppm");
	result_ok = 1;
	snprintf(result_msg, sizeof(result_msg), "Installed Paint");
	screen = SCR_RESULT; draw_current(0); dump("result.ppm");
	screen = SCR_LOCK; draw_current(0); dump("lock.ppm");
	snprintf(pin_stored, sizeof(pin_stored), "%s",
		 "9f2b7c1d4e6a8b0c3d5e7f9a1b2c4d6e8f0a2b4c6d8e0f1a3b5c7d9e1f2a4b6c");
	lock_len = 2;
	draw_current(0); dump("lock_pin.ppm");
	pin_stored[0] = 0;
	lock_len = 0;
	bedtime = 1;
	draw_current(0); dump("lock_bedtime.ppm");
	bedtime = 0;

	/* OOBE wizard steps */
	oobe_active = 1;
	oobe_begin();
	for (int s = 0; s < OB_DONE; s++) {
		ob_step = s;
		char name[32];
		snprintf(name, sizeof(name), "oobe_%02d.ppm", s);
		if (s == OB_PIN) {
			ob_len = 2;
			ob_stage = 0;
		}
		if (s == OB_PRIVACY) {
			ob_priv_on[0] = 1;
			ob_priv_on[2] = 1;
		}
		draw_current(0);
		dump(name);
	}
	oobe_active = 0;
	ob_step = OB_WELCOME;
	screen = SCR_HOME;
	screen = SCR_QUICK; draw_current(0); dump("quick.ppm");
	screen = SCR_RECENTS; draw_current(0); dump("recents.ppm");
	screen = SCR_MUSIC; draw_current(0); dump("music.ppm");
	screen = SCR_DRIVES; draw_current(0); dump("drives.ppm");
	screen = SCR_ASSIST; draw_current(0); dump("assist.ppm");
	/* tap the input pill: the keyboard must appear */
	{
		struct assist_geo ag;
		assist_geo(&ag);
		handle_tap(W() / 2, ag.input_y + ag.input_h / 2);
		printf("after tap: kb_open=%d kb_mode=%d\\n", kb_open, kb_mode);
		draw_current(0);
		dump("assist_kb.ppm");
		kb_close();
	}
	screen = SCR_PLAYER; draw_current(0); dump("player.ppm");

	/* photo library, viewer and the screenshot chip */
	screen = SCR_GALLERY;
	for (int i = 0; i < 8 && (i == 0 || gallery_more); i++)
		draw_current(0);
	dump("gallery.ppm");
	gallery_geo();
	handle_tap(gal_geo.x0 + gal_geo.cw / 2, gal_geo.y0 + gal_geo.th / 2);
	printf("gallery tap -> screen=%d photo_sel=%d\n", screen, photo_sel);
	if (nphotos) {
		photo_sel = 0;
		photo_unload();
		screen = SCR_PHOTO; draw_current(0); dump("photo.ppm");
		photo_zoom = 2.0f;   /* pinch zoom preview */
		draw_current(0); dump("photo_zoom.ppm");
		photo_unload();
		handle_tap(dp(20), sb_h + appbar_h / 2);
		printf("back icon -> screen=%d\n", screen);
		handle_tap(dp(20), sb_h + appbar_h / 2);
		printf("back icon 2 -> screen=%d\n", screen);
	}
	if (nphotos) {
		snprintf(shot_path, sizeof(shot_path), "%s", photos[0].path);
		shot_until = wall_ms() + 5000;
		free(shot_px);
		shot_px = NULL;
		shot_pw = shot_ph = 0;
		screen = SCR_HOME;
		space = 0;
		draw_current(0); dump("shotchip.ppm");
		int ccx, ccy, ccw, cch;
		if (shot_chip_rect(&ccx, &ccy, &ccw, &cch)) {
			handle_tap(ccx + ccw / 2, ccy + cch / 2);
			printf("chip tap -> screen=%d photo_sel=%d\n", screen, photo_sel);
			photo_unload();
			screen = SCR_HOME;
		}
		shot_path[0] = 0;
	}

	/* wi-fi chooser: connected network, scan list and password sheet */
	snprintf(wifi_ssid, sizeof(wifi_ssid), "TOTOLINK_A720R");
	snprintf(wifi_ip, sizeof(wifi_ip), "192.168.1.24");
	wifi_link = 1;
	wifi_sig = -39;
	static const struct {
		const char *ssid, *flags;
		int freq, sig;
	} aps[] = {
		{ "TOTOLINK_A720R", "[WPA2-PSK-CCMP][ESS]", 2452, -39 },
		{ "HoaiHien", "[WPA2-PSK-CCMP][WPS][ESS]", 2457, -67 },
		{ "GSHK", "[WPA-PSK-CCMP][WPA2-PSK-CCMP][ESS]", 2417, -84 },
		{ "Cafe Guest", "[ESS]", 2437, -70 },
		{ "DIEN HOAN", "[WPA2-PSK-CCMP][ESS][FILS]", 2462, -88 },
	};
	nwnets = 5;
	for (int i = 0; i < nwnets; i++) {
		snprintf(wnets[i].ssid, sizeof(wnets[i].ssid), "%s", aps[i].ssid);
		snprintf(wnets[i].flags, sizeof(wnets[i].flags), "%s", aps[i].flags);
		wnets[i].freq = aps[i].freq;
		wnets[i].sig = aps[i].sig;
	}
	wifi_off = 0;
	screen = SCR_WIFI;
	draw_current(0); dump("wifi.ppm");
	kb_mode = 1;
	kb_open = 1;
	wnet_sel = 0;
	snprintf(kb_text, sizeof(kb_text), "secret123");
	kb_len = 9;
	draw_current(0); dump("wifi_password.ppm");
	kb_close();

	/* file manager: browse this host's root, then view a sample text file */
	snprintf(files_path, sizeof(files_path), "/");
	scan_files();
	screen = SCR_FILES; draw_current(0); dump("files.ppm");

	const char *sample = "/tmp/nova_view_sample.txt";
	FILE *vf = fopen(sample, "w");
	if (vf) {
		fprintf(vf, "NovaLinux sample text\n=====================\n\n"
			    "line 1\nline 2\nline 3\n");
		fclose(vf);
	}
	snprintf(view_path, sizeof(view_path), "%s", sample);
	FILE *rf = fopen(view_path, "r");
	int vn = rf ? (int)fread(view_text, 1, sizeof(view_text) - 1, rf) : 0;
	if (rf) fclose(rf);
	view_text[vn] = 0;
	view_off = 0;
	screen = SCR_VIEW; draw_current(0); dump("view.ppm");

	/* action sheets: QEAF package, app menu, app info */
	sheet_open_pkg("/tmp/demo.qeapp", "demo.qeapp");
	draw_current(0); dump("sheet_pkg.ppm");
	sheet_open_app(3);
	draw_current(0); dump("sheet_app.ppm");
	info_app = 3;
	screen = SCR_APPINFO; draw_current(0); dump("appinfo.ppm");
	sheet_kind = 5;              /* Shortcuts submenu */
	draw_current(0); dump("sheet_shortcuts.ppm");
	snprintf(url_text, sizeof(url_text), "about:nova");
	browser_open();
	draw_current(0); dump("browser.ppm");

	set_item = 11;  /* Battery */
	screen = SCR_SETTING; draw_current(0); dump("setting_battery.ppm");
	set_item = 10;  /* Hotspot: entry point to the USB chooser */
	screen = SCR_SETTING; draw_current(0); dump("setting_hotspot.ppm");
	set_item = 7;   /* Wi-Fi */
	screen = SCR_SETTING; draw_current(0); dump("setting_wifi.ppm");
	set_item = 6;   /* Sleep & display */
	screen = SCR_SETTING; draw_current(0); dump("setting_sleep.ppm");
	set_item = 12;  /* Performance */
	screen = SCR_SETTING; draw_current(0); dump("setting_perf.ppm");

	/* battery states on the home screen */
	si.bat_cap = 14;
	snprintf(si.bat_status, sizeof(si.bat_status), "Discharging");
	screen = SCR_HOME; draw_current(0); dump("home_low.ppm");
	si.bat_cap = 100;
	snprintf(si.bat_status, sizeof(si.bat_status), "Full");
	screen = SCR_HOME; draw_current(0); dump("home_full.ppm");
	si.bat_cap = 55;
	snprintf(si.bat_status, sizeof(si.bat_status), "Charging");
	screen = SCR_HOME; draw_current(0); dump("home_charge.ppm");

	/* "Use USB for" sheet over the home screen */
	usb_mode = USB_MTP;
	usb_seen = 1;
	usb_sheet = 1;
	screen = SCR_HOME; draw_current(0); dump("usb_sheet.ppm");
	usb_sheet = 0;

	/* landscape (rotation 90): every reflowed screen */
	nv_set_rotation(90);
	layout_init();
	printf("landscape layout: W=%d H=%d unit=%d col=%d\n",
	       W(), H(), ui_u, col_w);
	space = 0; screen = SCR_HOME; draw_current(0); dump("land_home.ppm");
	space = 1; draw_current(0); dump("land_home_apps.ppm");
	screen = SCR_SETTINGS; draw_current(0); dump("land_settings.ppm");
	set_item = 10; screen = SCR_SETTING; draw_current(0);
	dump("land_setting.ppm");
	screen = SCR_QUICK; draw_current(0); dump("land_quick.ppm");
	screen = SCR_LOCK; draw_current(0); dump("land_lock.ppm");
	snprintf(pin_stored, sizeof(pin_stored), "%s",
		 "9f2b7c1d4e6a8b0c3d5e7f9a1b2c4d6e8f0a2b4c6d8e0f1a3b5c7d9e1f2a4b6c");
	lock_len = 2;
	draw_current(0); dump("land_lock_pin.ppm");
	pin_stored[0] = 0;
	lock_len = 0;
	screen = SCR_RECENTS; draw_current(0); dump("land_recents.ppm");
	usb_mode = USB_TETHER;
	usb_seen = 1;
	usb_sheet = 1;
	screen = SCR_HOME; draw_current(0); dump("land_usb_sheet.ppm");
	usb_sheet = 0;
	return 0;
}
