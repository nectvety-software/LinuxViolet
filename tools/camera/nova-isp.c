/* nova-isp: built-in IMX586 (Qualcomm CAM) backend for nova-camera.
 *
 * Reuses the whole camctl CAM_REQ_MGR / CAM_SENSOR UAPI core by including
 * camctl.c in this translation unit, then keeps one streaming session open:
 * per frame it queues a fresh CRM UPDATE request with a new sync fence and
 * debayers the packed RAW10 quad-bayer output to RGB.
 *
 * Environment knobs (same as camctl): NOVA_CAM_SLOT (default 1),
 * NOVA_CAM_TP / NOVA_CAM_EXP / NOVA_CAM_GAIN / NOVA_CAM_LANECFG /
 * NOVA_CAM_LANEMASK / NOVA_CAM_SETTLE, plus:
 *   NOVA_ISP_CFA  quad pattern 0=RGGB (default) 1=BGGR 2=GRBG 3=GBRG
 *   NOVA_ISP_ROT  0/90/180/270 sensor-to-screen rotation (default 0)
 *   NOVA_ISP_BLACK black level subtracted from 10-bit values (default 64)
 */
#ifndef NOVA_ISP_C
#define NOVA_ISP_C

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "nova-isp.h"
#include <pthread.h>

#define main camctl_cli_main
#include "camctl.c"
#undef main

#define NISP_PREVIEW_W 1000
#define NISP_PREVIEW_H 750

/* Empty per-frame sensor packet: the sensor driver only forwards the
 * request id to CAM_REQ_MGR, which is what makes the CRM link slot READY
 * (every device in the link must add the req, otherwise traverse skips
 * forever and the ISP never applies the frame). */
#define CAM_SENSOR_PACKET_OPCODE_SENSOR_NOP 127

struct nisp_state {
	int open;
	unsigned slot, w, h, stride;
	size_t frame_bytes;
	int req_fd, sfd, isp_fd, cfd, sync_fd;
	int32_t sess, sdev_hdl, cdev_hdl, isp_hdl, link_hdl;
	int32_t frame_iommu, cdm_iommu, fence;
	int fence_pending;      /* update queued, fence not waited yet */
	int fence_alive;        /* sync object exists and needs destroy */
	int64_t req_id;
	int dumped;
	int sensor_started, csiphy_started, isp_started, linked, sync_created;
	struct membuf scfg, icfg, ucfg, snoop;
	struct membuf frames[3];   /* rotate: ISP never overwrites the
				    * buffer the UI is still debayering */
	int frame_i;
};

static struct nisp_state N;

/* ---------------- capture thread ----------------
 * The fence wait blocks for one sensor period (~80 ms); the preview
 * debayer and the UI draw take about as long on their own. Running the
 * CAM queue/wait loop in its own thread and handing frames to the UI
 * through double shadow buffers overlaps both, roughly doubling fps. */
static pthread_mutex_t cap_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cap_cv = PTHREAD_COND_INITIALIZER;
static pthread_t cap_tid;
static volatile int cap_run;
static volatile int thread_active;
static volatile int shadow_ready;
static unsigned char *latest;   /* newest ISP frame buffer (no copy) */

#include <time.h>
static long ms_between(struct timespec *a, struct timespec *b)
{
	return (b->tv_sec - a->tv_sec) * 1000 +
	       (b->tv_nsec - a->tv_nsec) / 1000000;
}

static int nisp_cfa(void) { return (int)env_long("NOVA_ISP_CFA", 0); }
static int nisp_rot(void)
{
	/* the sensor reads landscape while the phone is portrait; 90 puts
	 * the preview upright and lets crop-to-fill use almost the full
	 * sensor field of view */
	long r = env_long("NOVA_ISP_ROT", 90);
	if (r != 0 && r != 90 && r != 180 && r != 270)
		r = 90;
	return (int)r;
}
static unsigned nisp_black(void)
{
	long b = env_long("NOVA_ISP_BLACK", 64);
	return b > 0 && b < 1023 ? (unsigned)b : 0;
}

