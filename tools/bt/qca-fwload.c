/* qca-fwload - pre-load the WCN3990 RAM patch and NVM over the Bluetooth UART.
 *
 * Run once at boot before btattach. The chip keeps the RAM patch across warm
 * reboots, but the NVM (including the FM NVM block) and the configured HCI
 * UART speed live in volatile memory.  This tool mirrors the Android BT HAL
 * PatchDLManager sequence that the kernel btqca driver cannot use for an
 * already-patched chip:
 *
 *   1. wake (0xFD) + HCI_Reset; EDL version request (0xFC00 / 0x19)
 *   2. if patch_ver != patch_ver in qca/crbtfw21.tlv: EDL TLV download of the
 *      patch (243-byte segments, paced), wait for the chip to come back
 *   3. EDL TLV download of qca/crnv21.bin with NVM tag 17 fixed (SIBS off,
 *      baud code 0 = 115200) and tag 27 deep-sleep bit cleared
 *   4. wake + HCI_Reset, leaving the controller ready for kernel hci_qca / btattach
 *
 * Errors are non-fatal: init continues to start btattach.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define TTY_DEV "/dev/ttyHS0"
#define PATCH_FW "/lib/firmware/qca/crbtfw21.tlv"
#define NVM_FW   "/lib/firmware/qca/crnv21.bin"

#define SEG_SIZE 243

static int fd = -1;
static unsigned char rx[8192];
static int rxn;
static int cc_count, vse_count, vse_rtype, vse_result, any_vse;
static int ver_product, ver_patch, ver_rom;
static uint32_t ver_soc;

static void parse(void)
{
	int i = 0;
	while (i < rxn) {
		if (rx[i] == 0x04) {
			if (i + 3 > rxn) break;
			int plen = rx[i + 2];
			if (i + 3 + plen > rxn) break;
			const unsigned char *f = rx + i;
			if (f[1] == 0x0e) cc_count++;
			if (f[1] == 0xff && plen >= 2) {
				int rtype = f[4] & 0xff;
				any_vse++;
				if (rtype == 0x04 && plen >= 3) {
					vse_result = f[5] & 0xff;
					vse_rtype = rtype;
					vse_count++;
				} else if ((rtype == 0x02 || rtype == 0x19) && plen >= 14) {
					ver_product = f[5] | (f[6] << 8) | (f[7] << 16) | (f[8] << 24);
					ver_patch = f[9] | (f[10] << 8);
					ver_rom = f[11] | (f[12] << 8);
					ver_soc = f[13] | (f[14] << 8) | (f[15] << 16) | (f[16] << 24);
					vse_rtype = rtype;
				}
			}
			i += 3 + plen;
		} else {
			i++;
		}
	}
	if (i > 0) { memmove(rx, rx + i, rxn - i); rxn -= i; }
}

static int read_for(int ms)
{
	struct pollfd pfd = { fd, POLLIN, 0 };
	int got = 0;
	for (int left = ms; left > 0; ) {
		int slice = left > 20 ? 20 : left;
		int rc = poll(&pfd, 1, slice);
		left -= slice;
		if (rc > 0 && (pfd.revents & POLLIN)) {
			unsigned char tmp[2048];
			int n = read(fd, tmp, sizeof(tmp));
			if (n > 0) {
				got += n;
				if (rxn + n <= (int)sizeof(rx)) {
					memcpy(rx + rxn, tmp, n);
					rxn += n;
					parse();
				} else {
					rxn = 0;
				}
			}
		}
	}
	return got;
}

static void send_raw(const unsigned char *b, int n)
{
	int off = 0;
	while (off < n) {
		int w = write(fd, b + off, n - off);
		if (w < 0) {
			if (errno == EAGAIN) { usleep(500); continue; }
			return;
		}
		off += w;
	}
}

static int wake_reset(void)
{
	unsigned char wake = 0xfd;
	unsigned char rst[4] = { 0x01, 0x03, 0x0c, 0x00 };
	for (int i = 0; i < 6; i++) {
		cc_count = 0;
		send_raw(&wake, 1);
		read_for(20);
		send_raw(rst, 4);
		for (int t = 0; t < 300 && cc_count == 0; t += 10)
			read_for(10);
		if (cc_count)
			return 0;
		usleep(50000);
	}
	return -1;
}

static int edl_ver(void)
{
	unsigned char cmd[5] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
	any_vse = 0;
	ver_patch = -1;
	send_raw(cmd, 5);
	for (int t = 0; t < 300 && any_vse == 0; t += 5)
		read_for(5);
	read_for(5);
	return any_vse ? 0 : -1;
}

static unsigned char *load_file(const char *path, long *size)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END)) { fclose(f); return NULL; }
	*size = ftell(f);
	if (*size <= 0) { fclose(f); return NULL; }
	fseek(f, 0, SEEK_SET);
	unsigned char *buf = malloc(*size);
	if (!buf) { fclose(f); return NULL; }
	if ((long)fread(buf, 1, *size, f) != *size) { fclose(f); free(buf); return NULL; }
	fclose(f);
	return buf;
}

static void build_tlv_cmd(unsigned char *cmd, const unsigned char *data, int n)
{
	cmd[0] = 0x01; cmd[1] = 0x00; cmd[2] = 0xfc;
	cmd[3] = n + 2;
	cmd[4] = 0x1e;
	cmd[5] = n;
	memcpy(cmd + 6, data, n);
}

static int download_patch(const unsigned char *buf, long size)
{
	int off = 0;
	int segs = (size + SEG_SIZE - 1) / SEG_SIZE;
	printf("qca-fwload: downloading patch (%ld bytes, %d segments)\n", size, segs);
	while (off < size) {
		int n = size - off;
		if (n > SEG_SIZE) n = SEG_SIZE;
		unsigned char cmd[6 + SEG_SIZE];
		build_tlv_cmd(cmd, buf + off, n);
		send_raw(cmd, 6 + n);
		if (off + n < size) {
			read_for(2);
			usleep(22000);	/* 115200-baud wire pacing */
		}
		off += n;
	}
	/* The last segment makes the controller reboot into the patch; there
	 * is no EDL vendor event.  Give it time and wake it up. */
	read_for(200);
	usleep(500000);
	for (int i = 0; i < 15; i++) {
		unsigned char wake = 0xfd;
		read_for(100);
		cc_count = 0;
		send_raw(&wake, 1);
		read_for(20);
		{
			unsigned char rst[4] = { 0x01, 0x03, 0x0c, 0x00 };
			send_raw(rst, 4);
		}
		for (int t = 0; t < 250 && cc_count == 0; t += 10)
			read_for(10);
		if (cc_count)
			return 0;
	}
	return -1;
}

