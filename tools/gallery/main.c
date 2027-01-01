/* nova-gallery - photo and screenshot gallery for NovaLinux.
 *
 * Scans /opt/state/DCIM (camera photos, Screenshots) plus /opt/Pictures,
 * shows a thumbnail grid and a full-screen viewer with left/right swipes.
 * JPEG/PNG decode via stb_image, drawing through the UI kit.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <math.h>

#include "nova-ui.h"
#include "nova-status.h"
#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

#define MAX_IMG   512
#define THUMB_SLOTS 24
#define THUMB_PX   400
#define DBG_DIR "/opt/state/debug"

static int ui_u;
static int margin, sbh;
static int running = 1;

static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }
static int top_h(void) { return sbh + dp(68); }
static int bottom_h(void)
{
	return dp(64) + nv_hi_default_safe_bottom(W(), H());
}

struct photo {
	char path[512];
	char name[128];
	long long size;
	time_t mtime;
};

static struct photo photos[MAX_IMG];
static int nphoto;

static int grid_scroll;

static int viewer;          /* 0 = grid, 1 = full screen */
static int cur;
static unsigned char *full_img;
static int fw, fh;
static int chrome = 1;
static int tab;             /* 0 Photos, 1 Search, 2 Library */
static unsigned char fav[MAX_IMG];
static int viewer_info;
static char toast_msg[160];
static int64_t toast_until;

struct thumb {
	int idx;
	int64_t used;
	unsigned char *rgb;
	int w, h;
	int failed;
};
static struct thumb thumbs[THUMB_SLOTS];
static int64_t thumb_clock;
#define THUMB_QMAX 96
static int thumb_q[THUMB_QMAX];
static int thumb_qh, thumb_qt, thumb_qn;

static void thumb_q_reset(void) { thumb_qh = thumb_qt = thumb_qn = 0; }
static int thumb_q_has(int idx)
{
	for (int i = 0; i < thumb_qn; i++)
		if (thumb_q[(thumb_qh + i) % THUMB_QMAX] == idx)
			return 1;
	return 0;
}
static void thumb_enqueue(int idx)
{
	if (idx < 0 || idx >= nphoto || thumb_qn >= THUMB_QMAX || thumb_q_has(idx))
		return;
	thumb_q[thumb_qt] = idx;
	thumb_qt = (thumb_qt + 1) % THUMB_QMAX;
	thumb_qn++;
}
static int thumb_pop(void)
{
	if (thumb_qn <= 0)
		return -1;
	int idx = thumb_q[thumb_qh];
	thumb_qh = (thumb_qh + 1) % THUMB_QMAX;
	thumb_qn--;
	return idx;
}

static void free_thumb(struct thumb *t)
{
	free(t->rgb);
	t->rgb = NULL;
	t->idx = -1;
	t->w = t->h = 0;
	t->failed = 0;
}
static void thumbs_reset(void)
{
	for (int i = 0; i < THUMB_SLOTS; i++)
		free_thumb(&thumbs[i]);
	thumb_q_reset();
}

static int ends_ci(const char *s, const char *suf)
{
	size_t ls = strlen(s), lf = strlen(suf);
	if (ls < lf)
		return 0;
	return strcasecmp(s + ls - lf, suf) == 0;
}

static int is_image(const char *name)
{
	return ends_ci(name, ".png") || ends_ci(name, ".jpg") ||
	       ends_ci(name, ".jpeg") || ends_ci(name, ".bmp") ||
	       ends_ci(name, ".gif");
}

static void scan_dir(const char *dir, int depth)
{
	if (nphoto >= MAX_IMG || depth > 3)
		return;
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && nphoto < MAX_IMG) {
		if (de->d_name[0] == '.')
			continue;
		char p[512];
		snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
		struct stat st;
		if (stat(p, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			scan_dir(p, depth + 1);
			continue;
		}
		if (!is_image(de->d_name))
			continue;
		struct photo *ph = &photos[nphoto];
		snprintf(ph->path, sizeof(ph->path), "%s", p);
		snprintf(ph->name, sizeof(ph->name), "%s", de->d_name);
		ph->size = st.st_size;
		ph->mtime = st.st_mtime;
		nphoto++;
	}
	closedir(d);
}

static int photo_cmp(const void *pa, const void *pb)
{
	const struct photo *a = pa, *b = pb;
	if (a->mtime != b->mtime)
		return a->mtime < b->mtime ? 1 : -1;
	return strcmp(a->name, b->name);
}

static void scan_all(void)
{
	nphoto = 0;
	scan_dir("/opt/state/DCIM", 0);
	scan_dir("/opt/Pictures", 0);
	scan_dir("/opt/DCIM", 0);
	qsort(photos, nphoto, sizeof(photos[0]), photo_cmp);
	/* newest first already; strip duplicate paths */
	int w = 0;
	for (int i = 0; i < nphoto; i++) {
		int dup = 0;
		for (int k = 0; k < w; k++)
			if (!strcmp(photos[k].path, photos[i].path)) {
				dup = 1;
				break;
			}
		if (!dup && w != i)
			photos[w] = photos[i];
		if (!dup)
			w++;
	}
	nphoto = w;
	thumbs_reset();
}

