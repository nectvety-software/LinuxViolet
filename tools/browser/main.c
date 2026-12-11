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
#include "js.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "vendor/stb_image.h"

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

static void trunc_txt(char *dst, size_t dlen, const char *src, int maxpx, int s)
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
static char doc_buf[768 * 1024];  /* parser pool: text of the parsed page */
static char cur_url[192] = "about:home";
static char page_title_txt[64];
static char url_edit[128];
static int url_len;
static int editing;          /* keyboard visible */
static int kb_page;          /* 0 letters, 1 numbers */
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
	uint32_t bg = NV_PANEL2, fg = NV_TEXT;
	if (code == 3) {          /* GO */
		bg = NV_BLUE;
		fg = NV_ON_ACCENT;
	} else if (code != 0) {    /* special */
		bg = NV_PANEL;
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
	nv_fill(0, g.y, W(), g.h, NV_BG);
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
	nv_fill(0, g.y, W(), g.h, NV_PANEL);
	nv_fill(0, g.y, W(), 2, NV_DIVIDER);
	uint32_t bg = NV_PANEL;
	int cy = g.y + dp(16);
	static const char *labels[5] = { "Home", "Saved", "", "Tabs", "Menu" };
	for (int i = 0; i < 5; i++) {
		int cx = g.item / 2 + i * g.item;
		uint32_t col = (i == 0 && view == V_HOME) ? NV_BLUE :
			       (i == 1 && view == V_LIST && list_kind == 0) ? NV_BLUE :
			       (i == 3 && view == V_LIST && list_kind == 1) ? NV_BLUE : NV_DIM;
		if (i == 2) {
			disc(cx, cy - dp(2), dp(20), NV_BLUE);
			ic_plus(cx, cy - dp(2), dp(10), NV_ON_ACCENT);
		} else if (i == 0) {
			ic_home(cx, cy, dp(9), col, bg);
		} else if (i == 1) {
			ic_bookmark(cx, cy, dp(8), col, bg);
		} else if (i == 3) {
			ic_tabs(cx, cy, dp(7), col, bg);
			if (ntabs > 1) {
				char b[8];
				snprintf(b, sizeof(b), "%d", ntabs);
				disc(cx + dp(9), cy - dp(9), dp(7), NV_MAGENTA);
				nv_text(cx + dp(9) - nv_textw(1, b) / 2, cy - dp(9) - 8, 1,
					NV_ON_ACCENT, b);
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
	trunc_txt(nm, sizeof(nm), name, t, 2);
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
		trunc_txt(l, sizeof(l), chips[i], cw - dp(6), 2);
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
		nv_rrect_outline(margin, cy, w, chh, dp(16), dp(1), NV_BORDER);
		for (int j = 0; j < chh - 2; j++)
			nv_fill(margin + dp(1), cy + dp(1) + j, w - dp(2), 1,
				lerp(NV_ACCENT_SOFT, NV_PANEL, j, chh));
		nv_text(margin + dp(10), cy + dp(8), 3, NV_TEXT, "Nova Assistant");
		nv_text(margin + dp(10), cy + dp(26), 2, NV_DIM,
			"Engine Qeafbrowser v1.7 - no AI backend");
		nv_text_right(margin + w - dp(10), cy + dp(8), 3, NV_DIM, ">");
		static const char *acts[3] = { "Home", "Saved", "Exit" };
		int pw2 = (w - 4 * dp(6)) / 3;
		for (int i = 0; i < 3; i++) {
			int px = margin + dp(6) + i * (pw2 + dp(6));
			int py = cy + chh - dp(28);
			rrect(px, py, pw2, dp(20), dp(10), NV_PANEL2);
			nv_frame(px, py, pw2, dp(20), 2, NV_BORDER);
			char l[16];
			trunc_txt(l, sizeof(l), acts[i], pw2 - dp(6), 2);
			txtc(px, py, pw2, dp(20), 2, NV_DIM, l);
		}
	}

	/* recent pages */
	nv_text(margin, g.tabs_title_y, 3, NV_TEXT, "Recent pages");
	nv_text_right(W() - margin, g.tabs_title_y, 3, NV_DIM, ">");
	int ncards = nvisits < 3 ? nvisits : 3;
	if (ncards == 0)
		nv_text(margin, g.tabs_y + dp(10), 2, NV_DIM, "No recent pages");
	for (int i = 0; i < ncards; i++) {
		int x = margin + i * (g.tab_w + dp(10));
		int y = g.tabs_y;
		rrect(x, y, g.tab_w, g.tabs_h, dp(10), NV_BORDER);
		rrect(x + 2, y + 2, g.tab_w - 4, dp(52), dp(8), NV_PANEL2);
		ic_tabs(x + g.tab_w / 2, y + dp(26), dp(8), NV_BLUE, NV_PANEL2);
		char host[48];
		const char *sl = strstr(visits[nvisits - 1 - i].url, "://");
		snprintf(host, sizeof(host), "%s", sl ? sl + 3 :
			 visits[nvisits - 1 - i].url);
		char *slash = strchr(host, '/');
		if (slash) *slash = 0;
		char hl[32];
		trunc_txt(hl, sizeof(hl), host, g.tab_w - dp(8), 2);
		nv_text(x + dp(4), y + g.tabs_h - dp(24), 2, NV_TEXT, hl);
	}

	/* suggestion card */
	nv_text(margin, g.news_title_y, 3, NV_TEXT, "Suggested");
	rrect(margin, g.news_y, w, g.news_h, dp(12), NV_PANEL);
	rrect(margin + 2, g.news_y + 2, w - 4, g.news_h - 4, dp(10), NV_PANEL2);
	nv_text(margin + dp(8), g.news_y + dp(8), 3, NV_TEXT,
		"VnExpress - latest news");
	nv_text(margin + dp(8), g.news_y + dp(30), 2, NV_DIM,
		"vnexpress.net  -  tap to open");
	ic_tabs(margin + dp(8), g.news_y + dp(52), dp(6), NV_DIM, NV_PANEL2);
	int th2 = g.news_h - dp(16);
	rrect(margin + w - th2 - dp(8), g.news_y + dp(8), th2, th2, dp(8), 0xe6002d);
	txtc(margin + w - th2 - dp(8), g.news_y + dp(8), th2, th2, 5, 0xffffff, "V");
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

static void tb_geo(struct tb_geo *g)
{
	g->y = sbh;
	g->h = dp(52);
	g->cy = g->y + g->h / 2;
	g->pill_x = dp(92);
	g->pill_w = W() - 2 * dp(92);
	g->pill_h = dp(36);
	g->pill_y = g->y + (g->h - g->pill_h) / 2;
	g->rel_x = g->pill_x + g->pill_w - dp(20);
}

static void draw_title_bar(void)
{
	struct tb_geo g;
	tb_geo(&g);
	nv_fill(0, g.y, W(), g.h, NV_PANEL);
	nv_fill(0, g.y + g.h, W(), 2, NV_DIVIDER);
	struct tab *t = &tabs[cur_tab];
	uint32_t dim = NV_FAINT;
	ic_chevron(dp(22), g.cy, dp(7), dp(2), t->nb ? NV_TEXT : dim, -1);
	ic_chevron(dp(66), g.cy, dp(7), dp(2), t->nf ? NV_TEXT : dim, 1);

	rrect(g.pill_x, g.pill_y, g.pill_w, g.pill_h, g.pill_h / 2, NV_PANEL2);
	if (editing)
		nv_frame(g.pill_x, g.pill_y, g.pill_w, g.pill_h, 2, NV_BLUE);
	int secure = !strncmp(cur_url, "https://", 8);
	if (!editing)
		ic_lock(g.pill_x + dp(16), g.pill_y + g.pill_h / 2, dp(5),
			secure ? NV_GREEN : NV_WARN);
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
	trunc_txt(tr, sizeof(tr), shown, g.pill_w - dp(64), 2);
	nv_text(g.pill_x + dp(32), g.pill_y + (g.pill_h - 32) / 2, 2,
		editing ? NV_TEXT : NV_DIM, tr);
	if (!editing)
		ic_reload(g.rel_x, g.pill_y + g.pill_h / 2, dp(7), dp(2), NV_DIM,
			  NV_PANEL2);

	int tabs_x = W() - dp(88);
	ic_tabs(tabs_x + dp(14), g.cy, dp(7), NV_DIM, NV_PANEL);
	char cnt[8];
	snprintf(cnt, sizeof(cnt), "%d", ntabs);
	nv_text(tabs_x + dp(27), g.cy - dp(10), 2, NV_BLUE, cnt);
	ic_dots(W() - dp(22), g.cy, dp(3), NV_TEXT);
}

static void draw_list_bar(void)
{
	int tb = sbh + dp(56);
	nv_fill(0, sbh, W(), dp(56), NV_PANEL);
	ic_chevron(dp(22), sbh + dp(28), dp(7), dp(2), NV_TEXT, -1);
	const char *t = list_kind == 0 ? "Bookmarks" :
			list_kind == 1 ? "History" : "Tabs";
	nv_text(margin + dp(24), sbh + (dp(56) - 48) / 2, 3, NV_TEXT, t);
	if (list_kind == 1)
		nv_text_right(W() - margin, sbh + (dp(56) - 40) / 2, 2,
			      NV_DANGER, "Clear");
	else if (list_kind == 2)
		nv_text_right(W() - margin, sbh + (dp(56) - 40) / 2, 2,
			      NV_BLUE, "+ New");
	nv_fill(0, tb, W(), 2, NV_DIVIDER);
}

static int content_y(void)
{
	if (view == V_LIST)
		return sbh + dp(56) + dp(8);
	return sbh + dp(52) + dp(8);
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
			rrect(margin - dp(4), y - 2, W() - 2 * margin + dp(8), h, dp(4),
			      0x1a2a4a);
		uint32_t col = ln->link >= 0 ? NV_BLUE : style_color(st);
		nv_text(margin, y, s, col, tmp);
	}
	if (page_h > page_view_h() && page_view_h() > 0) {
		int track_top = top + dp(4), track_h = bottom - top - dp(8);
		int th = track_h * page_view_h() / page_h;
		if (th < dp(36)) th = dp(36);
		int mx = page_h - page_view_h();
		int ty = track_top + (track_h - th) * scroll / mx;
		nv_fill(W() - dp(6), ty, dp(3), th, 0x3a4a5a);
	}
	if (page_cached)
		nv_text_right(W() - margin, top + dp(2), 1, NV_DIM, "cached");
}

static void draw_list_view(void)
{
	int y = content_y() + dp(4);
	int rh = dp(48);
	list_clamp();
	if (list_kind == 0) {
		for (int r = 0; list_off + r < nbmarks &&
		     y + rh < content_bottom(); r++) {
			int i = list_off + r;
			rrect(margin, y, W() - 2 * margin, rh - 4, dp(8), NV_PANEL);
			int ic = dp(28);
			rrect(margin + dp(6), y + (rh - 4 - ic) / 2, ic, ic, dp(6),
			      bmarks[i].col);
			char l[2] = { bmarks[i].name[0], 0 };
			if (l[0] >= 'a' && l[0] <= 'z') l[0] -= 32;
			txtc(margin + dp(6), y + (rh - 4 - ic) / 2, ic, ic, 4, 0xffffff, l);
			nv_text(margin + dp(42), y + dp(4), 3, NV_TEXT, bmarks[i].name);
			char u[64];
			trunc_txt(u, sizeof(u), bmarks[i].url, W() - 3 * margin - dp(40), 1);
			nv_text(margin + dp(42), y + dp(24), 1, NV_DIM, u);
			ic_close(W() - margin - dp(20), y + (rh - 4) / 2, dp(6), dp(2),
				 NV_DIM);
			y += rh;
		}
		if (nbmarks == 0)
			nv_text(margin, y, 2, NV_DIM, "No bookmarks yet");
	} else if (list_kind == 1) {
		for (int r = 0; list_off + r < nvisits &&
		     y + rh < content_bottom(); r++) {
			int i = nvisits - 1 - list_off - r;
			rrect(margin, y, W() - 2 * margin, rh - 4, dp(8), NV_PANEL);
			ic_clock(margin + dp(20), y + (rh - 4) / 2, dp(8), dp(2),
				 NV_DIM, NV_PANEL);
			char u[80];
			trunc_txt(u, sizeof(u), visits[i].url, W() - 3 * margin - dp(40), 2);
			nv_text(margin + dp(42), y + dp(2), 2, NV_TEXT, u);
			char meta[72];
			time_t t = visits[i].when;
			struct tm tm;
			localtime_r(&t, &tm);
			if (visits[i].title[0])
				snprintf(meta, sizeof(meta), "%s  %02d/%02d %02d:%02d",
					 visits[i].title, tm.tm_mday, tm.tm_mon + 1,
					 tm.tm_hour, tm.tm_min);
			else
				snprintf(meta, sizeof(meta), "%02d/%02d %02d:%02d",
					 tm.tm_mday, tm.tm_mon + 1, tm.tm_hour,
					 tm.tm_min);
			char m2[72];
			trunc_txt(m2, sizeof(m2), meta, W() - 3 * margin - dp(40), 1);
			nv_text(margin + dp(42), y + dp(26), 1, NV_DIM, m2);
			y += rh;
		}
		if (nvisits == 0)
			nv_text(margin, y, 2, NV_DIM, "No history yet");
	} else {
		for (int r = 0; list_off + r < ntabs &&
		     y + rh < content_bottom(); r++) {
			int i = list_off + r;
			rrect(margin, y, W() - 2 * margin, rh - 4, dp(8),
			      i == cur_tab ? NV_PANEL2 : NV_PANEL);
			if (i == cur_tab)
				nv_frame(margin, y, W() - 2 * margin, rh - 4, 2, NV_BLUE);
			ic_tabs(margin + dp(20), y + (rh - 4) / 2, dp(6),
				i == cur_tab ? NV_BLUE : NV_DIM, NV_PANEL);
			char t[64], u[80];
			if (!tabs[i].title[0])
				title_from_url(tabs[i].url, t, sizeof(t));
			else
				snprintf(t, sizeof(t), "%s", tabs[i].title);
			char tt[64];
			trunc_txt(tt, sizeof(tt), t, W() - 3 * margin - dp(40), 2);
			nv_text(margin + dp(42), y + dp(2), 2, NV_TEXT, tt);
			trunc_txt(u, sizeof(u), tabs[i].url, W() - 3 * margin - dp(40), 1);
			nv_text(margin + dp(42), y + dp(26), 1, NV_DIM, u);
			ic_close(W() - margin - dp(20), y + (rh - 4) / 2, dp(6), dp(2),
				 NV_DIM);
			y += rh;
		}
	}
}

#define MENU_ROWS 8

static int menu_rh(void) { return dp(44); }

static int menu_y(void)
{
	int bottom = view == V_PAGE ? H() - dp(24) : H() - dp(24) - dp(56);
	return bottom - MENU_ROWS * menu_rh() - dp(8);
}

static void draw_menu(void)
{
	int rh = menu_rh();
	int y = menu_y();
	int w = W() - 2 * margin;
	rrect(margin, y, w, MENU_ROWS * rh, dp(14), NV_PANEL2);
	nv_frame(margin, y, w, MENU_ROWS * rh, 2, NV_BORDER);
	char vpn[48];
	char proxy[96];
	if (!vpn_config(proxy, sizeof(proxy)))
		snprintf(vpn, sizeof(vpn), "VPN: not configured");
	else
		snprintf(vpn, sizeof(vpn), "VPN: %s",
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
		uint32_t col = i == 7 ? NV_DANGER : NV_TEXT;
		if (i == 6 && !proxy[0])
			col = NV_DIM;
		nv_text(margin + dp(14), y + i * rh + (rh - 48) / 2, 3, col,
			labels[i]);
		if (i < MENU_ROWS - 1)
			nv_fill(margin + dp(8), y + (i + 1) * rh, w - dp(16), 1,
				NV_BORDER);
	}
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(48);
	int y = H() - dp(24) - dp(56) - dp(16) - h;
	int w = W() - 2 * margin;
	rrect(margin, y, w, h, dp(10), 0x30363d);
	char t[96];
	trunc_txt(t, sizeof(t), toast_msg, w - dp(24), 2);
	nv_text_center(y + h / 2, 2, 0xffffff, t);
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
		int rh = menu_rh(), my = menu_y();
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
		int y0 = content_y() + dp(4);
		int rh = dp(48);
		int idx = (y - y0) / rh;
		if (y < y0 || idx < 0)
			return;
		idx += list_off;
		int del = x > W() - margin - dp(30);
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
		if (y >= g.search_y && y < g.search_y + g.search_h) { url_begin(); return; }
		if (y >= g.chips_y && y < g.chips_y + g.chip_h) {
			int cw = (W() - 2 * margin - 3 * dp(8)) / 4;
			int i = (x - margin) / (cw + dp(8));
			if (i == 0) view = V_HOME;
			else if (i == 1) load_url("https://vnexpress.net/");
			else if (i == 2) open_list(0);
			else open_list(2);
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
				else if (i == 1) open_list(0);
				else running = 0;
			}
			return;
		}
		/* recent page cards */
		if (y >= g.tabs_y && y < g.tabs_y + g.tabs_h) {
			int i = (x - margin) / (g.tab_w + dp(10));
			if (i >= 0 && i < nvisits && i < 3)
				load_url(visits[nvisits - 1 - i].url);
			return;
		}
		/* suggestion card */
		if (y >= g.news_y && y < g.news_y + g.news_h) {
			load_url("https://vnexpress.net/");
			return;
		}
		return;
	}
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
	if (nv_ui_init() < 0)
		return 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1) ui_u = 1;
	margin = dp(16);
	sbh = dp(24);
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
