/*
 * nova-hw — NovaLinux hardware control and diagnostics (aarch64, musl/static)
 *
 * Talks directly to the kernel interfaces exposed by the LineageOS SM6150
 * kernel: power_supply, thermal, cpufreq, kgsl/devfreq, leds (torch+flash
 * and qpnp-vibrator-ldo), DRM sysfs, USB gadget, IIO, msm_subsys and the
 * camera subdev nodes.
 *
 * No Android HAL, no DBus, no external libraries.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <glob.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <time.h>
#include <linux/rtc.h>

#include "nova-flashlight.h"

#define STATE_DIR "/opt/state"

/* ---------- small helpers ---------- */

static int read_line(const char *path, char *buf, size_t len)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) { if (len) buf[0] = 0; return -1; }
	ssize_t n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0) n = 0;
	buf[n] = 0;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = 0;
	return (int)n;
}

static int read_int(const char *path, long *out)
{
	char b[64];
	if (read_line(path, b, sizeof(b)) <= 0) return -1;
	char *e = NULL;
	long v = strtol(b, &e, 10);
	if (e == b) return -1;
	*out = v;
	return 0;
}

static int write_str(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0) return -1;
	ssize_t n = write(fd, val, strlen(val));
	close(fd);
	return n == (ssize_t)strlen(val) ? 0 : -1;
}

static int exists(const char *path) { return access(path, F_OK) == 0; }

static void state_write(const char *name, const char *val)
{
	char p[128];
	snprintf(p, sizeof(p), STATE_DIR "/%s", name);
	mkdir(STATE_DIR, 0755);
	write_str(p, val);
}

static long state_read(const char *name, long def)
{
	char p[128];
	long v;
	snprintf(p, sizeof(p), STATE_DIR "/%s", name);
	if (read_int(p, &v) < 0) return def;
	return v;
}

/* sysfs values are in millidegrees C for thermal and tenths for battery */
static void fmt_temp(long milli, char *out, size_t len)
{
	snprintf(out, len, "%ld.%01ldC", milli / 1000, (milli / 100) % 10);
}

/* First glob match that exists, else empty string. */
static int glob_first(const char *pat, char *out, size_t len)
{
	glob_t g;
	out[0] = 0;
	if (glob(pat, 0, NULL, &g) != 0) return -1;
	if (g.gl_pathc > 0)
		snprintf(out, len, "%s", g.gl_pathv[0]);
	globfree(&g);
	return out[0] ? 0 : -1;
}

/* ---------- torch / flash ---------- */

static int cmd_torch(int argc, char **argv)
{
	const char *arg = argc >= 1 ? argv[0] : "on";
	int on = 1, level = 900;
	if (!strcmp(arg, "off")) {
		on = 0;
		level = 0;
	} else if (strcmp(arg, "on")) {
		char *end = NULL;
		long lv = strtol(arg, &end, 10);
		if (!end || *end || lv < 0 || lv > 900) {
			fprintf(stderr, "usage: nova-hw torch on|off|<0..900>\n");
			return 2;
		}
		level = (int)lv;
		on = level > 0;
	}
	nv_flash_init();
	if (!nv_flash_available()) {
		fprintf(stderr, "nova-hw: no torch LED\n");
		return 1;
	}
	int rc;
	if (!on) {
		rc = nv_flash_torch_off();
	} else {
		int brightness = (level * 255 + 450) / 900;
		if (brightness < 1) brightness = 1;
		if (brightness > 255) brightness = 255;
		rc = nv_flash_torch_set(1, brightness);
	}
	if (rc != 0) {
		int faults = nv_flash_take_faults();
		fprintf(stderr, "nova-hw: torch %s failed (faults=%#x)\n",
			on ? "on" : "off", faults);
		return 1;
	}
	state_write("torch", on ? "1" : "0");
	printf("torch=%d mA=%d\n", on ? level : 0, on ? nv_flash_current_ma() : 0);
	return 0;
}

