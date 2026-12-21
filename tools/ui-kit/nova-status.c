/* Shared system status bar: clock, Wi-Fi, signal and battery.
 *
 * Launcher, browser, QEAF apps and the shell all read the same state and use
 * the same 24 dp layout, so the strip does not jump when switching apps. */
#define _DEFAULT_SOURCE 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/in.h>

#include "nova-ui.h"
#include "nova-status.h"

static int ui_unit(void)
{
	const struct nv_fb *f = nv_fb();
	int s = f->w < f->h ? f->w : f->h;
	if (s <= 0)
		s = 1080;
	int u = s / 360;
	return u < 1 ? 1 : u;
}

int nv_status_height(void)
{
	return 24 * ui_unit();
}

#define BATT_DIR "/sys/class/power_supply/battery"

/* SOC estimate from relaxed OCV, sampled from the violet battery profile
 * (LC_M6300_ATL4000mAh, pc-temp-v1-lut at 25 C). The curve is flat in the
 * middle of the range, so it is only used to catch gross gauge errors. */
static int soc_from_ocv_mv(int mv)
{
	static const struct { short mv, soc; } T[] = {
		{4386, 100}, {4268, 90}, {4154, 80}, {4050, 70}, {3964, 60},
		{3869, 50}, {3830, 40}, {3804, 30}, {3771, 20}, {3708, 10},
		{3669, 5}, {3000, 0},
	};
	if (mv >= T[0].mv)
		return 100;
	for (unsigned i = 0; i + 1 < sizeof(T) / sizeof(T[0]); i++) {
		if (mv >= T[i + 1].mv)
			return T[i + 1].soc + (mv - T[i + 1].mv) *
				(T[i].soc - T[i + 1].soc) /
				(T[i].mv - T[i + 1].mv);
	}
	return 0;
}

int nv_batt_capacity(void)
{
	int cap = nv_read_int(BATT_DIR "/capacity", -1);
	int uv = nv_read_int(BATT_DIR "/voltage_now", -1);
	int ua = nv_read_int(BATT_DIR "/current_now", 0);
	char st[32] = "";
	nv_read_str(BATT_DIR "/status", st, sizeof(st));

	if (cap > 100)
		cap = 100;
	if (cap < 0)
		cap = -1;
	if (strncmp(st, "Full", 4) == 0)
		return 100;
	if (uv <= 0)
		return cap;

	/* The QG on violet trusts its SDAM shutdown record after a reboot, so
	 * a full pack can still read ~2-14% while sitting at 4.4 V. Estimate
	 * OCV after compensating resistive/polarization drop (negative
	 * current_now = charging on this FG, ~150 mOhm pack resistance), then
	 * override only gross conflicts at the ends of the curve. Do this
	 * regardless of instantaneous current: gating on |I| made the shown
	 * percentage jump between the raw gauge and the OCV estimate as the
	 * charger/load changed. */
	int mv = uv / 1000;
	int adj = (int)((long long)ua * 150 / 1000000);
	int ocv_mv = mv + adj;
	if (ocv_mv < 3000)
		ocv_mv = 3000;
	if (ocv_mv > 4400)
		ocv_mv = 4400;
	int est = soc_from_ocv_mv(ocv_mv);
	int est_show = est;
	if (cap < 0)
		return est_show;
	/* A gauge that has been stuck near the bottom for a long time (the
	 * violet QG can stay at 2% for hours while the pack charges from ~55%
	 * to full) must not pin the display to 2% until the top-end override
	 * kicks in. When the raw gauge is pinned at an extreme and the
	 * IR-compensated OCV disagrees clearly, follow the OCV estimate across
	 * the whole curve. */
	if (cap <= 5 && est > cap + 2)
		return est_show;
	if (cap >= 98 && est < cap - 5)
		return est_show;
	/* Ends of the curve are always safer from the OCV estimate. */
	if (est >= 95 && cap <= 80)
		return est_show;
	if (est <= 15 && cap >= 60)
		return est;
	return cap;
}

static int iface_up(const char *name)
{
	char p[96], s[24] = "";
	snprintf(p, sizeof(p), "/sys/class/net/%s/operstate", name);
	if (access(p, F_OK) != 0)
		return 0;
	if (nv_read_str(p, s, sizeof(s)) != 0)
		return 0;
	return strncmp(s, "up", 2) == 0;
}

static int iface_has_ip(const char *name)
{
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0)
		return 0;
	struct ifreq ifr;
	memset(&ifr, 0, sizeof(ifr));
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%.15s", name);
	int ok = ioctl(fd, SIOCGIFADDR, &ifr) == 0;
	close(fd);
	return ok;
}