/* ---------------- image decode ---------------- */

static unsigned char *load_scaled(const char *path, int *ow, int *oh,
				  int maxdim)
{
	int w = 0, h = 0, comp = 0;
	stbi_uc *px = stbi_load(path, &w, &h, &comp, 3);
	if (!px)
		return NULL;
	if (maxdim <= 0 || (w <= maxdim && h <= maxdim)) {
		*ow = w;
		*oh = h;
		return px;
	}
	int nw, nh;
	if (w >= h) {
		nw = maxdim;
		nh = (int)((long)h * maxdim / w);
	} else {
		nh = maxdim;
		nw = (int)((long)w * maxdim / h);
	}
	if (nh < 1)
		nh = 1;
	if (nw < 1)
		nw = 1;
	unsigned char *out = malloc((size_t)nw * nh * 3);
	if (!out) {
		stbi_image_free(px);
		return NULL;
	}
	for (int y = 0; y < nh; y++) {
		int sy = y * h / nh;
		const unsigned char *s = px + (size_t)sy * w * 3;
		unsigned char *d = out + (size_t)y * nw * 3;
		for (int x = 0; x < nw; x++) {
			const unsigned char *p = s + (size_t)(x * w / nw) * 3;
			d[x * 3] = p[0];
			d[x * 3 + 1] = p[1];
			d[x * 3 + 2] = p[2];
		}
	}
	stbi_image_free(px);
	*ow = nw;
	*oh = nh;
	return out;
}

/* Cache-only lookup: missing visible cells are queued so the main loop can
 * decode one thumbnail per idle tick while the grid stays interactive. */
static unsigned char *thumb_for(int idx, int *out_w, int *out_h)
{
	if (idx < 0 || idx >= nphoto)
		return NULL;
	for (int i = 0; i < THUMB_SLOTS; i++)
		if (thumbs[i].idx == idx) {
			thumbs[i].used = ++thumb_clock;
			if (thumbs[i].failed || !thumbs[i].rgb)
				return NULL;
			*out_w = thumbs[i].w;
			*out_h = thumbs[i].h;
			return thumbs[i].rgb;
		}
	thumb_enqueue(idx);
	return NULL;
}

static int thumb_load_one(void)
{
	int idx = thumb_pop();
	if (idx < 0 || idx >= nphoto)
		return 0;
	for (int i = 0; i < THUMB_SLOTS; i++)
		if (thumbs[i].idx == idx && thumbs[i].rgb)
			return 0;
	int slot = 0;
	for (int i = 1; i < THUMB_SLOTS; i++)
		if (thumbs[i].used < thumbs[slot].used)
			slot = i;
	int w = 0, h = 0;
	unsigned char *rgb = load_scaled(photos[idx].path, &w, &h, THUMB_PX);
	free_thumb(&thumbs[slot]);
	thumbs[slot].idx = idx;
	thumbs[slot].rgb = rgb;
	thumbs[slot].w = w;
	thumbs[slot].h = h;
	thumbs[slot].used = ++thumb_clock;
	thumbs[slot].failed = (!rgb || w <= 0 || h <= 0) ? 1 : 0;
	if (thumbs[slot].failed) {
		free(rgb);
		thumbs[slot].rgb = NULL;
		thumbs[slot].w = thumbs[slot].h = 0;
	}
	return 1;
}

static void load_full(int i)
{
	free(full_img);
	full_img = NULL;
	fw = fh = 0;
	if (i < 0 || i >= nphoto)
		return;
	full_img = load_scaled(photos[i].path, &fw, &fh, 0);
	if (!full_img) {
		/* fall back to fit-scaled decode for very large images */
		full_img = load_scaled(photos[i].path, &fw, &fh, 1800);
	}
}

/* ---------------- drawing ---------------- */

#define COLS 4
#define IC_PHOTO_LIBRARY 0xE413
#define IC_PHOTO 0xE410
#define IC_SEARCH 0xE8B6
#define IC_ADD 0xE145
#define IC_COLLECTIONS 0xE3B6
#define IC_CAMERA 0xE412
#define IC_BACK 0xE5C4
#define IC_ACCOUNT 0xE853
#define IC_FAVORITE 0xE87D
#define IC_FAVORITE_BORDER 0xE87E
#define IC_SHARE 0xE80D
#define IC_EDIT 0xE3C9
#define IC_INFO 0xE88E
#define IC_MORE 0xE5D4
#define IC_IMAGE 0xE3F4
#define IC_CHEVRON 0xE5CC
#define IC_PEOPLE 0xE7FB
#define IC_PLACE 0xE55F
#define IC_LABEL 0xE892
#define IC_HISTORY 0xE889

