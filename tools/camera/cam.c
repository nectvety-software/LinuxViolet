/* UVC camera core: V4L2 capture, JPEG stills, MJPEG/YUY2 AVI writer. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <poll.h>
#include <linux/videodev2.h>

#include "cam.h"

#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "vendor/stb_image_write.h"

#define MAX_BUFS 4
#define MAX_FRAME (8 * 1024 * 1024)

struct vbuf {
	void *mem;
	size_t len;
};

static int fd = -1;
static char dev_path[32];
static int width, height;
static uint32_t pixfmt;
static int fps = 30;
static struct vbuf bufs[MAX_BUFS];
static int nbufs;
static int streaming;
static int opened;

static unsigned char *frame_buf;
static int frame_cap;
static int frame_len;
static unsigned char *rgb;
static int rgb_cap, rgb_w, rgb_h;
static int rgb_valid;
static int rec_active;

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------------- device enumeration ---------------- */

static int name_is_video(const char *n)
{
	if (strncmp(n, "video", 5) || !n[5])
		return 0;
	for (const char *p = n + 5; *p; p++)
		if (*p < '0' || *p > '9')
			return 0;
	return 1;
}

static int num_of(const char *n)
{
	return atoi(n + 5);
}

/* Opening an unrelated node is not free: vidc (Venus) starts a PIL
 * firmware boot on open and blocks in D state for minutes on this
 * firmware-less initramfs. Only touch nodes bound to uvcvideo. */
static int is_uvc(const char *node)
{
	char p[96], drv[256];
	snprintf(p, sizeof(p), "/sys/class/video4linux/%s/device/driver", node);
	ssize_t n = readlink(p, drv, sizeof(drv) - 1);
	if (n <= 0)
		return 0;
	drv[n] = 0;
	const char *base = strrchr(drv, '/');
	return !strcmp(base ? base + 1 : drv, "uvcvideo");
}

/* the app only captures MJPEG/YUYV; this also keeps memory-to-memory
 * devices such as sde_rotator (VIDEO_CAPTURE + STREAMING) out of the list */
static int fmt_on(int f, uint32_t pf)
{
	struct v4l2_fmtdesc d;
	memset(&d, 0, sizeof(d));
	d.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	for (d.index = 0; ioctl(f, VIDIOC_ENUM_FMT, &d) == 0; d.index++)
		if (d.pixelformat == pf)
			return 1;
	return 0;
}

int cam_scan(char paths[][32], char names[][32], int max)
{
	DIR *d = opendir("/dev");
	if (!d)
		return 0;
	char found[32][32];
	int nf = 0;
	struct dirent *de;
	while ((de = readdir(d)) && nf < 32) {
		if (!name_is_video(de->d_name))
			continue;
		snprintf(found[nf], sizeof(found[0]), "%s", de->d_name);
		nf++;
	}
	closedir(d);
	/* sort by device number */
	for (int i = 1; i < nf; i++) {
		char key[32];
		snprintf(key, sizeof(key), "%s", found[i]);
		int j = i - 1;
		while (j >= 0 && num_of(found[j]) > num_of(key)) {
			snprintf(found[j + 1], sizeof(found[0]), "%s", found[j]);
			j--;
		}
		snprintf(found[j + 1], sizeof(found[0]), "%s", key);
	}

	int n = 0;
	for (int i = 0; i < nf && n < max; i++) {
		if (!is_uvc(found[i]))
			continue;
		char path[32];
		snprintf(path, sizeof(path), "/dev/%s", found[i]);
		int f = open(path, O_RDWR | O_NONBLOCK);
		if (f < 0)
			continue;
		struct v4l2_capability cap;
		memset(&cap, 0, sizeof(cap));
		if (ioctl(f, VIDIOC_QUERYCAP, &cap) < 0 ||
		    !(cap.capabilities & V4L2_CAP_VIDEO_CAPTURE) ||
		    !(cap.capabilities & V4L2_CAP_STREAMING) ||
		    (!fmt_on(f, V4L2_PIX_FMT_MJPEG) &&
		     !fmt_on(f, V4L2_PIX_FMT_YUYV))) {
			close(f);
			continue;
		}
		snprintf(paths[n], 32, "%s", path);
		snprintf(names[n], 32, "%s", (const char *)cap.card);
		n++;
		close(f);
	}
	return n;
}

