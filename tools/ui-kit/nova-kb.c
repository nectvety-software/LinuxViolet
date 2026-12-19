/* Shared on-screen keyboard implementation (see nova-kb.h). */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "nova-ui.h"
#include "nova-kb.h"
#include "nova-clipboard.h"
#include "nova-kb-voice.h"

static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

/* ---------- layout ---------- */

static const struct kb_key kb_abc1[] = {
	{ "q", 2, K_CHAR, "1" }, { "w", 2, K_CHAR, "2" }, { "e", 2, K_CHAR, "3" },
	{ "r", 2, K_CHAR, "4" }, { "t", 2, K_CHAR, "5" }, { "y", 2, K_CHAR, "6" },
	{ "u", 2, K_CHAR, "7" }, { "i", 2, K_CHAR, "8" }, { "o", 2, K_CHAR, "9" },
	{ "p", 2, K_CHAR, "0" },
};
static const struct kb_key kb_abc2[] = {
	{ "a", 2, K_CHAR, "-" }, { "s", 2, K_CHAR, "/" }, { "d", 2, K_CHAR, ":" },
	{ "f", 2, K_CHAR, ";" }, { "g", 2, K_CHAR, "(" }, { "h", 2, K_CHAR, ")" },
	{ "j", 2, K_CHAR, "$" }, { "k", 2, K_CHAR, "&" }, { "l", 2, K_CHAR, "\"" },
};
static const struct kb_key kb_abc3[] = {
	{ "shift", 3, K_SHIFT }, { "z", 2, K_CHAR, "@" }, { "x", 2, K_CHAR, "." },
	{ "c", 2, K_CHAR, "#" }, { "v", 2, K_CHAR, "~" }, { "b", 2, K_CHAR, "?" },
	{ "n", 2, K_CHAR, "!" }, { "m", 2, K_CHAR, "+" }, { "backspace", 3, K_BACK },
};
static const struct kb_key kb_abc4[] = {
	{ "123", 3, K_PAGE }, { "VI", 2, K_LANG }, { ",", 2, K_CHAR },
	{ "", 8, K_SPACE }, { ".", 2, K_CHAR }, { "enter", 3, K_ENTER },
};
static const struct kb_row kb_abc[] = {
	{ kb_abc1, 10, 0 }, { kb_abc2, 9, 1 }, { kb_abc3, 9, 0 }, { kb_abc4, 6, 0 },
};

static const struct kb_key kb_num1[] = {
	{ "1", 2, K_CHAR }, { "2", 2, K_CHAR }, { "3", 2, K_CHAR }, { "4", 2, K_CHAR },
	{ "5", 2, K_CHAR }, { "6", 2, K_CHAR }, { "7", 2, K_CHAR }, { "8", 2, K_CHAR },
	{ "9", 2, K_CHAR }, { "0", 2, K_CHAR },
};
static const struct kb_key kb_num2[] = {
	{ "-", 2, K_CHAR }, { "/", 2, K_CHAR }, { ":", 2, K_CHAR }, { ";", 2, K_CHAR },
	{ "(", 2, K_CHAR }, { ")", 2, K_CHAR }, { "$", 2, K_CHAR }, { "&", 2, K_CHAR },
	{ "@", 2, K_CHAR },
};
static const struct kb_key kb_num3[] = {
	{ "ABC", 3, K_PAGE }, { ".", 2, K_CHAR }, { ",", 2, K_CHAR },
	{ "?", 2, K_CHAR }, { "!", 2, K_CHAR }, { "'", 2, K_CHAR },
	{ "\"", 2, K_CHAR }, { "%", 2, K_CHAR }, { "backspace", 3, K_BACK },
};
static const struct kb_key kb_num4[] = {
	{ "ABC", 3, K_PAGE }, { "gallery", 2, K_EMOJI }, { ",", 2, K_CHAR },
	{ "", 8, K_SPACE }, { ".", 2, K_CHAR }, { "enter", 3, K_ENTER },
};
static const struct kb_row kb_num[] = {
	{ kb_num1, 10, 0 }, { kb_num2, 9, 1 }, { kb_num3, 9, 0 }, { kb_num4, 6, 0 },
};

static int ui_unit(void)
{
	const struct nv_fb *f = nv_fb();
	int s = f->w < f->h ? f->w : f->h;
	if (s <= 0)
		s = 1080;
	int u = s / 360;
	return u < 1 ? 1 : u;
}

