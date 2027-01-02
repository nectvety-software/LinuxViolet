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
#include <signal.h>
#include <errno.h>
#include <time.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "nova-kb-voice.h"
#include "nova-clipboard.h"
#include "browser.h"
#include "js.h"
#include "icons_material.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "vendor/stb_image.h"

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

/* Material Icons (Google Fonts) alpha mask from icons_material.h. The nearest
 * scale keeps the rasterised glyph crisp at any dp size. */
static void material_icon(const char *name, int x, int y, int size, uint32_t col)
{
	const unsigned char *px = NULL;
	for (size_t i = 0; i < sizeof(material_icons) / sizeof(material_icons[0]); i++)
		if (!strcmp(material_icons[i].name, name)) {
			px = material_icons[i].px;
			break;
		}
	if (!px || size < 4)
		return;
	/* Horizontal runs: a glyph costs a handful of fills per row instead
	 * of one framebuffer call per pixel (important during page drags). */
	for (int j = 0; j < size; j++) {
		int sy = j * MATERIAL_ICON_H / size;
		int run = -1;
		for (int i = 0; i <= size; i++) {
			int on = i < size &&
				 px[sy * MATERIAL_ICON_W + i * MATERIAL_ICON_W / size];
			if (on && run < 0)
				run = i;
			if (!on && run >= 0) {
				nv_fill(x + run, y + j, i - run, 1, col);
				run = -1;
			}
		}
	}
}

/* Truncate to a pixel width using the real advance widths, and step back to
 * a character boundary so a Vietnamese name never ends in half a codepoint. */
static void trunc_txt(char *dst, size_t dlen, const char *src, int maxpx, int s)
{
	size_t n = strlen(src);
	if (n >= dlen) n = dlen - 1;
	memcpy(dst, src, n);
	dst[n] = 0;
	while (n > 0 && nv_textw(s, dst) > maxpx) {
		n--;
		while (n > 0 && ((unsigned char)dst[n] & 0xC0) == 0x80)
			n--;
		dst[n] = 0;
	}
}

/* A rounded panel clipped to a viewport. rt/rb are 0 when the panel's own
 * edge is off-screen, so a scrolled group never shows a rounded corner
 * floating in the middle of the list. */
static void panel_fill(int x, int w, int y0, int y1, int rt, int rb, uint32_t col)
{
	if (y1 <= y0 || w <= 0)
		return;
	int h = y1 - y0;
	int rmax = w / 2;
	if (rt > rmax) rt = rmax;
	if (rb > rmax) rb = rmax;
	if (h <= rt + rb) {
		rrect(x, y0, w, h, rt < rb ? rt : rb, col);
		return;
	}
	nv_fill(x, y0 + rt, w, h - rt - rb, col);
	if (rt > 0)
		rrect(x, y0, w, rt * 2, rt, col);
	if (rb > 0)
		rrect(x, y1 - rb * 2, w, rb * 2, rb, col);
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
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
}

/* ---------------- document ---------------- */

static struct Doc doc;
static char doc_buf[768 * 1024];  /* parser pool: text of the parsed page */
static char cur_url[192] = "about:home";
static char page_title_txt[64];
static char url_edit[128];
static int url_len;
static int editing;          /* keyboard visible */
static int kb_page;          /* 0 letters, 1 numbers */
static int kb_shift;
static int kb_vi;            /* Vietnamese Telex, shared with the launcher */
static int kb_clip_open;     /* keyboard toolbar clipboard history panel */
static int kb_sel_all;       /* field-wide selection (clipboard panel)   */
static int kb_clip_offset;
static struct kb_telex tl;
static int scroll;           /* page scroll offset in pixels */
static int line_y[MAX_LINES];    /* top of each parsed line, in doc pixels */
static int page_h;               /* total height of the parsed page */
static int running = 1;
static int page_cached;          /* last load was served from the disk cache */

/* open tabs (Chrome-style): each one keeps its own back/forward stack */
#define MAX_TABS 8
#define MAX_STEPS 16
struct tab {
	char url[192];
	char title[64];
	char favicon[192];       /* <link rel=icon> from the last successful load */
	int off, nb, nf;
	int group;               /* 0 = none, >0 = tab group id */
	int incognito;           /* private tab: no history entry */
	char back[MAX_STEPS][192];
	char fwd[MAX_STEPS][192];
};
static struct tab tabs[MAX_TABS];
static int ntabs = 1, cur_tab;
static int next_group = 1;

/* visited pages, persisted in /opt/state/nova-history */
#define MAX_VISITS 80
struct visit {
	char url[192];
	char title[48];
	long when;
};
static struct visit visits[MAX_VISITS];
static int nvisits;

/* script toast (alert()) */
static char toast_msg[96];
static int64_t toast_until;

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* views: rich start page, rendered page, simple list */
enum { V_HOME, V_PAGE, V_LIST };
static int view = V_HOME;
static int list_kind;        /* 0 bookmarks, 1 history, 2 tabs */
static int list_from = V_HOME;   /* where Back from a list returns to */
static int list_off;             /* first visible list row */
static int menu_open;
/* long-press context sheet: inline image/link/text selection */
#define CTX_MAX 14
enum { CX_NONE, CX_SAVE_IMG, CX_COPY_IMG, CX_LINK_BG, CX_LINK_GROUP,
       CX_LINK_SWITCH, CX_LINK_INCOGNITO, CX_COPY_LINK,
       CX_COPY_TEXT, CX_SEARCH_TEXT, CX_CUT, CX_PASTE, CX_SELECT_ALL };
static int ctx_open;
static int ctx_img = -1;        /* index into doc.images */
static char ctx_link[192];
static char ctx_text[192];
static int ctx_x, ctx_y;
static const char *ctx_label[CTX_MAX];
static const char *ctx_icon[CTX_MAX];
static int ctx_action[CTX_MAX];
static int ctx_n;

/* OS text selection: byte range [sel_a,sel_b) into url_edit (sel_field=1)
 * or doc.buf (sel_field=0). Shared clipboard helpers live in nova-clipboard. */
static int sel_on, sel_field;
static int sel_a, sel_b;
static int sel_handle;          /* 0 none, 1 start handle, 2 end handle */
static int sel_hax, sel_hay, sel_hbx, sel_hby;
static int list_count(void);
static void list_clamp(void);

struct bmark {
	char name[32];
	char url[192];
	uint32_t col;
};

static struct bmark bmarks[32];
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
	if (nbmarks >= 32)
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
		while (fgets(line, sizeof(line), f) && nbmarks < 32) {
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

static int bmark_find(const char *url)
{
	for (int i = 0; i < nbmarks; i++)
		if (!strcmp(bmarks[i].url, url))
			return i;
	return -1;
}

static void bmark_del(int idx)
{
	if (idx < 0 || idx >= nbmarks)
		return;
	for (int i = idx; i < nbmarks - 1; i++)
		bmarks[i] = bmarks[i + 1];
	nbmarks--;
	bmarks_save();
}

/* ---------------- history (visited pages) ---------------- */

static void history_save(void)
{
	FILE *f = fopen("/opt/state/nova-history", "w");
	if (!f)
		return;
	for (int i = 0; i < nvisits; i++)
		fprintf(f, "%ld|%s|%s\n", visits[i].when, visits[i].url,
			visits[i].title);
	fclose(f);
}

static void history_load(void)
{
	nvisits = 0;
	FILE *f = fopen("/opt/state/nova-history", "r");
	if (!f)
		return;
	char line[320];
	while (fgets(line, sizeof(line), f) && nvisits < MAX_VISITS) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = 0;
		char *p1 = strchr(line, '|');
		if (!p1) continue;
		char *p2 = strchr(p1 + 1, '|');
		if (!p2) continue;
		*p1++ = 0;
		*p2++ = 0;
		visits[nvisits].when = atol(line);
		snprintf(visits[nvisits].url, sizeof(visits[0].url), "%s", p1);
		snprintf(visits[nvisits].title, sizeof(visits[0].title), "%s", p2);
		nvisits++;
	}
	fclose(f);
}

static void history_add(const char *url)
{
	if (!url || !strncmp(url, "about:", 6))
		return;
	if (nvisits > 0 && !strcmp(visits[nvisits - 1].url, url)) {
		visits[nvisits - 1].when = (long)time(NULL);
	} else {
		if (nvisits == MAX_VISITS) {
			memmove(visits, visits + 1,
				sizeof(visits[0]) * (MAX_VISITS - 1));
			nvisits--;
		}
		snprintf(visits[nvisits].url, sizeof(visits[0].url), "%s", url);
		visits[nvisits].title[0] = 0;
		visits[nvisits].when = (long)time(NULL);
		nvisits++;
	}
	history_save();
}