/* Digital gain applied after black level, 1x..16x (10-bit headroom). */
static unsigned nisp_gain(void)
{
	long g = env_long("NOVA_ISP_GAIN8", 4);
	if (g < 1)
		g = 1;
	if (g > 16)
		g = 16;
	return (unsigned)g;
}

/* ------------------------------------------------------------------ raw */

static unsigned raw10_at(const unsigned char *p, unsigned stride,
			 unsigned x, unsigned y)
{
	const unsigned char *r = p + (size_t)y * stride + (x >> 2) * 5;
	switch (x & 3) {
	case 0: return r[0] | ((unsigned)(r[4] & 3) << 8);
	case 1: return r[1] | ((unsigned)(r[4] & 0xc) << 6);
	case 2: return r[2] | ((unsigned)(r[4] & 0x30) << 4);
	default: return r[3] | ((unsigned)(r[4] & 0xc0) << 2);
	}
}

/* quad color in the RGGB/BGGR/GRBG/GBRG quad grid, indexed by
 * (quad_x & 1, quad_y & 1): 0=R, 1=G, 2=B */
static unsigned quad_color(int cfa, int qx, int qy)
{
	static const unsigned pat[4][2][2] = {
		{ { 0, 1 }, { 1, 2 } },     /* RGGB */
		{ { 2, 1 }, { 1, 0 } },     /* BGGR */
		{ { 1, 0 }, { 2, 1 } },     /* GRBG */
		{ { 1, 2 }, { 0, 1 } },     /* GBRG */
	};
	return pat[cfa & 3][qy & 1][qx & 1];
}


/* Preview RGB: 1000x750 landscape, or 750x1000 portrait when the image
 * is rotated 90/270 to match the portrait panel. Each output pixel = one
 * 2x2 quad block average, channels picked from the four CFA quads. */
static unsigned char nprev[NISP_PREVIEW_W * NISP_PREVIEW_H * 3];
static int nprev_w = NISP_PREVIEW_W, nprev_h = NISP_PREVIEW_H;
static int nprev_ok;

/* Photo RGB: half resolution (w/2 x h/2) bilinear debayer, static buffer. */
static unsigned char *nphoto;

/* Fast packed-RAW10 unpack helpers. Quad-level preview sampling always
 * walks even raw coordinates (x step 4 = one CFA block), so the per-pixel
 * 4-case switch of raw10_at() is unnecessary - walk the 5-byte groups and
 * extract the two even positions of each group. */
static unsigned raw8(unsigned v10, unsigned black, unsigned gain)
{
	unsigned d = v10 > black ? v10 - black : 0;
	unsigned g = (d * gain) >> 2;
	return g > 255 ? 255 : g;
}

static void raw10_row_even(const unsigned char *row, unsigned quads,
			   uint16_t *out)
{
	/* unpack the even-x pixels (quad positions) of one raw row */
	const unsigned char *g = row;
	for (unsigned k = 0; k < quads / 2; k++) {
		out[2 * k] = (uint16_t)(g[0] | ((g[4] & 3) << 8));
		out[2 * k + 1] = (uint16_t)(g[2] | ((g[4] & 0x30) << 4));
		g += 5;
	}
}

/* source-oriented preview (rot 0 layout): 1000x750, one pixel per 2x2
 * quad block, channels from the four CFA quads */
static unsigned char nsrc[NISP_PREVIEW_W * NISP_PREVIEW_H * 3];