/* Fix NVM tags in place: tag 17 (HCI UART settings) SIBS off + 115200,
 * tag 27 deep sleep off. */
static int fix_nvm(unsigned char *buf, long size)
{
	if (size < 12 || buf[0] != 0x04)
		return -1;
	long end = size;
	int off = 4;
	if (off + 4 <= size && buf[off] == 0x02) {
		int len = buf[off + 1] | (buf[off + 2] << 8) | (buf[off + 3] << 16);
		long tags = off + 4;
		long tags_end = tags + len;
		if (tags_end > size) tags_end = size;
		long p = tags;
		while (p + 12 <= tags_end) {
			int tid = buf[p] | (buf[p + 1] << 8);
			int tlen = buf[p + 2] | (buf[p + 3] << 8);
			if (p + 12 + tlen > tags_end)
				break;
			unsigned char *d = buf + p + 12;
			if (tid == 17 && tlen >= 3) {
				d[0] &= ~0x80;	/* clear SIBS */
				d[2] = 0x00;	/* baud code 0 = 115200 */
			} else if (tid == 27 && tlen >= 1) {
				d[0] &= ~0x01;	/* deep sleep off */
			}
			p += 12 + tlen;
		}
	}
	(void)end;
	return 0;
}

static int download_nvm(const unsigned char *buf, long size)
{
	int off = 0, segs = (size + SEG_SIZE - 1) / SEG_SIZE;
	printf("qca-fwload: downloading NVM (%ld bytes, %d segments)\n", size, segs);
	while (off < size) {
		int n = size - off;
		if (n > SEG_SIZE) n = SEG_SIZE;
		unsigned char cmd[6 + SEG_SIZE];
		build_tlv_cmd(cmd, buf + off, n);
		vse_count = 0; vse_result = -1;
		cc_count = 0;
		send_raw(cmd, 6 + n);
		for (int t = 0; t < 1000 && vse_count == 0; t += 5)
			read_for(5);
		if (vse_count == 0) {
			printf("qca-fwload: NVM segment %d: no response\n", off / SEG_SIZE);
			return -2;
		}
		if (vse_result != 0) {
			printf("qca-fwload: NVM segment %d: result 0x%02x\n",
			       off / SEG_SIZE, vse_result);
			return -3;
		}
		if (cc_count == 0)
			read_for(5);
		off += n;
	}
	return 0;
}

