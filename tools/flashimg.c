/* flashimg - write a boot image to a partition and verify it by read-back.
 *
 * The Nova Native initramfs ships no dd(1)/reboot(1), so the native console
 * needs this small static helper to deploy a new boot image:
 *
 *   flashimg <image> <device> [--reboot]
 *
 * It streams the image, fsyncs, re-reads the same byte range and compares it
 * with the source before reporting success.  --reboot then triggers a normal
 * reboot(2) so the phone boots the new image.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

#define CHUNK (1 << 20)

static unsigned char src[CHUNK];
static unsigned char back[CHUNK];

int main(int argc, char **argv)
{
	int reboot_after = 0;
	const char *img, *dev;
	ssize_t n;
	int fi, fd;
	long long total = 0;

	if (argc >= 4 && !strcmp(argv[3], "--reboot"))
		reboot_after = 1;
	if (argc < 3) {
		fprintf(stderr, "usage: flashimg <image> <device> [--reboot]\n");
		return 2;
	}
	img = argv[1];
	dev = argv[2];

	fi = open(img, O_RDONLY);
	if (fi < 0) {
		fprintf(stderr, "flashimg: %s: %s\n", img, strerror(errno));
		return 1;
	}
	fd = open(dev, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "flashimg: %s: %s\n", dev, strerror(errno));
		close(fi);
		return 1;
	}

	while ((n = read(fi, src, sizeof(src))) > 0) {
		ssize_t off = 0;

		while (off < n) {
			ssize_t w = write(fd, src + off, (size_t)(n - off));

			if (w <= 0) {
				fprintf(stderr, "flashimg: write %s: %s\n", dev,
					strerror(errno));
				return 1;
			}
			off += w;
		}
		total += n;
	}
	if (n < 0) {
		fprintf(stderr, "flashimg: read %s: %s\n", img, strerror(errno));
		return 1;
	}
	if (fsync(fd) != 0) {
		fprintf(stderr, "flashimg: fsync %s: %s\n", dev, strerror(errno));
		return 1;
	}

	if (lseek(fi, 0, SEEK_SET) < 0 || lseek(fd, 0, SEEK_SET) < 0) {
		fprintf(stderr, "flashimg: seek: %s\n", strerror(errno));
		return 1;
	}
	while ((n = read(fi, src, sizeof(src))) > 0) {
		ssize_t off = 0;

		while (off < n) {
			ssize_t r = read(fd, back + off, (size_t)(n - off));

			if (r <= 0) {
				fprintf(stderr, "flashimg: verify read: %s\n",
					strerror(errno));
				return 1;
			}
			off += r;
		}
		if (memcmp(src, back, (size_t)n) != 0) {
			fprintf(stderr, "flashimg: verify mismatch at %lld\n",
				total);
			return 1;
		}
	}

	printf("flashimg: wrote %lld bytes to %s, read-back identical\n",
	       total, dev);
	close(fi);
	close(fd);

	if (reboot_after) {
		sync();
		printf("flashimg: rebooting\n");
		fflush(stdout);
		reboot(RB_AUTOBOOT);
	}
	return 0;
}