static void nisp_build_preview(const unsigned char *raw)
{
	int rot = nisp_rot();
	int cfa = nisp_cfa();
	unsigned black = nisp_black();
	unsigned gain = nisp_gain();
	unsigned qw = N.w / 2, qh = N.h / 2;
	static uint16_t rowA[2016], rowB[2016];   /* quad-wide lines */

	int spw = NISP_PREVIEW_W, sph = NISP_PREVIEW_H;
	for (int py = 0; py < sph; py++) {
		unsigned ry = (unsigned)py * 2 * 2;      /* raw y of quad row 2*py */
		if (ry + 2 >= N.h)
			ry = N.h - 2;
		raw10_row_even(raw + (size_t)ry * N.stride,
			       qw, rowA);
		raw10_row_even(raw + (size_t)(ry + 2) * N.stride,
			       qw, rowB);
		unsigned char *out = nsrc + (size_t)py * spw * 3;
		/* channel ids are constant per row (qx is always even) */
		unsigned ca0 = quad_color(cfa, 0, py * 2);
		unsigned ca1 = quad_color(cfa, 1, py * 2);
		unsigned cb0 = quad_color(cfa, 0, py * 2 + 1);
		unsigned cb1 = quad_color(cfa, 1, py * 2 + 1);
		for (int px = 0; px < spw; px++) {
			unsigned qx = (unsigned)px * 2;
			if (qx + 1 >= qw)
				qx = qw - 2;
			unsigned chv[3] = { 0, 0, 0 };
			chv[ca0] += raw8(rowA[qx], black, gain);
			chv[ca1] += raw8(rowA[qx + 1], black, gain);
			chv[cb0] += raw8(rowB[qx], black, gain);
			chv[cb1] += raw8(rowB[qx + 1], black, gain);
			/* each channel sampled once; green twice */
			out[px * 3] = (unsigned char)(chv[0] > 255 ? 255 : chv[0]);
			out[px * 3 + 1] =
				(unsigned char)(chv[1] / 2 > 255 ? 255 :
							chv[1] / 2);
			out[px * 3 + 2] =
				(unsigned char)(chv[2] > 255 ? 255 : chv[2]);
		}
	}

	/* rotate the small RGB buffer into the final preview */
	if (rot == 0) {
		memcpy(nprev, nsrc, (size_t)spw * sph * 3);
		nprev_w = spw;
		nprev_h = sph;
	} else if (rot == 180) {
		nprev_w = spw;
		nprev_h = sph;
		for (int y = 0; y < sph; y++) {
			const unsigned char *s = nsrc + (size_t)(sph - 1 - y) *
						 spw * 3;
			unsigned char *d = nprev + (size_t)y * spw * 3;
			for (int x = 0; x < spw; x++) {
				d[x * 3] = s[(spw - 1 - x) * 3];
				d[x * 3 + 1] = s[(spw - 1 - x) * 3 + 1];
				d[x * 3 + 2] = s[(spw - 1 - x) * 3 + 2];
			}
		}
	} else {
		/* 90 / 270: transpose + flip; result is HxW = 750x1000 */
		nprev_w = sph;
		nprev_h = spw;
		for (int y = 0; y < spw; y++) {
			const unsigned char *s = nsrc + (size_t)y * spw * 3;
			for (int x = 0; x < sph; x++) {
				unsigned char *d;
				int dx, dy;
				if (rot == 90) {
					dx = sph - 1 - x;
					dy = y;
				} else {
					dx = x;
					dy = spw - 1 - y;
				}
				d = nprev + (size_t)dy * nprev_w * 3 +
				    dx * 3;
				d[0] = s[x * 3];
				d[1] = s[x * 3 + 1];
				d[2] = s[x * 3 + 2];
			}
		}
	}
	nprev_ok = 1;
}

