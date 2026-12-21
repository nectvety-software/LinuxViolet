/* ai_tools.c - see ai_tools.h */
#include "ai_tools.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---------- small helpers ---------- */

static int read_file_cap(const char *path, char *buf, int cap)
{
	if (cap <= 0)
		return -1;
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	int n = 0;
	while (n < cap - 1) {
		ssize_t r = read(fd, buf + n, (size_t)(cap - 1 - n));
		if (r < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (r == 0)
			break;
		n += (int)r;
	}
	close(fd);
	buf[n] = 0;
	/* strip trailing whitespace / NULs */
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
			 buf[n - 1] == ' ' || buf[n - 1] == '\t' ||
			 buf[n - 1] == 0))
		buf[--n] = 0;
	return n;
}

static int read_int_path(const char *path, int def)
{
	char b[64];
	if (read_file_cap(path, b, sizeof(b)) <= 0)
		return def;
	char *e = NULL;
	long v = strtol(b, &e, 10);
	if (e == b)
		return def;
	return (int)v;
}

static const char *arg_str(const struct aj_val *args, const char *key, const char *def)
{
	const char *s = aj_str(aj_obj_get(args, key));
	return s ? s : def;
}

static long long arg_int(const struct aj_val *args, const char *key, long long def)
{
	struct aj_val *v = aj_obj_get(args, key);
	return v ? aj_int(v, def) : def;
}

static void trim_inplace(char *s)
{
	int n = (int)strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	char *p = s;
	while (*p && isspace((unsigned char)*p))
		p++;
	if (p != s)
		memmove(s, p, strlen(p) + 1);
}

static const char *vi_batt_status(const char *st)
{
	if (!strcmp(st, "Charging"))
		return "đang sạc";
	if (!strcmp(st, "Discharging"))
		return "đang dùng pin";
	if (!strcmp(st, "Full"))
		return "đã đầy";
	if (!strcmp(st, "Not charging"))
		return "không sạc";
	return st[0] ? st : "không rõ";
}

static int battery_line(struct aj_buf *out)
{
	int cap = read_int_path("/sys/class/power_supply/battery/capacity", -1);
	char st[40] = "";
	read_file_cap("/sys/class/power_supply/battery/status", st, sizeof(st));
	int temp = read_int_path("/sys/class/power_supply/battery/temp", 0);
	int volt = read_int_path("/sys/class/power_supply/battery/voltage_now", 0);
	if (cap < 0) {
		aj_b_puts(out, "Không đọc được thông tin pin.");
		return -1;
	}
	aj_b_printf(out, "Pin: %d%% (%s)", cap, vi_batt_status(st));
	if (temp) {
		int t = temp < 0 ? -temp : temp;
		aj_b_printf(out, ", nhiệt độ %d.%d°C", temp / 10, t % 10);
	}
	if (volt > 1000)
		aj_b_printf(out, ", %.2f V", (double)volt / 1000000.0);
	return 0;
}

/* ---------- tool: battery ---------- */

static int t_battery(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	int rc = battery_line(out);
	if (rc == 0)
		aj_b_putc(out, '.');
	return rc;
}

/* ---------- tool: device_info ---------- */

static void fmt_size_mb(struct aj_buf *out, double mb)
{
	if (mb >= 1024.0)
		aj_b_printf(out, "%.1f GB", mb / 1024.0);
	else
		aj_b_printf(out, "%.0f MB", mb);
}

static int t_device_info(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	char model[128] = "";
	if (read_file_cap("/proc/device-tree/model", model, sizeof(model)) <= 0)
		snprintf(model, sizeof(model), "không rõ");
	struct utsname un;
	memset(&un, 0, sizeof(un));
	uname(&un);
	aj_b_printf(out, "Thiết bị: %s\n", model);
	aj_b_printf(out, "Hệ điều hành: NovaLinux, nhân %s %s\n", un.sysname,
		    un.release);
	aj_b_printf(out, "Máy: %s\n", un.nodename);
	/* uptime */
	{
		FILE *f = fopen("/proc/uptime", "r");
		double up = 0;
		if (f) {
			if (fscanf(f, "%lf", &up) != 1)
				up = 0;
			fclose(f);
		}
		int s = (int)up;
		aj_b_printf(out, "Thời gian hoạt động: %dh %02dm\n", s / 3600,
			    (s % 3600) / 60);
	}
	aj_b_printf(out, "CPU: %ld nhân\n", sysconf(_SC_NPROCESSORS_ONLN));
	/* memory */
	{
		FILE *f = fopen("/proc/meminfo", "r");
		char line[160];
		double total = 0, avail = 0;
		if (f) {
			while (fgets(line, sizeof(line), f)) {
				unsigned long kb = 0;
				if (sscanf(line, "MemTotal: %lu kB", &kb) == 1)
					total = kb / 1024.0;
				else if (sscanf(line, "MemAvailable: %lu kB", &kb) == 1)
					avail = kb / 1024.0;
			}
			fclose(f);
		}
		aj_b_puts(out, "Bộ nhớ: ");
		fmt_size_mb(out, total);
		aj_b_puts(out, " (còn trống ");
		fmt_size_mb(out, avail);
		aj_b_puts(out, ")\n");
	}
	/* storage */
	{
		struct statvfs sv;
		if (statvfs("/opt", &sv) == 0) {
			double total = (double)sv.f_blocks * sv.f_frsize / (1024.0 * 1024.0);
			double avail = (double)sv.f_bavail * sv.f_frsize / (1024.0 * 1024.0);
			aj_b_puts(out, "Lưu trữ /opt: còn trống ");
			fmt_size_mb(out, avail);
			aj_b_puts(out, " / tổng ");
			fmt_size_mb(out, total);
			aj_b_putc(out, '\n');
		}
	}
	battery_line(out);
	aj_b_putc(out, '\n');
	return 0;
}

