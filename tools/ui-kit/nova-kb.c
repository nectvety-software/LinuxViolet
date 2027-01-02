/* Shared on-screen keyboard implementation (see nova-kb.h).
 *
 * Material You Expressive skin: pastel mint canvas, white pill keycaps,
 * lavender modifier keys, olive badges/switches and in-keyboard panels.
 * Key codes, tool codes (5 = clipboard, 6 = mic), K_LANG and the Telex
 * engine are unchanged so every existing caller keeps its behavior. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>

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
/* halves sum = 20 on every bottom row. */
static const struct kb_key kb_abc4[] = {
	{ "?123", 4, K_PAGE }, { "VI", 3, K_LANG }, { ",", 2, K_CHAR },
	{ "", 6, K_SPACE }, { ".", 2, K_CHAR }, { "enter", 3, K_ENTER },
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
	{ "ABC", 4, K_PAGE }, { "VI", 3, K_LANG }, { ",", 2, K_CHAR },
	{ "", 6, K_SPACE }, { ".", 2, K_CHAR }, { "enter", 3, K_ENTER },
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
	(void)bottom;   /* the sheet is full-height; keys stay above the
			 * gesture strip via KB_BOT, like the shell */
	/* Unified system keyboard geometry: exactly the shell's
	 * vq_kb_sheet_geo metrics (screens_wifi.c) - KBM 6u, gap/row gap 5u,
	 * KB_BOT 10u, key height fitted to 46% of the screen (max 50u,
	 * min 26u), landscape docks right at 52% width. The panel runs from
	 * the toolbar down to the bottom of the screen so no app background
	 * strip can ever show below the keys. */
	int u = ui_unit();
	int w = W(), h = H();
	int land = w > h;
	int bot = 10 * u;
	int keyh = 50 * u;
	int fit = land ? (h - 96 * u - 2 * bot - 3 * 5 * u) / 4
		       : (h * 46 / 100 - 3 * 5 * u - bot) / 4;
	if (fit > keyh) fit = keyh;
	if (fit < 26 * u) fit = 26 * u;
	g->key_h = fit;
	g->gap = 5 * u;
	g->row_gap = 5 * u;
	g->tool_h = toolbar ? 36 * u : 0;
	int extra = toolbar ? g->tool_h + 6 * u : 0;
	if (land) {
		g->kbm = (w - w * 52 / 100) + 6 * u;
		g->half = (w * 52 / 100 - 2 * 6 * u + g->gap) / 20;
		g->row_y0 = 96 * u;
		g->y = g->row_y0 - 16 * u - extra;
	} else {
		g->kbm = 6 * u;
		g->half = (w - 2 * 6 * u + g->gap) / 20;
		g->row_y0 = h - 4 * g->key_h - 3 * g->row_gap - bot;
		g->y = g->row_y0 - 8 * u - extra;
	}
	g->tool_y = g->y + 4 * u;
	g->h = h - g->y;
}

