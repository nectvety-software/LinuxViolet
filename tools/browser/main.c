/* nova-browser - web browser app for NovaLinux.
 *
 * Engine: the portable WML/HTML parser from Qeafbrowser v1.7 (wml.c).
 * Platform layer: nova-ui (DRM framebuffer + evdev touch), pages fetched
 * with busybox wget (HTTP and HTTPS with the system CA store).
 *
 * UI follows the reference start page: search pill, chips, greeting,
 * AI-style input, shortcut grid, assistant card, recent tabs, suggestion
 * card and a five-slot bottom navigation bar.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>

#include "nova-ui.h"
#include "browser.h"

/* extra palette (the kit only ships the core colours) */
#define NV_MAGENTA 0xe040fb
#define NV_PURPLE  0x7c4dff
#define NV_CYAN    0x00e5ff
#define NV_GREEN   0x00e676

/* ---------------- platform helpers ---------------- */

static int ui_u = 3;    /* px per dp */
static int margin;
static int sbh;         /* OS status bar height */

static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static void disc(int cx, int cy, int r, uint32_t col)
{
	int x = r, y = 0, err = 1 - r;
	while (x >= y) {
		nv_fill(cx - x, cy + y, 2 * x + 1, 1, col);
		nv_fill(cx - x, cy - y, 2 * x + 1, 1, col);
		nv_fill(cx - y, cy + x, 2 * y + 1, 1, col);
		nv_fill(cx - y, cy - x, 2 * y + 1, 1, col);
		y++;
		if (err < 0) {
			err += 2 * y + 1;
		} else {
			x--;
			err += 2 * (y - x) + 1;
		}
	}
}

static void rrect(int x, int y, int w, int h, int r, uint32_t col)
{
	if (r * 2 > w) r = w / 2;
	if (r * 2 > h) r = h / 2;
	if (r < 1) {
		nv_fill(x, y, w, h, col);
		return;
	}
	nv_fill(x + r, y, w - 2 * r, h, col);
	nv_fill(x, y + r, r, h - 2 * r, col);
	nv_fill(x + w - r, y + r, r, h - 2 * r, col);
	disc(x + r, y + r, r, col);
	disc(x + w - r - 1, y + r, r, col);
	disc(x + r, y + h - r - 1, r, col);
	disc(x + w - r - 1, y + h - r - 1, r, col);
}

static void trunc(char *dst, size_t dlen, const char *src, int maxpx, int s)
{
	int maxc = maxpx / (8 * s);
	if (maxc < 1) maxc = 1;
	snprintf(dst, dlen, "%.*s", maxc, src);
}

static uint32_t lerp(uint32_t a, uint32_t b, int t, int n)
{
	if (n <= 0) n = 1;
	int ar = (a >> 16) & 0xff, ag = (a >> 8) & 0xff, ab = a & 0xff;
	int br = (b >> 16) & 0xff, bg = (b >> 8) & 0xff, bb = b & 0xff;
	return (uint32_t)(((ar + (br - ar) * t / n) & 0xff) << 16 |
			  ((ag + (bg - ag) * t / n) & 0xff) << 8 |
			  ((ab + (bb - ab) * t / n) & 0xff));
}

static void txtc(int x, int y, int w, int h, int s, uint32_t col, const char *t)
{
	nv_text(x + (w - nv_textw(s, t)) / 2, y + (h - 16 * s) / 2, s, col, t);
}

/* OS status bar: clock on the left, battery on the right (always shown,
 * like Android - only a "hide status bar" mode would drop it) */
static void draw_status_bar(void)
{
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	char clk[16];
	snprintf(clk, sizeof(clk), "%02d:%02d", tm.tm_hour, tm.tm_min);
	nv_text(margin, (sbh - 48) / 2, 3, NV_TEXT, clk);

	int cap = nv_read_int("/sys/class/power_supply/battery/capacity", -1);
	char b[16];
	if (cap >= 0)
		snprintf(b, sizeof(b), "%d%%", cap);
	else
		snprintf(b, sizeof(b), "--");
	int bx = W() - margin - nv_textw(2, b) - dp(26);
	int by = sbh / 2 - dp(7);
	nv_frame(bx, by, dp(18), dp(14), 2, NV_TEXT);
	nv_fill(bx + dp(18), by + dp(4), 2, dp(6), NV_TEXT);
	if (cap > 0)
		nv_fill(bx + 3, by + 3, (dp(18) - 6) * cap / 100, dp(14) - 6,
			cap <= 15 ? NV_DANGER : NV_GREEN);
	nv_text_right(W() - margin, (sbh - 32) / 2, 2, NV_DIM, b);
}

/* gesture pill at the bottom edge */
static void draw_home_indicator(void)
{
	int w = dp(108), h = dp(4);
	int x = (W() - w) / 2, y = H() - dp(12) - h / 2;
	disc(x + h / 2, y + h / 2, h / 2, NV_DIM);
	disc(x + w - h / 2 - 1, y + h / 2, h / 2, NV_DIM);
	nv_fill(x + h / 2, y, w - h, h, NV_DIM);
}

/* ---------------- document ---------------- */

static struct Doc doc;
static char doc_buf[96 * 1024];   /* parser pool: text of the parsed page */
static char cur_url[192] = "about:home";
static char page_title_txt[64];
static char url_edit[128];
static int url_len;
static int editing;          /* keyboard visible */
static int kb_page;          /* 0 letters, 1 numbers */
static int page_off;         /* first visible line */
static char hist[16][192];
static int nhist;
static int running = 1;

/* views: rich start page, rendered page, simple list */
enum { V_HOME, V_PAGE, V_LIST };
static int view = V_HOME;
static int list_kind;        /* 0 bookmarks, 1 tabs */
static int menu_open;