static int nisp_build_photo(const unsigned char *raw)
{
	int rot = nisp_rot();
	int cfa = nisp_cfa();
	unsigned black = nisp_black();
	unsigned gain = nisp_gain();
	unsigned qw = N.w / 2, qh = N.h / 2;
	size_t n = (size_t)qw * qh;

	unsigned char *img = malloc(n * 3);
	unsigned short *ch[3] = {
		malloc(n * sizeof(short)), malloc(n * sizeof(short)),
		malloc(n * sizeof(short)) };
	if (!img || !ch[0] || !ch[1] || !ch[2]) {
		free(img);
		for (int i = 0; i < 3; i++)
			free(ch[i]);
		return -1;
	}

	/* pass 1: sample each quad into its CFA channel */
	for (unsigned qy = 0; qy < qh; qy++) {
		unsigned short *r0 = ch[0] + (size_t)qy * qw;
		unsigned short *r1 = ch[1] + (size_t)qy * qw;
		unsigned short *r2 = ch[2] + (size_t)qy * qw;
		for (unsigned qx = 0; qx < qw; qx++) {
			unsigned v = raw10_at(raw, N.stride, qx * 2, qy * 2);
			unsigned d = v > black ? v - black : 0;
			unsigned g = ((d * gain) >> 2);
			if (g > 255)
				g = 255;
			unsigned c = quad_color(cfa, (int)(qx & 1),
						(int)(qy & 1));
			r0[qx] = (unsigned short)(c == 0 ? g : 0);
			r1[qx] = (unsigned short)(c == 1 ? g : 0);
			r2[qx] = (unsigned short)(c == 2 ? g : 0);
		}
	}

	/* pass 2: bilinear fill for channels missing at this position */
	static const int off[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 },
				       { 0, 1 } };
	for (unsigned qy = 0; qy < qh; qy++) {
		for (unsigned qx = 0; qx < qw; qx++) {
			unsigned self = quad_color(cfa, (int)(qx & 1),
						   (int)(qy & 1));
			size_t i = (size_t)qy * qw + qx;
			for (int c = 0; c < 3; c++) {
				if (c == (int)self || (c == 1 && self == 1))
					continue;
				unsigned sum = 0, cnt = 0;
				for (int k = 0; k < 4; k++) {
					int nx = (int)qx + off[k][0];
					int ny = (int)qy + off[k][1];
					if (nx < 0 || ny < 0 ||
					    nx >= (int)qw || ny >= (int)qh)
						continue;
					size_t ni = (size_t)ny * qw + nx;
					if (ch[c][ni]) {
						sum += ch[c][ni];
						cnt++;
					}
				}
				if (cnt)
					ch[c][i] =
						(unsigned short)(sum / cnt);
			}
		}
	}

	/* apply rotation while writing packed RGB */
	int pw = rot == 90 || rot == 270 ? (int)qh : (int)qw;
	int ph = rot == 90 || rot == 270 ? (int)qw : (int)qh;
	for (int y = 0; y < ph; y++) {
		unsigned char *out = img + (size_t)y * pw * 3;
		for (int x = 0; x < pw; x++) {
			unsigned qx, qy;
			int hx, hy;
			switch (rot) {
			case 90:  hx = y; hy = (int)qh - 1 - x; break;
			case 180: hx = (int)qw - 1 - x;
				  hy = (int)qh - 1 - y; break;
			case 270: hx = (int)qw - 1 - y; hy = x; break;
			default:  hx = x; hy = y; break;
			}
			size_t si = (size_t)hy * qw + hx;
			out[x * 3 + 0] = (unsigned char)ch[0][si];
			out[x * 3 + 1] = (unsigned char)ch[1][si];
			out[x * 3 + 2] = (unsigned char)ch[2][si];
		}
	}

	free(ch[0]);
	free(ch[1]);
	free(ch[2]);
	free(nphoto);
	nphoto = img;
	return 0;
}


static int nisp_queue_next(void);

static void *nisp_cap_thread(void *arg)
{
	(void)arg;
	long frames = 0;
	while (cap_run) {
		if (!N.open || !N.req_fd) {
			usleep(50000);
			continue;
		}
		struct timespec t0, t1, t2;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		if (nisp_queue_next() < 0) {
			usleep(20000);
			continue;
		}
		uint32_t wr = 0;
		int rc = cam_sync_wait_fence(N.sync_fd, N.fence, 2000, &wr);
		if (rc < 0 || wr) {
			if (rc < 0)
				printf("nova-isp: fence wait failed: %s\n",
				       strerror(-rc));
			else
				printf("nova-isp: fence not signalled: %u\n",
				       wr);
			cam_sync_destroy(N.sync_fd, N.fence);
			N.fence_alive = 0;
			N.fence_pending = 0;
			continue;
		}
		cam_sync_destroy(N.sync_fd, N.fence);
		N.fence_alive = 0;
		N.fence_pending = 0;
		clock_gettime(CLOCK_MONOTONIC, &t1);
		/* the ISP owns 3 rotating buffers, so the buffer just
		 * written is not reused for another 2 sensor periods -
		 * hand its address to the UI thread without copying */
		latest = N.frames[N.frame_i].addr;
		if (frames == 0)
			write_file("/tmp/isp_dump1.raw", latest,
				   N.frame_bytes);
		clock_gettime(CLOCK_MONOTONIC, &t2);
		pthread_mutex_lock(&cap_mu);
		shadow_ready = 1;
		pthread_cond_signal(&cap_cv);
		pthread_mutex_unlock(&cap_mu);
		frames++;
		if (frames % 15 == 0)
			printf("nova-isp: frame %ld queue=%ldms hand=%ldms\n",
			       frames, ms_between(&t0, &t1),
			       ms_between(&t1, &t2));
	}
	return NULL;
}