/* ---------- tool: wifi_status ---------- */

static int t_wifi_status(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	struct aj_buf raw;
	aj_b_init(&raw);
	ai_tool_run_cmd("/usr/sbin/iw dev 2>&1 | head -40; echo '#IF'; "
			"/sbin/ifconfig wlan0 2>&1 | head -12",
			&raw, 4000);
	const char *txt = raw.s ? raw.s : "";
	char ssid[96] = "", sig[48] = "", ip[64] = "";
	int have_if = strstr(txt, "Interface wlan0") != NULL;
	const char *p = strstr(txt, "ssid ");
	if (p) {
		p += 5;
		const char *e = strchr(p, '\n');
		size_t n = e ? (size_t)(e - p) : strlen(p);
		if (n >= sizeof(ssid))
			n = sizeof(ssid) - 1;
		memcpy(ssid, p, n);
		ssid[n] = 0;
		trim_inplace(ssid);
	}
	p = strstr(txt, "signal:");
	if (p) {
		p += 7;
		const char *e = strchr(p, '\n');
		size_t n = e ? (size_t)(e - p) : strlen(p);
		if (n >= sizeof(sig))
			n = sizeof(sig) - 1;
		memcpy(sig, p, n);
		sig[n] = 0;
		trim_inplace(sig);
	}
	p = strstr(txt, "inet addr:");
	if (!p)
		p = strstr(txt, "inet 192.");
	if (p) {
		p = strchr(p, ':');
		if (p)
			p++;
		else
			p = strstr(txt, "inet 192.") + 5;
		sscanf(p, "%63s", ip);
	}
	if (ssid[0]) {
		aj_b_printf(out, "Wi-Fi wlan0: đã kết nối mạng \"%s\"", ssid);
		if (sig[0])
			aj_b_printf(out, ", tín hiệu %s", sig);
		if (ip[0])
			aj_b_printf(out, ", IP %s", ip);
		aj_b_putc(out, '.');
	} else if (have_if) {
		aj_b_puts(out, "Wi-Fi wlan0 đang bật nhưng chưa kết nối mạng nào.");
	} else if (ip[0]) {
		aj_b_printf(out, "wlan0 có địa chỉ IP %s nhưng chưa rõ SSID.", ip);
	} else {
		aj_b_puts(out, "Chưa kết nối Wi-Fi (không thấy wlan0 hoặc wlan0 chưa bật).");
	}
	aj_b_free(&raw);
	return 0;
}

/* ---------- tool: bluetooth_status ---------- */

static int t_bluetooth_status(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	DIR *d = opendir("/sys/class/bluetooth");
	int n = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d))) {
			if (strncmp(de->d_name, "hci", 3) != 0)
				continue;
			char path[128], addr[40] = "";
			snprintf(path, sizeof(path),
				 "/sys/class/bluetooth/%s/address", de->d_name);
			read_file_cap(path, addr, sizeof(addr));
			if (n == 0)
				aj_b_puts(out, "Bluetooth: ");
			else
				aj_b_puts(out, ", ");
			if (addr[0])
				aj_b_printf(out, "%s (%s)", de->d_name, addr);
			else
				aj_b_puts(out, de->d_name);
			n++;
		}
		closedir(d);
	}
	if (n == 0)
		aj_b_puts(out, "Không phát hiện bộ thu phát Bluetooth nào (chưa có hciN trong /sys/class/bluetooth).");
	else
		aj_b_puts(out, ". Dùng bluetoothctl để quét thiết bị.");
	return 0;
}

/* ---------- tool: usb_devices ---------- */

