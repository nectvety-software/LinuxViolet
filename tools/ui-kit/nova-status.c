/* Shared system status bar: clock, Wi-Fi, signal and battery.
 *
 * Launcher, browser, QEAF apps and the shell all read the same state and use
 * the same 24 dp layout, so the strip does not jump when switching apps. */
#define _DEFAULT_SOURCE 1
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/in.h>

#include "nova-ui.h"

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

	/* The QG on violet trusts its SDAM shutdown record for the first 360 s
	 * after a reboot, so a quick reboot can leave a full pack reading ~14%
	 * while it sits at 4.43 V in taper with no current. Only override the
	 * gauge when the pack is electrically relaxed and the values conflict
	 * at the ends of the curve; the middle range is left to the gauge. */
	if (uv <= 0 || ua <= -150000 || ua >= 150000)
		return cap;

	int est = soc_from_ocv_mv(uv / 1000);
	if (cap < 0)
		return est;
	if (est >= 95 && cap <= 80)
		return est;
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
	si->cap = nv_batt_capacity();
	char st[32] = "";
	nv_read_str("/sys/class/power_supply/battery/status", st, sizeof(st));
	si->charging = strstr(st, "Charg") != NULL || strstr(st, "Full") != NULL;

	for (int i = 0; i < 4; i++) {
		char n[16];
		snprintf(n, sizeof(n), "wlan%d", i);
		if (iface_up(n)) {
			si->wifi = 1;
			break;
		}
	}

	char dev[32];
	default_iface(dev, sizeof(dev));
	if (dev[0] && iface_up(dev))
		si->bars = iface_has_ip(dev) ? 4 : 2;
}

#ifndef NOVA_STATUS_NO_DRAW
static void draw_battery(int xr, int cy, int u, const struct nv_status_info *si)
{
	int bw = 25 * u, bh = 14 * u, tip = 2 * u;
	int x = xr - bw - tip, y = cy - bh / 2;
	uint32_t col = si->charging ? NV_ACCENT :
		(si->cap >= 0 && si->cap <= 15 ? NV_DANGER : NV_TEXT);
	nv_rrect_outline(x, y, bw, bh, bh / 2, 2 * u, NV_DIM);
	nv_fill(xr - tip, cy - 3 * u, tip, 6 * u, NV_DIM);
	if (si->cap < 0)
		return;
	int pad = 4 * u;
	int fillw = (bw - 2 * pad) * si->cap / 100;
	if (si->cap > 0 && fillw < 2 * u)
		fillw = 2 * u;
	if (fillw > 0)
		nv_rrect(x + pad, y + pad, fillw, bh - 2 * pad, bh / 4, col);
	if (si->charging) {
		int bx = x + bw / 2, by = cy - 5 * u;
		nv_fill(bx - u, by, 3 * u, 4 * u, 0x0c1013);
		nv_fill(bx - 2 * u, by + 4 * u, 3 * u, 4 * u, 0x0c1013);
	}
}

static void draw_wifi(int cx, int cy, int u, uint32_t col)
{
	int y = cy - 7 * u;
	nv_fill(cx - 10 * u, y, 20 * u, 2 * u, col);
	nv_fill(cx - 7 * u, y + 4 * u, 14 * u, 2 * u, col);
	nv_fill(cx - 4 * u, y + 8 * u, 8 * u, 2 * u, col);
	nv_fill(cx - u, y + 12 * u, 2 * u, 2 * u, col);
}

static void draw_signal(int xr, int cy, int u, int bars, uint32_t col,
			uint32_t dim)
{
	for (int i = 0; i < 4; i++) {
		int h = (14 + 10 * i) * u / 3;
		int x = xr - (4 - i) * 5 * u;
		nv_fill(x, cy + 8 * u - h, 3 * u, h, i < bars ? col : dim);
	}
}

void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim)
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
	uint32_t bcol = si->cap >= 0 && si->cap <= 15 ? NV_DANGER :
		(si->cap >= 100 ? NV_DONE : fg);
	nv_text_right(xr - 25 * u - 7 * u, cy - 8 * ps, ps, bcol, pc);

	draw_battery(xr, cy, u, si);
	draw_wifi(xr - 68 * u, cy, u, si->wifi ? NV_ACCENT : dim);
	draw_signal(xr - 84 * u, cy, u, si->bars, fg, dim);
}
#endif