const struct kb_row *kb_rows(int page)
{
	return page ? kb_num : kb_abc;
}

void kb_layout(int page, int bottom, int toolbar, struct kb_geo *g)
{
	(void)page;
	int u = ui_unit();
	g->kbm = 4 * u;
	g->gap = 3 * u;
	g->tool_h = toolbar ? 36 * u : 0;
	g->key_h = 50 * u;
	g->row_gap = 4 * u;
	g->h = 4 * u + (toolbar ? g->tool_h + 6 * u : 0) +
		4 * g->key_h + 3 * g->row_gap + 6 * u;
	g->y = H() - bottom - g->h;
	g->tool_y = g->y + 4 * u;
	g->row_y0 = g->tool_y + (toolbar ? g->tool_h + 6 * u : 0);
	g->half = (W() - 2 * g->kbm + g->gap) / 20;
}

void kb_key_box(const struct kb_geo *g, int page, int row, int idx,
		 int *x, int *y, int *w, int *h)
{
	const struct kb_row *rows = kb_rows(page);
	const struct kb_row *r = &rows[row];
	int hx = g->kbm + r->indent * g->half;
	for (int i = 0; i < idx; i++)
		hx += r->keys[i].halves * g->half;
	*x = hx;
	*w = r->keys[idx].halves * g->half - g->gap;
	*y = g->row_y0 + row * (g->key_h + g->row_gap);
	*h = g->key_h;
}

static void key_label(int x, int y, int w, int h, int s, uint32_t rgb,
		      const char *t)
{
	nv_text(x + (w - nv_textw(s, t)) / 2, y + (h - 16 * s) / 2, s, rgb, t);
}

/* Largest text scale that fits a label in a key of width w pixels. */
static int key_fit_scale(const char *text, int w, int max_s)
{
	int s = max_s;
	while (s > 1 && nv_textw(s, text) > w - 12)
		s--;
	return s;
}

/* Material Icons glyph when the app has no icon atlas. */
static void key_icon_fallback(int x, int y, int w, int h, unsigned cp,
			      uint32_t fg)
{
	int isz = h * 44 / 100;
	if (isz < 20)
		isz = 20;
	nv_icon(x + w / 2, y + h / 2, isz, fg, cp);
}

void kb_draw_toolbar(const struct kb_geo *g, kb_icon_fn icon)
{
	if (!g->tool_h)
		return;
	static const char *tools[7] = { "search", "play", "gallery", "apps",
					"settings", "clipboard", "mic" };
	static const unsigned cps[7] = {
		0xE8B6, 0xE037, 0xE3B0, 0xE5C3, 0xE8B8, 0xE14F, 0xE029
	};
	int u = ui_unit();
	int slot = (W() - 2 * g->kbm) / 7;
	int td = 30 * u;
	int vstate = kb_voice_ui_state(NULL, 0);
	for (int i = 0; i < 7; i++) {
		int cx = g->kbm + slot / 2 + i * slot;
		int cy = g->tool_y + g->tool_h / 2;
		int mic_on = i == 6 && (vstate == KB_VOICE_LISTENING ||
					vstate == KB_VOICE_TRANSCRIBING);
		uint32_t bg = mic_on
			? (vstate == KB_VOICE_LISTENING ? NV_DANGER : NV_ACCENT_SOFT)
			: NV_PANEL;
		uint32_t fg = mic_on
			? (vstate == KB_VOICE_LISTENING ? NV_ON_ACCENT : NV_ACCENT)
			: NV_DIM;
		nv_rrect(cx - td / 2, cy - td / 2, td, td, td / 2, bg);
		if (mic_on) {
			/* Stop while recording, equalizer bars while transcribing. */
			nv_icon(cx, cy, td * 2 / 3, fg,
				vstate == KB_VOICE_LISTENING ? 0xE047 : 0xE1B8);
		} else if (icon) {
			icon(cx - td / 2, cy - td / 2, td, td, tools[i],
			     fg, bg);
		} else {
			nv_icon(cx, cy, td * 2 / 3, fg, cps[i]);
		}
	}
}