static int t_usb_devices(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	DIR *d = opendir("/sys/bus/usb/devices");
	int n = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d))) {
			if (de->d_name[0] == '.')
				continue;
			char p[200], vend[16] = "", prod[16] = "";
			snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/idVendor",
				 de->d_name);
			if (read_file_cap(p, vend, sizeof(vend)) <= 0)
				continue;
			snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/idProduct",
				 de->d_name);
			read_file_cap(p, prod, sizeof(prod));
			char product[80] = "", manu[80] = "";
			snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/product",
				 de->d_name);
			read_file_cap(p, product, sizeof(product));
			snprintf(p, sizeof(p), "/sys/bus/usb/devices/%s/manufacturer",
				 de->d_name);
			read_file_cap(p, manu, sizeof(manu));
			aj_b_printf(out, "- %s: %s:%s", de->d_name, vend, prod);
			if (product[0])
				aj_b_printf(out, " %s", product);
			if (manu[0])
				aj_b_printf(out, " (%s)", manu);
			aj_b_putc(out, '\n');
			n++;
		}
		closedir(d);
	}
	if (n == 0)
		aj_b_puts(out, "Không có thiết bị USB nào (sysfs /sys/bus/usb/devices trống).");
	return 0;
}

/* ---------- tool: list_dir ---------- */

static int t_list_dir(const struct aj_val *args, struct aj_buf *out)
{
	const char *path = arg_str(args, "path", "/");
	if (!path[0])
		path = "/";
	DIR *d = opendir(path);
	if (!d) {
		aj_b_printf(out, "Không mở được thư mục %s: %s", path,
			    strerror(errno));
		return -1;
	}
	aj_b_printf(out, "Thư mục %s:\n", path);
	struct dirent *de;
	int n = 0, shown = 0;
	while ((de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		n++;
		if (shown >= 100)
			continue;
		char p[600];
		snprintf(p, sizeof(p), "%s/%s", path, de->d_name);
		struct stat st;
		if (lstat(p, &st) == 0) {
			if (S_ISDIR(st.st_mode))
				aj_b_printf(out, "d %s/\n", de->d_name);
			else if (S_ISLNK(st.st_mode))
				aj_b_printf(out, "l %s\n", de->d_name);
			else
				aj_b_printf(out, "f %s (%lld B)\n", de->d_name,
					    (long long)st.st_size);
		} else {
			aj_b_printf(out, "? %s\n", de->d_name);
		}
		shown++;
	}
	closedir(d);
	if (n == 0)
		aj_b_puts(out, "(trống)");
	else if (n > shown)
		aj_b_printf(out, "… còn %d mục nữa", n - shown);
	return 0;
}

/* ---------- tool: read_file ---------- */

static int t_read_file(const struct aj_val *args, struct aj_buf *out)
{
	const char *path = arg_str(args, "path", "");
	if (!path[0]) {
		aj_b_puts(out, "Thiếu tham số path.");
		return -1;
	}
	long long cap = arg_int(args, "max_bytes", 3000);
	if (cap < 256)
		cap = 256;
	if (cap > 16000)
		cap = 16000;
	struct stat st;
	if (stat(path, &st) != 0) {
		aj_b_printf(out, "Không tìm thấy tệp %s: %s", path, strerror(errno));
		return -1;
	}
	if (S_ISDIR(st.st_mode)) {
		aj_b_printf(out, "%s là thư mục, hãy dùng list_dir.", path);
		return -1;
	}
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		aj_b_printf(out, "Không đọc được %s: %s", path, strerror(errno));
		return -1;
	}
	char *buf = (char *)malloc((size_t)cap + 1);
	if (!buf) {
		close(fd);
		aj_b_puts(out, "Hết bộ nhớ.");
		return -1;
	}
	int n = 0;
	while (n < (int)cap) {
		ssize_t r = read(fd, buf + n, (size_t)(cap - n));
		if (r <= 0) {
			if (r < 0 && errno == EINTR)
				continue;
			break;
		}
		n += (int)r;
	}
	close(fd);
	buf[n] = 0;
	aj_b_printf(out, "Nội dung %s (%lld byte):\n", path,
		    (long long)st.st_size);
	aj_b_putn(out, buf, (size_t)n);
	if (st.st_size > n)
		aj_b_printf(out, "\n… (đã lược bớt, tệp dài %lld byte)",
			    (long long)st.st_size);
	free(buf);
	return 0;
}

/* ---------- tool: write_file (confirm) ---------- */

static int path_allowed_for_write(const char *p)
{
	static const char *ok[] = { "/opt/state/", "/tmp/", "/root/" };
	for (unsigned i = 0; i < sizeof(ok) / sizeof(ok[0]); i++)
		if (!strncmp(p, ok[i], strlen(ok[i])))
			return 1;
	return 0;
}