static void circle(int cx, int cy, int r, uint32_t col)
{
	if (r < 1)
		return;
	for (int dy = -r; dy <= r; dy++) {
		int dx = 0;
		while ((dx + 1) * (dx + 1) + dy * dy <= r * r)
			dx++;
		nv_fill(cx - dx, cy + dy, 2 * dx + 1, 1, col);
	}
}

static void mic(int cx, int cy, int size, uint32_t cp, uint32_t col)
{
	nv_icon(cx, cy, size, col, cp);
}

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void toast(const char *msg)
{
	snprintf(toast_msg, sizeof(toast_msg), "%s", msg);
	toast_until = now_ms() + 2200;
}

static void draw_rgb_rect(int x, int y, int w, int h,
			  const unsigned char *rgb, int sw, int sh,
			  int clip_x0, int clip_y0, int clip_x1, int clip_y1)
{
	if (!rgb || w <= 0 || h <= 0)
		return;
	const struct nv_fb *fb = nv_fb();
	int x0 = x < clip_x0 ? clip_x0 : x;
	int y0 = y < clip_y0 ? clip_y0 : y;
	int x1 = x + w > clip_x1 ? clip_x1 : x + w;
	int y1 = y + h > clip_y1 ? clip_y1 : y + h;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > fb->w) x1 = fb->w;
	if (y1 > fb->h) y1 = fb->h;
	if (x0 >= x1 || y0 >= y1)
		return;
	for (int yy = y0; yy < y1; yy++) {
		int sy = (int)((long)(yy - y) * sh / h);
		const unsigned char *s = rgb + (size_t)sy * sw * 3;
		if (fb->rgb565) {
			uint16_t *row = (uint16_t *)(fb->mem +
				(size_t)yy * fb->stride);
			for (int xx = x0; xx < x1; xx++) {
				int sx = (int)((long)(xx - x) * sw / w);
				const unsigned char *p = s + (size_t)sx * 3;
				row[xx] = (uint16_t)(((p[0] >> 3) << 11) |
						   ((p[1] >> 2) << 5) | (p[2] >> 3));
			}
		} else {
			uint32_t *row = (uint32_t *)(fb->mem +
				(size_t)yy * fb->stride);
			for (int xx = x0; xx < x1; xx++) {
				int sx = (int)((long)(xx - x) * sw / w);
				const unsigned char *p = s + (size_t)sx * 3;
				row[xx] = ((uint32_t)p[0] << 16) |
					 ((uint32_t)p[1] << 8) | p[2];
			}
		}
	}
}

static int corner_inset(int dy, int h, int rad)
{
	if (rad <= 0 || dy < 0 || dy >= h)
		return 0;
	int cy;
	if (dy < rad)
		cy = rad - dy;
	else if (dy >= h - rad)
		cy = dy - (h - rad) + 1;
	else
		return 0;
	if (cy < 0)
		cy = 0;
	if (cy > rad)
		cy = rad;
	return rad - (int)sqrt((double)(rad * rad - cy * cy));
}

/* Center-cropped square thumbnail with rounded corners, clipped vertically
 * to the scrolling grid area. */
static void draw_rgb_cover(int x, int y, int w, int h,
			   const unsigned char *rgb, int sw, int sh,
			   int rad, int clip_y0, int clip_y1)
{
	if (!rgb || w <= 0 || h <= 0 || sw <= 0 || sh <= 0)
		return;
	const struct nv_fb *fb = nv_fb();
	double scale = (double)w / sw > (double)h / sh ? (double)w / sw
							: (double)h / sh;
	int cw = (int)(w / scale);
	int ch = (int)(h / scale);
	if (cw < 1) cw = 1;
	if (ch < 1) ch = 1;
	int ox = (sw - cw) / 2;
	int oy = (sh - ch) / 2;
	for (int dy = 0; dy < h; dy++) {
		int yy = y + dy;
		if (yy < clip_y0 || yy >= clip_y1 || yy < 0 || yy >= fb->h)
			continue;
		int ins = corner_inset(dy, h, rad);
		int sy = oy + (int)((long)dy * ch / h);
		if (sy < 0) sy = 0;
		if (sy >= sh) sy = sh - 1;
		const unsigned char *s = rgb + (size_t)sy * sw * 3;
		if (fb->rgb565) {
			uint16_t *row = (uint16_t *)(fb->mem +
				(size_t)yy * fb->stride);
			for (int dx = ins; dx < w - ins; dx++) {
				int xx = x + dx;
				if (xx < 0 || xx >= fb->w)
					continue;
				int sx = ox + (int)((long)dx * cw / w);
				const unsigned char *p = s + (size_t)sx * 3;
				row[xx] = (uint16_t)(((p[0] >> 3) << 11) |
						   ((p[1] >> 2) << 5) | (p[2] >> 3));
			}
		} else {
			uint32_t *row = (uint32_t *)(fb->mem +
				(size_t)yy * fb->stride);
			for (int dx = ins; dx < w - ins; dx++) {
				int xx = x + dx;
				if (xx < 0 || xx >= fb->w)
					continue;
				int sx = ox + (int)((long)dx * cw / w);
				const unsigned char *p = s + (size_t)sx * 3;
				row[xx] = ((uint32_t)p[0] << 16) |
					 ((uint32_t)p[1] << 8) | p[2];
			}
		}
	}
}