/* ---------- vibration (qpnp-vibrator-ldo) ---------- */

static int cmd_vibrate(int argc, char **argv)
{
	long ms = 40;
	if (argc >= 1) ms = strtol(argv[0], NULL, 10);
	if (ms < 10) ms = 10;
	if (ms > 5000) ms = 5000;
	char b[32];
	snprintf(b, sizeof(b), "%ld", ms);
	if (write_str("/sys/class/leds/vibrator/duration", b) < 0 ||
	    write_str("/sys/class/leds/vibrator/activate", "1") < 0) {
		fprintf(stderr, "nova-hw: vibrator unavailable\n");
		return 1;
	}
	printf("vibrate=%ldms\n", ms);
	return 0;
}

/* ---------- battery / charging ---------- */

struct batinfo {
	long capacity, voltage, current, temp;
	char status[32], health[32], charge_type[32];
	long usb_online, usb_volt, chg_current;
	char usb_type[64];
};

static void battery_read(struct batinfo *b)
{
	memset(b, 0, sizeof(*b));
	const char *ps = "/sys/class/power_supply/battery/";
	char p[128], v[64];

#define P(x) (snprintf(p, sizeof(p), "%s%s", ps, x), p)
	read_int(P("capacity"), &b->capacity);
	read_int(P("voltage_now"), &b->voltage);
	read_int(P("current_now"), &b->current);
	read_int(P("temp"), &b->temp);
	read_line(P("status"), b->status, sizeof(b->status));
	read_line(P("health"), b->health, sizeof(b->health));
	read_line(P("charge_type"), b->charge_type, sizeof(b->charge_type));
	read_int(P("constant_charge_current"), &b->chg_current);
#undef P

	const char *us = "/sys/class/power_supply/usb/";
	read_int("/sys/class/power_supply/usb/online", &b->usb_online);
	read_int("/sys/class/power_supply/usb/voltage_now", &b->usb_volt);
	if (read_line("/sys/class/power_supply/usb/real_type", v, sizeof(v)) <= 0)
		read_line("/sys/class/power_supply/usb/type", v, sizeof(v));
	snprintf(b->usb_type, sizeof(b->usb_type), "%s", v);
	(void)us;
}

static int cmd_battery(void)
{
	struct batinfo b;
	battery_read(&b);
	char t[24];
	snprintf(t, sizeof(t), "%ld.%ldC", b.temp / 10, b.temp % 10);
	printf("capacity=%ld\n", b.capacity);
	printf("status=%s\n", b.status);
	printf("voltage=%ld\n", b.voltage);
	printf("current=%ld\n", b.current);
	printf("temp=%ld\n", b.temp);
	printf("temp_human=%s\n", t);
	printf("health=%s\n", b.health);
	printf("charge_type=%s\n", b.charge_type);
	printf("constant_charge_current=%ld\n", b.chg_current);
	printf("usb_online=%ld\n", b.usb_online);
	printf("usb_voltage=%ld\n", b.usb_volt);
	printf("usb_type=%s\n", b.usb_type);
	return 0;
}

/* ---------- thermal ---------- */

static int cmd_thermal(void)
{
	char path[256], type[64], val[32];
	long max = -100000, maxi = -1;
	int n = 0;
	for (int i = 0; i < 256; i++) {
		snprintf(path, sizeof(path),
			 "/sys/class/thermal/thermal_zone%d/temp", i);
		long t;
		if (read_int(path, &t) < 0) continue;
		snprintf(path, sizeof(path),
			 "/sys/class/thermal/thermal_zone%d/type", i);
		read_line(path, type, sizeof(type));
		fmt_temp(t, val, sizeof(val));
		printf("zone.%d=%s %s\n", i, type, val);
		n++;
		if (t > max) { max = t; maxi = i; }
	}
	if (!n) {
		fprintf(stderr, "nova-hw: no thermal zones\n");
		return 1;
	}
	char mt[24];
	fmt_temp(max, mt, sizeof(mt));
	printf("max_zone=%ld\n", maxi);
	printf("max_temp=%s\n", mt);
	return 0;
}