/* Default-route interface from /proc/net/route (destination 0.0.0.0). */
static void default_iface(char *out, size_t len)
{
	out[0] = 0;
	FILE *f = fopen("/proc/net/route", "r");
	if (!f)
		return;
	char line[256];
	int first = 1;
	while (fgets(line, sizeof(line), f)) {
		if (first) {          /* header */
			first = 0;
			continue;
		}
		char ifc[32];
		unsigned dest = 1, gw = 0, flags = 0, mask = 1;
		if (sscanf(line, "%31s %x %x %x", ifc, &dest, &gw, &flags) >= 4 &&
		    dest == 0) {
			snprintf(out, len, "%s", ifc);
			break;
		}
		(void)mask;
	}
	fclose(f);
}

void nv_status_collect(struct nv_status_info *si)
{
	memset(si, 0, sizeof(*si));
	si->wifi_bars = -1;
	si->cap = nv_batt_capacity();
	if (si->cap > 100)
		si->cap = 100;
	if (si->cap < 0)
		si->cap = -1;
	char st[32] = "";
	nv_read_str("/sys/class/power_supply/battery/status", st, sizeof(st));
	/* Exact match: "Not charging" contains "Charg", and "Unknown" is not
	 * charging. Full is shown as full battery (no charging bolt). */
	si->charging = strncmp(st, "Charging", 8) == 0;

	for (int i = 0; i < 4; i++) {
		char n[16];
		snprintf(n, sizeof(n), "wlan%d", i);
		if (iface_up(n)) {
			si->wifi = 1;
			break;
		}
	}

	if (si->wifi) {
		/* RSSI -> bars: <=-85:1, <=-75:2, <=-65:3, else 4.
		 * wpa_cli is the only reliable source; fall back to 4 when
		 * connected but the level is unavailable. Results are cached
		 * briefly in the state file so the 1 Hz status redraw does
		 * not fork wpa_cli every frame. */
		int bars = 4;
		FILE *pf = popen("wpa_cli -i wlan0 status 2>/dev/null", "r");
		if (pf) {
			char line[256];
			int rssi = 0;
			while (fgets(line, sizeof(line), pf)) {
				if (!strncmp(line, "rssi=", 5))
					rssi = atoi(line + 5);
			}
			pclose(pf);
			if (rssi != 0)
				bars = rssi <= -85 ? 1 : rssi <= -75 ? 2 :
				       rssi <= -65 ? 3 : 4;
		}
		si->wifi_bars = bars;
	}

	char dev[32];
	default_iface(dev, sizeof(dev));
	if (dev[0] && iface_up(dev) && strncmp(dev, "wlan", 4) != 0 &&
	    strncmp(dev, "rndis", 5) != 0)
		si->bars = iface_has_ip(dev) ? 4 : 2;
}

#ifndef NOVA_STATUS_NO_DRAW
/* Material Icons (Google Fonts, fonts.google.com/icons) battery family,
 * verified in tools/ui-kit/fonts/MaterialIcons-Regular.ttf:
 *   battery_0_bar 0xEBDC, battery_1_bar 0xEBD9, battery_2_bar 0xEBE0,
 *   battery_3_bar 0xEBDD, battery_4_bar 0xEBE2, battery_5_bar 0xEBD4,
 *   battery_6_bar 0xEBD2, battery_full 0xE1A4,
 *   battery_charging_full 0xE1A3, battery_unknown 0xE1A6.
 * Charging uses the bolt glyph; otherwise the number of filled bars follows
 * the percentage (100% = solid battery_full). */
unsigned nv_batt_glyph_cp(int cap, int charging)
{
	static const uint32_t bars[7] = {
		0xEBDCu, 0xEBD9u, 0xEBE0u, 0xEBDDu, 0xEBE2u, 0xEBD4u, 0xEBD2u
	};
	if (charging)
		return 0xE1A3u;
	if (cap < 0)
		return 0xE1A6u;
	if (cap >= 100)
		return 0xE1A4u;
	int idx = cap / 15;
	if (idx < 0)
		idx = 0;
	if (idx > 6)
		idx = 6;
	return bars[idx];
}

/* Exact semantic colours used by the VQE shell status bar (DARK/LIGHT
 * palettes in shell_core.c) so charging/low/full battery visuals match on
 * the home screen and inside every app. */
uint32_t nv_batt_color(int cap, int charging, uint32_t normal, int dark)
{
	if (charging)
		return dark ? 0x4C8DFFu : 0x2663D6u;
	if (cap >= 0 && cap <= 15)
		return dark ? 0xFF6363u : 0xC83434u;
	if (cap >= 100)
		return dark ? 0x53D692u : 0x168A58u;
	return normal;
}