static const char *trunc_text(const char *s, int maxw, int scale)
{
	static char out[256];
	snprintf(out, sizeof(out), "%s", s);
	while (out[0] && nv_textw(scale, out) > maxw)
		out[strlen(out) - 1] = 0;
	return out;
}

static int same_day(time_t a, time_t b)
{
	struct tm ta, tb;
	localtime_r(&a, &ta);
	localtime_r(&b, &tb);
	return ta.tm_year == tb.tm_year && ta.tm_yday == tb.tm_yday;
}

static void date_label(time_t t, char *out, int n)
{
	time_t now = time(NULL);
	if (same_day(t, now)) {
		snprintf(out, n, "Hôm nay");
		return;
	}
	if (same_day(t, now - 86400)) {
		snprintf(out, n, "Hôm qua");
		return;
	}
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(out, n, "%d thg %d, %d", tm.tm_mday, tm.tm_mon + 1,
		 tm.tm_year + 1900);
}

static void date_full(time_t t, char *out, int n)
{
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(out, n, "%d thg %d, %d · %02d:%02d", tm.tm_mday,
		 tm.tm_mon + 1, tm.tm_year + 1900, tm.tm_hour, tm.tm_min);
}

static int grid_gap(void) { return dp(2); }
static int grid_cell(void)
{
	int g = grid_gap();
	return (W() - 5 * g) / COLS;
}

static int grid_total_h(void)
{
	int y = 0, i = 0;
	int cell = grid_cell(), gap = grid_gap();
	while (i < nphoto) {
		int j = i + 1;
		while (j < nphoto && same_day(photos[i].mtime, photos[j].mtime))
			j++;
		y += dp(38);
		int rows = (j - i + COLS - 1) / COLS;
		y += rows * (cell + gap);
		i = j;
	}
	return y + dp(8);
}

static int grid_max_scroll(void)
{
	int gh = H() - top_h() - bottom_h();
	int maxs = grid_total_h() - gh;
	return maxs > 0 ? maxs : 0;
}

static void draw_header(const char *title)
{
	nv_fill(0, 0, W(), top_h(), NV_BG);
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
	nv_text(margin, sbh + dp(10), 5, NV_TEXT, title);
	int iy = sbh + dp(30);
	mic(W() - margin - dp(74), iy, dp(34), IC_SEARCH, NV_DIM);
	mic(W() - margin - dp(24), iy, dp(34), IC_ACCOUNT, NV_DIM);
}

static void draw_bottom(void)
{
	int by = H() - bottom_h();
	nv_fill(0, by, W(), bottom_h(), NV_BG);
	nv_fill(0, by, W(), 1, NV_DIVIDER);
	static const unsigned cp[4] = {
		IC_PHOTO_LIBRARY, IC_SEARCH, IC_ADD, IC_COLLECTIONS
	};
	static const char *labels[4] = { "Ảnh", "Tìm kiếm", "", "Thư viện" };
	for (int i = 0; i < 4; i++) {
		int cx = W() / 8 + i * (W() / 4);
		if (i == 2) {
			circle(cx, by + dp(32), dp(22), NV_ACCENT);
			mic(cx, by + dp(32), dp(32), IC_ADD, NV_ON_ACCENT);
			continue;
		}
		int active = (tab == 0 && i == 0) || (tab == 1 && i == 1) ||
			     (tab == 2 && i == 3);
		uint32_t col = active ? NV_ACCENT : NV_DIM;
		mic(cx, by + dp(24), dp(32), cp[i], col);
		int lw = nv_textw(2, labels[i]);
		nv_text(cx - lw / 2, by + dp(42), 2, col, labels[i]);
	}
}

static void draw_toast(void)
{
	if (!toast_msg[0] || now_ms() > toast_until)
		return;
	int tw = nv_textw(2, toast_msg);
	int bw = tw + dp(28);
	if (bw > W() - dp(24))
		bw = W() - dp(24);
	int bh = dp(38);
	int x = (W() - bw) / 2;
	int y = viewer ? H() - dp(100) : H() - bottom_h() - dp(52);
	uint32_t bgc = nv_mix(NV_TEXT, NV_BG, 72);
	nv_rrect(x, y, bw, bh, bh / 2, bgc);
	nv_text(x + dp(14), y + (bh - 16 * 2) / 2, 2, NV_BG,
		trunc_text(toast_msg, bw - dp(28), 2));
}