/* ---------------- formats ---------------- */

static int fmt_supported(uint32_t pf)
{
	return fmt_on(fd, pf);
}

static void size_best(uint32_t pf, int maxw, int maxh, int fallback_any,
		      int *ow, int *oh)
{
	struct v4l2_frmsizeenum fs;
	memset(&fs, 0, sizeof(fs));
	fs.pixel_format = pf;
	int bw = 0, bh = 0, anyw = 0, anyh = 0;
	for (fs.index = 0; ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &fs) == 0; fs.index++) {
		if (fs.type != V4L2_FRMSIZE_TYPE_DISCRETE)
			continue;
		int w = (int)fs.discrete.width, h = (int)fs.discrete.height;
		if (!anyw || (int64_t)w * h < (int64_t)anyw * anyh) {
			anyw = w;
			anyh = h;
		}
		if (w <= maxw && h <= maxh &&
		    (int64_t)w * h > (int64_t)bw * bh) {
			bw = w;
			bh = h;
		}
	}
	if (!bw && fallback_any) {
		bw = anyw;
		bh = anyh;
	}
	*ow = bw;
	*oh = bh;
}

static int set_fmt(int w, int h, uint32_t pf)
{
	struct v4l2_format f;
	memset(&f, 0, sizeof(f));
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	f.fmt.pix.width = (uint32_t)w;
	f.fmt.pix.height = (uint32_t)h;
	f.fmt.pix.pixelformat = pf;
	f.fmt.pix.field = V4L2_FIELD_NONE;
	if (ioctl(fd, VIDIOC_S_FMT, &f) < 0)
		return -1;
	width = (int)f.fmt.pix.width;
	height = (int)f.fmt.pix.height;
	pixfmt = f.fmt.pix.pixelformat;
	if (width <= 0 || height <= 0)
		return -1;
	return 0;
}

static void get_fps(void)
{
	struct v4l2_streamparm p;
	memset(&p, 0, sizeof(p));
	p.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	if (ioctl(fd, VIDIOC_G_PARM, &p) == 0 &&
	    (p.parm.capture.capability & V4L2_CAP_TIMEPERFRAME) &&
	    p.parm.capture.timeperframe.numerator) {
		int64_t n = p.parm.capture.timeperframe.numerator;
		int64_t d = p.parm.capture.timeperframe.denominator;
		int v = (int)(d / n);
		if (v >= 1 && v <= 120)
			fps = v;
	}
}

/* ---------------- open / close / stream ---------------- */

int cam_open(const char *path)
{
	cam_close();
	fd = open(path, O_RDWR | O_NONBLOCK);
	if (fd < 0)
		return -1;
	snprintf(dev_path, sizeof(dev_path), "%s", path);

	int mj = fmt_supported(V4L2_PIX_FMT_MJPEG);
	int yu = fmt_supported(V4L2_PIX_FMT_YUYV);
	if (!mj && !yu) {
		close(fd);
		fd = -1;
		return -1;
	}
	uint32_t pf = mj ? V4L2_PIX_FMT_MJPEG : V4L2_PIX_FMT_YUYV;
	int w = 0, h = 0;
	size_best(pf, 1280, 720, 1, &w, &h);
	if (!w && set_fmt(640, 480, pf) < 0) {
		close(fd);
		fd = -1;
		return -1;
	}
	if (w && set_fmt(w, h, pf) < 0) {
		close(fd);
		fd = -1;
		return -1;
	}
	if (pixfmt != V4L2_PIX_FMT_MJPEG && pixfmt != V4L2_PIX_FMT_YUYV) {
		close(fd);
		fd = -1;
		return -1;
	}
	get_fps();
	opened = 1;
	rgb_valid = 0;
	return 0;
}