/* ------------------------------------------------------------------ api */

static int nisp_queue_next(void)
{
	int rc = cam_sync_create(N.sync_fd, "nova-isp-frame", &N.fence);
	if (rc < 0)
		return -1;
	N.fence_alive = 1;
	N.req_id++;
	N.frame_i = (N.frame_i + 1) % 3;
	rc = isp_send_update(N.isp_fd, N.req_fd, N.sess, N.isp_hdl,
			     N.link_hdl, N.req_id, N.frames[N.frame_i].handle,
			     N.w, N.h, N.stride, N.fence, N.cdm_iommu,
			     &N.ucfg);
	if (rc < 0) {
		cam_sync_destroy(N.sync_fd, N.fence);
		N.fence_alive = 0;
		return -1;
	}
	/* the sensor must also add this req to the CRM link, or the slot
	 * never becomes READY and the ISP never applies the frame */
	struct cam_packet *pkt = (void *)N.snoop.addr;
	uint32_t payload_off =
		(uint32_t)((uint8_t *)&pkt->payload - (uint8_t *)pkt);
	memset(N.snoop.addr, 0, 0x400);
	pkt->header.op_code = CAM_SENSOR_PACKET_OPCODE_SENSOR_NOP;
	pkt->header.size = 0x400;
	pkt->header.request_id = N.req_id;
	pkt->cmd_buf_offset = 0;
	pkt->num_cmd_buf = 0;
	pkt->io_configs_offset = 0x400 - payload_off;
	pkt->num_io_configs = 0;
	struct cam_config_dev_cmd cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.session_handle = N.sess;
	cfg.dev_handle = N.sdev_hdl;
	cfg.packet_handle = N.snoop.handle;
	if (cam_ioctl(N.sfd, CAM_CONFIG_DEV, &cfg, sizeof(cfg)) < 0) {
		printf("nova-isp: sensor NOP req %lld failed: %s\n",
		       (long long)N.req_id, strerror(errno));
		cam_sync_destroy(N.sync_fd, N.fence);
		N.fence_alive = 0;
		return -1;
	}
	N.fence_pending = 1;
	return 0;
}