static void draw_grid(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_header("Ảnh");
	int gy = top_h();
	int gh = H() - top_h() - bottom_h();
	int cell = grid_cell(), gap = grid_gap();
	int maxs = grid_max_scroll();
	if (grid_scroll > maxs) grid_scroll = maxs;
	if (grid_scroll < 0) grid_scroll = 0;

	int y = gy - grid_scroll;
	int i = 0;
	while (i < nphoto) {
		int j = i + 1;
		while (j < nphoto && same_day(photos[i].mtime, photos[j].mtime))
			j++;
		int hh = dp(38);
		if (y >= gy && y < gy + gh) {
			char lbl[64];
			date_label(photos[i].mtime, lbl, sizeof(lbl));
			nv_text(margin, y + dp(7), 3, NV_TEXT, lbl);
		}
		y += hh;
		int k = i;
		while (k < j) {
			if (y < gy + gh && y + cell > gy) {
				for (int c = 0; c < COLS && k + c < j; c++) {
					int x = gap + c * (cell + gap);
					int tw = 0, th = 0;
					unsigned char *t = thumb_for(k + c, &tw, &th);
					if (t && tw > 0 && th > 0) {
						draw_rgb_cover(x, y, cell, cell, t,
							       tw, th, dp(8), gy, gy + gh);
					} else {
						nv_rrect(x, y, cell, cell, dp(8), NV_PANEL2);
						mic(x + cell / 2, y + cell / 2,
						    dp(30), IC_IMAGE, NV_DIM);
					}
				}
			}
			y += cell + gap;
			k += COLS;
		}
		i = j;
	}
	if (!nphoto) {
		mic(W() / 2, gy + dp(130), dp(70), IC_PHOTO_LIBRARY, NV_FAINT);
		nv_text_center(gy + dp(190), 3, NV_TEXT, "Chưa có ảnh");
		nv_text_center(gy + dp(228), 2, NV_DIM,
			       "Ảnh chụp từ Camera và ảnh chụp màn hình");
	}
	draw_bottom();
}

static int count_screenshots(void)
{
	int n = 0;
	for (int i = 0; i < nphoto; i++)
		if (strstr(photos[i].path, "Screenshot") ||
		    strstr(photos[i].path, "screenshot"))
			n++;
	return n;
}

static int count_camera(void)
{
	int n = 0;
	for (int i = 0; i < nphoto; i++)
		if (strstr(photos[i].path, "/DCIM"))
			n++;
	return n;
}

static void draw_search_tab(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_header("Tìm kiếm");
	int y = top_h() + dp(2);
	int sx = margin, sy = y, sw = W() - 2 * margin, sh = dp(52);
	nv_rrect(sx, sy, sw, sh, sh / 2, NV_PANEL2);
	mic(sx + dp(24), sy + sh / 2, dp(30), IC_SEARCH, NV_DIM);
	nv_text(sx + dp(54), sy + (sh - 16 * 3) / 2, 3, NV_DIM,
		"Tìm ảnh của bạn");
	y += sh + dp(18);

	const char *chips[] = { "Mọi ảnh", "Ảnh chụp màn hình", "Máy ảnh" };
	int x = margin;
	for (int i = 0; i < 3; i++) {
		int cw = nv_textw(2, chips[i]) + dp(30);
		if (x + cw > W() - margin)
			break;
		nv_rrect(x, y, cw, dp(38), dp(19),
			 i == 0 ? NV_ACCENT_SOFT : NV_PANEL);
		nv_text(x + dp(15), y + (dp(38) - 32) / 2, 2,
			i == 0 ? NV_ACCENT : NV_TEXT, chips[i]);
		x += cw + dp(10);
	}
	y += dp(38) + dp(26);

	nv_text(margin, y, 3, NV_TEXT, "Khám phá");
	y += dp(44);
	static const unsigned icp[3] = { IC_PEOPLE, IC_PLACE, IC_LABEL };
	static const char *titles[3] = {
		"Mọi người & thú cưng", "Địa điểm", "Chủ đề"
	};
	static const char *subs[3] = {
		"Tìm ảnh theo khuôn mặt", "Tìm ảnh theo nơi chụp",
		"Phân loại theo nội dung"
	};
	for (int i = 0; i < 3; i++) {
		int h = dp(76);
		nv_rrect(margin, y, W() - 2 * margin, h, dp(18), NV_PANEL);
		circle(margin + dp(36), y + h / 2, dp(24), NV_PANEL2);
		mic(margin + dp(36), y + h / 2, dp(28), icp[i], NV_ACCENT);
		nv_text(margin + dp(76), y + dp(12), 3, NV_TEXT, titles[i]);
		nv_text(margin + dp(76), y + dp(44), 2, NV_DIM, subs[i]);
		mic(W() - margin - dp(24), y + h / 2, dp(24), IC_CHEVRON, NV_DIM);
		y += h + dp(10);
	}
	draw_bottom();
}

