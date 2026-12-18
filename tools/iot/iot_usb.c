/* iot_usb.c - USB Type-C serial transport.
 *
 * ESP32 boards reach the phone's USB-C port either through a USB-UART
 * bridge (CP210x, CH340, FTDI -> ttyUSB*) or natively (ESP32-S3 / C6
 * USB-Serial-JTAG or TinyUSB CDC -> ttyACM*).  This driver enumerates the
 * tty devices with their USB descriptors, opens them in raw 8N1 mode and
 * toggles DTR/RTS to reset the SoC through the usual auto-reset circuit.
 *
 * Kernel side requirements (see docs/iot.md): USB host/OTG role on the
 * DWC3 controller plus the matching host drivers (cdc_acm, usbserial,
 * cp210x, ch341, ftdi_sio).  When they are missing the device list simply
 * stays empty and the Diagnostics tab reports which modules are loaded.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "iot.h"

struct usb_id {
	unsigned short vid, pid;
	const char *chip;
	int is_bridge;       /* 1 = generic USB-UART bridge, 0 = native CDC */
};

static const struct usb_id USB_IDS[] = {
	{ 0x10c4, 0xea60, "CP2102/CP2102N", 1 },
	{ 0x10c4, 0xea70, "CP2105", 1 },
	{ 0x1a86, 0x7523, "CH340", 1 },
	{ 0x1a86, 0x5523, "CH341", 1 },
	{ 0x1a86, 0x55d4, "CH9102", 1 },
	{ 0x0403, 0x6001, "FT232R", 1 },
	{ 0x0403, 0x6010, "FT2232", 1 },
	{ 0x0403, 0x6015, "FT231X", 1 },
	{ 0x303a, 0x1001, "ESP32 USB Serial/JTAG", 0 },
	{ 0x303a, 0x0002, "ESP32 USB CDC", 0 },
};

static const struct usb_id *lookup_usb(unsigned vid, unsigned pid)
{
	for (unsigned i = 0; i < sizeof(USB_IDS) / sizeof(USB_IDS[0]); i++)
		if (USB_IDS[i].vid == vid && USB_IDS[i].pid == pid)
			return &USB_IDS[i];
	return NULL;
}

static int read_attr(const char *dir, const char *name, char *out, int cap)
{
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	FILE *f = fopen(path, "r");
	if (!f) {
		if (cap > 0)
			out[0] = 0;
		return -1;
	}
	if (!fgets(out, cap, f)) {
		fclose(f);
		if (cap > 0)
			out[0] = 0;
		return -1;
	}
	fclose(f);
	out[strcspn(out, "\r\n")] = 0;
	return 0;
}

static void dir_up(char *p)
{
	char *s = strrchr(p, '/');
	if (s && s != p)
		*s = 0;
}

static void trim(char *s)
{
	int n = (int)strlen(s);
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t'))
		s[--n] = 0;
	char *p = s;
	while (*p == ' ' || *p == '\t')
		p++;
	if (p != s)
		memmove(s, p, strlen(p) + 1);
}