/* ---------- CPU frequency ---------- */

static int cmd_cpu(int argc, char **argv)
{
	const char *base = "/sys/devices/system/cpu";

	if (argc >= 1 && !strcmp(argv[0], "governor")) {
		if (argc < 2) { fprintf(stderr, "usage: nova-hw cpu governor <g>\n"); return 2; }
		int ok = 0;
		for (int c = 0; c < 8; c++) {
			char p[256];
			snprintf(p, sizeof(p), "%s/cpu%d/cpufreq/scaling_governor", base, c);
			if (exists(p) && write_str(p, argv[1]) == 0) ok++;
		}
		printf("governor=%s policies=%d\n", argv[1], ok);
		return ok ? 0 : 1;
	}
	if (argc >= 1 && (!strcmp(argv[0], "max") || !strcmp(argv[0], "maxfreq"))) {
		if (argc < 2) { fprintf(stderr, "usage: nova-hw cpu max <kHz>\n"); return 2; }
		char b[32];
		snprintf(b, sizeof(b), "%ld", strtol(argv[1], NULL, 10));
		int ok = 0;
		for (int c = 0; c < 8; c++) {
			char p[256];
			snprintf(p, sizeof(p), "%s/cpu%d/cpufreq/scaling_max_freq", base, c);
			if (exists(p) && write_str(p, b) == 0) ok++;
		}
		printf("max_freq=%s policies=%d\n", b, ok);
		return ok ? 0 : 1;
	}
	if (argc >= 1 && !strcmp(argv[0], "performance")) return cmd_cpu(2, (char *[]){ "governor", "performance" });
	if (argc >= 1 && !strcmp(argv[0], "balanced"))      return cmd_cpu(2, (char *[]){ "governor", "schedutil" });
	if (argc >= 1 && !strcmp(argv[0], "powersave"))     return cmd_cpu(2, (char *[]){ "governor", "powersave" });

	/* info: one line per policy cluster */
	int policies = 0;
	char last_aff[64] = "";
	for (int c = 0; c < 8; c++) {
		char p[256], gov[32], cur[32], mx[32], av[160], aff[64] = "";
		snprintf(p, sizeof(p), "%s/cpu%d/cpufreq/scaling_governor", base, c);
		if (read_line(p, gov, sizeof(gov)) <= 0) continue;
		snprintf(p, sizeof(p), "%s/cpu%d/cpufreq/affected_cpus", base, c);
		read_line(p, aff, sizeof(aff));
		if (last_aff[0] && !strcmp(aff, last_aff))
			continue;
		snprintf(last_aff, sizeof(last_aff), "%s", aff);
		char curp[300];
		snprintf(curp, sizeof(curp), "%s/cpu%d/cpufreq/scaling_cur_freq", base, c);
		if (read_line(curp, cur, sizeof(cur)) <= 0) snprintf(cur, sizeof(cur), "?");
		snprintf(curp, sizeof(curp), "%s/cpu%d/cpufreq/scaling_max_freq", base, c);
		if (read_line(curp, mx, sizeof(mx)) <= 0) snprintf(mx, sizeof(mx), "?");
		snprintf(curp, sizeof(curp), "%s/cpu%d/cpufreq/scaling_available_frequencies", base, c);
		read_line(curp, av, sizeof(av));
		printf("policy.%d=%s cur=%skHz max=%skHz cpus=%s\n",
		       policies++, gov, cur, mx, aff);
		printf("policy.%d.freqs=%s\n", policies - 1, av);
	}
	if (!policies) { fprintf(stderr, "nova-hw: cpufreq unavailable\n"); return 1; }
	return 0;
}

/* ---------- GPU (KGSL devfreq) ---------- */