static void history_set_title(const char *url, const char *title)
{
	if (!title || !*title)
		return;
	for (int i = nvisits - 1; i >= 0; i--)
		if (!strcmp(visits[i].url, url)) {
			snprintf(visits[i].title, sizeof(visits[0].title), "%s",
				 title);
			history_save();
			return;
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
	case 3: return NV_ACCENT;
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
static void img_load_all(void);
static int line_h_at(int i);
static void tab_new(void);
static void tab_switch(int i);

static void layout_page(void)
{
	page_h = 0;
	for (int i = 0; i < doc.nlines; i++) {
		line_y[i] = page_h;
		page_h += line_h_at(i);
	}
}

static void parse_page(const char *html, size_t n)
{
	doc.buf = doc_buf;
	doc.cap = sizeof(doc_buf);
	doc_parse(&doc, html, n);
	img_load_all();
	layout_page();
}

/* ---------------- fetching ---------------- */

static void draw(void);
static int content_y(void);
static int content_bottom(void);
static void navigate(const char *url_in, int how);
struct tb_geo {
	int y, h, cy;
	int pill_x, pill_w, pill_y, pill_h, rel_x;
};
static void tb_geo(struct tb_geo *g);

static int page_view_h(void)
{
	int h = content_bottom() - content_y();
	return h > 0 ? h : 0;
}

static void scroll_clamp(void)
{
	int mx = page_h - page_view_h();
	if (mx < 0) mx = 0;
	if (scroll > mx) scroll = mx;
	if (scroll < 0) scroll = 0;
}

static void normalize_url(const char *in, char *out, int len)
{
	if (!strncmp(in, "http://", 7) || !strncmp(in, "https://", 8) ||
	    !strncmp(in, "about:", 6) || !strncmp(in, "mtt:", 4) ||
	    !strncmp(in, "file://", 7))
		snprintf(out, len, "%s", in);
	else
		snprintf(out, len, "https://%s", in);
}

/* resolve a link/location target against the current page address */
static void resolve_url(const char *base, const char *rel, char *out, int len)
{
	if (!rel || !*rel) {
		snprintf(out, len, "%s", base);
		return;
	}
	if (strstr(rel, "://") || !strncmp(rel, "about:", 6) ||
	    !strncmp(rel, "mtt:", 4) || !strncmp(rel, "mailto:", 7) ||
	    !strncmp(rel, "tel:", 4)) {
		snprintf(out, len, "%s", rel);
		return;
	}
	const char *p = strstr(base, "://");
	const char *host = p ? p + 3 : base;
	const char *slash = strchr(host, '/');
	size_t origin = slash ? (size_t)(slash - base) : strlen(base);
	if (rel[0] == '/' && rel[1] == '/') {          /* //host/path */
		const char *colon = strchr(base, ':');
		snprintf(out, len, "%.*s%s", colon ? (int)(colon - base + 1) : 0,
			 base, rel);
		return;
	}
	if (rel[0] == '/') {                           /* absolute path */
		snprintf(out, len, "%.*s%s", (int)origin, base, rel);
		return;
	}
	if (rel[0] == '#') {                           /* same page fragment */
		const char *hash = strchr(base, '#');
		snprintf(out, len, "%.*s%s",
			 hash ? (int)(hash - base) : (int)strlen(base), base, rel);
		return;
	}
	if (rel[0] == '?') {                           /* same path, new query */
		size_t n = strlen(base);
		const char *q = strchr(base, '?'), *h = strchr(base, '#');
		if (q && (size_t)(q - base) < n)
			n = (size_t)(q - base);
		if (h && (size_t)(h - base) < n)
			n = (size_t)(h - base);
		snprintf(out, len, "%.*s%s", (int)n, base, rel);
		return;
	}
	/* relative path: replace the last segment of the current path */
	size_t bend = strlen(base);
	const char *q = strchr(base, '?'), *h = strchr(base, '#');
	if (q && (size_t)(q - base) < bend)
		bend = (size_t)(q - base);
	if (h && (size_t)(h - base) < bend)
		bend = (size_t)(h - base);
	size_t dir = bend;
	while (dir > origin && base[dir - 1] != '/')
		dir--;
	if (dir > 0 && base[dir - 1] != '/')
		snprintf(out, len, "%.*s/%s", (int)dir, base, rel);
	else
		snprintf(out, len, "%.*s%s", (int)dir, base, rel);
}

/* serialized live DOM -> line renderer */
static void render_js_dom(void)
{
	static char out[2097152];
	int on = js_page_serialize(out, sizeof(out));
	if (on > 0)
		parse_page(out, (size_t)on);
	if (doc.og_title[0])
		snprintf(page_title_txt, sizeof(page_title_txt), "%.63s", doc.og_title);
	else if (doc.title[0])
		snprintf(page_title_txt, sizeof(page_title_txt), "%s", doc.title);
}

/* host hooks for the JS layer */
void js_host_alert(const char *msg)
{
	snprintf(toast_msg, sizeof(toast_msg), "%s", msg ? msg : "");
	toast_until = now_ms() + 4000;
}

void js_host_log(const char *msg)
{
	FILE *f = fopen("/tmp/nova-browser-js.log", "a");
	if (!f)
		return;
	if (ftell(f) < 16384)
		fprintf(f, "%s\n", msg ? msg : "");
	fclose(f);
}

/* ---------------- toast ---------------- */

static void toast(const char *msg)
{
	snprintf(toast_msg, sizeof(toast_msg), "%s", msg ? msg : "");
	toast_until = now_ms() + 3000;
}

/* ---------------- clipboard ----------------
 * Shared OS clipboard (nova-clipboard.c): one persistent multi-entry
 * history for the whole OS, so a copy in Files or the Rust browser can be
 * pasted here and vice versa. The legacy /opt/state/clipboard file stays
 * in sync for older readers. */
static void clipboard_set(const char *s)
{
	if (!s || !s[0])
		return;
	if (nv_clip_add_text(s) == 0)
		toast("Đã sao chép");
}

static void clipboard_get(char *out, size_t cap)
{
	out[0] = 0;
	if (cap)
		nv_clip_latest_text(out, cap);
}

static void clipboard_paste_url(void)
{
	char txt[256];
	clipboard_get(txt, sizeof(txt));
	if (!txt[0]) {
		toast("Bảng nhớ trống");
		return;
	}
	size_t used = strlen(url_edit);
	size_t left = sizeof(url_edit) - 1 - used;
	if (left == 0) {
		toast("Địa chỉ đã đầy");
		return;
	}
	strncpy(url_edit + used, txt, left);
	url_edit[sizeof(url_edit) - 1] = 0;
	url_len = (int)strlen(url_edit);
	toast("Đã dán");
}

/* ---------------- disk cache ---------------- */

#define CACHE_DIR "/opt/state/nova-cache"
#define CACHE_FRESH 600      /* seconds a cached page stays fresh */

static uint64_t fnv64(const char *s)
{
	uint64_t h = 1469598103934665603ULL;
	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 1099511628211ULL;
	}
	return h;
}

static void cache_key(const char *url, char *out, int len)
{
	snprintf(out, len, CACHE_DIR "/%016llx",
		 (unsigned long long)fnv64(url));
}

static int cache_read(const char *url, char *buf, int cap, long *when)
{
	char key[160], meta[200];
	cache_key(url, key, sizeof(key));
	snprintf(meta, sizeof(meta), "%s.meta", key);
	FILE *f = fopen(meta, "r");
	if (!f)
		return -1;
	char mu[200] = "";
	long t = 0;
	if (!fgets(mu, sizeof(mu), f)) {
		fclose(f);
		return -1;
	}
	char *nl = strchr(mu, '\n');
	if (nl) *nl = 0;
	if (fscanf(f, "%ld", &t) != 1)
		t = 0;
	fclose(f);
	if (strcmp(mu, url))
		return -1;
	f = fopen(key, "rb");
	if (!f)
		return -1;
	int n = (int)fread(buf, 1, cap - 1, f);
	fclose(f);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	if (when)
		*when = t;
	return n;
}

static void cache_put(const char *url, const char *data, int n)
{
	char key[160], meta[200];
	cache_key(url, key, sizeof(key));
	snprintf(meta, sizeof(meta), "%s.meta", key);
	FILE *f = fopen(key, "wb");
	if (!f)
		return;
	fwrite(data, 1, n, f);
	fclose(f);
	f = fopen(meta, "w");
	if (f) {
		fprintf(f, "%s\n%ld\n", url, (long)time(NULL));
		fclose(f);
	}
}

static void cache_init(void)
{
	(void)system("mkdir -p " CACHE_DIR " " CACHE_DIR "/img 2>/dev/null");
}

static void cache_clear(void)
{
	(void)system("rm -rf " CACHE_DIR "; mkdir -p " CACHE_DIR);
	toast("Cache cleared");
}

/* ---------------- VPN (HTTP CONNECT proxy hook) ---------------- */

static int vpn_enabled(void)
{
	return nv_read_int("/opt/state/nova-vpn.on", 0) != 0;
}

static int vpn_config(char *out, int len)
{
	out[0] = 0;
	if (nv_read_str("/opt/state/nova-vpn.conf", out, len) < 0)
		return 0;
	char *nl = strchr(out, '\n');
	if (nl) *nl = 0;
	char *cr = strchr(out, '\r');
	if (cr) *cr = 0;
	return out[0] != 0;
}

static void vpn_toggle(void)
{
	char cfg[96];
	if (!vpn_config(cfg, sizeof(cfg))) {
		toast("VPN: no proxy in /opt/state/nova-vpn.conf");
		return;
	}
	int on = !vpn_enabled();
	FILE *f = fopen("/opt/state/nova-vpn.on", "w");
	if (!f) {
		toast("VPN: cannot save state");
		return;
	}
	fprintf(f, "%d\n", on);
	fclose(f);
	toast(on ? "VPN proxy on" : "VPN proxy off");
}

/* ---------------- inline images ---------------- */

#define IMG_DIR CACHE_DIR "/img"
#define IMG_VPAD dp(8)
#define IMG_FETCH_MAX 24
#define IMG_MAX_PIXELS (8u * 1000u * 1000u)
#define IMG_MAX_BYTES (24u * 1024u * 1024u)

static char img_base[192];          /* page address for relative image URLs */
static unsigned char *img_px[MAX_IMAGES];
static int img_w[MAX_IMAGES], img_h[MAX_IMAGES], img_ok[MAX_IMAGES];
static size_t img_bytes;

static void img_reset(void)
{
	for (int i = 0; i < MAX_IMAGES; i++) {
		if (img_px[i])
			stbi_image_free(img_px[i]);
		img_px[i] = NULL;
		img_w[i] = img_h[i] = img_ok[i] = 0;
	}
	img_bytes = 0;
}

/* the URL is quoted for sh single-quotes, so reject that one byte */
static int img_url_safe(const char *u)
{
	for (const unsigned char *p = (const unsigned char *)u; *p; p++)
		if (*p < 0x21 || *p == 0x7f || *p == '\'')
			return 0;
	return 1;
}

static void img_load_all(void)
{
	static int dir_ready;
	int fetched = 0;
	img_reset();
	if (!dir_ready) {
		(void)system("mkdir -p " IMG_DIR " 2>/dev/null");
		dir_ready = 1;
	}
	char env[160] = "";
	char proxy[96];
	if (vpn_enabled() && vpn_config(proxy, sizeof(proxy))) {
		if (!strstr(proxy, "://"))
			snprintf(env, sizeof(env),
				 "http_proxy='http://%s' https_proxy='http://%s' ",
				 proxy, proxy);
		else
			snprintf(env, sizeof(env),
				 "http_proxy='%s' https_proxy='%s' ", proxy, proxy);
	}
	for (int i = 0; i < doc.nimages && i < MAX_IMAGES; i++) {
		const char *u = doc.images[i].url;
		if (!u[0] || !strncmp(u, "data:", 5) || !strncmp(u, "javascript:", 11))
			continue;
		char absu[512];
		if (strstr(u, "://"))
			snprintf(absu, sizeof(absu), "%s", u);
		else
			resolve_url(img_base, u, absu, sizeof(absu));
		if (!img_url_safe(absu))
			continue;

		char path[192], local[512];
		const char *loadp;
		if (!strncmp(absu, "file://", 7)) {
			snprintf(local, sizeof(local), "%s", absu + 7);
			loadp = local;
		} else {
			snprintf(path, sizeof(path), IMG_DIR "/%016llx",
				 (unsigned long long)fnv64(absu));
			loadp = path;
			if (access(path, R_OK) != 0) {
				if (fetched >= IMG_FETCH_MAX)
					continue;
				fetched++;
				char cmd[1280];
				snprintf(cmd, sizeof(cmd),
					 "%swget -q -T 8 -t 1 -O '%s' '%s' 2>/dev/null",
					 env, path, absu);
				if (system(cmd) != 0) {
					remove(path);
					continue;
				}
			}
		}

		int w = 0, h = 0, ch = 0;
		unsigned char *p = stbi_load(loadp, &w, &h, &ch, 3);
		if (!p) {
			if (loadp == path)
				remove(path);
			continue;
		}
		if (w <= 0 || h <= 0 ||
		    (uint64_t)w * (uint64_t)h > (uint64_t)IMG_MAX_PIXELS) {
			stbi_image_free(p);
			continue;
		}
		size_t sz = (size_t)w * (size_t)h * 3;
		if (img_bytes + sz > IMG_MAX_BYTES) {
			stbi_image_free(p);
			continue;
		}
		img_px[i] = p;
		img_w[i] = w;
		img_h[i] = h;
		img_ok[i] = 1;
		img_bytes += sz;
	}
}

/* size an inline image against the content width; 0 = not drawable */
static int img_geom(int i, int *dw, int *dh, int *dx)
{
	if (i < 0 || i >= doc.nimages || i >= MAX_IMAGES || !img_ok[i])
		return 0;
	int aw = W() - 2 * margin;
	int w = img_w[i], h = img_h[i];
	if (aw <= 0 || w <= 0 || h <= 0)
		return 0;
	int dwid = w, dht = h;
	if (dwid > aw) {
		dht = (int)((long)h * aw / w);
		dwid = aw;
	}
	if (dht > dp(400)) {
		dht = dp(400);
		dwid = (int)((long)w * dht / h);
	}
	if (dwid < 1 || dht < 1)
		return 0;
	*dw = dwid;
	*dh = dht;
	*dx = margin + (aw - dwid) / 2;
	return dht + 2 * IMG_VPAD;
}

static int line_h_at(int i)
{
	struct Line *ln = &doc.lines[i];
	if (ln->image >= 0) {
		int dw, dh, dx;
		int h = img_geom(ln->image, &dw, &dh, &dx);
		if (h > 0)
			return h;
	}
	return line_height(ln->style);
}

/* ---------------- long-press image menu ---------------- */

#define DL_DIR "/opt/state/Downloads"
#define FAV_DIR CACHE_DIR "/favicon"

static void ctx_close(void)
{
	ctx_open = 0;
	ctx_img = -1;
	ctx_link[0] = 0;
	ctx_text[0] = 0;
	ctx_n = 0;
}

/* Page line under a screen point, or -1. Links and inline images both use
 * this, so the long-press hit test matches exactly what draw_page() painted. */
static int line_at(int x, int y)
{
	(void)x;   /* hit test is row-based; x is kept in the signature for callers */
	if (view != V_PAGE)
		return -1;
	int yy = content_y() - scroll;
	for (int i = 0; i < doc.nlines; i++) {
		int ly = yy + line_y[i];
		int h = line_h_at(i);
		if (y >= ly && y < ly + h)
			return i;
	}
	return -1;
}

static int image_at(int x, int y)
{
	int li = line_at(x, y);
	if (li < 0 || doc.lines[li].image < 0)
		return -1;
	int dw, dh, dx;
	if (img_geom(doc.lines[li].image, &dw, &dh, &dx) <= 0)
		return -1;
	int ly = content_y() - scroll + line_y[li];
	if (x >= dx && x < dx + dw &&
	    y >= ly + IMG_VPAD && y < ly + IMG_VPAD + dh)
		return doc.lines[li].image;
	return -1;
}

/* Resolved link URL under a point, empty when there is none. */
static void link_at(int x, int y, char *out, size_t cap)
{
	out[0] = 0;
	int li = line_at(x, y);
	if (li < 0)
		return;
	struct Line *ln = &doc.lines[li];
	if (ln->link < 0 || ln->link >= doc.nlinks)
		return;
	resolve_url(cur_url, doc.links[ln->link].url, out, cap);
	if (!strncmp(out, "javascript:", 11) || !strncmp(out, "mailto:", 7) ||
	    !strncmp(out, "tel:", 4))
		out[0] = 0;
}

/* ---- OS text selection (page text + address bar) ---- */

static char *sel_buf(void) { return sel_field ? url_edit : doc.buf; }
static int sel_buf_len(void)
{
	return sel_field ? url_len : (int)doc.len;
}

static void sel_clear(void)
{
	sel_on = 0;
	sel_field = 0;
	sel_a = sel_b = 0;
	sel_handle = 0;
}

static void sel_set(int field, int a, int b)
{
	int len = field ? url_len : (int)doc.len;
	if (a < 0) a = 0;
	if (a > len) a = len;
	if (b < a) b = a;
	if (b > len) b = len;
	sel_field = field;
	sel_a = a;
	sel_b = b;
	sel_on = 1;
}

static void sel_text(char *out, size_t cap)
{
	out[0] = 0;
	if (!sel_on || !sel_buf() || sel_b <= sel_a || cap == 0)
		return;
	int a = sel_a, b = sel_b, len = sel_buf_len();
	if (b > len) b = len;
	if (b <= a) return;
	size_t n = (size_t)(b - a);
	if (n >= cap) n = cap - 1;
	memcpy(out, sel_buf() + a, n);
	out[n] = 0;
}

/* Pixel width of buf[off..end) at text size s. */
static int text_span_px(const char *buf, size_t off, size_t end, int s)
{
	if (!buf) return 0;
	size_t len = strlen(buf);
	if (off > len) off = len;
	if (end > len) end = len;
	int px = 0;
	while (off < end) {
		int n = nv_clip_utf8_next(buf, len, (int)off);
		if (n <= (int)off) n = (int)off + 1;
		char cp[5];
		size_t cl = (size_t)(n - (int)off);
		if (cl > 4) cl = 4;
		memcpy(cp, buf + off, cl);
		cp[cl] = 0;
		px += nv_textw(s, cp);
		off = (size_t)n;
	}
	return px;
}

/* Byte offset in doc.buf under a screen point (or -1). Uses the same font
 * scale as draw_page(), so selection matches the glyphs under the finger. */
static int doc_pos_at(int x, int y)
{
	int li = line_at(x, y);
	if (li < 0)
		return -1;
	struct Line *ln = &doc.lines[li];
	if (ln->n <= 0)
		return -1;
	int s = style_scale(ln->style);
	size_t len = strlen(doc.buf);
	int px = margin;
	int k = ln->off;
	int end = ln->off + ln->n;
	while (k < end && k < (int)len) {
		int n = nv_clip_utf8_next(doc.buf, len, k);
		char cp[5];
		size_t cl = (size_t)(n - k);
		if (cl > 4) cl = 1;
		memcpy(cp, doc.buf + k, cl);
		cp[cl] = 0;
		int tw = nv_textw(s, cp);
		if (x >= px && x < px + tw)
			return k;
		px += tw;
		k += cl;
	}
	return end;
}

/* Screen x for a byte offset in url_edit (address bar editing). */
static int field_x(int pos)
{
	struct tb_geo g;
	tb_geo(&g);
	int tx = g.pill_x + dp(34);
	return tx + text_span_px(url_edit, 0, (size_t)pos, 2);
}

static int addr_tx(void)
{
	struct tb_geo g;
	tb_geo(&g);
	return g.pill_x + dp(34);
}

/* Compute the two handle centres for the active selection. Returns 1 when
 * both handles are on screen. Shared by drawing and hit-testing. */
static int sel_handle_xy(int *ax, int *ay, int *bx, int *by)
{
	if (!sel_on || sel_b <= sel_a || !sel_buf())
		return 0;
	if (sel_field) {
		*ax = field_x(sel_a);
		*bx = field_x(sel_b);
		struct tb_geo g;
		tb_geo(&g);
		*ay = *by = g.pill_y + g.pill_h / 2;
		return 1;
	}
	int top = content_y() - scroll;
	int sa = -1, sb = -1;
	for (int i = 0; i < doc.nlines; i++) {
		struct Line *ln = &doc.lines[i];
		int lo = ln->off, hi = lo + ln->n;
		int s = style_scale(ln->style);
		int y = top + line_y[i] + line_height(ln->style) / 2;
		if (sa < 0 && sel_a >= lo && sel_a <= hi) {
			*ax = margin + text_span_px(doc.buf, (size_t)lo,
						    (size_t)sel_a, s);
			*ay = y;
			sa = 1;
		}
		if (sb < 0 && sel_b > lo && sel_b <= hi) {
			*bx = margin + text_span_px(doc.buf, (size_t)lo,
						    (size_t)sel_b, s);
			*by = y;
			sb = 1;
		}
	}
	return sa && sb;
}

static void draw_sel_handles(void)
{
	if (!sel_handle_xy(&sel_hax, &sel_hay, &sel_hbx, &sel_hby))
		return;
	int r = dp(8);
	disc(sel_hax, sel_hay, r, NV_ACCENT);
	disc(sel_hax, sel_hay, r / 2, NV_PANEL);
	disc(sel_hbx, sel_hby, r, NV_ACCENT);
	disc(sel_hbx, sel_hby, r / 2, NV_PANEL);
}

static int near_sel_handle(int x, int y, int which)
{
	int r = dp(18);
	if (which == 1 || which == 0) {
		int dx = x - sel_hax, dy = y - sel_hay;
		if (dx < 0) dx = -dx;
		if (dy < 0) dy = -dy;
		if (dx <= r && dy <= r) return 1;
	}
	if (which == 2 || which == 0) {
		int dx = x - sel_hbx, dy = y - sel_hby;
		if (dx < 0) dx = -dx;
		if (dy < 0) dy = -dy;
		if (dx <= r && dy <= r) return 1;
	}
	return 0;
}

/* Move one selection handle to the nearest UTF-8 boundary at x (same line). */
static void sel_update_handle(int x, int y)
{
	if (!sel_on || sel_handle == 0)
		return;
	int pos;
	if (sel_field) {
		int tx = addr_tx();
		size_t len = strlen(url_edit);
		pos = 0;
		int best = 1 << 30, px = tx;
		int k = 0;
		while (k <= (int)len) {
			int d = x - px;
			if (d < 0) d = -d;
			if (d < best) { best = d; pos = k; }
			if (k == (int)len) break;
			int n = nv_clip_utf8_next(url_edit, len, k);
			char cp[5];
			size_t cl = (size_t)(n - k);
			if (cl > 4) cl = 1;
			memcpy(cp, url_edit + k, cl);
			cp[cl] = 0;
			px += nv_textw(2, cp);
			k += cl;
		}
	} else {
		pos = doc_pos_at(x, y);
		if (pos < 0) {
			/* nearest visible line when the finger drifts off a row */
			int top = content_y() - scroll;
			int best = 1 << 30;
			for (int i = 0; i < doc.nlines; i++) {
				int cy = top + line_y[i] + line_height(doc.lines[i].style) / 2;
				int d = y - cy;
				if (d < 0) d = -d;
				if (d < best) {
					best = d;
					pos = doc.lines[i].off;
				}
			}
		}
		if (pos < 0) return;
	}
	if (sel_handle == 1) {
		if (pos > sel_b) pos = sel_b;
		sel_a = pos;
	} else {
		if (pos < sel_a) pos = sel_a;
		sel_b = pos;
	}
}

static void ctx_add(const char *label, const char *icon, int action)
{
	if (ctx_n >= CTX_MAX)
		return;
	ctx_label[ctx_n] = label;
	ctx_icon[ctx_n] = icon;
	ctx_action[ctx_n] = action;
	ctx_n++;
}

static void ctx_build(void)
{
	ctx_n = 0;
	if (sel_field) {
		/* Address bar: full Android-style edit actions. */
		if (sel_on && sel_b > sel_a) {
			ctx_add("Cắt", "cut", CX_CUT);
			ctx_add("Sao chép", "copy", CX_COPY_TEXT);
		}
		ctx_add("Dán", "paste", CX_PASTE);
		ctx_add("Chọn tất cả", "select_all", CX_SELECT_ALL);
		return;
	}
	if (ctx_link[0]) {
		ctx_add("Mở trong thẻ mới", "add", CX_LINK_BG);
		ctx_add("Mở trong nhóm thẻ mới", "folder", CX_LINK_GROUP);
		ctx_add("Mở trong thẻ mới và chuyển đến", "open_in_new", CX_LINK_SWITCH);
		ctx_add("Mở trong thẻ ẩn danh", "visibility_off", CX_LINK_INCOGNITO);
		ctx_add("Sao chép liên kết", "copy", CX_COPY_LINK);
	}
	if (sel_on || ctx_text[0]) {
		ctx_add("Sao chép", "copy", CX_COPY_TEXT);
		ctx_add("Tìm kiếm bằng Google", "search", CX_SEARCH_TEXT);
		ctx_add("Chọn tất cả", "select_all", CX_SELECT_ALL);
	}
	if (ctx_img >= 0) {
		ctx_add("Sao chép ảnh", "copy", CX_COPY_IMG);
		ctx_add("Tải hình ảnh", "download", CX_SAVE_IMG);
	}
}

static void ctx_geom(int *x, int *y, int *w, int *h)
{
	int rw = dp(48);
	*w = dp(268);
	*h = ctx_n * rw + dp(12);
	*x = ctx_x - *w / 2;
	if (*x < margin) *x = margin;
	if (*x + *w > W() - margin) *x = W() - margin - *w;
	int top = content_y() + dp(4);
	int bot = content_bottom() - dp(4);
	if (*h > bot - top) *h = bot - top;
	*y = ctx_y - *h / 2;
	if (*y < top) *y = top;
	if (*y > bot - *h) *y = bot - *h;
}

static void draw_ctx(void)
{
	int x, y, w, h;
	ctx_geom(&x, &y, &w, &h);
	rrect(x, y, w, h, dp(12), NV_PANEL2);
	nv_rrect_outline(x, y, w, h, dp(12), 1, NV_BORDER);
	int rw = dp(48);
	for (int i = 0; i < ctx_n; i++) {
		int ry = y + dp(6) + i * rw;
		if (i > 0)
			nv_fill(x + dp(12), ry, w - dp(24), 1, NV_DIVIDER);
		material_icon(ctx_icon[i], x + dp(14), ry + dp(14), dp(20), NV_ACCENT);
		nv_text(x + dp(46), ry + (rw - 16 * 2) / 2, 2, NV_TEXT,
			ctx_label[i]);
	}
}

/* Known image formats by URL suffix; used to name the saved file. */
static int img_ext_ok(const char *e)
{
	static const char *ext[] = { ".png", ".jpg", ".jpeg", ".gif", ".webp",
				     ".bmp", ".svg", ".avif", ".ico" };
	for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
		if (!strcasecmp(e, ext[i]))
			return 1;
	return 0;
}

/* Sniff the cached bytes so extension-less URLs still get a real suffix. */
static const char *img_sniff_ext(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return ".img";
	unsigned char b[12];
	size_t n = fread(b, 1, sizeof(b), f);
	fclose(f);
	if (n >= 8 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) return ".png";
	if (n >= 3 && b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff) return ".jpg";
	if (n >= 6 && (!memcmp(b, "GIF87a", 6) || !memcmp(b, "GIF89a", 6))) return ".gif";
	if (n >= 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4)) return ".webp";
	if (n >= 2 && b[0] == 'B' && b[1] == 'M') return ".bmp";
	return ".img";
}