void kb_draw(const struct kb_geo *g, int page, int shift, int vi,
	     kb_icon_fn icon)
{
	const struct kb_row *rows = kb_rows(page);
	for (int r = 0; r < 4; r++)
		for (int i = 0; i < rows[r].n; i++) {
			const struct kb_key *k = &rows[r].keys[i];
			int x, y, w, h;
			kb_key_box(g, page, r, i, &x, &y, &w, &h);
			uint32_t bg = NV_PANEL2, fg = NV_TEXT;
			if (k->code == K_ENTER) {
				nv_rrect(x - 3, y - 3, w + 6, h + 6, 9,
					 nv_mix(NV_ACCENT, NV_BG, 190));
				nv_rrect(x - 1, y - 1, w + 2, h + 2, 8,
					 nv_mix(NV_ACCENT, NV_BG, 120));
				bg = NV_ACCENT;
				fg = NV_ON_ACCENT;
			} else if (k->code != K_CHAR) {
				bg = NV_PANEL;
			}
			if ((k->code == K_SHIFT && shift) ||
			    (k->code == K_PAGE && page) ||
			    (k->code == K_LANG && vi)) {
				bg = NV_ACCENT_SOFT;
				fg = NV_ACCENT;
			}
			nv_rrect(x, y, w, h, 7, bg);
			nv_fill(x + 7, y + 2, w - 14, 2,
				nv_mix(bg, NV_TEXT, 8));

			if (k->code == K_CHAR) {
				char lb[2] = { k->label[0], 0 };
				if (lb[0] >= 'a' && lb[0] <= 'z' && shift)
					lb[0] -= 32;
				if (k->shift) {
					/* Bigger letter + readable secondary digit. */
					nv_text(x + (w - nv_textw(2, k->shift)) / 2,
						y + 5, 2, NV_DIM, k->shift);
					key_label(x, y + 16, w, h - 20, 4, fg, lb);
				} else {
					/* Number page keys have no superscript. */
					key_label(x, y, w, h, 5, fg, lb);
				}
			} else if (k->code == K_PAGE) {
				key_label(x, y, w, h,
					  key_fit_scale(k->label, w, 4), fg,
					  k->label);
			} else if (k->code == K_LANG) {
				const char *lang = vi ? "VI" : "EN";
				key_label(x, y, w, h,
					  key_fit_scale(lang, w, 4), fg, lang);
			} else if (k->code == K_SPACE) {
				nv_fill(x + w / 2 - 30, y + h / 2 - 3,
					60, 6, NV_DIM);
			} else if (k->code == K_SHIFT) {
				if (!icon || !icon(x, y, w, h, "shift", fg, bg))
					key_icon_fallback(x, y, w, h, 0xE5D8, fg);
			} else if (k->code == K_BACK) {
				if (!icon || !icon(x, y, w, h, "backspace", fg, bg))
					key_icon_fallback(x, y, w, h, 0xE14A, fg);
			} else if (k->code == K_ENTER) {
				if (!icon || !icon(x, y, w, h, "enter", fg, bg))
					key_icon_fallback(x, y, w, h, 0xE5CA, fg);
			} else if (k->code == K_EMOJI) {
				if (!icon || !icon(x, y, w, h, "gallery", fg, bg))
					key_icon_fallback(x, y, w, h, 0xE413, fg);
			} else if (k->code == K_GLOBE) {
				if (!icon || !icon(x, y, w, h, "globe", fg, bg))
					key_icon_fallback(x, y, w, h, 0xE894, fg);
			}
		}
}

const struct kb_key *kb_hit(const struct kb_geo *g, int page, int x, int y)
{
	const struct kb_row *rows = kb_rows(page);
	for (int r = 0; r < 4; r++)
		for (int i = 0; i < rows[r].n; i++) {
			int kx, ky, kw, kh;
			kb_key_box(g, page, r, i, &kx, &ky, &kw, &kh);
			if (x >= kx && x < kx + kw && y >= ky && y < ky + kh)
				return &rows[r].keys[i];
		}
	return NULL;
}

int kb_tool_hit(const struct kb_geo *g, int x, int y)
{
	if (!g->tool_h || y < g->tool_y || y >= g->tool_y + g->tool_h)
		return -1;
	int u = ui_unit();
	int pw = (W() - 2 * g->kbm) / 7;
	for (int i = 0; i < 7; i++) {
		int cx = g->kbm + pw / 2 + i * pw;
		int dx = x - cx, dy = y - (g->tool_y + g->tool_h / 2);
		if (dx * dx + dy * dy <= 19 * u * 19 * u)
			return i;
	}
	return -1;
}

