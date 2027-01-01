/* NovaLinux launcher - home screen, widgets, app grid, app installer */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <time.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/reboot.h>
#include <net/if.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <math.h>
#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "icons/nova_icons.h"
#include "icons/nova_app_icons.h"
#include "media/nova-media.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "vendor/stb_image_write.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "vendor/stb_image.h"

#define CONF_FILE   "/etc/nova-ui.conf"
#define APPS_DIR    "/opt/apps"
#define TASK_LOG    "/tmp/nova-task.log"
#define SD_MNT      "/mnt/sdcard"
#define SD_DEV      "/dev/mmcblk1"
#define STATE_DIR   "/opt/state"
#define BRIGHT_FILE STATE_DIR "/brightness"
#define DND_FILE    STATE_DIR "/dnd"
#define TORCH_FILE  STATE_DIR "/torch"
#define AIR_FILE    STATE_DIR "/airplane"
#define USB_MODE_FILE STATE_DIR "/usb_mode"
#define USB_SCRIPT  "/usr/bin/usb-mode"
#ifndef NOVA_WALLPAPER_FILE
#define NOVA_WALLPAPER_FILE "/usr/share/wallpapers/nova.jpg"
#endif

/* USB data modes, in the order shown by the "Use USB for" sheet */
enum { USB_CHARGE, USB_MTP, USB_TETHER, USB_MODES };

#define MAX_APPS    48
#define MAX_STORE   64
#define LOG_LINES   8

/* extra palette for the home screen (matches the launcher mockup) */
#define NV_MAGENTA  0xe040fb
#define NV_PURPLE   0x7c4dff
#define NV_CYAN     0x00e5ff
#define NV_ORANGE   0xff9100
#define NV_GREEN    0x00e676
#define NV_PINK     0xff4081
#define NV_SKY      0x40c4ff

static void layout_init(void);
static void files_open(void);
static void files_open_at(const char *p);
static void scan_music(void);
static void sheet_open_app(int ai);
static void brightness_from_y(int y, int persist);
static void quick_slider(int x, int y, int persist);
static void browser_go(void);
static void browser_open(void);
static void ai_send(void);
static void browser_load(const char *path);
static void launch_anim(uint32_t col, const char *icon);
static void debug_frame(void);
static void screenshot_request(void);
static void screenshot_take(void);
static void scan_photos(void);
static void photo_unload(void);
static void shot_thumb_open(void);
static void kb_close(void);
static int tap_x, tap_y;           /* last tap, used as the launch origin */

enum { SCR_HOME, SCR_BUSY, SCR_CONFIRM, SCR_RESULT, SCR_LOCK, SCR_QUICK, SCR_RECENTS, SCR_FILES, SCR_VIEW, SCR_SETTING, SCR_PROMPT, SCR_APPINFO, SCR_SETTINGS, SCR_WIFI, SCR_BROWSER, SCR_MUSIC, SCR_PLAYER, SCR_DRIVES, SCR_ASSIST, SCR_GALLERY, SCR_PHOTO, SCR_OOBE };
enum { TASK_NONE, TASK_INSTALL, TASK_UNINSTALL, TASK_SCAN, TASK_WIFI, TASK_FETCH, TASK_SD };

struct app {
	char id[32], name[64], exec[192], icon[4];
};

static struct app apps[MAX_APPS];
static int napps;

static int screen = SCR_HOME;
static int space;                 /* home pager: 0 dashboard, 1 apps */
static int apps_off;              /* apps grid: first visible row */
static time_t bar_reveal;          /* hidden status bar temporarily shown */

/* sleep: power saving (screen off / deep sleep) and bedtime mode */
static int screen_timeout = 60;   /* seconds, 0 = never */
static int deep_sleep;           /* suspend after the screen has been off */
static int bedtime;              /* user wind-down mode */
static time_t last_input;
static int screen_off;
static time_t off_since;
static int deep_done;

/* browser state (edited through the on-screen keyboard) */
static char url_text[128] = "about:nova";
/* assistant input (edited through the on-screen keyboard) */
static char ai_input[128];
static int confirm_focus;          /* 0 reboot, 1 poweroff, 2 cancel */
static int guest_mode;             /* started by nova-shell for one screen */
static int guest_screen = SCR_HOME; /* screen this handoff opened */
static int result_ok;
static char result_msg[256];
static char task_log[8192];

static pid_t task_pid;
static int task_type = TASK_NONE;
static int task_done;
static char task_label[64];

static char store_base[256] = "http://192.168.42.2:8000/apps";
static int brightness = 4095;
static int need_redraw = 1;
static time_t next_tick;

/* gesture navigation state: recent apps */
#define MAX_RECENT 6
static char recent_ids[MAX_RECENT][32];
static int nrecent;

static int wifi_avail, bt_avail;
static int usb_sheet;              /* "Use USB for" sheet on top of the UI */
static int usb_pending;            /* cable arrived while locked/screen off */
static int usb_seen;               /* cable present at the last poll */
static int usb_mode = USB_TETHER;  /* persisted choice, default matches init */
static int kb_open;                /* on-screen keyboard visible */

/* OOBE (first-boot setup) state; steps below */
static int oobe_active;
static int ob_step;
static int ob_lang, ob_region, ob_layout, ob_tzi;
static int ob_priv_on[4];
static char ob_pin[5], ob_first[5];
static int ob_len, ob_stage;

/* lock screen PIN: sha256 hex of the 4-digit code */
static char pin_stored[65];
static char lock_pin[4];
static int lock_len;
static time_t lock_bad;
static int st_wifi, st_bt, st_dnd, st_torch, st_air;
static char qmsg[128];
static time_t qmsg_until;

/* Wi-Fi state read back from the driver/supplicant */
static int wifi_link, wifi_sig;
static char wifi_ssid[33], wifi_ip[32];
static time_t wifi_seen;

/* scan results (wpa_cli scan_results, deduplicated per SSID) */
#define MAX_WNET 32
struct wnet {
	char ssid[33];
	char flags[48];
	int freq, sig, saved;
};
static struct wnet wnets[MAX_WNET];
static int nwnets, wifi_off;
static int wnet_sel = -1;

static void wifi_refresh(void);
static void wifi_parse_scan(void);

/* ---------- small state store on userdata ---------- */
static int state_get(const char *path, int def)
{
	FILE *f = fopen(path, "r");
	if (!f) return def;
	int v = def;
	if (fscanf(f, "%d", &v) != 1) v = def;
	fclose(f);
	return v;
}

static void state_set(const char *path, int v)
{
	mkdir(STATE_DIR, 0755);
	FILE *f = fopen(path, "w");
	if (!f) return;
	fprintf(f, "%d\n", v);
	fclose(f);
}

static void toast(const char *msg)
{
	snprintf(qmsg, sizeof(qmsg), "%s", msg);
	qmsg_until = time(NULL) + 4;
}

static int64_t wall_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int net_iface_up(const char *name)
{
	char p[96], s[24];
	snprintf(p, sizeof(p), "/sys/class/net/%s/operstate", name);
	if (access(p, F_OK) != 0) return -1;
	if (nv_read_str(p, s, sizeof(s)) != 0) return 0;
	return strncmp(s, "up", 2) == 0;
}

static void refresh_toggles(void)
{
	wifi_avail = bt_avail = 0;
	st_wifi = 0;
	for (int i = 0; i < 4; i++) {
		char n[16];
		snprintf(n, sizeof(n), "wlan%d", i);
		int up = net_iface_up(n);
		if (up < 0) continue;
		wifi_avail = 1;
		if (up) st_wifi = 1;
	}
	bt_avail = access("/sys/class/bluetooth/hci0", F_OK) == 0;	st_bt = bt_avail && net_iface_up("bt-pan") > 0;
	st_dnd = state_get(DND_FILE, 0);
	st_torch = state_get(TORCH_FILE, 0);
	st_air = state_get(AIR_FILE, 0);
}

static void set_brightness_ex(int v, int persist)
{
	if (v < 256) v = 256;
	if (v > 4095) v = 4095;
	if (v != brightness) {
		brightness = v;
		nv_backlight(v);
	}
	if (persist)
		state_set(BRIGHT_FILE, brightness);
}

static void set_brightness(int v)
{
	set_brightness_ex(v, 1);
}

/* bedtime mode: dim the screen, force DND, remember the old brightness */
static void bedtime_set(int on)
{
	bedtime = on;
	state_set(STATE_DIR "/bedtime", on);
	if (on) {
		state_set(STATE_DIR "/bright_saved", brightness);
		state_set(DND_FILE, 1);
		set_brightness(800);
	} else {
		int b = state_get(STATE_DIR "/bright_saved", 0);
		if (b >= 256)
			set_brightness(b);
	}
	refresh_toggles();
	need_redraw = 1;
}

static void torch_set(int on)
{
	static const char *leds[] = {
		"/sys/class/leds/led:torch_0/brightness",
		"/sys/class/leds/led:torch_1/brightness", NULL };
	const char *val = on ? "900" : "0";
	int wrote = 0;
	for (int i = 0; leds[i]; i++) {
		int f = open(leds[i], O_WRONLY);
		if (f < 0) continue;
		if (write(f, val, strlen(val)) > 0) wrote = 1;
		close(f);
	}
	state_set(TORCH_FILE, on);
	st_torch = on;
	if (!wrote) toast("Torch LED not available");
}

/* Haptic feedback through qpnp-vibrator-ldo.  The LED "brightness" node of
 * this driver is a no-op; duration + activate is the real interface. */
static int haptics = 1;
static int cpu_mode = -1;   /* -1 leave kernel default, 0 balanced, 1 perf, 2 saver */

static void haptic(int ms)
{
	if (!haptics || ms <= 0)
		return;
	char b[16];
	snprintf(b, sizeof(b), "%d", ms);
	int f = open("/sys/class/leds/vibrator/duration", O_WRONLY);
	if (f < 0)
		return;
	if (write(f, b, strlen(b)) < 0) {
		close(f);
		return;
	}
	close(f);
	f = open("/sys/class/leds/vibrator/activate", O_WRONLY);
	if (f < 0)
		return;
	(void)!write(f, "1", 1);
	close(f);
}

static void hw_write(const char *path, const char *val)
{
	int f = open(path, O_WRONLY);
	if (f < 0)
		return;
	(void)!write(f, val, strlen(val));
	close(f);
}

/* Powersave keeps the little cluster low; balanced uses schedutil on both
 * clusters; performance pins the maximum OPP.  The GPU follows the same
 * choice through devfreq. */
static void cpu_mode_set(const char *gov)
{
	char p[128];
	for (int c = 0; c < 8; c++) {
		snprintf(p, sizeof(p),
			 "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c);
		hw_write(p, gov);
	}
	hw_write("/sys/class/kgsl/kgsl-3d0/devfreq/governor",
		 !strcmp(gov, "performance") ? "performance" : "msm-adreno-tz");
}

/* ---------- config ---------- */
static void load_conf(void)
{
	FILE *f = fopen(CONF_FILE, "r");
	if (!f) return;
	char line[512];
	while (fgets(line, sizeof(line), f)) {
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq++ = 0;
		char *nl = strchr(eq, '\n');
		if (nl) *nl = 0;
		if (!strcmp(line, "STORE_BASE"))
			snprintf(store_base, sizeof(store_base), "%s", eq);
	}
	fclose(f);
}

/* ---------- system data ---------- */
struct sysinfo_ui {
	int bat_cap, bat_mv, bat_temp;
	int bat_est;                 /* OCV estimate, -1 = unknown */
	char bat_status[24];
	int mem_total_kb, mem_free_kb;
	int cpu_pct;
	char net_if[16], net_ip[32], net_state[24];
	int uptime_s;
};

/* Li-ion open-circuit estimate: the QG coulomb counter never learns without
 * a charger driver (charge_done stays 0), so 14% can coexist with 4.4 V. */
static struct sysinfo_ui si;

static int ocv_percent(int mv)
{
	static const short t[][2] = {
		{ 3350, 0 }, { 3500, 10 }, { 3650, 25 }, { 3750, 40 }, { 3850, 60 },
		{ 3950, 75 }, { 4050, 85 }, { 4150, 95 }, { 4250, 100 },
	};
	if (mv <= t[0][0])
		return 0;
	for (int i = 1; i < 9; i++)
		if (mv <= t[i][0])
			return t[i - 1][1] + (mv - t[i - 1][0]) *
			       (t[i][1] - t[i - 1][1]) / (t[i][0] - t[i - 1][0]);
	return 100;
}

/* display percentage: reported gauge unless it disagrees with the voltage */
static int bat_display(void)
{
	if (si.bat_cap < 0)
		return si.bat_cap;
	if (si.bat_est <= 0)
		return si.bat_cap;
	int d = si.bat_est - si.bat_cap;
	if (d < 0) d = -d;
	return d < 20 ? si.bat_cap : si.bat_est;
}

static int bat_estimated(void)
{
	return si.bat_cap >= 0 && si.bat_est > 0 && bat_display() != si.bat_cap;
}

static void net_info(void)
{
	static const char *cands[] = { "usb0", "rndis0", "usb1", NULL };
	si.net_if[0] = 0; si.net_ip[0] = 0; si.net_state[0] = 0;
	for (int i = 0; cands[i]; i++) {
		char p[64];
		snprintf(p, sizeof(p), "/sys/class/net/%s/operstate", cands[i]);
		if (access(p, R_OK) != 0) continue;
		snprintf(si.net_if, sizeof(si.net_if), "%s", cands[i]);
		nv_read_str(p, si.net_state, sizeof(si.net_state));
		int s = socket(AF_INET, SOCK_DGRAM, 0);
		if (s >= 0) {
			struct ifreq ifr;
			memset(&ifr, 0, sizeof(ifr));
			snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", cands[i]);
			if (ioctl(s, SIOCGIFADDR, &ifr) == 0) {
				struct sockaddr_in *sa = (struct sockaddr_in *)&ifr.ifr_addr;
				inet_ntop(AF_INET, &sa->sin_addr, si.net_ip, sizeof(si.net_ip));
			}
			close(s);
		}
		break;
	}
}

static void sys_refresh(void)
{
	static unsigned long long cpu_total_prev, cpu_idle_prev;

	si.bat_cap = nv_batt_capacity();
	si.bat_mv = nv_read_int("/sys/class/power_supply/battery/voltage_now", 0) / 1000;
	si.bat_est = si.bat_mv > 0 ? ocv_percent(si.bat_mv) : -1;
	si.bat_temp = nv_read_int("/sys/class/power_supply/battery/temp", 0) / 10;
	nv_read_str("/sys/class/power_supply/battery/status", si.bat_status, sizeof(si.bat_status));

	FILE *f = fopen("/proc/stat", "r");
	if (f) {
		unsigned long long u = 0, n = 0, s = 0, i = 0, io = 0, ir = 0, sr = 0, st = 0;
		char line[256];
		if (fgets(line, sizeof(line), f) &&
		    sscanf(line + 5, "%llu %llu %llu %llu %llu %llu %llu %llu",
			   &u, &n, &s, &i, &io, &ir, &sr, &st) >= 4) {
			unsigned long long total = u + n + s + i + io + ir + sr + st;
			unsigned long long idle = i + io;
			if (cpu_total_prev && total > cpu_total_prev) {
				unsigned long long dt = total - cpu_total_prev;
				unsigned long long di = idle - cpu_idle_prev;
				si.cpu_pct = (int)((dt - di) * 100 / dt);
			}
			cpu_total_prev = total;
			cpu_idle_prev = idle;
		}
		fclose(f);
	}

	f = fopen("/proc/meminfo", "r");
	si.mem_total_kb = si.mem_free_kb = 0;
	if (f) {
		char line[128];
		while (fgets(line, sizeof(line), f)) {
			if (!strncmp(line, "MemTotal:", 9)) sscanf(line + 9, "%d", &si.mem_total_kb);
			else if (!strncmp(line, "MemAvailable:", 13)) sscanf(line + 13, "%d", &si.mem_free_kb);
			if (si.mem_total_kb && si.mem_free_kb) break;
		}
		fclose(f);
	}
	f = fopen("/proc/uptime", "r");
	if (f) { float up = 0; if (fscanf(f, "%f", &up) == 1) si.uptime_s = (int)up; fclose(f); }
	refresh_toggles();   /* wlan0/hci0 may appear after boot (firmware load) */
	net_info();
	wifi_refresh();
}

/* ---------- app registry ---------- */
static int app_cmp(const void *a, const void *b)
{
	return strcmp(((const struct app *)a)->name, ((const struct app *)b)->name);
}

static void scan_apps(void)
{
	napps = 0;
	DIR *d = opendir(APPS_DIR);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) && napps < MAX_APPS) {
		if (de->d_name[0] == '.') continue;
		char conf[512];
		snprintf(conf, sizeof(conf), "%s/%s/app.conf", APPS_DIR, de->d_name);
		FILE *f = fopen(conf, "r");
		if (!f) continue;
		struct app *a = &apps[napps];
		memset(a, 0, sizeof(*a));
		snprintf(a->id, sizeof(a->id), "%s", de->d_name);
		snprintf(a->name, sizeof(a->name), "%s", de->d_name);
		snprintf(a->exec, sizeof(a->exec), "run");
		snprintf(a->icon, sizeof(a->icon), "%c", de->d_name[0] >= 'a' && de->d_name[0] <= 'z' ? de->d_name[0] - 32 : de->d_name[0]);
		char line[256];
		while (fgets(line, sizeof(line), f)) {
			char *eq = strchr(line, '=');
			if (!eq) continue;
			*eq++ = 0;
			char *nl = strchr(eq, '\n');
			if (nl) *nl = 0;
			if (!strcmp(line, "NAME")) snprintf(a->name, sizeof(a->name), "%s", eq);
			else if (!strcmp(line, "EXEC")) snprintf(a->exec, sizeof(a->exec), "%s", eq);
			else if (!strcmp(line, "ICON") && eq[0]) snprintf(a->icon, sizeof(a->icon), "%c", eq[0]);
		}
		fclose(f);
		napps++;
	}
	closedir(d);
	qsort(apps, napps, sizeof(apps[0]), app_cmp);
}

static const uint32_t app_colors[] = {
	NV_PURPLE, NV_BLUE, NV_MAGENTA, NV_GREEN, NV_ORANGE,
	NV_CYAN, NV_PINK, 0x2bb095, 0x4db6ac, 0xba68c8
};

/* pick an app glyph from the app name; "apps" is the fallback */
static const char *app_icon_name(const char *name)
{
	char low[64];
	int i = 0;
	for (; name[i] && i < 63; i++) {
		char c = name[i];
		low[i] = (c >= 'A' && c <= 'Z') ? c + 32 : c;
	}
	low[i] = 0;
	static const struct { const char *key, *icon; } map[] = {
		{ "file", "files" }, { "camera", "camera" }, { "gallery", "gallery" },
		{ "photo", "gallery" }, { "music", "music" }, { "player", "music" },
		{ "terminal", "terminal" }, { "shell", "terminal" },
		{ "setting", "settings" }, { "clock", "clock" }, { "note", "notes" },
		{ "map", "maps" }, { "mail", "mail" }, { "calc", "calc" },
		{ "weather", "weather" }, { "store", "store" },
	};
	for (size_t k = 0; k < sizeof(map) / sizeof(map[0]); k++)
		if (strstr(low, map[k].key))
			return map[k].icon;
	return "apps";
}

/* ---------- background task ---------- */
static void read_task_log(void)
{
	FILE *f = fopen(TASK_LOG, "r");
	if (!f) { task_log[0] = 0; return; }
	size_t n = fread(task_log, 1, sizeof(task_log) - 1, f);
	task_log[n] = 0;
	fclose(f);
}

static void start_task(const char *cmd, int type)
{
	int f = open(TASK_LOG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	pid_t p = fork();
	if (p == 0) {
		if (f >= 0) { dup2(f, 1); dup2(f, 2); close(f); }
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (f >= 0) close(f);
	task_pid = p;
	task_type = type;
	task_done = 0;
	task_log[0] = 0;
}

static void poll_task(void)
{
	if (task_pid <= 0 || task_done)
		return;
	int st = 0;
	if (waitpid(task_pid, &st, WNOHANG) == task_pid) {
		task_done = 1;
		task_pid = 0;
		read_task_log();
		if (task_type == TASK_INSTALL) {
			scan_apps();
			if (strstr(task_log, "INSTALL-OK")) {
				result_ok = 1;
				snprintf(result_msg, sizeof(result_msg), "Installed %s",
					 task_label[0] ? task_label : "app");
			} else {
				result_ok = 0;
				snprintf(result_msg, sizeof(result_msg), "Install failed");
			}
			screen = SCR_RESULT;
		} else if (task_type == TASK_UNINSTALL) {
			scan_apps();
			if (strstr(task_log, "INSTALL-OK")) {
				result_ok = 1;
				snprintf(result_msg, sizeof(result_msg), "Uninstalled %s",
					 task_label[0] ? task_label : "app");
			} else {
				result_ok = 0;
				snprintf(result_msg, sizeof(result_msg), "Uninstall failed");
			}
			screen = SCR_RESULT;
		} else if (task_type == TASK_FETCH) {
			if (strstr(task_log, "INSTALL-OK")) {
				browser_load("/tmp/page.html");
				screen = SCR_BROWSER;
			} else {
				result_ok = 0;
				snprintf(result_msg, sizeof(result_msg), "Cannot open %s",
					 url_text);
				screen = SCR_RESULT;
			}
		} else if (task_type == TASK_SCAN) {
			wifi_parse_scan();
			wifi_seen = 0;
			screen = SCR_WIFI;
		} else if (task_type == TASK_WIFI) {
			char msg[96];
			wifi_seen = 0;
			if (strstr(task_log, "WIFI-OK"))
				snprintf(msg, sizeof(msg), "Connected to %s", task_label);
			else
				snprintf(msg, sizeof(msg), "Could not join %s", task_label);
			toast(msg);
			screen = SCR_WIFI;
		} else if (task_type == TASK_SD) {
			if (strstr(task_log, "SD-OK")) {
				files_open_at(SD_MNT);
			} else {
				toast("Cannot mount SD card");
				screen = SCR_FILES;
			}
		}
		need_redraw = 1;
	}
}

/* ---------- actions ---------- */

static void recent_push(const char *id){
	int at = -1;
	for (int i = 0; i < nrecent; i++)
		if (!strcmp(recent_ids[i], id)) { at = i; break; }
	if (at > 0) {
		char tmp[32];
		memcpy(tmp, recent_ids[at], sizeof(tmp));
		memmove(recent_ids[1], recent_ids[0], sizeof(recent_ids[0]) * (size_t)at);
		memcpy(recent_ids[0], tmp, sizeof(tmp));
		return;
	}
	if (at == 0) return;
	int last = nrecent < MAX_RECENT ? nrecent : MAX_RECENT - 1;
	if (nrecent < MAX_RECENT) nrecent++;
	memmove(recent_ids[1], recent_ids[0], sizeof(recent_ids[0]) * (size_t)last);
	snprintf(recent_ids[0], sizeof(recent_ids[0]), "%s", id);
}

static void recent_remove(const char *id)
{
	for (int i = 0; i < nrecent; i++)
		if (!strcmp(recent_ids[i], id)) {
			for (int j = i; j < nrecent - 1; j++)
				memcpy(recent_ids[j], recent_ids[j + 1], sizeof(recent_ids[0]));
			nrecent--;
			return;
		}
}

static int app_index(const char *id)
{
	for (int i = 0; i < napps; i++)
		if (!strcmp(apps[i].id, id)) return i;
	return -1;
}

/* hand the display to a child program, then take it back */
static void run_program(const char *path, const char *arg, const char *dir)
{
	nv_ui_release();
	pid_t p = fork();
	if (p == 0) {
		setsid();
		if (dir && chdir(dir) != 0) {
			/* keep the current directory */
		}
		if (arg)
			execl(path, path, arg, (char *)NULL);
		else
			execl(path, path, (char *)NULL);
		_exit(127);
	}
	if (p > 0) {
		int st;
		waitpid(p, &st, 0);
	}
	/* an app can ask where to land next (swipe up -> home, up+hold -> recents) */
	char nx[16] = "";
	nv_read_str(STATE_DIR "/after_app", nx, sizeof(nx));
	unlink(STATE_DIR "/after_app");
	scan_apps();
	nv_ui_init();   /* re-acquire DRM master and modeset */
	layout_init();
	nv_backlight(brightness);
	if (!strcmp(nx, "recents"))
		screen = SCR_RECENTS;
	else
		screen = SCR_HOME;   /* an app always lands back on the launcher */
	need_redraw = 1;
}

static void launch_app(int i)
{
	if (i < 0 || i >= napps)
		return;
	char path[320], dir[256];
	snprintf(dir, sizeof(dir), "%s/%s", APPS_DIR, apps[i].id);
	if (apps[i].exec[0] == '/')
		snprintf(path, sizeof(path), "%s", apps[i].exec);
	else
		snprintf(path, sizeof(path), "%s/%s", dir, apps[i].exec);
	if (access(path, X_OK) != 0) {
		screen = SCR_RESULT;
		result_ok = 0;
		snprintf(result_msg, sizeof(result_msg), "%s: executable missing", apps[i].name);
		need_redraw = 1;
		return;
	}
	recent_push(apps[i].id);
	launch_anim(app_colors[i % 10], app_icon_name(apps[i].name));
	run_program(path, NULL, dir);
}

/* ---------- drawing helpers ---------- */
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

/* ---------- layout grid ----------
 * Reference: mobile 4-column grid with 16 dp margin and gutter, a 24 dp
 * status bar, 56 dp app bar and bottom navigation bar, and a 24 dp home
 * indicator zone. 1 dp = W() / 360 px (3 px on the 1080 px panel). */
static int ui_u = 3;      /* px per dp */
static int margin = 48;   /* 16 dp */
static int gutter = 48;   /* 16 dp */
static int col_w = 210;   /* one of the 4 columns */
static int sb_h = 72;     /* status bar, 24 dp */
static int appbar_h;     /* app bar, 56 dp */
static int nav_h;        /* bottom navigation bar, 56 dp */
static int ind_h;        /* home indicator zone, 24 dp */

static int dp(int v) { return v * ui_u; }

/* the panel is 1080x2340; when rotated, W/H swap and the UI reflows */
static int land(void) { return W() > H(); }

static void layout_init(void)
{
	int w = nv_fb()->w > 0 ? nv_fb()->w : 1080;
	int h = nv_fb()->h > 0 ? nv_fb()->h : 2340;
	int short_side = w < h ? w : h;
	ui_u = short_side / 360;
	if (ui_u < 1) ui_u = 1;
	margin = dp(16);
	gutter = dp(16);
	col_w = (w - 2 * margin - 3 * gutter) / 4;
	sb_h = dp(24);
	appbar_h = dp(56);
	nav_h = dp(56);
	ind_h = dp(24);
}

/* x of column i, and the width spanned by n adjacent columns */
static int col_x(int i) { return margin + i * (col_w + gutter); }
static int col_span(int n) { return n * col_w + (n - 1) * gutter; }
static int nav_y(void) { return H() - ind_h - nav_h; }
static int body_y(void) { return sb_h + appbar_h; }
static int body_bottom(void) { return nav_y() - dp(16); }

/* transient message near the bottom of a screen */
static void draw_toast(int y)
{
	if (qmsg[0] && time(NULL) < qmsg_until)
		nv_text_center(y, 2, NV_WARN, qmsg);
	else
		qmsg[0] = 0;
}


/* QEAFIVELS panel: 1 dp outline + rounded surface */
static void panel(int x, int y, int w, int h, uint32_t bg, uint32_t bd)
{
	int r = dp(14);
	nv_rrect_outline(x, y, w, h, r, dp(1), bd ? bd : NV_BORDER);
	nv_rrect(x + dp(1), y + dp(1), w - dp(2), h - dp(2),
		 r > dp(1) ? r - dp(1) : 0, bg);
}

/* filled circle (Bresenham spans); used for the iOS-style control center */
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

/* ---------- shapes, gradients and small icons ---------- */

static int isqrt_i(int v)
{
	if (v <= 0) return 0;
	int r = v;
	for (int i = 0; i < 12 && r > 1; i++) {
		int nr = (r + v / r) / 2;
		if (nr >= r) break;
		r = nr;
	}
	while (r * r > v) r--;
	while ((r + 1) * (r + 1) <= v) r++;
	return r;
}

static uint32_t lerp_color(uint32_t a, uint32_t b, int t, int n)
{
	if (n <= 0) n = 1;
	int ar = (a >> 16) & 0xff, ag = (a >> 8) & 0xff, ab = a & 0xff;
	int br = (b >> 16) & 0xff, bg = (b >> 8) & 0xff, bb = b & 0xff;
	int r = ar + (br - ar) * t / n;
	int g = ag + (bg - ag) * t / n;
	int bl = ab + (bb - ab) * t / n;
	return (uint32_t)((r & 0xff) << 16 | (g & 0xff) << 8 | (bl & 0xff));
}

/* filled rounded rectangle (corner radius r) */
static void rrect(int x, int y, int w, int h, int r, uint32_t col)
{
	if (r * 2 > w) r = w / 2;
	if (r * 2 > h) r = h / 2;
	if (r < 1) { nv_fill(x, y, w, h, col); return; }
	nv_fill(x + r, y, w - 2 * r, h, col);
	nv_fill(x, y + r, r, h - 2 * r, col);
	nv_fill(x + w - r, y + r, r, h - 2 * r, col);
	disc(x + r, y + r, r, col);
	disc(x + w - r - 1, y + r, r, col);
	disc(x + r, y + h - r - 1, r, col);
	disc(x + w - r - 1, y + h - r - 1, r, col);
}

/* rounded rectangle filled with a vertical gradient c1 -> c2 */
static void grad_rrect(int x, int y, int w, int h, int r, uint32_t c1, uint32_t c2)
{
	for (int j = 0; j < h; j++) {
		int inset = 0;
		int d = j < r ? r - j : (j >= h - r ? j - (h - r) + 1 : 0);
		if (d > 0)
			inset = r - isqrt_i(r * r - d * d);
		nv_fill(x + inset, y + j, w - 2 * inset, 1, lerp_color(c1, c2, j, h));
	}
}

/* card: flat themed surface with a hairline outline. The per-widget
 * gradient arguments are kept for call compatibility but the Fluent
 * Minimal look uses neutral surfaces and lets the icon carry the hue. */
static void card(int x, int y, int w, int h, int r, uint32_t c1, uint32_t c2)
{
	(void)c1;
	(void)c2;
	r = dp(20);
	nv_rrect_outline(x, y, w, h, r, dp(1), NV_BORDER);
	nv_rrect(x + dp(1), y + dp(1), w - dp(2), h - dp(2),
		 r > dp(1) ? r - dp(1) : 0, NV_PANEL);
}

/* horizontal progress bar */
static void bar(int x, int y, int w, int h, int pct, uint32_t col)
{
	rrect(x, y, w, h, h / 2, NV_PANEL2);
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	int fw = w * pct / 100;
	if (fw >= h)
		rrect(x, y, fw, h, h / 2, col);
}

/* clockwise arc starting at 12 o'clock, thick px wide, pct of the circle */
static void arc_ring(int cx, int cy, int r, int thick, int pct, uint32_t col)
{
	if (pct <= 0) return;
	if (pct > 100) pct = 100;
	const int cosd = 4076, sind = 401;  /* Q12 cos/sin of 360/64 degrees */
	int steps = 64 * pct / 100;
	int x = 0, y = -r;
	for (int i = 0; i < steps; i++) {
		int nx = (x * cosd - y * sind) >> 12;
		int ny = (x * sind + y * cosd) >> 12;
		nv_fill(cx + (x + nx) / 2 - thick / 2, cy + (y + ny) / 2 - thick / 2,
			thick, thick, col);
		x = nx;
		y = ny;
	}
}

/* gauge: annulus background + progress arc + value text */
static void gauge(int cx, int cy, int d, int pct, uint32_t col, const char *val)
{
	int r = d / 2, thick = d / 12;
	if (thick < 6) thick = 6;
	disc(cx, cy, r, NV_PANEL2);
	disc(cx, cy, r - thick, NV_BG);
	arc_ring(cx, cy, r - thick / 2, thick, pct, col);
	int ts = 3;
	if (nv_textw(ts, val) > d - thick * 2) ts = 2;
	nv_text(cx - nv_textw(ts, val) / 2, cy - 8 * ts, ts, NV_TEXT, val);
}

/* pixel icon from the VPEPixel set (icons/nova_icons.h): the mask is
 * painted in `col`, so one glyph works on any background */
static const unsigned short *icon_px(const char *name)
{
	for (size_t i = 0; i < sizeof(nova_icons) / sizeof(nova_icons[0]); i++)
		if (!strcmp(nova_icons[i].name, name))
			return nova_icons[i].px;
	return ic_apps;
}

static int icon_find(const char *name)
{
	for (size_t i = 0; i < sizeof(nova_icons) / sizeof(nova_icons[0]); i++)
		if (!strcmp(nova_icons[i].name, name))
			return 1;
	return 0;
}

static void icon_blit(int x, int y, const char *name, int scale, uint32_t col)
{
	const unsigned short *px = icon_px(name);
	if (scale < 1) scale = 1;
	for (int j = 0; j < NOVA_ICON_H; j++)
		for (int i = 0; i < NOVA_ICON_W; i++) {
			if (px[j * NOVA_ICON_W + i] == NOVA_ICON_KEY)
				continue;
			nv_fill(x + i * scale, y + j * scale, scale, scale, col);
		}
}

/* largest integer scale that fits, glyph centered in the box */
static void icon_center(int x, int y, int w, int h, const char *name, uint32_t col)
{
	int scale = (w < h ? w : h) / NOVA_ICON_W;
	if (scale < 1) scale = 1;
	int gw = NOVA_ICON_W * scale, gh = NOVA_ICON_H * scale;
	icon_blit(x + (w - gw) / 2, y + (h - gh) / 2, name, scale, col);
}

/* ---------- vector app glyphs ----------
 * Drawn in a normalised 100x100 box so they stay smooth at any tile size.
 * `bg` is the tile colour under the glyph, used for cut-outs. */

struct vg {
	int x, y, s;      /* box origin and size in px */
	uint32_t c, bg;   /* ink and background */
};

static int vp(const struct vg *g, int p) { return g->s * p / 100; }

static void vr(const struct vg *g, int x, int y, int w, int h)
{
	nv_fill(g->x + vp(g, x), g->y + vp(g, y), vp(g, w), vp(g, h), g->c);
}

static void vrb(const struct vg *g, int x, int y, int w, int h)
{
	nv_fill(g->x + vp(g, x), g->y + vp(g, y), vp(g, w), vp(g, h), g->bg);
}

static void vd(const struct vg *g, int cx, int cy, int r)
{
	disc(g->x + vp(g, cx), g->y + vp(g, cy), vp(g, r), g->c);
}

static void vdb(const struct vg *g, int cx, int cy, int r)
{
	disc(g->x + vp(g, cx), g->y + vp(g, cy), vp(g, r), g->bg);
}

static void vrr(const struct vg *g, int x, int y, int w, int h, int r)
{
	rrect(g->x + vp(g, x), g->y + vp(g, y), vp(g, w), vp(g, h), vp(g, r), g->c);
}

static void vrrb(const struct vg *g, int x, int y, int w, int h, int r)
{
	rrect(g->x + vp(g, x), g->y + vp(g, y), vp(g, w), vp(g, h), vp(g, r), g->bg);
}

/* diagonal stroke from (x0,y0) to (x1,y1), thickness t (box units) */
static void vline(const struct vg *g, int x0, int y0, int x1, int y1, int t)
{
	int steps = 48;
	int tt = vp(g, t);
	if (tt < 1) tt = 1;
	for (int i = 0; i <= steps; i++) {
		int x = x0 + (x1 - x0) * i / steps;
		int y = y0 + (y1 - y0) * i / steps;
		nv_fill(g->x + vp(g, x) - tt / 2, g->y + vp(g, y) - tt / 2,
			tt, tt, g->c);
	}
}

static void app_glyph(const struct vg *g, const char *name)
{
	if (!strcmp(name, "files")) {
		vrr(g, 10, 22, 40, 16, 6);
		vrr(g, 10, 32, 80, 50, 10);
		vrb(g, 18, 44, 64, 8);
	} else if (!strcmp(name, "camera")) {
		vrr(g, 8, 30, 84, 50, 12);
		vrr(g, 34, 20, 32, 14, 6);
		vd(g, 50, 55, 18); vdb(g, 50, 55, 12); vd(g, 50, 55, 8);
		vr(g, 74, 38, 8, 6);
	} else if (!strcmp(name, "gallery")) {
		vrr(g, 10, 14, 80, 72, 8);
		vrrb(g, 16, 20, 68, 60, 4);
		vd(g, 34, 34, 8);
		vr(g, 20, 62, 26, 8); vr(g, 28, 54, 26, 8);
		vr(g, 36, 46, 26, 8); vr(g, 44, 38, 24, 8);
	} else if (!strcmp(name, "music")) {
		vr(g, 56, 16, 8, 48);
		vr(g, 64, 16, 10, 22);
		vd(g, 50, 68, 12);
	} else if (!strcmp(name, "terminal")) {
		vrr(g, 8, 14, 84, 72, 10);
		vrrb(g, 14, 20, 72, 60, 6);
		vline(g, 24, 34, 38, 48, 6);
		vline(g, 38, 48, 24, 62, 6);
		vr(g, 46, 56, 20, 6);
	} else if (!strcmp(name, "settings")) {
		vd(g, 50, 50, 30); vdb(g, 50, 50, 13);
		vr(g, 44, 6, 12, 16); vr(g, 44, 78, 12, 16);
		vr(g, 6, 44, 16, 12); vr(g, 78, 44, 16, 12);
		vr(g, 18, 18, 12, 12); vr(g, 70, 18, 12, 12);
		vr(g, 18, 70, 12, 12); vr(g, 70, 70, 12, 12);
	} else if (!strcmp(name, "clock")) {
		vd(g, 50, 50, 34); vdb(g, 50, 50, 28);
		vr(g, 47, 28, 6, 24);
		vr(g, 47, 47, 22, 6);
	} else if (!strcmp(name, "notes")) {
		vrr(g, 20, 10, 60, 80, 8);
		vrb(g, 30, 24, 40, 6); vrb(g, 30, 36, 40, 6);
		vrb(g, 30, 48, 40, 6); vrb(g, 30, 60, 24, 6);
	} else if (!strcmp(name, "maps")) {
		vd(g, 50, 36, 22); vdb(g, 50, 36, 10);
		vr(g, 40, 50, 20, 12); vr(g, 44, 62, 12, 10); vr(g, 47, 72, 6, 8);
	} else if (!strcmp(name, "mail")) {
		vrr(g, 10, 22, 80, 56, 8);
		vrrb(g, 16, 28, 68, 44, 4);
		vline(g, 18, 30, 50, 54, 6);
		vline(g, 50, 54, 82, 30, 6);
	} else if (!strcmp(name, "calc")) {
		vrr(g, 22, 10, 56, 80, 10);
		vrrb(g, 30, 18, 40, 18, 3);
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++)
				vrrb(g, 30 + c * 14, 46 + r * 13, 10, 9, 2);
	} else if (!strcmp(name, "weather")) {
		vd(g, 36, 34, 16);
		vd(g, 46, 58, 18); vd(g, 64, 60, 14); vd(g, 32, 62, 12);
		vr(g, 20, 60, 56, 14);
	} else if (!strcmp(name, "apps")) {
		for (int i = 0; i < 4; i++)
			vrr(g, 18 + (i % 2) * 38, 18 + (i / 2) * 38, 26, 26, 6);
	} else if (!strcmp(name, "phone")) {
		vline(g, 30, 30, 70, 70, 16);
		vd(g, 26, 26, 16); vdb(g, 26, 26, 8);
		vd(g, 74, 74, 16); vdb(g, 74, 74, 8);
	} else if (!strcmp(name, "messages")) {
		vrr(g, 10, 20, 80, 48, 16);
		vr(g, 24, 64, 14, 8);
		vr(g, 24, 72, 8, 8);
		for (int i = 0; i < 3; i++)
			vdb(g, 32 + i * 18, 44, 5);
	} else if (!strcmp(name, "browser")) {
		vd(g, 50, 50, 34); vdb(g, 50, 50, 27);
		vr(g, 16, 47, 68, 6);
		vr(g, 47, 16, 6, 68);
	} else if (!strcmp(name, "store")) {
		vd(g, 50, 30, 17); vdb(g, 50, 30, 10);
		vrr(g, 12, 30, 76, 56, 10);
		vrb(g, 38, 52, 24, 8);
	} else if (!strcmp(name, "lock")) {
		vd(g, 50, 34, 17); vdb(g, 50, 34, 10);
		vrr(g, 20, 42, 60, 44, 10);
		vdb(g, 50, 60, 7);
		vr(g, 46, 60, 8, 14);
	} else if (!strcmp(name, "power")) {
		vd(g, 50, 52, 30); vdb(g, 50, 52, 23);
		vrb(g, 42, 6, 16, 30);
		vr(g, 44, 12, 12, 34);
	} else if (!strcmp(name, "recents")) {
		vrr(g, 22, 14, 56, 22, 8);
		vrr(g, 14, 38, 72, 22, 8);
		vrr(g, 22, 62, 56, 22, 8);
	} else if (!strcmp(name, "wifi")) {
		vline(g, 20, 44, 50, 26, 8);
		vline(g, 50, 26, 80, 44, 8);
		vline(g, 28, 58, 50, 46, 8);
		vline(g, 50, 46, 72, 58, 8);
		vd(g, 50, 68, 6);
	} else if (!strcmp(name, "signal")) {
		for (int i = 0; i < 4; i++)
			vr(g, 14 + i * 20, 70 - i * 16, 10, 22 + i * 16);
	} else if (!strcmp(name, "bluetooth")) {
		vr(g, 46, 12, 8, 76);
		vline(g, 46, 12, 66, 34, 7);
		vline(g, 66, 34, 34, 58, 7);
		vline(g, 46, 88, 66, 66, 7);
		vline(g, 66, 66, 34, 42, 7);
	} else if (!strcmp(name, "hotspot")) {
		vline(g, 26, 40, 50, 24, 7);
		vline(g, 50, 24, 74, 40, 7);
		vline(g, 32, 52, 50, 40, 7);
		vline(g, 50, 40, 68, 52, 7);
		vd(g, 50, 62, 5);
		vr(g, 46, 70, 8, 18);
	} else if (!strcmp(name, "battery")) {
		vrr(g, 8, 30, 76, 40, 8);
		vrrb(g, 14, 36, 64, 28, 4);
		vr(g, 86, 40, 8, 20);
	} else if (!strcmp(name, "chip")) {
		vrr(g, 16, 16, 68, 68, 10);
		vrrb(g, 32, 32, 36, 36, 4);
		for (int i = 0; i < 3; i++) {
			int o = 24 + i * 20;
			vr(g, o, 4, 8, 12); vr(g, o, 84, 8, 12);
			vr(g, 4, o, 12, 8); vr(g, 84, o, 12, 8);
		}
	} else if (!strcmp(name, "calendar")) {
		vrr(g, 10, 16, 80, 74, 8);
		vrrb(g, 16, 34, 68, 50, 4);
		vr(g, 10, 24, 80, 10);
		vr(g, 26, 8, 8, 16); vr(g, 66, 8, 8, 16);
	}
}

/* full-colour glossy icon from the VPEPixel app set (icons/nova_app_icons.h);
 * nearest scaling keeps the 128 px art crisp at tile sizes */
static const unsigned short *app_color_px(const char *name)
{
	for (size_t i = 0; i < sizeof(nova_app_icons) / sizeof(nova_app_icons[0]); i++)
		if (!strcmp(nova_app_icons[i].name, name))
			return nova_app_icons[i].px;
	return NULL;
}

static int app_color_blit(int x, int y, int size, const char *name)
{
	const unsigned short *px = app_color_px(name);
	if (!px || size < 8)
		return 0;
	for (int j = 0; j < size; j++) {
		const unsigned short *srow = px + (long)j * NOVA_APP_H / size * NOVA_APP_W;
		for (int i = 0; i < size; i++) {
			unsigned short c = srow[(long)i * NOVA_APP_W / size];
			if (c == NOVA_APP_KEY)
				continue;
			uint32_t r = ((c >> 11) & 0x1f) * 255 / 31;
			uint32_t g = ((c >> 5) & 0x3f) * 255 / 63;
			uint32_t b = (c & 0x1f) * 255 / 31;
			nv_fill(x + i, y + j, 1, 1, (r << 16) | (g << 8) | b);
		}
	}
	return 1;
}

/* rounded app icon: coloured tile with a vertical gradient and a smooth
 * vector glyph; apps with glossy VPEPixel art use that instead */
static void app_icon(int x, int y, int size, uint32_t col, const char *name)
{
	if (app_color_blit(x, y, size, name))
		return;
	int r = size / 5;
	int lum = (((col >> 16) & 0xff) * 299 + ((col >> 8) & 0xff) * 587 +
		   (col & 0xff) * 114) / 1000;
	uint32_t top = lerp_color(col, 0xffffff, 25, 100);
	uint32_t bot = lerp_color(col, 0x000000, 35, 100);
	struct vg g = { x, y, size, lum > 140 ? 0x101018 : 0xffffff,
			lerp_color(top, bot, 1, 2) };
	rrect(x, y, size, size, r, lerp_color(col, 0x000000, 55, 100));
	grad_rrect(x + 2, y + 2, size - 4, size - 4, r - 2, top, bot);
	app_glyph(&g, name);
}

/* zoom the app icon up to the full screen before handing over the display */
static void launch_anim(uint32_t col, const char *icon)
{
	int x0 = tap_x > 0 ? tap_x : W() / 2;
	int y0 = tap_y > 0 ? tap_y : H() / 2;
	int size = dp(40);
	int frames = 7;
	int maxs = W() > H() ? W() : H();
	for (int f = 1; f <= frames; f++) {
		int sz = size + (2 * maxs - size) * f / frames;
		int x = x0 + (W() / 2 - x0) * f / frames;
		int y = y0 + (H() / 2 - y0) * f / frames;
		nv_fill(0, 0, W(), H(), NV_BG);
		rrect(x - sz / 2, y - sz / 2, sz, sz, sz / 5, col);
		if (sz <= W())
			icon_center(x - sz / 2, y - sz / 2, sz, sz, icon, 0x14141e);
		nv_present();
	}
}

static void home_indicator(void)
{
	int w = dp(108), h = dp(4);
	int x = (W() - w) / 2, y = H() - ind_h / 2 - h / 2;
	if (h < 2) h = 2;
	disc(x + h / 2, y + h / 2, h / 2, NV_DIM);
	disc(x + w - h / 2 - 1, y + h / 2, h / 2, NV_DIM);
	nv_fill(x + h / 2, y, w - h, h, NV_DIM);
}

/* 56 dp app bar under the status bar */
static void app_bar(const char *title, const char *right)
{
	int y = sb_h;
	int ts = 4;
	nv_text_center(y + (appbar_h - 16 * ts) / 2, ts, NV_TEXT, title);
	if (right && right[0])
		nv_text_right(W() - margin, y + (appbar_h - 32) / 2, 2, NV_DIM, right);
	nv_fill(margin, y + appbar_h - 2, W() - 2 * margin, 2, NV_DIVIDER);
}

/* Material-style back arrow for app bars (56 px, Google Fonts arrow_back) */
static void draw_back_icon(int x, int y, int size, uint32_t col)
{
	int t = size / 12;
	if (t < 2) t = 2;
	int cx = x + size / 6, cy = y + size / 2;
	nv_fill(cx, cy - t / 2, size - size / 3, t, col);   /* shaft */
	int arm = size / 3;
	for (int i = 0; i < arm; i++) {                      /* chevron head */
		nv_fill(cx + i, cy - i - t, t, t, col);
		nv_fill(cx + i, cy + i, t, t, col);
	}
}

static void app_back(void)
{
	draw_back_icon(margin, sb_h + (appbar_h - 56) / 2, 56, NV_TEXT);
}

/* touch target: the left end of the app bar */
static int back_hit(int x, int y)
{
	return y >= sb_h && y < sb_h + appbar_h && x >= 0 && x < dp(56);
}

/* one dock / bottom-navigation button */
static void nav_btn(int i, int n, const char *label, uint32_t col, int active)
{
	int bw = (W() - 2 * margin - (n - 1) * gutter) / n;
	int bh = nav_h - dp(12);
	int x = margin + i * (bw + gutter);
	int y = nav_y() + (nav_h - bh) / 2;
	panel(x, y, bw, bh, NV_PANEL2, active ? col : NV_BORDER);
	int ts = 3;
	if (nv_textw(ts, label) > bw - dp(8))
		ts = 2;
	nv_text(x + (bw - nv_textw(ts, label)) / 2,
		y + (bh - 16 * ts) / 2, ts, col, label);
}

static void icon_wifi(int cx, int cy, uint32_t col)
{
	int y = cy - 25;
	nv_fill(cx - 32, y, 64, 8, col);
	nv_fill(cx - 22, y + 14, 44, 8, col);
	nv_fill(cx - 13, y + 28, 26, 8, col);
	nv_fill(cx - 4, y + 42, 8, 8, col);
}

/* signal strength bars, right-aligned at xr, centered on cy */
static void icon_signal(int xr, int cy, int bars, uint32_t col, uint32_t dim)
{
	for (int i = 0; i < 4; i++) {
		int h = 14 + 10 * i;
		int x = xr - (4 - i) * 14;
		nv_fill(x, cy + 22 - h, 8, h, i < bars ? col : dim);
	}
}

/* Fluent battery: rounded outline + proportional fill, bolt while charging.
 * Right edge of the outline is at xr. */
static void icon_battery(int xr, int y, int cap, int charging)
{
	int bw = 74, bh = 42;
	int bx = xr - bw;
	uint32_t col = charging ? NV_ACCENT :
		(cap >= 0 && cap <= 15 ? NV_DANGER : NV_TEXT);
	nv_rrect_outline(bx, y, bw, bh, dp(11), dp(2), NV_DIM);
	if (cap < 0)
		return;
	int inw = bw - dp(8);
	int fillw = inw * cap / 100;
	if (cap > 0 && fillw < dp(6))
		fillw = dp(6);
	if (fillw > 0)
		nv_rrect(bx + dp(4), y + dp(4), fillw, bh - dp(8), dp(8), col);
	if (charging)
		icon_blit(bx + (bw - NOVA_ICON_W) / 2, y + (bh - NOVA_ICON_H) / 2,
			  "bolt", 1, 0x0c1013);
}

static void trunc_txt(char *dst, size_t dlen, const char *src, int maxpx, int s)
{
	int maxc = maxpx / (8 * s);
	if (maxc < 1) maxc = 1;
	snprintf(dst, dlen, "%.*s", maxc, src);
}

/* ---------- USB data mode ("Use USB for") ----------
 * The cable leaves the gadget bound, so a PC normally enumerates RNDIS at
 * boot. Plugging in opens a sheet over the current launcher screen; the
 * choice is handed to /usr/bin/usb-mode, which rebuilds the configfs gadget
 * (RNDIS + ACM, FunctionFS MTP, or no functions) and persists the mode.
 * MTP exposes /opt/storage as a virtual tree; no block device is exported.
 */

static const char *usb_mode_name(int m)
{
	return m == USB_CHARGE ? "charge" : m == USB_MTP ? "mtp" : "tether";
}

static int usb_cable_present(void)
{
	static const char *nodes[] = {
		"/sys/class/power_supply/usb/present",
		"/sys/class/power_supply/usb/online",
		"/sys/class/power_supply/usb_charger/present",
		"/sys/class/power_supply/charger/online",
	};
	for (int i = 0; i < (int)(sizeof(nodes) / sizeof(nodes[0])); i++)
		if (access(nodes[i], R_OK) == 0 && nv_read_int(nodes[i], 0) > 0)
			return 1;
	/* charge-only leaves the UDC unbound, so the charger is the only
	 * cable signal left; a wall charger also matches (documented). */
	char st[32] = "";
	nv_read_str("/sys/class/power_supply/battery/status", st, sizeof(st));
	if (strstr(st, "Charg") || strstr(st, "Full"))
		return 1;
	DIR *d = opendir("/sys/class/udc");
	if (d) {
		struct dirent *de;
		while ((de = readdir(d))) {
			if (de->d_name[0] == '.')
				continue;
			char p[128], s[32] = "";
			snprintf(p, sizeof(p), "/sys/class/udc/%s/state", de->d_name);
			if (nv_read_str(p, s, sizeof(s)) == 0 &&
			    strncmp(s, "not attached", 12) != 0) {
				closedir(d);
				return 1;
			}
		}
		closedir(d);
	}
	return 0;
}

static void usb_mode_load(void)
{
	char b[16] = "";
	nv_read_str(USB_MODE_FILE, b, sizeof(b));
	if (!strcmp(b, "charge"))
		usb_mode = USB_CHARGE;
	else if (!strcmp(b, "mtp"))
		usb_mode = USB_MTP;
	else
		usb_mode = USB_TETHER;
}

/* fork/exec the switch script; close the display and input fds so the
 * background mtp-responder never inherits DRM master or evdev */
static void usb_mode_apply(int m)
{
	const char *name = usb_mode_name(m);
	mkdir(STATE_DIR, 0755);
	FILE *mf = fopen(USB_MODE_FILE, "w");
	if (mf) {
		fprintf(mf, "%s\n", name);
		fclose(mf);
	}
	pid_t pid = fork();
	if (pid == 0) {
		for (int fd = 3; fd < 64; fd++)
			close(fd);
		int lf = open("/tmp/usb-mode.log",
			      O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (lf >= 0) {
			dup2(lf, 1);
			dup2(lf, 2);
			if (lf > 2)
				close(lf);
		}
		execl(USB_SCRIPT, "usb-mode", name, (char *)NULL);
		_exit(127);
	}
	int ok = 0;
	if (pid > 0) {
		int st = 0;
		if (waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0)
			ok = 1;
	}
	if (ok) {
		usb_mode = m;
		char msg[48];
		snprintf(msg, sizeof(msg), "USB: %s", m == USB_CHARGE ? "Charge only" :
			 m == USB_MTP ? "File transfer (MTP)" : "USB tethering");
		toast(msg);
	} else {
		toast("USB mode switch failed");
	}
	need_redraw = 1;
}

struct usb_geo {
	int x, y, w, h, row_h, rx;
	int ry[USB_MODES];
};

static void usb_geo(struct usb_geo *g)
{
	int maxw = dp(420);
	g->w = W() - 2 * margin;
	if (g->w > maxw)
		g->w = maxw;
	g->x = (W() - g->w) / 2;
	g->row_h = dp(60);
	g->h = dp(48) + USB_MODES * g->row_h + dp(12);
	g->y = nav_y() - g->h - dp(8);
	if (g->y < sb_h)
		g->y = sb_h + dp(4);
	g->rx = g->x + g->w - dp(24);
	for (int i = 0; i < USB_MODES; i++)
		g->ry[i] = g->y + dp(48) + i * g->row_h;
}

static void draw_usb_sheet(void)
{
	static const char *names[USB_MODES] = {
		"Charge only", "File transfer", "USB tethering",
	};
	static const char *subs[USB_MODES] = {
		"No data shared with the PC",
		"Browse storage over MTP",
		"Share the USB network (SSH)",
	};
	static const char *icons[USB_MODES] = { "battery", "files", "hotspot" };
	static const uint32_t cols[USB_MODES] = { NV_GREEN, NV_ORANGE, NV_BLUE };
	struct usb_geo g;
	usb_geo(&g);

	nv_fill(g.x - dp(2), g.y - dp(2), g.w + dp(4), g.h + dp(4), NV_BG);
	panel(g.x, g.y, g.w, g.h, NV_PANEL, NV_ACCENT);
	nv_text(g.x + dp(16), g.y + dp(8), 3, NV_TEXT, "Use USB for");
	nv_text(g.x + dp(16), g.y + dp(28), 2, NV_DIM,
		"Choose what the PC can access");

	for (int i = 0; i < USB_MODES; i++) {
		int ry = g.ry[i];
		int sel = usb_mode == i;
		int rx = g.x + dp(8), rw = g.w - dp(16);
		nv_fill(rx, ry, rw, g.row_h, sel ? NV_PANEL2 : NV_PANEL);
		if (sel)
			nv_frame(rx, ry, rw, g.row_h, 2, NV_ACCENT);
		int is = dp(36);
		app_icon(g.x + dp(16), ry + (g.row_h - is) / 2, is, cols[i], icons[i]);
		int tx = g.x + dp(16) + is + dp(12);
		int tw = g.rx - tx - dp(14);
		char t[64];
		trunc_txt(t, sizeof(t), names[i], tw, 3);
		nv_text(tx, ry + dp(10), 3, NV_TEXT, t);
		trunc_txt(t, sizeof(t), subs[i], tw, 2);
		nv_text(tx, ry + dp(34), 2, NV_DIM, t);
		int cy = ry + g.row_h / 2;
		disc(g.rx, cy, dp(9), sel ? NV_ACCENT : NV_BORDER);
		disc(g.rx, cy, dp(5), NV_BG);
	}
}

static void usb_sheet_open(void)
{
	usb_mode_load();
	if (kb_open)
		kb_close();
	usb_pending = 0;
	usb_sheet = 1;
	need_redraw = 1;
}

static void usb_sheet_tap(int x, int y)
{
	struct usb_geo g;
	usb_geo(&g);
	if (x < g.x || x >= g.x + g.w || y < g.y || y >= g.y + g.h) {
		usb_sheet = 0;
		need_redraw = 1;
		return;
	}
	for (int i = 0; i < USB_MODES; i++) {
		if (y < g.ry[i] || y >= g.ry[i] + g.row_h)
			continue;
		usb_sheet = 0;
		if (i != usb_mode)
			usb_mode_apply(i);
		need_redraw = 1;
		return;
	}
}

static void usb_poll(void)
{
	static time_t usb_seen_at;
	static int usb_baseline;
	time_t now = time(NULL);
	if (now == usb_seen_at)
		return;
	usb_seen_at = now;
	int present = usb_cable_present();
	if (!usb_baseline) {
		/* cable already in at launcher start: not a plug event */
		usb_baseline = 1;
		usb_seen = present;
		return;
	}
	if (present && !usb_seen) {
		usb_seen = 1;
		if (screen_off || oobe_active || screen == SCR_LOCK ||
		    screen == SCR_BUSY)
			usb_pending = 1;
		else {
			usb_mode_load();
			usb_sheet = 1;
			need_redraw = 1;
		}
	} else if (!present) {
		usb_seen = 0;
		usb_pending = 0;
		if (usb_sheet) {
			usb_sheet = 0;
			need_redraw = 1;
		}
	}
	if (usb_pending && !screen_off && !oobe_active && screen != SCR_LOCK &&
	    screen != SCR_BUSY) {
		usb_pending = 0;
		usb_mode_load();
		usb_sheet = 1;
		need_redraw = 1;
	}
	if (usb_sheet && screen == SCR_LOCK) {
		usb_sheet = 0;
		usb_pending = 1;
		need_redraw = 1;
	}
}


static int is_charging(void)
{
	return strncmp(si.bat_status, "Charging", 8) == 0;
}

/* shared battery text + colour: "78% Charging", "14% Low", "100% Full" */
static uint32_t battery_label(char *buf, int len)
{
	int cap = bat_display();
	int full = cap >= 100 || strstr(si.bat_status, "Full") != NULL;
	int low = cap >= 0 && cap <= 15;
	if (cap < 0) {
		snprintf(buf, len, "battery not present");
		return NV_DIM;
	}
	if (full)
		snprintf(buf, len, "%d%%  Full", cap);
	else if (low)
		snprintf(buf, len, "%d%%  Low", cap);
	else
		snprintf(buf, len, "%d%%  %s", cap, si.bat_status);
	return full ? NV_GREEN : low ? NV_DANGER : is_charging() ? NV_ACCENT : NV_DIM;
}

/* Status bar (24 dp): time on the left, signal/Wi-Fi/battery on the right.
 * The strip itself is shared with the browser and QEAF apps. */
static void status_bar(void)
{
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
}

/* ---------- home screen ---------- */

/* ---------- now playing widget ----------
 * A media app publishes state as key=value lines in /opt/state/media
 * (TITLE, ARTIST, POS, DUR, STATE=play|pause) and consumes commands
 * appended to /opt/state/media.ctl (prev, toggle, next).
 */
struct media_state {
	char title[64], artist[64];
	int pos, dur, playing, valid;
};

static struct media_state md;
static const char *media_state_file = STATE_DIR "/media";
static const char *media_ctl_file = STATE_DIR "/media.ctl";

static void media_refresh(void)
{
	memset(&md, 0, sizeof(md));
	FILE *f = fopen(media_state_file, "r");
	if (!f)
		return;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq++ = 0;
		char *nl = strchr(eq, '\n');
		if (nl) *nl = 0;
		if (!strcmp(line, "TITLE")) snprintf(md.title, sizeof(md.title), "%s", eq);
		else if (!strcmp(line, "ARTIST")) snprintf(md.artist, sizeof(md.artist), "%s", eq);
		else if (!strcmp(line, "POS")) md.pos = atoi(eq);
		else if (!strcmp(line, "DUR")) md.dur = atoi(eq);
		else if (!strcmp(line, "STATE")) md.playing = !strcmp(eq, "play");
	}
	fclose(f);
	md.valid = 1;
}

static void media_cmd(const char *cmd)
{
	if (!cmd || !cmd[0])
		return;
	/* the session daemon routes this to whichever app owns the active
	 * session; fall back to the control file when it is not running */
	if (nv_media_send_cmd("active", cmd) == 0) {
		toast("Media command sent");
		return;
	}
	mkdir(STATE_DIR, 0755);
	FILE *f = fopen(media_ctl_file, "a");
	if (f) {
		fprintf(f, "%s\n", cmd);
		fclose(f);
		toast(md.valid ? "Media command sent" : "No media app running");
	} else {
		toast("No media app running");
	}
}

struct media_geo {
	int art_x, art_y, art;
	int title_x, title_y, artist_y;
	int bar_y, bar_w;
	int ctrl_x, ctrl_y;
};

struct home_geo {
	int hero_y, date_y, net_y;
	int feat_x, feat_y, feat_w, feat_h;
	int search_y, search_h;
	int cards_y, card_w, card_h, card2_x;
	int grid_y, tile_w, tile_h, cols;
	int dots_y;
	int dock_y, dock_h;
};

static void home_geo(struct home_geo *g)
{
	if (land()) {
		/* two columns: clock/date/net + search and the system card on the
		 * left, media and the calendar on the right */
		g->hero_y = sb_h + dp(4);
		g->date_y = g->hero_y + dp(40);
		g->net_y = g->date_y + dp(20);
		g->feat_x = col_x(2);
		g->feat_y = g->hero_y;
		g->feat_w = col_span(2);
		g->feat_h = dp(104);
		g->search_y = g->net_y + dp(22);
		g->search_h = dp(32);
		g->cards_y = g->search_y + g->search_h + dp(12);
		g->card_w = col_span(2);
		g->card2_x = col_x(2);
		g->card_h = dp(64);
		g->grid_y = sb_h + dp(8);
		g->cols = 6;
		g->tile_w = (W() - 2 * margin - 5 * gutter) / 6;
		g->tile_h = dp(64);
	} else {
		g->hero_y = sb_h + dp(16);
		g->date_y = g->hero_y + dp(64);
		g->net_y = g->date_y + dp(24);
		g->feat_w = col_span(2);
		g->feat_x = W() - margin - g->feat_w;
		g->feat_y = g->hero_y;
		g->feat_h = dp(104);
		g->search_y = g->feat_y + g->feat_h + dp(16);
		g->search_h = dp(36);
		g->cards_y = g->search_y + g->search_h + dp(16);
		g->card_w = col_span(2);
		g->card2_x = col_x(2);
		g->card_h = dp(130);
		g->grid_y = sb_h + dp(16);
		g->cols = 5;
		g->tile_w = (W() - 2 * margin - 4 * gutter) / 5;
		g->tile_h = dp(84);
	}
	/* keep the dock out of the bottom Home/Recents gesture strip */
	g->dock_y = H() - nv_gesture_strip_height() - nav_h;
	g->dock_h = nav_h;
	g->dots_y = g->dock_y - dp(16);
}

static void media_geo(int x, int y, int w, int h, struct media_geo *m)
{
	(void)h;
	m->art = dp(40);
	m->art_x = x + dp(8);
	m->art_y = y + dp(22);
	m->title_x = m->art_x + m->art + dp(8);
	m->title_y = y + dp(22);
	m->artist_y = y + dp(40);
	m->bar_y = y + dp(66);
	m->bar_w = w - dp(16);
	m->ctrl_x = x + dp(8);
	m->ctrl_y = y + dp(78);
}

static void draw_media(int x, int y, int w, int h)
{
	struct media_geo m;
	media_geo(x, y, w, h, &m);
	card(x, y, w, h, dp(16), 0x241a4a, 0x101a38);
	nv_text(x + dp(8), y + dp(6), 2, NV_DIM, "NOW PLAYING");

	rrect(m.art_x, m.art_y, m.art, m.art, dp(8),
	      nv_mix(NV_ACCENT_SOFT, NV_PANEL, 60));
	icon_center(m.art_x, m.art_y, m.art, m.art, "music", NV_ACCENT2);

	int tw = x + w - dp(8) - m.title_x;
	char t[64];
	trunc_txt(t, sizeof(t), md.title[0] ? md.title : "No media", tw, 3);
	nv_text(m.title_x, m.title_y, 3, NV_TEXT, t);
	trunc_txt(t, sizeof(t), md.artist[0] ? md.artist : "Open a media app", tw, 2);
	nv_text(m.title_x, m.artist_y, 2, NV_DIM, t);

	int bx = x + dp(8);
	nv_fill(bx, m.bar_y, m.bar_w, dp(2), NV_BORDER);
	if (md.dur > 0) {
		int fw = m.bar_w * (md.pos > md.dur ? md.dur : md.pos) / md.dur;
		nv_fill(bx, m.bar_y, fw, dp(2), NV_ACCENT2);
	}

	icon_blit(m.ctrl_x, m.ctrl_y, "prev", 2, NV_TEXT);
	icon_blit(m.ctrl_x + dp(20), m.ctrl_y, md.playing ? "pause" : "play", 2, NV_TEXT);
	icon_blit(m.ctrl_x + dp(40), m.ctrl_y, "next", 2, NV_TEXT);

	char tm[40];
	snprintf(tm, sizeof(tm), "%d:%02d / %d:%02d", md.pos / 60, md.pos % 60,
		 md.dur / 60, md.dur % 60);
	nv_text_right(x + w - dp(8), m.ctrl_y + dp(2), 2, NV_DIM, tm);
}

/* Blend a colour over the scanout rect; nv_fill has no alpha channel. */
static void tint_rect(int x, int y, int w, int h, uint32_t rgb, int a)
{
	const struct nv_fb *f = nv_fb();
	if (!f || !f->mem || a <= 0 || w <= 0 || h <= 0)
		return;
	int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
	int x1 = x + w > W() ? W() : x + w;
	int y1 = y + h > H() ? H() : y + h;
	if (x0 >= x1 || y0 >= y1)
		return;
	int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
	int ia = 255 - a;
	for (int yy = y0; yy < y1; yy++) {
		if (f->rgb565) {
			uint16_t *row = (uint16_t *)(f->mem + (size_t)yy * f->stride);
			for (int xx = x0; xx < x1; xx++) {
				uint16_t v = row[xx];
				int sr = ((v >> 11) & 31) * 255 / 31;
				int sg = ((v >> 5) & 63) * 255 / 63;
				int sb = (v & 31) * 255 / 31;
				row[xx] = (uint16_t)((((sr * ia + r * a) / 255) >> 3) << 11 |
						     (((sg * ia + g * a) / 255) >> 2) << 5 |
						     (((sb * ia + b * a) / 255) >> 3));
			}
		} else {
			uint32_t *row = (uint32_t *)(f->mem + (size_t)yy * f->stride);
			for (int xx = x0; xx < x1; xx++) {
				uint32_t v = row[xx];
				int sr = (v >> 16) & 255, sg = (v >> 8) & 255, sb = v & 255;
				row[xx] = ((uint32_t)((sr * ia + r * a) / 255) << 16) |
					  ((uint32_t)((sg * ia + g * a) / 255) << 8) |
					  (uint32_t)((sb * ia + b * a) / 255);
			}
		}
	}
}

static uint8_t *wall_rgb;
static int wall_w, wall_h, wall_tried;

/* /opt/state/wallpaper.jpg overrides the built-in photo wallpaper. */
static void wall_load(void)
{
	if (wall_tried)
		return;
	wall_tried = 1;
	const char *paths[] = { STATE_DIR "/wallpaper.jpg", NOVA_WALLPAPER_FILE };
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		int n = 0;
		wall_rgb = stbi_load(paths[i], &wall_w, &wall_h, &n, 3);
		if (wall_rgb && wall_w > 0 && wall_h > 0)
			return;
		stbi_image_free(wall_rgb);
		wall_rgb = NULL;
	}
}

/* Photo wallpaper, centre-cropped to cover; the fallback is the procedural
 * teal/blue gradient used before the wallpaper was available. The composed
 * (cropped + tinted) image is cached so a redraw is a row copy instead of a
 * scaled blit followed by two full-frame blends. */
static uint32_t *wall_cmp;
static int wall_cmp_w, wall_cmp_h, wall_cmp_dark = -1;

static inline uint32_t mix_px(uint32_t dst, int r, int g, int b, int a)
{
	int ia = 255 - a;
	int dr = (dst >> 16) & 255, dg = (dst >> 8) & 255, db = dst & 255;
	return ((uint32_t)((r * a + dr * ia) / 255) << 16) |
	       ((uint32_t)((g * a + dg * ia) / 255) << 8) |
	       (uint32_t)((b * a + db * ia) / 255);
}

static void wall_compose(void)
{
	int w = W(), h = H(), dark = nv_theme_is_dark();
	if (wall_cmp && wall_cmp_w == w && wall_cmp_h == h &&
	    wall_cmp_dark == dark)
		return;

	uint32_t *buf = (uint32_t *)malloc((size_t)w * h * 4);
	if (!buf)
		return;

	int cw = wall_w, ch = wall_h;
	long sa = (long)wall_w * h, ta = (long)w * wall_h;
	if (sa > ta)
		cw = (int)((long)wall_h * w / h);
	else
		ch = (int)((long)wall_w * h / w);
	int cx = (wall_w - cw) / 2, cy = (wall_h - ch) / 2;
	int strip = nv_status_height() + dp(4);

	for (int y = 0; y < h; y++) {
		const uint8_t *srow = wall_rgb +
			(size_t)(cy + (long)y * ch / h) * (size_t)wall_w * 3;
		uint32_t *orow = buf + (size_t)y * w;
		int in_strip = y < strip;
		for (int x = 0; x < w; x++) {
			const uint8_t *p = srow +
				(size_t)(cx + (long)x * cw / w) * 3;
			uint32_t v = ((uint32_t)p[0] << 16) |
				     ((uint32_t)p[1] << 8) | p[2];
			if (dark) {
				v = mix_px(v, 0, 0, 0, 24);
				if (in_strip) v = mix_px(v, 0, 0, 0, 36);
			} else {
				v = mix_px(v, 255, 255, 255, 130);
				if (in_strip) v = mix_px(v, 0xf4, 0xf7, 0xfb, 90);
			}
			orow[x] = v;
		}
	}

	free(wall_cmp);
	wall_cmp = buf;
	wall_cmp_w = w;
	wall_cmp_h = h;
	wall_cmp_dark = dark;
}

static void wallpaper(void)
{
	wall_load();
	if (wall_rgb) {
		wall_compose();
		const struct nv_fb *f = nv_fb();
		if (wall_cmp && f && f->mem && !f->rgb565) {
			int w = W(), h = H();
			for (int y = 0; y < h; y++)
				memcpy(f->mem + (size_t)y * f->stride,
				       wall_cmp + (size_t)y * w, (size_t)w * 4);
			return;
		}

		int w = W(), h = H();
		int cw = wall_w, ch = wall_h;
		long sa = (long)wall_w * h, ta = (long)w * wall_h;
		if (sa > ta)
			cw = (int)((long)wall_h * w / h);
		else
			ch = (int)((long)wall_w * h / w);
		int cx = (wall_w - cw) / 2, cy = (wall_h - ch) / 2;
		nv_blit_rgb(0, 0, w, h, wall_rgb, wall_w, wall_h, cx, cy, cw, ch);
		if (nv_theme_is_dark()) {
			tint_rect(0, 0, w, h, 0x000000, 24);
			tint_rect(0, 0, w, nv_status_height() + dp(4), 0x000000, 36);
		} else {
			tint_rect(0, 0, w, h, 0xffffff, 130);
			tint_rect(0, 0, w, nv_status_height() + dp(4), 0xf4f7fb, 90);
		}
		return;
	}

	int dark = nv_theme_is_dark();
	uint32_t top = dark ? 0x0c1115 : 0xf8fafb;
	uint32_t bot = dark ? 0x131b21 : 0xe7edf0;
	uint32_t c1  = dark ? 0x2bb095 : 0x9fd8cb;
	uint32_t c2  = dark ? 0x3f8fb8 : 0xbfd3de;
	for (int y = 0; y < H(); y++) {
		uint32_t bg = lerp_color(top, bot, y, H());
		nv_fill(0, y, W(), 1, bg);
		/* soft diagonal glow bands in the QEAF teal / blue pair */
		for (int k = 0; k < 2; k++) {
			int gx = ((y * 3 + k * 1100) % (W() + 900)) - 450;
			uint32_t c = k ? c2 : c1;
			nv_fill(gx, y, 320, 1,
				lerp_color(bg, c, dark ? 26 : 55, 100));
			nv_fill(gx + 90, y, 140, 1,
				lerp_color(bg, c, dark ? 40 : 75, 100));
		}
	}
}

/* ---------- dock ---------- */

#define DOCK_SLOTS 4

static char dock_ids[DOCK_SLOTS][32];

static const struct {
	const char *id, *label, *icon;
	uint32_t col;
} dock_builtin[] = {
	{ "phone",    "Phone",    "phone",    NV_GREEN },
	{ "messages", "Messages", "messages", NV_BLUE },
	{ "camera",   "Camera",   "camera",   NV_PINK },
	{ "gallery",  "Gallery",  "gallery",  NV_SKY },
	{ "browser",  "Browser",  "browser",  NV_CYAN },
	{ "settings", "Settings", "settings", NV_PURPLE },
	{ "files",    "Files",    "files",    NV_ORANGE },
	{ "music",    "Music",    "music",    NV_MAGENTA },
	{ "assistant","Assistant","chip",     NV_PURPLE },
	{ "recents",  "Recent",   "recents",  NV_MAGENTA },
};

static int nbuiltin(void)
{
	return (int)(sizeof(dock_builtin) / sizeof(dock_builtin[0]));
}

static void dock_defaults(void)
{
	snprintf(dock_ids[0], sizeof(dock_ids[0]), "phone");
	snprintf(dock_ids[1], sizeof(dock_ids[1]), "messages");
	snprintf(dock_ids[2], sizeof(dock_ids[2]), "browser");
	snprintf(dock_ids[3], sizeof(dock_ids[3]), "settings");
}

static void dock_load(void)
{
	dock_defaults();
	FILE *f = fopen(STATE_DIR "/dock", "r");
	if (!f)
		return;
	char line[64];
	for (int i = 0; i < DOCK_SLOTS && fgets(line, sizeof(line), f); i++) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = 0;
		snprintf(dock_ids[i], sizeof(dock_ids[i]), "%s", line);
		/* the Settings shortcut used to open the Control Center */
		if (!strcmp(dock_ids[i], "quick"))
			snprintf(dock_ids[i], sizeof(dock_ids[i]), "settings");
	}
	fclose(f);
}

static void dock_save(void)
{
	mkdir(STATE_DIR, 0755);
	FILE *f = fopen(STATE_DIR "/dock", "w");
	if (!f)
		return;
	for (int i = 0; i < DOCK_SLOTS; i++)
		fprintf(f, "%s\n", dock_ids[i]);
	fclose(f);
}

static int dock_find(const char *id)
{
	for (int i = 0; i < DOCK_SLOTS; i++)
		if (!strcmp(dock_ids[i], id))
			return i;
	return -1;
}

/* context-menu action: pin the app to the dock or unpin it */
static void dock_toggle(const char *id)
{
	int at = dock_find(id);
	if (at >= 0) {
		dock_ids[at][0] = 0;
		toast("Removed from dock");
	} else {
		int slot = -1;
		for (int i = 0; i < DOCK_SLOTS; i++)
			if (!dock_ids[i][0]) {
				slot = i;
				break;
			}
		if (slot < 0) {
			toast("Dock is full");
			return;
		}
		snprintf(dock_ids[slot], sizeof(dock_ids[slot]), "%s", id);
		toast("Added to dock");
	}
	dock_save();
}

struct dock_item {
	int kind;          /* 0 empty, 1 builtin, 2 app */
	int app;           /* app index when kind 2 (-1 = missing) */
	int bi;            /* builtin index when kind 1 */
	const char *label, *icon;
	uint32_t col;
};

static void dock_resolve(int slot, struct dock_item *it)
{
	memset(it, 0, sizeof(*it));
	const char *id = dock_ids[slot];
	if (!id[0])
		return;
	for (size_t b = 0; b < sizeof(dock_builtin) / sizeof(dock_builtin[0]); b++) {
		if (strcmp(id, dock_builtin[b].id))
			continue;
		it->kind = 1;
		it->bi = (int)b;
		it->label = dock_builtin[b].label;
		it->icon = dock_builtin[b].icon;
		it->col = dock_builtin[b].col;
		return;
	}
	int ai = app_index(id);
	it->kind = 2;
	it->app = ai;
	it->col = ai >= 0 ? app_colors[ai % 10] : NV_BORDER;
	it->icon = ai >= 0 ? app_icon_name(apps[ai].name) : "apps";
	it->label = ai >= 0 ? apps[ai].name : "Missing";
}

static void builtin_action(const char *id)
{
	if (!strcmp(id, "settings")) {
		screen = SCR_SETTINGS;
	} else if (!strcmp(id, "quick")) {
		refresh_toggles();
		screen = SCR_QUICK;
	} else if (!strcmp(id, "files")) {
		files_open();
	} else if (!strcmp(id, "recents")) {
		screen = SCR_RECENTS;
	} else if (!strcmp(id, "music")) {
		scan_music();
		screen = SCR_MUSIC;
	} else if (!strcmp(id, "assistant")) {
		screen = SCR_ASSIST;
	} else if (!strcmp(id, "phone")) {
		toast("Telephony not available");
	} else if (!strcmp(id, "messages")) {
		toast("No messaging app");
	} else if (!strcmp(id, "browser")) {
		if (access("/usr/bin/nova-browser-c", X_OK) == 0)
			run_program("/usr/bin/nova-browser-c", NULL, NULL);
		else
			browser_open();   /* fallback: the built-in viewer */
	} else if (!strcmp(id, "camera")) {
		if (access("/usr/bin/nova-camera", X_OK) == 0)
			run_program("/usr/bin/nova-camera", NULL, NULL);
		else
			toast("Camera app missing");
	} else if (!strcmp(id, "gallery")) {
		scan_photos();
		screen = SCR_GALLERY;
	}
	need_redraw = 1;
}

static void dock_activate(int slot)
{
	struct dock_item it;
	dock_resolve(slot, &it);
	if (it.kind == 0)
		return;
	if (it.kind == 2) {
		if (it.app >= 0)
			launch_app(it.app);
		else
			toast("App not installed");
		need_redraw = 1;
		return;
	}
	builtin_action(dock_ids[slot]);
}

/* ---------- drag and drop ---------- */

static int drag_kind;   /* 0 none, 1 app, 2 dock slot, 3 builtin, 4 recents card */
static int drag_app, drag_slot;
static int drag_x, drag_y, drag_sy;
static int drag_moved;
static char drag_id[32];
static const char *drag_icon;
static uint32_t drag_col;

static int home_hit_dock(int x, int y)
{
	struct home_geo g;
	home_geo(&g);
	if (y < g.dock_y || y >= g.dock_y + g.dock_h)
		return -1;
	int pad = dp(8);
	int slotw = (W() - 2 * margin - 2 * pad) / 4;
	for (int i = 0; i < DOCK_SLOTS; i++) {
		int x0 = margin + pad + i * slotw;
		if (x >= x0 && x < x0 + slotw)
			return i;
	}
	return -1;
}

static void handle_drag(int x, int y)
{
	if (screen == SCR_QUICK) {
		quick_slider(x, y, 0);
		return;
	}
	if (!drag_kind)
		return;
	drag_x = x;
	drag_y = y;
	drag_moved = 1;
	need_redraw = 1;
}

static void handle_drop(int x, int y)
{
	if (screen == SCR_QUICK) {
		quick_slider(x, y, 1);
		return;
	}
	if (drag_kind == 4) {
		/* flicked up far enough: kill the app and forget it */
		if (y < drag_sy - dp(40)) {
			char id[32], cmd[160];
			snprintf(id, sizeof(id), "%s", apps[drag_app].id);
			recent_remove(id);
			snprintf(cmd, sizeof(cmd), "pkill -f '/opt/apps/%s' 2>/dev/null", id);
			(void)system(cmd);
		}
		drag_kind = 0;
		drag_moved = 0;
		need_redraw = 1;
		return;
	}
	if (!drag_kind)
		return;
	if (!drag_moved) {
		/* long press without movement: context menu for the icon */
		if (drag_kind == 1) {
			sheet_open_app(drag_app);
		} else if (drag_kind == 2) {
			struct dock_item it;
			dock_resolve(drag_slot, &it);
			if (it.kind == 2 && it.app >= 0)
				sheet_open_app(it.app);
		}
		drag_kind = 0;
		drag_moved = 0;
		need_redraw = 1;
		return;
	}
	int slot = home_hit_dock(x, y);
	if (slot >= 0) {
		if (drag_kind == 2) {
			if (slot != drag_slot) {
				char tmp[32];
				memcpy(tmp, dock_ids[slot], sizeof(tmp));
				memcpy(dock_ids[slot], dock_ids[drag_slot], sizeof(tmp));
				memcpy(dock_ids[drag_slot], tmp, sizeof(tmp));
			}
		} else {
			snprintf(dock_ids[slot], sizeof(dock_ids[slot]), "%s", drag_id);
		}
	} else if (drag_kind == 2) {
		dock_ids[drag_slot][0] = 0;   /* dragged out of the dock */
	}
	dock_save();
	drag_kind = 0;
	drag_moved = 0;
	need_redraw = 1;
}

static void dock_draw(const struct home_geo *g)
{
	int pad = dp(8);
	int slotw = (W() - 2 * margin - 2 * pad) / 4;
	int r = dp(26);
	nv_rrect_outline(margin, g->dock_y, W() - 2 * margin, g->dock_h, r,
			 dp(1), NV_BORDER);
	nv_rrect(margin + dp(1), g->dock_y + dp(1),
		 W() - 2 * margin - dp(2), g->dock_h - dp(2),
		 r > dp(1) ? r - dp(1) : 0, NV_PANEL);
	for (int i = 0; i < DOCK_SLOTS; i++) {
		struct dock_item it;
		dock_resolve(i, &it);
		int x = margin + pad + i * slotw;
		int ic = dp(34);
		int ix = x + (slotw - ic) / 2;
		int iy = g->dock_y + dp(6);
		if (it.kind == 0) {
			nv_rrect_outline(ix, iy, ic, ic, dp(10), dp(2), NV_DIVIDER);
			continue;
		}
		app_icon(ix, iy, ic, it.col, it.icon);
		char lb[32];
		trunc_txt(lb, sizeof(lb), it.label, slotw - dp(4), 2);
		nv_text(x + (slotw - nv_textw(2, lb)) / 2, iy + ic + dp(3), 2,
			NV_DIM, lb);
	}
	/* highlight the slot under a dragged icon */
	if (drag_kind) {
		int s = home_hit_dock(drag_x, drag_y);
		if (s >= 0)
			nv_rrect_outline(margin + dp(2) + s * slotw, g->dock_y + dp(2),
					 slotw - dp(4), g->dock_h - dp(4), dp(18),
					 dp(2), NV_ACCENT);
	}
}

/* ---------- battery analytics ---------- */

struct bat_sample {
	unsigned epoch;
	unsigned short cap, mv;
};

#define BAT_HIST 64

/* one sample every five minutes, kept in /opt/state/batlog */
static void batlog_append(time_t now)
{
	static time_t last;
	if (now == last || now - last < 300)
		return;
	last = now;
	mkdir(STATE_DIR, 0755);
	FILE *f = fopen(STATE_DIR "/batlog", "a");
	if (!f)
		return;
	fprintf(f, "%u %d %d\n", (unsigned)now, si.bat_cap, si.bat_mv);
	fclose(f);
}

static int batlog_load(struct bat_sample *out, int max)
{
	FILE *f = fopen(STATE_DIR "/batlog", "r");
	if (!f)
		return 0;
	unsigned e;
	int c, v, n = 0;
	while (fscanf(f, "%u %d %d", &e, &c, &v) == 3) {
		if (n >= max) {
			memmove(out, out + 1, sizeof(out[0]) * (max - 1));
			n = max - 1;
		}
		out[n].epoch = e;
		out[n].cap = (unsigned short)c;
		out[n].mv = (unsigned short)v;
		n++;
	}
	fclose(f);
	return n;
}

/* waveform of the gauge (green) and the voltage estimate (cyan) */
static void draw_bat_graph(int x, int y, int w, int h)
{
	static struct bat_sample s[BAT_HIST];
	int n = batlog_load(s, BAT_HIST);
	rrect(x, y, w, h, dp(10), NV_PANEL);
	for (int i = 1; i < 4; i++)
		nv_fill(x + dp(8), y + h * i / 4, w - dp(16), 1, NV_BORDER);
	if (n < 2) {
		nv_text_center(y + h / 2 - 16, 2, NV_DIM, "Collecting samples...");
		return;
	}
	int gx = x + dp(8), gw = w - dp(16);
	int gy = y + dp(10), gh = h - dp(20);
	for (int i = 1; i < n; i++) {
		int x0 = gx + gw * (i - 1) / (n - 1);
		int x1 = gx + gw * i / (n - 1);
		int y0 = gy + gh - gh * s[i - 1].cap / 100;
		int y1 = gy + gh - gh * s[i].cap / 100;
		int vy0 = gy + gh - gh * ocv_percent(s[i - 1].mv) / 100;
		int vy1 = gy + gh - gh * ocv_percent(s[i].mv) / 100;
		int steps = x1 - x0 > 0 ? x1 - x0 : 1;
		for (int t = 0; t <= steps; t++) {
			int xx = x0 + (x1 - x0) * t / steps;
			nv_fill(xx, y0 + (y1 - y0) * t / steps, 2, 2, NV_GREEN);
			nv_fill(xx, vy0 + (vy1 - vy0) * t / steps, 2, 2, NV_CYAN);
		}
	}
	nv_text(x + dp(8), y + dp(2), 1, NV_DIM, "100%");
	nv_text(x + dp(8), y + h - dp(16), 1, NV_DIM, "0%");
	nv_text_right(x + w - dp(8), y + dp(2), 1, NV_GREEN, "gauge");
	nv_text_right(x + w - dp(8), y + dp(12), 1, NV_CYAN, "voltage");
}

/* ---------- settings model (list shown in the settings space) ---------- */

struct set_item {
	const char *id, *label, *icon;
	uint32_t col;
};

static const struct set_item settings_items[] = {
	{ "about",     "About device",    "chip",      NV_PURPLE },
	{ "shell",     "Nova shell",      "apps",      NV_CYAN },
	{ "update",    "Software update", "store",     NV_BLUE },
	{ "storage",   "Storage",         "files",     NV_ORANGE },
	{ "language",  "Language",        "browser",   NV_CYAN },
	{ "datetime",  "Date & time",     "clock",     NV_MAGENTA },
	{ "sleep",     "Sleep & display", "moon",      NV_PURPLE },
	{ "wifi",      "Wi-Fi",           "wifi",      NV_SKY },
	{ "bluetooth", "Bluetooth",       "bluetooth", NV_BLUE },
	{ "mobile",    "Mobile network",  "signal",    NV_GREEN },
	{ "hotspot",   "Hotspot",         "hotspot",   NV_CYAN },
	{ "battery",   "Battery",         "battery",   NV_GREEN },
	{ "perf",      "Performance",     "bolt",      NV_ORANGE },
};

static int set_item;
static int setting_off;   /* vertical scroll of the detail page, px */

static int set_count(void)
{
	return (int)(sizeof(settings_items) / sizeof(settings_items[0]));
}

/* ---------- on-screen keyboard ----------
 * Default OS keyboard, laid out like the reference: a toolbar row
 * (Mic / Paste / Emoji / Hide) over QWERTY, with shift, backspace, a
 * numbers page, globe, space and enter. It edits one text buffer, used by
 * the Apps space filter.
 */

static char kb_text[160];
static int kb_len;
static int kb_shift;
static int kb_page;      /* 0 letters, 1 numbers */
static int kb_mode;      /* 0 apps filter, 1 Wi-Fi, 2 URL, 3 clock, 4 AI, 5 IME */
static int kb_vi;        /* Vietnamese Telex input */
static struct kb_telex tl;   /* composing the last word in Telex */
static int ime_fd = -1;   /* system IME socket (/run/nova-ime.sock) */
static int ime_client = -1;
static int ime_kind = 0;   /* 0 text, 1 numeric, 2 password */
static int kb_clip_open;
static int kb_clip_offset;

static void wifi_commit(void);

/* Key grid and Telex live in nova-kb.c so the browser uses the same keys. */
static int kb_icon(int x, int y, int w, int h, const char *name, uint32_t fg,
                   uint32_t bg)
{
    (void)bg;
    if(!icon_find(name)) return 0;
    icon_center(x, y, w, h, name, fg);
    return 1;
}

static void kb_geo(struct kb_geo *g)
{
    kb_layout(kb_page, ind_h, 1, g);
}

static void kb_key_rect(const struct kb_geo *g, int row, int idx,
                        int *x, int *y, int *w, int *h)
{
    kb_key_box(g, kb_page, row, idx, x, y, w, h);
}

static int kb_clip_total(void)
{
    int total = 0;
    for (int i = 0; i < nv_clip_count(); i++) {
        int kind = nv_clip_kind(i);
        if (kind == NV_CLIP_TEXT || kind == NV_CLIP_URI) total++;
    }
    return total;
}

static int kb_clip_index(int visible)
{
    int seen = 0;
    for (int i = 0; i < nv_clip_count(); i++) {
        int kind = nv_clip_kind(i);
        if (kind != NV_CLIP_TEXT && kind != NV_CLIP_URI) continue;
        if (seen++ == visible) return i;
    }
    return -1;
}

static void draw_clipboard_panel(const struct kb_geo *g)
{
    int total = kb_clip_total();
    int row_h = dp(48);
    int top = g->y + dp(44);
    int rows = (H() - ind_h - top) / row_h;
    if (rows > 5) rows = 5;
    if (rows < 1) rows = 1;
    nv_fill(0, g->y, W(), g->h, NV_BG);
    nv_text(g->kbm, g->y + dp(8), 3, NV_TEXT, "Clipboard");
    nv_text(g->kbm, g->y + dp(26), 1, NV_DIM,
            total ? "Tap recent text to paste" : "No copied text yet");
    if (kb_clip_offset > total - rows) kb_clip_offset = total > rows ? total - rows : 0;
    for (int r = 0; r < rows && kb_clip_offset + r < total; r++) {
        int idx = kb_clip_index(kb_clip_offset + r);
        char label[NV_CLIP_LABEL_CAP];
        if (idx < 0 || nv_clip_label(idx, label, sizeof(label)) != 0) continue;
        int y = top + r * row_h;
        nv_rrect(g->kbm, y, W() - 2 * g->kbm, row_h - dp(4), dp(8), NV_PANEL);
        if (nv_textw(2, label) > W() - 2 * g->kbm - dp(24)) {
            int n = (W() - 2 * g->kbm - dp(40)) / dp(16);
            if (n > 3 && n < (int)sizeof(label)) label[n] = 0;
        }
        nv_text(g->kbm + dp(10), y + dp(8), 2, NV_TEXT, label);
        nv_text(g->kbm + dp(10), y + dp(26), 1, NV_DIM,
                nv_clip_kind(idx) == NV_CLIP_URI ? "LINK" : "TEXT");
    }
    nv_text_right(W() - g->kbm, g->y + dp(8), 2, NV_ACCENT,
                  kb_clip_offset > 0 ? "<" : " ");
    nv_text_right(W() - g->kbm - dp(32), g->y + dp(8), 2, NV_ACCENT,
                  kb_clip_offset + rows < total ? ">" : " ");
}

static void draw_keyboard(void)
{
    struct kb_geo g;
    kb_geo(&g);
    if (kb_clip_open) {
        draw_clipboard_panel(&g);
        return;
    }
    nv_fill(0, g.y, W(), g.h, NV_BG);
    kb_draw_toolbar(&g, kb_icon);
    kb_draw(&g, kb_page, kb_shift,
            (kb_mode == 6 || kb_mode == 7) ? 0 : kb_vi, kb_icon);
}

static void kb_insert(const char *s)
{
	int n = strlen(s);
	if (kb_len + n > (int)sizeof(kb_text) - 1)
		n = (int)sizeof(kb_text) - 1 - kb_len;
	memcpy(kb_text + kb_len, s, n);
	kb_len += n;
	kb_text[kb_len] = 0;
}

/* ---------- Vietnamese input: Telex (nova-kb.c) ---------- */
static void tl_end(void)
{
    kb_telex_end(&tl);
}

static void tl_key(char c)
{
    kb_telex_key(&tl, kb_text, &kb_len, (int)sizeof(kb_text), c);
}

static void tl_backspace(void)
{
    kb_telex_backspace(&tl, kb_text, &kb_len, (int)sizeof(kb_text));
}

static void ime_finish(int ok);

static void kb_close(void)
{
	ime_finish(0);
	kb_open = 0;
	kb_clip_open = 0;
	kb_mode = 0;
	memset(kb_text, 0, sizeof(kb_text));
	kb_len = 0;
	kb_shift = 0;
	tl_end();
}

/* ---------- system IME ----------
 * Legacy clients may send TEXT\\n. QEAF ABI v8 sends
 * "QEAF_IME <kind> <byte-count>\\n" followed by the initial UTF-8 value.
 * The reply is "OK <text>\\n" or "CANCEL\\n". Passwords are never logged.
 */
static void ime_finish(int ok)
{
	if (ime_client < 0)
		return;
	char out[256];
	int n;
	if (ok)
		n = snprintf(out, sizeof(out), "OK %s\n", kb_text);
	else
		n = snprintf(out, sizeof(out), "CANCEL\n");
	(void)!write(ime_client, out, n);
	close(ime_client);
	ime_client = -1;
}

static int ime_read_exact(int fd, char *out, size_t len)
{
	size_t used = 0;
	while (used < len) {
		ssize_t n = read(fd, out + used, len - used);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) return -1;
		used += (size_t)n;
	}
	return 0;
}

static void ime_start(void)
{
	struct sockaddr_un sa;
	ime_fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (ime_fd < 0)
		return;
	memset(&sa, 0, sizeof(sa));
	sa.sun_family = AF_UNIX;
	snprintf(sa.sun_path, sizeof(sa.sun_path), "/run/nova-ime.sock");
	unlink(sa.sun_path);
	if (bind(ime_fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 ||
	    listen(ime_fd, 4) < 0) {
		close(ime_fd);
		ime_fd = -1;
		return;
	}
	chmod("/run/nova-ime.sock", 0666);
	fcntl(ime_fd, F_SETFL, fcntl(ime_fd, F_GETFL, 0) | O_NONBLOCK);
}

static void ime_poll(void)
{
	if (ime_fd < 0)
		return;
	if (ime_client >= 0) {
		char cancel[16];
		ssize_t n = recv(ime_client, cancel, sizeof(cancel), MSG_DONTWAIT);
		if ((n > 0 && !strncmp(cancel, "CANCEL", 6)) || n == 0) {
			close(ime_client);
			ime_client = -1;
			kb_open = 0;
			kb_clip_open = 0;
			kb_mode = 0;
			memset(kb_text, 0, sizeof(kb_text));
			kb_len = 0;
			need_redraw = 1;
		}
		return;
	}
	int c = accept(ime_fd, NULL, NULL);
	if (c < 0)
		return;
	char line[96] = "";
	size_t used = 0;
	while (used + 1 < sizeof(line)) {
		char ch;
		if (ime_read_exact(c, &ch, 1) != 0) break;
		if (ch == '\n') break;
		line[used++] = ch;
	}
	line[used] = 0;
	int kind = 0, initial_len = 0;
	if (!strncmp(line, "TEXT", 4)) {
		kind = 0;
	} else if (sscanf(line, "QEAF_IME %d %d", &kind, &initial_len) != 2 ||
		   kind < 0 || kind > 2 || initial_len < 0 || initial_len > 159) {
		(void)!write(c, "ERR\n", 4);
		close(c);
		return;
	}
	memset(kb_text, 0, sizeof(kb_text));
	if (initial_len > 0 && ime_read_exact(c, kb_text, (size_t)initial_len) != 0) {
		(void)!write(c, "ERR\n", 4);
		close(c);
		return;
	}
	kb_text[initial_len] = 0;
	kb_len = initial_len;
	ime_client = c;
	fcntl(ime_client, F_SETFL, fcntl(ime_client, F_GETFL, 0) | O_NONBLOCK);
	ime_kind = kind;
	kb_mode = 5 + kind;
	kb_page = kind == 1 ? 1 : 0;
	kb_clip_open = 0;
	kb_clip_offset = 0;
	kb_shift = 0;
	tl_end();
	kb_open = 1;
	need_redraw = 1;
}

static void kb_tap(int x, int y)
{
    haptic(8);
    struct kb_geo g;
    kb_geo(&g);
    if (kb_clip_open) {
        int total = kb_clip_total();
        int row_h = dp(48), top = g.y + dp(44);
        int rows = (H() - ind_h - top) / row_h;
        if (rows > 5) rows = 5;
        if (rows < 1) rows = 1;
        if (y < top) {
            if (x >= W() - g.kbm - dp(42) && kb_clip_offset + rows < total)
                kb_clip_offset += rows;
            else if (x >= W() - g.kbm - dp(86) && kb_clip_offset > 0)
                kb_clip_offset -= rows;
            else if (x < g.kbm + dp(40)) kb_clip_open = 0;
            need_redraw = 1;
            return;
        }
        int row = (y - top) / row_h;
        int idx = row >= 0 && row < rows ? kb_clip_index(kb_clip_offset + row) : -1;
        if (idx >= 0) {
            char payload[160] = "";
            if (nv_clip_text(idx, payload, sizeof(payload)) >= 0) {
                tl_end();
                kb_insert(payload);
            }
            kb_clip_open = 0;
        }
        need_redraw = 1;
        return;
    }
    if (kb_panel_tap(&g, x, y)) {
        char ins[768];
        while (kb_panel_take_text(ins, sizeof(ins))) {
            if (kb_mode == 6 || kb_mode == 7) {
                for (char *p = ins; *p; p++) {
                    if ((unsigned char)*p >= 32 && (unsigned char)*p < 127) {
                        char cb[2] = { *p, 0 };
                        kb_insert(cb);
                    }
                }
            } else {
                tl_end();
                kb_insert(ins);
            }
        }
        need_redraw = 1;
        return;
    }
    int tool = kb_tool_hit(&g, x, y);
    if (tool >= 0) {
        if (tool == 0) space = 1;
        else if (tool == 1) toast("No GIF support");
        else if (tool == 2) toast("No stickers");
        else if (tool == 3) toast("No emoji font");
        else if (tool == 4) screen = SCR_SETTINGS;
        else if (tool == 5) {
            if (kb_mode == 1 || kb_mode == 6 || kb_mode == 7) {
                toast("Paste unavailable for secure or numeric input");
            } else {
                kb_clip_open = 1;
                kb_clip_offset = 0;
            }
        } else toast("No microphone input");
        need_redraw = 1;
        return;
    }
    const struct kb_key *k = kb_hit(&g, kb_page, x, y);
    if (!k)
        return;
    switch (k->code) {
			case K_CHAR: {
				char lb[2] = { k->label[0], 0 };
				if (lb[0] >= 'a' && lb[0] <= 'z' && kb_shift) {
					lb[0] -= 32;
					kb_shift = 0;
				}
				int alpha = ((lb[0] | 32) >= 'a' &&
					     (lb[0] | 32) <= 'z');
				if (kb_vi && alpha && kb_mode != 1 && kb_mode != 2 &&
				    kb_mode != 6 && kb_mode != 7) {
					tl_key(lb[0]);
				} else {
					tl_end();
					kb_insert(lb);
				}
				break;
			}
			case K_SHIFT:
				kb_shift = !kb_shift;
				break;
			case K_BACK:
				tl_backspace();
				break;
			case K_PAGE:
				if (kb_mode != 6) kb_page = !kb_page;
				break;
			case K_LANG:
				if (kb_mode == 6 || kb_mode == 7) break;
				kb_vi = !kb_vi;
				state_set(STATE_DIR "/kb_vi", kb_vi);
				tl_end();
				toast(kb_vi ? "Telex: Vietnamese on" :
					      "Telex: Vietnamese off");
				break;
			case K_GLOBE:
				toast("Only English is available");
				break;
			case K_EMOJI:
				toast("No emoji font");
				break;
			case K_SPACE:
				tl_end();
				kb_insert(" ");
				break;
			case K_ENTER:
				if (kb_mode == 1 && screen == SCR_WIFI)
					wifi_commit();
				else if (kb_mode == 2) {
					snprintf(url_text, sizeof(url_text), "%s", kb_text);
					kb_close();
					browser_go();
				} else if (kb_mode == 3) {
					char cmd[192];
					snprintf(cmd, sizeof(cmd),
						 "date -u -s '%s' 2>/dev/null; "
						 "date -u +'%%Y-%%m-%%d %%H:%%M:%%S' > /opt/state/time",
						 kb_text);
					(void)system(cmd);
					kb_close();
				} else if (kb_mode == 4) {
					snprintf(ai_input, sizeof(ai_input), "%s", kb_text);
					kb_close();
					ai_send();
				} else if (kb_mode >= 5 && kb_mode <= 7) {
					/* system IME: hand the text to the requesting app */
					ime_finish(1);
					kb_close();
				} else
					kb_close();
				break;
			}
	need_redraw = 1;
	return;
}

/* ---------- Wi-Fi: network chooser ----------
 * Scan and join go through /sbin/wpa_cli; DHCP and PSK derivation live in
 * /usr/bin/wifi-join so the task log stays shell-free. */

static int wnet_open(const struct wnet *n)
{
	return !strstr(n->flags, "WPA") && !strstr(n->flags, "RSN") &&
	       !strstr(n->flags, "WEP") && !strstr(n->flags, "EAP");
}

/* Flag scanned SSIDs that already have a saved network so tapping them can
 * reassociate without asking for the password again. */
static void wifi_mark_saved(void)
{
	const char *paths[] = { "/opt/wifi/wpa_supplicant.conf",
				"/etc/wpa_supplicant.conf" };
	for (size_t p = 0; p < sizeof(paths) / sizeof(paths[0]); p++) {
		FILE *f = fopen(paths[p], "r");
		if (!f)
			continue;
		char line[256];
		while (fgets(line, sizeof(line), f)) {
			char *q = strstr(line, "ssid=\"");
			if (!q)
				continue;
			q += 6;
			char *e = strchr(q, '"');
			if (!e)
				continue;
			*e = 0;
			for (int i = 0; i < nwnets; i++)
				if (!strcmp(wnets[i].ssid, q))
					wnets[i].saved = 1;
		}
		fclose(f);
	}
}

static void wifi_parse_scan(void)
{
	nwnets = 0;
	FILE *f = fopen("/tmp/wifi-scan", "r");
	if (!f)
		return;
	char line[256];
	int first = 1;
	while (fgets(line, sizeof(line), f) && nwnets < MAX_WNET) {
		if (first) {
			first = 0;
			if (strstr(line, "bssid"))
				continue;
		}
		char *sv = NULL;
		char *bssid = strtok_r(line, "\t\n", &sv);
		char *freq = strtok_r(NULL, "\t\n", &sv);
		char *sig = strtok_r(NULL, "\t\n", &sv);
		char *flags = strtok_r(NULL, "\t\n", &sv);
		char *ssid = strtok_r(NULL, "\t\n", &sv);
		if (!bssid || !freq || !sig || !flags || !ssid || !ssid[0])
			continue;
		int dup = -1;
		for (int i = 0; i < nwnets; i++)
			if (!strcmp(wnets[i].ssid, ssid)) { dup = i; break; }
		int s = atoi(sig);
		if (dup >= 0) {
			if (s > wnets[dup].sig) {
				wnets[dup].sig = s;
				wnets[dup].freq = atoi(freq);
				snprintf(wnets[dup].flags, sizeof(wnets[dup].flags), "%s", flags);
			}
			continue;
		}
		struct wnet *n = &wnets[nwnets];
		snprintf(n->ssid, sizeof(n->ssid), "%s", ssid);
		snprintf(n->flags, sizeof(n->flags), "%s", flags);
		n->freq = atoi(freq);
		n->sig = s;
		n->saved = 0;
		nwnets++;
	}
	fclose(f);

	/* strongest first */
	for (int i = 1; i < nwnets; i++) {
		struct wnet tmp = wnets[i];
		int j = i - 1;
		while (j >= 0 && wnets[j].sig < tmp.sig) {
			wnets[j + 1] = wnets[j];
			j--;
		}
		wnets[j + 1] = tmp;
	}

	wifi_mark_saved();
}

static void wifi_scan(void)
{
	if (!wifi_avail) {
		toast("Wi-Fi hardware not available");
		return;
	}
	wifi_off = 0;
	wnet_sel = -1;
	start_task("/sbin/wpa_cli -i wlan0 scan >/dev/null 2>&1; sleep 4; "
		   "/sbin/wpa_cli -i wlan0 scan_results > /tmp/wifi-scan 2>&1; "
		   "echo SCAN-OK", TASK_SCAN);
	screen = SCR_BUSY;
	need_redraw = 1;
}

/* wrap s in single quotes for /bin/sh */
static void shq(char *dst, size_t n, const char *s)
{
	size_t o = 0;
	if (o + 1 < n) dst[o++] = '\'';
	for (; *s && o + 4 < n; s++) {
		if (*s == '\'') {
			memcpy(dst + o, "'\\''", 4);
			o += 4;
		} else {
			dst[o++] = *s;
		}
	}
	if (o + 1 < n) dst[o++] = '\'';
	dst[o] = 0;
}

static void wifi_connect(int i, const char *pass)
{
	if (i < 0 || i >= nwnets)
		return;
	if (strchr(wnets[i].ssid, '"') || strchr(wnets[i].ssid, '\\')) {
		toast("Network name not supported");
		return;
	}
	char qs[128], qp[256], cmd[512];
	shq(qs, sizeof(qs), wnets[i].ssid);
	shq(qp, sizeof(qp), pass && pass[0] ? pass : "-");
	snprintf(cmd, sizeof(cmd), "/usr/bin/wifi-join %s %s", qs, qp);
	snprintf(task_label, sizeof(task_label), "%s", wnets[i].ssid);
	start_task(cmd, TASK_WIFI);
	screen = SCR_BUSY;
	need_redraw = 1;
}

static void wifi_commit(void)
{
	if (wnet_sel < 0 || wnet_sel >= nwnets) {
		kb_close();
		need_redraw = 1;
		return;
	}
	if (kb_len < 8 || kb_len > 63) {
		toast("WPA password must be 8-63 characters");
		return;
	}
	char pass[64];
	snprintf(pass, sizeof(pass), "%s", kb_text);
	int i = wnet_sel;
	kb_close();
	wifi_connect(i, pass);
}

static void wifi_open(void)
{
	if (!wifi_avail) {
		toast("Wi-Fi hardware not available");
		return;
	}
	wifi_off = 0;
	wnet_sel = -1;
	/* Show the last scan at once; only block on the very first open. */
	if (nwnets == 0 && access("/tmp/wifi-scan", R_OK) == 0)
		wifi_parse_scan();
	if (nwnets > 0) {
		screen = SCR_WIFI;
		need_redraw = 1;
		return;
	}
	wifi_scan();
}

struct wifi_geo {
	int card_y, card_h, y0, rh, rgap, maxrows;
};

static void wifi_geo(struct wifi_geo *g)
{
	g->card_y = body_y() + dp(8);
	g->card_h = dp(64);
	g->y0 = g->card_y + g->card_h + dp(10);
	g->rh = dp(48);
	g->rgap = dp(6);
	g->maxrows = (body_bottom() - g->y0 + g->rgap) / (g->rh + g->rgap);
	if (g->maxrows < 1) g->maxrows = 1;
}

static void draw_wifi(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	app_bar("WI-FI", wifi_link && wifi_ssid[0] ? wifi_ssid : NULL);
	app_back();

	struct wifi_geo g;
	wifi_geo(&g);
	int x = margin, w = W() - 2 * margin;

	panel(x, g.card_y, w, g.card_h, NV_PANEL, NV_BORDER);
	const char *state;
	uint32_t scol;
	char sub[96];
	if (!wifi_avail) {
		state = "Hardware unavailable";
		scol = NV_DANGER;
		snprintf(sub, sizeof(sub), "wlan0 is not present");
	} else if (wifi_link && wifi_ip[0]) {
		state = "Connected";
		scol = NV_ACCENT;
		snprintf(sub, sizeof(sub), "%s   %s", wifi_ssid, wifi_ip);
	} else if (wifi_link) {
		state = "No IP address";
		scol = NV_WARN;
		snprintf(sub, sizeof(sub), "%s", wifi_ssid);
	} else {
		state = "Not connected";
		scol = NV_DIM;
		snprintf(sub, sizeof(sub), "Tap a network to join");
	}
	icon_wifi(x + dp(18), g.card_y + dp(22), wifi_avail ? scol : NV_FAINT);
	nv_text(x + dp(42), g.card_y + dp(6), 3, scol, state);
	char tr[96];
	trunc_txt(tr, sizeof(tr), sub, w - dp(100), 2);
	nv_text(x + dp(42), g.card_y + dp(32), 2, NV_DIM, tr);
	if (wifi_link) {
		int bars = wifi_sig >= -50 ? 4 : wifi_sig >= -60 ? 3 :
			   wifi_sig >= -70 ? 2 : 1;
		icon_signal(x + w - dp(10), g.card_y + dp(30), bars, NV_TEXT, NV_FAINT);
	}

	int maxoff = nwnets > g.maxrows ? nwnets - g.maxrows : 0;
	if (wifi_off > maxoff) wifi_off = maxoff;
	if (wifi_off < 0) wifi_off = 0;

	for (int i = wifi_off, shown = 0; i < nwnets && shown < g.maxrows;
	     i++, shown++) {
		struct wnet *n = &wnets[i];
		int ry = g.y0 + shown * (g.rh + g.rgap);
		int cur = wifi_link && wifi_ssid[0] && !strcmp(n->ssid, wifi_ssid);
		panel(x, ry, w, g.rh, NV_PANEL, cur ? NV_ACCENT : NV_BORDER);
		icon_center(x + dp(2), ry, g.rh, g.rh, "wifi",
			    cur ? NV_ACCENT : NV_DIM);
		char nm[64];
		trunc_txt(nm, sizeof(nm), n->ssid, w - dp(96), 3);
		nv_text(x + dp(36), ry + dp(4), 3, cur ? NV_ACCENT : NV_TEXT, nm);
		char info[96];
		snprintf(info, sizeof(info), "%s   %s   %d dBm",
			 wnet_open(n) ? "Open" : "Secured",
			 n->freq > 4000 ? "5 GHz" : "2.4 GHz", n->sig);
		nv_text(x + dp(36), ry + dp(32), 2, NV_DIM, info);
		int bars = n->sig >= -50 ? 4 : n->sig >= -60 ? 3 :
			   n->sig >= -70 ? 2 : 1;
		icon_signal(x + w - dp(10), ry + dp(22), bars,
			    cur ? NV_ACCENT : NV_TEXT, NV_BORDER);
	}
	if (nwnets == 0)
		nv_text_center(g.y0 + dp(60), 3, NV_DIM, "No networks found");

	if (kb_open) {
		/* password sheet above the keyboard */
		struct kb_geo kg;
		kb_geo(&kg);
		nv_fill(0, sb_h, W(), kg.y - sb_h, NV_BG);
		int py = kg.y - dp(150);
		panel(margin, py, W() - 2 * margin, dp(136), NV_PANEL, NV_ACCENT);
		nv_text(margin + dp(8), py + dp(8), 2, NV_DIM, "JOIN NETWORK");
		char nm[64] = "";
		if (wnet_sel >= 0 && wnet_sel < nwnets)
			trunc_txt(nm, sizeof(nm), wnets[wnet_sel].ssid,
			      W() - 2 * margin - dp(24), 3);
		nv_text(margin + dp(8), py + dp(24), 3, NV_TEXT, nm);
		int fy = py + dp(60);
		rrect(margin + dp(8), fy, W() - 2 * margin - dp(16), dp(30), dp(8),
		      NV_BG);
		nv_frame(margin + dp(8), fy, W() - 2 * margin - dp(16), dp(30), 2,
			 NV_BORDER);
		char mask[40];
		if (kb_len == 0) {
			snprintf(mask, sizeof(mask), "Password");
		} else {
			int m = kb_len > 24 ? 24 : kb_len;
			for (int i = 0; i < m; i++) mask[i] = '*';
			mask[m] = '_';
			mask[m + 1] = 0;
		}
		nv_text(margin + dp(16), fy + dp(7), 2, kb_len ? NV_TEXT : NV_DIM,
			mask);
		nv_text(margin + dp(8), py + dp(104), 2, NV_DIM,
			"Enter connects, Hide cancels");
		draw_toast(sb_h + dp(10));
		draw_keyboard();
	} else {
		nav_btn(0, 1, "Scan", NV_BLUE, 0);
		draw_toast(nav_y() - dp(8) - 32);
	}
	home_indicator();

}

/* ---------- home: three spaces ---------- */

static int space_item_count(void)
{
	return nbuiltin() + napps;
}

static void space_item(int i, struct dock_item *it)
{
	memset(it, 0, sizeof(*it));
	if (i < nbuiltin()) {
		it->kind = 1;
		it->bi = i;
		it->label = dock_builtin[i].label;
		it->icon = dock_builtin[i].icon;
		it->col = dock_builtin[i].col;
		return;
	}
	int ai = i - nbuiltin();
	it->kind = 2;
	it->app = ai;
	it->label = apps[ai].name;
	it->icon = app_icon_name(apps[ai].name);
	it->col = app_colors[ai % 10];
}

/* case-insensitive substring match for the apps filter */
static int contains_ci(const char *hay, const char *needle)
{
	if (!needle[0])
		return 1;
	for (; *hay; hay++) {
		const char *h = hay, *n = needle;
		while (*h && *n) {
			char a = *h, b = *n;
			if (a >= 'A' && a <= 'Z') a += 32;
			if (b >= 'A' && b <= 'Z') b += 32;
			if (a != b)
				break;
			h++;
			n++;
		}
		if (!*n)
			return 1;
	}
	return 0;
}

static int space_match(int i)
{
	if (!kb_text[0])
		return 1;
	struct dock_item it;
	space_item(i, &it);
	return contains_ci(it.label, kb_text);
}

static int space_vis_count(void)
{
	int n = 0;
	for (int i = 0; i < space_item_count(); i++)
		if (space_match(i))
			n++;
	return n;
}

/* map the v-th visible entry to its registry index */
static int space_vis_item(int v, struct dock_item *it)
{
	int k = 0;
	for (int i = 0; i < space_item_count(); i++) {
		if (!space_match(i))
			continue;
		if (k == v) {
			space_item(i, it);
			return i;
		}
		k++;
	}
	return -1;
}

/* the filter box and keyboard shorten the grid */
static int apps_grid_y(const struct home_geo *g)
{
	return kb_open ? sb_h + dp(48) : g->grid_y;
}

static int apps_bottom(const struct home_geo *g)
{
	if (kb_open) {
		struct kb_geo k;
		kb_geo(&k);
		return k.y - dp(8);
	}
	return g->dots_y - dp(12);
}

static int apps_rows_vis(const struct home_geo *g)
{
	int r = (apps_bottom(g) - apps_grid_y(g) + gutter) / (g->tile_h + gutter);
	return r < 1 ? 1 : r;
}

static int apps_rows_total(const struct home_geo *g)
{
	return (space_vis_count() + g->cols - 1) / g->cols;
}

static void apps_clamp(const struct home_geo *g)
{
	int maxrow = apps_rows_total(g) - apps_rows_vis(g);
	if (maxrow < 0) maxrow = 0;
	if (apps_off > maxrow) apps_off = maxrow;
	if (apps_off < 0) apps_off = 0;
}

static int apps_hit(const struct home_geo *g, int x, int y)
{
	int rows = apps_rows_vis(g);
	int total = space_vis_count();
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < g->cols; c++) {
			int i = (apps_off + r) * g->cols + c;
			if (i >= total)
				return -1;
			int cx = margin + c * (g->tile_w + gutter);
			int cy = apps_grid_y(g) + r * (g->tile_h + gutter);
			if (x >= cx && x < cx + g->tile_w && y >= cy && y < cy + g->tile_h)
				return i;
		}
	return -1;
}

/* system card: title + CPU/RAM/storage gauges (+ battery row when tall) */
static void system_card(int x, int y, int w, int h, int compact)
{
	card(x, y, w, h, dp(16), 0x1a1640, 0x0d1030);
	icon_center(x + dp(6), y + dp(6), dp(20), dp(20), "chip", NV_MAGENTA);
	nv_text(x + dp(28), y + dp(10), compact ? 2 : 3, NV_TEXT, "System");
	nv_text_right(x + w - dp(10), y + dp(10), compact ? 2 : 3, NV_DIM, ">");

	int gd = compact ? dp(24) : dp(44);
	int gx0 = x + (w - (3 * gd + 2 * dp(8))) / 2;
	int gy = y + (compact ? dp(24) : dp(34));
	int met = si.mem_total_kb > 0
		? (si.mem_total_kb - si.mem_free_kb) * 100 / si.mem_total_kb : 0;
	struct statvfs sv;
	int sto = 0;
	if (statvfs(APPS_DIR, &sv) == 0 && sv.f_blocks > 0)
		sto = (int)((sv.f_blocks - sv.f_bavail) * 100 / sv.f_blocks);
	int vals[3] = { si.cpu_pct, met, sto };
	uint32_t gcols[3] = { NV_MAGENTA, NV_GREEN, NV_CYAN };
	const char *glbl[3] = { "CPU", "RAM", "Storage" };
	for (int i = 0; i < 3; i++) {
		char v[8];
		snprintf(v, sizeof(v), "%d%%", vals[i]);
		int gx = gx0 + i * (gd + dp(8));
		gauge(gx + gd / 2, gy + gd / 2, gd, vals[i], gcols[i], v);
		nv_text(gx + (gd - nv_textw(2, glbl[i])) / 2, gy + gd + dp(2), 2,
			NV_DIM, glbl[i]);
	}
	if (compact)
		return;
	int bry = y + h - dp(24);
	char bat[64];
	uint32_t bcol = battery_label(bat, sizeof(bat));
	icon_center(x + dp(6), bry - dp(10), dp(16), dp(16), "battery", bcol);
	nv_text(x + dp(28), bry - dp(8), 2, bcol, bat);
	if (bat_display() >= 0 && bat_display() <= 15)
		icon_blit(x + dp(28) + nv_textw(2, bat) + dp(4), bry - dp(10),
			  "alert", 1, NV_DANGER);
}

/* calendar card: weekday + day number (+ month and events when tall) */
static void calendar_card(int x, int y, int w, int h, int compact)
{
	struct tm tm;
	time_t t = time(NULL);
	localtime_r(&t, &tm);
	static const char *wd_l[] = { "Sunday", "Monday", "Tuesday", "Wednesday",
				      "Thursday", "Friday", "Saturday" };
	static const char *mo_l[] = { "January", "February", "March", "April", "May",
				      "June", "July", "August", "September",
				      "October", "November", "December" };
	card(x, y, w, h, dp(16), 0x2a1650, 0x150d38);
	icon_center(x + dp(6), y + dp(6), dp(20), dp(20), "calendar", NV_MAGENTA);
	nv_text(x + dp(28), y + dp(10), compact ? 2 : 3, NV_TEXT, "Today");
	nv_text_right(x + w - dp(10), y + dp(10), compact ? 2 : 3, NV_DIM, ">");
	char day[4];
	snprintf(day, sizeof(day), "%02d", tm.tm_mday);
	if (compact) {
		nv_text(x + dp(8), y + dp(22), 2, NV_TEXT, wd_l[tm.tm_wday]);
		nv_text(x + dp(8), y + dp(34), 4, NV_MAGENTA, day);
		nv_text(x + dp(8) + nv_textw(4, day) + dp(8), y + dp(48), 3,
			NV_DIM, mo_l[tm.tm_mon]);
		return;
	}
	nv_text(x + dp(8), y + dp(28), 3, NV_TEXT, wd_l[tm.tm_wday]);
	nv_text(x + dp(8), y + dp(42), 9, NV_MAGENTA, day);
	nv_text(x + dp(8), y + dp(96), 3, NV_DIM, mo_l[tm.tm_mon]);
	nv_fill(x + dp(8), y + dp(112), w - dp(16), 2, NV_BORDER);
	nv_text(x + dp(8), y + dp(118), 2, NV_DIM, "No events");
}

/* dashboard space: clock, media widget, search, system/calendar */
static void draw_space_dash(const struct home_geo *g)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char big[8], date[48];
	snprintf(big, sizeof(big), "%02d:%02d", tm.tm_hour, tm.tm_min);
	static const char *wd[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
	static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
				    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	snprintf(date, sizeof(date), "%s, %02d %s %d", wd[tm.tm_wday], tm.tm_mday,
		 mo[tm.tm_mon], tm.tm_year + 1900);

	nv_text(margin, g->hero_y, land() ? 7 : 11, NV_TEXT, big);
	nv_text(margin, g->date_y, 3, NV_DIM, date);
	int up = strstr(si.net_state, "up") != NULL;
	char net[96];
	int nn;
	if (up && si.net_ip[0])
		nn = snprintf(net, sizeof(net), "USB %s", si.net_ip);
	else
		nn = snprintf(net, sizeof(net), "USB link %s", up ? "up" : "down");
	if (wifi_link && wifi_ssid[0])
		snprintf(net + nn, sizeof(net) - nn, "   Wi-Fi %s", wifi_ssid);
	char tr[96];
	trunc_txt(tr, sizeof(tr), net, W() - 2 * margin, 2);
	nv_text(margin, g->net_y, 2, up || wifi_link ? NV_SKY : NV_DIM, tr);

	draw_media(g->feat_x, g->feat_y, g->feat_w, g->feat_h);

	/* search bar: jumps to the apps space (left column in landscape) */
	int sh = g->search_h;
	int swid = land() ? col_span(2) : W() - 2 * margin;
	rrect(margin, g->search_y, swid, sh, sh / 2, NV_BORDER);
	rrect(margin + 2, g->search_y + 2, swid - 4, sh - 4, sh / 2 - 2, NV_PANEL2);
	int scy = g->search_y + sh / 2;
	icon_blit(margin + dp(12), scy - dp(8), "search", 2, NV_DIM);
	nv_text(margin + dp(30), scy - 24, 3, NV_DIM, "Search apps, files...");
	icon_blit(margin + swid - dp(42), scy - dp(8), "mic", 2, NV_DIM);
	icon_blit(margin + swid - dp(20), scy - dp(8), "scan", 2, NV_DIM);

	system_card(margin, g->cards_y, g->card_w, g->card_h, land());
	calendar_card(g->card2_x, g->cards_y, g->card_w, g->card_h, land());
}

/* apps space: responsive 5-column icon grid over the whole app registry */
static void draw_space_apps(const struct home_geo *g)
{
	apps_clamp(g);
	if (kb_open) {
		/* live filter field above the grid */
		int fy = sb_h + dp(8), fh = dp(32);
		rrect(margin, fy, W() - 2 * margin, fh, fh / 2, NV_BORDER);
		rrect(margin + 2, fy + 2, W() - 2 * margin - 4, fh - 4, fh / 2 - 2, NV_PANEL2);
		icon_blit(margin + dp(10), fy + (fh - 24) / 2, "search", 1, NV_DIM);
		char line[80];
		if (kb_text[0])
			snprintf(line, sizeof(line), "%s_", kb_text);
		else
			snprintf(line, sizeof(line), "Search apps");
		char tr[80];
		trunc_txt(tr, sizeof(tr), line, W() - 2 * margin - dp(48), 3);
		nv_text(margin + dp(24), fy + (fh - 48) / 2, 3,
			kb_text[0] ? NV_TEXT : NV_DIM, tr);
	}
	int rows = apps_rows_vis(g);
	int total = space_vis_count();
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < g->cols; c++) {
			int i = (apps_off + r) * g->cols + c;
			if (i >= total)
				break;
			struct dock_item it;
			space_vis_item(i, &it);
			int x = margin + c * (g->tile_w + gutter);
			int y = apps_grid_y(g) + r * (g->tile_h + gutter);
			int ic = dp(40);
			app_icon(x + (g->tile_w - ic) / 2, y, ic, it.col, it.icon);
			char nm[64];
			trunc_txt(nm, sizeof(nm), it.label, g->tile_w, 2);
			nv_text(x + (g->tile_w - nv_textw(2, nm)) / 2, y + ic + dp(4),
				2, NV_TEXT, nm);
		}
	if (total == 0)
		nv_text_center(apps_grid_y(g) + dp(40), 3, NV_DIM,
			       kb_text[0] ? "No matches" : "No apps installed");
}

/* Settings is a standalone screen (an app in PXA terms), not a Home tab.
 * The list is a 4-column grid in landscape so it fits the short screen. */
static void settings_geo(int i, int *x, int *y, int *w, int *h)
{
	if (land()) {
		const int cols = 4, gap = dp(4), rh = dp(44);
		int cw = (W() - 2 * margin - 3 * gap) / cols;
		*x = margin + (i % cols) * (cw + gap);
		*y = body_y() + dp(16) + (i / cols) * (rh + gap);
		*w = cw;
		*h = rh;
	} else {
		const int gap = dp(4), rh = dp(50);
		*x = margin;
		*y = body_y() + dp(16) + i * (rh + gap);
		*w = W() - 2 * margin;
		*h = rh;
	}
}

static void draw_settings(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	app_bar("SETTINGS", "NovaLinux");
	for (int i = 0; i < set_count(); i++) {
		int x, y, w, h;
		settings_geo(i, &x, &y, &w, &h);
		panel(x, y, w, h, NV_PANEL, NV_BORDER);
		int ic = dp(30);
		app_icon(x + dp(6), y + (h - ic) / 2, ic,
			 settings_items[i].col, settings_items[i].icon);
		char lbl[64];
		trunc_txt(lbl, sizeof(lbl), settings_items[i].label,
			  w - dp(72), land() ? 2 : 3);
		nv_text(x + dp(44), y + (h - 16 * (land() ? 2 : 3)) / 2,
			land() ? 2 : 3, NV_TEXT, lbl);
		nv_text_right(x + w - dp(8), y + (h - 16 * (land() ? 2 : 3)) / 2,
			land() ? 2 : 3, NV_DIM, ">");
	}
	home_indicator();

}

static void draw_space_dots(const struct home_geo *g)
{
	for (int i = 0; i < 2; i++)
		disc(W() / 2 + (i * 2 - 1) * dp(5), g->dots_y + dp(3), dp(3),
		     i == space ? NV_ACCENT : NV_FAINT);
}

static void draw_home(void)
{
	struct home_geo g;
	home_geo(&g);
	media_refresh();
	wallpaper();
	status_bar();
	if (space == 1)
		draw_space_apps(&g);
	else
		draw_space_dash(&g);
	if (kb_open) {
		draw_keyboard();
		struct kb_geo kg;
		kb_geo(&kg);
		draw_toast(kg.y - dp(14));
	} else {
		draw_space_dots(&g);
		dock_draw(&g);
		draw_toast(g.dots_y - dp(16));
	}
	if (drag_kind) {
		int sz = dp(44);
		app_icon(drag_x - sz / 2, drag_y - sz / 2 - dp(12), sz, drag_col, drag_icon);
	}
	home_indicator();

}


static void draw_busy(int tick)
{
	wallpaper();
	tint_rect(0, 0, W(), H(), 0x000000, 80);
	status_bar();
	const char *t = task_type == TASK_INSTALL ? "Installing app" :
			task_type == TASK_SCAN ? "Scanning Wi-Fi networks" :
			task_type == TASK_WIFI ? "Connecting to Wi-Fi" :
			task_type == TASK_SD ? "Mounting SD card" :
			"Fetching store index";
	app_bar(t, NULL);
	static const char *spin[] = { "|", "/", "-", "\\" };
	nv_text_center(body_y() + dp(8), 4, NV_ACCENT, spin[tick % 4]);

	int x = margin, y = body_y() + dp(48), w = W() - 2 * margin;
	int h = body_bottom() - y;
	panel(x, y, w, h, NV_PANEL, NV_BORDER);
	int lh = dp(12);
	int lines = h / lh - 2;
	int total = 0;
	for (char *p = task_log; *p; p++) if (*p == '\n') total++;
	if (total < 1) total = 1;
	int skip = total > lines ? total - lines : 0;
	int ln = 0;
	char line[256];
	char *p = task_log;
	while (*p) {
		char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if (len >= sizeof(line)) len = sizeof(line) - 1;
		memcpy(line, p, len);
		line[len] = 0;
		if (ln >= skip && ln < skip + lines) {
			char tr[200];
			trunc_txt(tr, sizeof(tr), line, w - dp(16), 2);
			nv_text(x + dp(8), y + dp(8) + (ln - skip) * lh, 2, NV_DIM, tr);
		}
		ln++;
		if (!nl) break;
		p = nl + 1;
	}
	nv_text_center(nav_y() + (nav_h - 32) / 2, 2, NV_DIM, "Please wait...");
	home_indicator();

}

struct confirm_geo {
	int x, y, w, h, row_h, row_gap, row_y0;
};

static void confirm_geo(struct confirm_geo *g)
{
	g->w = W() - 2 * margin - dp(16);
	g->row_h = dp(40);
	g->row_gap = dp(6);
	g->row_y0 = dp(52);
	g->h = dp(12) + dp(40) + 3 * g->row_h + 2 * g->row_gap + dp(12);
	g->x = (W() - g->w) / 2;
	g->y = (H() - g->h) / 2;
}

static void draw_confirm(void)
{
	draw_home();
	struct confirm_geo g;
	confirm_geo(&g);
	nv_fill(g.x - dp(2), g.y - dp(2), g.w + dp(4), g.h + dp(4), NV_BG);
	panel(g.x, g.y, g.w, g.h, NV_PANEL, NV_ACCENT);
	nv_text_center(g.y + dp(12), 4, NV_TEXT, "POWER");
	const char *rows[3] = { "Reboot", "Power off", "Cancel" };
	for (int i = 0; i < 3; i++) {
		int rx = g.x + dp(8), rw = g.w - dp(16);
		int ry = g.y + g.row_y0 + i * (g.row_h + g.row_gap);
		int sel = (i == confirm_focus);
		nv_fill(rx, ry, rw, g.row_h, sel ? NV_PANEL2 : NV_PANEL);
		if (sel) nv_frame(rx, ry, rw, g.row_h, 3, i == 2 ? NV_TEXT : NV_WARN);
		nv_text(rx + dp(8), ry + (g.row_h - 16 * 3) / 2, 3,
			i == 2 ? NV_TEXT : (i == 1 ? NV_DANGER : NV_WARN), rows[i]);
	}

}

struct result_geo {
	int ok_y, msg_y, btn_x, btn_y, btn_w, btn_h;
};

static void result_geo(struct result_geo *g)
{
	g->ok_y = H() * 38 / 100;
	g->msg_y = g->ok_y + dp(80);
	g->btn_w = dp(160);
	g->btn_h = dp(48);
	g->btn_x = (W() - g->btn_w) / 2;
	g->btn_y = H() * 72 / 100;
}

/* ---------- SHA-256 for the device PIN ---------- */
static uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256_hex(const char *s, char out[65])
{
	uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
			  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	static const uint32_t k[64] = {
		0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
		0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
		0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
		0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
		0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
		0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
		0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
		0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
	uint8_t msg[64];
	size_t n = strlen(s);
	if (n > 55) n = 55;   /* PINs are short: single block */
	memcpy(msg, s, n);
	msg[n] = 0x80;
	memset(msg + n + 1, 0, 63 - n);
	uint64_t bits = (uint64_t)n * 8;
	for (int i = 0; i < 8; i++)
		msg[63 - i] = (uint8_t)(bits >> (8 * i));
	uint32_t w[64];
	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)msg[i * 4] << 24 | (uint32_t)msg[i * 4 + 1] << 16 |
		       (uint32_t)msg[i * 4 + 2] << 8 | msg[i * 4 + 3];
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
	for (int i = 0; i < 64; i++) {
		uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
		uint32_t ch = (e & f) ^ (~e & g);
		uint32_t t1 = hh + S1 + ch + k[i] + w[i];
		uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
		uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = S0 + mj;
		hh = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	h[0] += a; h[1] += b; h[2] += c; h[3] += d;
	h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
	for (int i = 0; i < 8; i++)
		sprintf(out + i * 8, "%08x", h[i]);
}

/* ---------- shared 4-digit PIN keypad ---------- */
struct pinpad_geo { int x0, y0, bw, bh, gapx, gapy; };

static void pinpad_geo(struct pinpad_geo *g)
{
	if (land()) {
		/* right half: a shorter keypad that fits the landscape height */
		g->bw = dp(52);
		g->bh = dp(44);
		g->gapx = dp(8);
		g->gapy = dp(6);
		int kw = 3 * g->bw + 2 * g->gapx;
		int rx = W() / 2 + dp(24);
		g->x0 = rx + (W() - margin - rx - kw) / 2;
		int total = 4 * g->bh + 3 * g->gapy;
		g->y0 = H() - ind_h - dp(12) - total;
		return;
	}
	g->bw = dp(68);
	g->bh = dp(60);
	g->gapx = dp(10);
	g->gapy = dp(8);
	g->x0 = (W() - (3 * g->bw + 2 * g->gapx)) / 2;
	g->y0 = H() * 58 / 100;
}

static void draw_pinpad(const struct pinpad_geo *g)
{
	static const char *k[12] = { "1", "2", "3", "4", "5", "6",
				     "7", "8", "9", "DEL", "0", "" };
	for (int i = 0; i < 12; i++) {
		if (!k[i][0])
			continue;
		int cx = g->x0 + (i % 3) * (g->bw + g->gapx);
		int cy = g->y0 + (i / 3) * (g->bh + g->gapy);
		panel(cx, cy, g->bw, g->bh, NV_PANEL, NV_BORDER);
		int ts = !strcmp(k[i], "DEL") ? 2 : 3;
		nv_text(cx + (g->bw - nv_textw(ts, k[i])) / 2,
			cy + (g->bh - 16 * ts) / 2, ts, NV_TEXT, k[i]);
	}
}

/* returns digit 0-9, -1 delete, -2 empty slot, -3 miss */
static int pinpad_hit(const struct pinpad_geo *g, int x, int y)
{
	for (int i = 0; i < 12; i++) {
		int cx = g->x0 + (i % 3) * (g->bw + g->gapx);
		int cy = g->y0 + (i / 3) * (g->bh + g->gapy);
		if (x < cx || x >= cx + g->bw || y < cy || y >= cy + g->bh)
			continue;
		if (i == 9) return -1;
		if (i == 11) return -2;
		return i == 10 ? 0 : i + 1;
	}
	return -3;
}

static void pin_dots_at(int cx, int y, int filled, int bad)
{
	for (int i = 0; i < 4; i++) {
		int x = cx + (i - 2) * dp(34) + dp(17);
		if (i < filled) {
			disc(x, y, dp(8), bad ? NV_DANGER : NV_ACCENT);
		} else {
			disc(x, y, dp(8), NV_PANEL2);
			disc(x, y, dp(5), NV_BG);
		}
	}
}

static void draw_pin_dots(int y, int filled, int bad)
{
	pin_dots_at(W() / 2, y, filled, bad);
}

static void draw_result(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	struct result_geo g;
	result_geo(&g);
	nv_text_center(g.ok_y, 5, result_ok ? NV_ACCENT : NV_DANGER,
		       result_ok ? "DONE" : "FAILED");
	char msg[64];
	trunc_txt(msg, sizeof(msg), result_msg, W() - 2 * margin, 3);
	nv_text_center(g.msg_y, 3, NV_TEXT, msg);
	panel(g.btn_x, g.btn_y, g.btn_w, g.btn_h, NV_PANEL2, NV_ACCENT);
	nv_text(g.btn_x + (g.btn_w - nv_textw(3, "OK")) / 2,
		g.btn_y + (g.btn_h - 48) / 2, 3, NV_ACCENT, "OK");
	home_indicator();

}

static void draw_lock(void)
{
	wallpaper();

	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char big[8], date[64];
	snprintf(big, sizeof(big), "%02d:%02d", tm.tm_hour, tm.tm_min);
	static const char *wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
	static const char *mo[] = { "January", "February", "March", "April", "May", "June",
				    "July", "August", "September", "October", "November", "December" };
	snprintf(date, sizeof(date), "%s, %d %s", wd[tm.tm_wday], tm.tm_mday, mo[tm.tm_mon]);
	char bat[64];
	uint32_t bcol = battery_label(bat, sizeof(bat));
	int bad = lock_bad && time(NULL) < lock_bad;
	int show_pin = pin_stored[0] && !bedtime;

	if (land()) {
		/* clock on the left half, keypad on the right */
		int lx = W() / 4;
		int cy = H() * 12 / 100;
		nv_text(lx - nv_textw(10, big) / 2, cy, 10, NV_TEXT, big);
		nv_text(lx - nv_textw(3, date) / 2, cy + dp(36), 3, NV_DIM, date);
		if (bat_display() >= 0)
			nv_text(lx - nv_textw(2, bat) / 2, cy + dp(62), 2, bcol, bat);
		int dv = cy + dp(84);
		nv_rrect(lx - dp(40), dv, dp(80), dp(2), dp(1),
			 bedtime ? NV_PURPLE : NV_ACCENT);
		if (show_pin) {
			nv_text(lx - nv_textw(3, "Enter PIN") / 2, dv + dp(12),
				3, NV_DIM, "Enter PIN");
			if (bad)
				nv_text(lx - nv_textw(2, "Wrong PIN - try again") / 2,
					dv + dp(40), 2, NV_DANGER,
					"Wrong PIN - try again");
			pin_dots_at(lx, dv + dp(66), lock_len, bad);
			struct pinpad_geo pg;
			pinpad_geo(&pg);
			draw_pinpad(&pg);
		} else {
			const char *m1 = bedtime ? "Good night - tap to wake" : "tap to unlock";
			const char *m2 = bedtime ? "Bedtime mode" : "NovaLinux";
			nv_text(lx - nv_textw(3, m1) / 2, dv + dp(20), 3, NV_DIM, m1);
			nv_text(lx - nv_textw(2, m2) / 2, dv + dp(52), 2,
				bedtime ? NV_PURPLE : NV_FAINT, m2);
		}
	} else {
		int cy = H() * 27 / 100;
		nv_text_center(cy, 16, NV_TEXT, big);
		nv_text_center(cy + dp(96), 4, NV_DIM, date);
		if (bat_display() >= 0)
			nv_text_center(cy + dp(136), 3, bcol, bat);
		nv_rrect(W() / 2 - dp(40), H() * 52 / 100, dp(80), dp(2), dp(1),
			 bedtime ? NV_PURPLE : NV_ACCENT);
		if (show_pin) {
			nv_text_center(H() * 47 / 100, 3, NV_DIM, "Enter PIN");
			if (bad)
				nv_text_center(H() * 47 / 100 + dp(24), 2, NV_DANGER,
					       "Wrong PIN - try again");
			draw_pin_dots(H() * 52 / 100, lock_len, bad);
			struct pinpad_geo pg;
			pinpad_geo(&pg);
			draw_pinpad(&pg);
		} else {
			nv_text_center(H() * 55 / 100, 3, NV_DIM,
				       bedtime ? "Good night - tap to wake" : "tap to unlock");
			nv_text_center(H() * 60 / 100, 2, bedtime ? NV_PURPLE : NV_FAINT,
				       bedtime ? "Bedtime mode" : "NovaLinux");
		}
	}
	/* a hidden status bar is revealed by the first pull-down */
	if (bar_reveal) {
		if (time(NULL) < bar_reveal)
			status_bar();
		else
			bar_reveal = 0;
	}
	home_indicator();

}

/* ---------- Control Center ---------- */
#define CC_D     dp(48)   /* connectivity tile size */
#define CC_PAD   dp(22)
#define CC_GAP   dp(24)   /* room for the label under the top row */

struct quick_geo {
	int land;
	int y0;
	int clx, cly, clw;              /* 2x2 connectivity cluster */
	int ccd;                       /* connectivity tile size          */
	int bpx, bpy, bpw, bph;         /* brightness pill (vertical) */
	int volx;                      /* volume pill (same metrics) */
	int mx, mw, media_y, media_h;  /* now playing */
	int cy0, cd, cslot;            /* toggle tiles */
	int info_y;                    /* USB/WLAN status line */
};

static void quick_geo(struct quick_geo *g)
{
	g->land = land();
	g->y0 = sb_h + dp(16);
	g->clx = margin;
	if (g->land) {
		/* everything in one row of columns: cluster, two vertical
		 * pills, then now playing filling the remaining width */
		g->cly = g->y0 + dp(12);
		g->clw = 2 * CC_D + CC_GAP + 2 * CC_PAD;
		g->ccd = CC_D;
		g->bpw = dp(56);
		g->bph = g->clw;
		g->bpx = g->clx + g->clw + dp(20);
		g->volx = g->bpx + g->bpw + dp(20);
		g->bpy = g->cly;
		g->mx = g->volx + g->bpw + dp(20);
		g->mw = W() - margin - g->mx;
		g->media_y = g->cly;
		g->media_h = dp(104);
		g->cd = dp(44);
		g->cy0 = g->cly + g->clw + dp(24) + g->cd / 2;
		g->info_y = g->cy0 + g->cd / 2 + dp(32);
		return;
	}
	g->cly = g->y0 + dp(16);
	g->clw = col_span(2);
	g->ccd = (g->clw - CC_GAP - 2 * CC_PAD) / 2;
	g->bpx = col_x(2);
	g->volx = col_x(3);
	g->bpy = g->cly;
	g->bpw = col_w;
	g->bph = g->clw;
	g->mx = margin;
	g->mw = W() - 2 * margin;
	g->media_y = g->cly + g->clw + dp(16);
	g->media_h = dp(104);
	g->cd = dp(52);
	g->cslot = col_w + gutter;
	g->cy0 = g->media_y + g->media_h + dp(24) + g->cd / 2;
	g->info_y = g->cy0 + g->cd / 2 + dp(44) + g->cd + dp(8);
}

/* toggle grid: 4x2 in portrait, a single row of 8 in landscape */
static void toggle_center(const struct quick_geo *g, int i, int *cx, int *cy)
{
	if (g->land) {
		int slot = (W() - 2 * margin) / 8;
		*cx = margin + slot / 2 + i * slot;
		*cy = g->cy0;
		return;
	}
	*cx = margin + col_w / 2 + (i % 4) * g->cslot;
	*cy = g->cy0 + (i / 4) * (g->cd + dp(4) + 32 + dp(12));
}

static void cluster_center(const struct quick_geo *g, int i, int *cx, int *cy)
{
	*cx = g->clx + CC_PAD + g->ccd / 2 + (i % 2) * (g->ccd + CC_GAP);
	*cy = g->cly + CC_PAD + g->ccd / 2 + (i / 2) * (g->ccd + CC_GAP);
}

static int volume = 50;   /* 0..100, persisted in /opt/state/volume */

/* speaker level: kept in memory, persisted on release */
static void volume_set_ex(int v, int persist)
{
	if (v < 0) v = 0;
	if (v > 100) v = 100;
	if (v != volume) {
		volume = v;
		need_redraw = 1;
	}
	if (persist) {
		state_set(STATE_DIR "/volume", volume);
		FILE *f = fopen(STATE_DIR "/media.ctl", "a");
		if (f) {
			fprintf(f, "volume %d\n", volume);
			fclose(f);
		}
	}
}

/* brightness follows the finger inside the pill */
static void brightness_from_y(int y, int persist)
{
	struct quick_geo g;
	quick_geo(&g);
	int ty = g.bpy + dp(40), th = g.bph - dp(80);
	int pct = (ty + th - y) * 100 / th;
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	int old = brightness;
	set_brightness_ex(256 + pct * (4095 - 256) / 100, persist);
	if (brightness != old)
		need_redraw = 1;
}

/* volume follows the finger inside its pill */
static void volume_from_y(int y, int persist)
{
	struct quick_geo g;
	quick_geo(&g);
	int ty = g.bpy + dp(40), th = g.bph - dp(80);
	int pct = (ty + th - y) * 100 / th;
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	volume_set_ex(pct, persist);
}

/* slider drag inside the Control Center: the target pill is locked for the
 * whole drag so jitter across the gutter cannot flip between them */
static int slider_target;   /* 0 none, 1 brightness, 2 volume */

static void quick_slider(int x, int y, int persist)
{
	struct quick_geo g;
	quick_geo(&g);
	if (!slider_target)
		slider_target = x < g.volx ? 1 : 2;
	if (slider_target == 1)
		brightness_from_y(y, persist);
	else
		volume_from_y(y, persist);
	if (persist)
		slider_target = 0;
}

/* circular arrow for the rotate toggle (the icon set has no asset) */
static void rotate_glyph(int cx, int cy, int d, uint32_t col)
{
	static const int ux[24] = { 1000, 966, 866, 707, 500, 259, 0, -259,
		-500, -707, -866, -966, -1000, -966, -866, -707,
		-500, -259, 0, 259, 500, 707, 866, 966 };
	static const int uy[24] = { 0, 259, 500, 707, 866, 966, 1000, 966,
		866, 707, 500, 259, 0, -259, -500, -707,
		-866, -966, -1000, -966, -866, -707, -500, -259 };
	int r = d * 30 / 100;
	int th = d / 11;
	if (th < 2) th = 2;
	/* three-quarter ring, gap at the top */
	for (int i = 2; i <= 17; i++) {
		int x = cx + ux[i] * r / 1000;
		int y = cy + uy[i] * r / 1000;
		nv_fill(x - th / 2, y - th / 2, th, th, col);
	}
	/* arrow head on the right end of the gap, pointing clockwise */
	int ax = cx + ux[1] * r / 1000;
	int ay = cy + uy[1] * r / 1000;
	for (int k = 0; k < th * 3; k += 2) {
		int hh = th * 2 - k / 2;
		if (hh <= 0) break;
		nv_fill(ax - th + k, ay - hh, 2, hh * 2, col);
	}
}

/* Fluent toggle tile: rounded square, hue-filled when on, hairline when
 * off, label underneath. Used by both the connectivity cluster and the
 * quick-action grid. */
static void quick_circle(int cx, int cy, int d, const char *icon,
			 const char *label, int on, int avail, uint32_t col)
{
	int x = cx - d / 2, y = cy - d / 2;
	int r = d * 34 / 100;
	uint32_t fill = on && avail ? col :
		(avail ? NV_PANEL2 : nv_mix(NV_PANEL2, NV_BORDER, 60));
	if (on && avail) {
		nv_rrect(x, y, d, d, r, fill);
	} else {
		nv_rrect_outline(x, y, d, d, r, dp(1),
				 avail ? NV_BORDER : NV_DIVIDER);
		nv_rrect(x + dp(1), y + dp(1), d - dp(2), d - dp(2),
			 r > dp(1) ? r - dp(1) : 0, fill);
	}
	int lum = ((int)((col >> 16) & 0xff) * 299 +
		   (int)((col >> 8) & 0xff) * 587 +
		   (int)(col & 0xff) * 114) / 1000;
	uint32_t ic = !avail ? NV_FAINT : on ? (lum > 150 ? 0x0c1013 : 0xffffff)
					   : NV_DIM;
	if (!strcmp(icon, "rotate"))
		rotate_glyph(cx, cy, d, ic);
	else
		icon_center(x, y, d, d, icon, ic);
	int lts = d >= dp(50) ? 2 : 1;
	nv_text(cx - nv_textw(lts, label) / 2, cy + d / 2 + dp(6), lts,
		!avail ? NV_FAINT : on ? NV_TEXT : NV_DIM, label);
}

static void draw_quick(void)
{
	/* no full home redraw: the panel covers everything below the status
	 * bar, which keeps slider drags flicker-free */
	media_refresh();
	nv_fill(0, 0, W(), sb_h, NV_BG);
	status_bar();
	nv_fill(0, sb_h, W(), H() - sb_h, NV_BG);
	struct quick_geo g;
	quick_geo(&g);

	/* header */
	nv_text(margin, g.y0, 2, NV_DIM, "CONTROL CENTER");
	char bat[64];
	uint32_t hbcol = battery_label(bat, sizeof(bat));
	nv_text_right(W() - margin, g.y0, 2, hbcol, bat);

	/* connectivity cluster: airplane / Wi-Fi / Bluetooth / DND */
	panel(g.clx, g.cly, g.clw, g.clw, NV_PANEL, NV_BORDER);
	static const char *cicon[4] = { "airplane", "wifi", "bluetooth", "moon" };
	static const char *clabel[4] = { "Airplane", "Wi-Fi", "Bluetooth", "DND" };
	static const uint32_t ccol[4] = { NV_ORANGE, NV_BLUE, NV_BLUE, NV_PURPLE };
	for (int i = 0; i < 4; i++) {
		int cx, cy;
		cluster_center(&g, i, &cx, &cy);
		int on = i == 0 ? st_air :
			 i == 1 ? (wifi_avail && wifi_link && wifi_ssid[0]) :
			 i == 2 ? st_bt : st_dnd;
		int avail = i == 1 ? wifi_avail : i == 2 ? bt_avail : 1;
		quick_circle(cx, cy, g.ccd, cicon[i], clabel[i], on, avail, ccol[i]);
	}

	/* brightness pill (vertical, like the reference) */
	int bpct = (brightness - 256) * 100 / (4095 - 256);
	int pr = g.bpw / 2;
	nv_rrect_outline(g.bpx, g.bpy, g.bpw, g.bph, pr, dp(1), NV_BORDER);
	nv_rrect(g.bpx + dp(1), g.bpy + dp(1), g.bpw - dp(2), g.bph - dp(2),
		 pr > dp(1) ? pr - dp(1) : 0, NV_PANEL2);
	{
		int ty = g.bpy + dp(40), th = g.bph - dp(80);
		int fh = th * bpct / 100;
		if (fh > 0)
			nv_rrect(g.bpx + dp(6), ty + th - fh, g.bpw - dp(12), fh, dp(8), NV_TEXT);
	}
	disc(g.bpx + g.bpw / 2, g.bpy + dp(16), dp(7), NV_WARN);
	{
		char ps[8];
		snprintf(ps, sizeof(ps), "%d%%", bpct);
		nv_text(g.bpx + (g.bpw - nv_textw(2, ps)) / 2, g.bpy + g.bph - dp(24),
			2, NV_DIM, ps);
	}

	/* volume pill (vertical) */
	nv_rrect_outline(g.volx, g.bpy, g.bpw, g.bph, pr, dp(1), NV_BORDER);
	nv_rrect(g.volx + dp(1), g.bpy + dp(1), g.bpw - dp(2), g.bph - dp(2),
		 pr > dp(1) ? pr - dp(1) : 0, NV_PANEL2);
	{
		int ty = g.bpy + dp(40), th = g.bph - dp(80);
		int fh = th * volume / 100;
		if (fh > 0)
			nv_rrect(g.volx + dp(6), ty + th - fh, g.bpw - dp(12), fh, dp(8),
			     NV_ACCENT2);
	}
	icon_center(g.volx, g.bpy + dp(8), g.bpw, dp(24), "music", NV_TEXT);
	{
		char ps[8];
		snprintf(ps, sizeof(ps), "%d%%", volume);
		nv_text(g.volx + (g.bpw - nv_textw(2, ps)) / 2, g.bpy + g.bph - dp(24),
			2, NV_DIM, ps);
	}

	/* now playing */
	draw_media(g.mx, g.media_y, g.mw, g.media_h);

	/* Fluent tile grid */
	static const char *ticon[8] = { "bolt", "moon", "lock", "power",
					"files", "recents", "settings", "rotate" };
	static const char *tlabel[8] = { "Torch", "Theme", "Lock", "Power",
					 "Files", "Recent", "Settings", "Rotate" };
	static const uint32_t tcol[8] = { 0xf3b34d, 0x2bb095, NV_BLUE, 0xff5d5d,
					  NV_ORANGE, NV_MAGENTA, NV_PURPLE, NV_BLUE };
	int ton[8] = { st_torch, !nv_theme_is_dark(), 0, 0, 0, 0, 0,
		       nv_rotation() != 0 };
	for (int i = 0; i < 8; i++) {
		int cx, cy;
		toggle_center(&g, i, &cx, &cy);
		quick_circle(cx, cy, g.cd, ticon[i], tlabel[i], ton[i], 1, tcol[i]);
	}

	/* status lines */
	char line[128], wl[64];
	snprintf(line, sizeof(line), "USB %s  %s",
		 strstr(si.net_state, "up") ? "UP" : "DOWN",
		 si.net_ip[0] ? si.net_ip : "no address");
	if (wifi_link && wifi_ip[0])
		snprintf(wl, sizeof(wl), "WLAN %s", wifi_ssid);
	else if (wifi_avail && wifi_link)
		snprintf(wl, sizeof(wl), "WLAN no address");
	else
		snprintf(wl, sizeof(wl), "WLAN %s",
			 wifi_avail ? "not connected" : "unavailable");
	nv_text(margin, g.info_y, 2, NV_DIM, line);
	nv_text(margin, g.info_y + dp(14), 2, NV_DIM, wl);

	draw_toast(H() - ind_h - dp(8) - 32);
	home_indicator();

}

struct recents_geo {
	int y0, cw, ch, gap, maxrows;
};

static void recents_geo(struct recents_geo *g)
{
	g->gap = gutter;
	g->cw = col_span(2);
	g->ch = dp(180);
	g->y0 = body_y() + dp(16);
	g->maxrows = (body_bottom() - g->y0 + g->gap) / (g->ch + g->gap);
	if (g->maxrows < 1) g->maxrows = 1;
}

static void draw_recents(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	app_bar("RECENT APPS", NULL);
	struct recents_geo g;
	recents_geo(&g);

	int drawn = 0;
	for (int i = 0; i < nrecent && drawn < g.maxrows * 2; i++) {
		int ai = app_index(recent_ids[i]);
		if (ai < 0)
			continue;
		int col = drawn % 2, row = drawn / 2;
		int x = col_x(col * 2);
		int y = g.y0 + row * (g.ch + g.gap);
		panel(x, y, g.cw, g.ch, NV_PANEL, NV_BORDER);
		int ic = dp(40), ix = x + (g.cw - ic) / 2, iy = y + dp(8);
		static const uint32_t colors[] = { 0x2bb095, NV_BLUE, 0xf3b34d, 0xba68c8, 0xff5d5d, 0x4db6ac };
		app_icon(ix, iy, ic, colors[ai % 6], app_icon_name(apps[ai].name));
		char nm[64];
		trunc_txt(nm, sizeof(nm), apps[ai].name, g.cw - dp(8), 2);
		nv_text(x + (g.cw - nv_textw(2, nm)) / 2, y + g.ch - dp(48), 2, NV_TEXT, nm);
		nv_text(x + (g.cw - nv_textw(2, "OPEN")) / 2, y + g.ch - dp(24), 2, NV_ACCENT, "OPEN");
		drawn++;
	}
	if (drawn == 0) {
		nv_text_center(g.y0 + dp(80), 3, NV_DIM, "No recent apps");
		nv_text_center(g.y0 + dp(120), 2, NV_DIM, "Apps appear here after they run");
	}
	nv_text_center(nav_y() + (nav_h - 32) / 2, 2, NV_FAINT,
		       "swipe up: home    hold a card + flick up: close");
	if (drag_kind == 4) {
		int sz = dp(44);
		app_icon(drag_x - sz / 2, drag_y - sz / 2 - dp(12), sz, drag_col, drag_icon);
	}
	home_indicator();

}

/* long-press source: an icon in the apps space or the dock (any space) */
static void handle_long(int x, int y)
{
	if (screen == SCR_RECENTS) {
		/* hold a card, then flick it up to force-close the app */
		struct recents_geo g;
		recents_geo(&g);
		int drawn = 0;
		for (int i = 0; i < nrecent && drawn < g.maxrows * 2; i++) {
			int ai = app_index(recent_ids[i]);
			if (ai < 0)
				continue;
			int cx = col_x((drawn % 2) * 2);
			int cy = g.y0 + (drawn / 2) * (g.ch + g.gap);
			if (x >= cx && x < cx + g.cw && y >= cy && y < cy + g.ch) {
				drag_kind = 4;
				drag_app = ai;
				drag_icon = app_icon_name(apps[ai].name);
				drag_col = app_colors[ai % 10];
				drag_x = x;
				drag_y = y;
				drag_sy = y;
				drag_moved = 0;
				need_redraw = 1;
				return;
			}
			drawn++;
		}
		return;
	}
	if (screen != SCR_HOME || kb_open)
		return;
	struct home_geo g;
	home_geo(&g);
	if (space == 1) {
		int i = apps_hit(&g, x, y);
		if (i >= 0) {
			struct dock_item it;
			space_vis_item(i, &it);
			if (it.kind == 1) {
				drag_kind = 3;
				snprintf(drag_id, sizeof(drag_id), "%s",
					 dock_builtin[it.bi].id);
			} else {
				drag_kind = 1;
				drag_app = it.app;
				snprintf(drag_id, sizeof(drag_id), "%s", apps[it.app].id);
			}
			drag_icon = it.icon;
			drag_col = it.col;
			drag_x = x;
			drag_y = y;
			need_redraw = 1;
			return;
		}
	}
	int slot = home_hit_dock(x, y);
	if (slot >= 0) {
		struct dock_item it;
		dock_resolve(slot, &it);
		if (it.kind == 0)
			return;
		drag_kind = 2;
		drag_slot = slot;
		drag_icon = it.icon;
		drag_col = it.col;
		drag_x = x;
		drag_y = y;
		need_redraw = 1;
	}
}

/* ---------- file manager ---------- */

#define FILES_MAX 128

struct fentry {
	char name[64];
	unsigned int size;
	int dir;
};

static struct fentry fents[FILES_MAX];
static int nfents;
static char files_path[192] = "/";
static int files_off;

static char view_path[192];
static char view_text[4096];
static int view_off;

/* external microSD: the card shows up as mmcblk1; init mounts it at SD_MNT */
static int sd_mounted(void)
{
	FILE *f = fopen("/proc/mounts", "r");
	if (!f)
		return 0;
	char line[256], dev[64], mnt[128];
	int ok = 0;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%63s %127s", dev, mnt) == 2 && !strcmp(mnt, SD_MNT))
			ok = 1;
	}
	fclose(f);
	return ok;
}

static int sd_present(void)
{
	return access(SD_DEV, F_OK) == 0;
}

static int fent_cmp(const void *a, const void *b)
{
	const struct fentry *ea = a, *eb = b;
	int ua = !strcmp(ea->name, ".."), ub = !strcmp(eb->name, "..");
	if (ua != ub) return ub - ua;
	if (ea->dir != eb->dir) return eb->dir - ea->dir;
	return strcmp(ea->name, eb->name);
}

static void files_join(const char *name)
{
	if (!strcmp(name, "..")) {
		char *slash = strrchr(files_path, '/');
		if (slash && slash != files_path)
			*slash = 0;
		else
			snprintf(files_path, sizeof(files_path), "/");
		return;
	}
	int n = strlen(files_path);
	snprintf(files_path + n, sizeof(files_path) - n, "%s%s",
		 n && files_path[n - 1] == '/' ? "" : "/", name);
}

static void scan_files(void)
{
	if (!strncmp(files_path, SD_MNT, strlen(SD_MNT)) && !sd_mounted()) {
		snprintf(files_path, sizeof(files_path), "/");
		toast("SD card removed");
	}
	nfents = 0;
	DIR *d = opendir(files_path);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && nfents < FILES_MAX) {
		if (!strcmp(de->d_name, "."))
			continue;
		if (!strcmp(de->d_name, "..") && !strcmp(files_path, "/"))
			continue;
		struct fentry *e = &fents[nfents];
		memset(e, 0, sizeof(*e));
		snprintf(e->name, sizeof(e->name), "%s", de->d_name);
		char p[320];
		snprintf(p, sizeof(p), "%s%s%s", files_path,
			 strcmp(files_path, "/") ? "/" : "", de->d_name);
		struct stat st;
		if (stat(p, &st) == 0) {
			e->dir = S_ISDIR(st.st_mode);
			e->size = (unsigned int)st.st_size;
		}
		nfents++;
	}
	closedir(d);
	qsort(fents, nfents, sizeof(fents[0]), fent_cmp);
}

static void files_open_at(const char *p)
{
	snprintf(files_path, sizeof(files_path), "%s", p);
	files_off = 0;
	scan_files();
	screen = SCR_FILES;
	need_redraw = 1;
}

static void files_open(void)
{
	files_off = 0;
	scan_files();
	screen = SCR_FILES;
	need_redraw = 1;
}

/* mount an already inserted card on demand; the init watcher does this too,
 * but the button should not make the user wait for the next 10 s poll */
static void sd_mount(void)
{
	start_task("mkdir -p " SD_MNT "; "
		   "for p in /dev/mmcblk1p* " SD_DEV "; do "
		   "[ -b \"$p\" ] || continue; "
		   "for t in exfat vfat; do "
		   "mount -t $t -o rw,umask=000 \"$p\" " SD_MNT
		   " 2>/dev/null && { echo SD-OK; exit 0; }; "
		   "done; done; echo SD-FAIL", TASK_SD);
	screen = SCR_BUSY;
	need_redraw = 1;
}

static void sd_open(void)
{
	if (sd_mounted())
		files_open_at(SD_MNT);
	else if (sd_present())
		sd_mount();
	else {
		toast("No SD card");
		need_redraw = 1;
	}
}

struct files_geo {
	int y0, rh, rgap, maxrows;
	int btn_y, btn_h;
};

static void files_geo(struct files_geo *g)
{
	g->y0 = body_y() + dp(24);
	g->rh = dp(48);
	g->rgap = dp(4);
	g->maxrows = (body_bottom() - g->y0 + g->rgap) / (g->rh + g->rgap);
	if (g->maxrows < 1) g->maxrows = 1;
	g->btn_y = nav_y() + dp(6);
	g->btn_h = nav_h - dp(12);
}

static void draw_files(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	char cnt[32];
	snprintf(cnt, sizeof(cnt), "%d items", nfents);
	app_bar("FILES", cnt);

	char path[192];
	trunc_txt(path, sizeof(path), files_path, W() - 2 * margin, 2);
	nv_text(margin, body_y() + dp(4), 2, NV_SKY, path);

	struct files_geo g;
	files_geo(&g);
	int maxoff = nfents > g.maxrows ? nfents - g.maxrows : 0;
	if (files_off > maxoff) files_off = maxoff;
	if (files_off < 0) files_off = 0;
	for (int i = files_off, shown = 0; i < nfents && shown < g.maxrows;
	     i++, shown++) {
		struct fentry *e = &fents[i];
		int x = margin, w = W() - 2 * margin;
		int y = g.y0 + shown * (g.rh + g.rgap);
		panel(x, y, w, g.rh, NV_PANEL, NV_BORDER);
		app_icon(x + dp(6), y + dp(6), dp(36), e->dir ? NV_ORANGE : NV_BLUE,
			 e->dir ? "files" : "notes");
		char nm[64];
		trunc_txt(nm, sizeof(nm), e->name, w - dp(120), 3);
		nv_text(x + dp(48), y + (g.rh - 48) / 2, 3, NV_TEXT, nm);
		char meta[32];
		if (e->dir)
			snprintf(meta, sizeof(meta), "DIR");
		else if (e->size >= 1024)
			snprintf(meta, sizeof(meta), "%u KB", e->size / 1024);
		else
			snprintf(meta, sizeof(meta), "%u B", e->size);
		nv_text_right(x + w - dp(8), y + (g.rh - 32) / 2, 2, NV_DIM, meta);
	}
	if (nfents == 0)
		nv_text_center(g.y0 + dp(40), 3, NV_DIM, "Empty or unreadable");

	int in_sd = !strncmp(files_path, SD_MNT, strlen(SD_MNT));
	nav_btn(0, 5, "Up", NV_BLUE, 0);
	nav_btn(1, 5, "Root", NV_TEXT, 0);
	nav_btn(2, 5, "Apps", NV_ACCENT, 0);
	nav_btn(3, 5, "SD", sd_mounted() ? NV_GREEN : NV_DIM, in_sd);
	nav_btn(4, 5, "Drives", NV_CYAN, 0);
	draw_toast(nav_y() - dp(8) - 32);
	home_indicator();

}

/* ---------- drives ---------- */

#define MAX_DRIVES 48

struct drive {
	char dev[24];
	char name[24];
	unsigned long long blocks;   /* 1 KiB units from /proc/partitions */
	char mnt[64];
};

static struct drive drives[MAX_DRIVES];
static int ndrives;
static int drives_off;

static void scan_drives(void)
{
	static char gname[96][24];
	unsigned gsect[96];
	memset(gname, 0, sizeof(gname));
	memset(gsect, 0, sizeof(gsect));
	FILE *gp = popen("/usr/bin/gptnames 2>/dev/null", "r");
	if (gp) {
		char line[160];
		while (fgets(line, sizeof(line), gp)) {
			char nm[24];
			unsigned pn = 0, sec = 0;
			if (sscanf(line, "%23s %u %u", nm, &pn, &sec) == 3 && pn < 96) {
				snprintf(gname[pn], sizeof(gname[pn]), "%s", nm);
				gsect[pn] = sec;
			}
		}
		pclose(gp);
	}
	ndrives = 0;
	FILE *f = fopen("/proc/partitions", "r");
	if (!f)
		return;
	char line[160];
	while (fgets(line, sizeof(line), f) && ndrives < MAX_DRIVES) {
		unsigned maj = 0, min = 0;
		unsigned long long blocks = 0;
		char nm[40];
		if (sscanf(line, " %u %u %llu %39s", &maj, &min, &blocks, nm) != 4)
			continue;
		if (strncmp(nm, "mmcblk0p", 8))
			continue;
		int pn = atoi(nm + 8);
		struct drive *d = &drives[ndrives];
		memset(d, 0, sizeof(*d));
		snprintf(d->dev, sizeof(d->dev), "/dev/%s", nm);
		if (pn < 96 && gname[pn][0])
			snprintf(d->name, sizeof(d->name), "%s", gname[pn]);
		else
			snprintf(d->name, sizeof(d->name), "part%d", pn);
		d->blocks = blocks;
		ndrives++;
	}
	fclose(f);
	f = fopen("/proc/mounts", "r");
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char dev[64], mnt[80];
		if (sscanf(line, "%63s %79s", dev, mnt) != 2)
			continue;
		for (int i = 0; i < ndrives; i++)
			if (!strcmp(drives[i].dev, dev))
				snprintf(drives[i].mnt, sizeof(drives[i].mnt), "%s", mnt);
	}
	fclose(f);
}

static void draw_drives(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	char cnt[32];
	snprintf(cnt, sizeof(cnt), "%d drives", ndrives);
	app_bar("DRIVES", cnt);

	int y0 = body_y() + dp(16), rh = dp(52), gap = dp(6);
	int maxrows = (nav_y() - dp(16) - y0) / (rh + gap);
	if (maxrows < 1) maxrows = 1;
	int maxoff = ndrives > maxrows ? ndrives - maxrows : 0;
	if (drives_off > maxoff) drives_off = maxoff;
	if (drives_off < 0) drives_off = 0;
	for (int i = drives_off; i < ndrives && i < drives_off + maxrows; i++) {
		struct drive *d = &drives[i];
		int y = y0 + (i - drives_off) * (rh + gap);
		panel(margin, y, W() - 2 * margin, rh, NV_PANEL,
		      d->mnt[0] ? NV_ACCENT : NV_BORDER);
		int ic = dp(30);
		app_icon(margin + dp(6), y + (rh - ic) / 2, ic,
			 d->mnt[0] ? NV_GREEN : NV_BLUE, "files");
		char nm[32];
		trunc_txt(nm, sizeof(nm), d->name, W() - 2 * margin - dp(120), 3);
		nv_text(margin + dp(44), y + dp(4), 3, NV_TEXT, nm);
		char sub[96];
		snprintf(sub, sizeof(sub), "%s  %llu MB", d->dev, d->blocks / 1024);
		nv_text(margin + dp(44), y + dp(26), 2, NV_DIM, sub);
		if (d->mnt[0]) {
			char m[48];
			trunc_txt(m, sizeof(m), d->mnt, dp(80), 2);
			nv_text_right(W() - margin - dp(8), y + (rh - 32) / 2, 2,
				      NV_ACCENT, m);
		} else {
			nv_text_right(W() - margin - dp(8), y + (rh - 32) / 2, 2,
				      NV_DIM, "not mounted");
		}
	}
	if (ndrives == 0)
		nv_text_center(y0 + dp(40), 3, NV_DIM, "No block devices");
	nav_btn(0, 1, "Files", NV_TEXT, 0);
	home_indicator();

}

static void open_view(int idx)
{
	char p[320];
	snprintf(p, sizeof(p), "%s%s%s", files_path,
		 strcmp(files_path, "/") ? "/" : "", fents[idx].name);
	FILE *f = fopen(p, "r");
	if (!f) {
		toast("Cannot open file");
		return;
	}
	int n = fread(view_text, 1, sizeof(view_text) - 1, f);
	fclose(f);
	view_text[n] = 0;
	int bad = 0;
	for (int i = 0; i < n; i++) {
		unsigned char c = view_text[i];
		if (c == 0 || c < 9 || (c > 10 && c < 32))
			bad++;
	}
	if (bad > n / 20)
		snprintf(view_text, sizeof(view_text), "Binary file (%u bytes)",
			 fents[idx].size);
	snprintf(view_path, sizeof(view_path), "%s", p);
	view_off = 0;
	screen = SCR_VIEW;
	need_redraw = 1;
}

static void draw_view(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	const char *base = strrchr(view_path, '/');
	char nm[40];
	trunc_txt(nm, sizeof(nm), base ? base + 1 : view_path, W() - 2 * margin, 3);
	app_bar("VIEW", nm);

	int x = margin, y0 = body_y() + dp(8), lh = dp(12);
	int maxl = (body_bottom() - y0) / lh;
	int total = 1;
	for (const char *q = view_text; *q; q++)
		if (*q == '\n') total++;
	if (view_off > total - 1) view_off = total - 1;
	if (view_off < 0) view_off = 0;
	int li = 0, shown = 0;
	const char *p = view_text;
	char line[128];
	while (*p && shown < maxl) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if (li >= view_off) {
			if (len >= sizeof(line)) len = sizeof(line) - 1;
			memcpy(line, p, len);
			line[len] = 0;
			if (len && line[len - 1] == '\r') line[len - 1] = 0;
			char tr[128];
			trunc_txt(tr, sizeof(tr), line, W() - 2 * margin, 2);
			nv_text(x, y0 + shown * lh, 2, NV_TEXT, tr);
			shown++;
		}
		li++;
		if (!nl) break;
		p = nl + 1;
	}
	nav_btn(0, 1, "Back", NV_TEXT, 0);
	draw_toast(nav_y() - dp(8) - 32);
	home_indicator();

}

/* ---------- gallery ----------
 * Photos come from /opt/state/DCIM (camera JPEGs) and its Screenshots
 * subdirectory. Thumbnails are decoded with stb_image and cached in a small
 * round-robin table; the full frame is decoded only for the viewer.
 */

#define GALLERY_DIR   "/opt/state/DCIM"
#define MAX_PHOTOS    256
#define GTH_N         18
#define GTH_W         320
#define GTH_H         420

struct photo {
	char path[320];
	time_t mtime;
};

static struct photo photos[MAX_PHOTOS];
static int nphotos;
static int photo_sel;
static int gallery_off;
static int gallery_more;

static const char *gallery_root = GALLERY_DIR;

struct gthumb {
	char path[320];
	time_t mtime;
	unsigned char *px;   /* NULL = decode failed, do not retry */
};

static struct gthumb gth[GTH_N];
static int gth_next;
static int gth_loads;

static unsigned char *photo_px;
static int photo_w, photo_h;
static int photo_loaded = -1;

/* pinch zoom: scale applied on top of the fit size, anchored to the zoom
 * in effect when the two-finger gesture began */
#define PHOTO_ZOOM_MAX 6.0f
static float photo_zoom = 1.0f;
static float photo_zoom0 = 1.0f;
static int photo_pinch;

static int photo_ext_ok(const char *name)
{
	const char *dot = strrchr(name, '.');
	if (!dot)
		return 0;
	return !strcasecmp(dot, ".png") || !strcasecmp(dot, ".jpg") ||
	       !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".bmp") ||
	       !strcasecmp(dot, ".gif");
}

static int photo_cmp(const void *a, const void *b)
{
	const struct photo *pa = a, *pb = b;
	if (pa->mtime != pb->mtime)
		return pa->mtime < pb->mtime ? 1 : -1;
	return strcmp(pb->path, pa->path);
}

static void photo_add(const char *dir, const char *name)
{
	if (nphotos >= MAX_PHOTOS)
		return;
	char p[320];
	snprintf(p, sizeof(p), "%s/%s", dir, name);
	struct stat st;
	if (stat(p, &st) != 0 || !S_ISREG(st.st_mode))
		return;
	struct photo *ph = &photos[nphotos++];
	snprintf(ph->path, sizeof(ph->path), "%s", p);
	ph->mtime = st.st_mtime;
}

static void scan_photos(void)
{
	nphotos = 0;
	DIR *d = opendir(gallery_root);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d)) && nphotos < MAX_PHOTOS)
			if (e->d_name[0] != '.' && photo_ext_ok(e->d_name))
				photo_add(gallery_root, e->d_name);
		closedir(d);
	}
	char sub[352];
	snprintf(sub, sizeof(sub), "%s/Screenshots", gallery_root);
	d = opendir(sub);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d)) && nphotos < MAX_PHOTOS)
			if (e->d_name[0] != '.' && photo_ext_ok(e->d_name))
				photo_add(sub, e->d_name);
		closedir(d);
	}
	qsort(photos, nphotos, sizeof(photos[0]), photo_cmp);
	gallery_off = 0;
	photo_sel = 0;
}

static struct gthumb *gthumb_find(const char *path, time_t mt)
{
	for (int i = 0; i < GTH_N; i++)
		if (gth[i].px || gth[i].path[0])
			if (gth[i].mtime == mt && !strcmp(gth[i].path, path))
				return &gth[i];
	return NULL;
}

/* fit a decoded frame into the fixed thumbnail box, black bars */
static unsigned char *gthumb_make(unsigned char *src, int w, int h)
{
	unsigned char *dst = calloc(1, (size_t)GTH_W * GTH_H * 3);
	if (!dst)
		return NULL;
	int dw = GTH_W, dh = (int)((long)h * GTH_W / w);
	if (dh > GTH_H) {
		dh = GTH_H;
		dw = (int)((long)w * GTH_H / h);
	}
	int ox = (GTH_W - dw) / 2, oy = (GTH_H - dh) / 2;
	for (int y = 0; y < dh; y++) {
		int sy = (int)((long)y * h / dh);
		for (int x = 0; x < dw; x++) {
			int sx = (int)((long)x * w / dw);
			memcpy(dst + ((size_t)(oy + y) * GTH_W + ox + x) * 3,
			       src + ((size_t)sy * w + sx) * 3, 3);
		}
	}
	return dst;
}

static unsigned char *gthumb_get(const char *path, time_t mt)
{
	struct gthumb *t = gthumb_find(path, mt);
	if (t)
		return t->px;
	if (gth_loads >= 2) {   /* spread decoding over a few frames */
		gallery_more = 1;
		return NULL;
	}
	gth_loads++;
	int w = 0, h = 0, n = 0;
	unsigned char *src = stbi_load(path, &w, &h, &n, 3);
	t = &gth[gth_next++ % GTH_N];
	free(t->px);
	t->px = NULL;
	t->mtime = mt;
	snprintf(t->path, sizeof(t->path), "%s", path);
	if (!src)
		return NULL;
	t->px = gthumb_make(src, w, h);
	stbi_image_free(src);
	return t->px;
}

static struct {
	int x0, y0, cw, th, gap, cols, rows_vis, rows_total;
} gal_geo;

static void gallery_geo(void)
{
	gal_geo.cols = 3;
	gal_geo.gap = dp(6);
	gal_geo.x0 = margin;
	gal_geo.y0 = body_y() + dp(8);
	gal_geo.cw = (W() - 2 * margin - (gal_geo.cols - 1) * gal_geo.gap) / gal_geo.cols;
	gal_geo.th = gal_geo.cw * GTH_H / GTH_W;
	int avail = nav_y() - dp(8) - gal_geo.y0;
	gal_geo.rows_vis = avail / (gal_geo.th + gal_geo.gap);
	if (gal_geo.rows_vis < 1)
		gal_geo.rows_vis = 1;
	gal_geo.rows_total = (nphotos + gal_geo.cols - 1) / gal_geo.cols;
}

static void gallery_clamp(void)
{
	int maxoff = gal_geo.rows_total - gal_geo.rows_vis;
	if (maxoff < 0)
		maxoff = 0;
	if (gallery_off > maxoff)
		gallery_off = maxoff;
	if (gallery_off < 0)
		gallery_off = 0;
}

static void draw_gallery(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	char cnt[32];
	snprintf(cnt, sizeof(cnt), "%d photos", nphotos);
	app_bar("GALLERY", cnt);
	app_back();

	gallery_geo();
	gallery_clamp();
	gth_loads = 0;
	gallery_more = 0;

	if (nphotos == 0) {
		nv_text_center(gal_geo.y0 + dp(96), 3, NV_DIM, "No photos yet");
		nv_text_center(gal_geo.y0 + dp(124), 2, NV_DIM,
			       "Screenshots and camera photos appear here");
	}
	for (int row = 0; row < gal_geo.rows_vis; row++)
		for (int col = 0; col < gal_geo.cols; col++) {
			int i = (gallery_off + row) * gal_geo.cols + col;
			if (i >= nphotos)
				break;
			int x = gal_geo.x0 + col * (gal_geo.cw + gal_geo.gap);
			int y = gal_geo.y0 + row * (gal_geo.th + gal_geo.gap);
			panel(x, y, gal_geo.cw, gal_geo.th, NV_PANEL, NV_BORDER);
			unsigned char *th = gthumb_get(photos[i].path, photos[i].mtime);
			if (th) {
				nv_blit_rgb(x + 2, y + 2, gal_geo.cw - 4, gal_geo.th - 4,
					    th, GTH_W, GTH_H, x, y, gal_geo.cw, gal_geo.th);
			} else {
				nv_text(x + (gal_geo.cw - nv_textw(2, "...")) / 2,
					y + gal_geo.th / 2 - 16, 2, NV_DIM, "...");
			}
		}

	draw_toast(nav_y() - dp(8) - 32);
	home_indicator();

}

static int photo_load(void)
{
	if (photo_sel < 0 || photo_sel >= nphotos)
		return 0;
	if (photo_loaded == photo_sel && photo_px)
		return 1;
	photo_unload();
	int w = 0, h = 0, n = 0;
	unsigned char *px = stbi_load(photos[photo_sel].path, &w, &h, &n, 3);
	if (!px)
		return 0;
	photo_px = px;
	photo_w = w;
	photo_h = h;
	photo_loaded = photo_sel;
	return 1;
}

static void photo_unload(void)
{
	if (photo_px)
		stbi_image_free(photo_px);
	photo_px = NULL;
	photo_w = photo_h = 0;
	photo_loaded = -1;
	photo_zoom = 1.0f;
	photo_pinch = 0;
}

static void draw_photo(void)
{
	nv_fill(0, 0, W(), H(), 0x000000);
	status_bar();
	char nm[48] = "";
	if (photo_sel >= 0 && photo_sel < nphotos) {
		const char *base = strrchr(photos[photo_sel].path, '/');
		trunc_txt(nm, sizeof(nm), base ? base + 1 : photos[photo_sel].path,
			  W() - 2 * margin, 3);
	}
	if (photo_zoom > 1.01f)
		snprintf(nm, sizeof(nm), "%.1fx", photo_zoom);
	app_bar("PHOTO", nm);
	app_back();

	int top = body_y() + dp(8), bottom = nav_y() - dp(8);
	if (!photo_load()) {
		nv_text_center((top + bottom) / 2, 3, NV_DANGER, "Cannot open photo");
	} else {
		int availw = W() - 2 * margin, availh = bottom - top;
		int dw = availw, dh = (int)((long)photo_h * availw / photo_w);
		if (dh > availh) {
			dh = availh;
			dw = (int)((long)photo_w * availh / photo_h);
		}
		if (photo_zoom > 1.001f) {
			dw = (int)(dw * photo_zoom + 0.5f);
			dh = (int)(dh * photo_zoom + 0.5f);
		}
		int dx = (W() - dw) / 2, dy = top + (availh - dh) / 2;
		nv_blit_rgb(dx, dy, dw, dh, photo_px, photo_w, photo_h,
			    0, top, W(), bottom - top);
	}

	draw_toast(nav_y() - dp(8) - 32);
	home_indicator();

}

/* ---------- screenshot chip ----------
 * A small preview of the new screenshot sits in the bottom-left corner for
 * five seconds; tapping it opens the photo viewer at that shot.
 */

static char shot_path[320];
static int64_t shot_until;
static unsigned char *shot_px;
static int shot_pw, shot_ph;

static void shot_decode(void)
{
	int w = 0, h = 0, n = 0;
	unsigned char *src = stbi_load(shot_path, &w, &h, &n, 3);
	if (!src) {
		shot_path[0] = 0;
		return;
	}
	int tw = dp(64), th = (int)((long)h * tw / w);
	if (th > dp(150)) {
		th = dp(150);
		tw = (int)((long)w * th / h);
	}
	shot_px = malloc((size_t)tw * th * 3);
	if (!shot_px) {
		stbi_image_free(src);
		shot_path[0] = 0;
		return;
	}
	for (int y = 0; y < th; y++) {
		int sy = (int)((long)y * h / th);
		for (int x = 0; x < tw; x++) {
			int sx = (int)((long)x * w / tw);
			memcpy(shot_px + ((size_t)y * tw + x) * 3,
			       src + ((size_t)sy * w + sx) * 3, 3);
		}
	}
	stbi_image_free(src);
	shot_pw = tw;
	shot_ph = th;
}

static int shot_chip_rect(int *x, int *y, int *w, int *h)
{
	if (!shot_path[0] || !shot_px || wall_ms() >= shot_until)
		return 0;
	*w = shot_pw;
	*h = shot_ph;
	*x = dp(8);
	*y = H() - nv_gesture_strip_height() - dp(8) - *h;
	if (*y < sb_h)
		return 0;
	return 1;
}

static void draw_shot_chip(void)
{
	if (!shot_path[0])
		return;
	if (wall_ms() >= shot_until) {
		shot_path[0] = 0;
		free(shot_px);
		shot_px = NULL;
		shot_pw = shot_ph = 0;
		return;
	}
	if (!shot_px)
		shot_decode();
	int x, y, w, h;
	if (!shot_chip_rect(&x, &y, &w, &h))
		return;
	panel(x - 2, y - 2, w + 4, h + 4, NV_PANEL2, NV_BORDER);
	nv_blit_rgb(x, y, w, h, shot_px, shot_pw, shot_ph, 0, 0, W(), H());
}

static void shot_thumb_open(void)
{
	scan_photos();
	int found = -1;
	for (int i = 0; i < nphotos; i++)
		if (!strcmp(photos[i].path, shot_path)) {
			found = i;
			break;
		}
	photo_unload();
	shot_path[0] = 0;
	free(shot_px);
	shot_px = NULL;
	shot_pw = shot_ph = 0;
	if (found >= 0) {
		photo_sel = found;
		screen = SCR_PHOTO;
	} else {
		screen = SCR_GALLERY;
	}
	need_redraw = 1;
}

/* ---------- music player ----------
 * Library from /opt/music, session published to /opt/state/media and driven
 * by /opt/state/media.ctl (Control Center / Now Playing widget). There is no
 * registered soundcard yet, so this is the player UI + media session; audio
 * output starts working once an audio card exists (aplay hook below).
 */

#define MAX_TRACKS 128

struct track {
	char path[320];
	char title[64];
	char artist[64];
	int dur;            /* seconds, 0 = unknown */
};

static struct track tracks[MAX_TRACKS];
static int ntracks;
static int track_sel = -1;
static int music_meta_idx = -2;   /* index whose metadata/cover is loaded */
static int music_playing;
static int music_pos;
static int music_base;      /* position when playback (re)started */
static int music_t0;        /* time when it started */
static int music_off;
static int music_shuffle;
/* nova-media producer: the built-in player owns a media session; system UI
 * commands arrive through this client and are applied in media_poll(). */
static struct nv_media *music_sess;

static int wav_duration(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	char hdr[12];
	if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) ||
	    memcmp(hdr + 8, "WAVE", 4)) {
		fclose(f);
		return 0;
	}
	int byte_rate = 0;
	long data = 0;
	for (;;) {
		unsigned char ch[8];
		if (fread(ch, 1, 8, f) != 8)
			break;
		uint32_t sz = (uint32_t)ch[4] | (uint32_t)ch[5] << 8 |
			      (uint32_t)ch[6] << 16 | (uint32_t)ch[7] << 24;
		if (!memcmp(ch, "fmt ", 4)) {
			unsigned char fmt[16];
			if (fread(fmt, 1, 16, f) != 16)
				break;
			byte_rate = fmt[8] | fmt[9] << 8 | fmt[10] << 16 | fmt[11] << 24;
			if (sz > 16)
				fseek(f, (long)sz - 16, SEEK_CUR);
		} else if (!memcmp(ch, "data", 4)) {
			data = (long)sz;
			break;
		} else {
			fseek(f, (long)sz, SEEK_CUR);
		}
	}
	fclose(f);
	return byte_rate > 0 ? (int)(data / byte_rate) : 0;
}

static void track_name(struct track *t, const char *file)
{
	char base[64];
	snprintf(base, sizeof(base), "%s", file);
	char *dot = strrchr(base, '.');
	if (dot)
		*dot = 0;
	char *sep = strstr(base, " - ");
	if (sep) {
		*sep = 0;
		snprintf(t->artist, sizeof(t->artist), "%s", base);
		snprintf(t->title, sizeof(t->title), "%s", sep + 3);
	} else {
		snprintf(t->artist, sizeof(t->artist), "Unknown artist");
		snprintf(t->title, sizeof(t->title), "%s", base);
	}
}

static int audio_ext(const char *n)
{
	const char *dot = strrchr(n, '.');
	if (!dot)
		return 0;
	return !strcasecmp(dot, ".wav") || !strcasecmp(dot, ".mp3") ||
	       !strcasecmp(dot, ".ogg") || !strcasecmp(dot, ".flac");
}

static int skip_scan_dir(const char *n)
{
	static const char *skip[] = { "proc", "sys", "dev", "run", "tmp", "btfw",
				      "modem", "mnt", "exports", NULL };
	for (int i = 0; skip[i]; i++)
		if (!strcmp(n, skip[i]))
			return 1;
	return 0;
}

static void scan_dir(const char *dir, int depth)
{
	if (depth > 8 || ntracks >= MAX_TRACKS)
		return;
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && ntracks < MAX_TRACKS) {
		if (de->d_name[0] == '.')
			continue;
		char p[320];
		if (!strcmp(dir, "/"))
			snprintf(p, sizeof(p), "/%s", de->d_name);
		else
			snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
		struct stat st;
		if (lstat(p, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (!skip_scan_dir(de->d_name))
				scan_dir(p, depth + 1);
		} else if (S_ISREG(st.st_mode) && audio_ext(de->d_name)) {
			struct track *t = &tracks[ntracks];
			memset(t, 0, sizeof(*t));
			snprintf(t->path, sizeof(t->path), "%s", p);
			track_name(t, de->d_name);
			const char *dot = strrchr(de->d_name, '.');
			if (dot && !strcasecmp(dot, ".wav"))
				t->dur = wav_duration(p);
			ntracks++;
		}
	}
	closedir(d);
}

static int track_cmp(const void *a, const void *b)
{
	return strcmp(((const struct track *)a)->path, ((const struct track *)b)->path);
}

/* scan the whole device for audio files */
static void scan_music(void)
{
	ntracks = 0;
	scan_dir("/", 0);
	qsort(tracks, ntracks, sizeof(tracks[0]), track_cmp);
	if (track_sel >= ntracks)
		track_sel = ntracks - 1;
	music_meta_idx = -2;
}

static void music_publish(void)
{
	if (track_sel < 0 || track_sel >= ntracks)
		return;
	struct track *t = &tracks[track_sel];
	int ok = 0;
	if (!music_sess)
		music_sess = nv_media_open("music");
	if (music_sess) {
		ok = nv_media_meta(music_sess, "title", t->title) == 0 &&
		     nv_media_meta(music_sess, "artist", t->artist) == 0 &&
		     nv_media_num(music_sess, "dur", (long)t->dur * 1000) == 0 &&
		     nv_media_actions(music_sess,
				      NV_MEDIA_ACT_PLAY | NV_MEDIA_ACT_PAUSE |
					      NV_MEDIA_ACT_NEXT | NV_MEDIA_ACT_PREV |
					      NV_MEDIA_ACT_SEEK | NV_MEDIA_ACT_CUSTOM) == 0 &&
		     nv_media_custom(music_sess, "shuffle",
				     music_shuffle ? "Shuffle on" : "Shuffle off") == 0 &&
		     nv_media_state(music_sess, music_playing,
				    (long)music_pos * 1000, 0) == 0;
		if (!ok) {
			nv_media_close(music_sess);
			music_sess = NULL;
		}
	}
	if (ok)
		return;
	/* daemon absent: keep the legacy state file the widget already reads */
	mkdir(STATE_DIR, 0755);
	FILE *f = fopen(STATE_DIR "/media", "w");
	if (!f)
		return;
	fprintf(f, "TITLE=%s\nARTIST=%s\nPOS=%d\nDUR=%d\nSTATE=%s\n",
		t->title, t->artist, music_pos, t->dur, music_playing ? "play" : "pause");
	fclose(f);
}

/* ---------- song metadata -> cover / palette ----------
 * The reference player paints the whole screen from the current track's
 * metadata. MP3 files carry that in ID3v2 (TIT2/TPE1/TALB/APIC); WAV files
 * have none, so a stable palette is derived from the filename instead. */
#define MUSIC_META_BYTES (1024 * 1024)

static unsigned char *music_cover_px;
static int music_cover_w, music_cover_h;
static uint32_t music_tint1 = 0x315b8a, music_tint2 = 0x101c2b;
static char music_lyric[96];

static uint32_t music_hash(const char *s, int salt)
{
	uint32_t h = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= *p;
		h *= 16777619u;
	}
	return h ^ (uint32_t)salt;
}

static uint32_t music_seed_color(const char *s, int salt)
{
	uint32_t h = music_hash(s, salt);
	int r = 76 + (int)((h >> 16) & 0x7f);
	int g = 80 + (int)((h >> 8) & 0x7f);
	int b = 104 + (int)(h & 0x7f);
	return (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

static void music_palette_from_cover(const unsigned char *px, int w, int h)
{
	long r = 0, g = 0, b = 0, n = 0;
	for (int y = 0; y < h; y += 8)
		for (int x = 0; x < w; x += 8) {
			const unsigned char *p = px + ((size_t)y * w + x) * 3;
			r += p[0]; g += p[1]; b += p[2]; n++;
		}
	if (!n)
		return;
	uint32_t avg = (uint32_t)(r / n) << 16 |
		       (uint32_t)(g / n) << 8 | (uint32_t)(b / n);
	music_tint1 = nv_mix(avg, 0xffffff, 34);
	music_tint2 = nv_mix(avg, 0x081420, 52);
}

static void music_palette_from_name(const char *name)
{
	music_tint1 = music_seed_color(name, 7);
	music_tint2 = nv_mix(music_tint1, 0x08121e, 68);
}

static void id3_text_copy(const unsigned char *p, size_t n, int enc,
			  char *out, size_t cap)
{
	size_t k = 0;
	out[0] = 0;
	if (enc == 1 || enc == 2) {
		int le = enc == 1;
		size_t i = 0;
		if (n >= 2 && p[0] == 0xff && p[1] == 0xfe) { le = 1; i = 2; }
		else if (n >= 2 && p[0] == 0xfe && p[1] == 0xff) { le = 0; i = 2; }
		for (; i + 1 < n && k + 4 < cap; i += 2) {
			unsigned cp = le ? (p[i] | (p[i + 1] << 8))
					 : ((p[i] << 8) | p[i + 1]);
			if (!cp) break;
			if (cp < 0x80) out[k++] = (char)cp;
			else if (cp < 0x800) {
				out[k++] = (char)(0xc0 | (cp >> 6));
				out[k++] = (char)(0x80 | (cp & 0x3f));
			} else {
				out[k++] = (char)(0xe0 | (cp >> 12));
				out[k++] = (char)(0x80 | ((cp >> 6) & 0x3f));
				out[k++] = (char)(0x80 | (cp & 0x3f));
			}
		}
	} else {
		for (size_t i = 0; i < n && k + 1 < cap; i++) {
			if (!p[i]) break;
			out[k++] = (char)p[i];
		}
	}
	out[k] = 0;
	while (k > 0 && out[k - 1] == ' ')
		out[--k] = 0;
}

/* Read only the head of the file: IDs and cover live in the first ID3v2 tag. */
static void music_id3_load(struct track *t)
{
	FILE *f = fopen(t->path, "rb");
	if (!f)
		return;
	unsigned char h[10];
	if (fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) ||
	    (h[3] == 0xff || h[4] == 0xff)) {
		fclose(f);
		return;
	}
	size_t tag = ((size_t)(h[6] & 0x7f) << 21) |
		     ((size_t)(h[7] & 0x7f) << 14) |
		     ((size_t)(h[8] & 0x7f) << 7) | (size_t)(h[9] & 0x7f);
	if (!tag)
		tag = 10;
	size_t cap = tag + 10;
	if (cap > MUSIC_META_BYTES)
		cap = MUSIC_META_BYTES;
	unsigned char *buf = malloc(cap);
	if (!buf) {
		fclose(f);
		return;
	}
	size_t n = fread(buf, 1, cap, f);
	fclose(f);
	if (n < 10) { free(buf); return; }

	int ver = h[3];
	size_t off = 10;
	int got_title = 0, got_artist = 0;
	while (off + 10 <= n) {
		const unsigned char *fh = buf + off;
		if (!fh[0] || fh[0] == 0xff)
			break;
		char id[5] = { 0 };
		memcpy(id, fh, 4);
		size_t sz = ver == 4 ? ((size_t)(fh[4] & 0x7f) << 21) |
					 ((size_t)(fh[5] & 0x7f) << 14) |
					 ((size_t)(fh[6] & 0x7f) << 7) |
					 (size_t)(fh[7] & 0x7f)
				     : ((size_t)fh[4] << 24) | ((size_t)fh[5] << 16) |
				       ((size_t)fh[6] << 8) | (size_t)fh[7];
		if (!sz || off + 10 + sz > n)
			break;
		const unsigned char *p = buf + off + 10;
		const unsigned char *end = p + sz;
		if ((!strcmp(id, "TIT2") || !strcmp(id, "TT2")) && !got_title) {
			id3_text_copy(p + 1, (size_t)(end - p - 1), p[0],
				      t->title, sizeof(t->title));
			got_title = t->title[0] != 0;
		} else if ((!strcmp(id, "TPE1") || !strcmp(id, "TP1")) && !got_artist) {
			char a[96] = "";
			id3_text_copy(p + 1, (size_t)(end - p - 1), p[0],
				      a, sizeof(a));
			if (a[0]) {
				snprintf(t->artist, sizeof(t->artist), "%s", a);
				got_artist = 1;
			}
		} else if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) {
			char album[96] = "";
			id3_text_copy(p + 1, (size_t)(end - p - 1), p[0],
				      album, sizeof(album));
			if (album[0])
				snprintf(music_lyric, sizeof(music_lyric), "%s", album);
		} else if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
			const unsigned char *q = p + 1;   /* text encoding */
			int enc = p[0];
			while (q < end && *q) q++;         /* MIME type */
			if (q < end) q++;
			if (q < end) q++;                  /* picture type */
			if (enc == 1 || enc == 2) {
				while (q + 1 < end && !(q[0] == 0 && q[1] == 0))
					q += 2;
				if (q + 1 < end) q += 2;
			} else {
				while (q < end && *q) q++;     /* description */
				if (q < end) q++;
			}
			if (q < end && !music_cover_px) {
				int cw = 0, ch = 0, chn = 0;
				unsigned char *img = stbi_load_from_memory(
					q, (int)(end - q), &cw, &ch, &chn, 3);
				if (img && cw >= 8 && ch >= 8 && cw <= 1024 && ch <= 1024) {
					music_cover_px = img;
					music_cover_w = cw;
					music_cover_h = ch;
				} else if (img) {
					stbi_image_free(img);
				}
			}
		}
		off += 10 + sz;
	}
	free(buf);
}

static void music_meta_for(int idx)
{
	if (idx == music_meta_idx)
		return;
	music_meta_idx = idx;
	if (music_cover_px) {
		stbi_image_free(music_cover_px);
		music_cover_px = NULL;
	}
	music_cover_w = music_cover_h = 0;
	music_lyric[0] = 0;
	if (idx < 0 || idx >= ntracks) {
		music_palette_from_name("Nova");
		return;
	}
	struct track *t = &tracks[idx];
	music_id3_load(t);
	if (music_cover_px)
		music_palette_from_cover(music_cover_px, music_cover_w, music_cover_h);
	else
		music_palette_from_name(t->artist[0] ? t->artist : t->title);
}

static void music_pos_now(void)
{
	if (!music_playing || track_sel < 0)
		return;
	int p = music_base + (int)(time(NULL) - music_t0);
	if (tracks[track_sel].dur > 0 && p >= tracks[track_sel].dur)
		p = tracks[track_sel].dur;
	music_pos = p;
}

static void music_seek(int ms)
{
	if (track_sel < 0 || track_sel >= ntracks)
		return;
	if (ms < 0)
		ms = 0;
	if (tracks[track_sel].dur > 0 && ms > tracks[track_sel].dur * 1000)
		ms = tracks[track_sel].dur * 1000;
	music_pos = ms / 1000;
	music_base = music_pos;
	if (music_playing)
		music_t0 = (int)time(NULL);
	music_publish();
}

static void music_shuffle_toggle(void)
{
	music_shuffle = !music_shuffle;
	toast(music_shuffle ? "Shuffle on" : "Shuffle off");
	music_publish();
}

static void music_select(int i)
{
	if (i < 0 || i >= ntracks)
		return;
	track_sel = i;
	music_base = 0;
	music_t0 = (int)time(NULL);
	music_pos = 0;
	music_playing = 1;
	music_publish();
}

static void music_pause_toggle(void)
{
	if (track_sel < 0)
		return;
	music_pos_now();
	if (music_playing) {
		music_base = music_pos;
		music_playing = 0;
	} else {
		music_base = music_pos;
		music_t0 = (int)time(NULL);
		music_playing = 1;
	}
	music_publish();
}

static void music_next(void)
{
	if (ntracks == 0)
		return;
	if (music_shuffle && ntracks > 1) {
		unsigned r = (unsigned)time(NULL) ^
			     (unsigned)(track_sel + 1) * 2654435761u;
		int i = (int)(r % (unsigned)ntracks);
		if (i == track_sel)
			i = (i + 1) % ntracks;
		music_select(i);
		return;
	}
	music_select(track_sel < 0 ? 0 : (track_sel + 1) % ntracks);
}

static void music_prev(void)
{
	if (ntracks == 0)
		return;
	music_select(track_sel <= 0 ? ntracks - 1 : track_sel - 1);
}

/* commands from the system UI: the session daemon routes them to us while
 * it runs; the legacy control file still works without it */
static void media_poll(void)
{
	/* if the daemon comes up after the player, retry the session */
	static time_t sess_try;
	if (!music_sess && track_sel >= 0 && time(NULL) >= sess_try) {
		music_publish();
		sess_try = time(NULL) + 2;
	}
	if (music_sess) {
		char cmd[128];
		int r;
		while ((r = nv_media_poll(music_sess, cmd, sizeof(cmd))) == 1) {
			int redraw = 1;
			if (!strcmp(cmd, "next"))
				music_next();
			else if (!strcmp(cmd, "prev"))
				music_prev();
			else if (!strcmp(cmd, "toggle"))
				music_pause_toggle();
			else if (!strcmp(cmd, "play")) {
				if (track_sel >= 0 && !music_playing)
					music_pause_toggle();
			} else if (!strcmp(cmd, "pause")) {
				if (music_playing)
					music_pause_toggle();
			} else if (!strncmp(cmd, "seek ", 5)) {
				music_seek(atoi(cmd + 5));
			} else if (!strcmp(cmd, "action shuffle")) {
				music_shuffle_toggle();
			} else {
				redraw = 0;
			}
			if (redraw)
				need_redraw = 1;
		}
		if (r < 0) {
			nv_media_close(music_sess);
			music_sess = NULL;
		}
	}

	FILE *f = fopen(STATE_DIR "/media.ctl", "r");
	if (!f)
		return;
	char line[64];
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, "seek ", 5))
			music_seek(atoi(line + 5));
		else if (strstr(line, "action shuffle"))
			music_shuffle_toggle();
		else if (strstr(line, "next"))
			music_next();
		else if (strstr(line, "prev"))
			music_prev();
		else if (strstr(line, "toggle"))
			music_pause_toggle();
	}
	fclose(f);
	unlink(STATE_DIR "/media.ctl");
}

static int has_soundcard(void)
{
	FILE *f = fopen("/proc/asound/cards", "r");
	char l[128];
	int yes = 0;
	if (!f)
		return 0;
	while (fgets(l, sizeof(l), f))
		if (strchr(l, ':')) {
			yes = 1;
			break;
		}
	fclose(f);
	return yes;
}

/* ---------- metadata-driven artwork and background ---------- */

#define MUSIC_BG_COLS 24
#define MUSIC_BG_ROWS 36
static uint32_t music_grid[MUSIC_BG_ROWS][MUSIC_BG_COLS];
static uint32_t music_grid_tmp[MUSIC_BG_ROWS][MUSIC_BG_COLS];

/* A small downsampled + box-blurred copy of the cover fills the screen. The
 * result is the visual hue of the song metadata, not a fixed app colour. */
static void music_draw_bg(int scrim)
{
	if (music_cover_px && music_cover_w > 0 && music_cover_h > 0) {
		for (int r = 0; r < MUSIC_BG_ROWS; r++)
			for (int c = 0; c < MUSIC_BG_COLS; c++) {
				int sx = (c * music_cover_w + MUSIC_BG_COLS / 2) /
					 MUSIC_BG_COLS;
				int sy = (r * music_cover_h + MUSIC_BG_ROWS / 2) /
					 MUSIC_BG_ROWS;
				if (sx >= music_cover_w) sx = music_cover_w - 1;
				if (sy >= music_cover_h) sy = music_cover_h - 1;
				const unsigned char *p = music_cover_px +
					((size_t)sy * music_cover_w + sx) * 3;
				music_grid[r][c] = (uint32_t)p[0] << 16 |
						   (uint32_t)p[1] << 8 | p[2];
			}
		for (int pass = 0; pass < 2; pass++) {
			for (int r = 0; r < MUSIC_BG_ROWS; r++)
				for (int c = 0; c < MUSIC_BG_COLS; c++) {
					long rr = 0, gg = 0, bb = 0, n = 0;
					for (int dy = -1; dy <= 1; dy++)
						for (int dx = -1; dx <= 1; dx++) {
							int y = r + dy, x = c + dx;
							if (y < 0 || y >= MUSIC_BG_ROWS ||
							    x < 0 || x >= MUSIC_BG_COLS)
								continue;
							uint32_t v = music_grid[y][x];
							rr += (v >> 16) & 255;
							gg += (v >> 8) & 255;
							bb += v & 255;
							n++;
						}
					music_grid_tmp[r][c] = (uint32_t)(rr / n) << 16 |
							       (uint32_t)(gg / n) << 8 |
							       (uint32_t)(bb / n);
				}
			memcpy(music_grid, music_grid_tmp, sizeof(music_grid));
		}
	} else {
		for (int r = 0; r < MUSIC_BG_ROWS; r++)
			for (int c = 0; c < MUSIC_BG_COLS; c++)
				music_grid[r][c] = lerp_color(music_tint1, music_tint2,
							      r * 2, MUSIC_BG_ROWS * 2);
	}
	int cw = (W() + MUSIC_BG_COLS - 1) / MUSIC_BG_COLS;
	int ch = (H() + MUSIC_BG_ROWS - 1) / MUSIC_BG_ROWS;
	for (int r = 0; r < MUSIC_BG_ROWS; r++)
		for (int c = 0; c < MUSIC_BG_COLS; c++) {
			int x = c * cw, y = r * ch;
			int a = scrim + (245 - scrim) * r / MUSIC_BG_ROWS;
			nv_fill(x, y, cw, ch, nv_mix(music_grid[r][c], NV_BG, a));
		}
}

static void music_art_tile(int idx, int x, int y, int w, int h)
{
	if (idx == music_meta_idx && music_cover_px) {
		nv_blit_rgb(x, y, w, h, music_cover_px, music_cover_w,
			    music_cover_h, 0, 0, W(), H());
		return;
	}
	struct track *t = idx >= 0 && idx < ntracks ? &tracks[idx] : NULL;
	uint32_t c1 = music_seed_color(t ? t->title : "Nova", 11);
	uint32_t c2 = nv_mix(c1, 0x07121e, 58);
	for (int j = 0; j < h; j += dp(4))
		nv_fill(x, y + j, w, dp(4),
			lerp_color(c1, c2, j, h));
	disc(x + w * 3 / 4, y + h / 3, w / 5, nv_mix(c1, 0xffffff, 36));
}

/* Small glyphs not present in the VPEPixel set. Kept as spans so they stay
 * crisp at 3x and cost no more than the existing icon_center() helpers. */
static void music_dots(int cx, int cy, uint32_t col)
{
	for (int i = -1; i <= 1; i++)
		disc(cx + i * dp(6), cy, dp(2), col);
}

static void music_wave(int cx, int cy, uint32_t col)
{
	static const int hh[] = { 6, 14, 9, 17, 7 };
	for (int i = 0; i < 5; i++)
		nv_fill(cx + (i - 2) * dp(4), cy - dp(hh[i]) / 2,
			dp(2), dp(hh[i]), col);
}

static void music_heart(int cx, int cy, uint32_t col)
{
	int r = dp(5), top = cy - r / 2;
	disc(cx - r / 2, top, r, col);
	disc(cx + r / 2, top, r, col);
	for (int j = 0; j < r * 2; j++) {
		int w = r * 2 - (j < r ? j / 2 : (j - r) * 2);
		if (w > 0)
			nv_fill(cx - w / 2, top + j, w, 1, col);
	}
}

static void music_note(int x, int y, uint32_t col)
{
	disc(x, y + dp(8), dp(4), col);
	nv_fill(x + dp(3), y, dp(2), dp(10), col);
	nv_fill(x + dp(3), y, dp(8), dp(2), col);
}

static void music_speaker(int x, int y, uint32_t col)
{
	nv_fill(x, y + dp(6), dp(6), dp(8), col);
	for (int j = 0; j < dp(14); j++)
		nv_fill(x + dp(6) + j / 3, y + dp(3) + j / 3,
			dp(14) - 2 * j / 3, 1, col);
}

static void music_house(int cx, int cy, uint32_t col)
{
	for (int j = 0; j < dp(10); j++)
		nv_fill(cx - dp(10) + j, cy - dp(2) - j / 2,
			dp(20) - 2 * j, dp(2), col);
	nv_fill(cx - dp(8), cy, dp(16), dp(10), col);
}

static void music_search_icon(int cx, int cy, uint32_t col)
{
	nv_rrect_outline(cx - dp(7), cy - dp(7), dp(12), dp(12), dp(6), dp(2), col);
	nv_fill(cx + dp(4), cy + dp(4), dp(5), dp(2), col);
}

static void music_queue_icon(int cx, int cy, uint32_t col)
{
	for (int i = 0; i < 3; i++)
		nv_fill(cx - dp(9), cy - dp(6) + i * dp(6), dp(14), dp(2), col);
	nv_fill(cx + dp(6), cy - dp(6), dp(4), dp(12), col);
}

static void music_txt_center(int x, int y, int w, int h, int s,
			     uint32_t col, const char *str)
{
	int tw = nv_textw(s, str);
	nv_text(x + (w - tw) / 2, y + (h - 16 * s) / 2, s, col, str);
}

/* ---------- Listen Now (Music home) ---------- */

struct music_geo {
	int title_y, chip_y, chip_h;
	int rec_title_y, rec_y, rec_row;
	int mix_title_y, mix_y, mix_w, mix_h, mix_gap;
	int again_title_y, again_y, again_w, again_h;
	int mini_y, mini_h, nav_y;
};

static void music_geo(struct music_geo *g)
{
	g->title_y = sb_h + dp(48);
	g->chip_y = g->title_y + dp(52);
	g->chip_h = dp(36);
	g->rec_title_y = g->chip_y + g->chip_h + dp(20);
	g->rec_y = g->rec_title_y + dp(30);
	g->rec_row = dp(40);
	g->mix_title_y = g->rec_y + 3 * g->rec_row + dp(18);
	g->mix_y = g->mix_title_y + dp(30);
	g->mix_w = dp(132);
	g->mix_h = dp(96);
	g->mix_gap = dp(12);
	g->again_title_y = g->mix_y + g->mix_h + dp(38);
	g->again_y = g->again_title_y + dp(28);
	g->again_w = dp(200);
	g->again_h = dp(88);
	g->nav_y = nav_y();
	g->mini_y = g->nav_y - dp(72);
	g->mini_h = dp(56);
}

static void draw_music(void)
{
	struct music_geo g;
	music_geo(&g);
	music_meta_for(track_sel);
	music_draw_bg(150);
	status_bar();

	/* header */
	disc(margin + dp(14), sb_h + dp(22), dp(12), nv_mix(NV_TEXT, NV_BG, 22));
	nv_fill(margin + dp(9), sb_h + dp(28), dp(18), dp(3), NV_BG);
	music_dots(W() - margin - dp(14), sb_h + dp(22), NV_TEXT);
	nv_text(margin, g.title_y, 7, NV_TEXT, "Listen Now");

	/* mood chips */
	static const char *chips[] = { "All", "Relax", "Sleep", "Energize" };
	int cw = (W() - 2 * margin - dp(24)) / 4;
	for (int i = 0; i < 4; i++) {
		int x = margin + i * (cw + dp(8));
		rrect(x, g.chip_y, cw, g.chip_h, g.chip_h / 2,
		      i == 0 ? NV_ACCENT : nv_mix(NV_BG, NV_TEXT, 12));
		char lb[16];
		trunc_txt(lb, sizeof(lb), chips[i], cw - dp(8), 2);
		music_txt_center(x, g.chip_y, cw, g.chip_h, 2,
				 i == 0 ? NV_ON_ACCENT : NV_TEXT, lb);
	}

	/* recents */
	nv_text(margin, g.rec_title_y, 4, NV_TEXT, "Recents");
	for (int j = 0; j < 3; j++)
		disc(W() - margin - dp(6) - j * dp(8),
		     g.rec_title_y + dp(12), dp(2), NV_DIM);
	for (int i = 0; i < 3 && i < ntracks; i++) {
		int y = g.rec_y + i * g.rec_row;
		int ts = g.rec_row - dp(4);
		music_art_tile(i, margin, y + dp(2), ts, ts);
		int lx = margin + ts + dp(12);
		char tt[48];
		trunc_txt(tt, sizeof(tt), tracks[i].title,
			  W() - margin - lx - dp(32), 3);
		nv_text(lx, y + dp(2), 3, i == track_sel ? NV_MAGENTA : NV_TEXT, tt);
		char sub[96];
		trunc_txt(sub, sizeof(sub), tracks[i].artist,
			  W() - margin - lx - dp(32), 2);
		nv_text(lx, y + dp(22), 2, NV_DIM, sub);
		music_dots(W() - margin - dp(4), y + g.rec_row / 2, NV_DIM);
	}

	/* song mixes */
	nv_text(margin, g.mix_title_y, 4, NV_TEXT, "Song mixes");
	for (int i = 0; i < 4; i++) {
		int x = margin + i * (g.mix_w + g.mix_gap);
		if (x >= W() - margin)
			break;
		music_art_tile(i % (ntracks > 0 ? ntracks : 1),
			       x, g.mix_y, g.mix_w, g.mix_h);
		char tt[24];
		trunc_txt(tt, sizeof(tt), i < ntracks ? tracks[i].title : "Mix",
			  g.mix_w, 2);
		nv_text(x, g.mix_y + g.mix_h + dp(6), 2, NV_TEXT, tt);
		char ss[40];
		snprintf(ss, sizeof(ss), "%s",
			 i < ntracks ? tracks[i].artist : "Nova");
		trunc_txt(ss, sizeof(ss), ss, g.mix_w, 2);
		nv_text(x, g.mix_y + g.mix_h + dp(24), 2, NV_DIM, ss);
	}

	/* listen again */
	nv_text(margin, g.again_title_y, 4, NV_TEXT, "Listen again");
	nv_text(margin, g.again_title_y + dp(24), 2, NV_DIM, "IMAN MITRA");
	for (int i = 0; i < 4; i++) {
		int x = margin + i * (g.again_w + g.mix_gap);
		if (x >= W() - margin)
			break;
		int y = g.again_y + dp(26);
		music_art_tile((i + 3) % (ntracks > 0 ? ntracks : 1),
			       x, y, g.again_w, g.again_h);
	}

	/* mini player + bottom navigation */
	rrect(margin, g.mini_y, W() - 2 * margin, g.mini_h, g.mini_h / 2,
	      nv_mix(NV_PANEL, 0xffffff, 26));
	music_art_tile(track_sel, margin + dp(8), g.mini_y + dp(8),
		       g.mini_h - dp(16), g.mini_h - dp(16));
	int mx = margin + g.mini_h + dp(12);
	char mtt[64];
	trunc_txt(mtt, sizeof(mtt),
		  track_sel >= 0 && track_sel < ntracks ? tracks[track_sel].title : "Music",
		  W() - mx - dp(90), 3);
	nv_text(mx, g.mini_y + dp(12), 3, NV_TEXT, mtt);
	bar(mx, g.mini_y + dp(40), W() - mx - dp(88), dp(3),
	    tracks[track_sel].dur > 0 ? music_pos * 100 / tracks[track_sel].dur : 0,
	    NV_TEXT);
	icon_center(W() - margin - dp(46), g.mini_y + dp(12), dp(32), dp(32),
		    music_playing ? "pause" : "play", NV_TEXT);

	int nx[3] = { W() / 6, W() / 2, W() * 5 / 6 };
	music_house(nx[0], g.nav_y + dp(26), NV_ACCENT);
	music_search_icon(nx[1], g.nav_y + dp(26), NV_DIM);
	music_queue_icon(nx[2], g.nav_y + dp(26), NV_DIM);
	home_indicator();
}

/* ---------- Now Playing ---------- */

struct player_geo {
	int art_h;
	int title_y, artist_y, lyric_y;
	int act_cx, act_y, act_r;
	int bar_y, time_y;
	int ctrl_y, ctrl_cx;
	int vol_y, vol_x, vol_w;
	int tools_y;
};

static void player_geo(struct player_geo *g)
{
	g->art_h = H() * 48 / 100;
	g->title_y = g->art_h + dp(12);
	g->artist_y = g->title_y + dp(28);
	g->lyric_y = g->artist_y + dp(30);
	g->bar_y = g->lyric_y + dp(28);
	g->time_y = g->bar_y + dp(10);
	g->ctrl_y = g->time_y + dp(90);
	g->ctrl_cx = W() / 2;
	g->act_cx = W() - margin - dp(28);
	g->act_y = g->title_y + dp(10);
	g->act_r = dp(17);
	g->vol_y = g->ctrl_y + dp(96);
	g->vol_x = margin + dp(36);
	g->vol_w = W() - margin - g->vol_x;
	g->tools_y = nav_y() + dp(24);
}

static void draw_player(void)
{
	struct player_geo g;
	player_geo(&g);
	music_meta_for(track_sel);
	music_draw_bg(95);

	if (music_cover_px) {
		nv_blit_rgb(0, 0, W(), g.art_h, music_cover_px,
			    music_cover_w, music_cover_h, 0, 0, W(), H());
	} else {
		for (int j = 0; j < g.art_h; j += dp(4))
			nv_fill(0, j, W(), dp(4),
				lerp_color(music_tint1, music_tint2, j, g.art_h));
		disc(W() / 2, g.art_h / 2, dp(80), nv_mix(music_tint1, 0xffffff, 30));
	}
	/* fade the lower third of the artwork into the metadata background */
	int fade = g.art_h / 3;
	for (int j = 0; j < fade; j++)
		nv_fill(0, g.art_h - fade + j, W(), 1,
			lerp_color(music_tint2, NV_BG, j, fade));

	status_bar();
	char top[120];
	snprintf(top, sizeof(top), "Playing \"%s\" in Search Radio",
		 track_sel >= 0 && track_sel < ntracks ? tracks[track_sel].title : "Music");
	char top_t[120];
	trunc_txt(top_t, sizeof(top_t), top, W() - 2 * margin, 2);
	nv_text_center(sb_h + dp(10), 2, NV_TEXT, top_t);

	if (track_sel >= 0 && track_sel < ntracks) {
		char tt[96], aa[96];
		trunc_txt(tt, sizeof(tt), tracks[track_sel].title,
			  W() - 2 * margin - dp(150), 5);
		trunc_txt(aa, sizeof(aa), tracks[track_sel].artist,
			  W() - 2 * margin - dp(150), 3);
		nv_text(margin, g.title_y, 5, NV_TEXT, tt);
		nv_text(margin, g.artist_y, 3, NV_DIM, aa);
	}

	/* equaliser / favourite / overflow */
	for (int i = 0; i < 3; i++) {
		int cx = g.act_cx - i * dp(44);
		disc(cx, g.act_y, g.act_r, nv_mix(0x000000, 0xffffff, 26));
		if (i == 0) music_wave(cx, g.act_y, NV_TEXT);
		else if (i == 1) music_heart(cx, g.act_y, NV_TEXT);
		else music_dots(cx, g.act_y, NV_TEXT);
	}

	/* lyric / next-up line */
	disc(margin + dp(5), g.lyric_y + dp(10), dp(2), NV_TEXT);
	nv_fill(margin + dp(5), g.lyric_y + dp(8), dp(2), dp(10), NV_TEXT);
	char ly[96];
	snprintf(ly, sizeof(ly), "%s >", music_lyric[0] ? music_lyric : "Let it breathe");
	trunc_txt(ly, sizeof(ly), ly, W() - 2 * margin - dp(24), 3);
	nv_text(margin + dp(16), g.lyric_y, 3, NV_TEXT, ly);

	/* thin progress line */
	int dur = track_sel >= 0 && track_sel < ntracks ? tracks[track_sel].dur : 0;
	rrect(margin, g.bar_y, W() - 2 * margin, dp(3), dp(2),
	      nv_mix(NV_TEXT, NV_BG, 68));
	int pw = dur > 0 ? (W() - 2 * margin) * music_pos / dur : 0;
	if (pw > 0)
		rrect(margin, g.bar_y, pw, dp(3), dp(2), NV_TEXT);
	disc(margin + pw, g.bar_y + dp(2), dp(3), NV_TEXT);
	char ts[24];
	snprintf(ts, sizeof(ts), "%d:%02d", music_pos / 60, music_pos % 60);
	nv_text(margin, g.time_y, 2, NV_DIM, ts);
	music_txt_center(0, g.time_y, W(), dp(16), 2, NV_DIM, "Lossless");
	char rem[24];
	snprintf(rem, sizeof(rem), "-%d:%02d",
		 dur > music_pos ? (dur - music_pos) / 60 : 0,
		 dur > music_pos ? (dur - music_pos) % 60 : 0);
	nv_text_right(W() - margin, g.time_y, 2, NV_DIM, rem);

	/* transport */
	icon_center(g.ctrl_cx - dp(92), g.ctrl_y - dp(26), dp(52), dp(52),
		    "prev", NV_TEXT);
	icon_center(g.ctrl_cx - dp(30), g.ctrl_y - dp(30), dp(60), dp(60),
		    music_playing ? "pause" : "play", NV_TEXT);
	icon_center(g.ctrl_cx + dp(66), g.ctrl_y - dp(26), dp(52), dp(52),
		    "next", NV_TEXT);

	/* volume */
	disc(margin + dp(16), g.vol_y, dp(16),
	     nv_mix(0x000000, 0xffffff, 20));
	music_speaker(margin + dp(10), g.vol_y - dp(7), NV_TEXT);
	rrect(g.vol_x, g.vol_y - dp(2), g.vol_w, dp(4), dp(2),
	      nv_mix(NV_TEXT, NV_BG, 72));
	int vw = g.vol_w * volume / 100;
	if (vw > 0)
		rrect(g.vol_x, g.vol_y - dp(2), vw, dp(4), dp(2), NV_TEXT);
	disc(g.vol_x + vw, g.vol_y, dp(4), NV_TEXT);

	/* utility bar */
	music_note(margin + dp(12), g.tools_y - dp(9), NV_TEXT);
	rrect(W() / 2 - dp(28), g.tools_y - dp(14), dp(56), dp(28), dp(14),
	      nv_mix(NV_TEXT, NV_BG, 76));
	icon_center(W() / 2 - dp(14), g.tools_y - dp(14), dp(28), dp(28),
		    "phone", NV_TEXT);
	music_queue_icon(W() - margin - dp(12), g.tools_y, NV_TEXT);
	home_indicator();
}



static int sheet_kind;   /* 0 none, 1 pkg, 2 vqea-run, 3 app menu, 4 uninstall */
static char sheet_title[96];
static char sheet_sub[96];
static char sheet_path[320];
static int sheet_app;

static int str_ends_ci(const char *s, const char *suffix)
{
	size_t n = strlen(s), m = strlen(suffix);
	if (n <= m)
		return 0;
	s += n - m;
	for (size_t i = 0; i < m; i++) {
		char a = s[i], b = suffix[i];
		if (a >= 'A' && a <= 'Z') a += 32;
		if (b >= 'A' && b <= 'Z') b += 32;
		if (a != b)
			return 0;
	}
	return 1;
}

/* QEAF package types the launcher can install or run */
static int qeaf_file(const char *name)
{
	return str_ends_ci(name, ".vqg");
}

static int sheet_rows(void)
{
	if (sheet_kind == 2 || sheet_kind == 4)
		return 2;
	if (sheet_kind == 3)
		return 5;   /* info / dock / uninstall / shortcuts / cancel */
	if (sheet_kind == 5)
		return 3;   /* open / clear recent / back */
	return 3;
}

static const char *sheet_row(int i)
{
	switch (sheet_kind) {
	case 1:  return i == 0 ? "Install" : i == 1 ? "Run" : "Cancel";
	case 2:  return i == 0 ? "Run" : "Cancel";
	case 3:  return i == 0 ? "App info" : i == 1 ? "Dock" :
			i == 2 ? "Uninstall" : i == 3 ? "Shortcuts" : "Cancel";
	case 5:  return i == 0 ? "Open app" : i == 1 ? "Clear recent" : "Back";
	default: return i == 0 ? "Uninstall" : "Cancel";
	}
}

static void sheet_open_pkg(const char *path, const char *name)
{
	snprintf(sheet_path, sizeof(sheet_path), "%s", path);
	snprintf(sheet_title, sizeof(sheet_title), "%s", name);
	snprintf(sheet_sub, sizeof(sheet_sub), "%s", "QEAF package");
	sheet_kind = 1;
	screen = SCR_PROMPT;
	need_redraw = 1;
}

static void sheet_open_app(int ai)
{
	if (ai < 0 || ai >= napps)
		return;
	sheet_kind = 3;
	sheet_app = ai;
	snprintf(sheet_title, sizeof(sheet_title), "%s", apps[ai].name);
	snprintf(sheet_sub, sizeof(sheet_sub), "%s", apps[ai].id);
	screen = SCR_PROMPT;
	need_redraw = 1;
}

static void sheet_geo(int *x, int *y, int *w, int *h, int *rh, int *rgap, int *ry0)
{
	int n = sheet_rows();
	*w = W() - 2 * margin - dp(16);
	*rh = dp(40);
	*rgap = dp(6);
	*ry0 = dp(72);
	*h = dp(12) + dp(48) + n * *rh + (n - 1) * *rgap + dp(12);
	*x = (W() - *w) / 2;
	*y = (H() - *h) / 2;
}

static void draw_prompt(void)
{
	draw_home();
	int x, y, w, h, rh, rgap, ry0;
	sheet_geo(&x, &y, &w, &h, &rh, &rgap, &ry0);
	nv_fill(x - dp(2), y - dp(2), w + dp(4), h + dp(4), NV_BG);
	panel(x, y, w, h, NV_PANEL, NV_ACCENT);
	char nm[96];
	trunc_txt(nm, sizeof(nm), sheet_title, w - dp(16), 4);
	nv_text(x + dp(8), y + dp(12), 4, NV_TEXT, nm);
	char sub[96];
	trunc_txt(sub, sizeof(sub), sheet_sub, w - dp(16), 2);
	nv_text(x + dp(8), y + dp(48), 2, NV_DIM, sub);
	for (int i = 0; i < sheet_rows(); i++) {
		int rx = x + dp(8), rw = w - dp(16);
		int ry = y + ry0 + i * (rh + rgap);
		int last = i == sheet_rows() - 1;
		const char *lbl = sheet_row(i);
		uint32_t col = last ? NV_TEXT :
			(!strcmp(lbl, "Uninstall") ? NV_DANGER : NV_ACCENT);
		nv_fill(rx, ry, rw, rh, NV_PANEL2);
		nv_frame(rx, ry, rw, rh, 2, last ? NV_BORDER : col);
		nv_text(rx + dp(8), ry + (rh - 48) / 2, 3, col, lbl);
	}

}

/* single-quote a path for the shell */
static void shell_quote(const char *in, char *out, int len)
{
	int o = 0;
	if (o < len - 1) out[o++] = '\'';
	for (; *in && o < len - 6; in++) {
		if (*in == '\'') {
			memcpy(out + o, "'\\''", 4);
			o += 4;
		} else {
			out[o++] = *in;
		}
	}
	if (o < len - 1) out[o++] = '\'';
	out[o] = 0;
}

static void sheet_install(void)
{
	char q[700], cmd[768];
	shell_quote(sheet_path, q, sizeof(q));
	snprintf(cmd, sizeof(cmd), "/usr/bin/qeaf-install %s", q);
	snprintf(task_label, sizeof(task_label), "%s", sheet_title);
	start_task(cmd, TASK_INSTALL);
	screen = SCR_BUSY;
	need_redraw = 1;
}

static void sheet_run(void)
{
	if (sheet_kind == 2) {
		if (access(sheet_path, X_OK) != 0) {
			toast("File is not executable");
			need_redraw = 1;
			return;
		}
		run_program(sheet_path, NULL, NULL);
	} else {
		run_program("/usr/bin/qeaf-run", sheet_path, NULL);
	}
}

static void sheet_uninstall(void)
{
	char p[420], q[460], cmd[520];
	snprintf(p, sizeof(p), "%s/%s", APPS_DIR, apps[sheet_app].id);
	shell_quote(p, q, sizeof(q));
	snprintf(cmd, sizeof(cmd), "rm -rf %s && echo INSTALL-OK", q);
	snprintf(task_label, sizeof(task_label), "%s", apps[sheet_app].name);
	start_task(cmd, TASK_UNINSTALL);
	screen = SCR_BUSY;
	need_redraw = 1;
}

/* ---------- settings ---------- */

static void kv_line(int *y, const char *k, const char *v, uint32_t vcol)
{
	nv_text(margin, *y, 2, NV_DIM, k);
	nv_text_right(W() - margin, *y, 2, vcol, v);
	*y += dp(14);
}

static int iface_ip(const char *name, char *buf, int len)
{
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return -1;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
	int rc = ioctl(s, SIOCGIFADDR, &ifr);
	if (rc == 0) {
		struct sockaddr_in *sa = (struct sockaddr_in *)&ifr.ifr_addr;
		inet_ntop(AF_INET, &sa->sin_addr, buf, len);
	}
	close(s);
	return rc;
}

/* Association state for the status bar and the Wi-Fi screen. The SSID and
 * signal come from iw (no supplicant round trip); the address from the
 * interface. Runs at most once a second because it forks iw. */
static void wifi_refresh(void)
{
	wifi_ip[0] = 0;
	if (wifi_avail)
		iface_ip("wlan0", wifi_ip, sizeof(wifi_ip));

	time_t now = time(NULL);
	if (now == wifi_seen)
		return;
	wifi_seen = now;
	wifi_ssid[0] = 0;
	wifi_link = 0;
	wifi_sig = 0;
	if (!wifi_avail)
		return;

	FILE *f = popen("/usr/sbin/iw dev wlan0 link 2>/dev/null", "r");
	if (!f)
		return;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = 0;
		if (!strncmp(line, "Connected to", 12))
			wifi_link = 1;
		else if (!strncmp(line, "\tSSID:", 6) || !strncmp(line, "SSID:", 5)) {
			char *p = strchr(line, ':');
			if (p) {
				p++;
				if (*p == ' ') p++;
				snprintf(wifi_ssid, sizeof(wifi_ssid), "%s", p);
			}
		} else if (strstr(line, "signal:")) {
			sscanf(strstr(line, "signal:") + 7, "%d", &wifi_sig);
		}
	}
	pclose(f);
}

static void setting_note(int y, const char *l1, const char *l2, const char *l3,
			 const char *l4)
{
	nv_text(margin, y, 2, NV_DIM, l1);
	if (l2) nv_text(margin, y + dp(14), 2, NV_DIM, l2);
	if (l3) nv_text(margin, y + dp(28), 2, NV_DIM, l3);
	if (l4) nv_text(margin, y + dp(42), 2, NV_DIM, l4);
}

/* timezone choices: POSIX TZ strings (the offset is hours west of UTC) */
static const struct { const char *name, *tz; } tz_list[] = {
	{ "Vietnam GMT+7", "ICT-7" },
	{ "UTC GMT+0", "UTC0" },
	{ "China GMT+8", "CST-8" },
	{ "Japan GMT+9", "JST-9" },
	{ "India GMT+5:30", "IST-5:30" },
	{ "Europe GMT+1", "CET-1" },
	{ "US East GMT-5", "EST5" },
	{ "US West GMT-8", "PST8" },
};

static int tz_count(void) { return (int)(sizeof(tz_list) / sizeof(tz_list[0])); }

static int tz_current(void)
{
	int i = state_get(STATE_DIR "/tzi", 0);
	if (i < 0 || i >= tz_count()) i = 0;
	return i;
}

static void tz_set(int i)
{
	if (i < 0 || i >= tz_count()) i = 0;
	state_set(STATE_DIR "/tzi", i);
	FILE *f = fopen(STATE_DIR "/tz", "w");
	if (f) {
		fprintf(f, "%s\n", tz_list[i].tz);
		fclose(f);
	}
	setenv("TZ", tz_list[i].tz, 1);
	tzset();
	need_redraw = 1;
}

static void draw_setting(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	const struct set_item *it = &settings_items[set_item];
	app_bar(it->label, NULL);
	app_back();
	int y = body_y() + dp(12) - setting_off;
	int x = margin, w = W() - 2 * margin;
	char buf[128];

	if (!strcmp(it->id, "about")) {
		app_icon(x, y, dp(44), NV_PURPLE, "chip");
		nv_text(x + dp(56), y, 5, NV_TEXT, "NovaLinux");
		nv_text(x + dp(56), y + dp(36), 2, NV_DIM, "Linux for Redmi Note 7 Pro");
		y += dp(60);
		char rel[64] = "", hn[64] = "";
		nv_read_str("/proc/sys/kernel/osrelease", rel, sizeof(rel));
		nv_read_str("/etc/hostname", hn, sizeof(hn));
		kv_line(&y, "Device", "violet", NV_TEXT);
		kv_line(&y, "Kernel", rel[0] ? rel : "-", NV_TEXT);
		kv_line(&y, "Hostname", hn[0] ? hn : "-", NV_TEXT);
		kv_line(&y, "Display", "1080x2340", NV_TEXT);
		snprintf(buf, sizeof(buf), "%dh %02dm", si.uptime_s / 3600,
			 (si.uptime_s / 60) % 60);
		kv_line(&y, "Uptime", buf, NV_TEXT);
	} else if (!strcmp(it->id, "update")) {
		app_icon(x, y, dp(40), NV_BLUE, "store");
		nv_text(x + dp(52), y + dp(2), 4, NV_TEXT, "NovaLinux");
		char rel[64] = "";
		nv_read_str("/proc/sys/kernel/osrelease", rel, sizeof(rel));
		nv_text(x + dp(52), y + dp(38), 2, NV_DIM, rel);
		y += dp(56);
		kv_line(&y, "Channel", "none configured", NV_DIM);
		kv_line(&y, "Store", store_base, NV_TEXT);
		setting_note(y + dp(10),
			"Updates ship as a new boot image flashed",
			"from recovery; there is no OTA channel on",
			"this device yet.", NULL);
	} else if (!strcmp(it->id, "storage")) {
		const char *paths[3] = { "/opt", "/", SD_MNT };
		const char *lbls[3] = { "/opt  (apps, userdata)", "/  (system)",
					"SD card  (external)" };
		uint32_t cols[3] = { NV_ORANGE, NV_BLUE, NV_GREEN };
		int nvols = 2 + sd_mounted();
		for (int i = 0; i < nvols; i++) {
			struct statvfs sv;
			if (statvfs(paths[i], &sv) != 0 || !sv.f_blocks) {
				nv_text(x, y, 3, NV_TEXT, lbls[i]);
				y += dp(20);
				kv_line(&y, "State", "unavailable", NV_DIM);
				continue;
			}
			unsigned long long tot = (unsigned long long)sv.f_blocks * sv.f_frsize;
			unsigned long long fre = (unsigned long long)sv.f_bavail * sv.f_frsize;
			int pct = (int)((tot - fre) * 100 / tot);
			nv_text(x, y, 3, NV_TEXT, lbls[i]);
			snprintf(buf, sizeof(buf), "Used %d%%", pct);
			nv_text_right(W() - margin, y, 2, NV_DIM, buf);
			y += dp(20);
			bar(x, y, w, dp(6), pct, cols[i]);
			y += dp(16);
			snprintf(buf, sizeof(buf), "%llu MB free of %llu MB",
				 fre >> 20, tot >> 20);
			nv_text(x, y, 2, NV_DIM, buf);
			y += dp(22);
		}
		if (!sd_mounted())
			kv_line(&y, "SD card", "not inserted", NV_DIM);
	} else if (!strcmp(it->id, "language")) {
		app_icon(x, y, dp(40), NV_CYAN, "browser");
		nv_text(x + dp(52), y + dp(2), 4, NV_TEXT, "English (US)");
		nv_text(x + dp(52), y + dp(38), 2, NV_ACCENT, "selected");
		y += dp(56);
		kv_line(&y, "Available", "English", NV_TEXT);
		setting_note(y + dp(10),
			"Only English is available: the UI font is",
			"ASCII-only, other languages render as '?'.",
			NULL, NULL);
	} else if (!strcmp(it->id, "datetime")) {
		time_t t = time(NULL);
		struct tm lt, gt;
		localtime_r(&t, &lt);
		gmtime_r(&t, &gt);
		char ts[16], ds[64], gs[32];
		snprintf(ts, sizeof(ts), "%02d:%02d", lt.tm_hour, lt.tm_min);
		strftime(ds, sizeof(ds), "%A, %d %B %Y", &lt);
		snprintf(gs, sizeof(gs), "%02d:%02d", gt.tm_hour, gt.tm_min);
		nv_text(x, y, 8, NV_TEXT, ts);
		y += dp(48);
		kv_line(&y, "Date", ds, NV_TEXT);
		kv_line(&y, "GMT", gs, NV_TEXT);
		kv_line(&y, "Timezone", tz_list[tz_current()].name, NV_ACCENT);
		kv_line(&y, "RTC", "not available (reads 1970)", NV_DIM);
		setting_note(y + dp(8),
			"Timezone cycles with the button below. Set clock",
			"opens the keyboard to type a UTC timestamp",
			"(YYYY-MM-DD HH:MM:SS). tools/timesync.py on",
			"the PC is the exact way to sync.");
	} else if (!strcmp(it->id, "bluetooth")) {
		kv_line(&y, "Adapter", bt_avail ? "hci0" : "none",
			bt_avail ? NV_TEXT : NV_DIM);
		kv_line(&y, "State", bt_avail ? "ready" : "unavailable",
			bt_avail ? NV_TEXT : NV_DIM);
		setting_note(y + dp(10),
			"BlueZ runs in the background; pair and",
			"connect from a shell: bluetoothctl, then",
			"power on / agent on / scan on / pair.",
			"Audio (A2DP, HFP) waits on an audio stack.");
	} else if (!strcmp(it->id, "mobile")) {
		kv_line(&y, "Modem", "not started", NV_DIM);
		kv_line(&y, "Interfaces", "none", NV_DIM);
		setting_note(y + dp(10),
			"Modem firmware is mounted at /modem but the",
			"subsystem is not started, so calls and mobile",
			"data are unavailable.", NULL);
	} else if (!strcmp(it->id, "hotspot")) {
		char ip[32] = "";
		const char *ifn = si.net_if[0] ? si.net_if : "usb0";
		int on = iface_ip(ifn, ip, sizeof(ip)) == 0;
		kv_line(&y, "USB tethering", on ? "on" : "off",
			on ? NV_ACCENT : NV_DIM);
		kv_line(&y, "Interface", ifn, NV_TEXT);
		kv_line(&y, "Address", ip[0] ? ip : "-", NV_TEXT);
		kv_line(&y, "DHCP server", "udhcpd", NV_TEXT);
		setting_note(y + dp(10),
			"USB tethering is configured at boot; the PC",
			"gets 192.168.42.2 on the RNDIS link. There is",
			"no Wi-Fi hotspot support.", NULL);
	} else if (!strcmp(it->id, "battery")) {
		char bat[64];
		uint32_t bcol = battery_label(bat, sizeof(bat));
		snprintf(buf, sizeof(buf), "%d%%", bat_display());
		nv_text(x, y, 8, bcol, bat_display() >= 0 ? buf : "--");
		y += dp(48);
		bar(x, y, w, dp(8), bat_display(), bcol);
		y += dp(24);
		kv_line(&y, "Status", si.bat_status, bcol);
		kv_line(&y, "Summary", bat, bcol);
		snprintf(buf, sizeof(buf), "%d.%02d V", si.bat_mv / 1000,
			 (si.bat_mv % 1000) / 10);
		kv_line(&y, "Voltage", buf, NV_TEXT);
		snprintf(buf, sizeof(buf), "%d C", si.bat_temp);
		kv_line(&y, "Temperature", buf, NV_TEXT);
		char hl[32] = "";
		nv_read_str("/sys/class/power_supply/battery/health", hl, sizeof(hl));
		kv_line(&y, "Health", hl[0] ? hl : "unknown", NV_TEXT);
		char ct[32] = "";
		nv_read_str("/sys/class/power_supply/battery/charge_type", ct, sizeof(ct));
		kv_line(&y, "Charge type", ct[0] ? ct : "-", NV_TEXT);
		char cv[32] = "";
		nv_read_str("/sys/class/power_supply/battery/current_now", cv, sizeof(cv));
		snprintf(buf, sizeof(buf), "%ld mA", atol(cv) / 1000);
		kv_line(&y, "Current", buf, NV_TEXT);
		char uo[16] = "";
		nv_read_str("/sys/class/power_supply/usb/online", uo, sizeof(uo));
		kv_line(&y, "Charger", uo[0] && uo[0] != '0' ? "USB online" : "not connected",
			uo[0] && uo[0] != '0' ? NV_GREEN : NV_DIM);
		snprintf(buf, sizeof(buf), "%d%% (raw gauge)", si.bat_cap);
		kv_line(&y, "Coulomb", buf, NV_DIM);
		snprintf(buf, sizeof(buf), "%d%%", si.bat_est);
		kv_line(&y, "Voltage est", buf, si.bat_est > 0 ? NV_GREEN : NV_DIM);
		snprintf(buf, sizeof(buf), "%dd %02dh %02dm", si.uptime_s / 86400,
			 (si.uptime_s / 3600) % 24, (si.uptime_s / 60) % 60);
		kv_line(&y, "Uptime", buf, NV_TEXT);
		y += dp(6);
		draw_bat_graph(x, y, w, dp(64));
	} else if (!strcmp(it->id, "perf")) {
		char gov[32] = "";
		nv_read_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor",
			    gov, sizeof(gov));
		const char *mode = !strcmp(gov, "performance") ? "Performance" :
				   !strcmp(gov, "powersave") ? "Power save" :
				   !strcmp(gov, "schedutil") ? "Balanced" :
				   gov[0] ? gov : "-";
		nv_text(x, y, 5, NV_TEXT, mode);
		y += dp(38);
		kv_line(&y, "CPU governor", gov[0] ? gov : "-", NV_ACCENT);
		char f[32];
		if (nv_read_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq",
				f, sizeof(f)) == 0) {
			snprintf(buf, sizeof(buf), "%ld MHz (little)", atol(f) / 1000);
			kv_line(&y, "Cluster 0", buf, NV_TEXT);
		}
		if (nv_read_str("/sys/devices/system/cpu/cpu6/cpufreq/scaling_cur_freq",
				f, sizeof(f)) == 0) {
			snprintf(buf, sizeof(buf), "%ld MHz (big)", atol(f) / 1000);
			kv_line(&y, "Cluster 1", buf, NV_TEXT);
		}
		char g[64] = "";
		nv_read_str("/sys/class/kgsl/kgsl-3d0/gpu_model", g, sizeof(g));
		kv_line(&y, "GPU", g[0] ? g : "-", NV_TEXT);
		if (nv_read_str("/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq",
				f, sizeof(f)) == 0) {
			snprintf(buf, sizeof(buf), "%ld MHz", atol(f) / 1000000);
			kv_line(&y, "GPU clock", buf, NV_TEXT);
		}
		if (nv_read_str("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage",
				f, sizeof(f)) == 0) {
			char *pc = strchr(f, '%');
			if (pc) *pc = 0;
			snprintf(buf, sizeof(buf), "%d%%", atoi(f));
			kv_line(&y, "GPU load", buf, NV_TEXT);
		}
		setting_note(y + dp(8),
			"CPU and GPU frequency policy. Powersave",
			"keeps the little cluster at its lowest OPP,",
			"balanced uses schedutil, performance pins",
			"the maximum clocks (hot, for benchmarks).");
	} else if (!strcmp(it->id, "sleep")) {
		nv_text(x, y, 4, NV_TEXT, "Power saving");
		y += dp(28);
		char tv[32];
		if (screen_timeout == 0)
			snprintf(tv, sizeof(tv), "never");
		else if (screen_timeout < 60)
			snprintf(tv, sizeof(tv), "%d s", screen_timeout);
		else
			snprintf(tv, sizeof(tv), "%d min", screen_timeout / 60);
		kv_line(&y, "Screen timeout", tv, NV_TEXT);
		kv_line(&y, "Deep sleep", deep_sleep ? "on (experimental)" : "off",
			deep_sleep ? NV_WARN : NV_DIM);
		kv_line(&y, "Haptics", haptics ? "on" : "off",
			haptics ? NV_TEXT : NV_DIM);
		y += dp(6);
		nv_fill(x, y, w, 2, NV_BORDER);
		y += dp(12);
		nv_text(x, y, 4, NV_TEXT, "Bedtime mode");
		y += dp(28);
		kv_line(&y, "Bedtime", bedtime ? "on" : "off",
			bedtime ? NV_PURPLE : NV_DIM);
		kv_line(&y, "Effects", "dim + DND + lock message", NV_DIM);
		setting_note(y + dp(8),
			"Bedtime is the user wind-down mode; screen",
			"timeout and deep sleep are the power-saving",
			"mechanism. Deep sleep needs a wake-up test",
			"on the device before enabling.");
	}

	if (!strcmp(it->id, "sleep")) {
		nav_btn(0, 4, "Timeout", NV_BLUE, 0);
		nav_btn(1, 4, "Bedtime", NV_PURPLE, 0);
		nav_btn(2, 4, "Deep", NV_WARN, 0);
		nav_btn(3, 4, "Haptics", NV_CYAN, haptics);
	} else if (!strcmp(it->id, "perf")) {
		nav_btn(0, 3, "Power save", NV_GREEN, cpu_mode == 2);
		nav_btn(1, 3, "Balanced", NV_BLUE, cpu_mode == 0);
		nav_btn(2, 3, "Performance", NV_ORANGE, cpu_mode == 1);
	} else if (!strcmp(it->id, "datetime")) {
		nav_btn(0, 2, "Timezone", NV_ACCENT, 0);
		nav_btn(1, 2, "Set clock", NV_BLUE, 0);
	} else if (!strcmp(it->id, "hotspot")) {
		nav_btn(0, 1, "USB options", NV_BLUE, 0);
	}
	draw_toast(nav_y() - dp(8) - 32);
	home_indicator();

}

/* ---------- app info ---------- */

static int info_app;

static void draw_appinfo(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	app_bar("APP INFO", NULL);
	app_back();
	int y = body_y() + dp(12);
	app_icon(margin, y, dp(48), app_colors[info_app % 10],
		 app_icon_name(apps[info_app].name));
	char nm[64];
	trunc_txt(nm, sizeof(nm), apps[info_app].name, W() - 2 * margin - dp(60), 5);
	nv_text(margin + dp(60), y, 5, NV_TEXT, nm);
	nv_text(margin + dp(60), y + dp(36), 2, NV_DIM, apps[info_app].id);
	y += dp(64);
	kv_line(&y, "App ID", apps[info_app].id, NV_TEXT);
	kv_line(&y, "Execute", apps[info_app].exec, NV_TEXT);
	char ic[8];
	snprintf(ic, sizeof(ic), "%s", apps[info_app].icon);
	kv_line(&y, "Icon key", ic, NV_TEXT);
	char path[96];
	snprintf(path, sizeof(path), "%s/%s", APPS_DIR, apps[info_app].id);
	kv_line(&y, "Location", path, NV_TEXT);
	home_indicator();

}

/* ---------- web browser (HTML + small CSS subset, no JavaScript) ---------- */

#define PAGE_LINES 256
#define PAGE_COLS  64

static char page_title[64];
static char page_lines[PAGE_LINES][PAGE_COLS + 1];
static int page_n;
static int page_off;
static uint32_t page_fg = 0xe8eef4, page_bg = 0x101418;

static void page_push(const char *line)
{
	if (page_n < PAGE_LINES)
		snprintf(page_lines[page_n++], PAGE_COLS + 1, "%s", line);
}

static void page_flush(char *line, int *ll, int blank)
{
	if (*ll > 0) {
		line[*ll] = 0;
		page_push(line);
		*ll = 0;
		line[0] = 0;
	}
	if (blank && page_n > 0 && page_n < PAGE_LINES &&
	    page_lines[page_n - 1][0] != 0)
		page_lines[page_n++][0] = 0;
}

static int html_tag_is(const char *t, const char *name)
{
	int n = strlen(name);
	for (int i = 0; i < n; i++) {
		char c = t[i];
		if (c >= 'A' && c <= 'Z') c += 32;
		if (c != name[i]) return 0;
	}
	char c = t[n];
	return c == 0 || c == ' ' || c == '>' || c == '/';
}

/* decode one entity after '&'; returns bytes written to out (0 = none) */
static int html_entity(const char **pp, char out[4])
{
	const char *p = *pp;   /* just after '&' */
	static const struct { const char *name; char c; } ent[] = {
		{ "amp;", '&' }, { "lt;", '<' }, { "gt;", '>' }, { "quot;", '"' },
		{ "apos;", '\'' }, { "nbsp;", ' ' },
	};
	for (size_t i = 0; i < sizeof(ent) / sizeof(ent[0]); i++) {
		size_t n = strlen(ent[i].name);
		if (!strncmp(p, ent[i].name, n)) {
			*pp = p + n;
			out[0] = ent[i].c;
			return 1;
		}
	}
	if (*p == '#') {   /* numeric entity -> UTF-8 */
		unsigned v = 0;
		int hex = 0;
		const char *q = p + 1;
		if (*q == 'x' || *q == 'X') { hex = 1; q++; }
		const char *d0 = q;
		while (*q) {
			int dv;
			if (*q >= '0' && *q <= '9') dv = *q - '0';
			else if (hex && *q >= 'a' && *q <= 'f') dv = *q - 'a' + 10;
			else if (hex && *q >= 'A' && *q <= 'F') dv = *q - 'A' + 10;
			else break;
			v = v * (hex ? 16 : 10) + dv;
			q++;
		}
		if (q > d0 && *q == ';') {
			*pp = q + 1;
			if (v < 0x80) { out[0] = (char)v; return 1; }
			if (v < 0x800) {
				out[0] = (char)(0xC0 | (v >> 6));
				out[1] = (char)(0x80 | (v & 0x3f));
				return 2;
			}
			if (v < 0x10000) {
				out[0] = (char)(0xE0 | (v >> 12));
				out[1] = (char)(0x80 | ((v >> 6) & 0x3f));
				out[2] = (char)(0x80 | (v & 0x3f));
				return 3;
			}
			out[0] = (char)(0xF0 | (v >> 18));
			out[1] = (char)(0x80 | ((v >> 12) & 0x3f));
			out[2] = (char)(0x80 | ((v >> 6) & 0x3f));
			out[3] = (char)(0x80 | (v & 0x3f));
			return 4;
		}
	}
	return 0;
}

/* very small CSS subset: pick a usable #RRGGBB for a property. Only dark
 * backgrounds and light foregrounds are accepted so random page CSS cannot
 * make the text unreadable. */
static int css_hex(const char *html, const char *prop, int want_dark, uint32_t *out)
{
	const char *p = strstr(html, prop);
	while (p) {
		const char *h = strchr(p, '#');
		if (!h)
			break;
		unsigned v = 0;
		if (sscanf(h + 1, "%6x", &v) == 1 && v <= 0xffffff) {
			int lum = (((v >> 16) & 0xff) * 299 + ((v >> 8) & 0xff) * 587 +
				   (v & 0xff) * 114) / 1000;
			if (want_dark ? lum < 90 : lum > 120) {
				*out = v;
				return 1;
			}
		}
		p = h + 1;
	}
	return 0;
}

/* HTML -> text lines; applies the last #RRGGBB after "background"/"color" */
static void html_to_text(const char *h)
{
	char line[PAGE_COLS * 2] = "";
	int ll = 0;
	int in_script = 0, in_style = 0, in_title = 0;
	page_n = 0;
	page_title[0] = 0;
	page_off = 0;

	uint32_t bg = 0, fg = 0;
	page_bg = css_hex(h, "background", 1, &bg) ? bg : 0x101418;
	page_fg = css_hex(h, "color", 0, &fg) ? fg : 0xe8eef4;

	while (*h) {
		if (*h == '<') {
			const char *t = h + 1;
			const char *e = strchr(h, '>');
			if (!e) break;
			if (html_tag_is(t, "script")) in_script = 1;
			else if (html_tag_is(t, "/script")) in_script = 0;
			else if (html_tag_is(t, "style")) in_style = 1;
			else if (html_tag_is(t, "/style")) in_style = 0;
			else if (html_tag_is(t, "title")) in_title = 1;
			else if (html_tag_is(t, "/title")) in_title = 0;
			else if (!in_script && !in_style) {
				if (html_tag_is(t, "br") || html_tag_is(t, "p") ||
				    html_tag_is(t, "/p") || html_tag_is(t, "div") ||
				    html_tag_is(t, "/div") || html_tag_is(t, "tr") ||
				    html_tag_is(t, "h1") || html_tag_is(t, "h2") ||
				    html_tag_is(t, "h3") || html_tag_is(t, "section") ||
				    html_tag_is(t, "header") || html_tag_is(t, "footer") ||
				    html_tag_is(t, "ul") || html_tag_is(t, "/ul")) {
					page_flush(line, &ll, 1);
				} else if (html_tag_is(t, "li")) {
					page_flush(line, &ll, 0);
					snprintf(line, sizeof(line), "- ");
					ll = 2;
				}
			}
			h = e + 1;
			continue;
		}
		char c = *h++;
		if (in_title) {
			size_t n = strlen(page_title);
			if (c != '\n' && n < sizeof(page_title) - 1) {
				page_title[n] = c;
				page_title[n + 1] = 0;
			}
			continue;
		}
		if (in_script || in_style)
			continue;
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		if (c == '&') {
			char eb[4];
			int en = html_entity(&h, eb);
			if (en > 1) {
				for (int q = 0; q < en && ll < PAGE_COLS - 4; q++)
					line[ll++] = eb[q];
				line[ll] = 0;
				continue;
			}
			if (en == 1)
				c = eb[0];
		}
		if (c == ' ' && (ll == 0 || line[ll - 1] == ' '))
			continue;
		if (ll >= PAGE_COLS - 4) {          /* word wrap */
			int cut = ll;
			while (cut > 0 && line[cut - 1] != ' ')
				cut--;
			if (cut == 0)
				cut = ll;
			char rest[PAGE_COLS * 2];
			snprintf(rest, sizeof(rest), "%s", line + cut);
			line[cut] = 0;
			page_flush(line, &ll, 0);
			snprintf(line, sizeof(line), "%s", rest);
			ll = (int)strlen(line);
		}
		line[ll++] = c;
		line[ll] = 0;
	}
	page_flush(line, &ll, 0);
}

static void browser_load(const char *path)
{
	static char html[262144];
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	int n = (int)fread(html, 1, sizeof(html) - 1, f);
	fclose(f);
	html[n] = 0;
	html_to_text(html);
	if (strstr(html, "<script")) {
		char note[PAGE_COLS * 2] = "[JavaScript is not executed]";
		int l = (int)strlen(note);
		page_flush(note, &l, 1);
	}
}

static void browser_about(void)
{
	char html[2048], wl[128];
	if (wifi_link && wifi_ip[0])
		snprintf(wl, sizeof(wl), "Wi-Fi connected: %s (%s)", wifi_ssid, wifi_ip);
	else if (wifi_avail)
		snprintf(wl, sizeof(wl), "Wi-Fi not connected");
	else
		snprintf(wl, sizeof(wl), "Wi-Fi hardware unavailable");
	snprintf(html, sizeof(html),
		 "<html><title>Nova Browser</title><body>"
		 "<h1>Nova Browser</h1>"
		 "<p>%s</p>"
		 "<p>USB link: %s</p>"
		 "<h2>Test pages</h2>"
		 "<p>http://192.168.42.2:8000/apps/index.txt</p>"
		 "<p>Type a URL in the bar above and press Go.</p>"
		 "<p>HTML and a small CSS subset render; JavaScript is not executed.</p>"
		 "</body></html>",
		 wl, si.net_ip[0] ? si.net_ip : "no address");
	html_to_text(html);
}

static void browser_go(void)
{
	if (!strncmp(url_text, "about:", 6)) {
		browser_about();
		screen = SCR_BROWSER;
		need_redraw = 1;
		return;
	}
	char q[200], cmd[320];
	shell_quote(url_text, q, sizeof(q));
	snprintf(cmd, sizeof(cmd), "wget -q -T 15 -O /tmp/page.html %s && echo INSTALL-OK", q);
	start_task(cmd, TASK_FETCH);
	screen = SCR_BUSY;
	need_redraw = 1;
}

static void browser_open(void)
{
	if (page_n == 0)
		browser_about();
	screen = SCR_BROWSER;
	need_redraw = 1;
}

struct browser_geo {
	int url_y, url_h;
	int content_y, content_h;
};

static void browser_geo(struct browser_geo *g)
{
	g->url_y = body_y() + dp(8);
	g->url_h = dp(32);
	g->content_y = g->url_y + g->url_h + dp(8);
	g->content_h = nav_y() - dp(24) - g->content_y;
}

static void draw_browser(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	char host[96];
	const char *sl = strstr(url_text, "://");
	snprintf(host, sizeof(host), "%s", sl ? sl + 3 : url_text);
	char th[64];
	trunc_txt(th, sizeof(th), host, W() - 2 * margin, 3);
	app_bar("BROWSER", th);
	app_back();

	struct browser_geo g;
	browser_geo(&g);

	/* address bar */
	rrect(margin, g.url_y, W() - 2 * margin, g.url_h, g.url_h / 2, NV_BORDER);
	rrect(margin + 2, g.url_y + 2, W() - 2 * margin - 4, g.url_h - 4,
	      g.url_h / 2 - 2, NV_PANEL);
	char u[160];
	snprintf(u, sizeof(u), "%s%s", kb_open ? kb_text : url_text,
		 kb_open ? "_" : "");
	char ut[160];
	trunc_txt(ut, sizeof(ut), u, W() - 2 * margin - dp(16), 2);
	nv_text(margin + dp(8), g.url_y + (g.url_h - 32) / 2, 2, NV_TEXT, ut);

	/* page */
	nv_fill(margin, g.content_y, W() - 2 * margin, g.content_h, page_bg);
	int lh = dp(12);
	int maxl = g.content_h / lh;
	for (int i = 0; i < maxl && page_off + i < page_n; i++) {
		if (!page_lines[page_off + i][0])
			continue;
		char l[256];
		trunc_txt(l, sizeof(l), page_lines[page_off + i], W() - 2 * margin - dp(8), 2);
		nv_text(margin + dp(4), g.content_y + dp(2) + i * lh, 2, page_fg, l);
	}
	if (page_n == 0)
		nv_text_center(g.content_y + dp(20), 3, NV_DIM, "No page loaded");

	nav_btn(0, 2, "Go", NV_ACCENT, 0);
	nav_btn(1, 2, "Home", NV_TEXT, 0);
	draw_toast(nav_y() - dp(8) - 32);
	home_indicator();

}

/* ---------- local AI assistant ----------
 * Chat + agent runtime. It talks to any local OpenAI-style HTTP endpoint
 * (llama.cpp server). The model can ask for tool actions, which are only
 * executed after the user confirms them.
 */

#define AI_MAX 12
#define AI_TEXT 160

struct ai_msg {
	int role;              /* 0 user, 1 assistant, 2 tool */
	char text[AI_TEXT];
};

static struct ai_msg ai_msgs[AI_MAX];
static int ai_nmsgs;
static int ai_off;
static char ai_action[192];
static int ai_action_kind;      /* 0 none, 1 exec, 2 read, 3 write */
static char ai_action_path[96];
static char ai_action_data[192];
static char ai_reply[2048];

static const char *ai_endpoint(char *buf, int len)
{
	char ep[64];
	if (nv_read_str(STATE_DIR "/ai_endpoint", ep, sizeof(ep)) != 0 || !ep[0])
		snprintf(ep, sizeof(ep), "192.168.42.2:8080");
	snprintf(buf, len, "%s", ep);
	return buf;
}

static void ai_add(int role, const char *text)
{
	if (ai_nmsgs >= AI_MAX) {
		memmove(&ai_msgs[0], &ai_msgs[1], sizeof(ai_msgs[0]) * (AI_MAX - 1));
		ai_nmsgs = AI_MAX - 1;
	}
	ai_msgs[ai_nmsgs].role = role;
	snprintf(ai_msgs[ai_nmsgs].text, AI_TEXT, "%s", text);
	ai_nmsgs++;
	ai_off = ai_nmsgs > 6 ? ai_nmsgs - 6 : 0;
}

/* minimal HTTP/1.0 POST for the assistant (plain HTTP, numeric IPv4 host) */
static int http_post(const char *hostport, const char *path, const char *body,
		     char *out, int outlen)
{
	char host[64];
	int port = 80;
	const char *colon = strchr(hostport, ':');
	if (colon) {
		int hl = (int)(colon - hostport);
		if (hl > (int)sizeof(host) - 1) hl = sizeof(host) - 1;
		memcpy(host, hostport, hl);
		host[hl] = 0;
		port = atoi(colon + 1);
	} else {
		snprintf(host, sizeof(host), "%s", hostport);
	}
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return -1;
	/* a CPU-bound local model can take minutes to answer: wait, but bound it */
	struct timeval tv = { .tv_sec = 300, .tv_usec = 0 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, host, &sa.sin_addr) != 1) {
		close(fd);
		return -1;
	}
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	char req[320];
	int rl = snprintf(req, sizeof(req),
			 "POST %s HTTP/1.0\r\nHost: %s\r\n"
			 "Content-Type: application/json\r\nContent-Length: %d\r\n\r\n",
			 path, host, (int)strlen(body));
	if (send(fd, req, rl, 0) != rl || send(fd, body, strlen(body), 0) != (int)strlen(body)) {
		close(fd);
		return -1;
	}
	int n = 0;
	for (;;) {
		int r = recv(fd, out + n, outlen - 1 - n, 0);
		if (r <= 0)
			break;
		n += r;
		if (n >= outlen - 1)
			break;
	}
	out[n] = 0;
	close(fd);
	char *hdr = strstr(out, "\r\n\r\n");
	if (hdr)
		memmove(out, hdr + 4, strlen(hdr + 4) + 1);
	return (int)strlen(out);
}

static void json_escape(const char *in, char *out, int len)
{
	int o = 0;
	for (; *in && o < len - 3; in++) {
		unsigned char c = *in;
		if (c == '"' || c == '\\') {
			out[o++] = '\\';
			out[o++] = c;
		} else if (c == '\n') {
			out[o++] = '\\';
			out[o++] = 'n';
		} else if (c >= 32) {
			out[o++] = c;
		}
	}
	out[o] = 0;
}

/* pull a string field out of an OpenAI-style JSON reply */
static int json_str_field(const char *json, const char *key, char *out, int len)
{
	char pat[64];
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	const char *p = strstr(json, pat);
	if (!p)
		return -1;
	p += strlen(pat);       /* skip the key, land on ':' or spaces */
	p = strchr(p, '"');     /* opening quote of the value */
	if (!p)
		return -1;
	p++;
	int o = 0;
	while (*p && *p != '"' && o < len - 1) {
		if (*p == '\\') {
			p++;
			if (!*p)
				break;
			if (*p == 'n')
				out[o++] = '\n';
			else if (*p == 't')
				out[o++] = '\t';
			else
				out[o++] = *p;
			p++;
		} else {
			out[o++] = *p++;
		}
	}
	out[o] = 0;
	return o;
}

/* reasoning models may leave "content" empty and put the text in
 * "reasoning_content": fall back to it */
static int json_content(const char *json, char *out, int len)
{
	int n = json_str_field(json, "content", out, len);
	if (n > 0)
		return n;
	return json_str_field(json, "reasoning_content", out, len);
}

/* find a tool request in the model text: [EXEC cmd], [READ path],
 * [WRITE path] ... [END] */
static void ai_parse_action(const char *txt)
{
	const char *p;
	ai_action_kind = 0;
	ai_action[0] = ai_action_path[0] = ai_action_data[0] = 0;
	if ((p = strstr(txt, "[EXEC "))) {
		const char *e = strchr(p + 6, ']');
		if (!e)
			return;
		int n = (int)(e - (p + 6));
		if (n > (int)sizeof(ai_action_data) - 1)
			n = sizeof(ai_action_data) - 1;
		memcpy(ai_action_data, p + 6, n);
		ai_action_data[n] = 0;
		ai_action_kind = 1;
		snprintf(ai_action, sizeof(ai_action), "Run: %s", ai_action_data);
	} else if ((p = strstr(txt, "[READ "))) {
		const char *e = strchr(p + 6, ']');
		if (!e)
			return;
		int n = (int)(e - (p + 6));
		if (n > (int)sizeof(ai_action_path) - 1)
			n = sizeof(ai_action_path) - 1;
		memcpy(ai_action_path, p + 6, n);
		ai_action_path[n] = 0;
		ai_action_kind = 2;
		snprintf(ai_action, sizeof(ai_action), "Read: %s", ai_action_path);
	} else if ((p = strstr(txt, "[WRITE "))) {
		const char *e = strchr(p + 7, ']');
		const char *end = e ? strstr(e, "[END]") : NULL;
		if (!e || !end)
			return;
		int n = (int)(e - (p + 7));
		if (n > (int)sizeof(ai_action_path) - 1)
			n = sizeof(ai_action_path) - 1;
		memcpy(ai_action_path, p + 7, n);
		ai_action_path[n] = 0;
		n = (int)(end - (e + 1));
		if (n > (int)sizeof(ai_action_data) - 1)
			n = sizeof(ai_action_data) - 1;
		memcpy(ai_action_data, e + 1, n);
		ai_action_data[n] = 0;
		ai_action_kind = 3;
		snprintf(ai_action, sizeof(ai_action), "Write: %s", ai_action_path);
	}
}

static void ai_send(void)
{
	if (!ai_input[0])
		return;
	ai_add(0, ai_input);
	char esc[256], body[640], ep[64];
	json_escape(ai_input, esc, sizeof(esc));
	snprintf(body, sizeof(body),
		 "{\"messages\":[{\"role\":\"system\",\"content\":"
		 "\"You run on NovaLinux (Linux phone). Answer briefly. "
		 "You may request tools with [EXEC cmd], [READ path] or "
		 "[WRITE path]... [END] on their own line.\"},"
		 "{\"role\":\"user\",\"content\":\"%s\"}],\"max_tokens\":160}",
		 esc);
	ai_endpoint(ep, sizeof(ep));
	int n = http_post(ep, "/v1/chat/completions", body, ai_reply, sizeof(ai_reply));
	char content[AI_TEXT] = "";
	if (n <= 0 || json_content(ai_reply, content, sizeof(content)) < 0) {
		/* /completion fallback */
		snprintf(body, sizeof(body),
			 "{\"prompt\":\"You run on NovaLinux. %s\",\"n_predict\":160}",
			 esc);
		n = http_post(ep, "/completion", body, ai_reply, sizeof(ai_reply));
		if (n <= 0 || json_content(ai_reply, content, sizeof(content)) < 0)
			snprintf(content, sizeof(content), "No AI endpoint at %s", ep);
	}
	ai_add(1, content);
	ai_parse_action(content);
	ai_input[0] = 0;
	need_redraw = 1;
}

static void ai_run_action(void)
{
	if (ai_action_kind == 0)
		return;
	if (ai_action_kind == 1) {
		FILE *f = popen(ai_action_data, "r");
		char out[AI_TEXT];
		int n = 0, c;
		while (f && (c = fgetc(f)) != EOF && n < AI_TEXT - 1)
			out[n++] = (char)c;
		if (f)
			pclose(f);
		out[n] = 0;
		ai_add(2, out[0] ? out : "(no output)");
	} else if (ai_action_kind == 2) {
		FILE *f = fopen(ai_action_path, "r");
		char out[AI_TEXT];
		int n = f ? (int)fread(out, 1, AI_TEXT - 1, f) : 0;
		if (f)
			fclose(f);
		out[n] = 0;
		ai_add(2, n > 0 ? out : "(cannot read)");
	} else {
		FILE *f = fopen(ai_action_path, "w");
		if (f) {
			fputs(ai_action_data, f);
			fclose(f);
			ai_add(2, "file written");
		} else {
			ai_add(2, "write failed");
		}
	}
	ai_action_kind = 0;
	need_redraw = 1;
}

struct assist_geo {
	int log_y, log_bottom;
	int action_y, action_h;
	int input_y, input_h;
};

static void assist_geo(struct assist_geo *g)
{
	g->log_y = body_y() + dp(8);
	int bottom;
	if (kb_open) {
		struct kb_geo kg;
		kb_geo(&kg);
		bottom = kg.y;
	} else {
		bottom = H() - ind_h - dp(8);
	}
	g->input_h = dp(34);
	g->input_y = bottom - dp(6) - g->input_h;
	g->action_h = dp(26);
	g->action_y = g->input_y - dp(6) - g->action_h;
	g->log_bottom = (ai_action_kind ? g->action_y : g->input_y) - dp(6);
}

static void draw_assist(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	status_bar();
	char ep[64];
	ai_endpoint(ep, sizeof(ep));
	app_bar("ASSISTANT", ep);

	struct assist_geo g;
	assist_geo(&g);

	int y = g.log_y;
	int maxl = (g.log_bottom - g.log_y) / dp(20);
	int shown = 0;
	for (int i = ai_off; i < ai_nmsgs && shown < maxl; i++, shown++) {
		uint32_t col = ai_msgs[i].role == 0 ? NV_BLUE :
			       ai_msgs[i].role == 1 ? NV_ACCENT : NV_WARN;
		const char *pfx = ai_msgs[i].role == 0 ? "> " :
				  ai_msgs[i].role == 1 ? "AI " : "$ ";
		char line[AI_TEXT + 8];
		snprintf(line, sizeof(line), "%s%s", pfx, ai_msgs[i].text);
		char l1[AI_TEXT + 8];
		trunc_txt(l1, sizeof(l1), line, W() - 2 * margin, 2);
		nv_text(margin, y, 2, col, l1);
		y += dp(20);
	}
	if (ai_nmsgs == 0)
		nv_text_center(g.log_y + dp(40), 3, NV_DIM, "Ask the local AI");

	if (ai_action_kind) {
		panel(margin, g.action_y, W() - 2 * margin, g.action_h, NV_PANEL, NV_WARN);
		char a[64];
		trunc_txt(a, sizeof(a), ai_action, W() - 2 * margin - dp(140), 2);
		nv_text(margin + dp(8), g.action_y + (g.action_h - 32) / 2, 2, NV_WARN, a);
		int bw = dp(44);
		rrect(W() - margin - 2 * bw - dp(12), g.action_y + dp(3), bw, g.action_h - dp(6), dp(6), NV_ACCENT);
		nv_text(W() - margin - 2 * bw - dp(12) + (bw - nv_textw(2, "Run")) / 2, g.action_y + (g.action_h - 32) / 2, 2, 0x0b1030, "Run");
		rrect(W() - margin - bw - dp(4), g.action_y + dp(3), bw, g.action_h - dp(6), dp(6), NV_PANEL2);
		nv_text(W() - margin - bw - dp(4) + (bw - nv_textw(2, "Skip")) / 2, g.action_y + (g.action_h - 32) / 2, 2, NV_DIM, "Skip");
	}

	/* input pill */
	rrect(margin, g.input_y, W() - 2 * margin, g.input_h, g.input_h / 2, NV_BORDER);
	rrect(margin + 2, g.input_y + 2, W() - 2 * margin - 4, g.input_h - 4, g.input_h / 2 - 2, NV_PANEL);
	char in[160];
	snprintf(in, sizeof(in), "%s%s", kb_open && kb_mode == 4 ? kb_text : ai_input,
		 kb_open && kb_mode == 4 ? "_" : "");
	char it[160];
	trunc_txt(it, sizeof(it), in[0] ? in : "Message the assistant...", W() - 2 * margin - dp(80), 2);
	nv_text(margin + dp(10), g.input_y + (g.input_h - 32) / 2, 2,
		in[0] ? NV_TEXT : NV_DIM, it);
	nv_text_right(W() - margin - dp(10), g.input_y + (g.input_h - 32) / 2, 2, NV_ACCENT, "SEND");

	home_indicator();

}


/* ---------- OOBE: first-boot setup wizard ---------- */
enum { OB_WELCOME, OB_LANG, OB_REGION, OB_LAYOUT, OB_TZ, OB_NET, OB_UPD,
       OB_IDENT, OB_PIN, OB_RESTORE, OB_PRIVACY, OB_DONE };

static const char *ob_titles[] = {
	"Welcome", "Language", "Region", "Keyboard layout", "Time zone",
	"Network", "Updates and licenses", "Sign in", "Secure your device",
	"Restore backup", "Privacy", "Done"
};
static const char *ob_langs[] = { "English", "Tiếng Việt", "中文", "日本語" };
static const char *ob_regions[] = { "Vietnam", "United States", "China",
				    "Japan", "India", "European Union" };
static const char *ob_layouts[] = { "QWERTY", "AZERTY", "QWERTZ" };
static const char *ob_priv_txt[] = { "Diagnostic data", "Location services",
				     "Ads and personalization", "Device linking" };

static void ob_save(const char *name, const char *val)
{
	char p[128];
	mkdir(STATE_DIR, 0755);
	snprintf(p, sizeof(p), STATE_DIR "/%s", name);
	FILE *f = fopen(p, "w");
	if (f) {
		fprintf(f, "%s\n", val);
		fclose(f);
	}
}

static void ob_save_int(const char *name, int v)
{
	char b[16];
	snprintf(b, sizeof(b), "%d", v);
	ob_save(name, b);
}

static int ob_backups(void)
{
	int n = 0;
	const char *dirs[] = { "/opt/backups", SD_MNT };
	for (int d = 0; d < 2; d++) {
		DIR *dpd = opendir(dirs[d]);
		if (!dpd)
			continue;
		struct dirent *e;
		while ((e = readdir(dpd)))
			if (strstr(e->d_name, ".nova-backup"))
				n++;
		closedir(dpd);
	}
	return n;
}

static void ob_button(int x, int y, int w, int h, const char *label, int primary)
{
	panel(x, y, w, h, primary ? NV_ACCENT : NV_PANEL,
	      primary ? NV_ACCENT : NV_BORDER);
	nv_text(x + (w - nv_textw(3, label)) / 2, y + (h - 48) / 2, 3,
		primary ? NV_ON_ACCENT : NV_DIM, label);
}

static void ob_title(const char *t)
{
	nv_text_center(dp(88), 5, NV_TEXT, t);
	nv_fill((W() - dp(56)) / 2, dp(168), dp(56), dp(3), NV_ACCENT);
}

static void ob_btn_geo(int *bx, int *by, int *bw, int *bh)
{
	*bw = dp(140);
	*bh = dp(56);
	*by = H() - dp(148);
	*bx = W() - margin - *bw;
}

static void ob_list_geo(int n, int *cols, int *rh, int *gap, int *y0, int *colw)
{
	*cols = n > 4 ? 2 : 1;
	*rh = dp(52);
	*gap = dp(8);
	*y0 = dp(210);
	*colw = (W() - 2 * margin - (*cols - 1) * dp(12)) / *cols;
}

static void ob_advance(void)
{
	switch (ob_step) {
	case OB_LANG:
		ob_save("lang", ob_langs[ob_lang]);
		kb_vi = ob_lang == 1;   /* "Tiếng Việt": Telex on */
		state_set(STATE_DIR "/kb_vi", kb_vi);
		break;
	case OB_REGION:
		ob_save("region", ob_regions[ob_region]);
		break;
	case OB_LAYOUT:
		ob_save("kb_layout", ob_layouts[ob_layout]);
		break;
	case OB_TZ:
		tz_set(ob_tzi);
		break;
	case OB_UPD:
		ob_save("license_ack", "1");
		break;
	case OB_IDENT:
		ob_save("owner", "local");
		break;
	case OB_PRIVACY:
		ob_save_int("diag", ob_priv_on[0]);
		ob_save_int("location", ob_priv_on[1]);
		ob_save_int("persona", ob_priv_on[2]);
		ob_save_int("devlink", ob_priv_on[3]);
		ob_save("oobe_done", "1");
		oobe_active = 0;
		space = 0;
		screen = SCR_HOME;
		need_redraw = 1;
		return;
	}
	ob_step++;
	need_redraw = 1;
}

static void draw_oobe(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);

	if (ob_step == OB_WELCOME) {
		nv_text_center(H() * 28 / 100, 7, NV_TEXT, "Welcome");
		nv_text_center(H() * 28 / 100 + 7 * 16 + dp(10), 5, NV_ACCENT, "NovaLinux");
		nv_text_center(H() * 42 / 100, 3, NV_DIM, "A few quick steps and your");
		nv_text_center(H() * 42 / 100 + 48 + dp(4), 3, NV_DIM, "phone is ready to use.");
		int w = dp(220), h = dp(60), cx = (W() - w) / 2, cy = H() * 62 / 100;
		ob_button(cx, cy, w, h, "Get started", 1);
		home_indicator();
		return;
	}

	if (ob_step <= OB_PRIVACY) {
		char prog[32];
		snprintf(prog, sizeof(prog), "Step %d of 10", ob_step);
		nv_text_right(W() - margin, dp(40), 2, NV_DIM, prog);
	}
	ob_title(ob_titles[ob_step]);

	switch (ob_step) {
	case OB_LANG:
	case OB_REGION:
	case OB_LAYOUT:
	case OB_TZ: {
		int n = ob_step == OB_LANG ? 4 :
			ob_step == OB_REGION ? 6 :
			ob_step == OB_LAYOUT ? 3 : tz_count();
		int cols, rh, gap, y0, colw;
		ob_list_geo(n, &cols, &rh, &gap, &y0, &colw);
		int sel_all = ob_step == OB_LANG ? ob_lang :
			      ob_step == OB_REGION ? ob_region :
			      ob_step == OB_LAYOUT ? ob_layout : ob_tzi;
		for (int i = 0; i < n; i++) {
			int c = i % cols, r = i / cols;
			int rx = margin + c * (colw + dp(12));
			int ry = y0 + r * (rh + gap);
			int sel = i == sel_all;
			panel(rx, ry, colw, rh, sel ? NV_PANEL2 : NV_PANEL,
			      sel ? NV_ACCENT : NV_BORDER);
			int dcx = rx + dp(26), dcy = ry + rh / 2;
			disc(dcx, dcy, dp(9), sel ? NV_ACCENT : NV_BORDER);
			if (sel)
				disc(dcx, dcy, dp(4), NV_BG);
			const char *lbl = ob_step == OB_LANG ? ob_langs[i] :
					  ob_step == OB_REGION ? ob_regions[i] :
					  ob_step == OB_LAYOUT ? ob_layouts[i] :
					  tz_list[i].name;
			nv_text(rx + dp(48), ry + (rh - 48) / 2, 3,
				sel ? NV_TEXT : NV_DIM, lbl);
		}
		const char *note = ob_step == OB_LANG ?
			"Used for date formats and future apps." :
			ob_step == OB_LAYOUT ?
			"The built-in on-screen keyboard stays QWERTY for now." :
			ob_step == OB_TZ ? "Applied to the clock right away." : NULL;
		if (note)
			nv_text_center(y0 + ((n + cols - 1) / cols) * (rh + gap) + dp(18),
				       2, NV_DIM, note);
		break;
	}
	case OB_NET: {
		int cy = dp(210), cw = W() - 2 * margin;
		panel(margin, cy, cw, dp(120), NV_PANEL, NV_BORDER);
		char l1[96], l2[128];
		snprintf(l1, sizeof(l1), "Wi-Fi: %s",
			 wifi_link && wifi_ssid[0] ? wifi_ssid : "not connected");
		if (wifi_link && wifi_ip[0])
			snprintf(l2, sizeof(l2), "IP address: %s", wifi_ip);
		else if (net_iface_up("rndis0") == 1 || net_iface_up("usb0") == 1)
			snprintf(l2, sizeof(l2), "USB network: connected");
		else
			snprintf(l2, sizeof(l2), "Connect now or later; updates need a network");
		nv_text(margin + dp(20), cy + dp(24), 3,
			wifi_link ? NV_ACCENT : NV_TEXT, l1);
		nv_text(margin + dp(20), cy + dp(70), 2, NV_DIM, l2);
		int bw = dp(190), bh = dp(52);
		ob_button((W() - bw) / 2, cy + dp(150), bw, bh, "Open Wi-Fi", 0);
		break;
	}
	case OB_UPD: {
		char rel[64], kl[96];
		nv_read_str("/proc/sys/kernel/osrelease", rel, sizeof(rel));
		snprintf(kl, sizeof(kl), "Kernel: %s", rel);
		const char *lines[] = {
			"NovaLinux 0.1 for violet (SM6150)", kl,
			"Updates are delivered as OS images written from a PC;",
			"no over-the-air update service is configured.",
			"",
			"Included open-source licenses: Alpine Linux, BlueZ,",
			"BlueALSA, wpa_supplicant, llama.cpp, QuickJS.",
			"By continuing you accept these licenses.",
		};
		int y = dp(200);
		for (int i = 0; i < 8; i++, y += dp(16)) {
			if (!lines[i][0])
				continue;
			nv_text(margin, y, 2, i == 0 ? NV_TEXT : NV_DIM, lines[i]);
		}
		int bw = dp(190), bh = dp(52);
		ob_button((W() - bw) / 2, y + dp(8), bw, bh, "Check now", 0);
		break;
	}
	case OB_IDENT: {
		int cy = dp(210), cw = W() - 2 * margin;
		panel(margin, cy, cw, dp(96), NV_PANEL2, NV_ACCENT);
		nv_text(margin + dp(20), cy + dp(16), 3, NV_TEXT, "Local account");
		nv_text(margin + dp(20), cy + dp(56), 2, NV_DIM, "No online account required");
		nv_text(margin, cy + dp(130), 2, NV_DIM, "Microsoft, Google and similar cloud");
		nv_text(margin, cy + dp(152), 2, NV_DIM, "accounts are not available on NovaLinux");
		nv_text(margin, cy + dp(174), 2, NV_DIM, "yet. You can add one in a later release.");
		break;
	}
	case OB_PIN: {
		nv_text_right(W() - margin, dp(32), 3, NV_ACCENT, "Skip");
		nv_text_center(dp(210), 3, ob_stage == 0 ? NV_TEXT : NV_DIM,
			       ob_stage == 0 ? "Choose a 4-digit PIN" : "Confirm your PIN");
		nv_text_center(dp(210) + dp(24), 2, NV_DIM,
			       "Used to unlock the screen. Skip to continue without one.");
		draw_pin_dots(dp(300), ob_len, 0);
		struct pinpad_geo g;
		pinpad_geo(&g);
		draw_pinpad(&g);
		break;
	}
	case OB_RESTORE: {
		int n = ob_backups();
		int cy = dp(210);
		panel(margin, cy, W() - 2 * margin, dp(96), NV_PANEL, NV_BORDER);
		if (n > 0) {
			char l[96];
			snprintf(l, sizeof(l), "%d backup found on this device", n);
			nv_text(margin + dp(20), cy + dp(18), 3, NV_ACCENT, l);
			nv_text(margin + dp(20), cy + dp(60), 2, NV_DIM,
				"Restoring apps and photos comes with a later release.");
		} else {
			nv_text(margin + dp(20), cy + dp(18), 3, NV_TEXT, "No backup found");
			nv_text(margin + dp(20), cy + dp(60), 2, NV_DIM,
				"Looked on this device and the microSD card.");
		}
		nv_text_center(cy + dp(150), 2, NV_DIM,
			       "You can restore a backup later from Settings.");
		break;
	}
	case OB_PRIVACY: {
		int y0 = dp(200), rh = dp(56), gap = dp(8);
		for (int i = 0; i < 4; i++) {
			int ry = y0 + i * (rh + gap);
			panel(margin, ry, W() - 2 * margin, rh,
			      ob_priv_on[i] ? NV_PANEL2 : NV_PANEL, NV_BORDER);
			nv_text(margin + dp(18), ry + (rh - 48) / 2, 3, NV_TEXT,
				ob_priv_txt[i]);
			int sw = dp(52), sh = dp(28);
			int sx = W() - margin - dp(18) - sw, sy = ry + (rh - sh) / 2;
			rrect(sx, sy, sw, sh, sh / 2,
			      ob_priv_on[i] ? NV_ACCENT : NV_PANEL2);
			int kx = ob_priv_on[i] ? sx + sw - sh / 2 : sx + sh / 2;
			disc(kx, sy + sh / 2, sh / 2 - dp(3), NV_TEXT);
		}
		nv_text(margin, y0 + 4 * (rh + gap) + dp(14), 2, NV_DIM,
			"You can change all of these later in Settings.");
		break;
	}
	case OB_DONE: {
		nv_text_center(H() * 30 / 100, 6, NV_ACCENT, "You're all set");
		nv_text_center(H() * 30 / 100 + 6 * 16 + dp(12), 3, NV_TEXT,
			       "NovaLinux is ready");
		nv_text_center(H() * 30 / 100 + 6 * 16 + dp(52), 2, NV_DIM,
			       "Language, region, keyboard and time zone were saved.");
		int w = dp(300), h = dp(60), cx = (W() - w) / 2, cy = H() - dp(160);
		ob_button(cx, cy, w, h, "Start using NovaLinux", 1);
		break;
	}
	}

	if (ob_step != OB_PIN && ob_step != OB_DONE) {
		int bx, by, bw, bh;
		ob_btn_geo(&bx, &by, &bw, &bh);
		ob_button(margin, by, dp(110), bh, "Back", 0);
		ob_button(bx, by, bw, bh,
			  ob_step == OB_PRIVACY ? "Finish" : "Next", 1);
	}
	home_indicator();
}

static void oobe_tap(int x, int y)
{
	if (ob_step == OB_WELCOME) {
		int w = dp(220), h = dp(60), cx = (W() - w) / 2, cy = H() * 62 / 100;
		if (x >= cx && x < cx + w && y >= cy && y < cy + h) {
			ob_step = OB_LANG;
			need_redraw = 1;
		}
		return;
	}
	if (ob_step == OB_PIN) {
		if (x >= W() - margin - dp(90) && y >= dp(24) && y < dp(24) + dp(56)) {
			remove(STATE_DIR "/pin_sha256");
			pin_stored[0] = 0;
			ob_len = ob_stage = 0;
			ob_advance();
			return;
		}
		struct pinpad_geo g;
		pinpad_geo(&g);
		int d = pinpad_hit(&g, x, y);
		if (d == -1) {
			if (ob_len > 0)
				ob_len--;
			need_redraw = 1;
			return;
		}
		if (d < 0)
			return;
		if (ob_len < 4)
			ob_pin[ob_len++] = (char)('0' + d);
		if (ob_len == 4) {
			ob_pin[4] = 0;
			if (ob_stage == 0) {
				memcpy(ob_first, ob_pin, 5);
				ob_len = 0;
				ob_stage = 1;
			} else if (!strcmp(ob_pin, ob_first)) {
				char hex[65];
				sha256_hex(ob_pin, hex);
				ob_save("pin_sha256", hex);
				snprintf(pin_stored, sizeof(pin_stored), "%s", hex);
				ob_len = ob_stage = 0;
				ob_advance();
				return;
			} else {
				ob_len = 0;
				ob_stage = 0;
				ob_first[0] = 0;
				toast("PINs do not match - try again");
			}
		}
		need_redraw = 1;
		return;
	}
	if (ob_step == OB_DONE) {
		int w = dp(300), h = dp(60), cx = (W() - w) / 2, cy = H() - dp(160);
		if (x >= cx && x < cx + w && y >= cy && y < cy + h) {
			oobe_active = 0;
			space = 0;
			screen = SCR_HOME;
			need_redraw = 1;
		}
		return;
	}

	int n = ob_step == OB_LANG ? 4 :
		ob_step == OB_REGION ? 6 :
		ob_step == OB_LAYOUT ? 3 :
		ob_step == OB_TZ ? tz_count() : 0;
	if (n > 0) {
		int cols, rh, gap, y0, colw;
		ob_list_geo(n, &cols, &rh, &gap, &y0, &colw);
		for (int i = 0; i < n; i++) {
			int c = i % cols, r = i / cols;
			int rx = margin + c * (colw + dp(12));
			int ry = y0 + r * (rh + gap);
			if (x < rx || x >= rx + colw || y < ry || y >= ry + rh)
				continue;
			if (ob_step == OB_LANG) ob_lang = i;
			else if (ob_step == OB_REGION) ob_region = i;
			else if (ob_step == OB_LAYOUT) ob_layout = i;
			else ob_tzi = i;
			need_redraw = 1;
			return;
		}
	}
	if (ob_step == OB_NET) {
		int cy = dp(210), bw = dp(190), bh = dp(52);
		if (x >= (W() - bw) / 2 && x < (W() + bw) / 2 &&
		    y >= cy + dp(150) && y < cy + dp(150) + bh) {
			wifi_open();
			return;
		}
	}
	if (ob_step == OB_PRIVACY) {
		int y0 = dp(200), rh = dp(56), gap = dp(8);
		for (int i = 0; i < 4; i++) {
			int ry = y0 + i * (rh + gap);
			if (x >= margin && x < W() - margin &&
			    y >= ry && y < ry + rh) {
				ob_priv_on[i] = !ob_priv_on[i];
				need_redraw = 1;
				return;
			}
		}
	}
	int bx, by, bw, bh;
	ob_btn_geo(&bx, &by, &bw, &bh);
	if (y >= by && y < by + bh) {
		if (x >= margin && x < margin + dp(110)) {
			if (ob_step > OB_WELCOME)
				ob_step--;
			need_redraw = 1;
			return;
		}
		if (x >= bx && x < bx + bw) {
			ob_advance();
			return;
		}
	}
}

static void oobe_begin(void)
{
	oobe_active = 1;
	ob_step = OB_WELCOME;
	ob_lang = ob_region = ob_layout = 0;
	ob_tzi = tz_current();
	memset(ob_priv_on, 0, sizeof(ob_priv_on));
	ob_priv_on[0] = 1;
	ob_len = ob_stage = 0;
	ob_pin[0] = ob_first[0] = 0;
	if (kb_open)
		kb_close();
	screen = SCR_OOBE;
	need_redraw = 1;
}

static void draw_current(int tick)
{
	if (screen != SCR_LOCK && bar_reveal)
		bar_reveal = 0;
	switch (screen) {
	case SCR_HOME: draw_home(); break;
	case SCR_BUSY: draw_busy(tick); break;
	case SCR_CONFIRM: draw_confirm(); break;
	case SCR_RESULT: draw_result(); break;
	case SCR_LOCK: draw_lock(); break;
	case SCR_QUICK: draw_quick(); break;
	case SCR_RECENTS: draw_recents(); break;
	case SCR_FILES: draw_files(); break;
	case SCR_GALLERY: draw_gallery(); break;
	case SCR_PHOTO: draw_photo(); break;
	case SCR_DRIVES: draw_drives(); break;
	case SCR_ASSIST: draw_assist(); break;
	case SCR_VIEW: draw_view(); break;
	case SCR_SETTING: draw_setting(); break;
	case SCR_SETTINGS: draw_settings(); break;
	case SCR_BROWSER: draw_browser(); break;
	case SCR_MUSIC: draw_music(); break;
	case SCR_PLAYER: draw_player(); break;
	case SCR_PROMPT: draw_prompt(); break;
	case SCR_APPINFO: draw_appinfo(); break;
	case SCR_WIFI: draw_wifi(); break;
	case SCR_OOBE: draw_oobe(); break;
	}
	/* Screens that do not draw the keyboard themselves (Home and Wi-Fi do).
	 * Overlays are drawn into the same buffer as the screen, and the single
	 * present below flips that whole buffer: presenting a screen and then
	 * drawing overlays into the other buffer would show them on top of one
	 * frame-old content under DRM double buffering. */
	if (kb_open && screen != SCR_HOME && screen != SCR_WIFI)
		draw_keyboard();
	if (usb_sheet)
		draw_usb_sheet();
	draw_shot_chip();
	nv_present();
	debug_frame();
	if (gallery_more && screen != SCR_GALLERY)
		gallery_more = 0;
	need_redraw = 0;
	if (gallery_more)
		need_redraw = 1;   /* more thumbnails to decode next frame */
}

/* ---------- input ---------- */
static void do_power(int action) /* 0 reboot, 1 poweroff */
{
	sync();
	reboot(action == 0 ? RB_AUTOBOOT : RB_POWER_OFF);
	sleep(2);
}

static void activate_confirm(int i)
{
	if (i == 0) do_power(0);
	else if (i == 1) do_power(1);
	else {
		screen = SCR_HOME;
		need_redraw = 1;
	}
}

static void handle_tap(int x, int y)
{
	tap_x = x;
	tap_y = y;
	int cx, cy, cw, ch;
	if (shot_chip_rect(&cx, &cy, &cw, &ch) &&
	    x >= cx - 2 && x < cx + cw + 2 && y >= cy - 2 && y < cy + ch + 2) {
		shot_thumb_open();
		return;
	}
	if (usb_sheet) {
		usb_sheet_tap(x, y);
		return;
	}
	switch (screen) {
	case SCR_OOBE:
		oobe_tap(x, y);
		return;
	case SCR_LOCK:
		if (pin_stored[0] && !bedtime) {
			struct pinpad_geo g;
			pinpad_geo(&g);
			int d = pinpad_hit(&g, x, y);
			if (d == -1) {
				if (lock_len > 0) lock_len--;
				need_redraw = 1;
				return;
			}
			if (d < 0)
				return;
			if (lock_len < 4)
				lock_pin[lock_len++] = (char)('0' + d);
			lock_bad = 0;
			if (lock_len == 4) {
				char buf[8], hex[65];
				snprintf(buf, sizeof(buf), "%c%c%c%c",
					 lock_pin[0], lock_pin[1], lock_pin[2], lock_pin[3]);
				sha256_hex(buf, hex);
				lock_len = 0;
				if (!strcmp(hex, pin_stored)) {
					lock_bad = 0;
					screen = oobe_active ? SCR_OOBE : SCR_HOME;
				} else {
					lock_bad = time(NULL) + 2;
				}
			}
			need_redraw = 1;
			return;
		}
		screen = SCR_HOME;
		need_redraw = 1;
		return;
	case SCR_QUICK: {
		struct quick_geo g;
		quick_geo(&g);
		/* status bar closes the panel */
		if (y < sb_h) {
			screen = SCR_HOME;
			need_redraw = 1;
			return;
		}
		/* connectivity tiles: airplane / Wi-Fi / Bluetooth / DND */
		for (int i = 0; i < 4; i++) {
			int cx, cy;
			cluster_center(&g, i, &cx, &cy);
			if (x < cx - g.ccd / 2 || x >= cx + g.ccd / 2 ||
			    y < cy - g.ccd / 2 || y >= cy + g.ccd / 2)
				continue;
			switch (i) {
			case 0: /* airplane */
				state_set(AIR_FILE, !st_air);
				toast(st_air ? "Radio mode: connected" : "Airplane mode on");
				break;
			case 1: /* wi-fi: open the network chooser */
				if (!wifi_avail)
					toast("Wi-Fi hardware not available");
				else
					wifi_open();
				break;
			case 2: /* bluetooth */
				toast(bt_avail ? "Bluetooth ready; pair via bluetoothctl"
					       : "No Bluetooth radio yet");
				break;
			case 3: /* do not disturb */
				state_set(DND_FILE, !st_dnd);
				break;
			}
			refresh_toggles();
			need_redraw = 1;
			return;
		}
		/* brightness pill */
		if (x >= g.bpx && x < g.bpx + g.bpw && y >= g.bpy && y < g.bpy + g.bph) {
			brightness_from_y(y, 1);
			return;
		}
		/* volume pill */
		if (x >= g.volx && x < g.volx + g.bpw && y >= g.bpy && y < g.bpy + g.bph) {
			volume_from_y(y, 1);
			return;
		}
		/* media controls */
		struct media_geo mg;
		media_geo(g.mx, g.media_y, g.mw, g.media_h, &mg);
		if (y >= mg.ctrl_y && y < mg.ctrl_y + dp(16)) {
			for (int i = 0; i < 3; i++) {
				int bx = mg.ctrl_x + i * dp(20);
				if (x >= bx && x < bx + dp(16)) {
					media_cmd(i == 0 ? "prev" : i == 1 ? "toggle" : "next");
					return;
				}
			}
		}
		if (md.dur > 0 && y >= mg.bar_y - dp(6) && y < mg.bar_y + dp(10) &&
		    x >= mg.art_x && x < mg.art_x + mg.bar_w) {
			char sc[32];
			snprintf(sc, sizeof(sc), "seek %d",
				 md.dur * (x - mg.art_x) * 1000 / mg.bar_w);
			media_cmd(sc);
			return;
		}
		/* Fluent toggle tiles */
		for (int i = 0; i < 8; i++) {
			int cx, cy;
			toggle_center(&g, i, &cx, &cy);
			if (x < cx - g.cd / 2 || x >= cx + g.cd / 2 ||
			    y < cy - g.cd / 2 || y >= cy + g.cd / 2)
				continue;
			haptic(14);
			switch (i) {
			case 0: /* torch */
				torch_set(!st_torch);
				refresh_toggles();
				break;
			case 1: /* light / dark theme */
				nv_theme_set_dark(!nv_theme_is_dark());
				break;
			case 2: /* lock screen */
				screen = SCR_LOCK;
				break;
			case 3: /* power menu */
				confirm_focus = 2;
				screen = SCR_CONFIRM;
				break;
			case 4: /* files */
				files_open();
				break;
			case 5: /* recent apps */
				screen = SCR_RECENTS;
				break;
			case 6: /* settings */
				screen = SCR_SETTINGS;
				break;
			case 7: { /* rotate: 0 -> 90 -> 180 -> 270 */
				int nr = (nv_rotation() + 90) % 360;
				nv_set_rotation(nr);
				layout_init();
				setting_off = 0;
				char msg[32];
				snprintf(msg, sizeof(msg), "Rotation %d", nr);
				toast(msg);
				break;
			}
			}
			need_redraw = 1;
			return;
		}
		/* empty space dismisses the panel, like iOS */
		screen = SCR_HOME;
		need_redraw = 1;
		return;
	}
	case SCR_HOME: {
		struct home_geo g;
		home_geo(&g);
		if (y < sb_h) {
			kb_close();
			refresh_toggles();
			screen = SCR_QUICK;
			need_redraw = 1;
			return;
		}
		/* the keyboard owns the bottom of the screen while open */
		if (kb_open) {
			struct kb_geo kg;
			kb_geo(&kg);
			if (y >= kg.y) {
				kb_tap(x, y);
				return;
			}
		}
		/* dock shortcuts (every space) */
		int dslot = home_hit_dock(x, y);
		if (dslot >= 0) {
			dock_activate(dslot);
			return;
		}
		/* space dots: tap left/right half to move */
		if (!kb_open && y >= g.dots_y - dp(8) && y < g.dots_y + dp(14)) {
			if (x < W() / 2 && space > 0) { space--; need_redraw = 1; }
			else if (x >= W() / 2 && space < 1) { space++; need_redraw = 1; }
			return;
		}
		if (space == 0) {
			/* search bar: open the apps space with the keyboard */
			if (y >= g.search_y && y < g.search_y + g.search_h &&
			    x >= margin && x < W() - margin) {
				space = 1;
				apps_off = 0;
				kb_mode = 0;
				kb_open = 1;
				kb_text[0] = 0;
				kb_len = 0;
				need_redraw = 1;
				return;
			}
			/* now playing controls */
			struct media_geo mg;
			media_geo(g.feat_x, g.feat_y, g.feat_w, g.feat_h, &mg);
			if (y >= mg.ctrl_y && y < mg.ctrl_y + dp(16)) {
				for (int i = 0; i < 3; i++) {
					int bx = mg.ctrl_x + i * dp(20);
					if (x >= bx && x < bx + dp(16)) {
						media_cmd(i == 0 ? "prev" : i == 1 ? "toggle" : "next");
						return;
					}
				}
			}
			if (md.dur > 0 && y >= mg.bar_y - dp(6) && y < mg.bar_y + dp(10) &&
			    x >= mg.art_x && x < mg.art_x + mg.bar_w) {
				char sc[32];
				snprintf(sc, sizeof(sc), "seek %d",
					 md.dur * (x - mg.art_x) * 1000 / mg.bar_w);
				media_cmd(sc);
				return;
			}
			/* the artwork opens the media player */
			if (x >= mg.art_x && x < mg.art_x + mg.art && y >= mg.art_y &&
			    y < mg.art_y + mg.art) {
				screen = SCR_PLAYER;
				need_redraw = 1;
				return;
			}
			return;
		}
		if (space == 1) {
			int i = apps_hit(&g, x, y);
			if (i >= 0) {
				struct dock_item it;
				space_vis_item(i, &it);
				if (it.kind == 1)
					builtin_action(dock_builtin[it.bi].id);
				else
					launch_app(it.app);
			}
			return;
		}
		break;
	}
	case SCR_SETTINGS: {
		for (int i = 0; i < set_count(); i++) {
			int sx, sy, sw, sh;
			settings_geo(i, &sx, &sy, &sw, &sh);
			if (x >= sx && x < sx + sw && y >= sy && y < sy + sh) {
				set_item = i;
				setting_off = 0;
				if (!strcmp(settings_items[i].id, "wifi")) {
					wifi_open();
					return;
				}
				if (!strcmp(settings_items[i].id, "shell")) {
					nv_ui_release();
					execl("/usr/bin/nova-shell",
					      "/usr/bin/nova-shell", (char *)NULL);
					nv_ui_init();
					screen = SCR_SETTINGS;
					need_redraw = 1;
					return;
				}
				screen = SCR_SETTING;
				need_redraw = 1;
				return;
			}
		}
		break;
	}
	case SCR_CONFIRM: {
		struct confirm_geo g;
		confirm_geo(&g);
		for (int i = 0; i < 3; i++) {
			int rx = g.x + dp(8), rw = g.w - dp(16);
			int ry = g.y + g.row_y0 + i * (g.row_h + g.row_gap);
			if (x >= rx && x < rx + rw && y >= ry && y < ry + g.row_h) {
				confirm_focus = i;
				activate_confirm(i);
				return;
			}
		}
		break;
	}
	case SCR_RESULT: {
		struct result_geo g;
		result_geo(&g);
		if (x >= g.btn_x && x < g.btn_x + g.btn_w &&
		    y >= g.btn_y && y < g.btn_y + g.btn_h) {
			scan_apps();
			screen = SCR_HOME;
			need_redraw = 1;
		}
		break;
	}
	case SCR_RECENTS: {
		struct recents_geo g;
		recents_geo(&g);
		int drawn = 0;
		for (int i = 0; i < nrecent && drawn < g.maxrows * 2; i++) {
			int ai = app_index(recent_ids[i]);
			if (ai < 0)
				continue;
			int cx = col_x((drawn % 2) * 2);
			int cy = g.y0 + (drawn / 2) * (g.ch + g.gap);
			if (x >= cx && x < cx + g.cw && y >= cy && y < cy + g.ch) {
				launch_app(ai);
				return;
			}
			drawn++;
		}
		break;
	}
	case SCR_FILES: {
		struct files_geo g;
		files_geo(&g);
		int bw = (W() - 2 * margin - 4 * gutter) / 5;
		if (y >= g.btn_y && y < g.btn_y + g.btn_h) {
			if (x >= margin && x < margin + bw) {
				files_join("..");
			} else if (x >= margin + bw + gutter && x < margin + 2 * bw + gutter) {
				snprintf(files_path, sizeof(files_path), "/");
			} else if (x >= margin + 2 * (bw + gutter) &&
				   x < margin + 3 * bw + 2 * gutter) {
				snprintf(files_path, sizeof(files_path), "/opt/apps");
			} else if (x >= margin + 3 * (bw + gutter) &&
				   x < margin + 4 * bw + 3 * gutter) {
				sd_open();
				return;
			} else if (x >= margin + 4 * (bw + gutter) && x < W() - margin) {
				scan_drives();
				screen = SCR_DRIVES;
				need_redraw = 1;
				return;
			} else {
				break;
			}
			files_off = 0;
			scan_files();
			need_redraw = 1;
			return;
		}
		for (int i = files_off, shown = 0; i < nfents && shown < g.maxrows;
		     i++, shown++) {
			int ry = g.y0 + shown * (g.rh + g.rgap);
			if (y < ry || y >= ry + g.rh || x < margin || x >= W() - margin)
				continue;
			if (fents[i].dir) {
				files_join(fents[i].name);
				files_off = 0;
				scan_files();
				need_redraw = 1;
			} else if (qeaf_file(fents[i].name)) {
				char p[320];
				snprintf(p, sizeof(p), "%s%s%s", files_path,
					 strcmp(files_path, "/") ? "/" : "", fents[i].name);
				sheet_open_pkg(p, fents[i].name);
			} else {
				open_view(i);
			}
			return;
		}
		break;
	}
	case SCR_DRIVES: {
		int y0 = body_y() + dp(16), rh = dp(52), gap = dp(6);
		int maxrows = (nav_y() - dp(16) - y0) / (rh + gap);
		if (maxrows < 1) maxrows = 1;
		int idx = drives_off + (y - y0) / (rh + gap);
		if (y >= y0 && y < y0 + maxrows * (rh + gap) && idx >= 0 && idx < ndrives) {
			struct drive *d = &drives[idx];
			if (d->mnt[0]) {
				/* mounted: browse it */
				snprintf(files_path, sizeof(files_path), "%s", d->mnt);
				files_off = 0;
				scan_files();
				screen = SCR_FILES;
				need_redraw = 1;
				return;
			}
			/* not mounted: read-only mount under /mnt */
			char mp[80], cmd[220];
			snprintf(mp, sizeof(mp), "/mnt/%s", d->name);
			mkdir("/mnt", 0755);
			mkdir(mp, 0755);
			snprintf(cmd, sizeof(cmd), "mount -o ro '%s' '%s' 2>/dev/null",
				 d->dev, mp);
			if (system(cmd) == 0) {
				snprintf(files_path, sizeof(files_path), "%s", mp);
				files_off = 0;
				scan_files();
				screen = SCR_FILES;
			} else {
				toast("Cannot mount (busy or no filesystem)");
			}
			scan_drives();
			need_redraw = 1;
			return;
		}
		int bh = nav_h - dp(12), by = nav_y() + dp(6);
		if (y >= by && y < by + bh) {
			screen = SCR_FILES;
			need_redraw = 1;
		}
		break;
	}
	case SCR_ASSIST: {
		struct assist_geo g;
		assist_geo(&g);
		if (kb_open) {
			struct kb_geo kg;
			kb_geo(&kg);
			if (y >= kg.y) {
				kb_tap(x, y);
				return;
			}
		}
		if (ai_action_kind && y >= g.action_y && y < g.action_y + g.action_h) {
			int bw = dp(44);
			int runx = W() - margin - 2 * bw - dp(12);
			int skipx = W() - margin - bw - dp(4);
			if (x >= runx && x < runx + bw) {
				ai_run_action();
				return;
			}
			if (x >= skipx && x < skipx + bw) {
				ai_action_kind = 0;
				need_redraw = 1;
				return;
			}
		}
		if (y >= g.input_y && y < g.input_y + g.input_h &&
		    x >= margin && x < W() - margin) {
			if (x >= W() - margin - dp(70)) {
				snprintf(ai_input, sizeof(ai_input), "%s",
					 kb_open && kb_mode == 4 ? kb_text : ai_input);
				ai_send();
				return;
			}
			snprintf(kb_text, sizeof(kb_text), "%s", ai_input);
			kb_len = (int)strlen(kb_text);
			kb_mode = 4;
			kb_open = 1;
			need_redraw = 1;
			return;
		}
		break;
	}
	case SCR_VIEW: {
		struct files_geo g;
		files_geo(&g);
		if (y >= g.btn_y && y < g.btn_y + g.btn_h && x >= margin && x < W() - margin) {
			screen = SCR_FILES;
			need_redraw = 1;
		}
		break;
	}
	case SCR_SETTING: {
		if (back_hit(x, y)) {
			screen = SCR_SETTINGS;
			need_redraw = 1;
			break;
		}
		int bh = nav_h - dp(12), by = nav_y() + dp(6);
		if (!strcmp(settings_items[set_item].id, "hotspot") &&
		    y >= by && y < by + bh) {
			usb_sheet_open();
			return;
		}
		if (!strcmp(settings_items[set_item].id, "sleep") &&
		    y >= by && y < by + bh) {
			int bw = (W() - 2 * margin - 3 * gutter) / 4;
			if (x >= margin && x < margin + bw) {
				static const int cyc[] = { 30, 60, 120, 300, 0 };
				int next = 30;
				for (int i = 0; i < 5; i++)
					if (cyc[i] == screen_timeout) {
						next = cyc[(i + 1) % 5];
						break;
					}
				screen_timeout = next;
				state_set(STATE_DIR "/screentimeout", next);
			} else if (x >= margin + bw + gutter && x < margin + 2 * bw + gutter) {
				bedtime_set(!bedtime);
			} else if (x >= margin + 2 * (bw + gutter) && x < margin + 3 * (bw + gutter)) {
				deep_sleep = !deep_sleep;
				state_set(STATE_DIR "/deepsleep", deep_sleep);
			} else if (x >= margin + 3 * (bw + gutter) && x < W() - margin) {
				haptics = !haptics;
				state_set(STATE_DIR "/haptics", haptics);
				if (haptics)
					haptic(30);
			}
			need_redraw = 1;
		}
		if (!strcmp(settings_items[set_item].id, "perf") &&
		    y >= by && y < by + bh) {
			int bw = (W() - 2 * margin - 2 * gutter) / 3;
			if (x >= margin && x < margin + bw) {
				cpu_mode = 2;
				cpu_mode_set("powersave");
			} else if (x >= margin + bw + gutter &&
				   x < margin + 2 * bw + gutter) {
				cpu_mode = 0;
				cpu_mode_set("schedutil");
			} else if (x >= margin + 2 * (bw + gutter) && x < W() - margin) {
				cpu_mode = 1;
				cpu_mode_set("performance");
			}
			state_set(STATE_DIR "/cpumode", cpu_mode);
			haptic(14);
			need_redraw = 1;
		}
		if (!strcmp(settings_items[set_item].id, "datetime") &&
		    y >= by && y < by + bh) {
			int bw = (W() - 2 * margin - gutter) / 2;
			if (x >= margin && x < margin + bw) {
				tz_set((tz_current() + 1) % tz_count());
			} else if (x >= margin + bw + gutter && x < W() - margin) {
				time_t t = time(NULL);
				struct tm gt;
				gmtime_r(&t, &gt);
				snprintf(kb_text, sizeof(kb_text),
					 "%04d-%02d-%02d %02d:%02d:%02d",
					 gt.tm_year + 1900, gt.tm_mon + 1, gt.tm_mday,
					 gt.tm_hour, gt.tm_min, gt.tm_sec);
				kb_len = (int)strlen(kb_text);
				kb_mode = 3;
				kb_open = 1;
			}
			need_redraw = 1;
		}
		break;
	}
	case SCR_WIFI: {
		if (kb_open) {
			struct kb_geo kg;
			kb_geo(&kg);
			if (y >= kg.y)
				kb_tap(x, y);
			return;
		}
		if (back_hit(x, y)) {
			screen = oobe_active ? SCR_OOBE : SCR_HOME;
			need_redraw = 1;
			return;
		}
		struct wifi_geo g;
		wifi_geo(&g);
		int bh = nav_h - dp(12), by = nav_y() + (nav_h - bh) / 2;
		if (y >= by && y < by + bh) {
			if (x >= margin && x < W() - margin)
				wifi_scan();
			return;
		}
		for (int i = wifi_off, shown = 0; i < nwnets && shown < g.maxrows;
		     i++, shown++) {
			int ry = g.y0 + shown * (g.rh + g.rgap);
			if (x < margin || x >= W() - margin || y < ry || y >= ry + g.rh)
				continue;
			struct wnet *n = &wnets[i];
			wnet_sel = i;
			if (wnet_open(n) || n->saved) {
				wifi_connect(i, NULL);
			} else if (strstr(n->flags, "WEP") &&
				   !strstr(n->flags, "WPA") && !strstr(n->flags, "RSN")) {
				toast("WEP networks are not supported");
			} else {
				kb_mode = 1;
				kb_open = 1;
				kb_text[0] = 0;
				kb_len = 0;
				kb_shift = 0;
				kb_page = 0;
				need_redraw = 1;
			}
			return;
		}
		break;
	}
	case SCR_PROMPT: {
		int gx, gy, gw, gh, grh, ggap, gry0;
		sheet_geo(&gx, &gy, &gw, &gh, &grh, &ggap, &gry0);
		for (int i = 0; i < sheet_rows(); i++) {
			int rx = gx + dp(8), rw = gw - dp(16);
			int ry = gy + gry0 + i * (grh + ggap);
			if (x < rx || x >= rx + rw || y < ry || y >= ry + grh)
				continue;
			if (sheet_kind == 1) {
				if (i == 0)
					sheet_install();
				else if (i == 1)
					sheet_run();
				else {
					screen = SCR_FILES;
					need_redraw = 1;
				}
			} else if (sheet_kind == 2) {
				if (i == 0)
					sheet_run();
				else {
					screen = SCR_FILES;
					need_redraw = 1;
				}
			} else if (sheet_kind == 3) {
				if (i == 0) {
					info_app = sheet_app;
					screen = SCR_APPINFO;
				} else if (i == 1) {
					dock_toggle(apps[sheet_app].id);
				} else if (i == 2) {
					sheet_kind = 4;
				} else if (i == 3) {
					sheet_kind = 5;   /* nested shortcuts submenu */
				} else {
					screen = SCR_HOME;
				}
				need_redraw = 1;
			} else if (sheet_kind == 5) {
				if (i == 0) {
					launch_app(sheet_app);
				} else if (i == 1) {
					recent_remove(apps[sheet_app].id);
					toast("Removed from recents");
					need_redraw = 1;
				} else {
					sheet_kind = 3;
					need_redraw = 1;
				}
			} else {
				if (i == 0)
					sheet_uninstall();
				else {
					screen = SCR_HOME;
					need_redraw = 1;
				}
			}
			return;
		}
		break;
	}
	case SCR_APPINFO: {
		if (back_hit(x, y)) {
			screen = SCR_HOME;
			space = 1;
			need_redraw = 1;
		}
		break;
	}
	case SCR_BROWSER: {
		if (kb_open) {
			struct kb_geo kg;
			kb_geo(&kg);
			if (y >= kg.y) {
				kb_tap(x, y);
				return;
			}
		}
		if (back_hit(x, y)) {
			screen = SCR_HOME;
			need_redraw = 1;
			return;
		}
		struct browser_geo g;
		browser_geo(&g);
		if (y >= g.url_y && y < g.url_y + g.url_h &&
		    x >= margin && x < W() - margin) {
			snprintf(kb_text, sizeof(kb_text), "%s", url_text);
			kb_len = (int)strlen(kb_text);
			kb_mode = 2;
			kb_open = 1;
			need_redraw = 1;
			return;
		}
		int bh = nav_h - dp(12), by = nav_y() + dp(6);
		if (y >= by && y < by + bh) {
			int bw = (W() - 2 * margin - gutter) / 2;
			if (x >= margin && x < margin + bw) {
				browser_go();
			} else if (x >= margin + bw + gutter && x < W() - margin) {
				snprintf(url_text, sizeof(url_text), "about:nova");
				browser_about();
				need_redraw = 1;
			}
		}
		break;
	}
	case SCR_MUSIC: {
		struct music_geo g;
		music_geo(&g);
		if (y >= g.mini_y && y < g.mini_y + g.mini_h &&
		    x >= margin && x < W() - margin) {
			screen = SCR_PLAYER;
			need_redraw = 1;
			return;
		}
		if (y >= g.rec_y && y < g.rec_y + 3 * g.rec_row &&
		    x >= margin && x < W() - margin) {
			int idx = (y - g.rec_y) / g.rec_row;
			if (idx >= 0 && idx < ntracks) {
				music_select(idx);
				screen = SCR_PLAYER;
				need_redraw = 1;
				return;
			}
		}
		if (y >= g.mix_y && y < g.mix_y + g.mix_h + dp(48) &&
		    x >= margin && x < W() - margin) {
			int idx = (x - margin) / (g.mix_w + g.mix_gap);
			if (idx >= 0 && idx < ntracks) {
				music_select(idx);
				screen = SCR_PLAYER;
				need_redraw = 1;
				return;
			}
		}
		if (y >= g.nav_y) {
			int slot = x * 3 / W();
			if (slot == 1) toast("Search not available offline");
			else if (slot == 2) toast("Library view");
			need_redraw = 1;
		}
		break;
	}
	case SCR_GALLERY: {
		if (back_hit(x, y)) {
			screen = SCR_HOME;
			need_redraw = 1;
			break;
		}
		gallery_geo();
		gallery_clamp();
		if (x >= gal_geo.x0 && y >= gal_geo.y0) {
			int col = (x - gal_geo.x0) / (gal_geo.cw + gal_geo.gap);
			int row = (y - gal_geo.y0) / (gal_geo.th + gal_geo.gap);
			if (col >= 0 && col < gal_geo.cols &&
			    row >= 0 && row < gal_geo.rows_vis) {
				int i = (gallery_off + row) * gal_geo.cols + col;
				if (i < nphotos) {
					photo_sel = i;
					photo_unload();
					screen = SCR_PHOTO;
					need_redraw = 1;
				}
			}
		}
		break;
	}
	case SCR_PHOTO: {
		if (back_hit(x, y)) {
			photo_unload();
			screen = SCR_GALLERY;
			need_redraw = 1;
		}
		break;
	}
	case SCR_PLAYER: {
		if (back_hit(x, y)) {
			screen = SCR_MUSIC;
			need_redraw = 1;
			return;
		}
		struct player_geo g;
		player_geo(&g);
		int dy = y - g.ctrl_y;
		int pdur = track_sel >= 0 && track_sel < ntracks ? tracks[track_sel].dur : 0;
		if (pdur > 0 && y >= g.bar_y - dp(10) && y < g.bar_y + dp(12) &&
		    x >= margin && x < W() - margin) {
			music_seek(pdur * (x - margin) * 1000 / (W() - 2 * margin));
			need_redraw = 1;
			return;
		}
		if (dy * dy <= dp(30) * dp(30) &&
		    (x - g.ctrl_cx) * (x - g.ctrl_cx) <= dp(30) * dp(30)) {
			music_pause_toggle();
			need_redraw = 1;
			return;
		}
		int dl = x - (g.ctrl_cx - dp(66));
		if (dl * dl + dy * dy <= dp(26) * dp(26)) {
			music_prev();
			need_redraw = 1;
			return;
		}
		int dr = x - (g.ctrl_cx + dp(92));
		if (dr * dr + dy * dy <= dp(26) * dp(26)) {
			music_next();
			need_redraw = 1;
			return;
		}
		if (y >= g.vol_y - dp(16) && y <= g.vol_y + dp(16) &&
		    x >= g.vol_x - dp(24) && x <= g.vol_x + g.vol_w + dp(8)) {
			int v = (x - g.vol_x) * 100 / g.vol_w;
			volume_set_ex(v < 0 ? 0 : v > 100 ? 100 : v, 1);
			need_redraw = 1;
			return;
		}
		break;
	}
	default:
		break;
	}
}

static void handle_back(void)
{
	if (screen == SCR_BUSY)
		return;
	if (kb_open) {
		kb_close();
		need_redraw = 1;
		return;
	}
	if (screen == SCR_DRIVES) {
		screen = SCR_FILES;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_PROMPT) {
		screen = sheet_kind >= 3 ? SCR_HOME : SCR_FILES;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_APPINFO) {
		screen = SCR_HOME;
		space = 1;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_SETTING) {
		screen = SCR_SETTINGS;
		setting_off = 0;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_WIFI) {
		screen = SCR_HOME;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_VIEW) {
		screen = SCR_FILES;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_PLAYER) {
		screen = SCR_MUSIC;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_PHOTO) {
		photo_unload();
		screen = SCR_GALLERY;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_GALLERY) {
		screen = SCR_HOME;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_FILES) {
		if (strcmp(files_path, "/")) {
			files_join("..");
			files_off = 0;
			scan_files();
		} else {
			screen = SCR_HOME;
		}
		need_redraw = 1;
		return;
	}
	if (screen != SCR_HOME && screen != SCR_LOCK)
		screen = SCR_HOME;
	need_redraw = 1;
}

/* Nova-shell handoff: this process only hosts one built-in screen. Once the
 * user leaves it, save where to land and exit so the VQE shell takes over
 * again instead of showing the classic home screen. */
static void guest_exit(const char *dest)
{
	FILE *f = fopen(STATE_DIR "/after_app", "w");
	if (f) {
		fputs(dest, f);
		fclose(f);
	}
	sync();
	if (!getenv("NOVA_SHELL_JOB"))
		exit(0);

	/* Backgrounded by the shell: hand the display back and stop until the
	 * recents card resumes this process with SIGCONT. */
	nv_ui_release();
	raise(SIGSTOP);
	nv_ui_init();
	layout_init();
	nv_backlight(brightness);
	/* the launcher can have drifted to its own home before suspending;
	 * resume on the screen the shell originally opened */
	if (guest_mode && (screen == SCR_HOME || screen == SCR_LOCK))
		screen = guest_screen;
	need_redraw = 1;
}

static void handle_gesture(int kind)
{
	if (kind == NV_GESTURE_NONE)
		return;
	if (guest_mode) {
		if (kind == NV_GESTURE_HOME) {
			guest_exit("home");
			return;
		}
		if (kind == NV_GESTURE_RECENTS) {
			guest_exit("recents");
			return;
		}
	}
	if (usb_sheet) {
		usb_sheet = 0;
		usb_pending = 0;
		need_redraw = 1;
		return;
	}
	if (oobe_active) {
		if (kind == NV_GESTURE_BACK && screen == SCR_OOBE &&
		    ob_step > OB_WELCOME && ob_step != OB_PIN) {
			ob_step--;
			need_redraw = 1;
		}
		return;
	}
	if (screen == SCR_BUSY) {
		/* gestures stay inert while an install is running */
		if (kind != NV_GESTURE_BACK)
			return;
	}
	switch (kind) {
	case NV_GESTURE_BACK:
		handle_back();
		return;
	case NV_GESTURE_HOME:
		screen = SCR_HOME;
		need_redraw = 1;
		return;
	case NV_GESTURE_RECENTS:
		screen = SCR_RECENTS;
		need_redraw = 1;
		return;
	case NV_GESTURE_NOTIF:
		/* hidden status bar: first pull reveals it, the next opens the shade */
		if (screen == SCR_LOCK && time(NULL) >= bar_reveal) {
			bar_reveal = time(NULL) + 3;
			need_redraw = 1;
			return;
		}
		refresh_toggles();
		screen = SCR_QUICK;
		need_redraw = 1;
		return;
	default:
		break;
	}
	if (screen == SCR_HOME) {
		struct home_geo g;
		home_geo(&g);
		if (kind == NV_GESTURE_PAGE_NEXT && space < 1) {
			if (kb_open)
				kb_close();
			space++;
			need_redraw = 1;
		} else if (kind == NV_GESTURE_PAGE_PREV && space > 0) {
			if (kb_open)
				kb_close();
			space--;
			need_redraw = 1;
		} else if (space == 1 && kind == NV_GESTURE_SCROLL_UP) {
			apps_off += 3;
			apps_clamp(&g);
			need_redraw = 1;
		} else if (space == 1 && kind == NV_GESTURE_SCROLL_DOWN) {
			apps_off -= 3;
			apps_clamp(&g);
			need_redraw = 1;
		}
		return;
	}
	if (screen == SCR_GALLERY) {
		gallery_geo();
		if (kind == NV_GESTURE_PAGE_NEXT || kind == NV_GESTURE_SCROLL_UP) {
			gallery_off += kind == NV_GESTURE_PAGE_NEXT ? gal_geo.rows_vis : 1;
			gallery_clamp();
			need_redraw = 1;
		} else if (kind == NV_GESTURE_PAGE_PREV || kind == NV_GESTURE_SCROLL_DOWN) {
			gallery_off -= kind == NV_GESTURE_PAGE_PREV ? gal_geo.rows_vis : 1;
			gallery_clamp();
			need_redraw = 1;
		}
		return;
	}
	if (screen == SCR_PHOTO) {
		if (kind == NV_GESTURE_PAGE_NEXT && photo_sel + 1 < nphotos) {
			photo_sel++;
			photo_unload();
			need_redraw = 1;
		} else if (kind == NV_GESTURE_PAGE_PREV && photo_sel > 0) {
			photo_sel--;
			photo_unload();
			need_redraw = 1;
		}
		return;
	}
	if (screen == SCR_FILES) {
		struct files_geo g;
		files_geo(&g);
		int maxoff = nfents > g.maxrows ? nfents - g.maxrows : 0;
		int step = g.maxrows;
		if (kind == NV_GESTURE_SCROLL_UP || kind == NV_GESTURE_SCROLL_DOWN)
			step = 3;
		if (kind == NV_GESTURE_PAGE_NEXT || kind == NV_GESTURE_SCROLL_UP) {
			files_off += step;
			if (files_off > maxoff) files_off = maxoff;
			need_redraw = 1;
		} else if (kind == NV_GESTURE_PAGE_PREV || kind == NV_GESTURE_SCROLL_DOWN) {
			files_off -= step;
			if (files_off < 0) files_off = 0;
			need_redraw = 1;
		}
		return;
	}
	if (screen == SCR_VIEW) {
		if (kind == NV_GESTURE_PAGE_NEXT || kind == NV_GESTURE_SCROLL_UP) {
			view_off += kind == NV_GESTURE_SCROLL_UP ? 10 : 40;
			need_redraw = 1;
		} else if (kind == NV_GESTURE_PAGE_PREV || kind == NV_GESTURE_SCROLL_DOWN) {
			view_off -= kind == NV_GESTURE_SCROLL_DOWN ? 10 : 40;
			if (view_off < 0) view_off = 0;
			need_redraw = 1;
		}
		return;
	}
	if (screen == SCR_SETTING &&
	    (kind == NV_GESTURE_SCROLL_UP || kind == NV_GESTURE_SCROLL_DOWN)) {
		setting_off += kind == NV_GESTURE_SCROLL_UP ? dp(60) : -dp(60);
		if (setting_off < 0) setting_off = 0;
		if (setting_off > dp(400)) setting_off = dp(400);
		need_redraw = 1;
		return;
	}
	if (screen == SCR_WIFI && !kb_open &&
	    (kind == NV_GESTURE_SCROLL_UP || kind == NV_GESTURE_SCROLL_DOWN)) {
		struct wifi_geo g;
		wifi_geo(&g);
		int maxoff = nwnets > g.maxrows ? nwnets - g.maxrows : 0;
		wifi_off += kind == NV_GESTURE_SCROLL_UP ? 3 : -3;
		if (wifi_off > maxoff) wifi_off = maxoff;
		if (wifi_off < 0) wifi_off = 0;
		need_redraw = 1;
		return;
	}
	if (screen == SCR_BROWSER) {
		struct browser_geo g;
		browser_geo(&g);
		int lh = dp(12);
		int maxl = g.content_h / lh;
		int maxoff = page_n > maxl ? page_n - maxl : 0;
		int step = 0;
		if (kind == NV_GESTURE_SCROLL_UP) step = 5;
		else if (kind == NV_GESTURE_SCROLL_DOWN) step = -5;
		else if (kind == NV_GESTURE_PAGE_NEXT) step = maxl;
		else if (kind == NV_GESTURE_PAGE_PREV) step = -maxl;
		page_off += step;
		if (page_off > maxoff) page_off = maxoff;
		if (page_off < 0) page_off = 0;
		if (step) need_redraw = 1;
		return;
	}
	if (screen == SCR_DRIVES) {
		int y0 = body_y() + dp(16), rh = dp(52), gap = dp(6);
		int maxrows = (nav_y() - dp(16) - y0) / (rh + gap);
		if (maxrows < 1) maxrows = 1;
		int maxoff = ndrives > maxrows ? ndrives - maxrows : 0;
		int step = 0;
		if (kind == NV_GESTURE_SCROLL_UP) step = 3;
		else if (kind == NV_GESTURE_SCROLL_DOWN) step = -3;
		else if (kind == NV_GESTURE_PAGE_NEXT) step = maxrows;
		else if (kind == NV_GESTURE_PAGE_PREV) step = -maxrows;
		drives_off += step;
		if (drives_off > maxoff) drives_off = maxoff;
		if (drives_off < 0) drives_off = 0;
		if (step) need_redraw = 1;
		return;
	}
	if (screen == SCR_MUSIC) {
		int ly = body_y() + dp(8) + dp(112);
		int rh = dp(48);
		int maxrows = (nav_y() - ly) / rh;
		if (maxrows < 1) maxrows = 1;
		int maxoff = ntracks > maxrows ? ntracks - maxrows : 0;
		int step = 0;
		if (kind == NV_GESTURE_SCROLL_UP) step = 3;
		else if (kind == NV_GESTURE_SCROLL_DOWN) step = -3;
		else if (kind == NV_GESTURE_PAGE_NEXT) step = maxrows;
		else if (kind == NV_GESTURE_PAGE_PREV) step = -maxrows;
		music_off += step;
		if (music_off > maxoff) music_off = maxoff;
		if (music_off < 0) music_off = 0;
		if (step) need_redraw = 1;
		return;
	}
	if (screen == SCR_QUICK) {
		/* only the bottom gesture strip dismisses the panel */
		return;
	}
	/* every other screen: horizontal paging falls back to back */
	if (kind == NV_GESTURE_PAGE_NEXT || kind == NV_GESTURE_PAGE_PREV)
		handle_back();
}

/* Volume Down and Power pressed together take a screenshot; the power
 * action waits briefly so the second key can complete the chord. */
static int64_t power_wait_until;
static int64_t vol_down_ms;

static void power_toggle(void)
{
	if (screen == SCR_LOCK) {
		screen = SCR_HOME;
	} else if (screen == SCR_HOME) {
		screen = SCR_LOCK;
	} else if (screen == SCR_BUSY) {
		return;
	} else {
		screen = SCR_HOME;
	}
	need_redraw = 1;
}

static void handle_key(int code)
{
	if (code == 115) { /* volume up */
		set_brightness(brightness + 341);
		if (screen == SCR_QUICK) need_redraw = 1;
	} else if (code == 114) { /* volume down */
		set_brightness(brightness - 341);
		vol_down_ms = wall_ms();
		if (power_wait_until) {
			power_wait_until = 0;
			screenshot_request();
		}
		if (screen == SCR_QUICK) need_redraw = 1;
	} else if (code == 116) { /* power */
		if (vol_down_ms && wall_ms() - vol_down_ms <= 900) {
			vol_down_ms = 0;
			power_wait_until = 0;
			screenshot_request();
		} else {
			power_wait_until = wall_ms() + 350;
		}
	}
}

/* ---------- screenshot ---------- */

static int pending_shot;

/* Ask for a capture. The Control Center hides first so the PNG shows the
 * screen underneath; the capture itself runs after the next frame is
 * presented (see main loop), while the panel is already gone. */
static void screenshot_request(void)
{
	if (screen_off)
		return;
	if (screen == SCR_QUICK)
		screen = SCR_HOME;
	need_redraw = 1;   /* present a fresh frame before reading it back */
	pending_shot = 1;
}

/* Save the frame currently on screen as a PNG. Only the launcher can do
 * this: apps own the display while they run, so capture is limited to the
 * launcher screens (Home, Control Center, Settings, ...). */
static void screenshot_take(void)
{
	const struct nv_fb *f = nv_fb();
	const uint8_t *src = f->dbl ? f->mem2 : f->mem;  /* presented buffer */
	if (!src || f->w <= 0 || f->h <= 0) {
		toast("Screenshot failed");
		return;
	}
	unsigned char *rgb = malloc((size_t)f->w * (size_t)f->h * 3);
	if (!rgb) {
		toast("Screenshot failed");
		return;
	}
	for (int y = 0; y < f->h; y++) {
		unsigned char *o = rgb + (size_t)y * (size_t)f->w * 3;
		if (f->bpp == 16) {
			const uint16_t *p = (const uint16_t *)(src + (size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint16_t c = p[x];
				o[x * 3] = (unsigned char)(((c >> 11) & 31) * 255 / 31);
				o[x * 3 + 1] = (unsigned char)(((c >> 5) & 63) * 255 / 63);
				o[x * 3 + 2] = (unsigned char)((c & 31) * 255 / 31);
			}
		} else {
			const uint32_t *p = (const uint32_t *)(src + (size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint32_t c = p[x];
				o[x * 3] = (unsigned char)(c >> 16);
				o[x * 3 + 1] = (unsigned char)(c >> 8);
				o[x * 3 + 2] = (unsigned char)c;
			}
		}
	}

	mkdir("/opt/state", 0755);
	mkdir("/opt/state/DCIM", 0755);
	mkdir("/opt/state/DCIM/Screenshots", 0755);
	char path[192], ts[32];
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tm);
	snprintf(path, sizeof(path),
		 "/opt/state/DCIM/Screenshots/Screenshot_%s.png", ts);
	for (int n = 1; n < 100 && access(path, F_OK) == 0; n++)
		snprintf(path, sizeof(path),
			 "/opt/state/DCIM/Screenshots/Screenshot_%s_%d.png", ts, n);

	stbi_write_png_compression_level = 3;   /* ~1 s for 1080x2340 on violet */
	int ok = stbi_write_png(path, f->w, f->h, 3, rgb, f->w * 3);
	free(rgb);
	need_redraw = 1;
	if (!ok) {
		toast("Screenshot failed");
		return;
	}
	/* preview chip in the bottom-left corner for five seconds */
	snprintf(shot_path, sizeof(shot_path), "%s", path);
	shot_until = wall_ms() + 5000;
	free(shot_px);
	shot_px = NULL;
	shot_pw = shot_ph = 0;
}

/* ---------- USB debugging ----------
 * Remote control over the USB link (SSH): the PC tool appends one command
 * to /opt/state/debug/cmd and reads /opt/state/debug/frame.ppm. Commands:
 *   tap X Y | swipe <dir> | text <str> | key <code> | space <n> | launch <n>
 */
#define DBG_DIR STATE_DIR "/debug"

static void debug_poll(void)
{
	char line[192];
	if (access(DBG_DIR "/want_frame", F_OK) == 0)
		need_redraw = 1;   /* frame requested: redraw so debug_frame() runs */
	FILE *f = fopen(DBG_DIR "/cmd", "r");
	if (!f)
		return;
	if (!fgets(line, sizeof(line), f)) {
		fclose(f);
		return;
	}
	fclose(f);
	remove(DBG_DIR "/cmd");
	char *nl = strchr(line, '\n');
	if (nl) *nl = 0;
	if (!strncmp(line, "tap ", 4)) {
		int x = 0, y = 0;
		if (sscanf(line + 4, "%d %d", &x, &y) == 2)
			handle_tap(x, y);
	} else if (!strncmp(line, "swipe ", 6)) {
		const char *d = line + 6;
		int kind = NV_GESTURE_NONE;
		if (!strcmp(d, "up")) kind = NV_GESTURE_SCROLL_UP;
		else if (!strcmp(d, "down")) kind = NV_GESTURE_SCROLL_DOWN;
		else if (!strcmp(d, "left")) kind = NV_GESTURE_PAGE_NEXT;
		else if (!strcmp(d, "right")) kind = NV_GESTURE_PAGE_PREV;
		else if (!strcmp(d, "home")) kind = NV_GESTURE_HOME;
		else if (!strcmp(d, "recents")) kind = NV_GESTURE_RECENTS;
		else if (!strcmp(d, "back")) kind = NV_GESTURE_BACK;
		else if (!strcmp(d, "notif")) kind = NV_GESTURE_NOTIF;
		if (kind != NV_GESTURE_NONE)
			handle_gesture(kind);
	} else if (!strncmp(line, "key ", 4)) {
		handle_key(atoi(line + 4));
	} else if (!strncmp(line, "text ", 5)) {
		if (!kb_open) {
			space = 1;
			kb_mode = 0;
			kb_open = 1;
			kb_text[0] = 0;
			kb_len = 0;
		}
		tl_end();
		kb_insert(line + 5);
		need_redraw = 1;
	} else if (!strncmp(line, "space ", 6)) {
		int s = atoi(line + 6);
		if (s >= 0 && s <= 2) {
			space = s;
			need_redraw = 1;
		}
	} else if (!strncmp(line, "launch ", 7)) {
		launch_app(atoi(line + 7));
	} else if (!strcmp(line, "oobe")) {
		remove(STATE_DIR "/oobe_done");
		oobe_begin();
	} else if (!strcmp(line, "screenshot")) {
		screenshot_request();
	} else if (!strcmp(line, "kbtext")) {
		FILE *kf = fopen(DBG_DIR "/kb_text.txt", "w");
		if (kf) {
			if (kb_mode == 7)
				fprintf(kf, "[PASSWORD REDACTED]\n");
			else
				fprintf(kf, "%s\nkb_vi=%d tl_active=%d\n",
					kb_text, kb_vi, tl.active);
			fclose(kf);
		}
	}
}

/* write the visible frame as a PPM on request */
static void debug_frame(void)
{
	if (access(DBG_DIR "/want_frame", F_OK) != 0)
		return;
	const struct nv_fb *fb = nv_fb();
	uint8_t *src = fb->dbl ? fb->mem2 : fb->mem;   /* presented buffer */
	FILE *f = src ? fopen(DBG_DIR "/frame.ppm", "wb") : NULL;
	if (f) {
		fprintf(f, "P6\n%d %d\n255\n", fb->w, fb->h);
		unsigned char *row = malloc((size_t)fb->w * 3);
		if (row) {
			for (int y = 0; y < fb->h; y++) {
				if (fb->bpp == 16) {
					uint16_t *p = (uint16_t *)(src + (size_t)y * fb->stride);
					for (int x = 0; x < fb->w; x++) {
						uint16_t c = p[x];
						row[x * 3] = (unsigned char)(((c >> 11) & 31) * 255 / 31);
						row[x * 3 + 1] = (unsigned char)(((c >> 5) & 63) * 255 / 63);
						row[x * 3 + 2] = (unsigned char)((c & 31) * 255 / 31);
					}
				} else {
					uint32_t *p = (uint32_t *)(src + (size_t)y * fb->stride);
					for (int x = 0; x < fb->w; x++) {
						uint32_t c = p[x];
						row[x * 3] = (c >> 16) & 0xff;
						row[x * 3 + 1] = (c >> 8) & 0xff;
						row[x * 3 + 2] = c & 0xff;
					}
				}
				fwrite(row, 1, (size_t)fb->w * 3, f);
			}
			free(row);
		}
		fclose(f);
	}
	remove(DBG_DIR "/want_frame");
}

int main(void)
{
	load_conf();
	sys_refresh();
	scan_apps();
	refresh_toggles();
	dock_load();
	usb_mode_load();

	/* nova-shell launches job-aware apps with a pipe. Load everything that
	 * does not need the display first, then wait until the open card has
	 * covered the screen so the modeset never shows a black gap. */
	const char *hfd = getenv("NOVA_HANDOFF_FD");
	if (hfd) {
		int fd = atoi(hfd);
		char c;
		while (read(fd, &c, 1) < 0 && errno == EINTR)
			;
		close(fd);
		unsetenv("NOVA_HANDOFF_FD");
	}

	if (nv_ui_init() < 0) {
		fprintf(stderr, "launcher: display init failed\n");
		return 1;
	}
	layout_init();
	ime_start();
	brightness = state_get(BRIGHT_FILE, 3200);
	if (brightness < 256) brightness = 256;
	volume = state_get(STATE_DIR "/volume", 50);
	screen_timeout = state_get(STATE_DIR "/screentimeout", 60);
	deep_sleep = state_get(STATE_DIR "/deepsleep", 0);
	haptics = state_get(STATE_DIR "/haptics", 1);
	cpu_mode = state_get(STATE_DIR "/cpumode", -1);
	if (cpu_mode == 0)
		cpu_mode_set("schedutil");
	else if (cpu_mode == 1)
		cpu_mode_set("performance");
	else if (cpu_mode == 2)
		cpu_mode_set("powersave");
	bedtime = state_get(STATE_DIR "/bedtime", 0);
	last_input = time(NULL);
	if (bedtime) {
		/* bedtime survived the reboot: keep DND and the dim level */
		int saved = state_get(STATE_DIR "/bright_saved", 0);
		if (!saved)
			state_set(STATE_DIR "/bright_saved", brightness);
		state_set(DND_FILE, 1);
		set_brightness(800);
	}
	nv_backlight(brightness);

	screen = SCR_HOME;
	need_redraw = 1;
	time_t last_draw = 0;
	int last_min = -1;

	/* timezone from settings (POSIX TZ string, e.g. ICT-7 for GMT+7) */
	char tzbuf[32] = "ICT-7";
	nv_read_str(STATE_DIR "/tz", tzbuf, sizeof(tzbuf));
	if (tzbuf[0]) {
		setenv("TZ", tzbuf, 1);
		tzset();
	}

	nv_read_str(STATE_DIR "/pin_sha256", pin_stored, sizeof(pin_stored));
	kb_vi = state_get(STATE_DIR "/kb_vi", 0);
	if (access(STATE_DIR "/oobe_done", F_OK) != 0)
		oobe_begin();   /* first boot: setup runs before the shell */

	/* nova-shell handoff: open one built-in screen directly. */
	const char *nova_start = getenv("NOVA_START");
	if (nova_start) {
		guest_mode = 1;
		if (access(STATE_DIR "/oobe_done", F_OK) == 0) {
			if (!strcmp(nova_start, "wifi")) {
				wifi_open();
			} else if (!strcmp(nova_start, "files")) {
				files_open();
			} else if (!strcmp(nova_start, "gallery")) {
				scan_photos();
				screen = SCR_GALLERY;
			} else if (!strcmp(nova_start, "music")) {
				scan_music();
				screen = SCR_MUSIC;
			} else if (!strcmp(nova_start, "assistant")) {
				screen = SCR_ASSIST;
			} else if (!strcmp(nova_start, "recents")) {
				screen = SCR_RECENTS;
			} else if (!strcmp(nova_start, "control")) {
				refresh_toggles();
				screen = SCR_QUICK;
			}
		}
		guest_screen = screen;
		need_redraw = 1;
	}

	time_t last_media = 0;
	for (;;) {
		int x = 0, y = 0;
		/* slider capture: a touch on the brightness pill streams drags */
		if (screen == SCR_QUICK) {
			struct quick_geo qg;
			quick_geo(&qg);
			nv_capture_region(qg.bpx, qg.bpy,
					  qg.volx + qg.bpw - qg.bpx, qg.bph);
		} else {
			nv_capture_region(0, 0, 0, 0);
		}
		int ev = nv_poll(&x, &y);
		time_t now = time(NULL);
		if (now != last_media) {
			media_refresh();
			last_media = now;
		}
		if (ev) {
			last_input = now;
			if (screen_off) {
				/* wake the screen; a tap still goes through so the
				 * first touch on a control works, other events are
				 * consumed by the wake-up */
				screen_off = 0;
				deep_done = 0;
				nv_backlight(brightness);
				need_redraw = 1;
				if (ev != 1)
					ev = 0;
			}
		}
		if (ev == 1)
			handle_tap(x, y);
		else if (ev == 2)
			handle_key(x);
		else if (ev == 3)
			handle_gesture(nv_gesture_kind());
		else if (ev == NV_EV_LONG)
			handle_long(x, y);
		else if (ev == NV_EV_DRAG)
			handle_drag(x, y);
		else if (ev == NV_EV_DROP)
			handle_drop(x, y);
		else if (ev == NV_EV_SCREENSHOT)
			screenshot_request();
		else if (ev == NV_EV_PINCH) {
			if (screen == SCR_PHOTO) {
				if (!photo_pinch) {
					photo_pinch = 1;
					photo_zoom0 = photo_zoom;
				}
				int base = nv_pinch_base_dist2();
				if (base > 0) {
					double s = sqrt((double)nv_pinch_dist2() / base);
					float z = (float)(photo_zoom0 * s);
					if (z < 1.0f) z = 1.0f;
					if (z > PHOTO_ZOOM_MAX) z = PHOTO_ZOOM_MAX;
					if (fabsf(z - photo_zoom) > 0.005f) {
						photo_zoom = z;
						need_redraw = 1;
					}
				}
			}
		}
		if (ev && ev != NV_EV_PINCH)
			photo_pinch = 0;

		/* handoff screen done: never fall back to the classic home/lock */
		if (guest_mode && (screen == SCR_HOME || screen == SCR_LOCK))
			guest_exit("home");

		if (power_wait_until && wall_ms() >= power_wait_until) {
			power_wait_until = 0;
			power_toggle();
		}

		debug_poll();
		ime_poll();
		media_poll();
		usb_poll();
		music_pos_now();

		if (task_type != TASK_NONE)
			poll_task();

		now = time(NULL);
		/* Screen sleep: cut the backlight after inactivity. */
		if (!screen_off && screen_timeout > 0 &&
		    now - last_input >= screen_timeout) {
			screen_off = 1;
			off_since = now;
			nv_backlight(0);
		}
		/* Deep sleep: suspend the SoC once the screen stayed off. */
		if (screen_off && deep_sleep && !deep_done && now - off_since >= 300) {
			deep_done = 1;
			sync();
			int pf = open("/sys/power/state", O_WRONLY);
			if (pf >= 0) {
				(void)!write(pf, "mem", 3);
				close(pf);
			}
			/* resumed */
			last_input = time(NULL);
			screen_off = 0;
			deep_done = 0;
			nv_backlight(brightness);
			need_redraw = 1;
		}
		struct tm tm;
		localtime_r(&now, &tm);
		int spin = screen == SCR_BUSY && !screen_off;
		int due = !screen_off && (need_redraw || tm.tm_min != last_min ||
			  now >= last_draw + 30 || (spin && now != last_draw) ||
			  (music_playing && (screen == SCR_MUSIC || screen == SCR_PLAYER) && now != last_draw) ||
			  (md.playing && (screen == SCR_HOME || screen == SCR_QUICK) && now != last_draw) ||
			  (qmsg[0] && now >= qmsg_until) ||
			  (shot_path[0] && wall_ms() >= shot_until) ||
			  (bar_reveal && now >= bar_reveal));
		if (due) {
			sys_refresh();
			draw_current((int)(now & 3));
			last_draw = now;
			last_min = tm.tm_min;
			batlog_append(now);
			/* capture only after the hidden-panel frame is presented */
			if (pending_shot) {
				pending_shot = 0;
				screenshot_take();
			}
			/* keep the clock across reboots: the RTC reads 1970 */
			if (tm.tm_year + 1900 >= 2024) {
				char ts[32];
				struct tm ut;
				gmtime_r(&now, &ut);
				strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &ut);
				FILE *tf = fopen(STATE_DIR "/time", "w");
				if (tf) {
					fprintf(tf, "%s\n", ts);
					fclose(tf);
				}
			}
		}
		nv_wait(power_wait_until ? 30 : spin ? 120 : 200);
	}
	return 0;
}