static void draw_library_tab(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_header("Thư viện");
	int y = top_h() + dp(4);
	int w = W() - 2 * margin;

	/* Photos card */
	int h = dp(86);
	nv_rrect(margin, y, w, h, dp(18), NV_PANEL);
	circle(margin + dp(40), y + h / 2, dp(28), NV_ACCENT_SOFT);
	mic(margin + dp(40), y + h / 2, dp(30), IC_PHOTO_LIBRARY, NV_ACCENT);
	nv_text(margin + dp(84), y + dp(14), 3, NV_TEXT, "Ảnh");
	char sub[64];
	snprintf(sub, sizeof(sub), "%d mục", nphoto);
	nv_text(margin + dp(84), y + dp(48), 2, NV_DIM, sub);
	mic(W() - margin - dp(28), y + h / 2, dp(26), IC_CHEVRON, NV_DIM);
	y += h + dp(20);

	nv_text(margin, y, 3, NV_TEXT, "Album");
	y += dp(44);
	int shots = count_screenshots();
	int cams = count_camera();
	const char *names[2] = { "Ảnh chụp màn hình", "Máy ảnh" };
	int counts[2] = { shots, cams > shots ? cams - shots : cams };
	static const unsigned aicp[2] = { IC_PHOTO, IC_CAMERA };
	for (int i = 0; i < 2; i++) {
		int rh = dp(74);
		nv_rrect(margin, y, w, rh, dp(16), NV_PANEL);
		circle(margin + dp(36), y + rh / 2, dp(22), NV_PANEL2);
		mic(margin + dp(36), y + rh / 2, dp(26), aicp[i], NV_DIM);
		nv_text(margin + dp(72), y + dp(10), 3, NV_TEXT, names[i]);
		char cbuf[48];
		snprintf(cbuf, sizeof(cbuf), "%d ảnh", counts[i]);
		nv_text(margin + dp(72), y + dp(42), 2, NV_DIM, cbuf);
		mic(W() - margin - dp(24), y + rh / 2, dp(24), IC_CHEVRON, NV_DIM);
		y += rh + dp(10);
	}
	draw_bottom();
}

static void draw_info_panel(void)
{
	if (!viewer_info || cur < 0 || cur >= nphoto)
		return;
	int w = W() - 2 * margin;
	int h = dp(180);
	int x = margin;
	int y = H() - dp(78) - dp(18) - h;
	nv_rrect(x, y, w, h, dp(18), NV_PANEL);
	nv_text(x + dp(20), y + dp(16), 3, NV_TEXT,
		trunc_text(photos[cur].name, w - dp(40), 3));
	char line[128];
	snprintf(line, sizeof(line), "%dx%d  ·  %.2f MB", fw, fh,
		 (double)photos[cur].size / 1e6);
	nv_text(x + dp(20), y + dp(56), 2, NV_DIM, line);
	char df[96];
	date_full(photos[cur].mtime, df, sizeof(df));
	nv_text(x + dp(20), y + dp(86), 2, NV_DIM, df);
	nv_text(x + dp(20), y + dp(116), 2, NV_DIM,
		trunc_text(photos[cur].path, w - dp(40), 2));
	nv_text(x + dp(20), y + dp(146), 2, NV_ACCENT, "Thông tin ảnh");
}

static void draw_viewer(void)
{
	nv_fill(0, 0, W(), H(), 0x000000);
	if (full_img && cur >= 0 && cur < nphoto) {
		int dw = W(), dh = W() * fh / (fw ? fw : 1);
		if (dh > H()) {
			dh = H();
			dw = H() * fw / (fh ? fh : 1);
		}
		int ox = (W() - dw) / 2;
		int oy = (H() - dh) / 2;
		draw_rgb_rect(ox, oy, dw, dh, full_img, fw, fh, 0, 0, W(), H());
	} else {
		nv_text_center(H() / 2, 2, NV_DIM, "Không mở được ảnh");
	}
	if (!chrome)
		return;

	int topb = sbh + dp(64);
	nv_fill(0, 0, W(), topb, 0x080808);
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, 0xFFFFFF, 0xB8B8BC);
	mic(margin + dp(8), sbh + dp(30), dp(34), IC_BACK, 0xFFFFFF);
	if (cur >= 0 && cur < nphoto) {
		char d[64];
		date_full(photos[cur].mtime, d, sizeof(d));
		int dw = nv_textw(2, d);
		nv_text((W() - dw) / 2, sbh + dp(8), 2, 0xFFFFFF, d);
		int namew = W() - 2 * margin - dp(150);
		mic(W() - margin - dp(76), sbh + dp(30), dp(32),
		    fav[cur] ? IC_FAVORITE : IC_FAVORITE_BORDER,
		    fav[cur] ? 0xFF6B6B : 0xFFFFFF);
		mic(W() - margin - dp(24), sbh + dp(30), dp(32),
		    IC_MORE, 0xFFFFFF);
		int nw = nv_textw(2, photos[cur].name);
		int nx = (W() - nw) / 2;
		if (nx < margin + dp(48))
			nx = margin + dp(48);
		nv_text(nx, sbh + dp(34), 2, 0xC8C8CE,
			trunc_text(photos[cur].name, namew, 2));
	}

	int by = H() - dp(78);
	nv_fill(0, by, W(), dp(78), 0x080808);
	static const unsigned cp[4] = {
		IC_SHARE, IC_EDIT, IC_FAVORITE, IC_INFO
	};
	static const char *labels[4] = {
		"Chia sẻ", "Sửa", "Yêu thích", "Thông tin"
	};
	for (int i = 0; i < 4; i++) {
		int cx = W() / 8 + i * (W() / 4);
		int isfav = i == 2 && cur >= 0 && cur < nphoto && fav[cur];
		int isinfo = i == 3 && viewer_info;
		uint32_t col = isfav ? 0xFF6B6B : (isinfo ? NV_ACCENT : 0xFFFFFF);
		unsigned c = i == 2 && cur >= 0 && cur < nphoto && fav[cur]
				     ? IC_FAVORITE
				     : cp[i];
		mic(cx, by + dp(26), dp(30), c, col);
		int lw = nv_textw(2, labels[i]);
		nv_text(cx - lw / 2, by + dp(50), 2, col, labels[i]);
	}
	draw_info_panel();
}