static int cmd_gpu(int argc, char **argv)
{
	const char *d = "/sys/class/kgsl/kgsl-3d0";
	char p[256], v[160];

	if (argc >= 1 && !strcmp(argv[0], "governor")) {
		if (argc < 2) { fprintf(stderr, "usage: nova-hw gpu governor <g>\n"); return 2; }
		snprintf(p, sizeof(p), "%s/devfreq/governor", d);
		if (write_str(p, argv[1]) < 0) { fprintf(stderr, "nova-hw: gpu governor write failed\n"); return 1; }
		printf("gpu.governor=%s\n", argv[1]);
		return 0;
	}
	if (argc >= 1 && !strcmp(argv[0], "max")) {
		if (argc < 2) { fprintf(stderr, "usage: nova-hw gpu max <MHz>\n"); return 2; }
		snprintf(p, sizeof(p), "%s/devfreq/max_freq", d);
		char b[32];
		snprintf(b, sizeof(b), "%lld", (long long)strtoll(argv[1], NULL, 10) * 1000000LL);
		if (write_str(p, b) < 0) { fprintf(stderr, "nova-hw: gpu max_freq write failed\n"); return 1; }
		printf("gpu.max=%sMHz\n", argv[1]);
		return 0;
	}
	if (argc >= 1 && !strcmp(argv[0], "performance")) return cmd_gpu(2, (char *[]){ "governor", "performance" });
	if (argc >= 1 && !strcmp(argv[0], "auto"))        return cmd_gpu(2, (char *[]){ "governor", "msm-adreno-tz" });

	snprintf(p, sizeof(p), "%s/gpu_model", d);
	read_line(p, v, sizeof(v)); printf("gpu.model=%s\n", v);
	snprintf(p, sizeof(p), "%s/devfreq/cur_freq", d);
	read_line(p, v, sizeof(v)); printf("gpu.cur=%s\n", v);
	snprintf(p, sizeof(p), "%s/devfreq/max_freq", d);
	read_line(p, v, sizeof(v)); printf("gpu.max=%s\n", v);
	snprintf(p, sizeof(p), "%s/devfreq/governor", d);
	read_line(p, v, sizeof(v)); printf("gpu.governor=%s\n", v);
	snprintf(p, sizeof(p), "%s/gpu_busy_percentage", d);
	read_line(p, v, sizeof(v)); printf("gpu.busy=%s\n", v);
	snprintf(p, sizeof(p), "%s/gpu_available_frequencies", d);
	read_line(p, v, sizeof(v)); printf("gpu.freqs=%s\n", v);
	long t;
	snprintf(p, sizeof(p), "%s/temp", d);
	if (read_int(p, &t) == 0) printf("gpu.temp=%ld\n", t);
	return 0;
}

/* ---------- storage ---------- */

static void vol_line(const char *label, const char *path)
{
	struct statvfs sv;
	if (statvfs(path, &sv) != 0 || !sv.f_blocks) {
		printf("vol.%s=absent path=%s\n", label, path);
		return;
	}
	unsigned long long tot = (unsigned long long)sv.f_blocks * sv.f_frsize;
	unsigned long long fre = (unsigned long long)sv.f_bavail * sv.f_frsize;
	unsigned long long used = tot - fre;
	int pct = tot ? (int)(used * 100 / tot) : 0;
	printf("vol.%s=%lluMB/%lluMB %d%% path=%s\n",
	       label, used >> 20, tot >> 20, pct, path);
}

static int cmd_storage(void)
{
	vol_line("opt", "/opt");
	vol_line("root", "/");
	vol_line("sd", "/mnt/sdcard");
	/* block devices with sizes */
	FILE *f = fopen("/proc/partitions", "r");
	if (f) {
		char line[256];
		while (fgets(line, sizeof(line), f)) {
			char name[64];
			unsigned long long blocks;
			unsigned maj, min;
			if (sscanf(line, " %u %u %llu %63s", &maj, &min, &blocks, name) == 4) {
				if (strstr(name, "mmcblk0p87") || strstr(name, "mmcblk0p76") ||
				    strstr(name, "mmcblk1"))
					printf("blk.%s=%lluMB\n", name, (blocks * 1024) >> 20);
			}
		}
		fclose(f);
	}
	return 0;
}