static int t_write_file(const struct aj_val *args, struct aj_buf *out)
{
	const char *path = arg_str(args, "path", "");
	const char *content = arg_str(args, "content", "");
	if (!path[0]) {
		aj_b_puts(out, "Thiếu tham số path.");
		return -1;
	}
	if (path[0] != '/' || strstr(path, "..") || !path_allowed_for_write(path)) {
		aj_b_puts(out, "Vì an toàn chỉ được ghi vào /opt/state/, /tmp/ hoặc /root/.");
		return -1;
	}
	FILE *f = fopen(path, "w");
	if (!f) {
		aj_b_printf(out, "Không ghi được %s: %s", path, strerror(errno));
		return -1;
	}
	size_t n = strlen(content);
	if (n)
		fwrite(content, 1, n, f);
	fclose(f);
	aj_b_printf(out, "Đã ghi %lu byte vào %s.", (unsigned long)n, path);
	return 0;
}

/* ---------- command runner ---------- */

int ai_tool_run_cmd(const char *cmd, struct aj_buf *out, int timeout_ms)
{
	int pfd[2];
	if (pipe(pfd) != 0)
		return -2;
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return -2;
	}
	if (pid == 0) {
		/* child */
		close(pfd[0]);
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close(pfd[1]);
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, 0);
			close(devnull);
		}
		signal(SIGPIPE, SIG_DFL);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	close(pfd[1]);
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	long long deadline = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 +
			     (timeout_ms > 0 ? timeout_ms : 8000);
	int timed_out = 0;
	size_t total = 0;
	const size_t max_cap = 8192;
	int status = -1;
	for (;;) {
		struct pollfd pf = { pfd[0], POLLIN, 0 };
		clock_gettime(CLOCK_MONOTONIC, &ts);
		long long now = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
		int left = (int)(deadline - now);
		if (left <= 0) {
			timed_out = 1;
			break;
		}
		int pr = poll(&pf, 1, left > 200 ? 200 : left);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0) {
			/* still running: check if the child exited (no pipe EOF
			 * until grand-children close it, so poll for exit too) */
			int st = 0;
			pid_t w = waitpid(pid, &st, WNOHANG);
			if (w == pid) {
				status = st;
				/* drain quickly then stop */
				deadline = 0;
				for (;;) {
					pr = poll(&pf, 1, 0);
					if (pr <= 0)
						break;
					char tmp[1024];
					ssize_t r = read(pfd[0], tmp, sizeof(tmp));
					if (r <= 0)
						break;
					if (total < max_cap) {
						size_t take = (size_t)r;
						if (total + take > max_cap)
							take = max_cap - total;
						aj_b_putn(out, tmp, take);
						total += take;
					}
				}
				break;
			}
			continue;
		}
		char tmp[1024];
		ssize_t r = read(pfd[0], tmp, sizeof(tmp));
		if (r <= 0) {
			if (r < 0 && errno == EINTR)
				continue;
			break;
		}
		if (total < max_cap) {
			size_t take = (size_t)r;
			if (total + take > max_cap)
				take = max_cap - total;
			aj_b_putn(out, tmp, take);
			total += take;
		}
	}
	close(pfd[0]);
	if (timed_out) {
		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
		return -1;
	}
	if (status < 0) {
		int st = 0;
		pid_t w = 0;
		for (int i = 0; i < 50; i++) {
			w = waitpid(pid, &st, WNOHANG);
			if (w == pid)
				break;
			usleep(10000);
		}
		if (w == pid) {
			status = st;
		} else {
			kill(pid, SIGKILL);
			waitpid(pid, &st, 0);
			status = st;
		}
	}
	if (WIFEXITED(status))
		return WEXITSTATUS(status);
	if (WIFSIGNALED(status))
		return 128 + WTERMSIG(status);
	return -1;
}

/* ---------- tool: exec (confirm) ---------- */

static int t_exec(const struct aj_val *args, struct aj_buf *out)
{
	const char *cmd = arg_str(args, "command", "");
	if (!cmd[0]) {
		aj_b_puts(out, "Thiếu tham số command.");
		return -1;
	}
	long long tmo = arg_int(args, "timeout_ms", 8000);
	if (tmo < 500)
		tmo = 500;
	if (tmo > 30000)
		tmo = 30000;
	struct aj_buf raw;
	aj_b_init(&raw);
	int rc = ai_tool_run_cmd(cmd, &raw, (int)tmo);
	const char *txt = raw.s ? raw.s : "";
	size_t n = strlen(txt);
	const size_t cap = 3000;
	if (n > cap)
		n = cap;
	if (n)
		aj_b_putn(out, txt, n);
	if (strlen(txt) > cap)
		aj_b_puts(out, "\n… (đã lược bớt đầu ra)");
	if (rc == -1)
		aj_b_printf(out, "\n[Hết thời gian chờ sau %lld ms]", tmo);
	else if (rc == -2)
		aj_b_puts(out, "\n[Không chạy được lệnh]");
	else if (!n)
		aj_b_printf(out, "(không có đầu ra)\n[Mã thoát: %d]", rc);
	else
		aj_b_printf(out, "\n[Mã thoát: %d]", rc);
	aj_b_free(&raw);
	return rc == 0 ? 0 : -1;
}