uint32_t nv_sb_accent(int dark)
{
	return dark ? 0x4C8DFFu : 0x2663D6u;
}

/* Status-bar glyphs from the Material Icons font shipped in the ROM
 * (/usr/share/fonts/MaterialIcons.ttf, fonts.google.com/icons).
 * Verified against the bundled font by rendering its cmap: this build
 * has NO signal_*_bar family (E8D7..E8DB are download/folder/movie/
 * thumb icons from a different revision). The only true signal/wifi
 * glyphs present are:
 *   0xE63E  wifi fan            (Wi-Fi on with association)
 *   0xE202  ascending bars      (cellular strength, 3 bars)
 * Everything is drawn in one common cell size so nothing jumps. */
#define CP_SB_WIFI    0xE63E
#define CP_SB_CELL    0xE202

/* Every status-bar icon lives in the same square cell so nothing
 * jumps in size between glyphs. */
static int sb_icon_size(int u)
{
	return 18 * u;
}

static void draw_wifi_cell(int cx, int cy, int u, int bars, uint32_t col,
			   uint32_t dim)
{
	/* bars: -1 = Wi-Fi off (dim fan), 0 = on but not associated
	 * (dim fan), 1..4 = associated (accent fan). The bundled font
	 * has a single wifi glyph, so strength is carried by colour. */
	uint32_t c = (bars >= 1) ? col : dim;
	(void)bars;
	nv_icon(cx, cy, sb_icon_size(u), c, CP_SB_WIFI);
	(void)dim;
}

static void draw_signal_cell(int cx, int cy, int u, int bars, uint32_t col,
			     uint32_t dim)
{
	/* Single ascending-bars glyph in this font build: show it dim
	 * when there is no cellular data route, in ink otherwise. */
	uint32_t c = bars > 0 ? col : dim;
	(void)bars;
	nv_icon(cx, cy, sb_icon_size(u), c, CP_SB_CELL);
}

/* dark_ui: nền thanh trạng thái là nền tối (app luôn tối như Firefox) =>
 * dùng màu ngữ nghĩa của bảng màu OS tối (nv_batt_color/nv_sb_accent) kể
 * cả khi theme OS đang sáng. nv_status_bar() giữ theme OS cho app khác. */
void nv_status_bar_ex(const struct nv_status_info *si, uint32_t fg, uint32_t dim,
		      int dark_ui)
{
	const struct nv_fb *f = nv_fb();
	if (!f || f->w <= 0)
		return;
	int u = ui_unit();
	int h = nv_status_height();

	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	char clk[16];
	if (nv_read_int("/opt/state/time24", 1)) {
		snprintf(clk, sizeof(clk), "%02d:%02d", tm.tm_hour, tm.tm_min);
	} else {
		int hh = tm.tm_hour % 12;
		if (hh == 0) hh = 12;
		snprintf(clk, sizeof(clk), "%d:%02d %s", hh, tm.tm_min,
			 tm.tm_hour < 12 ? "SA" : "CH");
	}
	nv_text(16 * u, (h - 16 * u) / 2, u, fg, clk);

	int xr = f->w - 16 * u;
	int cy = h / 2;

	int ps = u > 1 ? u - 1 : 1;
	char pc[16];
	if (si->cap >= 0)
		snprintf(pc, sizeof(pc), "%d%%", si->cap > 100 ? 100 : si->cap);
	else
		snprintf(pc, sizeof(pc), "--");
	int dark = dark_ui;
	uint32_t tcol = nv_batt_color(si->cap, 0, fg, dark);
	uint32_t icol = nv_batt_color(si->cap, si->charging, fg, dark);
	int cell = sb_icon_size(u);
	int tw = nv_textw(ps, pc);
	if (tw <= 0)
		tw = 34 * u;
	int tr = xr - cell - 4 * u;
	nv_text_right(tr, cy - 8 * ps, ps, tcol, pc);
	nv_icon(xr - cell / 2, cy, cell, icol,
		nv_batt_glyph_cp(si->cap, si->charging));
	{
		int gap = 4 * u;
		int wcx = tr - tw - 8 * u - cell / 2;
		draw_wifi_cell(wcx, cy, u, si->wifi_bars,
			       si->wifi ? nv_sb_accent(dark) : dim, dim);
		int scx = wcx - cell - gap;
		draw_signal_cell(scx, cy, u, si->bars, fg, dim);
	}
}

void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim)
{
	nv_status_bar_ex(si, fg, dim, nv_theme_is_dark());
}
#endif