static long long mono_ms(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

/* ---------- persistent preferences & palettes ---------- */

const char *kb_state_dir(void)
{
	const char *b = getenv("NOVA_STATE_DIR");
	return (b && *b) ? b : "/opt/state";
}

static void kb_pref_path(const char *name, char *out, size_t cap)
{
	snprintf(out, cap, "%s/%s", kb_state_dir(), name);
}

int kb_pref_get(const char *name, int def)
{
	char path[320];
	if (!name || !*name)
		return def;
	kb_pref_path(name, path, sizeof(path));
	FILE *f = fopen(path, "r");
	if (!f)
		return def;
	int v = def;
	if (fscanf(f, "%d", &v) != 1)
		v = def;
	fclose(f);
	return v;
}

static void kb_cfg_invalidate(void);

int kb_pref_set(const char *name, int val)
{
	char path[320], tmp[336];
	if (!name || !*name)
		return -1;
	(void)mkdir(kb_state_dir(), 0755);
	kb_pref_path(name, path, sizeof(path));
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return -1;
	fprintf(f, "%d\n", val);
	fclose(f);
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	kb_cfg_invalidate();
	return 0;
}

struct kb_cfg {
	int theme, expressive, hints, onehand, ai_tools, voice_key;
	char state_dir[256];
	long long loaded_ms;
	int valid;
};
static struct kb_cfg g_cfg;

static const struct kb_cfg *kb_cfg(void)
{
	long long now = mono_ms();
	const char *sd = kb_state_dir();
	if (g_cfg.valid && strcmp(g_cfg.state_dir, sd) != 0)
		g_cfg.valid = 0;
	if (g_cfg.valid && now - g_cfg.loaded_ms < 300)
		return &g_cfg;
	snprintf(g_cfg.state_dir, sizeof(g_cfg.state_dir), "%s", sd);
	g_cfg.theme = kb_pref_get("kb_theme", 0);
	if (g_cfg.theme < 0 || g_cfg.theme > 4)
		g_cfg.theme = 0;
	g_cfg.expressive = kb_pref_get("kb_expressive", 1) != 0;
	g_cfg.hints = kb_pref_get("kb_hints", 1) != 0;
	g_cfg.onehand = kb_pref_get("kb_onehand", 0);
	if (g_cfg.onehand < 0 || g_cfg.onehand > 2)
		g_cfg.onehand = 0;
	g_cfg.ai_tools = kb_pref_get("kb_ai_tools", 1) != 0;
	g_cfg.voice_key = kb_pref_get("kb_voice_key", 1) != 0;
	g_cfg.loaded_ms = now;
	g_cfg.valid = 1;
	return &g_cfg;
}

static void kb_cfg_invalidate(void) { g_cfg.valid = 0; }

void kb_prefs_reset_defaults(void)
{
	kb_pref_set("kb_theme", 0);
	kb_pref_set("kb_expressive", 1);
	kb_pref_set("kb_hints", 1);
	kb_pref_set("kb_onehand", 0);
	kb_pref_set("kb_ai_tools", 1);
	kb_pref_set("kb_menu_key", 1);
	kb_pref_set("kb_voice_key", 1);
	kb_cfg_invalidate();
}

void kb_theme_palette(int theme, struct kb_palette *p)
{
	static const struct kb_palette pal[5] = {
		/* 0: Mint pastel (reference Material You Expressive) */
		{ 0xE5F4DF, 0xFFFFFF, 0xE4DFFC, 0xCBBFFA, 0x1B2118, 0x5E6858,
		  0x3D631C, 0x3D631C, 0x5A6454, 0x385E0B, 0xC4D4B9, 0xFFFFFF },
		/* 1: Lavender */
		{ 0xECE5FA, 0xFFFFFF, 0xD6F1DC, 0xB5E2BE, 0x221A31, 0x62576F,
		  0x543892, 0x543892, 0x655D73, 0x543892, 0xD2C8E6, 0xFFFFFF },
		/* 2: Peach cream */
		{ 0xFBEADF, 0xFFFFFF, 0xDCF0E1, 0xBBDFC6, 0x2B1C14, 0x756153,
		  0x8A4B1D, 0x8A4B1D, 0x7A6A5E, 0x7E4418, 0xEAD2C2, 0xFFFFFF },
		/* 3: Sky mist */
		{ 0xE0F1FA, 0xFFFFFF, 0xE5DFFC, 0xCFC8F8, 0x152632, 0x566975,
		  0x1E5E80, 0x1E5E80, 0x5B6E79, 0x1D5878, 0xC2DCEB, 0xFFFFFF },
		/* 4: Olive night (dark) */
		{ 0x1E2818, 0x2F3D27, 0x4C4566, 0x685C8F, 0xF0F6EA, 0xB3C2A8,
		  0xB5E38D, 0xB5E38D, 0xB0BFA5, 0x4E7423, 0x44533A, 0x2A3623 },
	};
	if (theme < 0 || theme > 4)
		theme = 0;
	if (p)
		*p = pal[theme];
}

int kb_theme_current(void) { return kb_cfg()->theme; }
int kb_expressive_enabled(void) { return kb_cfg()->expressive; }
int kb_hints_enabled(void) { return kb_cfg()->hints; }

/* ---------- key boxes & hit test (shared geometry) ---------- */

void kb_key_box(const struct kb_geo *g, int page, int row, int idx,
		 int *x, int *y, int *w, int *h)
{
	const struct kb_row *rows = kb_rows(page);
	const struct kb_row *r = &rows[row];
	int hx = g->kbm + r->indent * g->half;
	for (int i = 0; i < idx; i++)
		hx += r->keys[i].halves * g->half;
	int kw = r->keys[idx].halves * g->half - g->gap;
	int oh = kb_cfg()->onehand;
	if (oh) {
		int span = 20 * g->half;
		int narrow = span * 76 / 100;
		int ox = oh == 1 ? g->kbm : g->kbm + (span - narrow);
		int rx = ox + (hx - g->kbm) * narrow / span;
		int rw = kw * narrow / span;
		if (rw >= 6)
			hx = rx, kw = rw;
	}
	*x = hx;
	*w = kw;
	*y = g->row_y0 + row * (g->key_h + g->row_gap);
	*h = g->key_h;
}

static void key_label(int x, int y, int w, int h, int s, uint32_t rgb,
		      const char *t)
{
	/* TTF ascender baseline sits at ~14.7*s of the 16*s box, so glyphs
	 * render ~2.5*s below geometric centre; lift to optically centre. */
	int ty = y + (h - 16 * s) / 2 - s * 5 / 2;
	nv_text(x + (w - nv_textw(s, t)) / 2, ty, s, rgb, t);
}

static void key_period_dot(int x, int y, int w, int h, uint32_t rgb)
{
	int r = h / 16;
	if (r < 3) r = 3;
	nv_rrect(x + w / 2 - r, y + h / 2 - r, r * 2, r * 2, r, rgb);
}

/* Largest text scale that fits a label in a key of width w pixels. */
static int key_fit_scale(const char *text, int w, int max_s)
{
	int s = max_s;
	while (s > 1 && nv_textw(s, text) > w - 16)
		s--;
	return s;
}

static void kb_text_bold(int x, int y, int s, uint32_t rgb, const char *t)
{
	nv_text(x, y, s, rgb, t);
	nv_text(x + (s > 2 ? 2 : 1), y, s, rgb, t);
}

static void kb_text_bold_center(int x, int y, int w, int s, uint32_t rgb,
				const char *t)
{
	int tx = x + (w - nv_textw(s, t)) / 2;
	kb_text_bold(tx, y, s, rgb, t);
}

/* Top-rounded sheet background (square bottom corners, like Gboard). */
static void kb_top_sheet(int y, int h, int r, uint32_t col)
{
	int w = W();
	if (r < 1) {
		nv_fill(0, y, w, h, col);
		return;
	}
	if (r * 2 > h)
		r = h / 2;
	nv_rrect(0, y, w, r * 2, r, col);
	nv_fill(0, y + r, w, h - r, col);
}

/* Wraps `text` by spaces (never splits a UTF-8 sequence mid-codepoint)
 * into lines of at most maxw pixels. Returns y after the last drawn line. */
static int kb_wrap_lines(int x, int y, int maxw, int s, uint32_t rgb,
			 int line_step, const char *text, int max_lines,
			 int center_cx, int bold)
{
	char line[320];
	int li = 0;
	const char *p = text;
	while (*p && li < max_lines) {
		while (*p == ' ') p++;
		if (!*p) break;
		line[0] = 0;
		while (*p) {
			const char *ws = p;
			while (*ws && *ws != ' ') ws++;
			size_t wlen = (size_t)(ws - p);
			char cand[320];
			size_t cl = strlen(line);
			if (cl >= sizeof(cand) - 1) cl = sizeof(cand) - 2;
			memcpy(cand, line, cl);
			if (cl > 0 && cl < sizeof(cand) - 1) cand[cl++] = ' ';
			size_t copy = wlen;
			if (copy > sizeof(cand) - 1 - cl) copy = sizeof(cand) - 1 - cl;
			memcpy(cand + cl, p, copy);
			cand[cl + copy] = 0;
			if (cl > 0 && nv_textw(s, cand) > maxw) {
				if (nv_textw(s, line) > 0 && li < max_lines) {
					int dx = center_cx ? center_cx - nv_textw(s, line) / 2 : x;
					if (bold) kb_text_bold(dx, y, s, rgb, line);
					else nv_text(dx, y, s, rgb, line);
				}
				li++;
				y += line_step;
				line[0] = 0;
				continue; /* retry this token on the next line */
			}
			strcpy(line, cand);
			p = ws;
			while (*p == ' ') p++;
		}
		if (line[0] && li < max_lines) {
			int dx = center_cx ? center_cx - nv_textw(s, line) / 2 : x;
			if (bold) kb_text_bold(dx, y, s, rgb, line);
			else nv_text(dx, y, s, rgb, line);
			li++;
			y += line_step;
		}
	}
	return y;
}

/* ---------- Material You icons & sunburst badge ---------- */

#define CP_APPS        0xE5C3
#define CP_WAND        0xE663
#define CP_SPARKLES    0xE65F
#define CP_SMILEY      0xE7F2
#define CP_EMOTICONS   0xEA22
#define CP_PASTE       0xE14F
#define CP_MIC         0xE029
#define CP_STOP        0xE047
#define CP_GRAPHIC_EQ  0xE1B8
#define CP_SETTINGS    0xE8B8
#define CP_EDIT        0xE3C9
#define CP_PALETTE     0xE40A
#define CP_HAND        0xE925
#define CP_INFO        0xE88E
#define CP_VERIFIED    0xEF76
#define CP_CLOSE       0xE5CD
#define CP_BACK        0xE5C4
#define CP_CHECK       0xE5CA
#define CP_CHEVRON_R   0xE5CC
#define CP_SEARCH      0xE8B6
#define CP_REFRESH     0xE5D5
#define CP_ARROW_UP    0xE5D8
#define CP_BACKSPACE   0xE14A
#define CP_MOOD        0xE7F2
#define CP_FACE        0xE87C

/* Sunburst / flower badge: core disc + 16 evenly spaced scalloped petals. */
static const int kb_cs16[16] = {
	100, 92, 71, 38, 0, -38, -71, -92,
	-100, -92, -71, -38, 0, 38, 71, 92
};
static const int kb_sn16[16] = {
	0, 38, 71, 92, 100, 92, 71, 38,
	0, -38, -71, -92, -100, -92, -71, -38
};

static void draw_sunburst(int cx, int cy, int core_r, uint32_t col)
{
	int pr = core_r * 3 / 8;
	int ring = core_r * 4 / 5;
	for (int i = 0; i < 16; i++) {
		int px = cx + kb_cs16[i] * ring / 100;
		int py = cy + kb_sn16[i] * ring / 100;
		nv_rrect(px - pr, py - pr, pr * 2, pr * 2, pr, col);
	}
	nv_rrect(cx - core_r, cy - core_r, core_r * 2, core_r * 2, core_r, col);
}

/* Toolbar slots: tool ids 0 (menu), 1 (writing tools), 3 (symbols),
 * 5 (clipboard), 6 (mic).  Positions are shared by draw and hit test. */
static int kb_panel;
static int kb_panel_parent;
static int kb_subpage;
static int kb_upd_status_row = -1;

static const int kb_tool_ids[5] = { 0, 1, 3, 5, 6 };

static void kb_tool_layout(const struct kb_geo *g, int cx[5], int *cy,
			   int *vis, int *badge_r)
{
	int span = 20 * g->half - g->gap;
	int x0 = g->kbm;
	int oh = kb_cfg()->onehand;
	if (oh) {
		int narrow = (span + g->gap) * 76 / 100;
		x0 = oh == 1 ? g->kbm : g->kbm + (span + g->gap - narrow);
		span = narrow - g->gap;
	}
	static const int frac[5] = { 8, 25, 42, 59, 92 };
	for (int i = 0; i < 5; i++)
		cx[i] = x0 + span * frac[i] / 100;
	*cy = g->tool_y + g->tool_h / 2;
	*vis = 31;
	if (!kb_pref_get("kb_menu_key", 1) && !kb_panel) *vis &= ~(1 << 0);
	if (!kb_cfg()->ai_tools && kb_panel != KB_PANEL_WRITE) *vis &= ~(1 << 1);
	if (!kb_cfg()->voice_key) *vis &= ~(1 << 4);
	*badge_r = 14 * ui_unit();
}

void kb_draw_toolbar(const struct kb_geo *g, kb_icon_fn icon)
{
	(void)icon;
	if (!g->tool_h)
		return;
	struct kb_palette p;
	kb_theme_palette(kb_theme_current(), &p);
	int cx[5], cy, vis, br;
	kb_tool_layout(g, cx, &cy, &vis, &br);
	int u = ui_unit();
	int open = kb_panel_open();

	/* Slot 0: app grid on an olive rounded-square badge, or X when a panel is open. */
	if (vis & (1 << 0)) {
		nv_rrect(cx[0] - br, cy - br, br * 2, br * 2, br * 2 / 3, p.olive_bg);
		nv_icon(cx[0], cy, br, 0xFFFFFF, open ? CP_CLOSE : CP_APPS);
	}

	/* Slot 1: sparkle wand (Writing Tools). */
	if (vis & (1 << 1)) {
		if (open == KB_PANEL_WRITE) {
			nv_rrect(cx[1] - br, cy - br, br * 2, br * 2, br, p.olive_bg);
			nv_icon(cx[1], cy, br, 0xFFFFFF, CP_WAND);
		} else {
			nv_icon(cx[1], cy, br + 2 * u, p.text, CP_WAND);
		}
	}

	/* Slot 2 (logical tool 3): smiley / symbols drawer. */
	if (open == KB_PANEL_SYMBOLS) {
		nv_rrect(cx[2] - br, cy - br, br * 2, br * 2, br, p.olive_bg);
		nv_icon(cx[2], cy, br, 0xFFFFFF, CP_SMILEY);
	} else {
		nv_icon(cx[2], cy, br + 2 * u, p.text, CP_SMILEY);
	}

	/* Slot 3 (logical tool 5): clipboard history. */
	nv_icon(cx[3], cy, br + u, p.text, CP_PASTE);

	/* Slot 4 (logical tool 6): mic on olive sunburst badge. */
	if (vis & (1 << 4)) {
		int vs = kb_voice_ui_state(NULL, 0);
		if (vs == KB_VOICE_LISTENING) {
			draw_sunburst(cx[4], cy, br, 0xD93025);
			nv_icon(cx[4], cy, br, 0xFFFFFF, CP_STOP);
		} else if (vs == KB_VOICE_TRANSCRIBING) {
			draw_sunburst(cx[4], cy, br, p.olive_bg);
			nv_icon(cx[4], cy, br, 0xFFFFFF, CP_GRAPHIC_EQ);
		} else {
			draw_sunburst(cx[4], cy, br, p.olive_bg);
			nv_icon(cx[4], cy, br, 0xFFFFFF, CP_MIC);
		}
	}
}

/* ---------- panels state (rendered inside kb_draw) ---------- */

static char kb_ins[768];
static char kb_status[192];

static void kb_ins_queue(const char *s)
{
	if (!s || !*s)
		return;
	size_t n = strlen(kb_ins), add = strlen(s);
	if (n + add >= sizeof(kb_ins))
		add = sizeof(kb_ins) - 1 - n;
	if (add > 0) {
		memcpy(kb_ins + n, s, add);
		kb_ins[n + add] = 0;
	}
}

int kb_panel_open(void) { return kb_panel; }

void kb_panel_set(int panel)
{
	if (panel < 0 || panel > KB_PANEL_UPDATES)
		panel = KB_PANEL_NONE;
	kb_panel = panel;
	kb_panel_parent = 0;
	kb_subpage = 0;
	kb_status[0] = 0;
}

int kb_panel_take_text(char *out, size_t cap)
{
	if (!out || cap == 0)
		return 0;
	if (!kb_ins[0]) {
		out[0] = 0;
		return 0;
	}
	snprintf(out, cap, "%s", kb_ins);
	kb_ins[0] = 0;
	return 1;
}

static void kb_open_sub(int panel, int parent)
{
	kb_panel = panel;
	kb_panel_parent = parent;
	kb_subpage = 0;
	kb_status[0] = 0;
	kb_upd_status_row = -1;
}


/* Switch widget: dark olive track + white thumb with olive check when ON. */
static void kb_switch(int rx_right, int cy, const struct kb_palette *p, int on)
{
	int u = ui_unit();
	int pw = 34 * u, ph = 20 * u;
	int px = rx_right - pw;
	int py = cy - ph / 2;
	uint32_t track = on ? p->olive_bg : p->off_bg;
	nv_rrect(px, py, pw, ph, ph / 2, track);
	int td = ph - 4 * u;
	int tx = on ? px + pw - td - 2 * u : px + 2 * u;
	nv_rrect(tx, py + 2 * u, td, td, td / 2, 0xFFFFFF);
	if (on)
		nv_icon(tx + td / 2, py + 2 * u + td / 2, td * 3 / 5, p->olive_bg, CP_CHECK);
}

static void kb_circle_check(int cx, int cy, int r, const struct kb_palette *p,
			    int on)
{
	if (on) {
		nv_rrect(cx - r, cy - r, r * 2, r * 2, r, p->olive_bg);
		nv_icon(cx, cy, r, 0xFFFFFF, CP_CHECK);
	} else {
		nv_rrect_outline(cx - r, cy - r, r * 2, r * 2, r, ui_unit(),
				 p->off_bg);
	}
}

/* ---------- panel geometry (shared by draw and tap) ---------- */

static void kb_hdr_geo(const struct kb_geo *g, int *hy, int *hh, int *bsz)
{
	int u = ui_unit();
	*hh = 26 * u;
	*hy = g->row_y0 - 3 * u;
	*bsz = 24 * u;
}

/* header rects: 0 = back circle (left), 1 = done check square (right) */
static void kb_hdr_btn(int idx, int hy, int hh, int bsz, int scr_w,
		       int *x, int *y, int *w, int *h)
{
	int u = ui_unit();
	*y = hy + (hh - bsz) / 2;
	*w = bsz;
	*h = bsz;
	if (idx == 0) *x = 12 * u;
	else *x = scr_w - 12 * u - bsz;
}

/* generic tab strip (2 equal tabs) */
static void kb_tabs_geo(const struct kb_geo *g, int *ty, int *th, int *tw)
{
	int u = ui_unit();
	int hy, hh, bsz;
	kb_hdr_geo(g, &hy, &hh, &bsz);
	*th = 24 * u;
	*ty = hy + hh + 5 * u;
	*tw = (W() - 24 * u - 6 * u) / 2;
}

/* settings rows inside the group card */
static void kb_set_rows_geo(const struct kb_geo *g, int *cy, int *ch, int *rh)
{
	int u = ui_unit();
	int ty, th, tw;
	kb_tabs_geo(g, &ty, &th, &tw);
	*cy = ty + th + 6 * u;
	*ch = g->y + g->h - 5 * u - *cy;
	*rh = *ch / 4;
}

static void kb_menu_card_box(const struct kb_geo *g, int idx,
			     int *x, int *y, int *w, int *h)
{
	int u = ui_unit();
	int gx = 12 * u, gw = W() - 24 * u;
	int col = idx % 2, r = idx / 2;
	int cgap = 6 * u;
	int cw = (gw - cgap) / 2;
	int top = g->row_y0 - 2 * u;
	int bot = g->y + g->h - 30 * u;
	int cgv = 6 * u;
	int ch = (bot - top - 2 * cgv) / 3;
	*x = gx + col * (cw + cgap);
	*y = top + r * (ch + cgv);
	*w = cw;
	*h = ch;
}

static void kb_menu_fab_box(const struct kb_geo *g, int *x, int *y, int *w, int *h)
{
	int u = ui_unit();
	*w = 34 * u;
	*h = 22 * u;
	*x = W() - 14 * u - *w;
	*y = g->y + g->h - 5 * u - *h;
}

static void kb_snip_box(const struct kb_geo *g, int idx,
			int *x, int *y, int *w, int *h)
{
	int u = ui_unit();
	int hy, hh, bsz;
	kb_hdr_geo(g, &hy, &hh, &bsz);
	int cy0 = hy + hh + 5 * u;
	int cb = g->y + g->h - 5 * u;
	int ch = cb - cy0;
	int hero_h = ch * 48 / 100;
	int gy = cy0 + 4 * u + hero_h + 6 * u;
	int gap = 6 * u;
	int col = idx % 3, r = idx / 3;
	int cw = (W() - 24 * u - 2 * gap) / 3;
	int chh = (cb - gy - gap) / 2;
	*w = cw;
	*h = chh;
	*x = 12 * u + col * (cw + gap);
	*y = gy + r * (chh + gap);
}

/* Snippet & symbol tables */
static const char *kb_snips[6] = {
	"Xin chào!", "Cảm ơn bạn", "Không có gì",
	"Chào buổi sáng", "Hẹn gặp lại", "Mong nhận hồi âm"
};
static const char *kb_syms[12] = {
	"…", "—", "•", "©",
	"®", "°", "±", "×",
	"÷", "€", "£", "≈"
};
static const struct { unsigned cp; const char *txt; } kb_faces[6] = {
	{ CP_EMOTICONS, ":)" }, { 0xE811, ":D" }, { CP_SMILEY, ";)" },
	{ CP_MOOD, ":(" }, { CP_FACE, ":P" }, { CP_SPARKLES, ":O" },
};

static const char *kb_theme_name(int t)
{
	switch (t) {
	case 1: return "Lavender mơ";
	case 2: return "Peach kem";
	case 3: return "Sky mist";
	case 4: return "Olive đêm";
	default: return "Mint pastel";
	}
}

/* ---------- panel painting ---------- */

static void kb_hdr_draw(const struct kb_geo *g, const struct kb_palette *p,
			const char *title)
{
	int u = ui_unit();
	int hy, hh, bsz, x, y, w, h;
	kb_hdr_geo(g, &hy, &hh, &bsz);
	/* White circle back arrow (Image 1 Writing Tools header). */
	kb_hdr_btn(0, hy, hh, bsz, W(), &x, &y, &w, &h);
	nv_rrect(x, y, w, h, w / 2, p->card);
	nv_icon(x + w / 2, y + h / 2, w * 2 / 3, p->text, CP_BACK);
	/* Bold title */
	int ts = key_fit_scale(title, W() - (x + w + 12 * u) - (x + w), 3);
	kb_text_bold(x + w + 8 * u, y + (h - 16 * ts) / 2 - ts * 2,
		     ts, p->text, title);
	/* Right olive check square (close panel, Image 2 right olive check). */
	kb_hdr_btn(1, hy, hh, bsz, W(), &x, &y, &w, &h);
	nv_rrect(x, y, w, h, bsz / 3, p->olive_bg);
	nv_icon(x + w / 2, y + h / 2, w * 2 / 3, 0xFFFFFF, CP_CHECK);
}

static void kb_tabs_draw(const struct kb_geo *g, const struct kb_palette *p,
			 const char *t0, const char *t1)
{
	int ty, th, tw;
	kb_tabs_geo(g, &ty, &th, &tw);
	const char *labels[2] = { t0, t1 };
	for (int i = 0; i < 2; i++) {
		int x = 12 * ui_unit() + i * (tw + 6 * ui_unit());
		int on = kb_subpage == i;
		nv_rrect(x, ty, tw, th, th / 2, on ? p->olive_bg : p->key);
		int s = key_fit_scale(labels[i], tw, 2);
		key_label(x, ty, tw, th, s, on ? 0xFFFFFF : p->text, labels[i]);
	}
}

static void kb_panel_menu_draw(const struct kb_geo *g,
			       const struct kb_palette *p)
{
	int u = ui_unit();
	int top = g->row_y0 - 4 * u;
	kb_top_sheet(top, g->y + g->h - top, kb_expressive_enabled() ? 5 * u : 0, p->bg);
	/* Repaint toolbar on clean mint canvas so toolbar stays live. */
	if (g->tool_h)
		kb_draw_toolbar(g, NULL);

	static const unsigned cps[6] = {
		CP_SETTINGS, CP_WAND, CP_EDIT, CP_PALETTE, CP_HAND, CP_INFO
	};
	static const char *titles[6] = {
		"Cài đặt", "Công cụ viết", "Soạn thảo", "Chủ đề", "Một tay", "Cập nhật"
	};
	for (int i = 0; i < 6; i++) {
		int x, y, w, h;
		kb_menu_card_box(g, i, &x, &y, &w, &h);
		nv_rrect(x, y + u, w, h, 14 * u, nv_mix(p->bg, p->text, 10));
		nv_rrect(x, y, w, h, 14 * u, p->card);
		int ir = 10 * u;
		int icx = x + 12 * u + ir, icy = y + h / 2;
		nv_rrect(icx - ir, icy - ir, ir * 2, ir * 2, ir, p->bg);
		nv_icon(icx, icy, ir * 11 / 10, p->accent, cps[i]);
		int tx = icx + ir + 8 * u;
		int maxw = x + w - 24 * u - tx;
		int s = key_fit_scale(titles[i], maxw, 3);
		kb_text_bold(tx, y + (h - 16 * s) / 2, s, p->text, titles[i]);
		nv_icon(x + w - 15 * u, y + h / 2, 13 * u, p->desc, CP_CHEVRON_R);
	}

	/* Bottom strip: 3 centred page dots + outlined edit pill (Image 1 top). */
	int fx, fy, fw, fh;
	kb_menu_fab_box(g, &fx, &fy, &fw, &fh);
	int dcy = fy + fh / 2;
	nv_rrect(W() / 2 - 13 * u - 3 * u, dcy - 3 * u, 6 * u, 6 * u, 3 * u, p->olive_bg);
	nv_rrect(W() / 2 - 3 * u, dcy - 3 * u, 6 * u, 6 * u, 3 * u,
		 nv_mix(p->bg, p->olive_bg, 35));
	nv_rrect(W() / 2 + 13 * u - 3 * u, dcy - 3 * u, 6 * u, 6 * u, 3 * u,
		 nv_mix(p->bg, p->olive_bg, 35));
	nv_rrect_outline(fx, fy, fw, fh, fh / 2, 2 * u, p->olive_bg);
	nv_icon(fx + fw / 2, fy + fh / 2, 12 * u, p->olive_bg, CP_EDIT);
}

static void kb_panel_settings_draw(const struct kb_geo *g,
				   const struct kb_palette *p)
{
	int u = ui_unit();
	kb_hdr_draw(g, p, "Cài đặt bàn phím");
	kb_tabs_draw(g, p, "Công cụ", "Diện mạo");
	int cy, ch, rh;
	kb_set_rows_geo(g, &cy, &ch, &rh);
	nv_rrect(12 * u, cy, W() - 24 * u, 4 * rh, 14 * u, p->card);

	static const char *t_tool[4] = {
		"Bật công cụ viết", "Nút micro trên thanh",
		"Telex tiếng Việt", "Gợi ý số & ký hiệu"
	};
	static const char *s_tool[4] = {
		"Hiện cây đũa thần trên thanh công cụ và bảng soạn thảo nhanh.",
		"Cho phép nhập bằng giọng nói Whisper ngoại tuyến từ bàn phím.",
		"Ngôn ngữ Telex mặc định khi mở bàn phím (phím VI/EN đổi ngay).",
		"In số 1–0 và ký hiệu nhỏ phía trên các phím chữ."
	};
	static const char *t_ui[4] = {
		"Diện mạo Expressive", "Chủ đề bàn phím",
		"Bố cục một tay", "Đặt lại giao diện mặc định"
	};
	static const char *s_ui[4] = {
		"Phím viên thuốc bo tròn, góc trên bo cong và mic hoa mặt trời.",
		"Đổi bảng màu pastel bạc hà, lavender, đào, trời hoặc tối.",
		"Thu gọn bàn phím về một bên để gõ bằng một ngón tay.",
		"Khôi phục chủ đề Mint và các tuỳ chọn giao diện ban đầu."
	};
	const char **tt = kb_subpage ? t_ui : t_tool;
	const char **ss = kb_subpage ? s_ui : s_tool;

	int vi = kb_pref_get("kb_vi", 0);
	static const char *oh_names[3] = { "Tắt", "Trái", "Phải" };
	for (int i = 0; i < 4; i++) {
		int ry = cy + i * rh;
		int tx = 24 * u;
		int maxw = W() - tx - 24 * u - 42 * u;
		kb_text_bold(tx, ry + 5 * u, 2, p->text, tt[i]);
		kb_wrap_lines(tx, ry + 18 * u, maxw, 2, p->desc, 11 * u, ss[i], 2, 0, 0);

		if (i < (kb_subpage ? 1 : 4)) {
			int on = 0;
			if (!kb_subpage) {
				if (i == 0) on = kb_cfg()->ai_tools;
				else if (i == 1) on = kb_cfg()->voice_key;
				else if (i == 2) on = vi;
				else if (i == 3) on = kb_cfg()->hints;
			} else {
				on = kb_expressive_enabled();
			}
			kb_switch(W() - 18 * u, ry + rh / 2, p, on);
		} else if (kb_subpage == 1 && i == 1) {
			const char *nm = kb_theme_name(kb_theme_current());
			nv_text_right(W() - 34 * u, ry + 5 * u, 2, p->accent, nm);
			nv_icon(W() - 20 * u, ry + rh / 2, 10 * u, p->desc, CP_CHEVRON_R);
		} else if (kb_subpage == 1 && i == 2) {
			const char *v = oh_names[kb_cfg()->onehand];
			nv_text_right(W() - 34 * u, ry + 5 * u, 2, p->accent, v);
			nv_icon(W() - 20 * u, ry + rh / 2, 10 * u, p->desc, CP_CHEVRON_R);
		} else {
			nv_icon(W() - 24 * u, ry + rh / 2, 11 * u, p->accent, CP_REFRESH);
		}
		if (i < 3)
			nv_fill(24 * u, ry + rh - 1, W() - 48 * u, 1,
				nv_mix(p->card, p->desc, 28));
	}
}

static void kb_panel_write_draw(const struct kb_geo *g,
				const struct kb_palette *p)
{
	int u = ui_unit();
	kb_hdr_draw(g, p, "Công cụ viết");
	int hy, hh, bsz;
	kb_hdr_geo(g, &hy, &hh, &bsz);
	int cy0 = hy + hh + 5 * u;
	int cb = g->y + g->h - 5 * u;
	int ch = cb - cy0;
	int hero_h = ch * 48 / 100;
	int hy0 = cy0 + 4 * u;
	int cx = W() / 2;

	nv_rrect(12 * u, hy0, W() - 24 * u, hero_h, 16 * u, p->card);
	int ir = 11 * u;
	int icy = hy0 + hero_h * 23 / 100;
	nv_rrect(cx - ir, icy - ir, ir * 2, ir * 2, ir, p->bg);
	nv_icon(cx, icy, ir * 12 / 10, p->accent, CP_SPARKLES);
	int ty = icy + ir + 4 * u;
	kb_text_bold_center(12 * u, ty, W() - 24 * u, 3, p->text,
			    "Bắt đầu soạn thảo");
	kb_wrap_lines(28 * u, ty + 17 * u, W() - 56 * u, 2, p->desc, 11 * u,
		      "Chèn nhanh mẫu câu giao tiếp và dấu câu ngay trên bàn phím, không cần rời màn hình nhập.",
		      3, cx, 0);

	for (int i = 0; i < 6; i++) {
		int x, y, w, h;
		kb_snip_box(g, i, &x, &y, &w, &h);
		nv_rrect(x, y, w, h, h / 2, p->card);
		int s = key_fit_scale(kb_snips[i], w, 3);
		key_label(x, y, w, h, s, p->text, kb_snips[i]);
	}
}

static void kb_sym_cell_box(const struct kb_geo *g, int idx, int cols, int rows,
			    int *x, int *y, int *w, int *h)
{
	int u = ui_unit();
	int ty, th, tw;
	kb_tabs_geo(g, &ty, &th, &tw);
	int top = ty + th + 6 * u;
	int bot = g->y + g->h - 5 * u;
	int gap = 5 * u;
	int cw = (W() - 24 * u - (cols - 1) * gap) / cols;
	int ch = (bot - top - (rows - 1) * gap) / rows;
	int col = idx % cols, r = idx / cols;
	*w = cw;
	*h = ch;
	*x = 12 * u + col * (cw + gap);
	*y = top + r * (ch + gap);
}

static void kb_panel_symbols_draw(const struct kb_geo *g,
				  const struct kb_palette *p)
{
	int u = ui_unit();
	kb_hdr_draw(g, p, "Ký tự & soạn thảo");
	kb_tabs_draw(g, p, "Ký tự", "Biểu cảm");
	if (!kb_subpage) {
		for (int i = 0; i < 12; i++) {
			int x, y, w, h;
			kb_sym_cell_box(g, i, 4, 3, &x, &y, &w, &h);
			nv_rrect(x, y, w, h, 12 * u, p->card);
			key_label(x, y, w, h, key_fit_scale(kb_syms[i], w, 5),
				  p->text, kb_syms[i]);
		}
	} else {
		for (int i = 0; i < 6; i++) {
			int x, y, w, h;
			kb_sym_cell_box(g, i, 3, 2, &x, &y, &w, &h);
			nv_rrect(x, y, w, h, 14 * u, p->card);
			nv_icon(x + w / 2, y + h * 34 / 100, h * 2 / 5,
				p->accent, kb_faces[i].cp);
			key_label(x, y + h / 2, w, h / 2 - 4 * u, 2,
				  p->text, kb_faces[i].txt);
		}
	}
}

static void kb_theme_row_box(const struct kb_geo *g, int idx,
			     int *x, int *y, int *w, int *h)
{
	int u = ui_unit();
	int hy, hh, bsz;
	kb_hdr_geo(g, &hy, &hh, &bsz);
	int top = hy + hh + 6 * u;
	int bot = g->y + g->h - 5 * u;
	int gap = 5 * u;
	int rh = (bot - top - 4 * gap) / 5;
	*x = 12 * u;
	*w = W() - 24 * u;
	*y = top + idx * (rh + gap);
	*h = rh;
}

static void kb_panel_theme_draw(const struct kb_geo *g,
				const struct kb_palette *p)
{
	int u = ui_unit();
	kb_hdr_draw(g, p, "Chủ đề bàn phím");
	static const char *descs[5] = {
		"Bạc hà dịu mắt, phím trắng và lavender (mặc định)",
		"Nền lavender pastel với phím chức năng xanh bạc hà",
		"Nền đào kem ấm với phím chức năng xanh nhạt",
		"Nền xanh trời mây trắng, phím lavender",
		"Nền olive tối dịu sáng cho ban đêm"
	};
	for (int i = 0; i < 5; i++) {
		int x, y, w, h;
		kb_theme_row_box(g, i, &x, &y, &w, &h);
		struct kb_palette tp;
		kb_theme_palette(i, &tp);
		int sel = kb_theme_current() == i;
		nv_rrect(x, y, w, h, 13 * u, p->card);
		if (sel)
			nv_rrect_outline(x, y, w, h, 13 * u, 2 * u, p->olive_bg);
		/* Mini keyboard swatch preview */
		int mw = 34 * u, mh = h * 3 / 5;
		int mx = x + 8 * u, my = y + (h - mh) / 2;
		nv_rrect(mx, my, mw, mh, 6 * u, tp.bg);
		int kw = (mw - 4 * u) / 3;
		nv_rrect(mx + 2 * u, my + mh - 9 * u, kw - u, 6 * u, 3 * u, tp.key);
		nv_rrect(mx + 2 * u + kw, my + mh - 9 * u, kw - u, 6 * u, 3 * u, tp.key);
		nv_rrect(mx + 2 * u + 2 * kw, my + mh - 9 * u, kw - u, 6 * u, 3 * u, tp.special);
		nv_rrect(mx + 3 * u, my + 4 * u, mw - 6 * u, 4 * u, 2 * u, tp.special);

		int tx = mx + mw + 10 * u;
		int mw_avail = x + w - tx - 40 * u;
		kb_text_bold(tx, y + 4 * u, 2, p->text, kb_theme_name(i));
		nv_text(tx, y + 18 * u, key_fit_scale(descs[i], mw_avail, 2),
			p->desc, descs[i]);
		kb_circle_check(x + w - 20 * u, y + h / 2, 8 * u, p, sel);
	}
}

static void kb_oh_card_box(const struct kb_geo *g, int idx,
			   int *x, int *y, int *w, int *h)
{
	int u = ui_unit();
	int hy, hh, bsz;
	kb_hdr_geo(g, &hy, &hh, &bsz);
	int top = hy + hh + 6 * u;
	int bot = g->y + g->h - 5 * u;
	int gap = 6 * u;
	int rh = (bot - top - 2 * gap) / 3;
	*x = 12 * u;
	*w = W() - 24 * u;
	*y = top + idx * (rh + gap);
	*h = rh;
}

static void kb_panel_onehand_draw(const struct kb_geo *g,
				  const struct kb_palette *p)
{
	int u = ui_unit();
	kb_hdr_draw(g, p, "Bố cục một tay");
	static const char *tt[3] = { "Tắt (toàn màn hình)", "Tay trái", "Tay phải" };
	static const char *ss[3] = {
		"Bàn phím trải đều toàn chiều rộng màn hình như bình thường.",
		"Dồn các phím về mép trái, thuận tay ngón cái trái.",
		"Dồn các phím về mép phải, thuận tay ngón cái phải."
	};
	int cur = kb_cfg()->onehand;
	for (int i = 0; i < 3; i++) {
		int x, y, w, h;
		kb_oh_card_box(g, i, &x, &y, &w, &h);
		nv_rrect(x, y, w, h, 14 * u, p->card);
		if (i == cur)
			nv_rrect_outline(x, y, w, h, 14 * u, ui_unit(), p->accent);
		int tx = x + 12 * u;
		kb_text_bold(tx, y + 8 * u, 2, p->text, tt[i]);
		kb_wrap_lines(tx, y + 22 * u, w - 92 * u, 2, p->desc, 11 * u,
			      ss[i], 2, 0, 0);
		/* Mini layout diagram on right */
		int dw = 54 * u, dh = 26 * u;
		int dx = x + w - dw - 16 * u, dy = y + (h - dh) / 2;
		nv_rrect(dx, dy, dw, dh, 6 * u, p->bg);
		int bw = i == 0 ? dw - 6 * u : (dw - 6 * u) * 76 / 100;
		int bx = i == 2 ? dx + dw - 3 * u - bw : dx + 3 * u;
		for (int r = 0; r < 3; r++)
			nv_rrect(bx, dy + 4 * u + r * 7 * u, bw, 4 * u, 2 * u,
				 i == 0 ? p->accent : p->special);
	}
}

static void kb_upd_rows_geo(const struct kb_geo *g, int *yy, int *rowh)
{
	int u = ui_unit();
	int hy, hh, bsz;
	kb_hdr_geo(g, &hy, &hh, &bsz);
	*yy = hy + hh + 18 * u;
	*rowh = 32 * u;
}

static void kb_panel_updates_draw(const struct kb_geo *g,
				  const struct kb_palette *p)
{
	int u = ui_unit();
	kb_hdr_draw(g, p, "Cập nhật bàn phím");
	int y, rowh;
	kb_upd_rows_geo(g, &y, &rowh);
	int sec_y = y - 13 * u;
	kb_text_bold(14 * u, sec_y, 2, p->header, "Thao tác");
	nv_rrect(12 * u, y, W() - 24 * u, 2 * rowh, 13 * u, p->card);
	const char *def_sub[2] = {
		"Bàn phím thuộc gói hệ thống org.novalinux.keyboard",
		"Khôi phục chủ đề Mint pastel và giao diện mặc định"
	};
	const char *at[2] = { "Trạng thái phiên bản", "Đặt lại cài đặt mặc định" };
	for (int i = 0; i < 2; i++) {
		int ry = y + i * rowh;
		const char *sub = (kb_upd_status_row == i && kb_status[0]) ?
			kb_status : def_sub[i];
		int ir = 7 * u;
		int icx = 24 * u + ir, icy = ry + rowh / 2;
		nv_rrect(icx - ir, icy - ir, ir * 2, ir * 2, ir, p->bg);
		nv_icon(icx, icy, ir, p->accent, i == 0 ? CP_VERIFIED : CP_REFRESH);
		int tx = 24 * u + 2 * ir + 7 * u;
		int tw = W() - 34 * u - tx;
		kb_text_bold(tx, ry + 4 * u, 2, p->text, at[i]);
		nv_text(tx, ry + 17 * u, key_fit_scale(sub, tw, 2), p->desc, sub);
		nv_icon(W() - 22 * u, ry + rowh / 2, 10 * u, p->desc, CP_CHEVRON_R);
	}
	y += 2 * rowh + 7 * u;
	kb_text_bold(14 * u, y, 2, p->header, "Có gì mới");
	y += 14 * u;
	int cb = g->y + g->h - 5 * u;
	int bh = cb - y;
	if (bh > 30 * u) {
		nv_rrect(12 * u, y, W() - 24 * u, bh, 13 * u, p->card);
		int bx = 22 * u;
		int vs = key_fit_scale(NOVA_KB_COMPONENT_VERSION, 40 * u, 2);
		int vpw = nv_textw(vs, NOVA_KB_COMPONENT_VERSION) + 12 * u;
		nv_rrect(bx, y + 5 * u, vpw, 12 * u, 6 * u, p->special);
		key_label(bx, y + 5 * u, vpw, 12 * u, vs, p->text, NOVA_KB_COMPONENT_VERSION);
		kb_text_bold(bx + vpw + 6 * u, y + 5 * u, 2, p->text, "Nova Keyboard");
		static const char *bl[3] = {
			"Phím viên thuốc Material You Expressive & bảng màu pastel",
			"Menu bàn phím, chủ đề màu và chế độ một tay tuỳ chỉnh",
			"Giữ nguyên Telex Việt, lịch sử bộ nhớ tạm và mic giọng nói"
		};
		int by = y + 20 * u;
		for (int i = 0; i < 3; i++) {
			if (by + 10 * u > cb) break;
			int rr = 2 * u;
			nv_rrect(bx + rr, by + 7 * u - rr, rr * 2, rr * 2, rr, p->accent);
			int ny = kb_wrap_lines(bx + 7 * u, by, W() - bx - 34 * u, 2, p->desc,
					      11 * u, bl[i], 2, 0, 0);
			by = ny + 6 * u;
		}
	}
}

/* Draw an open panel over the keyboard area. Called at the end of kb_draw(). */
void kb_panel_draw(const struct kb_geo *g)
{
	int p_id = kb_panel;
	if (!p_id) return;
	int u = ui_unit();
	struct kb_palette p;
	kb_theme_palette(kb_theme_current(), &p);
	if (p_id != KB_PANEL_MENU) {
		int top = g->row_y0 - 4 * u;
		nv_fill(0, top, W(), g->y + g->h - top, p.bg);
	}
	switch (p_id) {
	case KB_PANEL_MENU: kb_panel_menu_draw(g, &p); break;
	case KB_PANEL_WRITE: kb_panel_write_draw(g, &p); break;
	case KB_PANEL_SYMBOLS: kb_panel_symbols_draw(g, &p); break;
	case KB_PANEL_THEME: kb_panel_theme_draw(g, &p); break;
	case KB_PANEL_ONEHAND: kb_panel_onehand_draw(g, &p); break;
	case KB_PANEL_SETTINGS: kb_panel_settings_draw(g, &p); break;
	case KB_PANEL_UPDATES: kb_panel_updates_draw(g, &p); break;
	}
}

int kb_tool_hit(const struct kb_geo *g, int x, int y)
{
	if (!g->tool_h || y < g->tool_y || y >= g->tool_y + g->tool_h)
		return -1;
	int u = ui_unit();
	int cx[5], cy, vis, br;
	kb_tool_layout(g, cx, &cy, &vis, &br);
	for (int i = 0; i < 5; i++) {
		if (!(vis & (1 << i)))
			continue;
		if (abs(x - cx[i]) <= 22 * u && abs(y - cy) <= g->tool_h / 2)
			return kb_tool_ids[i];
	}
	return -1;
}

/* Returns 1 if the tap was consumed by an open panel or panel toolbar icon. */
int kb_panel_tap(const struct kb_geo *g, int x, int y)
{
	if (y < g->y || y >= g->y + g->h)
		return 0;

	/* Toolbar taps work both when a panel is open and when typing keys. */
	int tool = kb_tool_hit(g, x, y);
	if (tool >= 0) {
		if (tool == 5 || tool == 6) {
			/* Preserve native clipboard and microphone handlers. */
			if (kb_panel) kb_panel_set(KB_PANEL_NONE);
			return 0;
		}
		if (tool == 0) {
			if (kb_panel != KB_PANEL_NONE) kb_panel_set(KB_PANEL_NONE);
			else kb_open_sub(KB_PANEL_MENU, 0);
			return 1;
		}
		if (tool == 1) {
			if (kb_panel == KB_PANEL_WRITE) kb_panel_set(KB_PANEL_NONE);
			else kb_open_sub(KB_PANEL_WRITE, 0);
			return 1;
		}
		if (tool == 3) {
			if (kb_panel == KB_PANEL_SYMBOLS) kb_panel_set(KB_PANEL_NONE);
			else kb_open_sub(KB_PANEL_SYMBOLS, 0);
			return 1;
		}
	}
	if (!kb_panel)
		return 0;
	int u = ui_unit();
	if (y < g->row_y0 - 4 * u)
		return 1;

	/* Non-menu panels: header buttons (below toolbar band). */
	if (kb_panel != KB_PANEL_MENU) {
		int hy, hh, bsz, bx, by, bw, bh;
		int u0 = ui_unit();
		kb_hdr_geo(g, &hy, &hh, &bsz);
		kb_hdr_btn(0, hy, hh, bsz, W(), &bx, &by, &bw, &bh);
		if (x >= bx - 6 * u0 && x <= bx + bw + 6 * u0 &&
		    y >= by - 4 * u0 && y <= by + bh + 4 * u0) {
			if (kb_panel_parent) kb_open_sub(kb_panel_parent, 0);
			else kb_panel_set(KB_PANEL_NONE);
			return 1;
		}
		kb_hdr_btn(1, hy, hh, bsz, W(), &bx, &by, &bw, &bh);
		if (x >= bx - 6 * u0 && x <= bx + bw + 6 * u0 &&
		    y >= by - 4 * u0 && y <= by + bh + 4 * u0) {
			kb_panel_set(KB_PANEL_NONE);
			return 1;
		}
		if (y < hy + hh + 4 * u0)
			return 1;
	}

	switch (kb_panel) {
	case KB_PANEL_MENU: {
		if (y < g->row_y0 - 4 * u) return 1;
		for (int i = 0; i < 6; i++) {
			int cx, cy, cw, ch;
			kb_menu_card_box(g, i, &cx, &cy, &cw, &ch);
			if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
				static const int dest[6] = {
					KB_PANEL_SETTINGS, KB_PANEL_WRITE, KB_PANEL_SYMBOLS,
					KB_PANEL_THEME, KB_PANEL_ONEHAND, KB_PANEL_UPDATES
				};
				kb_open_sub(dest[i], KB_PANEL_MENU);
				return 1;
			}
		}
		int fx, fy, fw, fh;
		kb_menu_fab_box(g, &fx, &fy, &fw, &fh);
		if (x >= fx && x < fx + fw && y >= fy && y < fy + fh) {
			kb_open_sub(KB_PANEL_SYMBOLS, KB_PANEL_MENU);
			return 1;
		}
		return 1;
	}
	case KB_PANEL_SETTINGS: {
		int ty, th, tw;
		kb_tabs_geo(g, &ty, &th, &tw);
		if (y >= ty && y < ty + th) {
			if (x >= 12 * u && x < 12 * u + tw) { kb_subpage = 0; return 1; }
			if (x >= 12 * u + tw + 6 * u) { kb_subpage = 1; return 1; }
		}
		int cy, ch, rh;
		kb_set_rows_geo(g, &cy, &ch, &rh);
		if (y < cy || y >= cy + 4 * rh)
			return 1;
		int idx = (y - cy) / rh;
		if (!kb_subpage) {
			if (idx == 0) {
				kb_pref_set("kb_ai_tools", kb_cfg()->ai_tools ? 0 : 1);
				kb_cfg_invalidate();
			} else if (idx == 1) {
				kb_pref_set("kb_voice_key", kb_cfg()->voice_key ? 0 : 1);
				kb_cfg_invalidate();
			} else if (idx == 2) {
				kb_pref_set("kb_vi", kb_pref_get("kb_vi", 0) ? 0 : 1);
			} else if (idx == 3) {
				kb_pref_set("kb_hints", kb_cfg()->hints ? 0 : 1);
				kb_cfg_invalidate();
			}
		} else {
			if (idx == 0) {
				kb_pref_set("kb_expressive", kb_expressive_enabled() ? 0 : 1);
				kb_cfg_invalidate();
			} else if (idx == 1) {
				kb_open_sub(KB_PANEL_THEME, KB_PANEL_SETTINGS);
			} else if (idx == 2) {
				kb_pref_set("kb_onehand", (kb_cfg()->onehand + 1) % 3);
				kb_cfg_invalidate();
			} else if (idx == 3) {
				kb_prefs_reset_defaults();
			}
		}
		return 1;
	}
	case KB_PANEL_WRITE: {
		for (int i = 0; i < 6; i++) {
			int cx, cy, cw, ch;
			kb_snip_box(g, i, &cx, &cy, &cw, &ch);
			if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
				kb_ins_queue(kb_snips[i]);
				kb_panel_set(KB_PANEL_NONE);
				return 1;
			}
		}
		return 1;
	}
	case KB_PANEL_SYMBOLS: {
		int ty, th, tw;
		kb_tabs_geo(g, &ty, &th, &tw);
		if (y >= ty && y < ty + th) {
			if (x >= 12 * u && x < 12 * u + tw) { kb_subpage = 0; return 1; }
			if (x >= 12 * u + tw + 6 * u) { kb_subpage = 1; return 1; }
		}
		if (!kb_subpage) {
			for (int i = 0; i < 12; i++) {
				int cx, cy, cw, ch;
				kb_sym_cell_box(g, i, 4, 3, &cx, &cy, &cw, &ch);
				if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
					kb_ins_queue(kb_syms[i]);
					return 1;
				}
			}
		} else {
			for (int i = 0; i < 6; i++) {
				int cx, cy, cw, ch;
				kb_sym_cell_box(g, i, 3, 2, &cx, &cy, &cw, &ch);
				if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
					kb_ins_queue(kb_faces[i].txt);
					return 1;
				}
			}
		}
		return 1;
	}
	case KB_PANEL_THEME: {
		for (int i = 0; i < 5; i++) {
			int cx, cy, cw, ch;
			kb_theme_row_box(g, i, &cx, &cy, &cw, &ch);
			if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
				kb_pref_set("kb_theme", i);
				kb_cfg_invalidate();
				return 1;
			}
		}
		return 1;
	}
	case KB_PANEL_ONEHAND: {
		for (int i = 0; i < 3; i++) {
			int cx, cy, cw, ch;
			kb_oh_card_box(g, i, &cx, &cy, &cw, &ch);
			if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
				kb_pref_set("kb_onehand", i);
				kb_cfg_invalidate();
				kb_panel_set(KB_PANEL_NONE);
				return 1;
			}
		}
		return 1;
	}
	case KB_PANEL_UPDATES: {
		int yy, rowh;
		kb_upd_rows_geo(g, &yy, &rowh);
		if (y >= yy && y < yy + rowh) {
			kb_upd_status_row = 0;
			snprintf(kb_status, sizeof(kb_status), "%s",
				 NOVA_KB_COMPONENT_VERSION " — bản tích hợp sẵn trong ROM");
			return 1;
		}
		if (y >= yy + rowh && y < yy + 2 * rowh) {
			kb_prefs_reset_defaults();
			kb_upd_status_row = 1;
			snprintf(kb_status, sizeof(kb_status), "%s",
				 "Đã đặt lại cài đặt bàn phím mặc định");
			return 1;
		}
		return 1;
	}
	}
	return 1;
}