struct bmark {
	char name[32];
	char url[192];
	uint32_t col;
};

static struct bmark bmarks[12];
static int nbmarks;

static const uint32_t bmark_cols[] = {
	0xff0033, 0x1877f2, 0xe6002d, 0xee4d2d, 0x101418, 0x4285f4, 0x00c4cc,
	0x7c4dff, 0x00e676, 0xff9100, 0xe040fb, 0x40c4ff,
};

static void bmarks_save(void)
{
	FILE *f = fopen("/opt/state/nova-bookmarks", "w");
	if (!f)
		return;
	for (int i = 0; i < nbmarks; i++)
		fprintf(f, "%s|%s\n", bmarks[i].name, bmarks[i].url);
	fclose(f);
}

static void bmark_add(const char *name, const char *url)
{
	for (int i = 0; i < nbmarks; i++)
		if (!strcmp(bmarks[i].url, url))
			return;
	if (nbmarks >= 12)
		return;
	snprintf(bmarks[nbmarks].name, sizeof(bmarks[nbmarks].name), "%s", name);
	snprintf(bmarks[nbmarks].url, sizeof(bmarks[nbmarks].url), "%s", url);
	bmarks[nbmarks].col = bmark_cols[nbmarks % 12];
	nbmarks++;
	bmarks_save();
}

static void bmarks_load(void)
{
	nbmarks = 0;
	FILE *f = fopen("/opt/state/nova-bookmarks", "r");
	if (f) {
		char line[256];
		while (fgets(line, sizeof(line), f) && nbmarks < 12) {
			char *nl = strchr(line, '\n');
			if (nl) *nl = 0;
			char *bar = strchr(line, '|');
			if (!bar) continue;
			*bar++ = 0;
			snprintf(bmarks[nbmarks].name, sizeof(bmarks[nbmarks].name), "%s", line);
			snprintf(bmarks[nbmarks].url, sizeof(bmarks[nbmarks].url), "%s", bar);
			bmarks[nbmarks].col = bmark_cols[nbmarks % 12];
			nbmarks++;
		}
		fclose(f);
	}
	if (nbmarks == 0) {
		static const char *def[][2] = {
			{ "YouTube", "https://youtube.com/" },
			{ "Facebook", "https://facebook.com/" },
			{ "VnExpress", "https://vnexpress.net/" },
			{ "Shopee", "https://shopee.vn/" },
			{ "Wikipedia", "https://wikipedia.org/" },
			{ "Google", "https://www.google.com/" },
			{ "Canva", "https://canva.com/" },
		};
		for (size_t i = 0; i < sizeof(def) / sizeof(def[0]); i++)
			bmark_add(def[i][0], def[i][1]);
	}
}

/* per-style text scale used by both layout (wml.c) and drawing */
static int style_scale(int st)
{
	switch (st) {
	case 2: return 3;      /* h1/h2 */
	case 3: return 2;      /* folder/dir */
	case 4: return 2;      /* h3-h6 */
	case 5: return 1;      /* small */
	case 6: return 2;      /* bold */
	case 7: return 1;      /* image */
	default: return 2;     /* body, field */
	}
}

int gfx_textWidth(const char *s, int style)
{
	return (int)strlen(s) * 8 * style_scale(style);
}

static uint32_t style_color(int st)
{
	switch (st) {
	case 2: return NV_TEXT;
	case 3: return NV_BLUE;
	case 5: return NV_DIM;
	case 7: return NV_DIM;
	default: return NV_TEXT;
	}
}

static int line_height(int st)
{
	return 16 * style_scale(st) + 6;
}

/* strip script/style/comment blocks before parsing: huge JS payloads
 * otherwise swallow the rest of the document */
static const char *find_ci(const char *h, const char *needle)
{
	int n = (int)strlen(needle);
	for (; *h; h++) {
		int i = 0;
		while (i < n && h[i] &&
		       tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i]))
			i++;
		if (i == n)
			return h;
	}
	return NULL;
}

static int sanitize_html(const char *in, char *out, int outlen)
{
	int o = 0;
	const char *p = in;
	while (*p && o < outlen - 2) {
		const char *close = NULL;
		int skip = 0;
		if (!strncasecmp(p, "<script", 7)) {
			close = "</script";
			skip = 7;
		} else if (!strncasecmp(p, "<style", 6)) {
			close = "</style";
			skip = 6;
		} else if (!strncmp(p, "<!--", 4)) {
			close = "-->";
			skip = 4;
		}
		if (close) {
			const char *e = find_ci(p + skip, close);
			if (!e)
				break;          /* unterminated: drop the rest */
			e += strlen(close);
			if (*close == '<')
				while (*e && *e != '>')
					e++;
			if (*e == '>')
				e++;
			p = e;
			out[o++] = ' ';     /* keep words apart */
			continue;
		}
		out[o++] = *p++;
	}
	out[o] = 0;
	return o;
}

/* the parser writes its text pool into Doc.buf (caller-owned) */
static void parse_page(const char *html, size_t n)
{
	doc.buf = doc_buf;
	doc.cap = sizeof(doc_buf);
	doc_parse(&doc, html, n);
}

/* ---------------- fetching ---------------- */

static void draw(void);

static void normalize_url(const char *in, char *out, int len)
{
	if (!strncmp(in, "http://", 7) || !strncmp(in, "https://", 8) ||
	    !strncmp(in, "about:", 6) || !strncmp(in, "mtt:", 4) ||
	    !strncmp(in, "file://", 7))
		snprintf(out, len, "%s", in);
	else
		snprintf(out, len, "https://%s", in);
}