/* ---------- tool: apps ---------- */

static const char *const BUILTIN_APPS[] = {
	"phone", "messages", "camera", "gallery", "calendar", "weather",
	"iot", "browser", "settings", "files", "wallpaper",
	"music", "recents", "ai",
};

static int t_apps(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	aj_b_puts(out, "Ứng dụng đã cài (/opt/apps):\n");
	DIR *d = opendir("/opt/apps");
	int n = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d))) {
			if (de->d_name[0] == '.')
				continue;
			char p[400], name[120] = "";
			snprintf(p, sizeof(p), "/opt/apps/%s/app.conf", de->d_name);
			FILE *f = fopen(p, "r");
			if (f) {
				char line[200];
				while (fgets(line, sizeof(line), f)) {
					if (!strncmp(line, "NAME=", 5)) {
						snprintf(name, sizeof(name), "%s", line + 5);
						trim_inplace(name);
					}
				}
				fclose(f);
			}
			aj_b_printf(out, "- %s: %s\n", de->d_name,
				    name[0] ? name : de->d_name);
			n++;
		}
		closedir(d);
	}
	if (n == 0)
		aj_b_puts(out, "(trống)\n");
	aj_b_puts(out, "Ứng dụng hệ thống: ");
	for (unsigned i = 0; i < sizeof(BUILTIN_APPS) / sizeof(BUILTIN_APPS[0]); i++)
		aj_b_printf(out, "%s%s", i ? ", " : "", BUILTIN_APPS[i]);
	aj_b_putc(out, '\n');
	return 0;
}

/* ---------- tool: settings ---------- */

static int t_settings(const struct aj_val *args, struct aj_buf *out)
{
	const char *action = arg_str(args, "action", "get");
	const char *key = arg_str(args, "key", "");
	const char *value = arg_str(args, "value", "");
	if (!key[0]) {
		aj_b_puts(out, "Thiếu tham số key. Khóa hợp lệ: brightness, theme, rotation, font_scale, ai_endpoint.");
		return -1;
	}
	if (!strcmp(action, "get")) {
		if (!strcmp(key, "brightness")) {
			int raw = read_int_path("/opt/state/brightness", -1);
			if (raw < 0)
				aj_b_puts(out, "brightness = (chưa đặt)");
			else
				aj_b_printf(out, "brightness = %d%% (%d/4095)", raw * 100 / 4095, raw);
		} else if (!strcmp(key, "theme")) {
			char b[32] = "dark";
			read_file_cap("/opt/state/theme", b, sizeof(b));
			aj_b_printf(out, "theme = %s", b[0] ? b : "dark");
		} else if (!strcmp(key, "rotation")) {
			aj_b_printf(out, "rotation = %d", read_int_path("/opt/state/rotation", 0));
		} else if (!strcmp(key, "font_scale")) {
			aj_b_printf(out, "font_scale = %d%%", read_int_path("/opt/state/font_scale", 100));
		} else if (!strcmp(key, "ai_endpoint")) {
			char b[80] = "127.0.0.1:8080";
			read_file_cap("/opt/state/ai_endpoint", b, sizeof(b));
			aj_b_printf(out, "ai_endpoint = %s", b[0] ? b : "127.0.0.1:8080");
		} else {
			aj_b_printf(out, "Không hỗ trợ khóa %s.", key);
			return -1;
		}
		return 0;
	}
	if (strcmp(action, "set")) {
		aj_b_puts(out, "action chỉ nhận get hoặc set.");
		return -1;
	}
	if (!strcmp(key, "brightness")) {
		int pct = atoi(value);
		if (pct < 0)
			pct = 0;
		if (pct > 100)
			pct = 100;
		int raw = pct * 4095 / 100;
		char cmd[96];
		snprintf(cmd, sizeof(cmd), "/usr/bin/nova-hw brightness %d", raw);
		struct aj_buf r;
		aj_b_init(&r);
		int rc = ai_tool_run_cmd(cmd, &r, 4000);
		aj_b_free(&r);
		if (rc != 0) {
			aj_b_puts(out, "Không đặt được độ sáng.");
			return -1;
		}
		aj_b_printf(out, "Đã đặt brightness = %d%% (%d/4095).", pct, raw);
		return 0;
	}
	if (!strcmp(key, "theme")) {
		if (strcmp(value, "dark") && strcmp(value, "light")) {
			aj_b_puts(out, "theme chỉ nhận dark hoặc light.");
			return -1;
		}
		FILE *f = fopen("/opt/state/theme", "w");
		if (!f) {
			aj_b_puts(out, "Không ghi được /opt/state/theme.");
			return -1;
		}
		fprintf(f, "%s\n", value);
		fclose(f);
		aj_b_printf(out, "Đã đặt theme = %s.", value);
		return 0;
	}
	if (!strcmp(key, "font_scale")) {
		int pct = atoi(value);
		if (pct < 70)
			pct = 70;
		if (pct > 200)
			pct = 200;
		FILE *f = fopen("/opt/state/font_scale", "w");
		if (!f) {
			aj_b_puts(out, "Không ghi được /opt/state/font_scale.");
			return -1;
		}
		fprintf(f, "%d\n", pct);
		fclose(f);
		aj_b_printf(out, "Đã đặt font_scale = %d%%.", pct);
		return 0;
	}
	aj_b_printf(out, "Không đặt được khóa %s (chỉ đặt được brightness, theme, font_scale).", key);
	return -1;
}