/* ---------- shared clipboard history panel (keyboard toolbar) ---------- */

int kb_clip_total(void) { return nv_clip_count(); }

int kb_clip_index(int visible) { return visible; }

int kb_clip_rows(const struct kb_geo *g)
{
	int u = ui_unit();
	int top = g->y + 44 * u;
	int bottom = g->h > 0 ? g->y + g->h : H();
	int rows = (bottom - top) / (48 * u);
	if (rows > 5) rows = 5;
	if (rows < 1) rows = 1;
	return rows;
}

int kb_clip_payload(int idx, char *out, size_t cap)
{
	if (!out || cap == 0)
		return -1;
	out[0] = 0;
	int kind = nv_clip_kind(idx);
	if (kind == NV_CLIP_TEXT || kind == NV_CLIP_URI)
		return nv_clip_text(idx, out, cap) < 0 ? -1 : 0;
	if (kind == NV_CLIP_FILE || kind == NV_CLIP_IMAGE) {
		char paths[4096];
		if (nv_clip_paths(idx, paths, sizeof(paths)) != 0)
			return -1;
		char *nl = strchr(paths, '\n');
		if (nl) *nl = 0;
		snprintf(out, cap, "%s", paths);
		return out[0] ? 0 : -1;
	}
	return -1;
}

void kb_clip_draw(const struct kb_geo *g, int offset)
{
	int u = ui_unit();
	int total = kb_clip_total();
	int row_h = 48 * u;
	int top = g->y + 44 * u;
	int rows = kb_clip_rows(g);
	nv_fill(0, g->y, W(), g->h, NV_BG);
	nv_text(g->kbm, g->y + 8 * u, 3, NV_TEXT, "Clipboard");
	nv_text(g->kbm, g->y + 26 * u, 1, NV_DIM,
		total ? "Chạm để dán" : "Chưa sao chép gì");
	if (offset > total - rows)
		offset = total > rows ? total - rows : 0;
	if (offset < 0)
		offset = 0;
	for (int r = 0; r < rows && offset + r < total; r++) {
		int idx = kb_clip_index(offset + r);
		char label[NV_CLIP_LABEL_CAP];
		if (idx < 0 || nv_clip_label(idx, label, sizeof(label)) != 0)
			continue;
		int y = top + r * row_h;
		nv_rrect(g->kbm, y, W() - 2 * g->kbm, row_h - 4 * u, 8 * u,
			 NV_PANEL);
		int maxw = W() - 2 * g->kbm - 24 * u;
		if (nv_textw(2, label) > maxw) {
			int cut = maxw / (16 * u);
			if (cut > 3 && cut < (int)sizeof(label))
				label[cut] = 0;
		}
		nv_text(g->kbm + 10 * u, y + 8 * u, 2, NV_TEXT, label);
		int kind = nv_clip_kind(idx);
		const char *badge = kind == NV_CLIP_URI ? "LINK" :
				    kind == NV_CLIP_FILE ? "FILE" :
				    kind == NV_CLIP_IMAGE ? "IMAGE" : "TEXT";
		nv_text(g->kbm + 10 * u, y + 26 * u, 1, NV_DIM, badge);
	}
	nv_text_right(W() - g->kbm, g->y + 8 * u, 2, NV_ACCENT, "x");
	nv_text_right(W() - g->kbm - 28 * u, g->y + 8 * u, 2, NV_ACCENT,
		      offset + rows < total ? ">" : " ");
	nv_text_right(W() - g->kbm - 56 * u, g->y + 8 * u, 2, NV_ACCENT,
		      offset > 0 ? "<" : " ");
}