/* ---------- USB ---------- */

static int cmd_usb(void)
{
	char v[160];
	char udc[200];
	if (glob_first("/sys/class/udc/*/state", udc, sizeof(udc)) == 0) {
		read_line(udc, v, sizeof(v));
		printf("udc.state=%s\n", v);
	}
	read_line("/sys/class/power_supply/usb/online", v, sizeof(v));
	printf("usb.online=%s\n", v);
	if (read_line("/sys/class/power_supply/usb/real_type", v, sizeof(v)) <= 0)
		read_line("/sys/class/power_supply/usb/type", v, sizeof(v));
	printf("usb.type=%s\n", v);
	read_line("/sys/class/power_supply/usb/voltage_now", v, sizeof(v));
	printf("usb.voltage=%s\n", v);
	/* current gadget functions */
	DIR *d = opendir("/config/usb_gadget/g1/functions");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.') continue;
			printf("usb.function=%s\n", e->d_name);
		}
		closedir(d);
	}
	return 0;
}

/* ---------- suspend / deep sleep ---------- */

static int suspend_kernel_enabled(void)
{
	char v[16];
	if (read_line("/sys/module/lpm_levels/parameters/sleep_disabled", v, sizeof(v)) <= 0)
		return 0;
	return (v[0] == 'N' || v[0] == 'n' || v[0] == '0');
}