/* ---------- tool: iot_devices ---------- */

static int t_iot_devices(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	char b[2096];
	int n = read_file_cap("/opt/state/iot_devices", b, sizeof(b));
	if (n <= 0) {
		aj_b_puts(out, "Chưa có thiết bị IoT nào được lưu trong /opt/state/iot_devices (mở ứng dụng IoT để quét Wi-Fi/BLE/USB).");
		return 0;
	}
	aj_b_puts(out, "Thiết bị IoT đã lưu (/opt/state/iot_devices):\n");
	aj_b_puts(out, b);
	return 0;
}

/* ---------- tool: datetime ---------- */

static int t_datetime(const struct aj_val *args, struct aj_buf *out)
{
	(void)args;
	static const char *WD[] = { "Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư",
				    "Thứ năm", "Thứ sáu", "Thứ bảy" };
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	aj_b_printf(out, "%s, %02d/%02d/%04d, %02d:%02d:%02d", WD[tm.tm_wday],
		    tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900, tm.tm_hour,
		    tm.tm_min, tm.tm_sec);
	return 0;
}

/* ---------- tool: flash_image (confirm) ---------- */

static int safe_image_path(const char *p)
{
	if (strncmp(p, "/opt/state/", 11) != 0 && strncmp(p, "/tmp/", 5) != 0)
		return 0;
	for (const char *c = p; *c; c++) {
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
		      (*c >= '0' && *c <= '9') || *c == '/' || *c == '.' ||
		      *c == '_' || *c == '-'))
			return 0;
	}
	return 1;
}

static int t_flash_image(const struct aj_val *args, struct aj_buf *out)
{
	const char *img = arg_str(args, "image", "");
	const char *part = arg_str(args, "partition", "");
	const char *want = arg_str(args, "sha256", "");
	if (!img[0] || !want[0] ||
	    (strcmp(part, "boot") && strcmp(part, "recovery"))) {
		aj_b_puts(out, "Cần image, sha256 và partition=boot|recovery.");
		return -1;
	}
	if (!safe_image_path(img)) {
		aj_b_puts(out, "Ảnh phải nằm trong /opt/state/ hoặc /tmp/ với ký tự [A-Za-z0-9._/-].");
		return -1;
	}
	if (strlen(want) != 64) {
		aj_b_puts(out, "sha256 phải là 64 ký tự hex thường.");
		return -1;
	}
	for (const char *c = want; *c; c++) {
		if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'))) {
			aj_b_puts(out, "sha256 phải là 64 ký tự hex thường.");
			return -1;
		}
	}

	char cmd[768];
	struct aj_buf raw;
	aj_b_init(&raw);
	snprintf(cmd, sizeof(cmd), "sha256sum '%s' | cut -d' ' -f1", img);
	if (ai_tool_run_cmd(cmd, &raw, 8000) != 0) {
		aj_b_puts(out, "Không đọc được ảnh.");
		aj_b_free(&raw);
		return -1;
	}
	if (strncmp(raw.s ? raw.s : "", want, 64) != 0) {
		aj_b_printf(out, "SHA-256 không khớp (ảnh: %.64s).", raw.s ? raw.s : "?");
		aj_b_free(&raw);
		return -1;
	}
	aj_b_free(&raw);
	aj_b_init(&raw);
	snprintf(cmd, sizeof(cmd), "gptnames | awk '$1==\"%s\"{print $2; exit}'", part);
	ai_tool_run_cmd(cmd, &raw, 5000);
	int pn = atoi(raw.s ? raw.s : "");
	if (pn <= 0) {
		aj_b_printf(out, "Không thấy phân vùng %s.", part);
		aj_b_free(&raw);
		return -1;
	}
	aj_b_free(&raw);
	aj_b_init(&raw);
	snprintf(cmd, sizeof(cmd),
		 "dd if='%s' of=/dev/mmcblk0p%d bs=1M conv=fsync 2>/dev/null && "
		 "sync && head -c $(stat -c %%s '%s') /dev/mmcblk0p%d | sha256sum | cut -d' ' -f1",
		 img, pn, img, pn);
	int rc = ai_tool_run_cmd(cmd, &raw, 120000);
	const char *got = raw.s ? raw.s : "";
	if (rc != 0 || strncmp(got, want, 64) != 0) {
		aj_b_printf(out, "Nạp thất bại hoặc đọc lại không khớp (rc=%d, %.64s).", rc, got);
		aj_b_free(&raw);
		return -1;
	}
	aj_b_printf(out, "Đã nạp và xác minh %s vào /dev/mmcblk0p%d (sha256 %.64s).",
		    img, pn, want);
	aj_b_free(&raw);
	return 0;
}