void cam_stop(void)
{
	if (fd < 0)
		return;
	if (streaming) {
		int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		ioctl(fd, VIDIOC_STREAMOFF, &type);
		streaming = 0;
	}
	for (int i = 0; i < nbufs; i++)
		if (bufs[i].mem)
			munmap(bufs[i].mem, bufs[i].len);
	nbufs = 0;
	if (fd >= 0) {
		struct v4l2_requestbuffers rb;
		memset(&rb, 0, sizeof(rb));
		rb.count = 0;
		rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		rb.memory = V4L2_MEMORY_MMAP;
		ioctl(fd, VIDIOC_REQBUFS, &rb);
	}
}

void cam_close(void)
{
	cam_stop();
	if (fd >= 0)
		close(fd);
	fd = -1;
	opened = 0;
	rgb_valid = 0;
}

int cam_is_open(void)
{
	return opened && fd >= 0;
}

int cam_start(void)
{
	if (fd < 0)
		return -1;
	cam_stop();
	struct v4l2_requestbuffers rb;
	memset(&rb, 0, sizeof(rb));
	rb.count = MAX_BUFS;
	rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	rb.memory = V4L2_MEMORY_MMAP;
	if (ioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 1)
		return -1;
	nbufs = (int)rb.count;
	if (nbufs > MAX_BUFS)
		nbufs = MAX_BUFS;
	for (int i = 0; i < nbufs; i++) {
		struct v4l2_buffer b;
		memset(&b, 0, sizeof(b));
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		b.memory = V4L2_MEMORY_MMAP;
		b.index = (uint32_t)i;
		if (ioctl(fd, VIDIOC_QUERYBUF, &b) < 0)
			return -1;
		bufs[i].len = b.length;
		bufs[i].mem = mmap(NULL, b.length, PROT_READ | PROT_WRITE,
				   MAP_SHARED, fd, (off_t)b.m.offset);
		if (bufs[i].mem == MAP_FAILED) {
			bufs[i].mem = NULL;
			return -1;
		}
		if (ioctl(fd, VIDIOC_QBUF, &b) < 0)
			return -1;
	}
	int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	if (ioctl(fd, VIDIOC_STREAMON, &type) < 0)
		return -1;
	streaming = 1;
	return 0;
}

int cam_frame(int timeout_ms, const void **data, int *len)
{
	if (fd < 0 || !streaming)
		return -1;
	struct pollfd p = { .fd = fd, .events = POLLIN };
	int pr = poll(&p, 1, timeout_ms);
	if (pr < 0)
		return -1;
	if (pr == 0)
		return 0;
	if (!(p.revents & POLLIN))
		return -1;

	struct v4l2_buffer b;
	memset(&b, 0, sizeof(b));
	b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	b.memory = V4L2_MEMORY_MMAP;
	if (ioctl(fd, VIDIOC_DQBUF, &b) < 0)
		return (errno == EAGAIN) ? 0 : -1;
	if (b.index >= (uint32_t)nbufs || !bufs[b.index].mem) {
		ioctl(fd, VIDIOC_QBUF, &b);
		return -1;
	}
	int n = (int)b.bytesused;
	if (n > 0 && (int)bufs[b.index].len <= MAX_FRAME) {
		if (frame_cap < n) {
			unsigned char *nb = realloc(frame_buf, (size_t)n);
			if (nb) {
				frame_buf = nb;
				frame_cap = n;
			}
		}
		if (frame_cap >= n)
			memcpy(frame_buf, bufs[b.index].mem, (size_t)n);
		else
			n = 0;
	}
	ioctl(fd, VIDIOC_QBUF, &b);
	if (n <= 0)
		return 0;
	frame_len = n;
	if (pixfmt == V4L2_PIX_FMT_MJPEG)
		rgb_valid = 0;   /* decoded on demand */
	*data = frame_buf;
	*len = n;
	return 1;
}

int cam_width(void) { return width; }
int cam_height(void) { return height; }
int cam_is_mjpeg(void) { return pixfmt == V4L2_PIX_FMT_MJPEG; }
int cam_fps(void) { return fps; }

/* ---------------- decode ---------------- */

static int ensure_rgb(int w, int h)
{
	size_t need = (size_t)w * (size_t)h * 3;
	if (need > (size_t)1280 * 1280 * 3 * 4)
		return -1;
	if (rgb_cap >= (int)need)
		return 0;
	unsigned char *nr = realloc(rgb, need);
	if (!nr)
		return -1;
	rgb = nr;
	rgb_cap = (int)need;
	return 0;
}

