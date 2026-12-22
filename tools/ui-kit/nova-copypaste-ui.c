/* UI-dependent helpers for nova-copypaste: toolbar painting and text
 * hit-testing through the shared Nova UI font renderer. */
#include "nova-copypaste.h"
#include "nova-ui.h"

#include <stdlib.h>
#include <string.h>

void nv_cp_toolbar_draw(const struct nv_cp_toolbar *tb, int scale)
{
	int i;
	uint32_t bg = 0x2a2932;
	uint32_t border = 0x4a4854;
	uint32_t fg = 0xf4f2f8;
	uint32_t sep = 0x45424e;
	int text_h;
	if (!tb || !tb->visible || tb->count <= 0)
		return;
	if (scale < 1)
		scale = 2;
	text_h = 16 * scale;
	nv_rrect(tb->x, tb->y, tb->w, tb->h, tb->h / 4, bg);
	nv_rrect_outline(tb->x, tb->y, tb->w, tb->h, tb->h / 4 - 1, 2, border);
	for (i = 0; i < tb->count; i++) {
		int ix = tb->x + tb->pad_x + i * tb->item_w;
		int cx = ix + tb->item_w / 2;
		const char *label = nv_cp_action_label(tb->actions[i]);
		if (i > 0)
			nv_fill(ix, tb->y + tb->h / 5, 2,
				tb->h - 2 * (tb->h / 5), sep);
		if (!label || !label[0])
			continue;
		if (nv_textw(scale, label) > tb->item_w - 12) {
			/* Scale down rather than clip long Vietnamese labels. */
			if (nv_textw(1, label) <= tb->item_w - 12)
				nv_text(cx - nv_textw(1, label) / 2,
					tb->y + (tb->h - 16) / 2, 1, fg,
					label);
			continue;
		}
		nv_text(cx - nv_textw(scale, label) / 2,
			tb->y + (tb->h - text_h) / 2, scale, fg, label);
	}
}

int nv_cp_text_width(const char *text, size_t len, int scale)
{
	char *tmp;
	int w;
	if (!text || len == 0)
		return 0;
	if (len > 4096)
		len = 4096;
	tmp = malloc(len + 1);
	if (!tmp)
		return 0;
	memcpy(tmp, text, len);
	tmp[len] = 0;
	w = nv_textw(scale, tmp);
	free(tmp);
	return w;
}

int nv_cp_hit_offset(const char *text, size_t len, int x, int scale)
{
	char *tmp;
	size_t off = 0, best = 0;
	int bestd;
	if (!text || len == 0 || x <= 0)
		return 0;
	if (len > 4096)
		len = 4096;
	tmp = malloc(len + 1);
	if (!tmp)
		return 0;
	memcpy(tmp, text, len);
	bestd = x;
	while (off < len) {
		size_t next;
		int w, d;
		/* Restore the byte nulled by the previous prefix. */
		if (off > 0)
			tmp[off] = text[off];
		next = nv_cp_utf8_next(text, len, off);
		if (next == off)
			break;
		tmp[next] = 0;
		w = nv_textw(scale, tmp);
		d = w > x ? w - x : x - w;
		if (d <= bestd) {
			bestd = d;
			best = next;
		}
		off = next;
		if (w > x && d > bestd)
			break;
	}
	free(tmp);
	return (int)(best <= len ? best : len);
}