static void nisp_teardown(void)
{
	if (thread_active) {
		cap_run = 0;
		pthread_join(cap_tid, NULL);
		thread_active = 0;
	}
	if (N.sensor_started)
		cam_startstop(N.sfd, N.sess, N.sdev_hdl, CAM_STOP_DEV);
	if (N.isp_started)
		cam_startstop(N.isp_fd, N.sess, N.isp_hdl, CAM_STOP_DEV);
	if (N.csiphy_started)
		cam_startstop(N.cfd, N.sess, N.cdev_hdl, CAM_STOP_DEV);
	if (N.linked)
		crm_unlink(N.req_fd, N.sess, N.link_hdl);
	if (N.isp_hdl > 0)
		cam_release_dev(N.isp_fd, N.sess, N.isp_hdl);
	if (N.cdev_hdl > 0)
		cam_release_dev(N.cfd, N.sess, N.cdev_hdl);
	if (N.sdev_hdl > 0)
		cam_release_dev(N.sfd, N.sess, N.sdev_hdl);
	if (N.fence_alive && N.sync_created)
		cam_sync_destroy(N.sync_fd, N.fence);
	N.fence_alive = 0;
	cam_free(&N.ucfg);
	cam_free(&N.icfg);
	for (int i = 0; i < 3; i++)
		cam_free(&N.frames[i]);
	cam_free(&N.scfg);
	cam_free(&N.snoop);
	if (N.sfd >= 0)
		close(N.sfd);
	if (N.cfd >= 0)
		close(N.cfd);
	if (N.isp_fd >= 0)
		close(N.isp_fd);
	if (N.sync_fd >= 0)
		close(N.sync_fd);
	if (N.req_fd >= 0) {
		struct cam_req_mgr_session_info s;
		memset(&s, 0, sizeof(s));
		s.session_hdl = N.sess;
		cam_ioctl(N.req_fd, CAM_REQ_MGR_DESTROY_SESSION, &s,
			  sizeof(s));
		close(N.req_fd);
	}
	free(nphoto);
	nphoto = NULL;
	latest = NULL;
	shadow_ready = 0;
	nprev_ok = 0;
	memset(&N, 0, sizeof(N));
}