static int cmd_sleep(int argc, char **argv)
{
	if (argc >= 1 && (!strcmp(argv[0], "on") || !strcmp(argv[0], "enable"))) {
		if (write_str("/sys/module/lpm_levels/parameters/sleep_disabled", "N") < 0) {
			fprintf(stderr, "nova-hw: cannot enable low-power modes\n");
			return 1;
		}
		state_write("deep_sleep", "1");
		printf("deep_sleep=enabled (kernel low-power modes on)\n");
		return 0;
	}
	if (argc >= 1 && (!strcmp(argv[0], "off") || !strcmp(argv[0], "disable"))) {
		write_str("/sys/module/lpm_levels/parameters/sleep_disabled", "Y");
		state_write("deep_sleep", "0");
		printf("deep_sleep=disabled\n");
		return 0;
	}
	if (argc >= 1 && !strcmp(argv[0], "now")) {
		printf("suspending... (bring a wakeup source)\n");
		fflush(stdout);
		if (write_str("/sys/power/state", "mem") < 0) {
			fprintf(stderr, "nova-hw: suspend failed: %s\n", strerror(errno));
			return 1;
		}
		printf("resumed\n");
		return 0;
	}
	if (argc >= 1 && !strcmp(argv[0], "test")) {
		/* Arm the RTC as a wakeup source, then suspend.  The QPNP RTC has
		 * no sysfs wakealarm node on this kernel, so use RTC_WKALM_SET. */
		int secs = argc >= 2 ? atoi(argv[1]) : 15;
		if (secs < 3) secs = 3;
		int fd = open("/dev/rtc0", O_RDONLY);
		if (fd < 0) fd = open("/dev/rtc", O_RDONLY);
		if (fd < 0) {
			fprintf(stderr, "nova-hw: no /dev/rtc0\n");
			return 1;
		}
		struct rtc_time tm;
		if (ioctl(fd, RTC_RD_TIME, &tm) < 0) {
			fprintf(stderr, "nova-hw: RTC_RD_TIME: %s\n", strerror(errno));
			close(fd);
			return 1;
		}
		struct tm st;
		memset(&st, 0, sizeof(st));
		st.tm_sec = tm.tm_sec; st.tm_min = tm.tm_min;
		st.tm_hour = tm.tm_hour; st.tm_mday = tm.tm_mday;
		st.tm_mon = tm.tm_mon; st.tm_year = tm.tm_year;
		time_t now = timegm(&st);
		struct rtc_wkalrm al;
		memset(&al, 0, sizeof(al));
		al.enabled = 1;
		time_t when = now + secs;
		struct tm wt;
		gmtime_r(&when, &wt);
		al.time.tm_sec = wt.tm_sec; al.time.tm_min = wt.tm_min;
		al.time.tm_hour = wt.tm_hour; al.time.tm_mday = wt.tm_mday;
		al.time.tm_mon = wt.tm_mon; al.time.tm_year = wt.tm_year;
		if (ioctl(fd, RTC_WKALM_SET, &al) < 0) {
			fprintf(stderr, "nova-hw: RTC_WKALM_SET: %s\n", strerror(errno));
			close(fd);
			return 1;
		}
		close(fd);
		printf("rtc alarm in %ds; suspending\n", secs);
		fflush(stdout);
		if (write_str("/sys/power/state", "mem") < 0) {
			fprintf(stderr, "nova-hw: suspend failed: %s\n", strerror(errno));
			if (errno == EBUSY) {
				char v[8] = "0";
				read_line("/sys/class/power_supply/usb/online", v, sizeof(v));
				if (v[0] == '1')
					fprintf(stderr,
						"hint: USB gadget is active (DWC3 outside LPM).\n"
						"      Disconnect USB (or suspend the host port) to test\n"
						"      deep sleep; PHY only enters LPM on an idle bus.\n");
			}
			return 1;
		}
		long ok = -1, fail = -1;
		read_int("/sys/power/suspend_stats/success", &ok);
		read_int("/sys/power/suspend_stats/fail", &fail);
		printf("resumed (suspend success=%ld fail=%ld)\n", ok, fail);
		return 0;
	}
	printf("kernel_low_power=%s\n", suspend_kernel_enabled() ? "on" : "off");
	char v[32];
	read_line("/sys/power/state", v, sizeof(v));
	printf("power_states=%s\n", v);
	long d = state_read("deep_sleep", 0);
	printf("ui_deep_sleep=%ld\n", d);
	long ok = -1, fail = -1;
	read_int("/sys/power/suspend_stats/success", &ok);
	read_int("/sys/power/suspend_stats/fail", &fail);
	printf("suspend.success=%ld\n", ok);
	printf("suspend.fail=%ld\n", fail);
	return 0;
}

/* ---------- display ---------- */

static int cmd_display(int argc, char **argv)
{
	const char *bl = "/sys/class/backlight/panel0-backlight/brightness";
	const char *mx = "/sys/class/backlight/panel0-backlight/max_brightness";
	if (argc >= 2 && !strcmp(argv[0], "brightness")) {
		if (write_str(bl, argv[1]) < 0) { fprintf(stderr, "nova-hw: backlight write failed\n"); return 1; }
		state_write("brightness", argv[1]);
		printf("brightness=%s\n", argv[1]);
		return 0;
	}
	if (argc >= 2 && !strcmp(argv[0], "rotation")) {
		int r = atoi(argv[1]);
		r = ((r % 360) + 360) % 360;
		if (r % 90) { fprintf(stderr, "nova-hw: rotation must be 0/90/180/270\n"); return 2; }
		char b[8];
		snprintf(b, sizeof(b), "%d", r);
		state_write("rotation", b);
		printf("rotation=%d (takes effect on next launcher start)\n", r);
		return 0;
	}
	char v[32];
	read_line(bl, v, sizeof(v)); printf("brightness=%s\n", v);
	read_line(mx, v, sizeof(v)); printf("brightness_max=%s\n", v);
	if (read_line("/sys/class/drm/card0-DSI-1/status", v, sizeof(v)) > 0)
		printf("dsi_status=%s\n", v);
	long rot = state_read("rotation", 0);
	printf("rotation=%ld\n", rot);
	return 0;
}

