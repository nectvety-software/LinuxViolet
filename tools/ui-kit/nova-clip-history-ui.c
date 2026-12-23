/* Shared clipboard history sheet — painting half (see nova-clip-history.h). */
#include "nova-clip-history.h"
#include "nova-clipboard.h"
#include "nova-ui.h"

#include <string.h>

#define CLIPH_BG 0x1d1c22
#define CLIPH_CARD 0x2a2932
#define CLIPH_BORDER 0x4a4854
#define CLIPH_FG 0xf4f2f8
#define CLIPH_DIM 0x9a97a8
#define CLIPH_SEP 0x35333d

static uint32_t kind_color(int kind)
{
	switch (kind) {
	case 2:
		return 0x5fa8f5; /* file */
	case 3:
		return 0x6fd08c; /* image */
	case 4:
		return 0xb98cf0; /* uri */
	default:
		return 0xe8b45a; /* text */
	}
}

void nv_cliph_draw(const struct nv_cliph *s, int scale)
{
	if (!s || !s->open || s->rows <= 0)
		return;
	if (scale < 1)
		scale = 2;
	int text_h = 16 * scale;

	/* scrim so the sheet reads as a system overlay over any app */
	nv_fill(0, 0, s->w, s->y, 0x00000000);
	nv_rrect(s->x, s->y, s->w, s->h, 28, CLIPH_BG);
	nv_rrect_outline(s->x, s->y, s->w, s->h, 27, 2, CLIPH_BORDER);

	const char *title = "Bảng nhớ tạm";
	int tw = nv_textw(scale, title);
	nv_text((s->w - tw) / 2, s->y + (64 - text_h) / 2, scale, CLIPH_FG, title);

	for (int r = 0; r < s->rows; r++) {
		int ry;
		if (!nv_cliph_row_rect(s, r, NULL, &ry))
			break;
		int cx = s->x + 18;
		int cw = s->w - 36;
		if (r > 0)
			nv_fill(cx, ry, cw, 1, CLIPH_SEP);

		int idx = s->first + r;
		int dot = 14;
		nv_rrect(cx + 8, ry + s->row_h / 2 - dot / 2, dot, dot, dot / 2,
			 kind_color(nv_clip_kind(idx)));

		char line[320];
		nv_cliph_row_label(s, r, line, sizeof(line));
		int x0 = cx + 34;
		int avail = cx + cw - x0 - 8;
		int sc = scale;
		while (sc > 1 && nv_textw(sc, line) > avail)
			sc--;
		nv_text(x0, ry + (s->row_h - 16 * sc) / 2, sc, CLIPH_FG, line);

		const char *hint = "giữ để xoá";
		if (s->row_h > 70)
			nv_text(cx + cw - nv_textw(1, hint), ry + s->row_h - 22, 1,
				CLIPH_DIM, hint);
	}
}
