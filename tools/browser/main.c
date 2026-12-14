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
#include "nova-kb.h"
#include "browser.h"
#include "js.h"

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
static char doc_buf[768 * 1024];  /* parser pool: text of the parsed page */
static char cur_url[192] = "about:home";
static char page_title_txt[64];
static char url_edit[128];
static int url_len;
static int editing;          /* keyboard visible */
static int kb_page;          /* 0 letters, 1 numbers */
static int kb_shift;
static int kb_vi;            /* Vietnamese Telex, shared with the launcher */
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
	int off, nb, nf;
	char back[MAX_STEPS][192];
	char fwd[MAX_STEPS][192];
};
static struct tab tabs[MAX_TABS];
static int ntabs = 1, cur_tab;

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
	if (doc.title[0])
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
	if (how != NAV_RESTORE && how != NAV_RELOAD)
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
		if (doc.title[0])
			snprintf(page_title_txt, sizeof(page_title_txt), "%s",
				 doc.title);
	}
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
	kb_layout(kb_page, dp(24), 0, g);
}

static void draw_keyboard(void)
{
	struct kb_geo g;
	kb_geo(&g);
	nv_fill(0, g.y, W(), g.h, NV_BG);
	kb_draw(&g, kb_page, kb_shift, kb_vi, NULL);
}