static void load_url(const char *url_in)
{
	char url[192];
	normalize_url(url_in, url, sizeof(url));
	if (!strncmp(url, "about:", 6) || !strncmp(url, "mtt:", 4)) {
		view = V_HOME;
		return;
	}
	if (nhist < 16)
		snprintf(hist[nhist++], sizeof(hist[0]), "%s", cur_url);
	snprintf(cur_url, sizeof(cur_url), "%s", url);
	view = V_PAGE;
	page_off = 0;
	page_title_txt[0] = 0;
	draw();
	char cmd[700];
	snprintf(cmd, sizeof(cmd), "wget -q -T 20 -O /tmp/nova-browser.html '%s' 2>/dev/null", url);
	int rc = system(cmd);
	FILE *f = fopen("/tmp/nova-browser.html", "r");
	static char html[1048576];
	int n = f ? (int)fread(html, 1, sizeof(html) - 1, f) : 0;
	if (f)
		fclose(f);
	if (rc != 0 || n <= 0) {
		const char *msg =
			"<html><title>Error</title><body><h1>Cannot load page</h1>"
			"<p>Check Wi-Fi (Settings &gt; Wi-Fi) or the URL.</p>"
			"</body></html>";
		parse_page(msg, strlen(msg));
	} else {
		static char clean[1048576];
		int cn = sanitize_html(html, clean, sizeof(clean));
		parse_page(clean, (size_t)cn);
		if (doc.title[0])
			snprintf(page_title_txt, sizeof(page_title_txt), "%s", doc.title);
	}
}

/* ---------------- keyboard ---------------- */

static const char *kb_letters[3] = { "qwertyuiop", "asdfghjkl", "zxcvbnm" };
static const char *kb_digits[2] = { "1234567890", "-_/:.?&@+" };

struct kb_geo {
	int y, h, key_h, gap, kbm, half, row_y0;
};

static void kb_geo(struct kb_geo *g)
{
	g->kbm = dp(4);
	g->gap = dp(3);
	g->key_h = dp(36);
	g->half = (W() - 2 * g->kbm + g->gap) / 20;
	g->h = dp(6) + 4 * g->key_h + 3 * dp(4) + dp(8);
	g->y = H() - g->h;
	g->row_y0 = g->y + dp(6);
}

static void key_rect(const struct kb_geo *g, int row, int pos, int halves,
		     int *x, int *y, int *w, int *h)
{
	*x = g->kbm + pos * g->half;
	*w = halves * g->half - g->gap;
	*y = g->row_y0 + row * (g->key_h + dp(4));
	*h = g->key_h;
}

static void draw_kb_key(const struct kb_geo *g, int row, int pos, int halves,
			const char *lbl, int code)
{
	int x, y, w, h;
	key_rect(g, row, pos, halves, &x, &y, &w, &h);
	uint32_t bg = 0x252b3d, fg = NV_TEXT;
	if (code == 3) {          /* GO */
		bg = NV_BLUE;
		fg = 0x0b1030;
	} else if (code != 0) {    /* special */
		bg = 0x1b2131;
	}
	rrect(x, y, w, h, dp(5), bg);
	if (code == 1) {          /* space */
		nv_fill(x + w / 2 - dp(12), y + h / 2 - 1, dp(24), 2, NV_BORDER);
		return;
	}
	txtc(x, y, w, h, code == 0 ? 3 : 2, fg, lbl);
}

static void draw_keyboard(void)
{
	struct kb_geo g;
	kb_geo(&g);
	nv_fill(0, g.y, W(), g.h, 0x10152a);
	const char *row0 = kb_page ? kb_digits[0] : kb_letters[0];
	const char *row1 = kb_page ? kb_digits[1] : kb_letters[1];
	for (int i = 0; row0[i]; i++) {
		char k[2] = { row0[i], 0 };
		draw_kb_key(&g, 0, i * 2, 2, k, 0);
	}
	for (int i = 0; row1[i]; i++) {
		char k[2] = { row1[i], 0 };
		draw_kb_key(&g, 1, 1 + i * 2, 2, k, 0);
	}
	for (int i = 0; i < 7; i++) {
		char k[2] = { kb_letters[2][i], 0 };
		draw_kb_key(&g, 2, i * 2, 2, k, 0);
	}
	draw_kb_key(&g, 2, 14, 2, ".", 0);
	draw_kb_key(&g, 2, 16, 2, "/", 0);
	draw_kb_key(&g, 2, 18, 2, ":", 0);
	draw_kb_key(&g, 3, 0, 3, kb_page ? "ABC" : "123", 2);
	draw_kb_key(&g, 3, 3, 9, "", 1);
	draw_kb_key(&g, 3, 12, 3, "DEL", 2);
	draw_kb_key(&g, 3, 15, 5, "GO", 3);
}

static void text_add(char c)
{
	if (url_len < (int)sizeof(url_edit) - 1) {
		url_edit[url_len++] = c;
		url_edit[url_len] = 0;
	}
}