int nisp_open(int w, int h)
{
	if (N.open)
		return 0;
	/* the app's stdout is redirected to a log file (fully buffered);
	 * unbuffer it so bring-up logs are visible over SSH */
	setvbuf(stdout, NULL, _IONBF, 0);
	memset(&N, 0, sizeof(N));
	N.req_fd = N.sfd = N.isp_fd = N.cfd = N.sync_fd = -1;
	N.sess = N.sdev_hdl = N.cdev_hdl = N.isp_hdl = N.link_hdl = -1;
	N.scfg.fd = N.scfg.ctl_fd = -1;
	N.icfg.fd = N.icfg.ctl_fd = -1;
	N.ucfg.fd = N.ucfg.ctl_fd = -1;
	for (int i = 0; i < 3; i++)
		N.frames[i].fd = N.frames[i].ctl_fd = -1;
	if (w < 64 || h < 64 || w > 4000 || h > 3000 || (w & 3)) {
		printf("nova-isp: bad size %dx%d\n", w, h);
		return -1;
	}
	N.w = (unsigned)w;
	N.h = (unsigned)h;
	const unsigned slave = 0x34;

	N.slot = (unsigned)env_long("NOVA_CAM_SLOT", 1);
	char sdev[64];
	if (find_sensor_dev(N.slot, sdev, sizeof(sdev)) < 0) {
		printf("nova-isp: no sensor subdev for slot %u\n", N.slot);
		return -1;
	}
	unsigned csiphy_slot = 0;
	struct cam_sensor_query_cap scap;
	if (query_caps(sdev, &scap) == 0)
		csiphy_slot = scap.csiphy_slot_id;

	char ispdev[64];
	if (find_dev_by_driver("cam-isp", ispdev, sizeof(ispdev)) < 0) {
		printf("nova-isp: no cam-isp node\n");
		return -1;
	}
	N.stride = (N.w * 10 / 8 + 15) & ~15u;
	N.frame_bytes = (size_t)N.stride * N.h;
	printf("nova-isp: slot %u -> %s, %ux%u RAW10, csiphy %u\n",
	       N.slot, sdev, N.w, N.h, csiphy_slot);

	if (cam_session_open(&N.req_fd, &N.sess) < 0)
		goto fail;
	N.sfd = open(sdev, O_RDWR);
	if (N.sfd < 0) {
		printf("nova-isp: open %s failed\n", sdev);
		goto fail;
	}
	if (sensor_probe_fd(N.sfd, N.req_fd, N.slot, "imx586", slave,
			    0x0016, 0x0586) < 0)
		goto fail;
	if (cam_acquire_dev(N.sfd, N.sess, &N.sdev_hdl) < 0)
		goto fail;

	if (cam_alloc_ctl(N.req_fd, &N.scfg, 0x8000) < 0)
		goto fail;
	N.snoop.fd = N.snoop.ctl_fd = -1;
	if (cam_alloc_ctl(N.req_fd, &N.snoop, 0x1000) < 0)
		goto fail;
	const uint32_t CMD_OFF = 0x2000;
	long tp = env_long("NOVA_CAM_TP", -1);
	long exp = env_long("NOVA_CAM_EXP", -1);
	long gain = env_long("NOVA_CAM_GAIN", -1);
	struct imx586_reg *regs = NULL;
	unsigned nregs = imx586_mode_4000x3000_count;
	unsigned extra = (tp >= 0 && tp <= 4) + (exp >= 0 ? 2 : 0) +
		(gain >= 0 ? 2 : 0);
	if (extra) {
		regs = calloc(nregs + extra, sizeof(*regs));
		if (!regs)
			goto fail;
		memcpy(regs, imx586_mode_4000x3000, nregs * sizeof(*regs));
		if (tp >= 0 && tp <= 4) {
			regs[nregs].reg = 0x0600;
			regs[nregs].val = (uint8_t)tp;
			nregs++;
			printf("nova-isp: test pattern 0x0600 = %ld\n", tp);
		}
		if (exp >= 0) {
			regs[nregs].reg = 0x0202;
			regs[nregs].val = (uint8_t)((exp >> 8) & 0xff);
			regs[nregs + 1].reg = 0x0203;
			regs[nregs + 1].val = (uint8_t)(exp & 0xff);
			nregs += 2;
		}
		if (gain >= 0) {
			regs[nregs].reg = 0x0204;
			regs[nregs].val = (uint8_t)((gain >> 8) & 0xff);
			regs[nregs + 1].reg = 0x0205;
			regs[nregs + 1].val = (uint8_t)(gain & 0xff);
			nregs += 2;
		}
	}
	uint32_t len = build_reg_cmd((uint8_t *)N.scfg.addr + CMD_OFF, slave,
				     regs ? regs : imx586_mode_4000x3000,
				     nregs);
	free(regs);
	if (cam_send_cfg(N.sfd, N.sess, N.sdev_hdl, &N.scfg,
			 CAM_SENSOR_PKT_INITIAL_CONFIG, CMD_OFF, len) < 0)
		goto fail;
	static const struct imx586_reg streamon[] = {
		{ IMX586_REG_MODE_SELECT, IMX586_MODE_STREAMING },
	};
	len = build_reg_cmd((uint8_t *)N.scfg.addr + CMD_OFF, slave,
			    streamon, 1);
	if (cam_send_cfg(N.sfd, N.sess, N.sdev_hdl, &N.scfg,
			 CAM_SENSOR_PKT_STREAMON, CMD_OFF, len) < 0)
		goto fail;

	if (csiphy_config(N.req_fd, N.sess, csiphy_slot, &N.cfd,
			  &N.cdev_hdl) < 0)
		goto fail;

	N.isp_fd = open(ispdev, O_RDWR);
	if (N.isp_fd < 0)
		goto fail;
	if (isp_acquire(N.isp_fd, N.sess, N.w, N.h, &N.isp_hdl,
			&N.frame_iommu, &N.cdm_iommu) < 0)
		goto fail;

	int rc = 0;
	for (int i = 0; i < 3; i++) {
		rc = cam_alloc_ctl_map(N.req_fd, &N.frames[i],
				       (size_t)((N.frame_bytes + 0xfff) &
						~0xffull) + 0x1000,
				       CAM_MEM_FLAG_HW_READ_WRITE |
				       CAM_MEM_FLAG_UMD_ACCESS |
				       CAM_MEM_FLAG_PIXEL_BUF_TYPE,
				       N.frame_iommu);
		if (rc < 0)
			goto fail;
	}
	N.frame_i = 0;

	if (cam_sync_open(&N.sync_fd) < 0)
		goto fail;
	N.sync_created = 1;

	/* INIT packet is config-only (no fence travels on it) */
	if (isp_send_init(N.isp_fd, N.sess, N.isp_hdl, N.req_fd,
			  N.frames[0].handle, N.w, N.h, N.stride, 0,
			  N.cdm_iommu, &N.icfg) < 0)
		goto fail;

	int32_t devs[2] = { N.sdev_hdl, N.isp_hdl };
	if (crm_link(N.req_fd, N.sess, devs, 2, &N.link_hdl) < 0)
		goto fail;
	N.linked = 1;

	/* Nothing is queued before CAM_START_DEV: the start-time apply of
	 * a pre-queued request bypasses CRM accounting and permanently
	 * wedges the link traverse (rd_idx never advances), which is why
	 * per-frame requests were never applied before. All frames are
	 * queued through CRM from nisp_frame(). */

	if (cam_startstop(N.isp_fd, N.sess, N.isp_hdl, CAM_START_DEV) < 0)
		goto fail;
	N.isp_started = 1;
	if (cam_startstop(N.cfd, N.sess, N.cdev_hdl, CAM_START_DEV) < 0)
		goto fail;
	N.csiphy_started = 1;
	if (cam_startstop(N.sfd, N.sess, N.sdev_hdl, CAM_START_DEV) < 0)
		goto fail;
	N.sensor_started = 1;

	N.open = 1;
	N.req_id = 0;
	shadow_ready = 0;
	cap_run = 1;
	if (pthread_create(&cap_tid, NULL, nisp_cap_thread, NULL) != 0) {
		cap_run = 0;
		goto fail;
	}
	thread_active = 1;
	printf("nova-isp: streaming, capture thread running\n");
	return 0;

fail:
	nisp_teardown();
	return -1;
}

