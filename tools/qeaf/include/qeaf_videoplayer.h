/* QEAF QVF video player component (framework API v3+).
 *
 * The OS does not decode H.264/VP9 inside a .qeapp. QVF is the native video
 * container for apps: RGB565 frames compressed with LZ4 blocks (see the
 * existing examples/videoplayer-qeapp). This header turns that sample into a
 * reusable component:
 *
 *   static qeaf_videoplayer_t vp;
 *   qeaf_videoplayer_init(&vp, api);             // api v3+
 *   qeaf_videoplayer_open(&vp, "media/clip.qvf"); // file readable by read_file_part
 *   ...
 *   qeaf_videoplayer_advance(&vp, dt_ms);
 *   qeaf_videoplayer_draw(&vp, 0, 0, 720, 1560);
 *
 * No libc, no malloc, no image decoder beyond the tiny LZ4 block decoder.
 * There is no audio track in QVF and QEAPP ABI v7 has no audio output; a
 * silent video is the honest limit of this component.
 */
#ifndef QEAF_VIDEOPLAYER_H
#define QEAF_VIDEOPLAYER_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_api.h"

#define QEAF_VP_MAX_FRAMES 256
#define QEAF_VP_MAX_W 240
#define QEAF_VP_MAX_H 426
#define QEAF_VP_COMP_MAX (128u * 1024u)
#define QEAF_VP_DRAW_MAX_W 720

#define QEAF_VP_MAGIC0 'Q'
#define QEAF_VP_MAGIC1 'V'
#define QEAF_VP_MAGIC2 'F'
#define QEAF_VP_MAGIC3 '1'
#define QEAF_VP_VERSION 1u
#define QEAF_VP_CODEC_LZ4_RGB565 1u
#define QEAF_VP_HEADER_SIZE 32u
#define QEAF_VP_ENTRY_SIZE 8u

typedef struct {
	const qeaf_app_api_v3 *api;
	int open;
	int failed;
	int w;
	int h;
	int fps;
	int frames;
	int frame;
	int decoded;
	int loop;
	int elapsed_ms;
	uint32_t entry_off[QEAF_VP_MAX_FRAMES];
	uint16_t raw[QEAF_VP_MAX_W * QEAF_VP_MAX_H];
	uint16_t row[QEAF_VP_DRAW_MAX_W];
	uint8_t comp[QEAF_VP_COMP_MAX];
	char path[256];
	char note[40];
} qeaf_videoplayer_t;