static void kb_tap(int x, int y)
{
	struct kb_geo g;
	kb_geo(&g);
	if (y < g.y)
		return;
	const char *row0 = kb_page ? kb_digits[0] : kb_letters[0];
	const char *row1 = kb_page ? kb_digits[1] : kb_letters[1];
	for (int row = 0; row < 3; row++) {
		const char *src = row == 0 ? row0 : row == 1 ? row1 : kb_letters[2];
		int indent = row == 1 ? 1 : 0;
		int n = row == 2 ? 7 : (int)strlen(src);
		for (int i = 0; i < n; i++) {
			int kx, ky, kw, kh;
			key_rect(&g, row, indent + i * 2, 2, &kx, &ky, &kw, &kh);
			if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) {
				text_add(src[i]);
				return;
			}
		}
	}
	int kx, ky, kw, kh;
	key_rect(&g, 2, 14, 2, &kx, &ky, &kw, &kh);
	if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) { text_add('.'); return; }
	key_rect(&g, 2, 16, 2, &kx, &ky, &kw, &kh);
	if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) { text_add('/'); return; }
	key_rect(&g, 2, 18, 2, &kx, &ky, &kw, &kh);
	if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) { text_add(':'); return; }
	key_rect(&g, 3, 0, 3, &kx, &ky, &kw, &kh);
	if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) { kb_page = !kb_page; return; }
	key_rect(&g, 3, 3, 9, &kx, &ky, &kw, &kh);
	if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) { text_add(' '); return; }
	key_rect(&g, 3, 12, 3, &kx, &ky, &kw, &kh);
	if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) {
		if (url_len > 0)
			url_edit[--url_len] = 0;
		return;
	}
	key_rect(&g, 3, 15, 5, &kx, &ky, &kw, &kh);
	if (x >= kx && x < kx + kw && y >= ky && y < ky + kh) {
		editing = 0;
		load_url(url_edit);
	}
}

/* ---------------- small vector icons ---------------- */

static void ic_search(int cx, int cy, int r, int t, uint32_t col, uint32_t bg)
{
	int ox = cx - r / 3, oy = cy - r / 3;
	disc(ox, oy, r, col);
	disc(ox, oy, r - t, bg);
	for (int i = 0; i < r; i++)
		nv_fill(ox + r + i * 2 / 3, oy + r + i * 2 / 3, t, t, col);
}

static void ic_mic(int cx, int cy, int s, uint32_t col)
{
	rrect(cx - s / 2, cy - s, s, 2 * s, s / 3, col);
	nv_fill(cx - s, cy, s / 3, s, col);
	nv_fill(cx + s - s / 3, cy, s / 3, s, col);
	nv_fill(cx - s, cy + s - s / 3, 2 * s, s / 3, col);
	nv_fill(cx - s / 6, cy + s + s / 2, s / 3, s / 2, col);
	nv_fill(cx - s / 2, cy + s + s, s, s / 3, col);
}

static void ic_scan(int cx, int cy, int s, int t, uint32_t col)
{
	int x0 = cx - s, y0 = cy - s, x1 = cx + s, y1 = cy + s;
	nv_fill(x0, y0, s, t, col);  nv_fill(x0, y0, t, s, col);
	nv_fill(x1 - s, y0, s, t, col);  nv_fill(x1 - t, y0, t, s, col);
	nv_fill(x0, y1 - t, s, t, col);  nv_fill(x0, y1 - s, t, s, col);
	nv_fill(x1 - s, y1 - t, s, t, col);  nv_fill(x1 - t, y1 - s, t, s, col);
}

static void ic_home(int cx, int cy, int s, uint32_t col, uint32_t bg)
{
	for (int j = 0; j <= s; j++)
		nv_fill(cx - j, cy - s + j, 2 * j + 1, 1, col);
	nv_fill(cx - s * 2 / 3, cy, s * 4 / 3, s, col);
	nv_fill(cx - s / 5, cy + s / 2, s * 2 / 5, s / 2, bg);
}

static void ic_bookmark(int cx, int cy, int s, uint32_t col, uint32_t bg)
{
	nv_fill(cx - s / 2, cy - s, s, 2 * s, col);
	for (int j = 0; j < s / 2; j++)
		nv_fill(cx - s / 2 + j, cy + s - j, s - 2 * j, 1, bg);
}

static void ic_plus(int cx, int cy, int s, uint32_t col)
{
	nv_fill(cx - s / 6, cy - s, s / 3, 2 * s, col);
	nv_fill(cx - s, cy - s / 6, 2 * s, s / 3, col);
}

static void ic_tabs(int cx, int cy, int s, uint32_t col, uint32_t bg)
{
	int t = 3;
	rrect(cx - s, cy - s, s + s / 2, s + s / 2, s / 5, col);
	rrect(cx - s + t, cy - s + t, s + s / 2 - 2 * t, s + s / 2 - 2 * t, s / 6, bg);
	rrect(cx - s / 2, cy - s / 2, s + s / 2, s + s / 2, s / 5, col);
	rrect(cx - s / 2 + t, cy - s / 2 + t, s + s / 2 - 2 * t, s + s / 2 - 2 * t, s / 6, bg);
}

static void ic_menu(int cx, int cy, int s, uint32_t col)
{
	for (int i = 0; i < 3; i++)
		nv_fill(cx - s, cy - s + i * s, 2 * s, s / 3 + 1, col);
}

/* ---------------- navigation bar ---------------- */

struct nav_geo {
	int y, h, item;
};

static void nav_geo(struct nav_geo *g)
{
	g->h = dp(56);
	g->y = H() - dp(24) - g->h;
	g->item = W() / 5;
}

static void draw_nav(void)
{
	struct nav_geo g;
	nav_geo(&g);
	nv_fill(0, g.y, W(), g.h, 0x0d1424);
	nv_fill(0, g.y, W(), 2, NV_BORDER);
	uint32_t bg = 0x0d1424;
	int cy = g.y + dp(16);
	static const char *labels[5] = { "Home", "Saved", "", "Tabs", "Menu" };
	for (int i = 0; i < 5; i++) {
		int cx = g.item / 2 + i * g.item;
		uint32_t col = (i == 0 && view == V_HOME) ? NV_BLUE :
			       (i == 1 && view == V_LIST && list_kind == 0) ? NV_BLUE :
			       (i == 3 && view == V_LIST && list_kind == 1) ? NV_BLUE : NV_DIM;
		if (i == 2) {
			disc(cx, cy - dp(2), dp(20), NV_BLUE);
			ic_plus(cx, cy - dp(2), dp(10), 0x0b1030);
		} else if (i == 0) {
			ic_home(cx, cy, dp(9), col, bg);
		} else if (i == 1) {
			ic_bookmark(cx, cy, dp(8), col, bg);
		} else if (i == 3) {
			ic_tabs(cx, cy, dp(7), col, bg);
			if (nhist > 0) {
				char b[8];
				snprintf(b, sizeof(b), "%d", nhist);
				disc(cx + dp(9), cy - dp(9), dp(7), NV_MAGENTA);
				nv_text(cx + dp(9) - nv_textw(1, b) / 2, cy - dp(9) - 8, 1,
					0x0b1030, b);
			}
		} else if (i == 4) {
			ic_menu(cx, cy, dp(8), col);
		}
		if (labels[i][0])
			txtc(cx - g.item / 2, cy + dp(12), g.item, dp(12), 1, col, labels[i]);
	}
}