int main(void)
{
	long psize = 0, nsize = 0;
	unsigned char *pbuf = load_file(PATCH_FW, &psize);
	unsigned char *nbuf = load_file(NVM_FW, &nsize);

	fd = open(TTY_DEV, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (fd < 0) {
		printf("qca-fwload: %s: %s\n", TTY_DEV, strerror(errno));
		return 0;
	}
	struct termios t;
	if (tcgetattr(fd, &t) == 0) {
		cfmakeraw(&t);
		t.c_cflag &= ~CRTSCTS;
		t.c_cflag |= CLOCAL | CREAD;
		cfsetispeed(&t, B115200);
		cfsetospeed(&t, B115200);
		tcsetattr(fd, TCSANOW, &t);
	}
	tcflush(fd, TCIOFLUSH);
	usleep(30000);

	if (wake_reset() < 0) {
		printf("qca-fwload: no HCI_Reset reply, skipping\n");
		close(fd);
		return 0;
	}
	if (edl_ver() < 0) {
		printf("qca-fwload: EDL version request failed, skipping\n");
		close(fd);
		return 0;
	}
	int expected = (pbuf && psize > 21) ? (pbuf[20] | (pbuf[21] << 8)) : -1;
	printf("qca-fwload: chip product=0x%08x patch=0x%04x rom=0x%04x soc=0x%08x (want patch 0x%04x)\n",
	       ver_product, ver_patch, ver_rom, ver_soc, expected);

	if (pbuf && expected >= 0 && ver_patch != expected) {
		if (download_patch(pbuf, psize) < 0) {
			printf("qca-fwload: patch download wait failed\n");
		} else if (wake_reset() < 0 || edl_ver() < 0) {
			printf("qca-fwload: chip not answering after patch\n");
		} else {
			printf("qca-fwload: patch applied, chip now reports patch=0x%04x\n",
			       ver_patch);
		}
	}
	if (nbuf && ver_patch == expected) {
		fix_nvm(nbuf, nsize);
		if (download_nvm(nbuf, nsize) == 0) {
			printf("qca-fwload: NVM downloaded\n");
			read_for(200);
			usleep(200000);
			if (wake_reset() < 0)
				printf("qca-fwload: warning: no reset reply after NVM\n");
			else
				printf("qca-fwload: controller ready\n");
		} else {
			printf("qca-fwload: NVM download failed\n");
		}
	} else if (nbuf) {
		printf("qca-fwload: patch version mismatch, NVM skipped\n");
	}
	close(fd);
	free(pbuf);
	free(nbuf);
	return 0;
}