int kb_clip_tap(const struct kb_geo *g, int offset, int x, int y)
{
	int u = ui_unit();
	int total = kb_clip_total();
	int row_h = 48 * u;
	int top = g->y + 44 * u;
	int rows = kb_clip_rows(g);
	if (offset > total - rows)
		offset = total > rows ? total - rows : 0;
	if (offset < 0)
		offset = 0;
	if (y < top) {
		int rx = W() - g->kbm;
		if (x >= rx - 18 * u)
			return KB_CLIP_CLOSE;
		if (x >= rx - 44 * u) {
			if (offset + rows < total) return KB_CLIP_NEXT;
			return KB_CLIP_NONE;
		}
		if (x >= rx - 72 * u) {
			if (offset > 0) return KB_CLIP_PREV;
			return KB_CLIP_NONE;
		}
		return KB_CLIP_NONE;
	}
	int row = (y - top) / row_h;
	if (row < 0 || row >= rows || offset + row >= total)
		return KB_CLIP_NONE;
	int idx = kb_clip_index(offset + row);
	char lbl[NV_CLIP_LABEL_CAP];
	if (idx < 0 || nv_clip_label(idx, lbl, sizeof(lbl)) != 0)
		return KB_CLIP_NONE;
	return idx;
}

/* ---------- Vietnamese Telex ----------
 * Raw keystrokes of the current word are replayed on every key, so
 * backspace just drops a keystroke and re-evaluates. */
enum { TL_ACUTE = 1, TL_GRAVE, TL_HOOK, TL_TILDE, TL_DOT };
enum { VM_NONE, VM_BREVE, VM_CIRC, VM_HORN, VM_STROKE };

struct tl_letter { unsigned char base, mod, tone, upper; };

static const unsigned short vn_lower[12][6] = {
	{0x0061,0x00E1,0x00E0,0x1EA3,0x00E3,0x1EA1},
	{0x0103,0x1EAF,0x1EB1,0x1EB3,0x1EB5,0x1EB7},
	{0x00E2,0x1EA5,0x1EA7,0x1EA9,0x1EAB,0x1EAD},
	{0x0065,0x00E9,0x00E8,0x1EBB,0x1EBD,0x1EB9},
	{0x00EA,0x1EBF,0x1EC1,0x1EC3,0x1EC5,0x1EC7},
	{0x0069,0x00ED,0x00EC,0x1EC9,0x0129,0x1ECB},
	{0x006F,0x00F3,0x00F2,0x1ECF,0x00F5,0x1ECD},
	{0x00F4,0x1ED1,0x1ED3,0x1ED5,0x1ED7,0x1ED9},
	{0x01A1,0x1EDB,0x1EDD,0x1EDF,0x1EE1,0x1EE3},
	{0x0075,0x00FA,0x00F9,0x1EE7,0x0169,0x1EE5},
	{0x01B0,0x1EE9,0x1EEB,0x1EED,0x1EEF,0x1EF1},
	{0x0079,0x00FD,0x1EF3,0x1EF5,0x1EF7,0x1EF9},
};
static const unsigned short vn_upper[12][6] = {
	{0x0041,0x00C1,0x00C0,0x1EA2,0x00C3,0x1EA0},
	{0x0102,0x1EAE,0x1EB0,0x1EB2,0x1EB4,0x1EB6},
	{0x00C2,0x1EA4,0x1EA6,0x1EA8,0x1EAA,0x1EAC},
	{0x0045,0x00C9,0x00C8,0x1EBA,0x1EBC,0x1EB8},
	{0x00CA,0x1EBE,0x1EC0,0x1EC2,0x1EC4,0x1EC6},
	{0x0049,0x00CD,0x00CC,0x1EC8,0x0128,0x1ECA},
	{0x004F,0x00D3,0x00D2,0x1ECE,0x00D5,0x1ECC},
	{0x00D4,0x1ED0,0x1ED2,0x1ED4,0x1ED6,0x1ED8},
	{0x01A0,0x1EDA,0x1EDC,0x1EDE,0x1EE0,0x1EE2},
	{0x0055,0x00DA,0x00D9,0x1EE6,0x0168,0x1EE4},
	{0x01AF,0x1EE8,0x1EEA,0x1EEC,0x1EEE,0x1EF0},
	{0x0059,0x00DD,0x1EF2,0x1EF4,0x1EF6,0x1EF8},
};

static int tl_vowel(char c)
{
	return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'y';
}

static int vn_row(int base, int mod)
{
	switch (base) {
	case 'a': return mod == VM_BREVE ? 1 : mod == VM_CIRC ? 2 : 0;
	case 'e': return mod == VM_CIRC ? 4 : 3;
	case 'i': return 5;
	case 'o': return mod == VM_CIRC ? 7 : mod == VM_HORN ? 8 : 6;
	case 'u': return mod == VM_HORN ? 10 : 9;
	case 'y': return 11;
	}
	return -1;
}

