/* Host preview for nova-browser: mocks nova-ui on an in-memory canvas and
 * snapshots the start page / a list view / a rendered page to PPM.
 *   gcc -O1 -D_GNU_SOURCE -I../ui-kit -Ivendor -I. preview.c js.c wml.c \
 *       vendor/quickjs.c vendor/dtoa.c vendor/libregexp.c vendor/libunicode.c \
 *       -lm -o preview && ./preview
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "nova-ui.h"

#define PW 1080
#define PH 2340

static uint32_t canvas[PH][PW];
static struct nv_fb mock_fb = { .w = PW, .h = PH, .bpp = 32, .stride = PW * 4 };

const struct nv_fb *nv_fb(void) { return &mock_fb; }
void nv_present(void) {}

void nv_fill(int x, int y, int w, int h, uint32_t rgb)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > PW) w = PW - x;
	if (y + h > PH) h = PH - y;
	if (w <= 0 || h <= 0)
		return;
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++)
			canvas[y + j][x + i] = rgb;
}

void nv_blit_rgb(int x, int y, int w, int h, const uint8_t *rgb, int sw, int sh,
		 int cx, int cy, int cw, int ch)
{
	if (!rgb || w <= 0 || h <= 0 || sw <= 0 || sh <= 0)
		return;
	int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
	if (x0 < cx) x0 = cx;
	if (y0 < cy) y0 = cy;
	if (x1 > cx + cw) x1 = cx + cw;
	if (y1 > cy + ch) y1 = cy + ch;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > PW) x1 = PW;
	if (y1 > PH) y1 = PH;
	for (int yy = y0; yy < y1; yy++) {
		int sy = (int)((long)(yy - y) * sh / h);
		const uint8_t *srow = rgb + (size_t)sy * sw * 3;
		for (int xx = x0; xx < x1; xx++) {
			int sx = (int)((long)(xx - x) * sw / w);
			const uint8_t *p = srow + (size_t)sx * 3;
			canvas[yy][xx] = ((uint32_t)p[0] << 16) |
					 ((uint32_t)p[1] << 8) | p[2];
		}
	}
}

void nv_frame(int x, int y, int w, int h, int t, uint32_t rgb)
{
	nv_fill(x, y, w, t, rgb);
	nv_fill(x, y + h - t, w, t, rgb);
	nv_fill(x, y, t, h, rgb);
	nv_fill(x + w - t, y, t, h, rgb);
}

/* Real Roboto, the same face the device blits, so a preview measures the
 * way the layout does. The old 8x16 bitmap font was monospace and mapped
 * every diacritic to '?', which made every width in the preview a lie. */
#define STB_TRUETYPE_IMPLEMENTATION
#include "../ui-kit/preview-ttf.h"

void pv_blend(int x, int y, uint32_t rgb, int a)
{
	if (x < 0 || y < 0 || x >= PW || y >= PH)
		return;
	uint32_t bg = canvas[y][x];
	int r = (bg >> 16) & 255, g = (bg >> 8) & 255, b = bg & 255;
	int fr = (rgb >> 16) & 255, fg = (rgb >> 8) & 255, fb = rgb & 255;
	r += (fr - r) * a / 255;
	g += (fg - g) * a / 255;
	b += (fb - b) * a / 255;
	canvas[y][x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void nv_text_center(int y, int s, uint32_t rgb, const char *str)
{
	int x = (PW - nv_textw(s, str)) / 2;
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str)
{
	int x = xr - nv_textw(s, str);
	if (x < 0) x = 0;
	nv_text(x, y, s, rgb, str);
}

void nv_backlight(int level) { (void)level; }
int nv_poll(int *x, int *y) { (void)x; (void)y; return 0; }
int nv_gesture_kind(void) { return 0; }
int nv_gesture_strip_height(void) { return 170; }
int nv_back_strip_width(void) { return 90; }
int nv_status_strip_height(void) { return 150; }
void nv_capture_region(int x, int y, int w, int h)
{ (void)x; (void)y; (void)w; (void)h; }
int nv_wait(int ms) { (void)ms; return 0; }
int nv_ui_init(void) { return 0; }
void nv_ui_release(void) {}
int nv_read_int(const char *path, int def) { (void)path; return def; }
int nv_read_str(const char *path, char *buf, int len)
{ (void)path; if (len) buf[0] = 0; return -1; }

#define main browser_main
#include "main.c"
#undef main

static void dump(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); return; }
	fprintf(f, "P6\n%d %d\n255\n", PW, PH);
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			uint32_t c = canvas[y][x];
			unsigned char rgb[3] = { (c >> 16) & 0xff, (c >> 8) & 0xff, c & 0xff };
			fwrite(rgb, 1, 3, f);
		}
	fclose(f);
	printf("ppm: %s\n", path);
}

