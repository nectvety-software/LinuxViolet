/* fmctl - tiny CLI for the QCA WCN3990 FM radio V4L2 device (/dev/radio0).
 *
 *   fmctl status          print current frequency, signal and stereo flag
 *   fmctl tune <MHz>      tune the receiver (87.5 - 108.0 MHz)
 *   fmctl info            query capabilities
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/videodev2.h>

#define FM_DEV "/dev/radio0"

static int open_radio(void)
{
	int fd = open(FM_DEV, O_RDWR);
	if (fd < 0) {
		fprintf(stderr, "fmctl: %s: %s\n", FM_DEV, strerror(errno));
		return -1;
	}
	return fd;
}

static void print_status(int fd)
{
	struct v4l2_frequency f;
	struct v4l2_tuner t;
	memset(&f, 0, sizeof(f));
	memset(&t, 0, sizeof(t));
	if (ioctl(fd, VIDIOC_G_FREQUENCY, &f) < 0) {
		perror("VIDIOC_G_FREQUENCY");
		return;
	}
	if (ioctl(fd, VIDIOC_G_TUNER, &t) < 0) {
		perror("VIDIOC_G_TUNER");
		return;
	}
	printf("freq=%.1f MHz signal=%d %s\n",
	       (double)f.frequency / 16.0 / 1000.0,
	       t.signal,
	       (t.rxsubchans & V4L2_TUNER_SUB_STEREO) ? "stereo" : "mono");
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: fmctl status | tune <MHz> | info\n");
		return 2;
	}
	int fd = open_radio();
	if (fd < 0)
		return 1;
	int rc = 0;

	if (!strcmp(argv[1], "status")) {
		print_status(fd);
	} else if (!strcmp(argv[1], "info")) {
		struct v4l2_capability cap;
		memset(&cap, 0, sizeof(cap));
		if (ioctl(fd, VIDIOC_QUERYCAP, &cap) < 0) {
			perror("VIDIOC_QUERYCAP");
			rc = 1;
		} else {
			printf("driver=%s card=%s caps=0x%08x\n",
			       cap.driver, cap.card, cap.device_caps);
		}
	} else if (!strcmp(argv[1], "tune") && argc >= 3) {
		double mhz = atof(argv[2]);
		struct v4l2_frequency f;
		memset(&f, 0, sizeof(f));
		f.tuner = 0;
		f.type = V4L2_TUNER_RADIO;
		f.frequency = (uint32_t)(mhz * 1000.0 * 16.0 + 0.5);
		if (mhz < 87.5 || mhz > 108.0) {
			fprintf(stderr, "fmctl: frequency out of range (87.5-108.0 MHz)\n");
			rc = 2;
		} else if (ioctl(fd, VIDIOC_S_FREQUENCY, &f) < 0) {
			fprintf(stderr, "fmctl: tune failed: %s\n", strerror(errno));
			rc = 1;
		} else {
			usleep(250000);
			print_status(fd);
		}
	} else {
		fprintf(stderr, "usage: fmctl status | tune <MHz> | info\n");
		rc = 2;
	}
	close(fd);
	return rc;
}