/* ---------------- site favicons ---------------- */

#define FAV_MAX 16
struct favicon {
	char url[192];
	unsigned char *px;
	int w, h;
	int state;                 /* 0 unused, 1 decoded, -1 failed */
};
static struct favicon favs[FAV_MAX];
static int fav_next;

static int favicon_url_ok(const char *u)
{
	if (!u || !u[0] || !img_url_safe(u))
		return 0;
	/* Only schemes wget can fetch. data:/blob: icons would need another
	 * decoder, and about:/javascript:/mail/tel are not resources at all. */
	return strncmp(u, "about:", 6) && strncmp(u, "mtt:", 4) &&
	       strncmp(u, "javascript:", 11) && strncmp(u, "mailto:", 7) &&
	       strncmp(u, "tel:", 4) && strncmp(u, "data:", 5) &&
	       strncmp(u, "blob:", 5) && strncmp(u, "file:", 5);
}

/* stb_image cannot open an .ico container. Chrome sites still mostly serve
 * one, and the payload is usually a PNG (or a BMP DIB) — pull that out and
 * hand the bytes to stbi_load_from_memory(). */
static unsigned char *favicon_decode(const char *path, int *w, int *h)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len < 8 || len > 2 * 1024 * 1024) {
		fclose(f);
		return NULL;
	}
	unsigned char *buf = malloc((size_t)len);
	if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) {
		free(buf); fclose(f); return NULL;
	}
	fclose(f);
	int ch = 0;
	unsigned char *img = NULL;
	if (!memcmp(buf, "\x89PNG\r\n\x1a\n", 8)) {
		img = stbi_load_from_memory(buf, (int)len, w, h, &ch, 3);
	} else if (!memcmp(buf, "\x00\x00\x01\x00", 4)) {
		int count = buf[4] | (buf[5] << 8);
		int best = -1, bestarea = 0, best_h = 0;
		unsigned bestoff = 0, bestsz = 0;
		for (int i = 0; i < count && 6 + 16 * i + 16 <= len; i++) {
			const unsigned char *e = buf + 6 + 16 * i;
			int iw = e[0] ? e[0] : 256, ih = e[1] ? e[1] : 256;
			unsigned sz = (unsigned)e[8] | ((unsigned)e[9] << 8) |
				      ((unsigned)e[10] << 16) | ((unsigned)e[11] << 24);
			unsigned off = (unsigned)e[12] | ((unsigned)e[13] << 8) |
				       ((unsigned)e[14] << 16) | ((unsigned)e[15] << 24);
			if (!sz || off + sz > (unsigned)len || iw > 64 || ih > 64)
				continue;
			if (iw * ih > bestarea) {
				bestarea = iw * ih; best = i;
				best_h = ih; bestoff = off; bestsz = sz;
			}
		}
		if (best >= 0) {
			const unsigned char *p = buf + bestoff;
			if (bestsz >= 8 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) {
				img = stbi_load_from_memory(p, (int)bestsz, w, h, &ch, 3);
			} else if (bestsz > 40 && p[0] == 0x28) {
				/* ICO stores a bare DIB. Give it a BMP file header; the
				 * ICO directory height excludes the AND mask that the DIB
				 * height doubles, so restore it before decoding. */
				size_t total = 14 + bestsz;
				unsigned char *bmp = malloc(total);
				if (bmp) {
					memset(bmp, 0, 14);
					bmp[0] = 'B'; bmp[1] = 'M';
					for (int k = 0; k < 4; k++)
						bmp[2 + k] = (unsigned char)(total >> (8 * k));
					bmp[10] = 14;
					memcpy(bmp + 14, p, bestsz);
					for (int k = 0; k < 4; k++)
						bmp[14 + 8 + k] =
							(unsigned char)(best_h >> (8 * k));
					img = stbi_load_from_memory(bmp, (int)total,
								    w, h, &ch, 3);
					free(bmp);
				}
			}
		}
	}
	free(buf);
	return img;
}

static void origin_favicon(const char *u, char *out, size_t cap)
{
	out[0] = 0;
	const char *p = strstr(u, "://");
	if (!p)
		return;
	const char *host = p + 3;
	const char *end = host;
	while (*end && *end != '/' && *end != '?' && *end != '#')
		end++;
	size_t hl = (size_t)(end - host);
	size_t ol = (size_t)(end - u);   /* keep "https://" — a bare host would
	                                 * be resolved as a relative path */
	if (!hl || ol + 13 >= cap)
		return;
	snprintf(out, cap, "%.*s/favicon.ico", (int)ol, u);
}

/* Cache is keyed by ICON url, not by page url. A page that once used the
 * origin /favicon.ico must still pick up a later <link rel=icon> after a
 * fresh parse; keying by page would keep returning the stale fallback. */
static struct favicon *favicon_icon_get(const char *raw)
{
	char u[192];
	if (!raw || !raw[0])
		return NULL;
	if (strstr(raw, "://"))
		snprintf(u, sizeof(u), "%s", raw);
	else
		resolve_url(img_base, raw, u, sizeof(u));
	if (!favicon_url_ok(u))
		return NULL;
	for (int i = 0; i < FAV_MAX; i++)
		if (favs[i].state && !strcmp(favs[i].url, u))
			return favs[i].state == 1 ? &favs[i] : NULL;
	int slot = -1;
	for (int i = 0; i < FAV_MAX; i++)
		if (!favs[i].state) { slot = i; break; }
	if (slot < 0) {
		slot = fav_next++ % FAV_MAX;
		if (favs[slot].px) {
			stbi_image_free(favs[slot].px);
			favs[slot].px = NULL;
		}
	}
	struct favicon *f = &favs[slot];
	memset(f, 0, sizeof(*f));
	snprintf(f->url, sizeof(f->url), "%s", u);
	f->state = -1;

	static int dir_ready;
	if (!dir_ready) {
		(void)system("mkdir -p " FAV_DIR " 2>/dev/null");
		dir_ready = 1;
	}
	char path[192];
	snprintf(path, sizeof(path), FAV_DIR "/%016llx",
		 (unsigned long long)fnv64(u));
	if (access(path, R_OK) != 0) {
		char env[160] = "", proxy[96];
		if (vpn_enabled() && vpn_config(proxy, sizeof(proxy))) {
			if (!strstr(proxy, "://"))
				snprintf(env, sizeof(env),
					 "http_proxy='http://%s' https_proxy='http://%s' ",
					 proxy, proxy);
			else
				snprintf(env, sizeof(env),
					 "http_proxy='%s' https_proxy='%s' ", proxy, proxy);
		}
		char cmd[1024];
		snprintf(cmd, sizeof(cmd),
			 "%swget -q -T 5 -t 1 -O '%s' '%s' 2>/dev/null",
			 env, path, u);
		if (system(cmd) != 0 || access(path, R_OK) != 0)
			return NULL;
	}
	int w = 0, h = 0;
	unsigned char *p = favicon_decode(path, &w, &h);
	if (!p || w < 8 || h < 8 || w > 256 || h > 256) {
		if (p) stbi_image_free(p);
		return NULL;
	}
	f->px = p;
	f->w = w;
	f->h = h;
	f->state = 1;
	return f;
}

/* Chrome-like lookup: the current page uses the best <link rel=icon> chosen
 * by wml.c; every other page (bookmarks, history, tabs) falls back to the
 * origin /favicon.ico because its metadata is no longer in Doc. */
static struct favicon *favicon_for_page(const char *page_url)
{
	char cand[192] = "";
	if (!favicon_url_ok(page_url))
		return NULL;
	if (!strcmp(page_url, cur_url) && doc.favicon[0]) {
		if (strstr(doc.favicon, "://"))
			snprintf(cand, sizeof(cand), "%s", doc.favicon);
		else
			resolve_url(img_base, doc.favicon, cand, sizeof(cand));
	}
	if (!favicon_url_ok(cand))
		origin_favicon(page_url, cand, sizeof(cand));
	if (!favicon_url_ok(cand))
		return NULL;
	return favicon_icon_get(cand);
}

/* Tabs keep their own chosen icon so the tab switcher shows the same face as
 * the toolbar after navigating away. Relative hrefs resolve against the
 * tab's own URL, not whichever page happens to be current. */
static struct favicon *favicon_for_tab(struct tab *t)
{
	char cand[192] = "";
	if (!t)
		return NULL;
	if (t->favicon[0]) {
		if (strstr(t->favicon, "://"))
			snprintf(cand, sizeof(cand), "%s", t->favicon);
		else
			resolve_url(t->url, t->favicon, cand, sizeof(cand));
		if (favicon_url_ok(cand))
			return favicon_icon_get(cand);
	}
	if (!favicon_url_ok(t->url))
		return NULL;
	origin_favicon(t->url, cand, sizeof(cand));
	if (!favicon_url_ok(cand))
		return NULL;
	return favicon_icon_get(cand);
}

