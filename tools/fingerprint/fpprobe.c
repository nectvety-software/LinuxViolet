/* fpprobe — raw SPI probe for the violet fingerprint sensor.
 *
 * The vendor kernel drivers only drive power/reset/IRQ; the sensor protocol
 * lives behind TEE. This tool talks to the sensor directly through
 * /dev/spidev0.1 so we can identify which chip answers (FPC vs Goodix) and
 * capture its power-on response.
 *
 *   fpprobe id              read a few bytes with the default framing
 *   fpprobe reg <addr>      read 1 register (Goodix-style framing)
 *   fpprobe raw <hex>...    send the given bytes and print what comes back
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/spi/spidev.h>

static int xfer(int fd, const uint8_t *tx, uint8_t *rx, int len)
{
	struct spi_ioc_transfer t;
	memset(&t, 0, sizeof(t));
	t.tx_buf = (unsigned long)tx;
	t.rx_buf = (unsigned long)rx;
	t.len = (uint32_t)len;
	t.speed_hz = 4000000;
	t.bits_per_word = 8;
	int rc = ioctl(fd, SPI_IOC_MESSAGE(1), &t);
	return rc < 0 ? -1 : rc;
}

static void dump(const char *tag, const uint8_t *b, int n)
{
	printf("%s:", tag);
	for (int i = 0; i < n; i++)
		printf(" %02x", b[i]);
	printf("\n");
}

int main(int argc, char **argv)
{
	int fd = open("/dev/spidev0.1", O_RDWR);
	if (fd < 0) {
		perror("open /dev/spidev0.1");
		return 1;
	}
	uint8_t mode = SPI_MODE_0;
	uint8_t bits = 8;
	uint32_t speed = 4000000;
	ioctl(fd, SPI_IOC_WR_MODE, &mode);
	ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits);
	ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed);

	const char *cmd = argc > 1 ? argv[1] : "id";
	if (!strcmp(cmd, "id")) {
		static const uint8_t patterns[][8] = {
			{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
			{ 0xfc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
			{ 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
			{ 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
			{ 0xa0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
			{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
		};
		for (unsigned k = 0; k < sizeof(patterns) / sizeof(patterns[0]); k++) {
			uint8_t tx[8], rx[8];
			memcpy(tx, patterns[k], sizeof(tx));
			memset(rx, 0, sizeof(rx));
			int rc = xfer(fd, tx, rx, 8);
			char tag[32];
			snprintf(tag, sizeof(tag), "tx[%u] rc=%d", k, rc);
			dump(tag, rx, 8);
			usleep(2000);
		}
	} else if (!strcmp(cmd, "reg")) {
		unsigned addr = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 0;
		uint8_t tx[8] = { 0 };
		uint8_t rx[8] = { 0 };
		tx[0] = (uint8_t)(0x80 | ((addr >> 8) & 0x7f));
		tx[1] = (uint8_t)(addr & 0xff);
		int rc = xfer(fd, tx, rx, 8);
		char tag[32];
		snprintf(tag, sizeof(tag), "reg %04x rc=%d", addr, rc);
		dump(tag, rx, 8);
	} else if (!strcmp(cmd, "raw") && argc > 2) {
		uint8_t tx[64], rx[64];
		int n = 0;
		for (int i = 2; i < argc && n < (int)sizeof(tx); i++)
			tx[n++] = (uint8_t)strtoul(argv[i], NULL, 16);
		memset(rx, 0, sizeof(rx));
		int rc = xfer(fd, tx, rx, n);
		char tag[32];
		snprintf(tag, sizeof(tag), "raw rc=%d", rc);
		dump(tag, rx, n);
	} else {
		fprintf(stderr, "usage: %s id|reg <addr>|raw <hex>...\n", argv[0]);
		return 2;
	}
	close(fd);
	return 0;
}
