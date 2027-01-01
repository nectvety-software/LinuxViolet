/* btattach - attach the Bluetooth HCI line discipline to a serial port.
 *
 *   btattach [/dev/ttyHS0]     detect the chip speed, then attach (QCA)
 *   btattach probe [/dev/ttyHS0]  raw HCI_Reset + QCA version test
 *
 * The WCN3990 UART speed survives reboots (no reset gpio), so the attach
 * path probes 115200 and 3 Mbaud first. This process keeps the tty open so
 * the line discipline stays attached.
 */
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>

#ifndef N_HCI
#define N_HCI 15
#endif

#define HCIUARTSETPROTO _IOW('U', 200, int)
#define HCI_UART_QCA    8

#ifdef B3000000
#define HS_SPEED B3000000
#else
#define HS_SPEED B115200
#endif
#define MAXSEG 243   /* max EDL TLV segment, same as the kernel driver */

static void set_term(int fd, speed_t sp)
{
	struct termios t;
	if (tcgetattr(fd, &t) != 0)
		return;
	cfmakeraw(&t);
	t.c_cflag &= ~CRTSCTS;
	t.c_cflag |= CLOCAL | CREAD;
	cfsetispeed(&t, sp);
	cfsetospeed(&t, sp);
	tcsetattr(fd, TCSANOW, &t);
	tcflush(fd, TCIOFLUSH);
}

/* send HCI_Reset and wait for any reply */
static int reset_reply(int fd, int ms)
{
	unsigned char cmd[4] = { 0x01, 0x03, 0x0c, 0x00 };
	if (write(fd, cmd, sizeof(cmd)) != sizeof(cmd))
		return 0;
	struct pollfd pfd = { fd, POLLIN, 0 };
	if (poll(&pfd, 1, ms) <= 0)
		return 0;
	unsigned char b[64];
	return read(fd, b, sizeof(b)) > 0;
}

static int probe(const char *dev, int raw)
{
	static const struct { const char *name; speed_t sp; } bauds[] = {
		{ "115200", B115200 },
		{ "921600", B921600 },
		{ "3000000", HS_SPEED },
	};
	int fd = open(dev, O_RDWR | O_NOCTTY);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	int replied = 0;
	unsigned char buf[64];
	for (size_t b = 0; b < sizeof(bauds) / sizeof(bauds[0]); b++) {
		set_term(fd, bauds[b].sp);
		if (!raw) {
			unsigned char cmd[4] = { 0x01, 0x03, 0x0c, 0x00 };   /* HCI_Reset */
			(void)!write(fd, cmd, sizeof(cmd));
			struct pollfd pfd = { fd, POLLIN, 0 };
			if (poll(&pfd, 1, 400) <= 0) {
				printf("baud %s: no reply\n", bauds[b].name);
				continue;
			}
			int n = (int)read(fd, buf, sizeof(buf));
			if (n <= 0) {
				printf("baud %s: no reply\n", bauds[b].name);
				continue;
			}
			printf("baud %s: reply (%d):", bauds[b].name, n);
			for (int i = 0; i < n; i++)
				printf(" %02x", buf[i]);
			printf("\n");
			replied = 1;
		}
		struct pollfd pfd = { fd, POLLIN, 0 };
		/* EDL version request exactly like the driver: opcode 0xfc00,
		 * 1-byte parameter 0x19, reply is a vendor event (0xff). */
		unsigned char ver[5] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
		(void)!write(fd, ver, sizeof(ver));
		if (poll(&pfd, 1, 400) > 0) {
			int n = (int)read(fd, buf, sizeof(buf));
			printf("       qca version event (%d):", n);
			for (int i = 0; i < n; i++)
				printf(" %02x", buf[i]);
			printf("\n");
			if (n >= 3 && buf[0] == 0x04 && buf[1] == 0xff) {
				int plen = buf[2];
				const unsigned char *d = buf + 3;
				if (plen >= 14 && n >= 3 + plen) {
					/* struct qca_version: product u32, patch u16,
					 * rome u16, soc u32 (after cresp+rtype) */
					unsigned prod = d[2] | d[3] << 8 | d[4] << 16 | d[5] << 24;
					unsigned patch = d[6] | d[7] << 8;
					unsigned rom = d[8] | d[9] << 8;
					unsigned soc = d[10] | d[11] << 8 | d[12] << 16 | d[13] << 24;
					printf("       product=0x%08x patch=0x%04x rom=0x%04x soc=0x%08x\n",
					       prod, patch, rom, soc);
					printf("       qca_ver=0x%016llx\n",
					       ((unsigned long long)soc << 32) |
					       ((unsigned long long)prod << 16) | rom);
				}
			}
		} else {
			printf("       qca version: no reply\n");
		}
	}
	close(fd);
	return replied ? 0 : 2;
}

