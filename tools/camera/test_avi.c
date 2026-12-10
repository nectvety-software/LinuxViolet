/* Host test for the nova-camera AVI writer, with no camera attached.
 * Includes cam.c directly so the static AVI helpers are reachable.
 * Usage: test_avi <out-dir>   -> writes mjpg.avi and yuy2.avi */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <poll.h>
#include <linux/videodev2.h>

#include "cam.c"

static unsigned char jpg[65536];
static int jlen;

static void wr(void *ctx, void *data, int size)
{
	(void)ctx;
	memcpy(jpg + jlen, data, size);
	jlen += size;
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : "/tmp";
	char path[256];
	unsigned char img[64 * 48 * 3];

	for (int i = 0; i < (int)sizeof(img); i++)
		img[i] = (unsigned char)(i * 7);
	jlen = 0;
	if (!stbi_write_jpg_to_func(wr, NULL, 64, 48, 3, img, 90)) {
		printf("jpeg encode failed\n");
		return 1;
	}
	printf("jpeg bytes %d\n", jlen);

	snprintf(path, sizeof(path), "%s/mjpg.avi", dir);
	if (!avi_open(path, 64, 48, 1, 25)) {
		printf("mjpg avi open failed\n");
		return 1;
	}
	for (int i = 0; i < 25; i++)
		avi_frame(jpg, jlen);
	avi_close();

	unsigned char yuy[64 * 48 * 2];
	memset(yuy, 0x80, sizeof(yuy));
	snprintf(path, sizeof(path), "%s/yuy2.avi", dir);
	if (!avi_open(path, 64, 48, 0, 15)) {
		printf("yuy2 avi open failed\n");
		return 1;
	}
	for (int i = 0; i < 15; i++)
		avi_frame(yuy, (int)sizeof(yuy));
	avi_close();

	printf("avi written to %s\n", dir);
	return 0;
}