const struct kb_key *kb_hit(const struct kb_geo *g, int page, int x, int y)
{
	const struct kb_row *rows = kb_rows(page);
	const struct kb_key *best = NULL;
	long best_d = 0;
	for (int r = 0; r < 4; r++)
		for (int i = 0; i < rows[r].n; i++) {
			int kx, ky, kw, kh;
			kb_key_box(g, page, r, i, &kx, &ky, &kw, &kh);
			if (x >= kx && x < kx + kw && y >= ky && y < ky + kh)
				return &rows[r].keys[i];
			/* Gap-tolerant fallback below: remember the nearest box so a
			 * tap landing in the margin between two keys still types. */
			int dx = x < kx ? kx - x :
				 (x >= kx + kw ? x - (kx + kw - 1) : 0);
			int dy = y < ky ? ky - y :
				 (y >= ky + kh ? y - (ky + kh - 1) : 0);
			long d = (long)dx * dx + (long)dy * dy;
			if (!best || d < best_d) {
				best = &rows[r].keys[i];
				best_d = d;
			}
		}
	/* Snap only inside the gap/padding band: a tap in the 4dp gutter
	 * between keys (or a few px outside one) goes to the closest key. */
	long snap = g->gap > g->row_gap ? g->gap : g->row_gap;
	if (snap < 1)
		snap = 1;
	if (best && best_d <= snap * snap)
		return best;
	return NULL;
}