static void favicon_draw(struct favicon *f, int x, int y, int size)
{
	if (!f || f->state != 1 || size < 4)
		return;
	nv_blit_rgb(x, y, size, size, f->px, f->w, f->h, 0, 0, W(), H());
}

/* Copy the long-pressed image to the OS clipboard: remote images as a URI
 * entry (pasteable into text fields, and Files can download them later),
 * local file:// images as an image-file entry. */
static void ctx_copy_image(void)
{
	int ii = ctx_img;
	ctx_close();
	if (ii < 0 || ii >= doc.nimages)
		return;
	const char *u = doc.images[ii].url;
	if (!u[0] || !strncmp(u, "javascript:", 11)) {
		toast("Không thể sao chép hình ảnh");
		return;
	}
	if (!strncmp(u, "data:", 5)) {
		if (nv_clip_add_uri(u) == 0)
			toast("Đã sao chép ảnh");
		else
			toast("Không thể sao chép hình ảnh");
		return;
	}
	char absu[512];
	if (strstr(u, "://"))
		snprintf(absu, sizeof(absu), "%s", u);
	else
		resolve_url(img_base, u, absu, sizeof(absu));
	if (!strncmp(absu, "file://", 7)) {
		if (nv_clip_add_file(absu + 7) == 0)
			toast("Đã sao chép ảnh");
		else
			toast("Không thể sao chép hình ảnh");
		return;
	}
	if (nv_clip_add_uri(absu) == 0)
		toast("Đã sao chép ảnh");
	else
		toast("Không thể sao chép hình ảnh");
}

static void ctx_save_image(void)
{
	int ii = ctx_img;
	ctx_close();
	if (ii < 0 || ii >= doc.nimages)
		return;
	const char *u = doc.images[ii].url;
	if (!u[0] || !strncmp(u, "data:", 5) || !strncmp(u, "javascript:", 11)) {
		toast("Không thể tải hình ảnh");
		return;
	}
	char absu[512];
	if (strstr(u, "://"))
		snprintf(absu, sizeof(absu), "%s", u);
	else
		resolve_url(img_base, u, absu, sizeof(absu));
	if (!img_url_safe(absu)) {
		toast("Không thể tải hình ảnh");
		return;
	}

	char src[512];
	int is_file = !strncmp(absu, "file://", 7);
	if (is_file)
		snprintf(src, sizeof(src), "%s", absu + 7);
	else
		snprintf(src, sizeof(src), IMG_DIR "/%016llx",
			 (unsigned long long)fnv64(absu));
	if (access(src, R_OK) != 0) {
		char env[160] = "", proxy[96];
		if (vpn_enabled() && vpn_config(proxy, sizeof(proxy))) {
			if (!strstr(proxy, "://"))
				snprintf(env, sizeof(env),
					 "http_proxy='http://%s' https_proxy='http://%s' ",
					 proxy, proxy);
			else
				snprintf(env, sizeof(env),
					 "http_proxy='%s' https_proxy='%s' ", proxy, proxy);
		}
		char cmd[1280];
		snprintf(cmd, sizeof(cmd),
			 "%swget -q -T 8 -t 1 -O '%s' '%s' 2>/dev/null",
			 env, src, absu);
		if (system(cmd) != 0 || access(src, R_OK) != 0) {
			toast("Không thể tải hình ảnh");
			return;
		}
	}

	/* Build a safe file name from the last URL segment. */
	char name[96] = "image";
	const char *base = strrchr(absu, '/');
	if (base && base[1])
		base++;
	else
		base = "image";
	size_t n = 0;
	for (const char *p = *base ? base : "image"; *p && n < sizeof(name) - 16; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '?' || c == '#') break;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')
			name[n++] = (char)c;
	}
	name[n] = 0;
	const char *dot = strrchr(name, '.');
	if (!dot || !img_ext_ok(dot)) {
		size_t l = strlen(name);
		const char *e = img_sniff_ext(src);
		if (l + strlen(e) >= sizeof(name))
			name[sizeof(name) - strlen(e) - 1] = 0;
		strcat(name, e);
	}
	(void)system("mkdir -p " DL_DIR " 2>/dev/null");
	char dest[192];
	for (int k = 0; k < 100; k++) {
		if (k)
			snprintf(dest, sizeof(dest), DL_DIR "/%d-%s", k, name);
		else
			snprintf(dest, sizeof(dest), DL_DIR "/%s", name);
		if (access(dest, F_OK) != 0)
			break;
	}
	char cmd[512];
	snprintf(cmd, sizeof(cmd), "cp '%s' '%s' 2>/dev/null", src, dest);
	if (system(cmd) == 0)
		toast("Đã tải hình ảnh");
	else
		toast("Không thể tải hình ảnh");
}

/* ---------------- URL helpers ---------------- */

static int url_is_direct(const char *in)
{
	if (!strncmp(in, "http://", 7) || !strncmp(in, "https://", 8) ||
	    !strncmp(in, "about:", 6) || !strncmp(in, "mtt:", 4) ||
	    !strncmp(in, "file://", 7) || !strncmp(in, "localhost", 9))
		return 1;
	for (const char *p = in; *p; p++) {
		if (*p == ' ' || *p == '\t')
			return 0;
		if (*p == '/')
			return 0;
		if (*p == '.')
			return 1;
	}
	return 0;
}

static void url_encode(const char *in, char *out, int len)
{
	static const char hex[] = "0123456789ABCDEF";
	int o = 0;
	for (const unsigned char *p = (const unsigned char *)in;
	     *p && o < len - 4; p++) {
		if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~')
			out[o++] = *p;
		else if (*p == ' ')
			out[o++] = '+';
		else {
			out[o++] = '%';
			out[o++] = hex[*p >> 4];
			out[o++] = hex[*p & 15];
		}
	}
	out[o] = 0;
}

static void title_from_url(const char *url, char *out, int len)
{
	const char *p = strstr(url, "://");
	p = p ? p + 3 : url;
	const char *e = p;
	while (*e && *e != '/' && *e != '?' && *e != '#')
		e++;
	if (e == p)
		snprintf(out, len, "New tab");
	else
		snprintf(out, len, "%.*s", (int)(e - p), p);
}

/* ---------------- tabs and navigation ---------------- */

enum { NAV_PUSH, NAV_BACK, NAV_FWD, NAV_RESTORE, NAV_RELOAD };

static void stack_push(char (*st)[192], int *n, const char *url)
{
	if (*n == MAX_STEPS) {
		memmove(st[0], st[1], sizeof(st[0]) * (MAX_STEPS - 1));
		(*n)--;
	}
	snprintf(st[(*n)++], sizeof(st[0]), "%s", url);
}

static void tab_save(void)
{
	tabs[cur_tab].off = scroll;
	if (page_title_txt[0])
		snprintf(tabs[cur_tab].title, sizeof(tabs[0].title), "%s",
			 page_title_txt);
}

static void tab_reset(void)
{
	struct tab *t = &tabs[cur_tab];
	memset(t, 0, sizeof(*t));
	snprintf(t->url, sizeof(t->url), "about:newtab");
	snprintf(cur_url, sizeof(cur_url), "about:newtab");
	page_title_txt[0] = 0;
	js_page_close();
	doc.nlines = 0;
	page_h = 0;
	scroll = 0;
	view = V_HOME;
	menu_open = 0;
	editing = 0;
}

static void tab_new(void)
{
	if (ntabs >= MAX_TABS) {
		toast("Tab limit reached");
		return;
	}
	tab_save();
	cur_tab = ntabs++;
	tab_reset();
}

/* Background tab: the link is loaded when the user switches to it. */
static void tab_open_bg(const char *url, int incognito, int group)
{
	if (ntabs >= MAX_TABS) {
		toast("Tab limit reached");
		return;
	}
	if (!url[0])
		return;
	tab_save();
	struct tab *t = &tabs[ntabs++];
	memset(t, 0, sizeof(*t));
	snprintf(t->url, sizeof(t->url), "%s", url);
	t->incognito = incognito;
	t->group = group;
	toast(incognito ? "Đã mở trong thẻ ẩn danh" :
	      group ? "Đã mở trong nhóm thẻ mới" : "Đã mở trong thẻ mới");
}

static void tab_switch(int i)
{
	if (i < 0 || i >= ntabs)
		return;
	if (i == cur_tab) {
		view = !strncmp(tabs[i].url, "about:", 6) ? V_HOME : V_PAGE;
		return;
	}
	tab_save();
	cur_tab = i;
	scroll = tabs[i].off;
	if (!strncmp(tabs[i].url, "about:", 6)) {
		struct tab *t = &tabs[i];
		snprintf(cur_url, sizeof(cur_url), "%s", t->url);
		page_title_txt[0] = 0;
		js_page_close();
		doc.nlines = 0;
		page_h = 0;
		view = V_HOME;
		return;
	}
	navigate(tabs[i].url, NAV_RESTORE);
}

static void tab_close(int i)
{
	if (i < 0 || i >= ntabs)
		return;
	if (ntabs == 1) {
		tab_reset();
		return;
	}
	int cur = cur_tab;
	memmove(&tabs[i], &tabs[i + 1], sizeof(tabs[0]) * (ntabs - i - 1));
	ntabs--;
	if (i < cur) {
		cur_tab = cur - 1;
	} else if (i == cur) {
		cur_tab = i < ntabs ? i : ntabs - 1;
		scroll = tabs[cur_tab].off;
		if (!strncmp(tabs[cur_tab].url, "about:", 6)) {
			snprintf(cur_url, sizeof(cur_url), "%s", tabs[cur_tab].url);
			js_page_close();
			doc.nlines = 0;
			page_h = 0;
			view = V_HOME;
		} else {
			navigate(tabs[cur_tab].url, NAV_RESTORE);
		}
	}
}

/* fetch with cache; force = ignore a fresh cached copy. 0 = failed. */
static int fetch_url(const char *url, int force, char *buf, int cap)
{
	/* the URL is passed to wget wrapped in single quotes */
	if (strchr(url, '\'')) {
		toast("Unsupported URL");
		return 0;
	}
	long when = 0;
	int cached = cache_read(url, buf, cap, &when);
	long age = (long)time(NULL) - when;
	if (!force && cached > 0 && when > 0 && age >= 0 &&
	    age < CACHE_FRESH) {
		page_cached = 1;
		return cached;
	}
	page_cached = 0;
	char proxy[96], env[160] = "";
	if (vpn_enabled() && vpn_config(proxy, sizeof(proxy))) {
		if (!strstr(proxy, "://"))
			snprintf(env, sizeof(env),
				 "http_proxy='http://%s' https_proxy='http://%s' ",
				 proxy, proxy);
		else
			snprintf(env, sizeof(env),
				 "http_proxy='%s' https_proxy='%s' ", proxy, proxy);
	}
	char cmd[1024];
	snprintf(cmd, sizeof(cmd),
		 "%swget -q -T 20 -U 'Mozilla/5.0 (Linux; NovaLinux) "
		 "NovaBrowser/2.0' -O /tmp/nova-browser.html '%s' 2>/dev/null",
		 env, url);
	int rc = system(cmd);
	FILE *f = fopen("/tmp/nova-browser.html", "rb");
	int n = f ? (int)fread(buf, 1, cap - 1, f) : 0;
	if (f)
		fclose(f);
	if (rc == 0 && n > 0) {
		buf[n] = 0;
		cache_put(url, buf, n);
		return n;
	}
	if (cached > 0) {          /* offline: fall back to the stale copy */
		page_cached = 1;
		toast("Offline: cached copy");
		return cached;
	}
	return 0;
}

static void navigate(const char *url_in, int how)
{
	ctx_close();
	char url[192];
	if (!url_is_direct(url_in)) {
		char q[192];
		url_encode(url_in, q, sizeof(q));
		snprintf(url, sizeof(url),
			 "https://duckduckgo.com/html/?q=%s", q);
	} else {
		normalize_url(url_in, url, sizeof(url));
	}

	if (!strncmp(url, "about:", 6) || !strncmp(url, "mtt:", 4)) {
		js_page_close();
		doc.nlines = 0;
		page_h = 0;
		scroll = 0;
		snprintf(cur_url, sizeof(cur_url), "%s", url);
		view = V_HOME;
		menu_open = 0;
		editing = 0;
		return;
	}

	struct tab *t = &tabs[cur_tab];
	t->favicon[0] = 0;
	if (how == NAV_BACK) {
		if (t->nb == 0)
			return;
		stack_push(t->fwd, &t->nf, t->url);
		snprintf(url, sizeof(url), "%s", t->back[--t->nb]);
	} else if (how == NAV_FWD) {
		if (t->nf == 0)
			return;
		stack_push(t->back, &t->nb, t->url);
		snprintf(url, sizeof(url), "%s", t->fwd[--t->nf]);
	} else if (how == NAV_PUSH) {
		if (strncmp(t->url, "about:", 6) && strcmp(t->url, url))
			stack_push(t->back, &t->nb, t->url);
		t->nf = 0;
	}

	int restore_off = how == NAV_RESTORE ? t->off :
			  how == NAV_RELOAD ? scroll : 0;
	if (how != NAV_RESTORE && how != NAV_RELOAD &&
	    !tabs[cur_tab].incognito)
		history_add(url);

	snprintf(t->url, sizeof(t->url), "%s", url);
	snprintf(cur_url, sizeof(cur_url), "%s", url);
	snprintf(img_base, sizeof(img_base), "%s", url);
	js_page_close();
	view = V_PAGE;
	menu_open = 0;
	editing = 0;
	page_title_txt[0] = 0;
	doc.nlines = 0;
	page_h = 0;
	scroll = restore_off;
	draw();                    /* loading frame while wget runs */

	static char html[2097152];
	int n = fetch_url(url, how == NAV_RELOAD, html, sizeof(html));
	if (n <= 0) {
		const char *msg =
			"<html><title>Error</title><body><h1>Cannot load page</h1>"
			"<p>Check Wi-Fi (Settings &gt; Wi-Fi) or the URL.</p>"
			"</body></html>";
		parse_page(msg, strlen(msg));
	} else if (js_page_load(html, n, url)) {
		render_js_dom();
	} else {
		static char clean[2097152];
		int cn = sanitize_html(html, clean, sizeof(clean));
		parse_page(clean, (size_t)cn);
		if (doc.og_title[0])
			snprintf(page_title_txt, sizeof(page_title_txt), "%.63s",
				 doc.og_title);
		else if (doc.title[0])
			snprintf(page_title_txt, sizeof(page_title_txt), "%s",
				 doc.title);
	}
	if (doc.favicon[0])
		snprintf(t->favicon, sizeof(t->favicon), "%s", doc.favicon);
	if (!page_title_txt[0])
		title_from_url(url, page_title_txt, sizeof(page_title_txt));
	snprintf(t->title, sizeof(t->title), "%s", page_title_txt);
	history_set_title(url, page_title_txt);
	scroll = restore_off;
	scroll_clamp();
}