/* ---------------- start page ---------------- */

struct home_geo {
	int search_y, search_h;
	int chips_y, chip_h;
	int greet_y;
	int pill_y, pill_h;
	int ai_y, ai_h;
	int grid_y, tile, gap;
	int card_y, card_h;
	int tabs_title_y, tabs_y, tabs_h, tab_w;
	int news_title_y, news_y, news_h;
};

static void home_geo(struct home_geo *g)
{
	int t = sbh;
	g->search_y = t + dp(8);
	g->search_h = dp(36);
	g->chips_y = t + dp(52);
	g->chip_h = dp(26);
	g->greet_y = t + dp(88);
	g->pill_y = t + dp(124);
	g->pill_h = dp(20);
	g->ai_y = t + dp(156);
	g->ai_h = dp(34);
	g->grid_y = t + dp(206);
	g->gap = dp(12);
	g->tile = (W() - 2 * margin - 3 * g->gap) / 4;
	g->card_y = t + dp(352);
	g->card_h = dp(76);
	g->tabs_title_y = t + dp(444);
	g->tabs_y = t + dp(468);
	g->tabs_h = dp(84);
	g->tab_w = dp(150);
	g->news_title_y = t + dp(568);
	g->news_y = t + dp(592);
	g->news_h = dp(84);
}

static void draw_shortcut(int x, int y, int t, const char *name, uint32_t col)
{
	int ic = t * 2 / 3;
	rrect(x + (t - ic) / 2, y, ic, ic, ic / 5, col);
	char l[2] = { name[0], 0 };
	if (l[0] >= 'a' && l[0] <= 'z') l[0] -= 32;
	txtc(x + (t - ic) / 2, y, ic, ic, 5, 0xffffff, l);
	char nm[24];
	trunc(nm, sizeof(nm), name, t, 2);
	txtc(x, y + ic + dp(4), t, dp(12), 2, NV_TEXT, nm);
}