/* ---------- registry ---------- */

static const struct ai_tool TOOLS[] = {
	{ "battery", "Xem mức pin, trạng thái sạc và nhiệt độ pin của thiết bị.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Xem pin", t_battery },
	{ "device_info",
	  "Xem thông tin thiết bị: model, hệ điều hành, thời gian hoạt động, CPU, bộ nhớ, lưu trữ, pin.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Thông tin thiết bị",
	  t_device_info },
	{ "wifi_status", "Xem trạng thái Wi-Fi: tên mạng đang kết nối, tín hiệu, địa chỉ IP.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Xem Wi-Fi",
	  t_wifi_status },
	{ "bluetooth_status", "Xem bộ thu phát Bluetooth của thiết bị.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Xem Bluetooth",
	  t_bluetooth_status },
	{ "usb_devices", "Liệt kê các thiết bị USB đang cắm.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Liệt kê USB",
	  t_usb_devices },
	{ "list_dir", "Liệt kê nội dung một thư mục trên thiết bị.",
	  "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"Đường dẫn thư mục, ví dụ /opt/state\"}},\"required\":[\"path\"]}",
	  0, "Liệt kê thư mục", t_list_dir },
	{ "read_file", "Đọc nội dung một tệp văn bản trên thiết bị.",
	  "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"Đường dẫn tệp\"},\"max_bytes\":{\"type\":\"integer\",\"description\":\"Số byte tối đa (mặc định 3000)\"}},\"required\":[\"path\"]}",
	  0, "Đọc tệp", t_read_file },
	{ "write_file",
	  "Ghi nội dung vào một tệp trong /opt/state/, /tmp/ hoặc /root/. Cần người dùng xác nhận.",
	  "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"Đường dẫn tệp\"},\"content\":{\"type\":\"string\",\"description\":\"Nội dung cần ghi\"}},\"required\":[\"path\",\"content\"]}",
	  1, "Ghi tệp", t_write_file },
	{ "exec",
	  "Chạy một lệnh shell trên thiết bị và trả về đầu ra. Cần người dùng xác nhận.",
	  "{\"type\":\"object\",\"properties\":{\"command\":{\"type\":\"string\",\"description\":\"Lệnh shell, ví dụ uname -a\"},\"timeout_ms\":{\"type\":\"integer\",\"description\":\"Thời gian chờ tối đa tính bằng ms (mặc định 8000)\"}},\"required\":[\"command\"]}",
	  1, "Chạy lệnh shell", t_exec },
	{ "flash_image",
	  "Ghi ảnh ROM vào phân vùng boot/recovery và đọc lại xác minh. Cần người dùng xác nhận; bắt buộc sha256.",
	  "{\"type\":\"object\",\"properties\":{\"image\":{\"type\":\"string\",\"description\":\"Ảnh trong /opt/state/ hoặc /tmp/\"},\"partition\":{\"type\":\"string\",\"enum\":[\"boot\",\"recovery\"]},\"sha256\":{\"type\":\"string\",\"description\":\"SHA-256 mong đợi (64 hex thường)\"}},\"required\":[\"image\",\"partition\",\"sha256\"]}",
	  1, "Nạp ảnh ROM", t_flash_image },
	{ "apps", "Liệt kê ứng dụng đã cài và ứng dụng hệ thống của NovaLinux.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Liệt kê ứng dụng",
	  t_apps },
	{ "settings",
	  "Đọc hoặc đổi cài đặt hệ thống: brightness (0-100), theme (dark/light), rotation, font_scale (70-200), ai_endpoint.",
	  "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"get\",\"set\"],\"description\":\"get để xem, set để đổi\"},\"key\":{\"type\":\"string\",\"enum\":[\"brightness\",\"theme\",\"rotation\",\"font_scale\",\"ai_endpoint\"]},\"value\":{\"type\":\"string\",\"description\":\"Giá trị mới khi action=set\"}},\"required\":[\"action\",\"key\"]}",
	  0, "Cài đặt hệ thống", t_settings },
	{ "iot_devices", "Xem danh sách thiết bị IoT (ESP32...) đã lưu trong ứng dụng IoT.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Thiết bị IoT",
	  t_iot_devices },
	{ "datetime", "Xem ngày giờ hiện tại của thiết bị.",
	  "{\"type\":\"object\",\"properties\":{}}", 0, "Ngày giờ", t_datetime },
};