static void debug_frame(void)
{
	if (access(DBG_DIR "/want_frame", F_OK) != 0)
		return;
	unlink(DBG_DIR "/want_frame");
	const struct nv_fb *f = nv_fb();
	FILE *fp = fopen(DBG_DIR "/frame.ppm", "wb");
	if (!fp)
		return;
	fprintf(fp, "P6\n%d %d\n255\n", f->w, f->h);
	for (int y = 0; y < f->h; y++) {
		if (f->rgb565) {
			const uint16_t *row = (const uint16_t *)(f->mem +
				(size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint16_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(((v >> 11) & 0x1f) * 255 / 31),
					(unsigned char)(((v >> 5) & 0x3f) * 255 / 63),
					(unsigned char)((v & 0x1f) * 255 / 31) };
				fwrite(p, 1, 3, fp);
			}
		} else {
			const uint32_t *row = (const uint32_t *)(f->mem +
				(size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint32_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(v >> 16),
					(unsigned char)(v >> 8),
					(unsigned char)v };
				fwrite(p, 1, 3, fp);
			}
		}
	}
	fclose(fp);
}

static void draw(void)
{
	if (viewer)
		draw_viewer();
	else if (tab == 1)
		draw_search_tab();
	else if (tab == 2)
		draw_library_tab();
	else
		draw_grid();
	draw_toast();
	nv_present();
	debug_frame();
}

/* ---------------- input ---------------- */