static void load_url(const char *url_in)
{
	navigate(url_in, NAV_PUSH);
}

/* ---------------- keyboard ---------------- */

/* Keyboard geometry and Telex come from nova-kb.c, so the browser types
 * with exactly the same key grid as the launcher. */
static void kb_geo(struct kb_geo *g)
{
	kb_layout(kb_page, dp(24), 1, g);
}

static void draw_keyboard(void)
{
	struct kb_geo g;
	kb_geo(&g);
	if (kb_clip_open) {
		kb_clip_draw(&g, kb_clip_offset);
		return;
	}
	nv_fill(0, g.y, W(), g.h, NV_BG);
	kb_draw_toolbar(&g, NULL);
	kb_draw(&g, kb_page, kb_shift, kb_vi, NULL);
}

static void text_add(char c)
{
	if (sel_on && sel_field && sel_b > sel_a) {
		nv_clip_sel_replace(url_edit, &url_len, sizeof(url_edit),
				    sel_a, sel_b, NULL);
		sel_clear();
	}
	if (url_len < (int)sizeof(url_edit) - 1) {
		url_edit[url_len++] = c;
		url_edit[url_len] = 0;
	}
}

static void kb_save_vi(void)
{
	FILE *f = fopen("/opt/state/kb_vi", "w");
	if (!f)
		return;
	fprintf(f, "%d\n", kb_vi);
	fclose(f);
}

static void kb_tap(int x, int y)
{
	struct kb_geo g;
	kb_geo(&g);
	if (kb_clip_open) {
		int rows = kb_clip_rows(&g);
		int r = kb_clip_tap(&g, kb_clip_offset, x, y);
		if (r >= 0) {
			char payload[4096];
			if (kb_clip_payload(r, payload, sizeof(payload)) == 0) {
				kb_telex_end(&tl);
				for (const char *p = payload; *p; p++)
					text_add(*p);
			}
			kb_clip_open = 0;
		} else if (r == KB_CLIP_PREV) {
			kb_clip_offset = kb_clip_offset > rows
				? kb_clip_offset - rows : 0;
		} else if (r == KB_CLIP_NEXT) {
			if (kb_clip_offset + rows < kb_clip_total())
				kb_clip_offset += rows;
		} else if (r == KB_CLIP_CLOSE) {
			kb_clip_open = 0;
		} else if (r == KB_CLIP_SELALL) {
			/* URL bar is append-only (caret == end); the page-
			 * content selection ops below are untouched.  Keep
			 * the panel open so Copy / Cut / Paste follow. */
			kb_telex_end(&tl);
			kb_edit_apply(r, url_edit, &url_len, sizeof(url_edit),
				      &url_len, &kb_sel_all);
		} else if (r == KB_CLIP_COPY || r == KB_CLIP_CUT ||
			   r == KB_CLIP_PASTE) {
			kb_telex_end(&tl);
			kb_edit_apply(r, url_edit, &url_len, sizeof(url_edit),
				      &url_len, &kb_sel_all);
			kb_clip_open = 0;
		}
		return;
	}
	if (kb_panel_tap(&g, x, y)) {
		char ins[768];
		while (kb_panel_take_text(ins, sizeof(ins))) {
			kb_telex_end(&tl);
			for (const char *p = ins; *p; p++)
				text_add(*p);
		}
		return;
	}
	int tool = kb_tool_hit(&g, x, y);
	if (tool >= 0) {
		if (tool == 5) {
			kb_clip_open = 1;
			kb_clip_offset = 0;
		} else if (tool == 6) {
			int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
			if (vr < 0)
				toast("Thiếu nova-kb-voice hoặc không mở được mic");
			else if (vr == 1)
				toast("Đang nghe… chạm mic để dừng");
		}
		return;
	}
	const struct kb_key *k = kb_hit(&g, kb_page, x, y);
	if (!k)
		return;
	switch (k->code) {
	case K_CHAR: {
		char lb[2] = { k->label[0], 0 };
		if (lb[0] >= 'a' && lb[0] <= 'z' && kb_shift) {
			lb[0] -= 32;
			kb_shift = 0;
		}
		/* The address bar is typed raw: Telex would mangle URLs.  The VI
		 * key still toggles the shared state used by text fields. */
		kb_telex_end(&tl);
		text_add(lb[0]);
		break;
	}
	case K_SHIFT:
		kb_shift = !kb_shift;
		break;
	case K_BACK:
		if (sel_on && sel_field && sel_b > sel_a) {
			nv_clip_sel_replace(url_edit, &url_len, sizeof(url_edit),
					    sel_a, sel_b, NULL);
			sel_clear();
		} else {
			kb_telex_backspace(&tl, url_edit, &url_len, (int)sizeof(url_edit));
		}
		break;
	case K_PAGE:
		kb_page = !kb_page;
		break;
	case K_LANG:
		kb_vi = !kb_vi;
		kb_save_vi();
		kb_telex_end(&tl);
		toast(kb_vi ? "Telex: Vietnamese on" : "Telex: Vietnamese off");
		break;
	case K_SPACE:
		kb_telex_end(&tl);
		text_add(' ');
		break;
	case K_ENTER:
		kb_telex_end(&tl);
		editing = 0;
		load_url(url_edit);
		break;
	case K_GLOBE:
		toast("Only English is available");
		break;
	case K_EMOJI:
		toast("No emoji font");
		break;
	}
}

/* ---------------- navigation bar ---------------- */

struct nav_geo {
	int y, h, item;
};

static void nav_geo(struct nav_geo *g)
{
	g->h = dp(52);
	g->y = H() - dp(24) - g->h;
	g->item = W() / 5;
}

static void draw_nav(void)
{
	struct nav_geo g;
	nav_geo(&g);
	nv_fill(0, g.y, W(), g.h, NV_PANEL);
	nv_fill(0, g.y, W(), dp(1), NV_DIVIDER);
	static const char *labels[5] = { "Home", "Saved", "", "Tabs", "Menu" };
	static const char *glyphs[5] = { "home", "bookmark", "add", "tabs",
					 "more_vert" };
	for (int i = 0; i < 5; i++) {
		int cx = g.item / 2 + i * g.item;
		int active = (i == 0 && view == V_HOME) ||
			     (i == 1 && view == V_LIST && list_kind == 0) ||
			     (i == 3 && view == V_LIST && list_kind == 2);
		if (i == 2) {
			/* New tab: the one raised target in the bar. */
			disc(cx, g.y + dp(23), dp(20), NV_ACCENT);
			material_icon("add", cx - dp(9), g.y + dp(23) - dp(9),
				      dp(18), NV_ON_ACCENT);
			continue;
		}
		uint32_t col = active ? NV_ACCENT : NV_DIM;
		int ph = dp(24);
		int py = g.y + dp(4);
		if (active)
			rrect(cx - dp(27), py, dp(54), ph, ph / 2, NV_ACCENT_SOFT);
		int icy = py + ph / 2;
		material_icon(glyphs[i], cx - dp(9), icy - dp(9), dp(18), col);
		if (i == 3 && ntabs > 1) {
			char b[12];
			snprintf(b, sizeof(b), "%d", ntabs);
			int bw = nv_textw(1, b) + dp(8);
			rrect(cx + dp(6), icy - dp(10), bw, dp(14), dp(7), NV_TEXT);
			nv_text(cx + dp(6) + (bw - nv_textw(1, b)) / 2,
				icy - dp(10) + dp(2), 1, NV_PANEL, b);
		}
		int tw = nv_textw(2, labels[i]);
		nv_text(cx - tw / 2, g.y + dp(32), 2, col, labels[i]);
	}
}

/* ---------------- start page ---------------- */

struct home_geo {
	int search_y, search_h;
	int chips_y, chip_h;
	int greet_y;
	int grid_title_y;
	int grid_y, tile, gap, row_pitch, icon;
	int recent_title_y, recent_y, recent_row;
};

/* One stack, top to bottom, on the same 8 dp rhythm the file manager uses.
 * Every band is derived from the one above it, so the page reflows instead
 * of needing a hand-tuned offset per element. */
static void home_geo(struct home_geo *g)
{
	int t = sbh;
	g->search_y = t + dp(8);
	g->search_h = dp(44);
	g->chips_y = g->search_y + g->search_h + dp(10);
	g->chip_h = dp(32);
	g->greet_y = g->chips_y + g->chip_h + dp(16);
	g->grid_title_y = g->greet_y + 16 * 4 + dp(10) + dp(12);
	g->grid_y = g->grid_title_y + dp(28) + dp(4);
	g->gap = dp(12);
	g->tile = (W() - 2 * margin - 3 * g->gap) / 4;
	g->icon = dp(56);
	g->row_pitch = g->icon + dp(8) + dp(20) + dp(12);
	g->recent_title_y = g->grid_y + 2 * g->row_pitch + dp(16);
	g->recent_y = g->recent_title_y + dp(28) + dp(4);
	g->recent_row = dp(56);
}

static void sect_head(const char *label, int y, const char *action)
{
	nv_text(margin, y + (dp(28) - 16 * 2) / 2, 2, NV_FAINT, label);
	if (action)
		nv_text_right(W() - margin, y + (dp(28) - 16 * 2) / 2, 2,
			      NV_ACCENT, action);
}

/* Brand colour in a 56 dp squircle. The hue stays the site's own; only the
 * label under it takes a theme role, so the grid works in both themes. */
static void draw_shortcut(int x, int y, int cell, const char *name, uint32_t col,
			  const char *url)
{
	int ic = dp(56);
	int ix = x + (cell - ic) / 2;
	rrect(ix, y, ic, ic, dp(16), col);
	struct favicon *f = favicon_for_page(url);
	if (f) {
		int fs = dp(40);
		favicon_draw(f, ix + (ic - fs) / 2, y + (ic - fs) / 2, fs);
	} else {
		char l[2] = { name[0], 0 };
		if (l[0] >= 'a' && l[0] <= 'z') l[0] -= 32;
		txtc(ix, y, ic, ic, 4, 0xffffff, l);
	}
	char nm[24];
	trunc_txt(nm, sizeof(nm), name, cell - dp(4), 2);
	txtc(x, y + ic + dp(8), cell, dp(20), 2, NV_DIM, nm);
}

static void draw_home_view(void)
{
	struct home_geo g;
	home_geo(&g);
	int w = W() - 2 * margin;

	/* One field. The screen used to stack a search pill on top of a
	 * gradient-ringed "ask AI" field, both of which opened the same
	 * keyboard. */
	int sh = g.search_h;
	rrect(margin, g.search_y, w, sh, sh / 2, NV_PANEL);
	nv_rrect_outline(margin, g.search_y, w, sh, sh / 2, 1, NV_BORDER);
	material_icon("search", margin + dp(14), g.search_y + (sh - dp(20)) / 2,
		      dp(20), NV_DIM);
	nv_text(margin + dp(44), g.search_y + (sh - 48) / 2, 3, NV_FAINT,
		"Search or type a web address");
	material_icon("mic", W() - margin - dp(34), g.search_y + (sh - dp(20)) / 2,
		      dp(20), NV_DIM);

	/* Destinations as a segmented row: the same control the file manager
	 * uses for its type filter, so the two apps share one pattern. */
	static const char *chips[4] = { "Explore", "News", "Saved", "Tabs" };
	int sw = (w - dp(4)) / 4;
	rrect(margin, g.chips_y, w, g.chip_h, g.chip_h / 2, NV_PANEL3);
	for (int i = 0; i < 4; i++) {
		int cx = margin + dp(2) + i * sw;
		if (i == 0)
			rrect(cx, g.chips_y + dp(2), sw, g.chip_h - dp(4),
			      (g.chip_h - dp(4)) / 2, NV_PANEL);
		char l[16];
		trunc_txt(l, sizeof(l), chips[i], sw - dp(8), 2);
		txtc(cx, g.chips_y, sw, g.chip_h, 2,
		     i == 0 ? NV_TEXT : NV_DIM, l);
	}

	/* Greeting, with the date as a quiet second line rather than a pill
	 * that reads like a filter chip. */
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	const char *hello = tm.tm_hour < 12 ? "Good morning" :
			    tm.tm_hour < 18 ? "Good afternoon" : "Good evening";
	nv_text(margin, g.greet_y, 4, NV_TEXT, hello);
	static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
				    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
	char dl[64];
	snprintf(dl, sizeof(dl), "NovaLinux  %02d %s", tm.tm_mday, mo[tm.tm_mon]);
	nv_text(margin, g.greet_y + 16 * 4 + dp(12), 2, NV_FAINT, dl);

	sect_head("Frequently visited", g.grid_title_y, NULL);
	for (int i = 0; i < 8; i++) {
		int col = i % 4, row = i / 4;
		int x = margin + col * (g.tile + g.gap);
		int y = g.grid_y + row * g.row_pitch;
		if (i < nbmarks && i < 7) {
			draw_shortcut(x, y, g.tile, bmarks[i].name, bmarks[i].col,
				      bmarks[i].url);
		} else if (i == 7) {
			int ix = x + (g.tile - g.icon) / 2;
			rrect(ix, y, g.icon, g.icon, dp(16), NV_PANEL2);
			material_icon("add", ix + (g.icon - dp(20)) / 2,
				      y + (g.icon - dp(20)) / 2, dp(20), NV_DIM);
			txtc(x, y + g.icon + dp(8), g.tile, dp(20), 2, NV_DIM,
			     "More");
		}
	}

	sect_head("Recent pages", g.recent_title_y, "See all");
	int n = nvisits < 3 ? nvisits : 3;
	if (n == 0) {
		nv_text(margin, g.recent_y, 2, NV_FAINT, "No recent pages yet");
		return;
	}
	/* A joined list, like the file rows: the old horizontal cards cut the
	 * third one off at the screen edge and showed nothing but a glyph. */
	panel_fill(margin, w, g.recent_y, g.recent_y + n * g.recent_row,
		   dp(12), dp(12), NV_PANEL);
	for (int i = 0; i < n; i++) {
		struct visit *v = &visits[nvisits - 1 - i];
		int y = g.recent_y + i * g.recent_row;
		int ts = dp(36);
		int ty = y + (g.recent_row - ts) / 2;
		rrect(margin + dp(16), ty, ts, ts, dp(8), NV_PANEL2);
		struct favicon *fv = favicon_for_page(v->url);
		if (fv)
			favicon_draw(fv, margin + dp(20), ty + dp(4), ts - dp(8));
		else
			material_icon("history", margin + dp(16) + (ts - dp(18)) / 2,
				      ty + (ts - dp(18)) / 2, dp(18), NV_DIM);
		int lx = margin + dp(16) + ts + dp(16);
		int rw = W() - margin - dp(16) - lx;
		char ttl[96], host[96];
		trunc_txt(ttl, sizeof(ttl), v->title[0] ? v->title : v->url, rw, 3);
		int ny = y + (g.recent_row - (16 * 3 + dp(4) + 16 * 2)) / 2;
		nv_text(lx, ny, 3, NV_TEXT, ttl);
		const char *hs = strstr(v->url, "://");
		snprintf(host, sizeof(host), "%s", hs ? hs + 3 : v->url);
		char *sl = strchr(host, '/');
		if (sl)
			*sl = 0;
		char h2[96];
		trunc_txt(h2, sizeof(h2), host, rw, 2);
		nv_text(lx, ny + 16 * 3 + dp(4), 2, NV_DIM, h2);
		if (i + 1 < n)
			nv_fill(lx, y + g.recent_row - dp(1), rw, dp(1), NV_DIVIDER);
	}
}