int nisp_is_open(void) { return N.open; }
int nisp_width(void) { return (int)N.w; }
int nisp_height(void) { return (int)N.h; }

/* Wait for one frame. 1 = ok, 0 = timeout, -1 = error.
 *
 * Every frame is queued through CRM while streaming (SCHED_REQ + ISP
 * UPDATE + sensor NOP). With nothing pre-queued at START the CRM link
 * accounting starts clean, so the traverse can mark slots applied and
 * advance rd_idx - this unlocks real per-frame streaming instead of the
 * previous ~0.53 s full bring-up per frame.
 */
/* Consume the freshest captured frame (or wait up to timeout for one).
 * 1 = frame ready, 0 = timeout, -1 = error. The CAM pipeline itself runs
 * in nisp_cap_thread(). */
int nisp_frame(void)
{
	if (!N.open)
		return -1;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_nsec += 400 * 1000000;
	if (ts.tv_nsec >= 1000000000) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000;
	}
	pthread_mutex_lock(&cap_mu);
	while (!shadow_ready && cap_run) {
		if (pthread_cond_timedwait(&cap_cv, &cap_mu, &ts) == ETIMEDOUT)
			break;
	}
	int got = shadow_ready;
	if (got)
		shadow_ready = 0;
	unsigned char *fr = latest;
	pthread_mutex_unlock(&cap_mu);
	if (!got || !fr)
		return 0;
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	nisp_build_preview(fr);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	static long n;
	if (++n % 15 == 0)
		printf("nova-isp: ui debayer=%ldms\n", ms_between(&t0, &t1));
	return 1;
}

int nisp_preview_rgb(const unsigned char **rgb, int *w, int *h)
{
	if (!nprev_ok)
		return -1;
	*rgb = nprev;
	*w = nprev_w;
	*h = nprev_h;
	return 0;
}

/* Full-resolution debayered RGB; 0 = ok. Caller must not free. */
int nisp_photo_rgb(const unsigned char **rgb, int *w, int *h)
{
	if (!N.open || !latest)
		return -1;
	if (nisp_build_photo(latest) < 0)
		return -1;
	int rot = nisp_rot();
	*w = rot == 90 || rot == 270 ? (int)(N.h / 2) : (int)(N.w / 2);
	*h = rot == 90 || rot == 270 ? (int)(N.w / 2) : (int)(N.h / 2);
	*rgb = nphoto;
	return 0;
}

void nisp_close(void)
{
	if (!N.req_fd && !N.sfd && !N.isp_fd && !N.cfd && !N.sync_fd)
		return;
	nisp_teardown();
}

#endif /* NOVA_ISP_C */