static int wake(const char *dev)
{
	int fd = open(dev, O_RDWR | O_NOCTTY);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	set_term(fd, B115200);
	unsigned char cmd[4] = { 0x01, 0x03, 0x0c, 0x00 };   /* HCI_Reset */
	(void)!write(fd, cmd, sizeof(cmd));
	struct pollfd pfd = { fd, POLLIN, 0 };
	unsigned char b[64];
	int ok = poll(&pfd, 1, 400) > 0 && read(fd, b, sizeof(b)) > 0;
	close(fd);
	printf("wake: %s\n", ok ? "reset answered" : "no reply");
	return ok ? 0 : 1;
}

/* HCI_Reset and wait for its Command Complete (04 0e 04 01 03 0c 00).
 * Any bytes already pending are discarded first so a stale reply left by a
 * crashed attach cannot be mistaken for this reset. */
static int reset_cmd_ok(int fd, int ms)
{
	unsigned char junk[128];
	unsigned char b[64];
	struct pollfd pfd = { fd, POLLIN, 0 };
	while (poll(&pfd, 1, 0) > 0)
		if (read(fd, junk, sizeof(junk)) <= 0)
			break;
	unsigned char cmd[4] = { 0x01, 0x03, 0x0c, 0x00 };
	if (write(fd, cmd, sizeof(cmd)) != sizeof(cmd))
		return 0;
	int waited = 0;
	while (waited < ms) {
		pfd.revents = 0;
		int r = poll(&pfd, 1, ms - waited);
		if (r <= 0)
			break;
		int n = (int)read(fd, b, sizeof(b));
		if (n <= 0)
			break;
		if (n >= 6 && b[0] == 0x04 && b[1] == 0x0e && b[3] == 0x01 &&
		    b[4] == 0x03 && b[5] == 0x0c)
			return 1;
		waited += 20;
	}
	return 0;
}

/* Read one HCI event with a timeout; returns the byte count or -1. */
static int read_event(int fd, unsigned char *buf, int cap, int ms)
{
	struct pollfd pfd = { fd, POLLIN, 0 };
	if (poll(&pfd, 1, ms) <= 0)
		return -1;
	int n = (int)read(fd, buf, cap);
	return n > 0 ? n : -1;
}

/* Proper HCI event reassembly: reads 04 <evt> <plen> <payload>. */
static unsigned char rxbuf[1024];
static int rxlen;

static int hci_event(int fd, unsigned char *out, int cap, int ms)
{
	for (;;) {
		if (rxlen >= 3) {
			int total = 3 + rxbuf[2];
			if (rxlen >= total) {
				int n = total < cap ? total : cap;
				memcpy(out, rxbuf, (size_t)n);
				memmove(rxbuf, rxbuf + total, (size_t)(rxlen - total));
				rxlen -= total;
				return n;
			}
		}
		struct pollfd pfd = { fd, POLLIN, 0 };
		if (poll(&pfd, 1, ms) <= 0)
			return -1;
		int r = (int)read(fd, rxbuf + rxlen, sizeof(rxbuf) - (size_t)rxlen);
		if (r <= 0)
			return -1;
		rxlen += r;
	}
}