/* ---------------- page and list views ---------------- */

/* Chrome-style toolbar: back, forward, address pill (lock + reload), tabs, menu */
#define TB_H 48
static void tb_geo(struct tb_geo *g)
{
	g->y = sbh;
	g->h = dp(TB_H);
	g->cy = g->y + g->h / 2;
	g->pill_x = dp(92);
	g->pill_w = W() - 2 * dp(92);
	g->pill_h = dp(36);
	g->pill_y = g->y + (g->h - g->pill_h) / 2;
	g->rel_x = g->pill_x + g->pill_w - dp(24);
}

/* Chrome-style address: host in the primary ink, path muted. */
static void draw_address(int x, int y, int maxw, const char *text)
{
	char tr[200];
	trunc_txt(tr, sizeof(tr), text, maxw, 2);
	const char *slash = strchr(tr, '/');
	if (!slash || editing) {
		nv_text(x, y, 2, editing ? NV_TEXT : NV_DIM, tr);
		return;
	}
	int hostw = (int)(slash - tr);
	char host[200];
	memcpy(host, tr, (size_t)hostw);
	host[hostw] = 0;
	nv_text(x, y, 2, NV_TEXT, host);
	nv_text(x + nv_textw(2, host), y, 2, NV_DIM, slash);
}

static void draw_title_bar(void)
{
	struct tb_geo g;
	tb_geo(&g);
	uint32_t tbar = NV_PANEL;
	if (doc.theme_color[0] && strlen(doc.theme_color) == 7 &&
	    doc.theme_color[0] == '#') {
		char hx[8];
		memcpy(hx, doc.theme_color + 1, 6);
		hx[6] = 0;
		uint32_t tc = (uint32_t)strtoul(hx, NULL, 16);
		tbar = nv_mix(NV_PANEL, 0xff000000u | tc, 14);
	}
	nv_fill(0, g.y, W(), g.h, tbar);
	nv_fill(0, g.y + g.h - dp(1), W(), dp(1), NV_DIVIDER);
	struct tab *t = &tabs[cur_tab];
	material_icon("arrow_back", dp(14), g.cy - dp(10), dp(20),
		      t->nb ? NV_TEXT : NV_FAINT);
	material_icon("arrow_forward", dp(58), g.cy - dp(10), dp(20),
		      t->nf ? NV_TEXT : NV_FAINT);

	int rr = g.pill_h / 2;
	rrect(g.pill_x, g.pill_y, g.pill_w, g.pill_h, rr, NV_PANEL2);
	nv_rrect_outline(g.pill_x, g.pill_y, g.pill_w, g.pill_h, rr, 1,
			 editing ? NV_ACCENT : NV_BORDER);
	int secure = !strncmp(cur_url, "https://", 8);
	int tx = g.pill_x + dp(34);
	if (!editing) {
		int iy = g.pill_y + (g.pill_h - dp(18)) / 2;
		material_icon(secure ? "lock" : "public", g.pill_x + dp(10),
			      iy, dp(18), secure ? NV_DONE : NV_WARN);
		int ix = g.pill_x + dp(28);
		struct favicon *fv = favicon_for_tab(t);
		if (fv) {
			favicon_draw(fv, ix, iy, dp(18));
			ix += dp(22);
			tx += dp(22);
		}
		if (t->incognito) {
			material_icon("visibility_off", ix, iy, dp(18), NV_ACCENT);
			tx += dp(22);
		}
	}
	char shown[200];
	if (editing) {
		if (sel_on && sel_field && sel_b > sel_a) {
			int sx = tx + text_span_px(url_edit, 0, (size_t)sel_a, 2);
			int ex = tx + text_span_px(url_edit, 0, (size_t)sel_b, 2);
			if (ex - sx < dp(6)) ex = sx + dp(6);
			nv_fill(sx, g.pill_y + dp(8), ex - sx,
				g.pill_h - dp(16), NV_ACCENT_SOFT);
		}
		snprintf(shown, sizeof(shown), "%s%s", url_edit,
			 (sel_on && sel_field) ? "" : "_");
	} else {
		const char *u = cur_url;
		if (!strncmp(u, "https://", 8)) u += 8;
		else if (!strncmp(u, "http://", 7)) u += 7;
		snprintf(shown, sizeof(shown), "%s", u);
	}
	draw_address(tx, g.pill_y + (g.pill_h - 32) / 2,
		     g.pill_w - (tx - g.pill_x) - dp(40), shown);
	if (sel_on && sel_field)
		draw_sel_handles();
	if (!editing)
		material_icon("refresh", g.rel_x - dp(9),
			      g.pill_y + (g.pill_h - dp(18)) / 2, dp(18), NV_DIM);

	int tabs_x = W() - dp(92);
	material_icon("tabs", tabs_x + dp(2), g.cy - dp(10), dp(20), NV_DIM);
	char cnt[8];
	snprintf(cnt, sizeof(cnt), "%d", ntabs);
	int cw = nv_textw(1, cnt) + dp(10);
	rrect(tabs_x + dp(22), g.cy - dp(8), cw, dp(16), dp(8), NV_ACCENT_SOFT);
	nv_text(tabs_x + dp(22) + (cw - nv_textw(1, cnt)) / 2, g.cy - dp(8) + dp(3),
		1, NV_ACCENT, cnt);
	material_icon("more_vert", W() - dp(34), g.cy - dp(10), dp(20), NV_TEXT);
}

static void draw_list_bar(void)
{
	nv_fill(0, sbh, W(), dp(56), NV_PANEL);
	nv_fill(0, sbh + dp(56) - dp(1), W(), dp(1), NV_DIVIDER);
	material_icon("arrow_back", dp(10), sbh + dp(14), dp(20), NV_TEXT);
	const char *t = list_kind == 0 ? "Bookmarks" :
			list_kind == 1 ? "History" : "Tabs";
	nv_text(margin + dp(28), sbh + (dp(56) - 64) / 2, 4, NV_TEXT, t);
	if (list_kind == 1)
		nv_text_right(W() - margin, sbh + (dp(56) - 40) / 2, 2,
			      NV_DANGER, "Clear");
	else if (list_kind == 2)
		nv_text_right(W() - margin, sbh + (dp(56) - 40) / 2, 2,
			      NV_ACCENT, "+ New");
}

static int content_y(void)
{
	if (view == V_LIST)
		return sbh + dp(56) + dp(8);
	return sbh + dp(TB_H) + dp(8);
}

static int content_bottom(void)
{
	if (editing) {
		struct kb_geo g;
		kb_geo(&g);
		return g.y;
	}
	if (view == V_PAGE)
		return H() - nv_gesture_strip_height();
	struct nav_geo ng;
	nav_geo(&ng);
	return ng.y;
}

static void draw_page(void)
{
	int top = content_y();
	int bottom = content_bottom();
	if (doc.nlines == 0) {
		nv_text_center(top + dp(40), 3, NV_DIM, "Loading...");
		return;
	}
	scroll_clamp();
	int base = top - scroll;
	int i = 0;
	while (i < doc.nlines &&
	       base + line_y[i] + line_height(doc.lines[i].style) <= top)
		i++;
	for (; i < doc.nlines; i++) {
		struct Line *ln = &doc.lines[i];
		int st = ln->style;
		int s = style_scale(st);
		int h = line_h_at(i);
		int y = base + line_y[i];
		if (y >= bottom)
			break;
		if (ln->image >= 0) {
			int dw, dh, dx;
			if (img_geom(ln->image, &dw, &dh, &dx) > 0) {
				nv_blit_rgb(dx, y + IMG_VPAD, dw, dh,
					    img_px[ln->image], img_w[ln->image],
					    img_h[ln->image], margin, top,
					    W() - 2 * margin, bottom - top);
				continue;
			}
		}
		if (y + h > bottom)
			break;
		char tmp[192];
		int n = ln->n < (int)sizeof(tmp) - 1 ? ln->n : (int)sizeof(tmp) - 1;
		memcpy(tmp, doc.buf + ln->off, n);
		tmp[n] = 0;
		if (ln->link >= 0)
			rrect(margin - dp(4), y - 2, W() - 2 * margin + dp(8), h,
			      dp(4), NV_ACCENT_SOFT);
		if (sel_on && sel_field == 0 && sel_b > sel_a) {
			int lo = ln->off, hi = lo + ln->n;
			int sa = sel_a > lo ? sel_a : lo;
			int sb = sel_b < hi ? sel_b : hi;
			if (sb > sa) {
				int sx = margin + text_span_px(doc.buf, (size_t)lo,
							       (size_t)sa, s);
				int ex = margin + text_span_px(doc.buf, (size_t)lo,
							       (size_t)sb, s);
				if (ex - sx < dp(6)) ex = sx + dp(6);
				nv_fill(sx, y + dp(2), ex - sx, h - dp(4),
					NV_ACCENT_SOFT);
			}
		}
		uint32_t col = ln->link >= 0 ? NV_ACCENT : style_color(st);
		nv_text(margin, y, s, col, tmp);
	}
	if (sel_on && sel_field == 0)
		draw_sel_handles();
	if (page_h > page_view_h() && page_view_h() > 0) {
		int track_top = top + dp(4), track_h = bottom - top - dp(8);
		int th = track_h * page_view_h() / page_h;
		if (th < dp(36)) th = dp(36);
		int mx = page_h - page_view_h();
		int ty = track_top + (track_h - th) * scroll / mx;
		nv_fill(W() - dp(6), ty, dp(3), th, NV_FAINT);
	}
	if (page_cached)
		nv_text_right(W() - margin, top + dp(2), 1, NV_DIM, "cached");
}

/* ---------------- bookmark / history / tab lists ---------------- */

/* Same grid as the file rows: a 64 dp row with a 36 dp tinted tile, one
 * joined panel behind the whole list and a hairline between rows. The old
 * version gave every entry its own 48 dp card, which capped the visible
 * list at seven items and read as a settings page. */
#define LIST_RH   64
#define LIST_TILE 36

static int list_rh(void) { return dp(LIST_RH); }
static int list_top(void) { return content_y() + dp(4); }
static int list_tile(void) { return dp(LIST_TILE); }

/* The text column: row padding on both sides of the tile, same on both
 * axes so the title baseline lines up with the tile. */
static int list_text_x(void) { return margin + dp(16) + list_tile() + dp(16); }
static int list_text_w(void) { return W() - margin - dp(16) - list_text_x(); }

/* Two stacked lines in a 64 dp row, centred as a block. 0.927 em is
 * Roboto's ascender, which is what nv_text puts at y. */
static int list_line_y(int y, int s1, int s2)
{
	int block = 16 * s1 + dp(4) + 16 * s2;
	return y + (list_rh() - block) / 2;
}

static void list_hairline(int x, int y, int w)
{
	if (w > 0)
		nv_fill(x, y, w, dp(1), NV_DIVIDER);
}

static void draw_list_view(void)
{
	int n = list_count();
	int rh = list_rh();
	int top = list_top();
	int bottom = content_bottom() - dp(8);
	list_clamp();

	if (n == 0) {
		const char *empty = list_kind == 0 ? "No bookmarks yet" :
				    list_kind == 1 ? "No history yet" :
						     "No open tabs";
		nv_text_center(top + dp(48), 2, NV_FAINT, empty);
		return;
	}

	/* Rows that actually fit, then one panel covering exactly those:
	 * rounded only where the list really ends, so a scrolled group never
	 * shows a corner floating in the middle. */
	int vis = (bottom - top) / rh;
	if (vis < 1) vis = 1;
	if (vis > n - list_off) vis = n - list_off;
	if (vis <= 0)
		return;
	int y1 = top + vis * rh;
	if (y1 > bottom) y1 = bottom;
	panel_fill(margin, W() - 2 * margin, top, y1,
		   list_off == 0 ? dp(12) : 0,
		   list_off + vis >= n ? dp(12) : 0, NV_PANEL);

	int tsz = list_tile();
	int tx = margin + dp(16);
	int ty_off = (rh - tsz) / 2;
	int lx = list_text_x();
	int lw = list_text_w();
	/* Bookmarks and tabs have a trailing close target; history does not. */
	if (list_kind != 1)
		lw -= dp(40);

	for (int r = 0; r < vis; r++) {
		int i = list_off + r;
		int y = top + r * rh;
		uint32_t tcol = NV_PANEL2;   /* tile background */
		uint32_t ink = NV_FAINT;     /* glyph inside the tile */
		char title[128], meta[128];

		if (list_kind == 0) {
			struct bmark *b = &bmarks[i];
			tcol = b->col;
			ink = 0xffffff;
			snprintf(title, sizeof(title), "%s", b->name);
			const char *hs = strstr(b->url, "://");
			snprintf(meta, sizeof(meta), "%s", hs ? hs + 3 : b->url);
			char *sl = strchr(meta, '/');
			if (sl) *sl = 0;
		} else if (list_kind == 1) {
			struct visit *v = &visits[nvisits - 1 - i];
			ink = NV_DIM;
			if (!v->title[0])
				title_from_url(v->url, title, sizeof(title));
			else
				snprintf(title, sizeof(title), "%s", v->title);
			const char *hs = strstr(v->url, "://");
			snprintf(meta, sizeof(meta), "%s", hs ? hs + 3 : v->url);
			char *sl = strchr(meta, '/');
			if (sl) *sl = 0;
		} else {
			struct tab *t = &tabs[i];
			if (i == cur_tab) {
				tcol = NV_ACCENT_SOFT;
				ink = NV_ACCENT;
			}
			if (!t->title[0])
				title_from_url(t->url, title, sizeof(title));
			else
				snprintf(title, sizeof(title), "%s", t->title);
			const char *hs = strstr(t->url, "://");
			snprintf(meta, sizeof(meta), "%s", hs ? hs + 3 : t->url);
			if (!meta[0])
				snprintf(meta, sizeof(meta), "New tab");
			size_t ml = strlen(meta);
			if (t->incognito)
				snprintf(meta + ml, sizeof(meta) - ml, " · Ẩn danh");
			else if (t->group > 0)
				snprintf(meta + ml, sizeof(meta) - ml, " · Nhóm %d", t->group);
		}

		/* Tile first, glyph after: drawing the clock before its own
		 * background painted it out entirely. */
		rrect(tx, y + ty_off, tsz, tsz, dp(8), tcol);
		const char *furl = list_kind == 0 ? bmarks[i].url :
				   list_kind == 1 ? visits[nvisits - 1 - i].url :
				   tabs[i].url;
		struct favicon *fv = list_kind == 2 ? favicon_for_tab(&tabs[i]) :
					     favicon_for_page(furl);
		if (fv && list_kind != 1) {
			favicon_draw(fv, tx + dp(4), y + ty_off + dp(4), tsz - dp(8));
		} else if (list_kind == 0) {
			char l[2] = { bmarks[i].name[0], 0 };
			if (l[0] >= 'a' && l[0] <= 'z')
				l[0] -= 32;
			txtc(tx, y + ty_off, tsz, tsz, 3, ink, l);
		} else if (list_kind == 1) {
			if (fv)
				favicon_draw(fv, tx + dp(4), y + ty_off + dp(4),
					     tsz - dp(8));
			else
				material_icon("history", tx + (tsz - dp(18)) / 2,
					      y + ty_off + (tsz - dp(18)) / 2, dp(18), ink);
		} else {
			material_icon("tabs", tx + (tsz - dp(18)) / 2,
				      y + ty_off + (tsz - dp(18)) / 2, dp(18), ink);
		}

		int ry = list_line_y(y, 3, 2);
		char tt[128], mm[128];
		trunc_txt(tt, sizeof(tt), title, lw, 3);
		trunc_txt(mm, sizeof(mm), meta, lw, 2);
		nv_text(lx, ry, 3, NV_TEXT, tt);
		nv_text(lx, ry + 16 * 3 + dp(4), 2, NV_FAINT, mm);

		if (list_kind != 1)
			material_icon("close", W() - margin - dp(28),
				      y + rh / 2 - dp(9), dp(18), NV_FAINT);

		if (r + 1 < vis)
			list_hairline(lx, y + rh - dp(1), lw);
	}
}



