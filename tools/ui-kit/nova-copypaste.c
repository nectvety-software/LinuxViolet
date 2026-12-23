/* NovaLinux shared copy/paste selection core (no UI/DRM dependency). */
#include "nova-copypaste.h"
#include "nova-sel.h"
#include "nova-clipboard.h"

#include <stdlib.h>
#include <string.h>

static int cp_is_word_cp(unsigned cp)
{
	if (cp == '_' || (cp >= '0' && cp <= '9') ||
	    (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z'))
		return 1;
	if (cp < 0x80)
		return 0;
	/* Combining marks stay glued to the base letter. */
	if ((cp >= 0x0300 && cp <= 0x036F) ||
	    (cp >= 0x1AB0 && cp <= 0x1AFF) ||
	    (cp >= 0x1DC0 && cp <= 0x1DFF) ||
	    (cp >= 0x20D0 && cp <= 0x20FF) ||
	    (cp >= 0xFE20 && cp <= 0xFE2F))
		return 1;
	/* Unicode spaces and general/CJK/fullwidth punctuation break words;
	 * letters (including Vietnamese) are contiguous UTF-8 sequences. */
	if (cp == 0x00A0 || cp == 0x00AB || cp == 0x00BB || cp == 0x00B7 ||
	    (cp >= 0x2000 && cp <= 0x206F) ||
	    (cp >= 0x3000 && cp <= 0x303F) ||
	    (cp >= 0xFE10 && cp <= 0xFE1F) ||
	    (cp >= 0xFF00 && cp <= 0xFF0F) ||
	    (cp >= 0xFF1A && cp <= 0xFF20) ||
	    (cp >= 0xFF3B && cp <= 0xFF40) ||
	    (cp >= 0xFF5B && cp <= 0xFF65))
		return 0;
	/* Private use / replacement / invalid encodings do not form words. */
	if (cp == 0xFFFD || (cp >= 0xE000 && cp <= 0xF8FF) ||
	    cp > 0x10FFFF)
		return 0;
	return 1;
}

/* Decode one UTF-8 code point starting at i; returns next byte offset.
 * Invalid bytes are consumed one at a time as U+FFFD-ish values. */
static size_t cp_decode(const char *s, size_t len, size_t i, unsigned *out)
{
	const unsigned char *p = (const unsigned char *)s + i;
	size_t avail = len - i;
	unsigned cp;
	if (avail == 0) {
		*out = 0;
		return i;
	}
	if (p[0] < 0x80) {
		*out = p[0];
		return i + 1;
	}
	if ((p[0] & 0xE0) == 0xC0 && avail >= 2 &&
	    (p[1] & 0xC0) == 0x80) {
		cp = ((unsigned)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
		if (cp >= 0x80) {
			*out = cp;
			return i + 2;
		}
	}
	if ((p[0] & 0xF0) == 0xE0 && avail >= 3 &&
	    (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
		cp = ((unsigned)(p[0] & 0x0F) << 12) |
		     ((unsigned)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
		if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
			*out = cp;
			return i + 3;
		}
	}
	if ((p[0] & 0xF8) == 0xF0 && avail >= 4 &&
	    (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 &&
	    (p[3] & 0xC0) == 0x80) {
		cp = ((unsigned)(p[0] & 0x07) << 18) |
		     ((unsigned)(p[1] & 0x3F) << 12) |
		     ((unsigned)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
		if (cp >= 0x10000 && cp <= 0x10FFFF) {
			*out = cp;
			return i + 4;
		}
	}
	*out = 0xFFFD;
	return i + 1;
}

size_t nv_cp_utf8_prev(const char *text, size_t len, size_t offset)
{
	if (!text || len == 0)
		return 0;
	if (offset > len)
		offset = len;
	if (offset == 0)
		return 0;
	offset--;
	while (offset > 0 &&
	       ((unsigned char)text[offset] & 0xC0) == 0x80)
		offset--;
	return offset;
}

size_t nv_cp_utf8_next(const char *text, size_t len, size_t offset)
{
	if (!text || offset >= len)
		return len;
	offset++;
	while (offset < len &&
	       ((unsigned char)text[offset] & 0xC0) == 0x80)
		offset++;
	return offset;
}

void nv_cp_reset(struct nv_cp_sel *sel)
{
	if (!sel)
		return;
	memset(sel, 0, sizeof(*sel));
}

void nv_cp_clear(struct nv_cp_sel *sel)
{
	if (!sel)
		return;
	sel->anchor = 0;
	sel->focus = 0;
	sel->active = 0;
	sel->dragging = 0;
}

void nv_cp_collapse(struct nv_cp_sel *sel, size_t offset)
{
	if (!sel)
		return;
	sel->anchor = offset;
	sel->focus = offset;
	sel->active = 0;
	sel->dragging = 0;
}

int nv_cp_has_selection(const struct nv_cp_sel *sel)
{
	return sel && sel->active && sel->anchor != sel->focus;
}

void nv_cp_range(const struct nv_cp_sel *sel, size_t *start, size_t *end)
{
	size_t a = 0, b = 0;
	if (sel) {
		a = sel->anchor;
		b = sel->focus;
	}
	if (a > b) {
		size_t t = a;
		a = b;
		b = t;
	}
	if (start)
		*start = a;
	if (end)
		*end = b;
}

int nv_cp_select_range(struct nv_cp_sel *sel, size_t a, size_t b, size_t len)
{
	if (!sel)
		return 0;
	if (a > len)
		a = len;
	if (b > len)
		b = len;
	sel->anchor = a;
	sel->focus = b;
	sel->active = (a != b);
	sel->dragging = 0;
	return sel->active;
}

int nv_cp_select_all(struct nv_cp_sel *sel, size_t len)
{
	return nv_cp_select_range(sel, 0, len, len);
}

void nv_cp_line_bounds(const char *text, size_t len, size_t offset,
		       size_t *start, size_t *end)
{
	size_t s = 0, e = len;
	if (!text) {
		if (start)
			*start = 0;
		if (end)
			*end = 0;
		return;
	}
	if (offset > len)
		offset = len;
	if (offset == len && len > 0)
		offset = len - 1;
	s = offset;
	while (s > 0 && text[s - 1] != '\n')
		s--;
	e = offset;
	while (e < len && text[e] != '\n')
		e++;
	if (start)
		*start = s;
	if (end)
		*end = e;
}

int nv_cp_select_word(struct nv_cp_sel *sel, const char *text, size_t len,
		      size_t offset)
{
	unsigned cp;
	size_t seed, start, end;
	if (!sel || !text || len == 0) {
		if (sel)
			nv_cp_clear(sel);
		return 0;
	}
	if (offset > len)
		offset = len;
	seed = offset;
	if (seed >= len)
		seed = nv_cp_utf8_prev(text, len, len);
	while (seed > 0 && seed < len &&
	       ((unsigned char)text[seed] & 0xC0) == 0x80)
		seed--;
	cp_decode(text, len, seed, &cp);
	if (!cp_is_word_cp(cp)) {
		nv_cp_clear(sel);
		return 0;
	}

	start = seed;
	while (start > 0) {
		size_t p = nv_cp_utf8_prev(text, len, start);
		cp_decode(text, len, p, &cp);
		if (!cp_is_word_cp(cp))
			break;
		start = p;
	}
	end = cp_decode(text, len, seed, &cp);
	while (end < len) {
		unsigned ncp;
		size_t nxt = cp_decode(text, len, end, &ncp);
		if (!cp_is_word_cp(ncp))
			break;
		end = nxt;
	}
	return nv_cp_select_range(sel, start, end, len);
}

int nv_cp_select_line(struct nv_cp_sel *sel, const char *text, size_t len,
		      size_t offset)
{
	size_t s, e;
	if (!sel || !text)
		return 0;
	nv_cp_line_bounds(text, len, offset, &s, &e);
	/* Empty line between newlines: select the newline itself so the
	 * toolbar still has a non-empty range to copy/cut. */
	if (s == e && s < len && text[s] == '\n')
		e++;
	return nv_cp_select_range(sel, s, e, len);
}

int nv_cp_select_word_or_line(struct nv_cp_sel *sel, const char *text,
			      size_t len, size_t offset)
{
	if (nv_cp_select_word(sel, text, len, offset))
		return 1;
	if (nv_cp_select_line(sel, text, len, offset))
		return 1;
	if (sel)
		nv_cp_clear(sel);
	return 0;
}

int nv_cp_extend(struct nv_cp_sel *sel, size_t offset, size_t len)
{
	if (!sel)
		return 0;
	if (offset > len)
		offset = len;
	sel->focus = offset;
	sel->active = (sel->anchor != sel->focus);
	return sel->active;
}

int nv_cp_has_text(void)
{
	/* The shared engine (same one the browser uses) knows about the whole
	 * clipboard history, including entries written from other apps. */
	if (nvs_clip_has_text())
		return 1;
	char tmp[2];
	return nv_clip_latest_text(tmp, sizeof(tmp)) && tmp[0] != 0;
}

int nv_cp_selected_text(const struct nv_cp_sel *sel, const char *text,
			size_t len, char *out, size_t cap)
{
	size_t s, e, n;
	if (!sel || !text || !out || cap == 0 || !nv_cp_has_selection(sel))
		return -1;
	nv_cp_range(sel, &s, &e);
	if (s > len)
		s = len;
	if (e > len)
		e = len;
	if (e <= s)
		return -1;
	n = e - s;
	if (n > cap - 1)
		n = cap - 1;
	memcpy(out, text + s, n);
	out[n] = 0;
	return (int)n;
}

int nv_cp_copy_text(const char *text, size_t len)
{
	char *buf;
	size_t n;
	int rc;
	if (!text || len == 0)
		return -1;
	if (len > NV_CLIP_TEXT_MAX)
		len = NV_CLIP_TEXT_MAX;
	n = len;
	buf = malloc(n + 1);
	if (!buf)
		return -1;
	memcpy(buf, text, n);
	buf[n] = 0;
	rc = nvs_copy_range(buf, 0, n) ? 0 : nv_clip_add_text(buf);
	free(buf);
	return rc == 0 ? (int)n : -1;
}

int nv_cp_copy(const struct nv_cp_sel *sel, const char *text, size_t len)
{
	size_t s, e;
	if (!sel || !text || !nv_cp_has_selection(sel))
		return -1;
	nv_cp_range(sel, &s, &e);
	if (s > len)
		s = len;
	if (e > len)
		e = len;
	if (e <= s)
		return -1;
	return nv_cp_copy_text(text + s, e - s);
}

int nv_cp_sanitize(const char *in, size_t in_len, char *out, size_t cap,
		   int multiline)
{
	size_t i = 0, o = 0;
	int started = 0;
	if (!out || cap == 0)
		return -1;
	out[0] = 0;
	if (!in)
		return 0;
	while (i < in_len) {
		unsigned cp;
		size_t next = cp_decode(in, in_len, i, &cp);
		size_t clen = next - i;
		int emit_space = 0;
		int emit_newline = 0;
		if (cp == 0x200B || cp == 0x200C || cp == 0xFEFF) {
			i = next;
			continue;
		}
		if (cp == '\r') {
			/* CRLF is one line break. */
			if (next < in_len && in[next] == '\n')
				next++;
			clen = 0;
			emit_newline = 1;
		} else if (cp == '\n') {
			clen = 0;
			emit_newline = 1;
		} else if (cp == '\t') {
			clen = 0;
			emit_space = 1;
		} else if (cp < 0x20 || cp == 0x7F ||
			   (cp >= 0x80 && cp <= 0x9F)) {
			i = next;
			continue;
		}
		if (emit_newline || emit_space) {
			char c = ' ';
			if (emit_newline && multiline)
				c = '\n';
			if (c == ' ' && !multiline && !started) {
				i = next;
				continue;
			}
			if (o + 1 >= cap)
				break;
			out[o++] = c;
			started = 1;
			i = next;
			continue;
		}
		if (!multiline && !started && cp == ' ') {
			i = next;
			continue;
		}
		if (o + clen >= cap)
			break;
		memcpy(out + o, in + i, clen);
		o += clen;
		started = 1;
		i = next;
	}
	if (!multiline) {
		while (o > 0 && out[o - 1] == ' ')
			o--;
	}
	out[o] = 0;
	return (int)o;
}

int nv_cp_paste_text(char *out, size_t cap, int multiline)
{
	char *raw;
	int got, n;
	if (!out || cap == 0)
		return -1;
	int shared = nvs_paste(out, cap, multiline);
	if (shared > 0)
		return shared;
	raw = malloc(NV_CLIP_TEXT_MAX + 1);
	if (!raw)
		return -1;
	got = nv_clip_latest_text(raw, NV_CLIP_TEXT_MAX + 1);
	if (!got) {
		free(raw);
		return -1;
	}
	n = nv_cp_sanitize(raw, strlen(raw), out, cap, multiline);
	free(raw);
	return n > 0 ? n : -1;
}

int nv_cp_delete(struct nv_cp_sel *sel, char *buf, size_t *len)
{
	size_t s, e, n;
	if (!sel || !buf || !len || !nv_cp_has_selection(sel))
		return 0;
	nv_cp_range(sel, &s, &e);
	if (s > *len)
		s = *len;
	if (e > *len)
		e = *len;
	if (e <= s)
		return 0;
	n = e - s;
	memmove(buf + s, buf + e, *len - e + 1);
	*len -= n;
	nv_cp_collapse(sel, s);
	return (int)n;
}

static int cp_replace_clean(struct nv_cp_sel *sel, char *buf, size_t *len,
			    size_t cap, const char *clean, size_t clen)
{
	size_t s, e, room, add, tail;
	if (!sel || !buf || !len || !clean)
		return -1;
	if (*len >= cap)
		*len = cap ? cap - 1 : 0;
	if (nv_cp_has_selection(sel)) {
		nv_cp_range(sel, &s, &e);
		if (s > *len)
			s = *len;
		if (e > *len)
			e = *len;
	} else {
		s = e = sel->focus;
		if (s > *len)
			s = e = *len;
	}
	room = (cap - 1) - (*len - (e - s));
	add = clen < room ? clen : room;
	/* Never split a UTF-8 character at the buffer limit. */
	while (add > 0 && add < clen &&
	       ((unsigned char)clean[add] & 0xC0) == 0x80)
		add--;
	if (e > s)
		memmove(buf + s, buf + e, *len - e + 1);
	tail = *len - e;
	if (add) {
		memmove(buf + s + add, buf + s, tail + 1);
		memcpy(buf + s, clean, add);
	} else if (e > s) {
		buf[*len - (e - s)] = 0;
	} else {
		buf[*len] = 0;
	}
	*len = *len - (e - s) + add;
	buf[*len] = 0;
	nv_cp_collapse(sel, s + add);
	return (int)add;
}

int nv_cp_replace(struct nv_cp_sel *sel, char *buf, size_t *len, size_t cap,
		  const char *text, size_t text_len, int multiline)
{
	char *clean;
	int n, rc;
	if (!sel || !buf || !len || !text || cap == 0)
		return -1;
	clean = malloc(text_len + 1);
	if (!clean)
		return -1;
	n = nv_cp_sanitize(text, text_len, clean, text_len + 1, multiline);
	if (n <= 0) {
		free(clean);
		return -1;
	}
	rc = cp_replace_clean(sel, buf, len, cap, clean, (size_t)n);
	free(clean);
	return rc;
}

int nv_cp_paste(struct nv_cp_sel *sel, char *buf, size_t *len, size_t cap,
		int multiline)
{
	char *raw, *clean;
	int got, n, rc;
	if (!sel || !buf || !len || cap == 0)
		return -1;
	raw = malloc(NV_CLIP_TEXT_MAX + 1);
	if (!raw)
		return -1;
	got = nv_clip_latest_text(raw, NV_CLIP_TEXT_MAX + 1);
	if (!got) {
		free(raw);
		return -1;
	}
	clean = malloc(NV_CLIP_TEXT_MAX + 1);
	if (!clean) {
		free(raw);
		return -1;
	}
	n = nv_cp_sanitize(raw, strlen(raw), clean, NV_CLIP_TEXT_MAX + 1,
			   multiline);
	free(raw);
	if (n <= 0) {
		free(clean);
		return -1;
	}
	rc = cp_replace_clean(sel, buf, len, cap, clean, (size_t)n);
	free(clean);
	return rc;
}

int nv_cp_cut(struct nv_cp_sel *sel, char *buf, size_t *len)
{
	int copied;
	if (!sel || !buf || !len || !nv_cp_has_selection(sel))
		return -1;
	copied = nv_cp_copy(sel, buf, *len);
	if (copied < 0)
		return -1;
	return nv_cp_delete(sel, buf, len);
}

int nv_cp_apply(struct nv_cp_sel *sel, int action, char *buf, size_t *len,
		size_t cap, int multiline)
{
	switch (action) {
	case NV_CP_ACTION_COPY:
		return nv_cp_copy(sel, buf, len ? *len : 0);
	case NV_CP_ACTION_CUT:
		return nv_cp_cut(sel, buf, len);
	case NV_CP_ACTION_PASTE:
		return nv_cp_paste(sel, buf, len, cap, multiline);
	case NV_CP_ACTION_SELECT_ALL:
		return len ? nv_cp_select_all(sel, *len) ? (int)*len : 0 : 0;
	default:
		return -1;
	}
}

/* ---- toolbar ---- */

void nv_cp_toolbar_spec_default(struct nv_cp_toolbar_spec *spec)
{
	if (!spec)
		return;
	spec->item_w = 150;
	spec->height = 88;
	spec->pad_x = 14;
	spec->gap = 16;
	spec->margin = 12;
}

void nv_cp_toolbar_hide(struct nv_cp_toolbar *tb)
{
	if (!tb)
		return;
	memset(tb, 0, sizeof(*tb));
}

const char *nv_cp_action_label(int action)
{
	switch (action) {
	case NV_CP_ACTION_COPY: return "Sao chép";
	case NV_CP_ACTION_CUT: return "Cắt";
	case NV_CP_ACTION_PASTE: return "Dán";
	case NV_CP_ACTION_SELECT_ALL: return "Chọn tất cả";
	default: return "";
	}
}

int nv_cp_toolbar_plan(struct nv_cp_toolbar *tb,
		       const struct nv_cp_toolbar_spec *spec,
		       int bx, int by, int bw, int bh,
		       int screen_w, int screen_h,
		       int top_limit, int bottom_limit,
		       int has_selection, int editable, int has_clipboard)
{
	struct nv_cp_toolbar_spec def;
	int w, h, x, y, i = 0;
	if (!tb)
		return 0;
	if (!spec) {
		nv_cp_toolbar_spec_default(&def);
		spec = &def;
	}
	memset(tb, 0, sizeof(*tb));
	tb->item_w = spec->item_w > 0 ? spec->item_w : 150;
	tb->pad_x = spec->pad_x >= 0 ? spec->pad_x : 14;
	if (has_selection)
		tb->actions[i++] = NV_CP_ACTION_COPY;
	if (has_selection && editable)
		tb->actions[i++] = NV_CP_ACTION_CUT;
	if (editable && has_clipboard)
		tb->actions[i++] = NV_CP_ACTION_PASTE;
	tb->actions[i++] = NV_CP_ACTION_SELECT_ALL;
	tb->count = i;
	if (i == 0)
		return 0;

	w = i * tb->item_w + 2 * tb->pad_x;
	h = spec->height > 0 ? spec->height : 88;
	if (top_limit < 0)
		top_limit = 0;
	if (bottom_limit > screen_h)
		bottom_limit = screen_h;
	if (bottom_limit - top_limit < h)
		return 0;
	if (screen_w > 2 * spec->margin + 8)
		x = bx + bw / 2 - w / 2;
	else
		x = bx + bw / 2 - w / 2;
	if (x < spec->margin)
		x = spec->margin;
	if (x + w > screen_w - spec->margin)
		x = screen_w - spec->margin - w;
	if (x < spec->margin)
		x = spec->margin;

	{
		int above = by - spec->gap - h;
		int below = by + bh + spec->gap;
		if (above >= top_limit) {
			y = above;
		} else if (below + h <= bottom_limit) {
			y = below;
		} else if (by - top_limit >= bottom_limit - (by + bh)) {
			y = above;
		} else {
			y = below;
		}
		if (y < top_limit)
			y = top_limit;
		if (y + h > bottom_limit)
			y = bottom_limit - h;
	}
	tb->visible = 1;
	tb->x = x;
	tb->y = y;
	tb->w = w;
	tb->h = h;
	return 1;
}

int nv_cp_toolbar_hit(const struct nv_cp_toolbar *tb, int x, int y)
{
	int rel, idx;
	if (!tb || !tb->visible || tb->count <= 0 || tb->item_w <= 0)
		return NV_CP_ACTION_NONE;
	if (x < tb->x || x >= tb->x + tb->w ||
	    y < tb->y || y >= tb->y + tb->h)
		return NV_CP_ACTION_NONE;
	rel = x - (tb->x + tb->pad_x);
	if (rel < 0)
		return NV_CP_ACTION_NONE;
	idx = rel / tb->item_w;
	if (idx < 0 || idx >= tb->count)
		return NV_CP_ACTION_NONE;
	return tb->actions[idx];
}
