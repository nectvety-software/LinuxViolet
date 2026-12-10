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

static int probe(const char *dev)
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
		/* EDL version request exactly like the driver: opcode 0xfc00,
		 * 1-byte parameter 0x19, reply is a vendor event (0xff). */
		unsigned char ver[5] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
		(void)!write(fd, ver, sizeof(ver));
		if (poll(&pfd, 1, 400) > 0) {
			n = (int)read(fd, buf, sizeof(buf));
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

int main(int argc, char **argv)
{
	const char *dev = argc > 1 ? argv[1] : "/dev/ttyHS0";
	if (!strcmp(dev, "probe"))
		return probe(argc > 2 ? argv[2] : "/dev/ttyHS0");

	int fd = open(dev, O_RDWR | O_NOCTTY);
	if (fd < 0) {
		perror(dev);
		return 1;
	}

	/* the chip UART speed survives reboots: use whichever answers */
	speed_t spd = B115200;
	set_term(fd, B115200);
	if (!reset_reply(fd, 300)) {
		set_term(fd, HS_SPEED);
		if (reset_reply(fd, 300))
			spd = HS_SPEED;
		else
			set_term(fd, B115200);
	}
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