/* ---------------- overflow menu ---------------- */

#define MENU_ROWS 9

static int menu_rh(void) { return dp(44); }

static int menu_y(void)
{
	int bottom = view == V_PAGE ? H() - dp(24) : H() - dp(24) - dp(64);
	return bottom - MENU_ROWS * menu_rh() - dp(12);
}

static void draw_menu(void)
{
	int rh = menu_rh();
	int y = menu_y() + dp(8);
	int w = W() - 2 * margin;
	int ph = MENU_ROWS * rh + dp(8);
	rrect(margin, y, w, ph, dp(14), NV_PANEL2);
	nv_rrect_outline(margin, y, w, ph, dp(14), 1, NV_BORDER);

	char vpn[48];
	char proxy[96];
	if (!vpn_config(proxy, sizeof(proxy)))
		snprintf(vpn, sizeof(vpn), "VPN  not configured");
	else
		snprintf(vpn, sizeof(vpn), "VPN  %s",
			 vpn_enabled() ? "on" : "off");
	int bmi = bmark_find(cur_url);
	const char *labels[MENU_ROWS] = {
		"New tab",
		bmi >= 0 ? "Remove bookmark" : "Bookmark this page",
		"Bookmarks",
		"History",
		"Reload",
		"Clear cache",
		vpn,
		"Copy URL",
		"Exit",
	};
	static const char *icons[MENU_ROWS] = {
		"add", "star", "bookmark", "history", "refresh", "delete",
		"public", "copy", "close"
	};
	for (int i = 0; i < MENU_ROWS; i++) {
		/* Row 8 is Exit (always danger); row 6 is the VPN toggle and
		 * greys out when no proxy is configured. */
		uint32_t col = i == 8 ? NV_DANGER : NV_TEXT;
		if (i == 6 && !proxy[0])
			col = NV_FAINT;
		int ly = y + dp(4) + i * rh;
		material_icon(icons[i], margin + dp(14), ly + (rh - dp(18)) / 2,
			      dp(18), col);
		nv_text(margin + dp(48), ly + (rh - 16 * 3) / 2, 3, col, labels[i]);
		if (i < MENU_ROWS - 1)
			nv_fill(margin + dp(14), ly + rh, w - dp(28), dp(1),
				NV_DIVIDER);
	}
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	char t[96];
	trunc_txt(t, sizeof(t), toast_msg, W() - 2 * margin - dp(48), 2);
	int h = dp(44);
	int tw = nv_textw(2, t);
	int w = tw + dp(40);
	if (w > W() - 2 * margin)
		w = W() - 2 * margin;
	int x = (W() - w) / 2;
	int y = H() - dp(24) - dp(64) - dp(16) - h;
	/* Inverted chip: NV_TEXT on NV_BG stays legible in both themes,
	 * where the old hardcoded 0x30363d went grey-on-grey in light mode. */
	rrect(x, y, w, h, h / 2, NV_TEXT);
	nv_text(x + (w - tw) / 2, y + (h - 16 * 2) / 2, 2, NV_BG, t);
}


static void draw(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status_bar();
	if (view == V_HOME) {
		draw_home_view();
	} else if (view == V_PAGE) {
		draw_title_bar();
		draw_page();
	} else {
		draw_list_bar();
		draw_list_view();
	}
	if (editing) {
		draw_keyboard();
	} else if (view != V_PAGE) {
		draw_nav();
	}
	/* Home Indicator is drawn centrally by nova-ui's nv_present() overlay. */
	if (menu_open)
		draw_menu();
	if (ctx_open)
		draw_ctx();
	draw_toast();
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
	kb_clip_open = 0;
}

static int list_count(void)
{
	return list_kind == 0 ? nbmarks : list_kind == 1 ? nvisits : ntabs;
}

static void list_clamp(void)
{
	int mx = list_count() - 1;
	if (mx < 0) mx = 0;
	if (list_off > mx) list_off = mx;
	if (list_off < 0) list_off = 0;
}

static void open_list(int kind)
{
	ctx_close();
	tab_save();
	if (view != V_LIST)
		list_from = view;
	list_kind = kind;
	list_off = 0;
	view = V_LIST;
	menu_open = 0;
	editing = 0;
}

static void toggle_bookmark(void)
{
	if (view != V_PAGE || strncmp(cur_url, "http", 4)) {
		toast("Open a web page to bookmark it");
		return;
	}
	int idx = bmark_find(cur_url);
	if (idx >= 0) {
		bmark_del(idx);
		toast("Bookmark removed");
		return;
	}
	char name[32];
	snprintf(name, sizeof(name), "%s",
		 page_title_txt[0] ? page_title_txt : cur_url);
	bmark_add(name, cur_url);
	toast("Bookmark added");
}