static inline uint32_t qeaf_vp_rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint16_t qeaf_vp_rd16(const uint8_t *p)
{
	return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

/* LZ4 block decoder. Returns 0 when exactly dst_cap bytes were produced. */
static inline int qeaf_vp_lz4(const uint8_t *src, size_t src_len, uint8_t *dst,
			      size_t dst_cap)
{
	size_t ip = 0, op = 0;
	while (ip < src_len) {
		uint8_t token = src[ip++];
		size_t lit = (size_t)(token >> 4);
		if (lit == 15u) {
			uint8_t add;
			do {
				if (ip >= src_len)
					return -1;
				add = src[ip++];
				lit += add;
			} while (add == 255u);
		}
		if (lit > src_len - ip || lit > dst_cap - op)
			return -1;
		for (size_t k = 0; k < lit; k++)
			dst[op + k] = src[ip + k];
		ip += lit;
		op += lit;
		if (ip >= src_len)
			break;
		if (src_len - ip < 2u)
			return -1;
		uint16_t off = (uint16_t)(src[ip] | ((uint16_t)src[ip + 1] << 8));
		ip += 2;
		if (off == 0u || (size_t)off > op)
			return -1;
		size_t mlen = (size_t)(token & 0x0Fu);
		if (mlen == 15u) {
			uint8_t add;
			do {
				if (ip >= src_len)
					return -1;
				add = src[ip++];
				mlen += add;
			} while (add == 255u);
		}
		mlen += 4u;
		if (mlen > dst_cap - op)
			return -1;
		size_t from = op - (size_t)off;
		for (size_t k = 0; k < mlen; k++)
			dst[op + k] = dst[from + k];
		op += mlen;
	}
	return op == dst_cap ? 0 : -1;
}

static inline void qeaf_vp_fail(qeaf_videoplayer_t *vp, const char *note)
{
	vp->failed = 1;
	vp->open = 0;
	vp->decoded = -1;
	size_t i = 0;
	while (note[i] != '\0' && i + 1 < sizeof(vp->note)) {
		vp->note[i] = note[i];
		i++;
	}
	vp->note[i] = '\0';
}

static inline void qeaf_vp_note(qeaf_videoplayer_t *vp, const char *note)
{
	size_t i = 0;
	while (note[i] != '\0' && i + 1 < sizeof(vp->note)) {
		vp->note[i] = note[i];
		i++;
	}
	vp->note[i] = '\0';
}

/* Returns 0 for a v3-or-later table, -1 otherwise. */
static inline int qeaf_videoplayer_init(qeaf_videoplayer_t *vp,
					const qeaf_app_api_v2 *api)
{
	if (vp == NULL || api == NULL)
		return -1;
	if (api->abi_version < 3u ||
	    api->size < (uint32_t)sizeof(qeaf_app_api_v3))
		return -1;
	for (size_t i = 0; i < sizeof(*vp); i++)
		((uint8_t *)vp)[i] = 0;
	vp->api = (const qeaf_app_api_v3 *)api;
	vp->decoded = -1;
	vp->loop = 1;
	vp->path[0] = '\0';
	vp->note[0] = '\0';
	return 0;
}

static inline int qeaf_videoplayer_open(qeaf_videoplayer_t *vp,
					const char *path)
{
	uint8_t head[QEAF_VP_HEADER_SIZE];
	if (vp == NULL || vp->api == NULL || path == NULL)
		return -1;
	vp->open = 0;
	vp->failed = 0;
	vp->decoded = -1;
	vp->frame = 0;
	vp->elapsed_ms = 0;
	vp->note[0] = '\0';

	if (vp->api->read_file_part(path, 0, QEAF_VP_HEADER_SIZE, head) != 0) {
		qeaf_vp_fail(vp, "NO VIDEO FILE");
		return -1;
	}
	if (head[0] != QEAF_VP_MAGIC0 || head[1] != QEAF_VP_MAGIC1 ||
	    head[2] != QEAF_VP_MAGIC2 || head[3] != QEAF_VP_MAGIC3) {
		qeaf_vp_fail(vp, "UNSUPPORTED FORMAT");
		return -1;
	}
	uint32_t version = qeaf_vp_rd16(head + 4);
	uint32_t codec = qeaf_vp_rd16(head + 6);
	uint32_t w = qeaf_vp_rd32(head + 8);
	uint32_t h = qeaf_vp_rd32(head + 12);
	uint32_t fps = qeaf_vp_rd16(head + 16);
	uint32_t count = qeaf_vp_rd32(head + 20);
	uint32_t flags = qeaf_vp_rd32(head + 24);
	if (version != QEAF_VP_VERSION) {
		qeaf_vp_fail(vp, "UNSUPPORTED VERSION");
		return -1;
	}
	if (codec != QEAF_VP_CODEC_LZ4_RGB565) {
		qeaf_vp_fail(vp, "CODEC NOT SUPPORTED");
		return -1;
	}
	if (flags != 0u) {
		qeaf_vp_fail(vp, "BAD QVF FLAGS");
		return -1;
	}
	if (w == 0u || h == 0u || w > QEAF_VP_MAX_W ||
	    h > QEAF_VP_MAX_H || count == 0u || count > QEAF_VP_MAX_FRAMES ||
	    fps == 0u || fps > 240u) {
		qeaf_vp_fail(vp, "VIDEO TOO LARGE");
		return -1;
	}
	vp->w = (int)w;
	vp->h = (int)h;
	vp->fps = (int)fps;
	vp->frames = (int)count;

	uint32_t off = QEAF_VP_HEADER_SIZE;
	uint32_t raw_need = w * h * 2u;
	for (uint32_t i = 0; i < count; i++) {
		uint8_t e[QEAF_VP_ENTRY_SIZE];
		if (vp->api->read_file_part(path, off, QEAF_VP_ENTRY_SIZE, e) != 0) {
			qeaf_vp_fail(vp, "FRAME TABLE READ FAILED");
			return -1;
		}
		uint32_t raw = qeaf_vp_rd32(e);
		uint32_t comp = qeaf_vp_rd32(e + 4);
		if (raw != raw_need || comp == 0u || comp > QEAF_VP_COMP_MAX) {
			qeaf_vp_fail(vp, "BAD FRAME ENTRY");
			return -1;
		}
		vp->entry_off[i] = off;
		if (off > UINT32_MAX - QEAF_VP_ENTRY_SIZE - comp) {
			qeaf_vp_fail(vp, "BAD FRAME TABLE");
			return -1;
		}
		off += QEAF_VP_ENTRY_SIZE + comp;
	}
	size_t pi = 0;
	while (path[pi] != '\0' && pi + 1 < sizeof(vp->path)) {
		vp->path[pi] = path[pi];
		pi++;
	}
	vp->path[pi] = '\0';
	vp->open = 1;
	return 0;
}

/* Decodes one frame into vp->raw. Returns 0 or -1 with note set. */
static inline int qeaf_videoplayer_show(qeaf_videoplayer_t *vp, int index)
{
	uint8_t e[QEAF_VP_ENTRY_SIZE];
	if (vp == NULL || !vp->open || index < 0 || index >= vp->frames)
		return -1;
	if (vp->decoded == index)
		return 0;
	uint32_t off = vp->entry_off[index];
	if (vp->api->read_file_part(vp->path, off, QEAF_VP_ENTRY_SIZE, e) != 0) {
		qeaf_vp_note(vp, "FRAME READ FAILED");
		return -1;
	}
	uint32_t comp = qeaf_vp_rd32(e + 4);
	size_t raw_size = (size_t)vp->w * (size_t)vp->h * 2u;
	if (comp == 0u || comp > QEAF_VP_COMP_MAX) {
		qeaf_vp_note(vp, "BAD FRAME ENTRY");
		return -1;
	}
	if (vp->api->read_file_part(vp->path, off + QEAF_VP_ENTRY_SIZE,
				    comp, vp->comp) != 0) {
		qeaf_vp_note(vp, "FRAME READ FAILED");
		return -1;
	}
	if (qeaf_vp_lz4(vp->comp, comp, (uint8_t *)vp->raw, raw_size) != 0) {
		qeaf_vp_note(vp, "FRAME DECODE FAILED");
		return -1;
	}
	vp->decoded = index;
	vp->frame = index;
	return 0;
}

static inline int qeaf_videoplayer_next(qeaf_videoplayer_t *vp)
{
	if (vp == NULL || !vp->open)
		return -1;
	int n = vp->frame + 1;
	if (n >= vp->frames)
		n = 0;
	return qeaf_videoplayer_show(vp, n);
}

static inline int qeaf_videoplayer_prev(qeaf_videoplayer_t *vp)
{
	if (vp == NULL || !vp->open)
		return -1;
	int n = vp->frame - 1;
	if (n < 0)
		n = vp->frames - 1;
	return qeaf_videoplayer_show(vp, n);
}

static inline int qeaf_videoplayer_seek(qeaf_videoplayer_t *vp, int frame)
{
	if (vp == NULL || !vp->open || frame < 0 || frame >= vp->frames)
		return -1;
	return qeaf_videoplayer_show(vp, frame);
}

/* Advances by dt_ms at the QVF fps. Returns the current frame index, or -1. */
static inline int qeaf_videoplayer_advance(qeaf_videoplayer_t *vp, int dt_ms)
{
	if (vp == NULL || !vp->open)
		return -1;
	int frame_ms = 1000 / (vp->fps > 0 ? vp->fps : 12);
	if (frame_ms <= 0)
		frame_ms = 1;
	vp->elapsed_ms += dt_ms > 0 ? dt_ms : 0;
	while (vp->elapsed_ms >= frame_ms) {
		vp->elapsed_ms -= frame_ms;
		int n = vp->frame + 1;
		if (n >= vp->frames) {
			if (!vp->loop) {
				vp->frame = vp->frames - 1;
				break;
			}
			n = 0;
		}
		vp->frame = n;
	}
	return vp->frame;
}

/* Draws the current frame fitted into the box, nearest-neighbour, clamped to
 * QEAF_VP_DRAW_MAX_W pixels per row. Returns 0 or -1. */
static inline int qeaf_videoplayer_draw(qeaf_videoplayer_t *vp, int x, int y,
					int box_w, int box_h)
{
	if (vp == NULL || !vp->open || box_w <= 0 || box_h <= 0)
		return -1;
	if (qeaf_videoplayer_show(vp, vp->frame) != 0)
		return -1;
	int src_w = vp->w, src_h = vp->h;
	int dw = box_w, dh = dw * src_h / src_w;
	if (dh > box_h) {
		dh = box_h;
		dw = dh * src_w / src_h;
	}
	if (dw > QEAF_VP_DRAW_MAX_W) {
		dw = QEAF_VP_DRAW_MAX_W;
		dh = dw * src_h / src_w;
	}
	if (dw < 1)
		dw = 1;
	if (dh < 1)
		dh = 1;
	int ox = x + (box_w - dw) / 2;
	int oy = y + (box_h - dh) / 2;
	for (int row = 0; row < dh; row++) {
		int sy = row * src_h / dh;
		const uint16_t *s = &vp->raw[(size_t)sy * (size_t)src_w];
		for (int col = 0; col < dw; col++)
			vp->row[col] = s[col * src_w / dw];
		if (vp->api->blit_pixels(ox, oy + row, dw, 1, dw, vp->row) != 0)
			return -1;
	}
	return 0;
}

static inline const char *qeaf_videoplayer_note(const qeaf_videoplayer_t *vp)
{
	return vp != NULL ? vp->note : "";
}

static inline void qeaf_videoplayer_set_loop(qeaf_videoplayer_t *vp, int loop)
{
	if (vp != NULL)
		vp->loop = loop ? 1 : 0;
}

#endif /* QEAF_VIDEOPLAYER_H */