int kb_key_index(int page, const struct kb_key *k, int *row, int *idx)
{
	const struct kb_row *rows = kb_rows(page);
	if (!k)
		return 0;
	for (int r = 0; r < 4; r++)
		for (int i = 0; i < rows[r].n; i++)
			if (&rows[r].keys[i] == k) {
				if (row)
					*row = r;
				if (idx)
					*idx = i;
				return 1;
			}
	return 0;
}

/* ---------- keyboard painting ---------- */

void kb_draw(const struct kb_geo *g, int page, int shift, int vi,
	     kb_icon_fn icon)
{
	const struct kb_row *rows = kb_rows(page);
	struct kb_palette p;
	kb_theme_palette(kb_theme_current(), &p);
	int u = ui_unit();
	int exp = kb_expressive_enabled();
	int hints = kb_hints_enabled();

	/* Full-height sheet (shell parity): run the panel background all the
	 * way to the bottom of the screen. Apps clear the strip below the
	 * keyboard with their own background (nova-ai draw_kb_panel), which
	 * used to leave a dark gap under the bottom key row; the shell's
	 * vq_kb_sheet_geo paints to SH() instead. */
	int sheet_h = g->h;
	if (g->y + g->h < H())
		sheet_h = H() - g->y;
	kb_top_sheet(g->y, sheet_h, exp ? 7 * u : 0, p.bg);
	if (g->tool_h)
		kb_draw_toolbar(g, icon);

	for (int r = 0; r < 4; r++)
		for (int i = 0; i < rows[r].n; i++) {
			const struct kb_key *k = &rows[r].keys[i];
			int x, y, w, h;
			kb_key_box(g, page, r, i, &x, &y, &w, &h);
			uint32_t bg = p.key, fg = p.text;
			if (k->code == K_PAGE || k->code == K_SHIFT ||
			    k->code == K_BACK ||
			    (k->code == K_CHAR && r == 3 && k->label[0] == '.'))
				bg = p.special;
			if ((k->code == K_SHIFT && shift) ||
			    (k->code == K_PAGE && page) ||
			    (k->code == K_LANG && vi))
				bg = p.active;
			if (k->code == K_LANG && !vi)
				bg = p.key;

			int rad = exp ? h * 44 / 100 : 6 * u;
			nv_rrect(x, y + (exp ? u : 0), w, h, rad,
				 nv_mix(p.bg, p.text, 12));
			nv_rrect(x, y, w, h, rad, bg);

			if (k->code == K_CHAR) {
				char lb[2] = { k->label[0], 0 };
				if (lb[0] >= 'a' && lb[0] <= 'z' && shift)
					lb[0] -= 32;
				if (k->label[0] == '.' && k->label[1] == 0) {
					key_period_dot(x, y, w, h, fg);
				} else if (k->label[0] == ',' && k->label[1] == 0) {
					int ls = h / 30;
					if (ls < 2) ls = 2;
					if (ls > 5) ls = 5;
					key_label(x, y - h * 7 / 100, w, h, ls, fg, lb);
				} else if (k->shift && hints) {
					int ss = u >= 3 ? 2 : 1;
					nv_text(x + (w - nv_textw(ss, k->shift)) / 2,
						y + h * 4 / 100, ss, p.sub, k->shift);
					int ls = h / 37;
					if (ls < 2) ls = 2;
					if (ls > 5) ls = 5;
					key_label(x, y + h * 18 / 100, w, h * 78 / 100,
						  ls, fg, lb);
				} else {
					int ls = h / 30;
					if (ls < 2) ls = 2;
					if (ls > 5) ls = 5;
					key_label(x, y, w, h, ls, fg, lb);
				}
			} else if (k->code == K_PAGE) {
				key_label(x, y, w, h,
					  key_fit_scale(k->label, w, h / 28),
					  fg, k->label);
			} else if (k->code == K_LANG) {
				const char *lang = vi ? "VI" : "EN";
				key_label(x, y, w, h,
					  key_fit_scale(lang, w, 3), fg, lang);
			} else if (k->code == K_SPACE) {
				const char *lbl = vi ? "Tiếng Việt" : "English";
				key_label(x, y, w, h,
					  key_fit_scale(lbl, w, 3), p.sub, lbl);
			} else if (k->code == K_SHIFT) {
				nv_icon(x + w / 2, y + h / 2, h * 42 / 100, fg, CP_ARROW_UP);
			} else if (k->code == K_BACK) {
				nv_icon(x + w / 2, y + h / 2, h * 44 / 100, fg, CP_BACKSPACE);
			} else if (k->code == K_ENTER) {
				nv_icon(x + w / 2, y + h / 2, h * 44 / 100, fg, CP_SEARCH);
			} else if (k->code == K_EMOJI) {
				nv_icon(x + w / 2, y + h / 2, h * 44 / 100, fg, CP_EMOTICONS);
			} else if (k->code == K_GLOBE) {
				nv_icon(x + w / 2, y + h / 2, h * 44 / 100, fg, 0xE894);
			}
		}

	if (kb_panel_open())
		kb_panel_draw(g);
}