static void tap(int x, int y)
{
	if (y < sbh)
		return;   /* status bar */

	if (ctx_open) {
		int cx, cy, cw, ch;
		ctx_geom(&cx, &cy, &cw, &ch);
		int act = CX_NONE;
		if (x >= cx && x < cx + cw && y >= cy && y < cy + ch) {
			int mi = (y - cy - dp(6)) / dp(48);
			if (mi >= 0 && mi < ctx_n)
				act = ctx_action[mi];
		}
		char url[192], text[192];
		snprintf(url, sizeof(url), "%s", ctx_link);
		if (sel_on)
			sel_text(text, sizeof(text));
		else
			snprintf(text, sizeof(text), "%s", ctx_text);
		int img = ctx_img;
		if (act == CX_SELECT_ALL) {
			int len = sel_buf_len();
			sel_set(sel_field, 0, len);
			if (!sel_field && doc.len > 0) {
				size_t l = sizeof(ctx_text) - 1;
				if (doc.len < l) l = doc.len;
				memcpy(ctx_text, doc.buf, l);
				ctx_text[l] = 0;
			}
			ctx_build();
			toast("Đã chọn tất cả");
			return;
		}
		if (act == CX_CUT || act == CX_PASTE) {
			if (sel_field == 1) {
				int len = url_len;
				if (nv_clip_sel_action(act == CX_CUT ? NV_CLIP_SEL_CUT
							      : NV_CLIP_SEL_PASTE,
						       url_edit, &len, sizeof(url_edit),
						       &sel_a, &sel_b) == 0) {
					url_len = len;
					toast(act == CX_CUT ? "Đã cắt" : "Đã dán");
				} else {
					toast("Bảng nhớ trống");
				}
			}
			ctx_close();
			sel_clear();
			return;
		}
		if (act == CX_SAVE_IMG) {
			ctx_img = img;
			ctx_save_image();
		} else if (act == CX_COPY_IMG) {
			ctx_img = img;
			ctx_copy_image();
		} else {
			ctx_close();
			switch (act) {
			case CX_LINK_BG:
				tab_open_bg(url, 0, 0);
				sel_clear();
				break;
			case CX_LINK_GROUP:
				tab_open_bg(url, 0, next_group++);
				sel_clear();
				break;
			case CX_LINK_SWITCH:
				tab_new();
				tabs[cur_tab].group = 0;
				tabs[cur_tab].incognito = 0;
				navigate(url, NAV_PUSH);
				sel_clear();
				break;
			case CX_LINK_INCOGNITO:
				tab_new();
				tabs[cur_tab].group = 0;
				tabs[cur_tab].incognito = 1;
				navigate(url, NAV_PUSH);
				sel_clear();
				break;
			case CX_COPY_LINK:
				clipboard_set(url);
				sel_clear();
				break;
			case CX_COPY_TEXT: {
				if (sel_on && sel_b > sel_a) {
					char *buf = sel_buf();
					int len = sel_buf_len();
					if (nv_clip_sel_action(NV_CLIP_SEL_COPY, buf,
							       &len, (int)strlen(buf) + 1,
							       &sel_a, &sel_b) == 0)
						toast("Đã sao chép");
				} else {
					clipboard_set(text);
				}
				sel_clear();
				break;
			}
			case CX_SEARCH_TEXT: {
				char q[256], surl[320];
				url_encode(text, q, sizeof(q));
				snprintf(surl, sizeof(surl),
					 "https://www.google.com/search?q=%s", q);
				navigate(surl, NAV_PUSH);
				sel_clear();
				break;
			}
			default:
				sel_clear();
				break;
			}
		}
		return;
	}

	if (sel_on) {
		if (near_sel_handle(x, y, 0)) {
			sel_text(ctx_text, sizeof(ctx_text));
			ctx_build();
			ctx_x = x;
			ctx_y = y;
			ctx_open = 1;
			return;
		}
		sel_clear();
	}

	if (menu_open) {
		int rh = menu_rh(), my = menu_y() + dp(12);
		int rows = MENU_ROWS * rh;
		if (y < my || y >= my + rows || x < margin || x >= W() - margin) {
			menu_open = 0;
			return;
		}
		int mi = (y - my) / rh;
		if (mi != 6)
			menu_open = 0;
		switch (mi) {
		case 0:
			tab_new();
			break;
		case 1:
			toggle_bookmark();
			break;
		case 2:
			open_list(0);
			break;
		case 3:
			open_list(1);
			break;
		case 4:
			if (view == V_PAGE)
				navigate(cur_url, NAV_RELOAD);
			else
				toast("Open a page to reload");
			break;
		case 5:
			cache_clear();
			break;
		case 6:
			vpn_toggle();
			break;
		case 7:
			clipboard_set(cur_url);
			menu_open = 0;
			break;
		case 8:
			running = 0;
			break;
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

	if (view == V_PAGE) {
		struct tb_geo g;
		tb_geo(&g);
		if (y < g.y + g.h) {
			if (x < dp(44)) {          /* back */
				if (editing)
					editing = 0;
				else if (tabs[cur_tab].nb == 0)
					view = V_HOME;
				else
					navigate(cur_url, NAV_BACK);
			} else if (x < dp(88)) {   /* forward */
				editing = 0;
				navigate(cur_url, NAV_FWD);
			} else if (x >= W() - dp(44)) {
				menu_open = 1;
			} else if (x >= W() - dp(88)) {
				open_list(2);
			} else if (!editing && x >= g.pill_x + g.pill_w - dp(36)) {
				navigate(cur_url, NAV_RELOAD);
			} else {
				url_begin();
			}
			return;
		}
		int top = content_y();
		int yy = top - scroll;
		for (int i = 0; i < doc.nlines; i++) {
			struct Line *ln = &doc.lines[i];
			int h = line_h_at(i);
			int ly = yy + line_y[i];
			if (y >= ly && y < ly + h) {
				if (ln->link >= 0 && ln->link < doc.nlinks) {
					char u[192], navu[192];
					resolve_url(cur_url, doc.links[ln->link].url,
						    u, sizeof(u));
					int prevented = js_click_link(ln->link, u);
					const char *n = js_take_nav();
					if (n) {
						snprintf(navu, sizeof(navu), "%s", n);
						resolve_url(cur_url, navu, u, sizeof(u));
					} else if (prevented) {
						return;
					}
					if (strncmp(u, "mailto:", 7) &&
					    strncmp(u, "tel:", 4) &&
					    strncmp(u, "javascript:", 11))
						navigate(u, NAV_PUSH);
				}
				return;
			}
		}
		return;
	}

	/* bottom navigation (Home and list views) */
	struct nav_geo ng;
	nav_geo(&ng);
	if (!editing && y >= ng.y) {
		int i = x / ng.item;
		if (i == 0) {
			tab_save();
			view = V_HOME;
		} else if (i == 1) {
			open_list(0);
		} else if (i == 2) {
			tab_new();
		} else if (i == 3) {
			open_list(2);
		} else {
			menu_open = 1;
		}
		return;
	}

	if (view == V_LIST) {
		if (y < sbh + dp(56)) {
			if (x < dp(56)) {
				view = list_from;
			} else if (list_kind == 1 && x > W() - margin - dp(80)) {
				nvisits = 0;
				history_save();
				toast("History cleared");
			} else if (list_kind == 2 && x > W() - margin - dp(80)) {
				tab_new();
				view = V_HOME;
			}
			return;
		}
		int y0 = list_top();
		int rh = list_rh();
		int idx = (y - y0) / rh;
		if (y < y0 || idx < 0)
			return;
		idx += list_off;
		int del = x > W() - margin - dp(44);
		if (list_kind == 0) {
			if (idx < nbmarks) {
				if (del) {
					bmark_del(idx);
					toast("Bookmark removed");
				} else {
					load_url(bmarks[idx].url);
				}
			}
		} else if (list_kind == 1) {
			int i = nvisits - 1 - idx;
			if (i >= 0 && i < nvisits)
				load_url(visits[i].url);
		} else {
			if (idx < ntabs) {
				if (del)
					tab_close(idx);
				else
					tab_switch(idx);
			}
		}
		return;
	}

	if (view == V_HOME) {
		struct home_geo g;
		home_geo(&g);
		if (y >= g.search_y && y < g.search_y + g.search_h) {
			url_begin();
			return;
		}
		if (y >= g.chips_y && y < g.chips_y + g.chip_h) {
			int sw = (W() - 2 * margin - dp(4)) / 4;
			int i = (x - margin - dp(2)) / (sw > 0 ? sw : 1);
			if (i < 0)
				i = 0;
			if (i > 3)
				i = 3;
			if (i == 0) view = V_HOME;
			else if (i == 1) load_url("https://vnexpress.net/");
			else if (i == 2) open_list(0);
			else open_list(2);
			return;
		}
		/* "See all" on the recent header */
		if (y >= g.recent_title_y && y < g.recent_title_y + dp(28) &&
		    x > W() - margin - dp(72)) {
			open_list(1);
			return;
		}
		/* shortcut grid: the hit cell is tile-wide but row_pitch tall,
		 * matching what draw_home_view lays out */
		for (int i = 0; i < 8; i++) {
			int col = i % 4, row = i / 4;
			int tx = margin + col * (g.tile + g.gap);
			int ty = g.grid_y + row * g.row_pitch;
			if (x < tx || x >= tx + g.tile || y < ty ||
			    y >= ty + g.row_pitch)
				continue;
			if (i < nbmarks && i < 7)
				load_url(bmarks[i].url);
			else if (i == 7)
				url_begin();
			return;
		}
		/* joined recent list */
		if (y >= g.recent_y) {
			int i = (y - g.recent_y) / g.recent_row;
			if (i >= 0 && i < nvisits && i < 3)
				load_url(visits[nvisits - 1 - i].url);
			return;
		}
		return;
	}

}

static void shell_suspend(const char *dest)
{
	FILE *f = fopen("/opt/state/after_app", "w");
	if (f) {
		fputs(dest, f);
		fclose(f);
	}
	sync();
	nv_save_backdrop();
	nv_ui_release();
	raise(SIGSTOP);
	/* resumed by nova-shell: take the display back and repaint */
	nv_ui_init();
	draw();
}

static void gesture(int kind)
{
	ctx_close();
	if (view == V_LIST &&
	    (kind == NV_GESTURE_SCROLL_UP || kind == NV_GESTURE_SCROLL_DOWN ||
	     kind == NV_GESTURE_PAGE_NEXT || kind == NV_GESTURE_PAGE_PREV)) {
		if (kind == NV_GESTURE_SCROLL_UP)
			list_off++;
		else if (kind == NV_GESTURE_SCROLL_DOWN)
			list_off--;
		else if (kind == NV_GESTURE_PAGE_NEXT)
			list_off += 4;
		else
			list_off -= 4;
		list_clamp();
		return;
	}
	switch (kind) {
	case NV_GESTURE_NOTIF:
		if (getenv("NOVA_SHELL_JOB"))
			shell_suspend("control");
		else {
			FILE *f = fopen("/opt/state/after_app", "w");
			if (f) {
				fprintf(f, "control\n");
				fclose(f);
			}
			running = 0;
		}
		break;
	case NV_GESTURE_HOME:
		/* swipe up from the gesture pill: background the app */
		if (getenv("NOVA_SHELL_JOB"))
			shell_suspend("home");
		else
			running = 0;
		break;
	case NV_GESTURE_RECENTS: {
		/* swipe up and hold: land on the task switcher */
		if (getenv("NOVA_SHELL_JOB")) {
			shell_suspend("recents");
			break;
		}
		FILE *f = fopen("/opt/state/after_app", "w");
		if (f) {
			fprintf(f, "recents\n");
			fclose(f);
		}
		running = 0;
		break;
	}
	case NV_GESTURE_APP_PREV:
	case NV_GESTURE_APP_NEXT: {
		const char *dest = kind == NV_GESTURE_APP_NEXT ? "next" : "prev";
		if (getenv("NOVA_SHELL_JOB")) {
			shell_suspend(dest);
			break;
		}
		FILE *f = fopen("/opt/state/after_app", "w");
		if (f) {
			fprintf(f, "%s\n", dest);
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
		else if (view == V_LIST)
			view = list_from;
		else if (view == V_PAGE && tabs[cur_tab].nb > 0)
			navigate(cur_url, NAV_BACK);
		else if (view == V_PAGE)
			view = V_HOME;
		else
			running = 0;
		break;
	case NV_GESTURE_SCROLL_UP:
		scroll += line_height(0) * 4;
		break;
	case NV_GESTURE_SCROLL_DOWN:
		scroll -= line_height(0) * 4;
		break;
	case NV_GESTURE_PAGE_NEXT:
		scroll += page_view_h() - line_height(0) * 2;
		break;
	case NV_GESTURE_PAGE_PREV:
		scroll -= page_view_h() - line_height(0) * 2;
		break;
	default:
		break;
	}
	scroll_clamp();
}

/* -- USB debugging: /opt/state/debug/cmd in, frame.ppm out (see docs/ui.md) */
#define DBG_DIR "/opt/state/debug"

static void debug_frame(void)
{
	if (access(DBG_DIR "/want_frame", F_OK) != 0)
		return;
	FILE *sf = fopen(DBG_DIR "/state.txt", "w");
	if (sf) {
		fprintf(sf, "view=%d list_kind=%d list_off=%d count=%d nvisits=%d "
			"nbmarks=%d ntabs=%d cur_tab=%d scroll=%d page_h=%d\n",
			view, list_kind, list_off, list_count(), nvisits, nbmarks,
			ntabs, cur_tab, scroll, page_h);
		fclose(sf);
	}
	const struct nv_fb *fb = nv_fb();
	uint8_t *src = fb->dbl ? fb->mem2 : fb->mem;
	FILE *f = src ? fopen(DBG_DIR "/frame.ppm", "wb") : NULL;
	if (f) {
		fprintf(f, "P6\n%d %d\n255\n", fb->w, fb->h);
		unsigned char *row = malloc((size_t)fb->w * 3);
		if (row) {
			for (int y = 0; y < fb->h; y++) {
				if (fb->bpp == 16) {
					uint16_t *p = (uint16_t *)(src + (size_t)y * fb->stride);
					for (int x = 0; x < fb->w; x++) {
						uint16_t c = p[x];
						row[x * 3] = (unsigned char)(((c >> 11) & 31) * 255 / 31);
						row[x * 3 + 1] = (unsigned char)(((c >> 5) & 63) * 255 / 63);
						row[x * 3 + 2] = (unsigned char)((c & 31) * 255 / 31);
					}
				} else {
					uint32_t *p = (uint32_t *)(src + (size_t)y * fb->stride);
					for (int x = 0; x < fb->w; x++) {
						uint32_t c = p[x];
						row[x * 3] = (c >> 16) & 0xff;
						row[x * 3 + 1] = (c >> 8) & 0xff;
						row[x * 3 + 2] = c & 0xff;
					}
				}
				fwrite(row, 1, (size_t)fb->w * 3, f);
			}
			free(row);
		}
		fclose(f);
	}
	remove(DBG_DIR "/want_frame");
}

static void debug_poll(void)
{
	char line[256];
	FILE *f = fopen(DBG_DIR "/cmd", "r");
	if (!f)
		return;
	if (!fgets(line, sizeof(line), f)) {
		fclose(f);
		return;
	}
	fclose(f);
	remove(DBG_DIR "/cmd");
	char *nl = strchr(line, '\n');
	if (nl) *nl = 0;
	if (!strncmp(line, "tap ", 4)) {
		int x = 0, y = 0;
		if (sscanf(line + 4, "%d %d", &x, &y) == 2) {
			tap(x, y);
			draw();
		}
	} else if (!strncmp(line, "url ", 4)) {
		load_url(line + 4);
		draw();
	} else if (!strncmp(line, "swipe ", 6)) {
		const char *d = line + 6;
		int kind = NV_GESTURE_NONE;
		if (!strcmp(d, "up")) kind = NV_GESTURE_SCROLL_UP;
		else if (!strcmp(d, "down")) kind = NV_GESTURE_SCROLL_DOWN;
		else if (!strcmp(d, "left")) kind = NV_GESTURE_PAGE_NEXT;
		else if (!strcmp(d, "right")) kind = NV_GESTURE_PAGE_PREV;
		else if (!strcmp(d, "back")) kind = NV_GESTURE_BACK;
		if (kind != NV_GESTURE_NONE) {
			gesture(kind);
			draw();
		}
	} else if (!strncmp(line, "key ", 4)) {
		if (atoi(line + 4) == 116)
			running = 0;
	} else if (!strcmp(line, "reload")) {
		if (view == V_PAGE) {
			navigate(cur_url, NAV_RELOAD);
			draw();
		}
	}
}

static double dabs(double v) { return v < 0 ? -v : v; }

int main(void)
{
	/* The shell launches this app with a pipe: wait until its white card
	 * covers the display before taking DRM master. */
	const char *hfd = getenv("NOVA_HANDOFF_FD");
	if (hfd) {
		int fd = atoi(hfd);
		char c;
		while (read(fd, &c, 1) < 0 && errno == EINTR)
			;
		close(fd);
		unsetenv("NOVA_HANDOFF_FD");
	}

	if (nv_ui_init() < 0)
		return 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1) ui_u = 1;
	margin = dp(16);
	sbh = dp(24);
	kb_vi = nv_read_int("/opt/state/kb_vi", 0);
	int lvl = nv_read_int("/opt/state/brightness", 0);
	if (lvl >= 256)
		nv_backlight(lvl);
	nv_splash_draw("Trình duyệt", "Đang khởi động...", 0, 15);
	bmarks_load();
	history_load();
	cache_init();
	snprintf(tabs[0].url, sizeof(tabs[0].url), "about:home");
	draw();

	int drag_y = -1;
	int64_t drag_t = 0;
	double drag_v = 0;
	int flinging = 0;
	double anim_v = 0;
	int64_t anim_t = 0;

	int voice_last = -1;
	while (running) {
		int voice_changed = 0;
		int vs = kb_voice_ui_state(NULL, 0);
		if (vs != voice_last) {
			voice_last = vs;
			voice_changed = 1;
			if (vs == KB_VOICE_LISTENING)
				toast("Đang nghe… chạm mic để dừng");
			else if (vs == KB_VOICE_TRANSCRIBING)
				toast("Đang nhận dạng…");
		}
		char vtext[512], verr[160];
		int vres = kb_voice_poll(vtext, sizeof(vtext), verr, sizeof(verr));
		if (vres == 1) {
			if (editing) {
				kb_telex_end(&tl);
				for (const char *q = vtext; q && *q; q++) {
					unsigned char c = (unsigned char)*q;
					if (c < 32)
						continue;
					text_add((char)c);
				}
			}
			voice_changed = 1;
		} else if (vres < 0) {
			toast(verr[0] ? verr : "Không nhận dạng được giọng nói.");
			voice_changed = 1;
		}
		if (voice_changed)
			draw();
		int x = 0, y = 0;
		if (view == V_PAGE && !editing && !menu_open) {
			int bx = nv_back_strip_width();
			nv_capture_region(bx, content_y(),
					  W() - 2 * bx, content_bottom() - content_y());
		} else {
			nv_capture_region(0, 0, 0, 0);
		}
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			flinging = 0;
			drag_y = -1;
			drag_v = 0;
			tap(x, y);
			draw();
		} else if (ev == NV_EV_LONG) {
			flinging = 0;
			drag_y = -1;
			drag_v = 0;
			if (editing && view == V_PAGE) {
				/* Android-style long press on the address bar selects
				 * the URL and opens Cắt/Sao chép/Dán/Chọn tất cả. */
				struct tb_geo tg;
				tb_geo(&tg);
				if (y >= tg.y && y < tg.y + tg.h) {
					ctx_close();
					sel_set(1, 0, url_len);
					ctx_build();
					ctx_x = x;
					ctx_y = tg.y + tg.h / 2;
					ctx_open = 1;
					draw();
				}
			} else if (view == V_PAGE && !menu_open) {
				ctx_img = image_at(x, y);
				link_at(x, y, ctx_link, sizeof(ctx_link));
				sel_clear();
				if (ctx_img < 0 && !ctx_link[0]) {
					int pos = doc_pos_at(x, y);
					int wa = 0, wb = 0;
					if (pos >= 0 &&
					    nv_clip_word_range(doc.buf, doc.len, pos,
							       &wa, &wb) == 0) {
						int li = line_at(x, y);
						int lend = doc.lines[li].off + doc.lines[li].n;
						if (wb > lend) wb = lend;
						sel_set(0, wa, wb);
						sel_text(ctx_text, sizeof(ctx_text));
					} else {
						ctx_text[0] = 0;
					}
				} else {
					ctx_text[0] = 0;
				}
				ctx_build();
				if (ctx_n > 0) {
					ctx_x = x;
					ctx_y = y;
					ctx_open = 1;
					draw();
				} else {
					ctx_close();
				}
			}
		} else if (ev == NV_EV_DRAG) {
			flinging = 0;
			if (!sel_handle && sel_on && !ctx_open &&
			    near_sel_handle(x, y, 0)) {
				sel_handle = near_sel_handle(x, y, 1) ? 1 : 2;
			}
			if (sel_handle) {
				ctx_close();
				sel_update_handle(x, y);
				draw();
			} else {
				ctx_close();
				sel_clear();
				if (view == V_PAGE && !editing && !menu_open) {
					int64_t t = now_ms();
					if (drag_y >= 0) {
						int dy = y - drag_y;
						int64_t dt = t - drag_t;
						if (dt < 1) dt = 1;
						scroll -= dy;
						scroll_clamp();
						double v = -(double)dy / (double)dt;
						drag_v = drag_v * 0.6 + v * 0.4;
						draw();
					}
					drag_y = y;
					drag_t = t;
				}
			}
		} else if (ev == NV_EV_DROP) {
			if (sel_handle) {
				sel_handle = 0;
				if (sel_on) {
					sel_text(ctx_text, sizeof(ctx_text));
					ctx_build();
					ctx_x = x;
					ctx_y = y;
					ctx_open = 1;
					draw();
				}
			} else if (view == V_PAGE && drag_y >= 0 &&
				   dabs(drag_v) > 0.12) {
				anim_v = drag_v;
				anim_t = now_ms();
				flinging = 1;
			}
			drag_y = -1;
			drag_v = 0;
		} else if (ev == NV_EV_GESTURE) {
			flinging = 0;
			drag_y = -1;
			gesture(nv_gesture_kind());
			draw();
		} else if (ev == NV_EV_KEY) {
			flinging = 0;
			if (x == 116)
				running = 0;   /* power key */
		}
		if (view == V_PAGE) {
			int jr = js_tick();
			const char *nav = js_take_nav();
			if (nav) {
				char nu[192], u[192];
				snprintf(nu, sizeof(nu), "%s", nav);
				resolve_url(cur_url, nu, u, sizeof(u));
				if (strncmp(u, "mailto:", 7) &&
				    strncmp(u, "tel:", 4) &&
				    strncmp(u, "javascript:", 11)) {
					navigate(u, NAV_PUSH);
					draw();
				}
			} else if (jr & 1) {
				render_js_dom();
				scroll_clamp();
				draw();
			} else if (jr & 2) {
				draw();
			} else if (toast_until && now_ms() >= toast_until) {
				toast_until = 0;
				draw();
			}
		} else if (toast_until && now_ms() >= toast_until) {
			toast_until = 0;
			draw();
		}
		if (flinging) {
			int64_t t = now_ms();
			int dt = (int)(t - anim_t);
			anim_t = t;
			if (dt > 60) dt = 60;
			if (dt < 1) dt = 1;
			int before = scroll;
			scroll += (int)(anim_v * dt);
			scroll_clamp();
			anim_v *= 0.90;
			if (scroll == before || dabs(anim_v) < 0.02)
				flinging = 0;
			draw();
		}
		debug_poll();
		debug_frame();
		nv_wait(flinging ? 16 : 200);
	}
	js_page_close();
	return 0;
}