int main(int argc, char **argv)
{
	ui_u = 3;
	margin = dp(16);
	sbh = dp(24);

	/* optional: render a real HTML file through the JS DOM (or fallback parse) */
	if (argc > 1) {
		FILE *f = fopen(argv[1], "rb");
		static char html[2097152];
		int n = f ? (int)fread(html, 1, sizeof(html) - 1, f) : 0;
		if (f)
			fclose(f);
		html[n] = 0;
		if (argc > 2)
			snprintf(img_base, sizeof(img_base), "%s", argv[2]);
		else
			snprintf(img_base, sizeof(img_base), "file://%s", argv[1]);
		if (js_page_load(html, n, "https://preview.test/page.html")) {
			render_js_dom();
		} else {
			static char clean[2097152];
			int cn = sanitize_html(html, clean, sizeof(clean));
			parse_page(clean, (size_t)cn);
		}
		view = V_PAGE;
		draw();
		dump("page.ppm");
		js_page_close();
		return 0;
	}

	/* seed shortcuts and tabs without touching /opt on the host */
	nbmarks = 7;
	static const char *bm[][2] = {
		{ "YouTube", "https://youtube.com/" }, { "Facebook", "https://facebook.com/" },
		{ "VnExpress", "https://vnexpress.net/" }, { "Shopee", "https://shopee.vn/" },
		{ "Wikipedia", "https://wikipedia.org/" }, { "Google", "https://www.google.com/" },
		{ "Canva", "https://canva.com/" },
	};
	for (int i = 0; i < nbmarks; i++) {
		snprintf(bmarks[i].name, sizeof(bmarks[i].name), "%s", bm[i][0]);
		snprintf(bmarks[i].url, sizeof(bmarks[i].url), "%s", bm[i][1]);
		bmarks[i].col = bmark_cols[i % 12];
	}
	nvisits = 3;
	static const char *vis[][2] = {
		{ "https://vnexpress.net/", "VnExpress - Tin nhanh Viet Nam" },
		{ "https://wikipedia.org/", "Wikipedia" },
		{ "https://www.google.com/", "Google" },
	};
	for (int i = 0; i < 3; i++) {
		snprintf(visits[i].url, sizeof(visits[0].url), "%s", vis[i][0]);
		snprintf(visits[i].title, sizeof(visits[0].title), "%s", vis[i][1]);
		visits[i].when = 1765000000 + i * 3700;
	}
	ntabs = 3;
	cur_tab = 0;
	snprintf(tabs[0].url, sizeof(tabs[0].url), "https://vnexpress.net/");
	snprintf(tabs[0].title, sizeof(tabs[0].title), "VnExpress");
	snprintf(tabs[1].url, sizeof(tabs[1].url), "https://wikipedia.org/");
	snprintf(tabs[1].title, sizeof(tabs[1].title), "Wikipedia");
	snprintf(tabs[2].url, sizeof(tabs[2].url), "about:newtab");
	snprintf(tabs[2].title, sizeof(tabs[2].title), "New tab");
	snprintf(cur_url, sizeof(cur_url), "%s", tabs[0].url);
	snprintf(tabs[0].back[0], sizeof(tabs[0].back[0]), "https://google.com/");
	tabs[0].nb = 1;
	tabs[0].nf = 1;
	snprintf(tabs[0].fwd[0], sizeof(tabs[0].fwd[0]), "https://shopee.vn/");

	/* Seed the ICON cache (not page URLs) so the host preview never touches
	 * the network and exercises the same lookup as the real browser. */
	static const char *fav_urls[] = {
		"https://youtube.com/favicon.ico", "https://facebook.com/favicon.ico",
		"https://vnexpress.net/favicon.ico", "https://shopee.vn/favicon.ico",
		"https://wikipedia.org/favicon.ico", "https://www.google.com/favicon.ico",
		"https://canva.com/favicon.ico", "https://nova.test/favicon-32.png",
	};
	for (size_t k = 0; k < sizeof(fav_urls) / sizeof(fav_urls[0]); k++) {
		struct favicon *f = &favs[fav_next++];
		snprintf(f->url, sizeof(f->url), "%s", fav_urls[k]);
		f->w = f->h = 32;
		f->px = malloc(32 * 32 * 3);
		for (int y = 0; y < 32; y++)
			for (int x = 0; x < 32; x++) {
				unsigned char *p = f->px + ((size_t)y * 32 + x) * 3;
				p[0] = (unsigned char)(40 + k * 25 + x);
				p[1] = (unsigned char)(90 + k * 12 + y);
				p[2] = (unsigned char)(160 + k * 8);
			}
		f->state = 1;
	}

	view = V_HOME;
	draw(); dump("home.ppm");

	list_kind = 0;
	view = V_LIST;
	draw(); dump("list.ppm");
	list_kind = 1;
	draw(); dump("history.ppm");
	list_kind = 2;
	draw(); dump("tabs.ppm");

	/* a small article through the real parser */
	static const char *sample =
		"<html><head><title>Nova Browser</title>"
		"<meta name=\"description\" content=\"Trinh duyet NovaLinux: tab, bookmark, lich su, cache.\">"
		"<meta property=\"og:title\" content=\"Nova Browser - Metadata preview\">"
		"<meta property=\"og:image\" content=\"https://nova.test/og.png\">"
		"<meta name=\"theme-color\" content=\"#1A73E8\">"
		"<link rel=\"mask-icon\" href=\"https://nova.test/mask.svg\" color=\"#1A73E8\">"
		"<link rel=\"icon\" type=\"image/svg+xml\" href=\"https://nova.test/icon.svg\">"
		"<link rel=\"apple-touch-icon\" sizes=\"180x180\" href=\"https://nova.test/apple.png\">"
		"<link rel=\"icon\" type=\"image/png\" sizes=\"32x32\" href=\"https://nova.test/favicon-32.png\">"
		"</head><body>"
		"<h1>Nova Browser 2.0</h1>"
		"<p>Trang nay duoc ve theo tung pixel: cuon bang cach keo ngon tay, "
		"co thanh dia chi kieu Chrome, tab, bookmark, lich su va cache.</p>"
		"<h2>Tabs</h2><p>Moi tab co lich su tien/lui rieng. Cham vao so tab "
		"tren thanh cong cu de mo danh sach tab.</p>"
		"<h2>Cache</h2><p>Trang duoc luu trong /opt/state/nova-cache va mo lai "
		"tu cache khi con moi hoac khi mat mang.</p>"
		"<h2>Bookmarks</h2><p>Menu co Bookmark this page; danh sach bookmark "
		"cho phep xoa tung muc.</p>"
		"<p><a href=\"https://vnexpress.net/\">VnExpress</a> - "
		"<a href=\"https://wikipedia.org/\">Wikipedia</a></p>"
		"<h2>Networking</h2>"
		"<p>DNS looks up the host, TCP connects, TLS negotiates and HTTP "
		"fetches the document. The networking stack keeps a small disk cache "
		"keyed by URL so revisits are instant.</p>"
		"<h2>Rendering</h2>"
		"<p>HTML is parsed to a DOM, inline scripts run, the DOM is serialized "
		"and laid out as wrapped lines with per-style heights. Drawing works "
		"on the DRM framebuffer; a page flip presents each frame.</p>"
		"<h2>Scrolling</h2>"
		"<p>Finger drags stream as touch deltas and move the content pixel by "
		"pixel; releasing with speed starts a fling. The right edge shows a "
		"scroll indicator while the page is taller than the viewport.</p>"
		"<h2>History</h2>"
		"<p>Every tab keeps its own back and forward stack; visited pages are "
		"also stored in /opt/state/nova-history for the History screen.</p>"
		"<h2>Storage and sandbox</h2>"
		"<p>Bookmarks persist in /opt/state/nova-bookmarks, the cache in "
		"/opt/state/nova-cache. Each tab navigates independently, so a slow "
		"page never blocks switching to another one.</p>"
		"<h2>VPN</h2>"
		"<p>When a proxy is configured, wget receives http_proxy and "
		"https_proxy for both HTTP and HTTPS requests.</p>"
		"<h2>Search</h2>"
		"<p>Typing words instead of an address sends the query to "
		"DuckDuckGo HTML, which renders without scripts.</p>"
		"<h3>Bookmarks</h3>"
		"<p>The star in the menu toggles the current page; the list view has "
		"a delete control on every row.</p>"
		"<h3>Cache</h3>"
		"<p>A cached document younger than ten minutes is reused directly. "
		"Reload forces the network; offline loads fall back to the copy.</p>"
		"<h3>Tabs</h3>"
		"<p>Up to eight tabs; the switcher lists titles and addresses, and "
		"closing the active tab moves to its neighbour.</p>"
		"<h3>Touch</h3>"
		"<p>A still touch inside the content is a tap; moving it drags the "
		"page; leaving the bottom strip keeps system gestures working.</p>"
		"</body></html>";
	parse_page(sample, strlen(sample));
	printf("meta: favicon=%s og=%s desc=%s theme=%s\n",
	       doc.favicon, doc.og_title, doc.description, doc.theme_color);
	snprintf(cur_url, sizeof(cur_url), "https://nova.test/");
	snprintf(img_base, sizeof(img_base), "%s", cur_url);
	snprintf(tabs[0].url, sizeof(tabs[0].url), "%s", cur_url);
	snprintf(tabs[0].title, sizeof(tabs[0].title), "Nova Browser");
	snprintf(tabs[0].favicon, sizeof(tabs[0].favicon), "%s", doc.favicon);

	/* Current tab must carry the same icon the toolbar just picked. */
	list_kind = 2;
	view = V_LIST;
	draw(); dump("tabs-meta.ppm");

	view = V_PAGE;
	scroll = 0;
	draw(); dump("page.ppm");
	printf("page_h=%d lines=%d viewport=%d\n", page_h, doc.nlines,
	       page_view_h());

	scroll = page_h / 2;
	scroll_clamp();
	draw(); dump("page-scrolled.ppm");

	menu_open = 1;
	scroll = 0;
	draw(); dump("menu.ppm");
	menu_open = 0;

	/* Long press on an inline image: the sheet offers "Tải hình ảnh".
	 * Feed the image pipeline synthetic pixels so the hit test and the
	 * menu are exercised without a network fetch on the host. */
	{
		int ii = doc.nimages++;
		snprintf(doc.images[ii].url, sizeof(doc.images[ii].url),
			 "%s", "https://nova.test/photos/sunset.jpg");
		snprintf(doc.images[ii].alt, sizeof(doc.images[ii].alt),
			 "%s", "Sunset");
		int dim = 96;
		unsigned char *px = malloc((size_t)dim * dim * 3);
		for (int y = 0; y < dim; y++)
			for (int x = 0; x < dim; x++) {
				unsigned char *p = px + ((size_t)y * dim + x) * 3;
				p[0] = (unsigned char)(180 + x / 3);
				p[1] = (unsigned char)(60 + y / 2);
				p[2] = (unsigned char)(120 + (x + y) / 4);
			}
		img_px[ii] = px;
		img_w[ii] = img_h[ii] = dim;
		img_ok[ii] = 1;
		int li = doc.nlines++;
		memset(&doc.lines[li], 0, sizeof(doc.lines[li]));
		doc.lines[li].image = (int16_t)ii;
		doc.lines[li].link = -1;
		line_y[li] = page_h;
		int dw, dh, dx;
		page_h += img_geom(ii, &dw, &dh, &dx) + dp(8);
		scroll = line_y[li] - dp(16);
		scroll_clamp();
		ctx_img = ii;
		ctx_x = dx + dw / 2;
		ctx_y = content_y() - scroll + line_y[li] + IMG_VPAD + dh / 2;
		ctx_open = 1;
		draw(); dump("context-image.ppm");
		printf("ctx: img=%d x=%d y=%d line=%d scroll=%d\n",
		       ii, ctx_x, ctx_y, li, scroll);
		ctx_close();
	}

	/* Long press on a hyperlink: four Chrome-style tab actions. */
	{
		int li = -1;
		for (int i = 0; i < doc.nlines; i++)
			if (doc.lines[i].link >= 0) { li = i; break; }
		if (li >= 0) {
			resolve_url("https://nova.test/", doc.links[doc.lines[li].link].url,
				    ctx_link, sizeof(ctx_link));
			ctx_img = -1;
			ctx_build();
			scroll = line_y[li] - content_y() - dp(160);
			scroll_clamp();
			ctx_x = W() / 2;
			ctx_y = content_y() + dp(180);
			ctx_open = 1;
			draw(); dump("context-link.ppm");
			printf("link ctx: %s rows=%d\n", ctx_link, ctx_n);
			ctx_close();
		}
	}

	/* Long press on plain text: copy / Google search. */
	{
		int li = -1;
		for (int i = 0; i < doc.nlines; i++)
			if (doc.lines[i].n > 0 && doc.lines[i].link < 0 &&
			    doc.lines[i].image < 0) { li = i; break; }
		if (li >= 0) {
			scroll = line_y[li] - content_y() - dp(120);
			scroll_clamp();
			snprintf(ctx_text, sizeof(ctx_text), "%s", "NovaLinux");
			ctx_img = -1;
			ctx_link[0] = 0;
			ctx_build();
			ctx_x = W() / 2;
			ctx_y = content_y() + dp(140);
			ctx_open = 1;
			draw(); dump("context-text.ppm");
			printf("text ctx: rows=%d\n", ctx_n);
			ctx_close();
		}
	}

	/* light-theme pass: every role must still separate the same way */
	nv_theme_set_dark(0);
	view = V_HOME;
	draw(); dump("home-light.ppm");
	list_kind = 0;
	view = V_LIST;
	draw(); dump("list-light.ppm");
	view = V_PAGE;
	draw(); dump("page-light.ppm");
	nv_theme_set_dark(1);

	return 0;
}