static int utf8_put(unsigned cp, char *o)
{
	if (cp < 0x80) {
		o[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		o[0] = (char)(0xC0 | (cp >> 6));
		o[1] = (char)(0x80 | (cp & 0x3F));
		return 2;
	}
	o[0] = (char)(0xE0 | (cp >> 12));
	o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
	o[2] = (char)(0x80 | (cp & 0x3F));
	return 3;
}

static int tl_tone_target(const struct tl_letter *L, int n)
{
	int start = 0;
	if (n >= 3 && L[0].base == 'q' && L[0].mod == VM_NONE &&
	    L[1].base == 'u' && L[1].mod == VM_NONE && tl_vowel((char)L[2].base))
		start = 2;   /* qu- onset */
	else if (n >= 3 && L[0].base == 'g' && L[0].mod == VM_NONE &&
		 L[1].base == 'i' && L[1].mod == VM_NONE &&
		 tl_vowel((char)L[2].base))
		start = 2;   /* gi- onset */
	int last = -1;
	for (int i = start; i < n; i++)
		if (tl_vowel((char)L[i].base))
			last = i;
	if (last < 0)
		return -1;
	int rs = last;
	while (rs > start && tl_vowel((char)L[rs - 1].base))
		rs--;
	for (int i = last; i >= rs; i--)
		if (L[i].mod == VM_BREVE || L[i].mod == VM_CIRC ||
		    L[i].mod == VM_HORN)
			return i;   /* ấ, ề, ướ...: tone on the modified vowel */
	int len = last - rs + 1;
	if (len >= 3)
		return rs + len / 2;                  /* oai -> a */
	if (len == 2)
		return (last < n - 1) ? last : rs;    /* hoàn vs hòa */
	return rs;
}

static void tl_append(struct tl_letter *L, int *np, char base, int upper)
{
	L[*np].base = (unsigned char)base;
	L[*np].mod = VM_NONE;
	L[*np].tone = 0;
	L[*np].upper = (unsigned char)upper;
	(*np)++;
}

static void tl_step(struct tl_letter *L, int *np, char rawc, char prev)
{
	int key = (rawc >= 'A' && rawc <= 'Z') ? rawc + 32 : rawc;
	int upper = rawc >= 'A' && rawc <= 'Z';
	int n = *np;

	if (key == 's' || key == 'f' || key == 'r' || key == 'x' || key == 'j') {
		int want = key == 's' ? TL_ACUTE : key == 'f' ? TL_GRAVE :
			   key == 'r' ? TL_HOOK : key == 'x' ? TL_TILDE : TL_DOT;
		if (prev == key) {
			for (int i = 0; i < n; i++)
				L[i].tone = 0;
			tl_append(L, &n, (char)key, upper);
			*np = n;
			return;
		}
		int has = 0;
		for (int i = 0; i < n; i++)
			if (tl_vowel((char)L[i].base))
				has = 1;
		if (!has) {
			tl_append(L, &n, (char)key, upper);
			*np = n;
			return;
		}
		int t = tl_tone_target(L, n);
		if (t >= 0)
			L[t].tone = (unsigned char)want;
		*np = n;
		return;
	}
	if (key == 'z') {
		int had = 0;
		for (int i = 0; i < n; i++)
			if (L[i].tone) {
				L[i].tone = 0;
				had = 1;
			}
		if (!had)
			tl_append(L, &n, 'z', upper);
		*np = n;
		return;
	}
	if (key == 'w') {
		if (n > 0) {
			struct tl_letter *l = &L[n - 1];
			if (l->base == 'a' && l->mod == VM_NONE) {
				l->mod = VM_BREVE;
				return;
			}
			if (l->base == 'a' && l->mod == VM_BREVE) {
				tl_append(L, &n, 'w', upper);
				*np = n;
				return;
			}
			if (l->base == 'o' && l->mod == VM_NONE) {
				l->mod = VM_HORN;
				if (n > 1 && L[n - 2].base == 'u' &&
				    L[n - 2].mod == VM_NONE)
					L[n - 2].mod = VM_HORN;  /* uow -> ươ */
				return;
			}
			if (l->base == 'o' && l->mod == VM_HORN) {
				tl_append(L, &n, 'w', upper);
				*np = n;
				return;
			}
			if (l->base == 'u' && l->mod == VM_NONE) {
				l->mod = VM_HORN;
				return;
			}
			if (l->base == 'u' && l->mod == VM_HORN) {
				tl_append(L, &n, 'w', upper);
				*np = n;
				return;
			}
		}
		tl_append(L, &n, 'u', upper);
		L[n - 1].mod = VM_HORN;      /* w alone -> ư */
		*np = n;
		return;
	}
	if ((key == 'a' || key == 'e' || key == 'o') && n > 0) {
		struct tl_letter *l = &L[n - 1];
		if (l->base == key && l->tone == 0 && l->mod == VM_NONE) {
			l->mod = VM_CIRC;        /* aa, ee, oo */
			return;
		}
	}
	if (key == 'd' && n > 0) {
		struct tl_letter *l = &L[n - 1];
		if (l->base == 'd' && l->mod == VM_NONE) {
			l->mod = VM_STROKE;      /* dd */
			return;
		}
	}
	tl_append(L, &n, (char)key, upper);
	*np = n;
}

static void tl_eval(const char *raw, struct tl_letter *L, int *np)
{
	int n = 0;
	char prev = 0;
	for (const char *p = raw; *p; p++) {
		tl_step(L, &n, *p, prev);
		prev = (*p >= 'A' && *p <= 'Z') ? (char)(*p + 32) : *p;
	}
	*np = n;
}

static void tl_render(const struct tl_letter *L, int n, char *out, int cap)
{
	int o = 0;
	for (int i = 0; i < n && o + 4 < cap; i++) {
		unsigned cp;
		int r = L[i].base == 'd' && L[i].mod == VM_STROKE ? -2 :
			vn_row(L[i].base, L[i].mod);
		if (r == -2) {
			cp = L[i].upper ? 0x0110 : 0x0111;
		} else if (r >= 0) {
			cp = (L[i].upper ? vn_upper : vn_lower)[r][L[i].tone];
		} else {
			out[o++] = (char)(L[i].upper ? L[i].base - 32 : L[i].base);
			continue;
		}
		o += utf8_put(cp, out + o);
	}
	out[o] = 0;
}

static void tl_apply(struct kb_telex *t, char *text, int *len, int cap)
{
	struct tl_letter L[48];
	int n;
	tl_eval(t->raw, L, &n);
	char buf[192];
	tl_render(L, n, buf, sizeof(buf));
	int bl = (int)strlen(buf);
	*len = t->start;
	if (bl > cap - 1 - *len)
		bl = cap - 1 - *len;
	if (bl > 0) {
		memcpy(text + *len, buf, (size_t)bl);
		*len += bl;
	}
	text[*len] = 0;
}

void kb_telex_end(struct kb_telex *t)
{
	t->active = 0;
	t->raw[0] = 0;
}

void kb_telex_key(struct kb_telex *t, char *text, int *len, int cap, char c)
{
	if (!t->active) {
		t->active = 1;
		t->start = *len;
		t->raw[0] = 0;
		int s = *len;
		while (s > 0 && *len - s < 31) {
			unsigned char pc = (unsigned char)text[s - 1] | 32;
			if (pc < 'a' || pc > 'z')
				break;
			s--;
		}
		if (s < *len) {
			memcpy(t->raw, text + s, (size_t)(*len - s));
			t->raw[*len - s] = 0;
			t->start = s;
		}
	}
	int rl = (int)strlen(t->raw);
	if (rl >= (int)sizeof(t->raw) - 1)
		return;
	t->raw[rl] = c;
	t->raw[rl + 1] = 0;
	tl_apply(t, text, len, cap);
}

void kb_telex_backspace(struct kb_telex *t, char *text, int *len, int cap)
{
	if (t->active) {
		int rl = (int)strlen(t->raw);
		if (rl > 0) {
			t->raw[rl - 1] = 0;
			if (t->raw[0]) {
				tl_apply(t, text, len, cap);
			} else {
				*len = t->start;
				text[*len] = 0;
				t->active = 0;
			}
		}
		return;
	}
	if (*len > 0) {
		do {
			(*len)--;
		} while (*len > 0 && ((unsigned char)text[*len] & 0xC0) == 0x80);
		text[*len] = 0;
	}
}
