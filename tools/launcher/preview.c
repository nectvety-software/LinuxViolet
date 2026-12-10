/* Host-side preview renderer for the launcher.
 *
 * Mocks the nova-ui surface with an in-memory 1080x2340 canvas and snapshots
 * every screen to PPM, so layout changes can be checked without a device.
 *
 * Build (from tools/launcher, on Linux/WSL):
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
int nv_gesture_strip_height(void) { return 170; }
int nv_back_strip_width(void) { return 90; }
int nv_status_strip_height(void) { return 150; }
void nv_capture_region(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_gesture_kind(void) { return 0; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
int nv_read_int(const char *path, int def) { (void)path; return def; }
int nv_read_str(const char *path, char *buf, int len)
{ (void)path; if (len) buf[0] = 0; return -1; }

#define main launcher_main
#include "launcher.c"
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

}

int main(int argc, char **argv)
{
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
	/* drag & drop snapshot: app #2 hovering over dock slot 1 */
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
	bedtime = 1;
	draw_current(0); dump("lock_bedtime.ppm");
	bedtime = 0;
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

	set_item = 10;  /* Battery */
	screen = SCR_SETTING; draw_current(0); dump("setting_battery.ppm");
	set_item = 6;   /* Wi-Fi */
	screen = SCR_SETTING; draw_current(0); dump("setting_wifi.ppm");
	set_item = 5;   /* Sleep & display */
	screen = SCR_SETTING; draw_current(0); dump("setting_sleep.ppm");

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
	return 0;
}