static int qca_version(int fd)
{
	unsigned char ver[5] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
	unsigned char b[64];
	(void)!write(fd, ver, sizeof(ver));
	int n = read_event(fd, b, sizeof(b), 500);
	if (n < 0) {
		printf("version: no reply\n");
		return -1;
	}
	printf("version reply (%d):", n);
	for (int i = 0; i < n; i++)
		printf(" %02x", b[i]);
	printf("\n");
	return 0;
}

/* Stream a firmware file the way the kernel does (EDL patch TLV requests)
 * and check the chip's answer for every segment. */
static int tlv_download(const char *dev, const char *path, int start, int len)
{
	int fd = open(dev, O_RDWR | O_NOCTTY);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		close(fd);
		return 1;
	}
	static unsigned char data[1024 * 1024];
	int size = (int)fread(data, 1, sizeof(data), f);
	fclose(f);
	if (size <= 0)
		return 1;
	if (len <= 0 || start + len > size)
		len = size - start;

	set_term(fd, B115200);
	reset_reply(fd, 400);
	qca_version(fd);

	struct { int idx, result, rtype, len; } first_err = { -1, 0, 0, 0 };
	int bad = 0, sent = 0;
	unsigned char b[64];
	for (int off = start; off < start + len; off += MAXSEG) {
		int n = start + len - off < MAXSEG ? start + len - off : MAXSEG;
		unsigned char cmd[MAXSEG + 6];
		cmd[0] = 0x01;              /* H4 command */
		cmd[1] = 0x00;              /* opcode 0xfc00 */
		cmd[2] = 0xfc;
		cmd[3] = (unsigned char)(n + 2);
		cmd[4] = 0x1e;              /* EDL_PATCH_TLV_REQ_CMD */
		cmd[5] = (unsigned char)n;
		memcpy(cmd + 6, data + off, n);
		(void)!write(fd, cmd, n + 6);
		int rn = hci_event(fd, b, sizeof(b), 1000);
		int result = -1, rtype = -1;
		if (rn >= 6 && b[0] == 0x04 && b[1] == 0xff) {
			rtype = b[4];
			result = b[5];
		}
		sent++;
		if (result != 0) {
			bad++;
			if (first_err.idx < 0) {
				first_err.idx = sent - 1;
				first_err.result = result;
				first_err.rtype = rtype;
				first_err.len = n;
			}
			if (bad > 8)
				break;
		}
		if (sent % 100 == 0)
			printf("segment %d ok\n", sent);
	}
	printf("sent %d segments, bad %d", sent, bad);
	if (first_err.idx >= 0)
		printf(" (first: #%d len %d rtype 0x%x result 0x%x)",
		       first_err.idx, first_err.len, first_err.rtype, first_err.result);
	printf("\n");
	close(fd);
	return bad ? 2 : 0;
}

/* Stream the whole file without waiting per segment (like the kernel's
 * optimised sender), then dump every response the chip sent. */