static inline unsigned char clamp8(int v)
{
	return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static int decode_yuyv(const unsigned char *src, int len)
{
	if (width <= 0 || height <= 0 || len < width * height * 2)
		return 0;
	if (ensure_rgb(width, height))
		return 0;
	unsigned char *o = rgb;
	const unsigned char *p = src;
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x += 2) {
			int y0 = p[0], u = p[1] - 128, y1 = p[2], v = p[3] - 128;
			p += 4;
			int r = (298 * (y0 - 16) + 409 * v + 128) >> 8;
			int g = (298 * (y0 - 16) - 100 * u - 208 * v + 128) >> 8;
			int b = (298 * (y0 - 16) + 516 * u + 128) >> 8;
			o[0] = clamp8(r);
			o[1] = clamp8(g);
			o[2] = clamp8(b);
			r = (298 * (y1 - 16) + 409 * v + 128) >> 8;
			g = (298 * (y1 - 16) - 100 * u - 208 * v + 128) >> 8;
			b = (298 * (y1 - 16) + 516 * u + 128) >> 8;
			o[3] = clamp8(r);
			o[4] = clamp8(g);
			o[5] = clamp8(b);
			o += 6;
		}
	}
	rgb_w = width;
	rgb_h = height;
	rgb_valid = 1;
	return 1;
}

int cam_decode(const void *data, int len, const unsigned char **out,
	       int *w, int *h)
{
	if (!data || len <= 0 || fd < 0)
		return 0;
	if (pixfmt == V4L2_PIX_FMT_MJPEG) {
		int iw = 0, ih = 0, comp = 0;
		unsigned char *img = stbi_load_from_memory(
			(const stbi_uc *)data, len, &iw, &ih, &comp, 3);
		if (!img)
			return 0;
		if (iw <= 0 || ih <= 0 || ensure_rgb(iw, ih)) {
			STBI_FREE(img);
			return 0;
		}
		memcpy(rgb, img, (size_t)iw * (size_t)ih * 3);
		STBI_FREE(img);
		rgb_w = iw;
		rgb_h = ih;
		rgb_valid = 1;
	} else {
		if (!decode_yuyv((const unsigned char *)data, len))
			return 0;
	}
	*out = rgb;
	*w = rgb_w;
	*h = rgb_h;
	return 1;
}

/* ---------------- still capture ---------------- */

static int save_jpeg_frame(const char *path, int timeout_ms)
{
	int64_t deadline = now_ms() + timeout_ms;
	while (now_ms() < deadline) {
		const void *data;
		int len;
		int r = cam_frame(200, &data, &len);
		if (r < 0)
			return 0;
		if (r == 0)
			continue;
		const unsigned char *p = data;
		if (len > 4 && p[0] == 0xff && p[1] == 0xd8) {
			FILE *f = fopen(path, "wb");
			if (!f)
				return 0;
			int ok = (int)fwrite(data, 1, (size_t)len, f) == len;
			fclose(f);
			return ok;
		}
	}
	return 0;
}

static int save_yuyv_frame(const char *path, int timeout_ms)
{
	int64_t deadline = now_ms() + timeout_ms;
	while (now_ms() < deadline) {
		const void *data;
		int len;
		int r = cam_frame(200, &data, &len);
		if (r < 0)
			return 0;
		if (r == 0)
			continue;
		const unsigned char *px;
		int w, h;
		if (!cam_decode(data, len, &px, &w, &h))
			continue;
		return stbi_write_jpg(path, w, h, 3, px, 92);
	}
	return 0;
}

