/* Tiny DRM framebuffer grabber: dumps the current scanout CRTC to a PPM file.
 * Useful on the phone where the shell debug loop only runs when the shell
 * itself owns the display. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>

int main(int argc, char **argv)
{
	const char *dev = argc > 2 ? argv[2] : "/dev/dri/card0";
	const char *out = argc > 1 ? argv[1] : "/tmp/drmshot.ppm";
	int fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "drmshot: open %s: %s\n", dev, strerror(errno));
		return 1;
	}

	struct drm_mode_card_res res;
	uint32_t crtcs[16], connectors[16], encoders[16], fbs[16];
	memset(&res, 0, sizeof(res));
	memset(crtcs, 0, sizeof(crtcs));
	memset(connectors, 0, sizeof(connectors));
	memset(encoders, 0, sizeof(encoders));
	memset(fbs, 0, sizeof(fbs));
	res.count_crtcs = 16;
	res.count_connectors = 16;
	res.count_encoders = 16;
	res.count_fbs = 16;
	res.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
	res.connector_id_ptr = (uint64_t)(uintptr_t)connectors;
	res.encoder_id_ptr = (uint64_t)(uintptr_t)encoders;
	res.fb_id_ptr = (uint64_t)(uintptr_t)fbs;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
		fprintf(stderr, "drmshot: GETRESOURCES: %s\n", strerror(errno));
		return 1;
	}

	for (uint32_t i = 0; i < res.count_crtcs && i < 16; i++) {
		struct drm_mode_crtc crtc;
		memset(&crtc, 0, sizeof(crtc));
		crtc.crtc_id = crtcs[i];
		if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &crtc) < 0)
			continue;
		if (!crtc.fb_id)
			continue;
		struct drm_mode_fb_cmd fb;
		memset(&fb, 0, sizeof(fb));
		fb.fb_id = crtc.fb_id;
		if (ioctl(fd, DRM_IOCTL_MODE_GETFB, &fb) < 0)
			continue;
		struct drm_mode_map_dumb md;
		memset(&md, 0, sizeof(md));
		md.handle = fb.handle;
		if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md) < 0)
			continue;
		size_t len = (size_t)fb.pitch * fb.height;
		uint8_t *m = mmap(NULL, len, PROT_READ, MAP_SHARED, fd,
				  (off_t)md.offset);
		if (m == MAP_FAILED)
			continue;
		FILE *f = fopen(out, "wb");
		if (!f)
			return 1;
		fprintf(f, "P6\n%u %u\n255\n", fb.width, fb.height);
		for (uint32_t y = 0; y < fb.height; y++) {
			uint8_t *row = m + (size_t)y * fb.pitch;
			for (uint32_t x = 0; x < fb.width; x++) {
				uint8_t r = row[x * 4 + 2];
				uint8_t g = row[x * 4 + 1];
				uint8_t b = row[x * 4 + 0];
				fputc(r, f);
				fputc(g, f);
				fputc(b, f);
			}
		}
		fclose(f);
		munmap(m, len);
		printf("drmshot: crtc %u fb %u %ux%u -> %s\n", crtcs[i],
		       fb.fb_id, fb.width, fb.height, out);
		close(fd);
		return 0;
	}
	fprintf(stderr, "drmshot: no active crtc framebuffer\n");
	close(fd);
	return 1;
}