/* ---------- shared clipboard history panel (keyboard toolbar) ---------- */

int kb_clip_total(void) { return nv_clip_count(); }

int kb_clip_index(int visible) { return visible; }

int kb_clip_rows(const struct kb_geo *g)
{
	int u = ui_unit();
	int top = g->y + 88 * u;   /* header 44u + edit-action row 44u */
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

/* Firefox-style edit action row between the header and the history list:
 * [Chọn tất cả] [Sao chép] [Cắt] [Dán] in [g->y+44u, g->y+88u). */
static const char *const kb_clip_actions[] = {
	"Chọn tất cả", "Sao chép", "Cắt", "Dán",
};
static const int kb_clip_action_codes[] = {
	KB_CLIP_SELALL, KB_CLIP_COPY, KB_CLIP_CUT, KB_CLIP_PASTE,
};
#define KB_CLIP_ACTION_N 4

static int kb_clip_action_box(const struct kb_geo *g, int i, int *x, int *y,
			      int *w, int *h)
{
	int u = ui_unit();
	*x = g->kbm + i * (W() - 2 * g->kbm) / KB_CLIP_ACTION_N;
	*y = g->y + 44 * u;
	*w = (W() - 2 * g->kbm) / KB_CLIP_ACTION_N - 4 * u;
	*h = 40 * u;
	return kb_clip_action_codes[i];
}

void kb_clip_draw(const struct kb_geo *g, int offset)
{
	struct kb_palette p;
	kb_theme_palette(kb_theme_current(), &p);
	int u = ui_unit();
	int total = kb_clip_total();
	int row_h = 48 * u;
	int top = g->y + 88 * u;
	int rows = kb_clip_rows(g);
	nv_fill(0, g->y, W(), g->h, p.bg);
	nv_text(g->kbm, g->y + 8 * u, 3, p.text, "Clipboard");
	nv_text(g->kbm, g->y + 26 * u, 1, p.desc,
		total ? "Chạm để dán" : "Chưa sao chép gì");
	for (int i = 0; i < KB_CLIP_ACTION_N; i++) {
		int bx, by, bw, bh;
		kb_clip_action_box(g, i, &bx, &by, &bw, &bh);
		nv_rrect(bx, by, bw, bh, 12 * u, p.special);
		key_label(bx, by, bw, bh,
			  key_fit_scale(kb_clip_actions[i], bw, 2),
			  p.text, kb_clip_actions[i]);
	}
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
		nv_rrect(g->kbm, y, W() - 2 * g->kbm, row_h - 4 * u, 12 * u,
			 p.card);
		int maxw = W() - 2 * g->kbm - 24 * u;
		if (nv_textw(2, label) > maxw) {
			int cut = maxw / (16 * u);
			if (cut > 3 && cut < (int)sizeof(label))
				label[cut] = 0;
		}
		nv_text(g->kbm + 10 * u, y + 8 * u, 2, p.text, label);
		int kind = nv_clip_kind(idx);
		const char *badge = kind == NV_CLIP_URI ? "LINK" :
				    kind == NV_CLIP_FILE ? "FILE" :
				    kind == NV_CLIP_IMAGE ? "IMAGE" : "TEXT";
		nv_text(g->kbm + 10 * u, y + 26 * u, 1, p.desc, badge);
	}
	nv_text_right(W() - g->kbm, g->y + 8 * u, 2, p.accent, "x");
	nv_text_right(W() - g->kbm - 28 * u, g->y + 8 * u, 2, p.accent,
		      offset + rows < total ? ">" : " ");
	nv_text_right(W() - g->kbm - 56 * u, g->y + 8 * u, 2, p.accent,
		      offset > 0 ? "<" : " ");
}