static void draw_home_view(void)
{
	struct home_geo g;
	home_geo(&g);
	int w = W() - 2 * margin;

	/* search pill */
	int sh = g.search_h;
	rrect(margin, g.search_y, w, sh, sh / 2, NV_BORDER);
	rrect(margin + 2, g.search_y + 2, w - 4, sh - 4, sh / 2 - 2, NV_PANEL);
	rrect(margin + dp(8), g.search_y + (sh - dp(24)) / 2, dp(24), dp(24), dp(7),
	      NV_PURPLE);
	nv_text(margin + dp(8) + (dp(24) - 16) / 2, g.search_y + (sh - 32) / 2, 2,
		0xffffff, "N");
	nv_text(margin + dp(40), g.search_y + (sh - 48) / 2, 3, NV_DIM,
		"Search or type a web address...");
	ic_mic(W() - margin - dp(46), g.search_y + sh / 2 - dp(2), dp(5), NV_DIM);
	ic_scan(W() - margin - dp(22), g.search_y + sh / 2, dp(6), 2, NV_DIM);

	/* chips */
	static const char *chips[4] = { "Explore", "News", "Saved", "Tabs" };
	int cw = (w - 3 * dp(8)) / 4;
	for (int i = 0; i < 4; i++) {
		int cx = margin + i * (cw + dp(8));
		rrect(cx, g.chips_y, cw, g.chip_h, g.chip_h / 2, i == 0 ? NV_PANEL2 : NV_PANEL);
		nv_frame(cx, g.chips_y, cw, g.chip_h, 2, i == 0 ? NV_BLUE : NV_BORDER);
		char l[16];
		trunc(l, sizeof(l), chips[i], cw - dp(6), 2);
		txtc(cx, g.chips_y, cw, g.chip_h, 2, i == 0 ? NV_BLUE : NV_DIM, l);
	}

	/* greeting + location/date pill */
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	const char *hello = tm.tm_hour < 12 ? "Good morning" :
			    tm.tm_hour < 18 ? "Good afternoon" : "Good evening";
	nv_text(margin, g.greet_y, 5, NV_TEXT, hello);
	static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
				    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	char pl[64];
	snprintf(pl, sizeof(pl), "NovaLinux  %02d %s", tm.tm_mday, mo[tm.tm_mon]);
	int pw = nv_textw(2, pl) + dp(20);
	rrect(margin, g.pill_y, pw, g.pill_h, g.pill_h / 2, NV_PANEL);
	nv_text(margin + dp(10), g.pill_y + (g.pill_h - 32) / 2, 2, NV_DIM, pl);

	/* AI-style input with a gradient border */
	int ay = g.ai_y, ah = g.ai_h;
	for (int j = 0; j < ah; j++) {
		uint32_t c = lerp(NV_MAGENTA, NV_CYAN, j, ah);
		int inset = 0;
		int r = ah / 2;
		int d = j < r ? r - j : (j >= ah - r ? j - (ah - r) + 1 : 0);
		if (d > 0) {
			int rr = r * r - d * d, sq = 0;
			while ((sq + 1) * (sq + 1) <= rr) sq++;
			inset = r - sq;
		}
		nv_fill(margin + inset, ay + j, w - 2 * inset, 1, c);
	}
	rrect(margin + 4, ay + 4, w - 8, ah - 8, ah / 2 - 4, NV_PANEL);
	ic_search(margin + dp(16), ay + ah / 2, dp(6), 2, NV_CYAN, NV_PANEL);
	nv_text(margin + dp(32), ay + (ah - 48) / 2, 3, NV_DIM,
		"Ask AI or type to search...");

	/* shortcut grid 4x2 */
	for (int i = 0; i < 8; i++) {
		int col = i % 4, row = i / 4;
		int x = margin + col * (g.tile + g.gap);
		int y = g.grid_y + row * dp(70);
		if (i < nbmarks && i < 7) {
			draw_shortcut(x, y, g.tile, bmarks[i].name, bmarks[i].col);
		} else if (i == 7) {
			int ic = g.tile * 2 / 3;
			rrect(x + (g.tile - ic) / 2, y, ic, ic, ic / 5, NV_PANEL);
			nv_frame(x + (g.tile - ic) / 2, y, ic, ic, 2, NV_BORDER);
			ic_plus(x + g.tile / 2, y + ic / 2, ic / 4, NV_DIM);
			txtc(x, y + ic + dp(4), g.tile, dp(12), 2, NV_DIM, "More +");
		}
	}

	/* assistant card */

	{
		int cy = g.card_y, chh = g.card_h;
		rrect(margin, cy, w, chh, dp(16), NV_BORDER);
		for (int j = 0; j < chh - 4; j++)
			nv_fill(margin + 2, cy + 2 + j, w - 4, 1,
				lerp(0x2a1650, 0x101a38, j, chh));
		nv_text(margin + dp(10), cy + dp(8), 3, NV_TEXT, "Nova Assistant");
		nv_text(margin + dp(10), cy + dp(26), 2, NV_DIM,
			"Engine Qeafbrowser v1.7 - no AI backend");
		nv_text_right(margin + w - dp(10), cy + dp(8), 3, NV_DIM, ">");
		static const char *acts[3] = { "Home", "Saved", "Exit" };
		int pw2 = (w - 4 * dp(6)) / 3;
		for (int i = 0; i < 3; i++) {
			int px = margin + dp(6) + i * (pw2 + dp(6));
			int py = cy + chh - dp(28);
			rrect(px, py, pw2, dp(20), dp(10), 0x1a2240);
			nv_frame(px, py, pw2, dp(20), 2, NV_BORDER);
			char l[16];
			trunc(l, sizeof(l), acts[i], pw2 - dp(6), 2);
			txtc(px, py, pw2, dp(20), 2, NV_DIM, l);
		}
	}

	/* recent tabs */
	nv_text(margin, g.tabs_title_y, 3, NV_TEXT, "Recent tabs");
	nv_text_right(W() - margin, g.tabs_title_y, 3, NV_DIM, ">");
	int ncards = nhist < 3 ? nhist : 3;
	if (ncards == 0)
		nv_text(margin, g.tabs_y + dp(10), 2, NV_DIM, "No recent tabs");
	for (int i = 0; i < ncards; i++) {
		int x = margin + i * (g.tab_w + dp(10));
		int y = g.tabs_y;
		rrect(x, y, g.tab_w, g.tabs_h, dp(10), NV_BORDER);
		rrect(x + 2, y + 2, g.tab_w - 4, dp(52), dp(8), 0x1a2a4a);
		ic_tabs(x + g.tab_w / 2, y + dp(26), dp(8), NV_BLUE, 0x1a2a4a);
		char host[48];
		const char *sl = strstr(hist[nhist - 1 - i], "://");
		snprintf(host, sizeof(host), "%s", sl ? sl + 3 : hist[nhist - 1 - i]);
		char *slash = strchr(host, '/');
		if (slash) *slash = 0;
		char hl[32];
		trunc(hl, sizeof(hl), host, g.tab_w - dp(8), 2);
		nv_text(x + dp(4), y + g.tabs_h - dp(24), 2, NV_TEXT, hl);
	}

	/* suggestion card */
	nv_text(margin, g.news_title_y, 3, NV_TEXT, "Suggested");
	rrect(margin, g.news_y, w, g.news_h, dp(12), NV_PANEL);
	rrect(margin + 2, g.news_y + 2, w - 4, g.news_h - 4, dp(10), 0x121a2c);
	nv_text(margin + dp(8), g.news_y + dp(8), 3, NV_TEXT,
		"VnExpress - latest news");
	nv_text(margin + dp(8), g.news_y + dp(30), 2, NV_DIM,
		"vnexpress.net  -  tap to open");
	ic_tabs(margin + dp(8), g.news_y + dp(52), dp(6), NV_DIM, 0x121a2c);
	int th2 = g.news_h - dp(16);
	rrect(margin + w - th2 - dp(8), g.news_y + dp(8), th2, th2, dp(8), 0xe6002d);
	txtc(margin + w - th2 - dp(8), g.news_y + dp(8), th2, th2, 5, 0xffffff, "V");
}

/* ---------------- page and list views ---------------- */