static void text_add(char c)
{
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
		kb_telex_backspace(&tl, url_edit, &url_len, (int)sizeof(url_edit));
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
	nv_fill(0, g.y, W(), g.h, NV_PANEL);
	nv_fill(0, g.y, W(), dp(1), NV_DIVIDER);
	static const char *labels[5] = { "Home", "Saved", "", "Tabs", "Menu" };
	for (int i = 0; i < 5; i++) {
		int cx = g.item / 2 + i * g.item;
		int active = (i == 0 && view == V_HOME) ||
			     (i == 1 && view == V_LIST && list_kind == 0) ||
			     (i == 3 && view == V_LIST && list_kind == 2);
		if (i == 2) {
			/* New tab: the one raised target in the bar. */
			disc(cx, g.y + dp(26), dp(21), NV_ACCENT);
			ic_plus(cx, g.y + dp(26), dp(10), NV_ON_ACCENT);
			continue;
		}
		uint32_t col = active ? NV_ACCENT : NV_DIM;
		uint32_t behind = active ? NV_ACCENT_SOFT : NV_PANEL;
		int ph = dp(26);
		int py = g.y + dp(5);
		if (active)
			rrect(cx - dp(28), py, dp(56), ph, ph / 2, NV_ACCENT_SOFT);
		int icy = py + ph / 2;
		if (i == 0) {
			ic_home(cx, icy, dp(9), col, behind);
		} else if (i == 1) {
			ic_bookmark(cx, icy, dp(8), col, behind);
		} else if (i == 3) {
			ic_tabs(cx, icy, dp(7), col, behind);
			if (ntabs > 1) {
				char b[12];
				snprintf(b, sizeof(b), "%d", ntabs);
				disc(cx + dp(10), icy - dp(9), dp(8), NV_TEXT);
				nv_text(cx + dp(10) - nv_textw(1, b) / 2,
					icy - dp(9) - 8, 1, NV_PANEL, b);
			}
		} else {
			ic_menu(cx, icy, dp(8), col);
		}
		int tw = nv_textw(2, labels[i]);
		nv_text(cx - tw / 2, g.y + dp(35), 2, col, labels[i]);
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
	g->search_h = dp(48);
	g->chips_y = g->search_y + g->search_h + dp(12);
	g->chip_h = dp(34);
	g->greet_y = g->chips_y + g->chip_h + dp(20);
	g->grid_title_y = g->greet_y + 16 * 4 + dp(12) + dp(16);
	g->grid_y = g->grid_title_y + dp(28) + dp(4);
	g->gap = dp(12);
	g->tile = (W() - 2 * margin - 3 * g->gap) / 4;
	g->icon = dp(56);
	g->row_pitch = g->icon + dp(8) + dp(20) + dp(16);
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
static void draw_shortcut(int x, int y, int cell, const char *name, uint32_t col)
{
	int ic = dp(56);
	int ix = x + (cell - ic) / 2;
	rrect(ix, y, ic, ic, dp(16), col);
	char l[2] = { name[0], 0 };
	if (l[0] >= 'a' && l[0] <= 'z') l[0] -= 32;
	txtc(ix, y, ic, ic, 4, 0xffffff, l);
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
	rrect(margin, g.search_y, w, sh, dp(12), NV_PANEL);
	nv_rrect_outline(margin, g.search_y, w, sh, dp(12), 1, NV_BORDER);
	ic_search(margin + dp(24), g.search_y + sh / 2, dp(6), dp(2), NV_FAINT,
		  NV_PANEL);
	nv_text(margin + dp(48), g.search_y + (sh - 48) / 2, 3, NV_FAINT,
		"Search or type a web address");
	ic_mic(W() - margin - dp(26), g.search_y + sh / 2 - dp(2), dp(5), NV_FAINT);

	/* Destinations as a segmented row: the same control the file manager
	 * uses for its type filter, so the two apps share one pattern. */
	static const char *chips[4] = { "Explore", "News", "Saved", "Tabs" };
	int sw = (w - dp(4)) / 4;
	rrect(margin, g.chips_y, w, g.chip_h, dp(10), NV_PANEL3);
	for (int i = 0; i < 4; i++) {
		int cx = margin + dp(2) + i * sw;
		if (i == 0)
			rrect(cx, g.chips_y + dp(2), sw, g.chip_h - dp(4), dp(8),
			      NV_PANEL);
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
			draw_shortcut(x, y, g.tile, bmarks[i].name, bmarks[i].col);
		} else if (i == 7) {
			int ix = x + (g.tile - g.icon) / 2;
			rrect(ix, y, g.icon, g.icon, dp(16), NV_PANEL2);
			ic_plus(ix + g.icon / 2, y + g.icon / 2, dp(9), NV_DIM);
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
		ic_tabs(margin + dp(16) + ts / 2, ty + ts / 2, dp(5), NV_FAINT,
			NV_PANEL2);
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

static void ic_chevron(int cx, int cy, int s, int t, uint32_t col, int dir)
{
	for (int i = 0; i <= s; i++) {
		int x = cx + (dir > 0 ? i : -i);
		nv_fill(x, cy - s + i, t, t, col);
		nv_fill(x, cy + s - i, t, t, col);
	}
}

static void ic_lock(int cx, int cy, int s, uint32_t col)
{
	int t = s / 3;
	if (t < 2) t = 2;
	nv_fill(cx - s + t, cy - s, t, s + t, col);        /* shackle arms */
	nv_fill(cx + s - 2 * t, cy - s, t, s + t, col);
	nv_fill(cx - s + t, cy - s, 2 * s - 2 * t, t, col); /* shackle top */
	rrect(cx - s, cy, 2 * s + 1, 2 * s, s / 3, col);    /* body */
}

static void ic_reload(int cx, int cy, int r, int t, uint32_t col, uint32_t bg)
{
	disc(cx, cy, r, col);
	disc(cx, cy, r - t, bg);
	for (int i = 0; i < r; i++)                           /* gap */
		nv_fill(cx + i, cy - r + i, t, t, bg);
	nv_fill(cx + r - 3 * t, cy - r + t, 3 * t, t, col);   /* arrow tip */
	nv_fill(cx + r - t, cy - r + t, t, 3 * t, col);
}

static void ic_dots(int cx, int cy, int r, uint32_t col)
{
	disc(cx, cy - 2 * r - 1, r, col);
	disc(cx, cy, r, col);
	disc(cx, cy + 2 * r + 1, r, col);
}

static void ic_close(int cx, int cy, int s, int t, uint32_t col)
{
	for (int i = -s; i <= s; i++) {
		nv_fill(cx + i, cy + i, t, t, col);
		nv_fill(cx + i, cy - i, t, t, col);
	}
}

static void ic_clock(int cx, int cy, int r, int t, uint32_t col, uint32_t bg)
{
	disc(cx, cy, r, col);
	disc(cx, cy, r - t, bg);
	nv_fill(cx - t / 2, cy - r / 2, t, r / 2, col);
	nv_fill(cx, cy - t / 2, r / 2, t, col);
}

/* Chrome-style toolbar: back, forward, address pill (lock + reload), tabs, menu */
struct tb_geo {
	int y, h, cy;
	int pill_x, pill_w, pill_y, pill_h, rel_x;
};

#define TB_H 56
static void tb_geo(struct tb_geo *g)
{
	g->y = sbh;
	g->h = dp(TB_H);
	g->cy = g->y + g->h / 2;
	g->pill_x = dp(92);
	g->pill_w = W() - 2 * dp(92);
	g->pill_h = dp(40);
	g->pill_y = g->y + (g->h - g->pill_h) / 2;
	g->rel_x = g->pill_x + g->pill_w - dp(24);
}

static void draw_title_bar(void)
{
	struct tb_geo g;
	tb_geo(&g);
	nv_fill(0, g.y, W(), g.h, NV_PANEL);
	nv_fill(0, g.y + g.h - dp(1), W(), dp(1), NV_DIVIDER);
	struct tab *t = &tabs[cur_tab];
	uint32_t dim = NV_FAINT;
	ic_chevron(dp(24), g.cy, dp(7), dp(2), t->nb ? NV_TEXT : dim, -1);
	ic_chevron(dp(68), g.cy, dp(7), dp(2), t->nf ? NV_TEXT : dim, 1);

	/* The address is a field, not a pill: 12 dp radius matches the search
	 * field on the start page and the file manager's controls. */
	rrect(g.pill_x, g.pill_y, g.pill_w, g.pill_h, dp(12), NV_PANEL2);
	nv_rrect_outline(g.pill_x, g.pill_y, g.pill_w, g.pill_h, dp(12), 1,
			 editing ? NV_ACCENT : NV_BORDER);
	int secure = !strncmp(cur_url, "https://", 8);
	if (!editing)
		ic_lock(g.pill_x + dp(18), g.pill_y + g.pill_h / 2, dp(5),
			secure ? NV_DONE : NV_WARN);
	char shown[200];
	if (editing) {
		snprintf(shown, sizeof(shown), "%s_", url_edit);
	} else {
		const char *u = cur_url;
		if (!strncmp(u, "https://", 8)) u += 8;
		else if (!strncmp(u, "http://", 7)) u += 7;
		snprintf(shown, sizeof(shown), "%s", u);
	}
	char tr[200];
	trunc_txt(tr, sizeof(tr), shown, g.pill_w - dp(72), 2);
	nv_text(g.pill_x + dp(36), g.pill_y + (g.pill_h - 32) / 2, 2,
		editing ? NV_TEXT : NV_DIM, tr);
	if (!editing)
		ic_reload(g.rel_x, g.pill_y + g.pill_h / 2, dp(7), dp(2), NV_DIM,
			  NV_PANEL2);

	int tabs_x = W() - dp(92);
	ic_tabs(tabs_x + dp(16), g.cy, dp(7), NV_DIM, NV_PANEL);
	char cnt[8];
	snprintf(cnt, sizeof(cnt), "%d", ntabs);
	nv_text(tabs_x + dp(30), g.cy - dp(10), 2, NV_ACCENT, cnt);
	ic_dots(W() - dp(24), g.cy, dp(3), NV_TEXT);
}

static void draw_list_bar(void)
{
	nv_fill(0, sbh, W(), dp(56), NV_PANEL);
	nv_fill(0, sbh + dp(56) - dp(1), W(), dp(1), NV_DIVIDER);
	ic_chevron(dp(24), sbh + dp(28), dp(7), dp(2), NV_TEXT, -1);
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
		uint32_t col = ln->link >= 0 ? NV_ACCENT : style_color(st);
		nv_text(margin, y, s, col, tmp);
	}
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
		}

		/* Tile first, glyph after: drawing the clock before its own
		 * background painted it out entirely. */
		rrect(tx, y + ty_off, tsz, tsz, dp(8), tcol);
		if (list_kind == 0) {
			char l[2] = { bmarks[i].name[0], 0 };
			if (l[0] >= 'a' && l[0] <= 'z')
				l[0] -= 32;
			txtc(tx, y + ty_off, tsz, tsz, 3, ink, l);
		} else if (list_kind == 1) {
			ic_clock(tx + tsz / 2, y + ty_off + tsz / 2, dp(7), dp(2),
				 ink, tcol);
		} else {
			ic_tabs(tx + tsz / 2, y + ty_off + tsz / 2, dp(6), ink,
				tcol);
		}

		int ry = list_line_y(y, 3, 2);
		char tt[128], mm[128];
		trunc_txt(tt, sizeof(tt), title, lw, 3);
		trunc_txt(mm, sizeof(mm), meta, lw, 2);
		nv_text(lx, ry, 3, NV_TEXT, tt);
		nv_text(lx, ry + 16 * 3 + dp(4), 2, NV_FAINT, mm);

		if (list_kind != 1)
			ic_close(W() - margin - dp(24), y + rh / 2, dp(6), dp(2),
				 NV_FAINT);

		if (r + 1 < vis)
			list_hairline(lx, y + rh - dp(1), lw);
	}
}



/* ---------------- overflow menu ---------------- */

#define MENU_ROWS 8

static int menu_rh(void) { return dp(48); }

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
		"Exit",
	};
	for (int i = 0; i < MENU_ROWS; i++) {
		/* Row 7 is Exit (always danger); row 6 is the VPN toggle and
		 * greys out when no proxy is configured. */
		uint32_t col = i == 7 ? NV_DANGER : NV_TEXT;
		if (i == 6 && !proxy[0])
			col = NV_FAINT;
		int ly = y + dp(4) + i * rh;
		/* 0.927 em ascender: centre the em box in the 48 dp row. */
		nv_text(margin + dp(20), ly + (rh - 16 * 3) / 2, 3, col, labels[i]);
		if (i < MENU_ROWS - 1)
			nv_fill(margin + dp(20), ly + rh, w - dp(40), dp(1),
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
		draw_home_indicator();
	} else {
		draw_home_indicator();
	}
	if (menu_open)
		draw_menu();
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
	nv_ui_release();
	raise(SIGSTOP);
	/* resumed by nova-shell: take the display back and repaint */
	nv_ui_init();
	draw();
}

static void gesture(int kind)
{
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

	while (running) {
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
		} else if (ev == NV_EV_DRAG) {
			flinging = 0;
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
		} else if (ev == NV_EV_DROP) {
			if (view == V_PAGE && drag_y >= 0 && dabs(drag_v) > 0.12) {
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