int cam_save_still(const char *path)
{
	if (fd < 0 || rec_active)
		return 0;
	int pw = width, ph = height;
	uint32_t pf = pixfmt;
	int ok = 0;
	cam_stop();

	int sw = 0, sh = 0;
	size_best(pf, 4096, 3072, 0, &sw, &sh);
	if (sw && sh && set_fmt(sw, sh, pf) == 0 && cam_start() == 0) {
		ok = (pf == V4L2_PIX_FMT_MJPEG) ? save_jpeg_frame(path, 3000)
						: save_yuyv_frame(path, 3000);
		cam_stop();
	}

	if (set_fmt(pw, ph, pf) < 0) {
		char tmp[32];
		snprintf(tmp, sizeof(tmp), "%s", dev_path);
		cam_close();
		if (cam_open(tmp) == 0)
			cam_start();
		return ok;
	}
	cam_start();
	return ok;
}

int cam_save_preview(const char *path)
{
	if (pixfmt == V4L2_PIX_FMT_MJPEG && frame_buf && frame_len > 4 &&
	    frame_buf[0] == 0xff && frame_buf[1] == 0xd8) {
		FILE *f = fopen(path, "wb");
		if (!f)
			return 0;
		int ok = (int)fwrite(frame_buf, 1, (size_t)frame_len, f) == frame_len;
		fclose(f);
		return ok;
	}
	if (!rgb_valid || !rgb)
		return 0;
	int ok = stbi_write_jpg(path, rgb_w, rgb_h, 3, rgb, 92);
	return ok;
}

/* ---------------- AVI writer (MJPEG / YUY2, no audio) ---------------- */

struct avi_idx {
	int32_t off;
	uint32_t size;
};

static struct {
	FILE *f;
	int w, h, fps, mjpeg;
	int64_t t0;
	int64_t last_ms;
	int frames;
	struct avi_idx *idx;
	int idx_n, idx_cap;
	long riff_pos, avih_total_pos, strh_len_pos, movi_size_pos, movi_pos;
} av;

static void w4(const char *s)
{
	fwrite(s, 1, 4, av.f);
}

static void wu32(uint32_t v)
{
	fwrite(&v, 4, 1, av.f);
}

static void wu16(uint16_t v)
{
	fwrite(&v, 2, 1, av.f);
}

static void avi_headers(void)
{
	uint32_t maxf = (uint32_t)av.w * (uint32_t)av.h * 3u;
	w4("RIFF");
	av.riff_pos = ftell(av.f);
	wu32(0);
	w4("AVI ");
	/* LIST hdrl: 'hdrl' + avih(64) + LIST strl(12+64+48) */
	w4("LIST");
	wu32(4 + 64 + 124);
	w4("hdrl");
	w4("avih");
	wu32(56);
	wu32((uint32_t)(1000000 / (av.fps > 0 ? av.fps : 30)));
	wu32(maxf * (uint32_t)(av.fps > 0 ? av.fps : 30));
	wu32(0);
	wu32(0x10);                       /* AVIF_HASINDEX */
	av.avih_total_pos = ftell(av.f);
	wu32(0);                          /* dwTotalFrames, patched */
	wu32(0);                          /* initial frames */
	wu32(1);                          /* streams */
	wu32(maxf);
	wu32((uint32_t)av.w);
	wu32((uint32_t)av.h);
	for (int i = 0; i < 4; i++)
		wu32(0);

	w4("LIST");
	wu32(4 + 64 + 48);
	w4("strl");
	w4("strh");
	wu32(56);
	w4("vids");
	w4(av.mjpeg ? "MJPG" : "YUY2");
	wu32(0);
	wu16(0);
	wu16(0);
	wu32(0);
	wu32(1);                          /* dwScale */
	wu32((uint32_t)(av.fps > 0 ? av.fps : 30));
	wu32(0);
	av.strh_len_pos = ftell(av.f);
	wu32(0);                          /* dwLength, patched */
	wu32(maxf);
	wu32(0xffffffff);
	wu32(0);
	wu16(0); wu16(0);
	wu16((uint16_t)av.w); wu16((uint16_t)av.h);

	w4("strf");
	wu32(40);
	wu32(40);
	wu32((uint32_t)av.w);
	wu32((uint32_t)av.h);
	wu16(1);
	wu16((uint16_t)(av.mjpeg ? 24 : 16));
	w4(av.mjpeg ? "MJPG" : "YUY2");
	wu32(av.mjpeg ? maxf : (uint32_t)av.w * (uint32_t)av.h * 2u);
	wu32(0);
	wu32(0);
	wu32(0);
	wu32(0);

	w4("LIST");
	av.movi_size_pos = ftell(av.f);
	wu32(0);
	av.movi_pos = ftell(av.f);
	w4("movi");
}