int iot_usb_enumerate(struct iot_device *out, int max)
{
	DIR *d = opendir("/sys/class/tty");
	if (!d)
		return 0;
	int n = 0;
	struct dirent *de;
	while (n < max && (de = readdir(d))) {
		const char *tty = de->d_name;
		if (strncmp(tty, "ttyACM", 6) && strncmp(tty, "ttyUSB", 6))
			continue;
		/* skip the USB gadget side (ttyGS*) - already excluded above */
		char link[PATH_MAX], real[PATH_MAX];
		snprintf(link, sizeof(link), "/sys/class/tty/%s/device", tty);
		if (!realpath(link, real))
			continue;
		/* walk up to the USB device directory holding idVendor */
		char dir[PATH_MAX];
		snprintf(dir, sizeof(dir), "%s", real);
		char vid[16] = "", pid[16] = "", product[64] = "", manuf[64] = "";
		int found = 0;
		for (int up = 0; up < 5; up++) {
			if (read_attr(dir, "idVendor", vid, sizeof(vid)) == 0) {
				read_attr(dir, "idProduct", pid, sizeof(pid));
				read_attr(dir, "product", product,
					  sizeof(product));
				read_attr(dir, "manufacturer", manuf,
					  sizeof(manuf));
				found = 1;
				break;
			}
			dir_up(dir);
		}
		if (!found)
			continue;
		unsigned vidn = (unsigned)strtoul(vid, NULL, 16);
		unsigned pidn = (unsigned)strtoul(pid, NULL, 16);
		const struct usb_id *id = lookup_usb(vidn, pidn);
		trim(product);
		trim(manuf);
		struct iot_device *dv = &out[n];
		memset(dv, 0, sizeof(*dv));
		dv->transport = IOT_USB;
		snprintf(dv->address, sizeof(dv->address), "/dev/%s", tty);
		dv->port = IOT_DEFAULT_BAUD;
		dv->model = iot_model_from_name(product);
		if (dv->model == IOT_M_UNKNOWN && id && id->is_bridge)
			dv->model = IOT_M_ESP32;   /* classic devkit bridge */
		if (!dv->model && strstr(manuf, "Espressif"))
			dv->model = IOT_M_ESP32S3;
		const char *chip = id ? id->chip : "USB serial";
		if (product[0] && strcmp(product, "USB Serial"))
			snprintf(dv->name, sizeof(dv->name), "%s", product);
		else if (id)
			snprintf(dv->name, sizeof(dv->name), "%s", chip);
		else
			snprintf(dv->name, sizeof(dv->name), "%s (%s)", tty,
				 manuf[0] ? manuf : "USB serial");
		if (manuf[0] && strcasecmp(manuf, "Espressif") &&
		    !strstr(dv->name, manuf) && strlen(dv->name) < 30) {
			size_t l = strlen(dv->name);
			snprintf(dv->name + l, sizeof(dv->name) - l, " (%s)",
				 manuf);
		}
		snprintf(dv->detail, sizeof(dv->detail), "%s · %04X:%04X", chip,
			 vidn, pidn);
		dv->saved = 0;
		n++;
	}
	closedir(d);
	return n;
}

/* ---------- serial link ---------- */

static speed_t baud_const(int baud)
{
	switch (baud) {
	case 9600: return B9600;
	case 19200: return B19200;
	case 38400: return B38400;
	case 57600: return B57600;
	case 230400: return B230400;
	case 460800: return B460800;
	case 921600: return B921600;
#ifdef B1000000
	case 1000000: return B1000000;
#endif
#ifdef B2000000
	case 2000000: return B2000000;
#endif
	default: return B115200;
	}
}

static void modem_bits(int fd, int dtr, int rts)
{
	int bits = 0;
	if (dtr)
		bits |= TIOCM_DTR;
	if (rts)
		bits |= TIOCM_RTS;
	ioctl(fd, TIOCMBIS, &bits);
	bits = 0;
	if (!dtr)
		bits |= TIOCM_DTR;
	if (!rts)
		bits |= TIOCM_RTS;
	ioctl(fd, TIOCMBIC, &bits);
}

/* Classic ESP32 auto-reset circuit: EN is driven by RTS, GPIO0 by DTR.
 * A short RTS pulse while DTR stays low resets the chip into run mode. */
static void pulse_reset(int fd)
{
	modem_bits(fd, 0, 1);
	usleep(120 * 1000);
	modem_bits(fd, 0, 0);
	usleep(80 * 1000);
}

int iot_usb_connect(struct iot_link *l, long long now)
{
	const char *path = l->address;
	if (strncmp(path, "/dev/", 5) != 0) {
		char tmp[IOT_DEV_ADDR];
		snprintf(tmp, sizeof(tmp), "/dev/%s", path);
		snprintf(l->address, sizeof(l->address), "%s", tmp);
		path = l->address;
	}
	int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		char msg[96];
		snprintf(msg, sizeof(msg), "Không mở được %s", path);
		iot_link_mark_error(l, msg);
		return -1;
	}
	struct termios tio;
	if (tcgetattr(fd, &tio) != 0) {
		close(fd);
		iot_link_mark_error(l, "Không phải cổng nối tiếp hợp lệ");
		return -1;
	}
	cfmakeraw(&tio);
	cfsetispeed(&tio, baud_const(l->port > 0 ? l->port : IOT_DEFAULT_BAUD));
	cfsetospeed(&tio, baud_const(l->port > 0 ? l->port : IOT_DEFAULT_BAUD));
	tio.c_cflag |= CLOCAL | CREAD;
	tio.c_cflag &= ~(tcflag_t)(CSTOPB | PARENB | CRTSCTS);
	tio.c_cflag = (tio.c_cflag & ~(tcflag_t)CSIZE) | CS8;
	tio.c_iflag &= ~(tcflag_t)(IXON | IXOFF | IXANY);
	tio.c_cc[VMIN] = 0;
	tio.c_cc[VTIME] = 0;
	if (tcsetattr(fd, TCSANOW, &tio) != 0) {
		close(fd);
		iot_link_mark_error(l, "Không đặt được tham số nối tiếp");
		return -1;
	}
	tcflush(fd, TCIOFLUSH);
	pulse_reset(fd);
	l->fd = fd;
	l->priv = (void *)1;   /* marks a USB link for reset/diagnostics */
	iot_link_mark_online(l, now);
	iot_log_push(l, IOT_LOG_INFO,
		     "Cổng nối tiếp đã sẵn sàng · 115200 8N1 · đã phát xung reset");
	return 0;
}