/* ---------- sensors / radios ---------- */

static int cmd_sensor(void)
{
	int n = 0;
	for (int i = 0; i < 16; i++) {
		char p[128], name[128];
		snprintf(p, sizeof(p), "/sys/bus/iio/devices/iio:device%d/name", i);
		if (read_line(p, name, sizeof(name)) > 0) {
			printf("iio.%d=%s\n", i, name);
			n++;
		}
	}
	char st[64] = "unknown";
	read_line("/sys/bus/msm_subsys/devices/subsys0/state", st, sizeof(st));
	printf("adsp.state=%s\n", st);
	printf("iio_count=%d\n", n);
	if (!n)
		printf("accel=unavailable gyro=unavailable light=unavailable prox=unavailable\n");
	return 0;
}

static int cmd_radio(void)
{
	const char *names[] = { "adsp", "modem", "cdsp", "venus", "ipa_fws", "a612_zap" };
	for (int i = 0; i < 6; i++) {
		char p[128], v[32];
		snprintf(p, sizeof(p), "/sys/bus/msm_subsys/devices/subsys%d/name", i);
		char nm[32] = "";
		read_line(p, nm, sizeof(nm));
		snprintf(p, sizeof(p), "/sys/bus/msm_subsys/devices/subsys%d/state", i);
		read_line(p, v, sizeof(v));
		if (nm[0]) printf("subsys.%s=%s\n", nm, v);
	}
	(void)names;
	if (exists("/dev/smdcntl8")) printf("qmi.smdcntl8=present\n");
	if (exists("/sys/class/remoteproc")) printf("remoteproc=sysfs\n");
	{
		char v[16];
		if (read_line("/sys/class/net/wlan0/operstate", v, sizeof(v)) > 0)
			printf("wlan0=%s\n", v);
	}
	return 0;
}

/* ---------- full status report ---------- */