static int tlv_stream(const char *dev, const char *path)
{
	int fd = open(dev, O_RDWR | O_NOCTTY);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		close(fd);
		return 1;
	}
	static unsigned char data[1024 * 1024];
	int size = (int)fread(data, 1, sizeof(data), f);
	fclose(f);
	if (size <= 0)
		return 1;

	set_term(fd, B115200);
	reset_reply(fd, 400);
	qca_version(fd);

	int off = 0, segs = 0;
	while (off < size) {
		int n = size - off < MAXSEG ? size - off : MAXSEG;
		unsigned char cmd[MAXSEG + 6];
		cmd[0] = 0x01;
		cmd[1] = 0x00;
		cmd[2] = 0xfc;
		cmd[3] = (unsigned char)(n + 2);
		cmd[4] = 0x1e;
		cmd[5] = (unsigned char)n;
		memcpy(cmd + 6, data + off, n);
		int done = 0;
		while (done < n + 6) {
			int wr = (int)write(fd, cmd + done, n + 6 - done);
			if (wr <= 0)
				break;
			done += wr;
		}
		off += n;
		segs++;
	}
	printf("sent %d segments (%d bytes), draining responses\n", segs, size);
	unsigned char b[64];
	int evs = 0, total = 0, bad = 0;
	for (;;) {
		int n = hci_event(fd, b, sizeof(b), evs == 0 ? 4000 : 700);
		if (n < 0)
			break;
		if (!(n >= 3 && b[0] == 0x04 && b[1] == 0xff))
			continue;   /* command complete etc. */
		evs++;
		/* 04 ff <plen> 00 04 <result> */
		int rtype = n > 4 ? b[4] : -1;
		int result = n > 5 ? b[5] : -1;
		if (result) {
			bad++;
			if (bad <= 8)
				printf("tlv event %d: rtype 0x%x result 0x%x\n",
				       evs, rtype, result);
		}
		total++;
	}
	printf("tlv responses: %d, with non-zero result: %d\n", total, bad);
	close(fd);
	return 0;
}

int main(int argc, char **argv)
{
	const char *dev = argc > 1 ? argv[1] : "/dev/ttyHS0";
	if (!strcmp(dev, "probe"))
		return probe(argc > 2 ? argv[2] : "/dev/ttyHS0",
			     argc > 3 && !strcmp(argv[3], "raw"));
	if (!strcmp(dev, "wake"))
		return wake(argc > 2 ? argv[2] : "/dev/ttyHS0");
	if (!strcmp(dev, "tlvstream"))
		return tlv_stream(argc > 2 ? argv[2] : "/dev/ttyHS0",
				  argc > 3 ? argv[3] : "/btfw/image/crbtfw21.tlv");
	if (!strcmp(dev, "tlv"))
		return tlv_download(argc > 2 ? argv[2] : "/dev/ttyHS0",
				    argc > 3 ? argv[3] : "/lib/firmware/qca/crbtfw21.tlv",
				    argc > 4 ? atoi(argv[4]) : 0,
				    argc > 5 ? atoi(argv[5]) : 0);

	int fd = open(dev, O_RDWR | O_NOCTTY);
	if (fd < 0) {
		perror(dev);
		return 1;
	}

	/* The chip UART speed survives reboots and the controller can still be
	 * asleep right after power-up: keep probing both speeds until a real
	 * HCI_Reset Command Complete comes back, otherwise the driver's first
	 * 0xfc00 version request times out and qca_setup fails. */
	speed_t spd = B115200;
	int awake = 0;
	for (int attempt = 0; attempt < 6 && !awake; attempt++) {
		set_term(fd, B115200);
		if (reset_cmd_ok(fd, 400)) {
			spd = B115200;
			awake = 1;
			break;
		}
		set_term(fd, HS_SPEED);
		if (reset_cmd_ok(fd, 400)) {
			spd = HS_SPEED;
			awake = 1;
			break;
		}
		usleep(150000);
	}
	set_term(fd, spd);
	if (!awake)
		fprintf(stderr, "btattach: no reset reply, attaching anyway\n");
	printf("btattach: %s at %s\n", dev,
	       spd == B115200 ? "115200" : "3000000");
	fflush(stdout);

	int ldisc = N_HCI;
	if (ioctl(fd, TIOCSETD, &ldisc) < 0) {
		perror("TIOCSETD N_HCI");
		return 1;
	}
	int proto = HCI_UART_QCA;
	if (ioctl(fd, HCIUARTSETPROTO, proto) < 0) {
		perror("HCIUARTSETPROTO");
		return 1;
	}
	printf("btattach: attached (proto QCA)\n");
	fflush(stdout);

	/* keep the port open so the line discipline stays attached */
	for (;;)
		sleep(3600);
	return 0;
}
