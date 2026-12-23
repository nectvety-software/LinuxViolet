/* Shared clipboard history sheet — model half (see nova-clip-history.h). */
#include <stdio.h>
#include <string.h>

#include "nova-clip-history.h"
#include "nova-clipboard.h"

#define CLIPH_MAX_ROWS 6
#define CLIPH_ROW_H 84
#define CLIPH_PAD 18
#define CLIPH_HEAD_H 64

void nv_cliph_hide(struct nv_cliph *s)
{
	if (!s)
		return;
	s->open = 0;
	s->first = 0;
	s->rows = 0;
	s->last_idx = -1;
}

int nv_cliph_open(struct nv_cliph *s, int screen_w, int screen_h)
{
	if (!s)
		return 0;
	nv_cliph_hide(s);
	int n = nv_clip_count();
	if (n <= 0)
		return 0;
	s->open = 1;
	s->first = 0;
	nv_cliph_plan(s, screen_w, screen_h);
	return n;
}

void nv_cliph_plan(struct nv_cliph *s, int screen_w, int screen_h)
{
	if (!s || !s->open)
		return;
	int n = nv_clip_count();
	s->count = n;
	if (n <= 0) {
		nv_cliph_hide(s);
		return;
	}
	s->rows = n < CLIPH_MAX_ROWS ? n : CLIPH_MAX_ROWS;
	if (s->first > n - s->rows)
		s->first = n - s->rows;
	if (s->first < 0)
		s->first = 0;
	s->row_h = CLIPH_ROW_H;
	s->w = screen_w;
	s->h = CLIPH_HEAD_H + s->rows * CLIPH_ROW_H + CLIPH_PAD;
	if (s->h > screen_h / 2)
		s->h = screen_h / 2;
	s->x = 0;
	s->y = screen_h - s->h;
}

int nv_cliph_row_rect(const struct nv_cliph *s, int row, int *rx, int *ry)
{
	if (!s || !s->open || row < 0 || row >= s->rows)
		return 0;
	int y = s->y + CLIPH_HEAD_H + row * s->row_h;
	if (y + s->row_h > s->y + s->h)
		return 0;
	if (rx)
		*rx = s->x;
	if (ry)
		*ry = y;
	return 1;
}

int nv_cliph_hit(const struct nv_cliph *s, int x, int y)
{
	if (!s || !s->open)
		return -1;
	if (x < s->x || x >= s->x + s->w || y < s->y || y >= s->y + s->h)
		return -1;
	for (int r = 0; r < s->rows; r++) {
		int ry;
		if (!nv_cliph_row_rect(s, r, NULL, &ry))
			break;
		if (y >= ry && y < ry + s->row_h)
			return s->first + r;
	}
	return -1;
}

int nv_cliph_tap(struct nv_cliph *s, int x, int y, int *idx)
{
	if (idx)
		*idx = -1;
	if (!s || !s->open)
		return NV_CLIPH_NONE;
	int i = nv_cliph_hit(s, x, y);
	if (i < 0) {
		/* outside the sheet, or the header strip */
		nv_cliph_hide(s);
		return NV_CLIPH_CLOSE;
	}
	if (nv_clip_promote(i) != 0)
		return NV_CLIPH_NONE;
	nv_clip_request(NV_CLIP_ACT_PASTE);
	s->last_idx = i;
	nv_cliph_hide(s);
	if (idx)
		*idx = i;
	return NV_CLIPH_PICK;
}

int nv_cliph_row_label(const struct nv_cliph *s, int row, char *out, size_t cap)
{
	if (!out || !cap)
		return -1;
	out[0] = 0;
	if (!s || !s->open || row < 0 || row >= s->rows)
		return -1;
	int i = s->first + row;
	if (i >= s->count)
		return -1;
	const char *kind = "văn bản";
	switch (nv_clip_kind(i)) {
	case NV_CLIP_FILE:
		kind = "tệp";
		break;
	case NV_CLIP_IMAGE:
		kind = "ảnh";
		break;
	case NV_CLIP_URI:
		kind = "liên kết";
		break;
	default:
		break;
	}
	char label[NV_CLIP_LABEL_CAP];
	if (nv_clip_label(i, label, sizeof(label)) != 0)
		label[0] = 0;
	if (nv_clip_mode(i) == NV_CLIP_MODE_CUT)
		snprintf(out, cap, "%s · %s (cắt)", kind, label);
	else
		snprintf(out, cap, "%s · %s", kind, label);
	return 0;
}