static int in_rect(int x, int y, int rx, int ry, int rw, int rh)
{
	return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static void open_viewer(int i)
{
	if (i < 0 || i >= nphoto)
		return;
	cur = i;
	chrome = 1;
	viewer_info = 0;
	load_full(cur);
	viewer = 1;
}

static void viewer_step(int delta)
{
	if (!nphoto)
		return;
	int i = cur + delta;
	if (i < 0)
		i = 0;
	if (i >= nphoto)
		i = nphoto - 1;
	if (i == cur)
		return;
	cur = i;
	chrome = 1;
	viewer_info = 0;
	load_full(cur);
}

static void viewer_tap(int x, int y)
{
	int topb = sbh + dp(64);
	int by = H() - dp(78);
	if (!chrome) {
		chrome = 1;
		return;
	}
	if (y < topb) {
		if (x < margin + dp(52)) {
			viewer = 0;
			viewer_info = 0;
			return;
		}
		if (x > W() - margin - dp(100) && x < W() - margin - dp(50)) {
			if (cur >= 0 && cur < nphoto) {
				fav[cur] = !fav[cur];
				toast(fav[cur] ? "Đã thêm vào yêu thích"
					       : "Đã bỏ yêu thích");
			}
			return;
		}
		if (x >= W() - margin - dp(48)) {
			viewer_info = !viewer_info;
			return;
		}
		return;
	}
	if (y >= by) {
		int slot = x / (W() / 4);
		if (slot < 0) slot = 0;
		if (slot > 3) slot = 3;
		if (slot == 0) {
			toast("Chưa hỗ trợ chia sẻ");
		} else if (slot == 1) {
			toast("Chưa hỗ trợ chỉnh sửa");
		} else if (slot == 2) {
			if (cur >= 0 && cur < nphoto) {
				fav[cur] = !fav[cur];
				toast(fav[cur] ? "Đã thêm vào yêu thích"
					       : "Đã bỏ yêu thích");
			}
		} else {
			viewer_info = !viewer_info;
		}
		return;
	}
	if (viewer_info) {
		viewer_info = 0;
		return;
	}
	chrome = !chrome;
}

static void tap(int x, int y)
{
	if (viewer) {
		viewer_tap(x, y);
		return;
	}
	if (y >= H() - bottom_h()) {
		int slot = x / (W() / 4);
		if (slot < 0) slot = 0;
		if (slot > 3) slot = 3;
		if (slot == 0)
			tab = 0;
		else if (slot == 1)
			tab = 1;
		else if (slot == 2)
			toast("Chưa hỗ trợ thêm ảnh");
		else
			tab = 2;
		return;
	}
	if (y < top_h()) {
		if (x > W() - margin - dp(100) && x < W() - margin - dp(48)) {
			tab = 1;
			return;
		}
		return;
	}
	if (tab == 1) {
		if (y < top_h() + dp(60))
			toast("Tìm kiếm theo tên đang phát triển");
		else
			toast("Tìm kiếm đang phát triển");
		return;
	}
	if (tab == 2) {
		if (y < top_h() + dp(100))
			tab = 0;
		else
			toast("Album đang phát triển");
		return;
	}

	int gy = top_h();
	int cell = grid_cell(), gap = grid_gap();
	if (x < gap || y < gy || y >= H() - bottom_h())
		return;
	int sy = y - gy + grid_scroll;
	int yrel = 0, i = 0;
	while (i < nphoto) {
		int j = i + 1;
		while (j < nphoto && same_day(photos[i].mtime, photos[j].mtime))
			j++;
		if (sy < yrel + dp(38))
			return;
		yrel += dp(38);
		int k = i;
		while (k < j) {
			if (sy < yrel + cell) {
				int col = (x - gap) / (cell + gap);
				if (col >= 0 && col < COLS && k + col < j)
					open_viewer(k + col);
				return;
			}
			yrel += cell + gap;
			k += COLS;
		}
		i = j;
	}
}

/* Top-edge Control Center / bottom Home / bottom hold Recents: keep the
 * process, gallery tab/viewer state and image list alive while suspended. */
static void suspend_app(const char *dest)
{
	if (!strcmp(dest, "control"))
		nv_save_backdrop();
	FILE *f = fopen("/opt/state/after_app", "w");
	if (f) {
		fprintf(f, "%s\n", dest);
		fclose(f);
	}
	sync();
	nv_ui_release();
	raise(SIGSTOP);
	for (int i = 0; i < 60; i++) {
		if (nv_ui_init() == 0)
			break;
		usleep(100 * 1000);
		if (i == 59)
			_exit(1);
	}
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	nv_drain_input();
	draw();
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_BACK:
		if (viewer) {
			viewer = 0;
			viewer_info = 0;
		} else if (tab != 0) {
			tab = 0;
		} else {
			running = 0;
		}
		break;
	case NV_GESTURE_NOTIF:
		suspend_app("control");
		break;
	case NV_GESTURE_HOME:
		suspend_app("home");
		break;
	case NV_GESTURE_RECENTS:
		suspend_app("recents");
		break;
	case NV_GESTURE_PAGE_NEXT:
		if (viewer)
			viewer_step(1);
		break;
	case NV_GESTURE_PAGE_PREV:
		if (viewer)
			viewer_step(-1);
		break;
	case NV_GESTURE_SCROLL_UP:
		if (!viewer && tab == 0) {
			int gh = H() - top_h() - bottom_h();
			grid_scroll += gh / 2;
			int maxs = grid_max_scroll();
			if (grid_scroll > maxs)
				grid_scroll = maxs;
			if (grid_scroll < 0)
				grid_scroll = 0;
		}
		break;
	case NV_GESTURE_SCROLL_DOWN:
		if (!viewer && tab == 0) {
			int gh = H() - top_h() - bottom_h();
			grid_scroll -= gh / 2;
			int maxs = grid_max_scroll();
			if (grid_scroll > maxs)
				grid_scroll = maxs;
			if (grid_scroll < 0)
				grid_scroll = 0;
		}
		break;
	default:
		break;
	}
}

static void debug_cmd(void)
{
	FILE *f = fopen(DBG_DIR "/appcmd", "r");
	if (!f)
		return;
	char buf[128];
	if (fgets(buf, sizeof(buf), f)) {
		char *nl = strchr(buf, '\n');
		if (nl)
			*nl = 0;
		fclose(f);
		unlink(DBG_DIR "/appcmd");
		int x, y;
		if (sscanf(buf, "tap %d %d", &x, &y) == 2) {
			tap(x, y);
			draw();
		} else if (!strcmp(buf, "quit")) {
			running = 0;
		}
		return;
	}
	fclose(f);
}

int main(void)
{
	if (nv_ui_init() < 0)
		return 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	for (int i = 0; i < THUMB_SLOTS; i++)
		thumbs[i].idx = -1;

	nv_splash_draw("Thư viện ảnh", "Đang tìm ảnh...", 0xE413, 15);
	scan_all();
	draw();
	while (running) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			tap(x, y);
			draw();
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
			if (running)
				draw();
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else {
			nv_wait(thumb_qn ? 16 : 40);
			debug_cmd();
			debug_frame();
			if (thumb_load_one())
				draw();
			if (toast_msg[0] && now_ms() > toast_until) {
				toast_msg[0] = 0;
				draw();
			}
		}
	}
	free(full_img);
	thumbs_reset();
	return 0;
}