int kb_clip_tap(const struct kb_geo *g, int offset, int x, int y)
{
	int u = ui_unit();
	int total = kb_clip_total();
	int row_h = 48 * u;
	int top = g->y + 88 * u;
	int rows = kb_clip_rows(g);
	if (offset > total - rows)
		offset = total > rows ? total - rows : 0;
	if (offset < 0)
		offset = 0;
	if (y < g->y + 44 * u) {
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
	if (y < g->y + 88 * u) {
		/* edit action row */
		for (int i = 0; i < KB_CLIP_ACTION_N; i++) {
			int bx, by, bw, bh;
			kb_clip_action_box(g, i, &bx, &by, &bw, &bh);
			if (x >= bx && x < bx + bw && y >= by && y < by + bh)
				return kb_clip_action_codes[i];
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

/* ---------- Firefox-style edit actions on a plain text field ----------
 * One shared implementation so Select All / Copy / Cut / Paste behave the
 * same in every app: the shared OS clipboard is the single source of truth
 * (see nova-clipboard.h for the storage contract). */

int kb_edit_apply(int code, char *buf, int *len, int cap, int *caret,
		  int *sel_all)
{
	if (!buf || !len || !caret || !sel_all || cap <= 1 || *len < 0 ||
	    *len >= cap || buf[*len] != 0)
		return -1;

	if (code == KB_CLIP_SELALL) {
		*sel_all = *len > 0;
		return *sel_all ? 0 : -1;
	}
	if (code == KB_CLIP_COPY) {
		if (*len == 0)
			return -1;
		if (nv_clip_add_text(buf) != 0)
			return -1;
		*sel_all = 0;
		return 0;
	}
	if (code == KB_CLIP_CUT) {
		if (*len == 0)
			return -1;
		if (nv_clip_add_text(buf) != 0)
			return -1;
		buf[0] = 0;
		*len = 0;
		*caret = 0;
		*sel_all = 0;
		return 0;
	}
	if (code == KB_CLIP_PASTE) {
		char *tmp = malloc(cap);
		if (!tmp)
			return -1;
		int got = nv_clip_latest_text(tmp, cap);
		if (got <= 0) {
			free(tmp);
			return -1;
		}
		int a = *sel_all ? 0 : *caret;
		int b = *sel_all ? *len : *caret;
		int ins_len = (int)strlen(tmp);
		if (nv_clip_sel_replace(buf, len, cap, a, b, tmp) != 0) {
			free(tmp);
			return -1;
		}
		free(tmp);
		*caret = a + ins_len;
		if (*caret > *len)
			*caret = *len;
		*sel_all = 0;
		return 0;
	}
	return -1;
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