void iot_usb_poll(struct iot_link *l, long long now)
{
	if (l->fd < 0 || l->state != IOT_LINK_ONLINE)
		return;
	char buf[512];
	for (;;) {
		ssize_t n = read(l->fd, buf, sizeof(buf));
		if (n > 0) {
			l->last_rx_ms = now;
			iot_link_rx_bytes(l, buf, (int)n);
			continue;
		}
		if (n == 0)
			return;
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			return;
		/* EIO after unplug, ENODEV, EBADF ... */
		close(l->fd);
		l->fd = -1;
		iot_link_mark_error(l, "Thiết bị USB đã rút ra");
		return;
	}
}

int iot_usb_write(struct iot_link *l, const uint8_t *buf, int len)
{
	if (l->fd < 0)
		return -1;
	ssize_t n = write(l->fd, buf, (size_t)len);
	if (n > 0)
		return (int)n;
	if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		return -2;
	return -1;
}

void iot_usb_close(struct iot_link *l)
{
	if (l->fd >= 0)
		close(l->fd);
	l->fd = -1;
	l->priv = NULL;
}

int iot_usb_reset(struct iot_link *l)
{
	if (!l || l->fd < 0)
		return -1;
	pulse_reset(l->fd);
	tcflush(l->fd, TCIFLUSH);
	iot_log_push(l, IOT_LOG_INFO, "Đã phát xung reset (DTR/RTS)");
	return 0;
}

/* ---------- diagnostics ---------- */

static void add_csv(char *dst, int cap, const char *item)
{
	size_t l = strlen(dst);
	if (l && l < (size_t)cap - 1)
		snprintf(dst + l, (size_t)cap - l, ",%s", item);
	else if (!l)
		snprintf(dst, (size_t)cap, "%s", item);
}

int iot_usb_diag(char *drivers, int dcap, char *ports, int pcap,
		 char *role, int rcap)
{
	if (drivers && dcap > 0)
		drivers[0] = 0;
	if (ports && pcap > 0)
		ports[0] = 0;
	if (role && rcap > 0)
		role[0] = 0;

	static const char *MODS[] = { "cdc_acm", "usbserial", "cp210x",
				      "ch341", "ftdi_sio" };
	for (unsigned i = 0; i < sizeof(MODS) / sizeof(MODS[0]); i++) {
		char p[96];
		snprintf(p, sizeof(p), "/sys/module/%s", MODS[i]);
		if (access(p, F_OK) == 0 && drivers)
			add_csv(drivers, dcap, MODS[i]);
	}
	DIR *d = opendir("/sys/class/tty");
	if (d) {
		struct dirent *de;
		while ((de = readdir(d))) {
			if (strncmp(de->d_name, "ttyACM", 6) &&
			    strncmp(de->d_name, "ttyUSB", 6))
				continue;
			char full[64];
			snprintf(full, sizeof(full), "/dev/%s", de->d_name);
			if (access(full, F_OK) == 0 && ports)
				add_csv(ports, pcap, de->d_name);
		}
		closedir(d);
	}
	/* dual-role controller state, when the kernel exposes usb_role */
	DIR *r = opendir("/sys/class/usb_role");
	if (r) {
		struct dirent *de;
		while ((de = readdir(r))) {
			if (de->d_name[0] == '.')
				continue;
			char p[PATH_MAX];
			snprintf(p, sizeof(p), "/sys/class/usb_role/%s/role",
				 de->d_name);
			FILE *f = fopen(p, "r");
			if (f) {
				char rv[32] = "";
				if (fgets(rv, sizeof(rv), f)) {
					rv[strcspn(rv, "\r\n")] = 0;
					if (role)
						snprintf(role, (size_t)rcap,
							 "%s", rv);
				}
				fclose(f);
				break;
			}
		}
		closedir(r);
	}
	return 0;
}