int ai_tool_count(void)
{
	return (int)(sizeof(TOOLS) / sizeof(TOOLS[0]));
}

const struct ai_tool *ai_tool_at(int i)
{
	if (i < 0 || i >= ai_tool_count())
		return NULL;
	return &TOOLS[i];
}

const struct ai_tool *ai_tool_find(const char *name)
{
	if (!name)
		return NULL;
	for (int i = 0; i < ai_tool_count(); i++)
		if (!strcmp(TOOLS[i].name, name))
			return &TOOLS[i];
	return NULL;
}

int ai_tool_needs_confirm(const char *name)
{
	const struct ai_tool *t = ai_tool_find(name);
	return t ? t->confirm : 0;
}

int ai_tool_call(const char *name, const char *args_json, struct aj_buf *out)
{
	const struct ai_tool *t = ai_tool_find(name);
	if (!t) {
		aj_b_printf(out, "Không có công cụ tên \"%s\".", name ? name : "");
		return -1;
	}
	struct aj_arena a;
	aj_arena_init(&a);
	struct aj_val *args = NULL;
	if (args_json) {
		const char *p = args_json;
		while (*p && isspace((unsigned char)*p))
			p++;
		if (*p) {
			args = aj_parse(&a, p, strlen(p), NULL, 0);
			if (args && args->type != AJ_OBJ) {
				/* tolerate a JSON string holding an object */
				if (args->type == AJ_STR) {
					struct aj_val *inner = aj_parse(
						&a, args->str, args->slen, NULL, 0);
					args = (inner && inner->type == AJ_OBJ) ? inner : NULL;
				} else {
					args = NULL;
				}
			}
		}
	}
	int rc = t->fn(args, out);
	aj_arena_free(&a);
	if (rc != 0 && (!out->s || !out->len))
		aj_b_puts(out, "Công cụ báo lỗi.");
	return rc;
}

void ai_tools_mcp_list(struct aj_buf *out)
{
	aj_b_putc(out, '[');
	for (int i = 0; i < ai_tool_count(); i++) {
		const struct ai_tool *t = &TOOLS[i];
		if (i)
			aj_b_putc(out, ',');
		aj_b_puts(out, "{\"name\":");
		aj_b_jstr(out, t->name);
		aj_b_puts(out, ",\"description\":");
		aj_b_jstr(out, t->desc);
		aj_b_puts(out, ",\"inputSchema\":");
		aj_b_puts(out, t->schema);
		aj_b_putc(out, '}');
	}
	aj_b_putc(out, ']');
}

void ai_tools_openai_list(struct aj_buf *out)
{
	aj_b_putc(out, '[');
	for (int i = 0; i < ai_tool_count(); i++) {
		const struct ai_tool *t = &TOOLS[i];
		if (i)
			aj_b_putc(out, ',');
		aj_b_puts(out, "{\"type\":\"function\",\"function\":{\"name\":");
		aj_b_jstr(out, t->name);
		aj_b_puts(out, ",\"description\":");
		aj_b_jstr(out, t->desc);
		aj_b_puts(out, ",\"parameters\":");
		aj_b_puts(out, t->schema);
		aj_b_puts(out, "}}");
	}
	aj_b_putc(out, ']');
}

int ai_tool_spawn_detached(char *const argv[], const char *logfile)
{
	pid_t pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		setsid();
		pid_t p2 = fork();
		if (p2 != 0)
			_exit(0);
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, 0);
			close(devnull);
		}
		int out = logfile ? open(logfile, O_WRONLY | O_CREAT | O_APPEND, 0644)
				  : open("/dev/null", O_WRONLY);
		if (out < 0)
			out = open("/dev/null", O_WRONLY);
		if (out >= 0) {
			dup2(out, 1);
			dup2(out, 2);
			if (out > 2)
				close(out);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	int st;
	waitpid(pid, &st, 0);
	return 0;
}