static void draw_title_bar(void)
{
	int tb = sbh + dp(56);
	/* material back arrow */
	int size = 56, t = size / 12;
	if (t < 2) t = 2;
	int cx = margin + size / 6, cy = sbh + (dp(56) - size) / 2 + size / 2;
	nv_fill(cx, cy - t / 2, size - size / 3, t, NV_TEXT);
	for (int i = 0; i < size / 3; i++) {
		nv_fill(cx + i, cy - i - t, t, t, NV_TEXT);
		nv_fill(cx + i, cy + i, t, t, NV_TEXT);
	}
	char u[200];
	const char *src = view == V_LIST ? (list_kind == 0 ? "Bookmarks" : "Tabs") :
			  editing ? url_edit : cur_url;
	snprintf(u, sizeof(u), "%s%s", src, editing ? "_" : "");
	char ut[200];
	trunc(ut, sizeof(ut), u, W() - 2 * margin - dp(80), 3);
	nv_text(margin + dp(24), sbh + (dp(56) - 48) / 2, 3, NV_TEXT, ut);
	nv_text_right(W() - margin, sbh + (dp(56) - 64) / 2, 4, NV_DANGER, "X");
	nv_fill(0, tb, W(), 2, NV_BORDER);
}

static int content_y(void) { return sbh + dp(56) + dp(8); }

static int content_bottom(void)
{
	if (editing) {
		struct kb_geo g;
		kb_geo(&g);
		return g.y;
	}
	struct nav_geo ng;
	nav_geo(&ng);
	return ng.y;
}

static void draw_page(void)
{
	int y = content_y();
	int bottom = content_bottom();
	for (int i = page_off; i < doc.nlines && y < bottom; i++) {
		struct Line *ln = &doc.lines[i];
		int st = ln->style;
		int s = style_scale(st);
		int h = line_height(st);
		if (y + h > bottom)
			break;
		char tmp[192];
		int n = ln->n < (int)sizeof(tmp) - 1 ? ln->n : (int)sizeof(tmp) - 1;
		memcpy(tmp, doc.buf + ln->off, n);
		tmp[n] = 0;
		if (ln->link >= 0)
			rrect(margin - dp(4), y - 2, W() - 2 * margin + dp(8), h, dp(4),
			      0x1a2a4a);
		uint32_t col = ln->link >= 0 ? NV_BLUE : style_color(st);
		nv_text(margin, y, s, col, tmp);
		y += h;
	}
	if (doc.nlines == 0)
		nv_text_center(H() / 2, 3, NV_DIM, "Empty page");
}

static void draw_list_view(void)
{
	int y = content_y() + dp(4);
	int rh = dp(48);
	if (list_kind == 0) {
		for (int i = 0; i < nbmarks && y + rh < content_bottom(); i++) {
			rrect(margin, y, W() - 2 * margin, rh - 4, dp(8), NV_PANEL);
			int ic = dp(28);
			rrect(margin + dp(6), y + (rh - 4 - ic) / 2, ic, ic, dp(6),
			      bmarks[i].col);
			char l[2] = { bmarks[i].name[0], 0 };
			if (l[0] >= 'a' && l[0] <= 'z') l[0] -= 32;
			txtc(margin + dp(6), y + (rh - 4 - ic) / 2, ic, ic, 4, 0xffffff, l);
			nv_text(margin + dp(42), y + dp(6), 3, NV_TEXT, bmarks[i].name);
			char u[64];
			trunc(u, sizeof(u), bmarks[i].url, W() - 2 * margin - dp(50), 1);
			nv_text(margin + dp(42), y + dp(26), 1, NV_DIM, u);
			y += rh;
		}
	} else {
		for (int i = nhist - 1; i >= 0 && y + rh < content_bottom(); i--) {
			rrect(margin, y, W() - 2 * margin, rh - 4, dp(8), NV_PANEL);
			ic_tabs(margin + dp(20), y + (rh - 4) / 2, dp(6), NV_BLUE, NV_PANEL);
			char u[64];
			trunc(u, sizeof(u), hist[i], W() - 2 * margin - dp(50), 2);
			nv_text(margin + dp(42), y + (rh - 4 - 32) / 2, 2, NV_TEXT, u);
			y += rh;
		}
		if (nhist == 0)
			nv_text(margin, y, 2, NV_DIM, "No tabs yet");
	}
}

static void draw_menu(void)
{
	int rh = dp(40);
	int y = H() - dp(24) - dp(56) - dp(8) - 2 * rh;
	rrect(margin, y, W() - 2 * margin, 2 * rh, dp(12), NV_PANEL);
	nv_frame(margin, y, W() - 2 * margin, 2 * rh, 2, NV_BORDER);
	nv_text(margin + dp(12), y + (rh - 48) / 2, 3, NV_TEXT, "Clear recent");
	nv_fill(margin + dp(8), y + rh, W() - 2 * margin - dp(16), 2, NV_BORDER);
	nv_text(margin + dp(12), y + rh + (rh - 48) / 2, 3, NV_DANGER, "Exit");
}

static void draw(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status_bar();
	if (view == V_HOME) {
		draw_home_view();
	} else {
		draw_title_bar();
		if (view == V_PAGE)
			draw_page();
		else
			draw_list_view();
	}
	if (editing) {
		draw_keyboard();
	} else {
		draw_nav();
		draw_home_indicator();
	}
	if (menu_open)
		draw_menu();
	nv_present();
}

/* ---------------- input ---------------- */

static void url_begin(void)
{
	editing = 1;
	snprintf(url_edit, sizeof(url_edit), "%s",
		 !strncmp(cur_url, "about:", 6) ? "" : cur_url);
	url_len = (int)strlen(url_edit);
	kb_page = 0;
}