static int cmd_status(void)
{
	char v[160];

	printf("# display\n");
	long bl, blm;
	if (read_int("/sys/class/backlight/panel0-backlight/brightness", &bl) == 0 &&
	    read_int("/sys/class/backlight/panel0-backlight/max_brightness", &blm) == 0)
		printf("backlight=%ld/%ld\n", bl, blm);
	if (read_line("/sys/class/drm/card0-DSI-1/status", v, sizeof(v)) > 0)
		printf("panel=%s\n", v);
	if (read_line("/sys/class/drm/card0-DSI-1/modes", v, sizeof(v)) > 0)
		printf("mode=%s\n", v);

	printf("# input\n");
	if (read_line("/sys/class/input/event1/device/name", v, sizeof(v)) > 0)
		printf("touch=%s\n", v);
	if (read_line("/sys/class/input/event0/device/name", v, sizeof(v)) > 0)
		printf("keys.power=%s\n", v);
	if (exists("/sys/class/input/event2"))
		printf("keys.gpio=present\n");

	printf("# battery\n");
	struct batinfo b;
	battery_read(&b);
	printf("battery=%ld%% %s %ldmV %ld.%ldC health=%s\n",
	       b.capacity, b.status, b.voltage / 1000, b.temp / 10, b.temp % 10,
	       b.health);
	printf("charger=%s %s\n", b.usb_online ? "online" : "offline",
	       b.usb_type);

	printf("# cpu\n");
	cmd_cpu(0, NULL);
	printf("# gpu\n");
	cmd_gpu(0, NULL);

	printf("# thermal\n");
	long max = -100000, t;
	for (int i = 0; i < 256; i++) {
		char p[128];
		snprintf(p, sizeof(p), "/sys/class/thermal/thermal_zone%d/temp", i);
		if (read_int(p, &t) == 0 && t > max) max = t;
	}
	if (max > -100000) {
		char ts[24];
		fmt_temp(max, ts, sizeof(ts));
		printf("max_temp=%s\n", ts);
	}

	printf("# storage\n");
	cmd_storage();
	printf("# usb\n");
	cmd_usb();
	printf("# power\n");
	cmd_sleep(0, NULL);

	printf("# radios\n");
	cmd_radio();
	cmd_sensor();
	if (exists("/sys/class/bluetooth/hci0"))
		printf("bluetooth=hci0\n");
	else
		printf("bluetooth=none\n");
	if (read_line("/sys/class/net/wlan0/operstate", v, sizeof(v)) > 0)
		printf("wifi=%s\n", v);

	printf("# leds\n");
	printf("torch=%s\n", exists("/sys/class/leds/led:torch_0") ? "available" : "none");
	printf("vibrator=%s\n", exists("/sys/class/leds/vibrator/activate") ? "available" : "none");

	printf("# camera\n");
	printf("camera_req_mgr=%s\n", exists("/dev/video0") ? "present" : "none");
	printf("camera_subdevs=%s\n", exists("/dev/v4l-subdev10") ? "present" : "none");

	printf("# fingerprint\n");
	printf("fpc1020=%s\n", exists("/sys/devices/platform/soc/soc:fpc1020") ? "probed" : "none");
	printf("# nfc\n");
	printf("nfc=%s\n", exists("/sys/bus/i2c/devices/0-0028") ? "nq-nci-present" : "absent");
	printf("ir=%s\n", exists("/sys/class/rc") ? "rc-core" : "unsupported");
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
	"nova-hw — NovaLinux hardware control\n"
	"usage: nova-hw <command> [args]\n"
	"  status                     full hardware report\n"
	"  torch on|off|<0..900>      rear torch\n"
	"  vibrate [ms]               haptic pulse (default 40)\n"
	"  battery                    battery/charger values\n"
	"  thermal                    thermal zones + max\n"
	"  cpu [info|governor G|max kHz|performance|balanced|powersave]\n"
	"  gpu [info|governor G|max MHz|performance|auto]\n"
	"  storage                    volumes and block devices\n"
	"  usb                        gadget state and charger type\n"
	"  sleep [status|on|off|now|test [s]]  kernel low-power modes / suspend\n"
	"  display [brightness N|rotation 0|90|180|270]\n"
	"  sensor                     IIO sensors + ADSP state\n"
	"  radio                      modem/subsystem state\n");
}

int main(int argc, char **argv)
{
	if (argc < 2) { usage(); return 2; }
	const char *c = argv[1];
	int n = argc - 2;
	char **a = argv + 2;
	if (!strcmp(c, "status"))                    return cmd_status();
	if (!strcmp(c, "torch"))                     return cmd_torch(n, a);
	if (!strcmp(c, "vibrate") || !strcmp(c, "vib")) return cmd_vibrate(n, a);
	if (!strcmp(c, "battery") || !strcmp(c, "bat")) return cmd_battery();
	if (!strcmp(c, "thermal") || !strcmp(c, "temp")) return cmd_thermal();
	if (!strcmp(c, "cpu"))                       return cmd_cpu(n, a);
	if (!strcmp(c, "gpu"))                       return cmd_gpu(n, a);
	if (!strcmp(c, "storage") || !strcmp(c, "df")) return cmd_storage();
	if (!strcmp(c, "usb"))                       return cmd_usb();
	if (!strcmp(c, "sleep"))                     return cmd_sleep(n, a);
	if (!strcmp(c, "display") || !strcmp(c, "screen")) return cmd_display(n, a);
	if (!strcmp(c, "sensor") || !strcmp(c, "sensors")) return cmd_sensor();
	if (!strcmp(c, "radio"))                     return cmd_radio();
	if (!strcmp(c, "help") || !strcmp(c, "-h") || !strcmp(c, "--help")) { usage(); return 0; }
	usage();
	return 2;
}