static int avi_open(const char *path, int w, int h, int mjpeg, int fps)
{
	memset(&av, 0, sizeof(av));
	av.f = fopen(path, "wb+");
	if (!av.f)
		return 0;
	av.w = w;
	av.h = h;
	av.mjpeg = mjpeg;
	av.fps = fps > 0 ? fps : 30;
	av.t0 = now_ms();
	av.idx_cap = 256;
	av.idx = malloc(sizeof(struct avi_idx) * (size_t)av.idx_cap);
	if (!av.idx) {
		fclose(av.f);
		av.f = NULL;
		return 0;
	}
	avi_headers();
	return 1;
}

static int avi_frame(const void *data, int len)
{
	if (!av.f || len <= 0)
		return 0;
	if (av.idx_n == av.idx_cap) {
		int nc = av.idx_cap * 2;
		struct avi_idx *ni = realloc(av.idx, sizeof(struct avi_idx) * (size_t)nc);
		if (!ni)
			return 0;
		av.idx = ni;
		av.idx_cap = nc;
	}
	long at = ftell(av.f);
	w4("00dc");
	wu32((uint32_t)len);
	fwrite(data, 1, (size_t)len, av.f);
	if (len & 1)
		fputc(0, av.f);
	av.idx[av.idx_n].off = (int32_t)(at - av.movi_pos);
	av.idx[av.idx_n].size = (uint32_t)len;
	av.idx_n++;
	av.frames = av.idx_n;
	return 1;
}

static void avi_close(void)
{
	if (!av.f)
		return;
	long movi_end = ftell(av.f);
	long end_pos;
	w4("idx1");
	end_pos = ftell(av.f);
	wu32(0);
	for (int i = 0; i < av.idx_n; i++) {
		w4("00dc");
		wu32(0x10);
		wu32((uint32_t)av.idx[i].off);
		wu32(av.idx[i].size);
	}
	long file_end = ftell(av.f);
	uint32_t idx_size = (uint32_t)(file_end - end_pos - 4);
	uint32_t movi_size = (uint32_t)(movi_end - av.movi_pos);
	uint32_t riff_size = (uint32_t)(file_end - av.riff_pos - 4);
	fseek(av.f, av.riff_pos, SEEK_SET);
	wu32(riff_size);
	fseek(av.f, av.avih_total_pos, SEEK_SET);
	wu32((uint32_t)av.idx_n);
	fseek(av.f, av.strh_len_pos, SEEK_SET);
	wu32((uint32_t)av.idx_n);
	fseek(av.f, av.movi_size_pos, SEEK_SET);
	wu32(movi_size);
	fseek(av.f, end_pos, SEEK_SET);
	wu32(idx_size);
	fseek(av.f, 0, SEEK_END);
	fclose(av.f);
	free(av.idx);
	memset(&av, 0, sizeof(av));
}

/* ---------------- recording ---------------- */

int cam_record_start(const char *path)
{
	if (fd < 0 || rec_active)
		return 0;
	int mj = pixfmt == V4L2_PIX_FMT_MJPEG;
	int rfps = mj ? 25 : 15;
	if (!avi_open(path, width, height, mj, rfps))
		return 0;
	rec_active = 1;
	return 1;
}

int cam_record_frame(const void *data, int len)
{
	if (!rec_active || !av.f)
		return 0;
	int period = 1000 / (av.fps > 0 ? av.fps : 30);
	int64_t t = now_ms();
	if (av.frames > 0 && t - av.last_ms < period)
		return 0;
	av.last_ms = t;
	return avi_frame(data, len);
}

void cam_record_stop(void)
{
	if (!rec_active)
		return;
	rec_active = 0;
	avi_close();
}

int cam_is_recording(void)
{
	return rec_active;
}

int cam_record_seconds(void)
{
	if (!rec_active || !av.t0)
		return 0;
	return (int)((now_ms() - av.t0) / 1000);
}