static void tap(int x, int y)
{
	if (y < sbh)
		return;   /* status bar */
	if (menu_open) {
		int rh = dp(40);
		int my = H() - dp(24) - dp(56) - dp(8) - 2 * rh;
		if (y >= my && y < my + rh) {
			nhist = 0;
			menu_open = 0;
		} else if (y >= my + rh && y < my + 2 * rh) {
			running = 0;
		} else {
			menu_open = 0;
		}
		return;
	}
	if (editing) {
		struct kb_geo g;
		kb_geo(&g);
		if (y >= g.y) {
			kb_tap(x, y);
			return;
		}
	}
	int tb = sbh + dp(56);
	if (view != V_HOME && y < tb) {
		if (x < dp(56)) {                 /* back */
			view = V_HOME;
			return;
		}
		if (x > W() - dp(56)) {           /* exit */
			running = 0;
			return;
		}
		url_begin();
		return;
	}
	/* bottom navigation */
	struct nav_geo ng;
	nav_geo(&ng);
	if (!editing && y >= ng.y) {
		int i = x / ng.item;
		if (i == 0) {
			view = V_HOME;
		} else if (i == 1) {
			view = V_LIST;
			list_kind = 0;
		} else if (i == 2) {
			url_begin();
		} else if (i == 3) {
			view = V_LIST;
			list_kind = 1;
		} else {
			menu_open = 1;
		}
		return;
	}
	if (view == V_HOME) {
		struct home_geo g;
		home_geo(&g);
		if (y >= g.search_y && y < g.search_y + g.search_h) { url_begin(); return; }
		if (y >= g.chips_y && y < g.chips_y + g.chip_h) {
			int cw = (W() - 2 * margin - 3 * dp(8)) / 4;
			int i = (x - margin) / (cw + dp(8));
			if (i == 0) view = V_HOME;
			else if (i == 1) load_url("https://vnexpress.net/");
			else if (i == 2) { view = V_LIST; list_kind = 0; }
			else { view = V_LIST; list_kind = 1; }
			return;
		}
		if (y >= g.ai_y && y < g.ai_y + g.ai_h) { url_begin(); return; }
		/* shortcut grid */
		for (int i = 0; i < 8; i++) {
			int col = i % 4, row = i / 4;
			int tx = margin + col * (g.tile + g.gap);
			int ty = g.grid_y + row * dp(70);
			if (x < tx || x >= tx + g.tile || y < ty || y >= ty + dp(70))
				continue;
			if (i < nbmarks && i < 7)
				load_url(bmarks[i].url);
			else if (i == 7)
				url_begin();
			return;
		}
		/* assistant card actions */
		if (y >= g.card_y && y < g.card_y + g.card_h) {
			int pw2 = (W() - 2 * margin - 4 * dp(6)) / 3;
			int py = g.card_y + g.card_h - dp(28);
			if (y >= py && y < py + dp(20)) {
				int i = (x - margin - dp(6)) / (pw2 + dp(6));
				if (i == 0) view = V_HOME;
				else if (i == 1) { view = V_LIST; list_kind = 0; }
				else running = 0;
			}
			return;
		}
		/* recent tab cards */
		if (y >= g.tabs_y && y < g.tabs_y + g.tabs_h) {
			int i = (x - margin) / (g.tab_w + dp(10));
			if (i >= 0 && i < nhist && i < 3) {
				char u[192];
				snprintf(u, sizeof(u), "%s", hist[nhist - 1 - i]);
				load_url(u);
			}
			return;
		}
		/* suggestion card */
		if (y >= g.news_y && y < g.news_y + g.news_h) {
			load_url("https://vnexpress.net/");
			return;
		}
		return;
	}
	if (view == V_PAGE) {
		int yy = content_y();
		for (int i = page_off; i < doc.nlines; i++) {
			struct Line *ln = &doc.lines[i];
			int h = line_height(ln->style);
			if (y >= yy && y < yy + h) {
				if (ln->link >= 0 && ln->link < doc.nlinks)
					load_url(doc.links[ln->link].url);
				return;
			}
			yy += h;
		}
		return;
	}
	/* list view rows */
	int y0 = content_y() + dp(4);
	int rh = dp(48);
	int idx = (y - y0) / rh;
	if (idx < 0)
		return;
	if (list_kind == 0) {
		if (idx < nbmarks)
			load_url(bmarks[idx].url);
	} else {
		int i = nhist - 1 - idx;
		if (i >= 0 && i < nhist)
			load_url(hist[i]);
	}
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_HOME:
		/* swipe up from the gesture pill: background the app */
		running = 0;
		break;
	case NV_GESTURE_RECENTS: {
		/* swipe up and hold: land on the task switcher */
		FILE *f = fopen("/opt/state/after_app", "w");
		if (f) {
			fprintf(f, "recents\n");
			fclose(f);
		}
		running = 0;
		break;
	}
	case NV_GESTURE_BACK:
		if (editing)
			editing = 0;
		else if (menu_open)
			menu_open = 0;
		else if (view != V_HOME)
			view = V_HOME;
		else
			running = 0;
		break;
	case NV_GESTURE_SCROLL_UP:
		page_off += 4;
		break;
	case NV_GESTURE_SCROLL_DOWN:
		page_off -= 4;
		break;
	case NV_GESTURE_PAGE_NEXT:
		page_off += 10;
		break;
	case NV_GESTURE_PAGE_PREV:
		page_off -= 10;
		break;
	default:
		break;
	}
	if (page_off > doc.nlines)
		page_off = doc.nlines > 0 ? doc.nlines - 1 : 0;
	if (page_off < 0)
		page_off = 0;
}

int main(void)
{
	if (nv_ui_init() < 0)
		return 1;
	ui_u = nv_fb()->w / 360;
	if (ui_u < 1) ui_u = 1;
	margin = dp(16);
	sbh = dp(24);
	int lvl = nv_read_int("/opt/state/brightness", 0);
	if (lvl >= 256)
		nv_backlight(lvl);
	bmarks_load();
	draw();
	while (running) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			tap(x, y);
			draw();
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
			draw();
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;   /* power key */
		}
		nv_wait(200);
	}
	return 0;
}
