/* nova-wallpaper - system Wallpaper app for NovaLinux.
 *
 * Scans user storage for images and videos, shows a cover preview and lets
 * the user set them as:
 *   - static home wallpaper        (/opt/state/wallpaper.jpg)
 *   - live home wallpaper          (/opt/state/wallpaper_live.pack, NVLP v1)
 *   - static lock-screen wallpaper (/opt/state/lock_wallpaper.jpg)
 *   - live lock-screen wallpaper   (/opt/state/lock_wallpaper_live.pack)
 *
 * Images become static files or a slow Ken Burns NVLP pack generated here;
 * videos are converted by /usr/bin/nova-livewall (FFmpeg via nova-media),
 * either a looping pack or a still BMP frame. The VQE shell mmaps the pack
 * and animates Home / Lock independently.
 *
 * CLI helpers (no display needed):
 *   nova-wallpaper --list
 *   nova-wallpaper --apply <file> <home|live|lock|lock-live>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <signal.h>
#include <errno.h>
#include <math.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>

#include "nova-ui.h"
#include "nova-status.h"
#define STB_IMAGE_IMPLEMENTATION
#include "../camera/vendor/stb_image.h"

#define MAX_MEDIA 256
#define THUMB_PX 64
#define THUMB_SLOTS 16
#define DBG_DIR "/opt/state/debug"

#define PACK_W 540
#define PACK_H 1170
#define PACK_FPS 8
#define PACK_FRAMES 48
#define STILL_W 1080
#define STILL_H 2340

#define HOME_STATIC "/opt/state/wallpaper.jpg"
#define HOME_LIVE   "/opt/state/wallpaper_live.pack"
#define LOCK_STATIC "/opt/state/lock_wallpaper.jpg"
#define LOCK_LIVE   "/opt/state/lock_wallpaper_live.pack"

static int ui_u;
static int margin, sbh;
static int running = 1;
static int ui_active;

enum { M_LIST, M_DETAIL, M_BUSY, M_DONE };
static int mode = M_LIST;

struct media {
	char path[768];
	char name[256];
	int is_video;
	long long size;
	time_t mtime;
};

static struct media items[MAX_MEDIA];
static int nitems;

static int list_scroll;
static int detail_scroll;
static int cur = -1;

static unsigned char *prev_rgb;
static int prev_w, prev_h;

static char home_src[768], lock_src[768];
static char toast_msg[160];
static int64_t toast_until;
static char busy_msg[128];
static int busy_spin;
static char done_detail[192];

static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static int vtext(int y, int h, int s)
{
	return y + (h - 16 * s) / 2;
}

static int64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void toast(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(toast_msg, sizeof(toast_msg), fmt, ap);
	va_end(ap);
	toast_until = now_ms() + 2600;
}

static int ends_ci(const char *s, const char *suf)
{
	size_t ls = strlen(s), lf = strlen(suf);
	if (ls < lf)
		return 0;
	return strcasecmp(s + ls - lf, suf) == 0;
}

static int is_image_path(const char *n)
{
	return ends_ci(n, ".jpg") || ends_ci(n, ".jpeg") ||
	       ends_ci(n, ".png") || ends_ci(n, ".bmp") ||
	       ends_ci(n, ".gif");
}

static int is_video_path(const char *n)
{
	return ends_ci(n, ".mp4") || ends_ci(n, ".mkv") ||
	       ends_ci(n, ".webm") || ends_ci(n, ".mov") ||
	       ends_ci(n, ".m4v") || ends_ci(n, ".avi") ||
	       ends_ci(n, ".3gp") || ends_ci(n, ".ts") ||
	       ends_ci(n, ".m2ts") || ends_ci(n, ".flv");
}

static void human_size(long long sz, char *out, int n)
{
	if (sz >= 1000000000LL)
		snprintf(out, n, "%.1f GB", (double)sz / 1e9);
	else if (sz >= 1000000LL)
		snprintf(out, n, "%.1f MB", (double)sz / 1e6);
	else if (sz >= 1000LL)
		snprintf(out, n, "%.1f KB", (double)sz / 1e3);
	else
		snprintf(out, n, "%lld B", sz);
	for (char *p = out; *p; p++)
		if (*p == '.')
			*p = ',';
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

static const char *trunc_name(const char *nm, int maxw, int s)
{
	static char out[320];
	snprintf(out, sizeof(out), "%s", nm);
	while (strlen(out) > 1 && nv_textw(s, out) > maxw)
		out[strlen(out) - 1] = 0;
	return out;
}

/* ---------------- media scan ---------------- */

static int media_exists(const char *path)
{
	for (int i = 0; i < nitems; i++)
		if (!strcmp(items[i].path, path))
			return 1;
	return 0;
}

static void scan_dir(const char *dir, int depth)
{
	if (nitems >= MAX_MEDIA || depth > 3)
		return;
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && nitems < MAX_MEDIA) {
		if (de->d_name[0] == '.')
			continue;
		char path[768];
		int wr = snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
		if (wr <= 0 || wr >= (int)sizeof(path))
			continue;
		struct stat st;
		if (lstat(path, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (depth < 3 && strcmp(de->d_name, "chromeroot") &&
			    strcmp(de->d_name, "apps") && strcmp(de->d_name, "state") &&
			    strcmp(de->d_name, "lost+found"))
				scan_dir(path, depth + 1);
			continue;
		}
		if (!S_ISREG(st.st_mode))
			continue;
		int vid = is_video_path(de->d_name);
		if (!vid && !is_image_path(de->d_name))
			continue;
		if (media_exists(path))
			continue;
		struct media *m = &items[nitems++];
		snprintf(m->path, sizeof(m->path), "%s", path);
		snprintf(m->name, sizeof(m->name), "%s", de->d_name);
		m->is_video = vid;
		m->size = (long long)st.st_size;
		m->mtime = st.st_mtime;
	}
	closedir(d);
}

static int media_cmp(const void *a, const void *b)
{
	const struct media *x = (const struct media *)a;
	const struct media *y = (const struct media *)b;
	int c = strcasecmp(x->name, y->name);
	if (c)
		return c;
	return strcmp(x->path, y->path);
}

static void scan_media(void)
{
	nitems = 0;
	static const struct { const char *dir; int depth; } roots[] = {
		{ "/opt/storage", 0 },
		{ "/opt/Pictures", 0 },
		{ "/opt/Movies", 0 },
		{ "/opt/wallpaper", 0 },
		{ "/opt/wallpapers", 0 },
		{ "/opt/state/DCIM", 0 },
		{ "/opt/Download", 0 },
		{ "/opt/Downloads", 0 },
	};
	for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++)
		scan_dir(roots[i].dir, roots[i].depth);
	qsort(items, nitems, sizeof(items[0]), media_cmp);
}

/* ---------------- current wallpaper info ---------------- */

static void read_info(const char *prefix, char *mode_out, int mn, char *src, int sn)
{
	if (mode_out && mn > 0)
		mode_out[0] = 0;
	if (src && sn > 0)
		src[0] = 0;
	char path[128];
	snprintf(path, sizeof(path), "/opt/state/%s.info", prefix);
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[800];
	while (fgets(line, sizeof(line), f)) {
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = 0;
		if (mode_out && !strncmp(line, "mode=", 5))
			snprintf(mode_out, mn, "%s", line + 5);
		else if (src && !strncmp(line, "source=", 7))
			snprintf(src, sn, "%s", line + 7);
	}
	fclose(f);
}

static void load_sources(void)
{
	char m[16];
	read_info("wallpaper_home", m, sizeof(m), home_src, sizeof(home_src));
	read_info("lock_wallpaper", m, sizeof(m), lock_src, sizeof(lock_src));
}

static void slot_desc(const char *prefix, const char *static_p, const char *live_p,
		      int lock, char *out, int n)
{
	char m[16] = "";
	read_info(prefix, m, sizeof(m), NULL, 0);
	if (!strcmp(m, "live")) {
		snprintf(out, n, "Hình nền động");
		return;
	}
	if (!strcmp(m, "static")) {
		snprintf(out, n, "Ảnh tĩnh");
		return;
	}
	if (access(live_p, R_OK) == 0) {
		snprintf(out, n, "Hình nền động");
		return;
	}
	if (access(static_p, R_OK) == 0) {
		snprintf(out, n, "Ảnh tĩnh");
		return;
	}
	snprintf(out, n, lock ? "Theo màn hình chính" : "Mặc định");
}

static void write_info(const char *prefix, const char *mode_s, const char *kind, const char *src)
{
	char path[128];
	snprintf(path, sizeof(path), "/opt/state/%s.info", prefix);
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	fprintf(f, "mode=%s\nkind=%s\nsource=%s\n", mode_s, kind, src);
	fflush(f);
	fsync(fileno(f));
	fclose(f);
}

/* ---------------- thumbnails ---------------- */

struct thumb {
	int idx;
	int failed;
	unsigned char rgb[THUMB_PX * THUMB_PX * 3];
};

static struct thumb thumbs[THUMB_SLOTS];
static int thumb_next;
#define THUMB_QMAX 96
static int thumb_q[THUMB_QMAX];
static int thumb_qh, thumb_qt, thumb_qn;

static void thumb_q_clear(void) { thumb_qh = thumb_qt = thumb_qn = 0; }
static void thumbs_reset(void)
{
	for (int k = 0; k < THUMB_SLOTS; k++) {
		thumbs[k].idx = -1;
		thumbs[k].failed = 0;
	}
	thumb_next = 0;
	thumb_q_clear();
}
static int thumb_q_has(int i)
{
	for (int k = 0; k < thumb_qn; k++)
		if (thumb_q[(thumb_qh + k) % THUMB_QMAX] == i)
			return 1;
	return 0;
}
static void thumb_enqueue(int i)
{
	if (i < 0 || i >= nitems || thumb_qn >= THUMB_QMAX || thumb_q_has(i))
		return;
	thumb_q[thumb_qt] = i;
	thumb_qt = (thumb_qt + 1) % THUMB_QMAX;
	thumb_qn++;
}
static int thumb_pop(void)
{
	if (thumb_qn <= 0)
		return -1;
	int i = thumb_q[thumb_qh];
	thumb_qh = (thumb_qh + 1) % THUMB_QMAX;
	thumb_qn--;
	return i;
}

/* Cache-only lookup; missing images are decoded one per idle loop tick so
 * the list opens immediately with placeholders instead of blocking on
 * full-resolution image decode for every visible row. */
static struct thumb *thumb_for(int i)
{
	for (int k = 0; k < THUMB_SLOTS; k++)
		if (thumbs[k].idx == i) {
			if (thumbs[k].failed)
				return NULL;
			return &thumbs[k];
		}
	if (i < 0 || i >= nitems || items[i].is_video)
		return NULL;
	thumb_enqueue(i);
	return NULL;
}

static int thumb_load_one(void)
{
	int i = thumb_pop();
	if (i < 0 || i >= nitems || items[i].is_video)
		return 0;
	for (int k = 0; k < THUMB_SLOTS; k++)
		if (thumbs[k].idx == i && !thumbs[k].failed)
			return 0;
	struct thumb *t = &thumbs[thumb_next];
	thumb_next = (thumb_next + 1) % THUMB_SLOTS;
	t->idx = -1;
	t->failed = 0;
	int iw = 0, ih = 0, n = 0;
	unsigned char *src = stbi_load(items[i].path, &iw, &ih, &n, 3);
	if (!src || iw <= 0 || ih <= 0) {
		stbi_image_free(src);
		t->idx = i;
		t->failed = 1;
		return 1;
	}
	int side = iw < ih ? iw : ih;
	int ox = (iw - side) / 2, oy = (ih - side) / 2;
	for (int y = 0; y < THUMB_PX; y++) {
		int sy = oy + y * side / THUMB_PX;
		const unsigned char *srow = src + (size_t)sy * iw * 3;
		unsigned char *drow = t->rgb + (size_t)y * THUMB_PX * 3;
		for (int x = 0; x < THUMB_PX; x++) {
			int sx = ox + x * side / THUMB_PX;
			drow[x * 3] = srow[sx * 3];
			drow[x * 3 + 1] = srow[sx * 3 + 1];
			drow[x * 3 + 2] = srow[sx * 3 + 2];
		}
	}
	stbi_image_free(src);
	t->idx = i;
	t->failed = 0;
	return 1;
}

static void draw_thumb_tile(int i, int x, int y, int sz)
{
	if (!items[i].is_video) {
		struct thumb *t = thumb_for(i);
		if (t) {
			nv_blit_rgb(x, y, sz, sz, t->rgb, THUMB_PX, THUMB_PX, 0, 0, W(), H());
			return;
		}
	}
	uint32_t tint = items[i].is_video ? 0x7C5CFF : 0x2E9E8F;
	nv_rrect(x, y, sz, sz, dp(12), nv_mix(NV_PANEL2, tint, 120));
	nv_icon(x + sz / 2, y + sz / 2, sz * 55 / 100, NV_TEXT,
		items[i].is_video ? 0xE02C : 0xE3F4);
}

/* Draw RGB source cover-cropped into dst rect using nv_blit_rgb (which maps
 * the whole buffer to the rect). crop is allocated for the call. */
static void draw_cover_rgb(int x, int y, int w, int h,
			   const unsigned char *rgb, int sw, int sh)
{
	if (!rgb || w <= 0 || h <= 0 || sw <= 0 || sh <= 0)
		return;
	int cw = sw, ch = sh;
	long sa = (long)sw * h, ta = (long)w * sh;
	if (sa > ta)
		cw = (int)((long)sh * w / h);
	else
		ch = (int)((long)sw * h / w);
	if (cw < 1)
		cw = 1;
	if (ch < 1)
		ch = 1;
	if (cw > sw)
		cw = sw;
	if (ch > sh)
		ch = sh;
	int ox = (sw - cw) / 2, oy = (sh - ch) / 2;
	unsigned char *crop = malloc((size_t)cw * (size_t)ch * 3);
	if (!crop)
		return;
	for (int row = 0; row < ch; row++)
		memcpy(crop + (size_t)row * cw * 3,
		       rgb + ((size_t)(oy + row) * sw + ox) * 3, (size_t)cw * 3);
	nv_blit_rgb(x, y, w, h, crop, cw, ch, 0, 0, W(), H());
	free(crop);
}

/* ---------------- layout ---------------- */

static int top_h(void) { return sbh + dp(56); }
static int summary_y(void) { return top_h() + dp(8); }
static int summary_h(void) { return dp(58); }
static int rows_top(void) { return summary_y() + summary_h() + dp(10); }
static int rows_bottom(void)
{
	int gs = nv_gesture_strip_height();
	if (gs < dp(8))
		gs = dp(8);
	return H() - gs - dp(6);
}
static int row_h(void) { return dp(64); }

static int list_max_scroll(void)
{
	int view = rows_bottom() - rows_top();
	int maxs = nitems * row_h() - view;
	return maxs > 0 ? maxs : 0;
}

static int d_prev_h(void)
{
	int h = dp(206);
	if (h > H() / 3)
		h = H() / 3;
	if (h < dp(110))
		h = dp(110);
	return h;
}
static int d_info_h(void) { return dp(60); }
static int d_opt_h(void) { return dp(68); }
static int d_opt_gap(void) { return dp(8); }

static int d_total_h(void)
{
	return d_prev_h() + dp(10) + d_info_h() + dp(8) +
	       4 * d_opt_h() + 3 * d_opt_gap() + dp(14);
}

static int d_max_scroll(void)
{
	int view = H() - top_h();
	int maxs = d_total_h() + dp(4) - view;
	return maxs > 0 ? maxs : 0;
}

static int d_base_y(void) { return top_h() + dp(8) - detail_scroll; }
static int d_info_y(void) { return d_base_y() + d_prev_h() + dp(10); }
static int d_opt_y(int k)
{
	return d_info_y() + d_info_h() + dp(8) + k * (d_opt_h() + d_opt_gap());
}

/* ---------------- drawing ---------------- */

static void draw_status(void)
{
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(44);
	int y = rows_bottom() - h - dp(10);
	int w = W() - 2 * margin;
	nv_rrect(margin, y, w, h, dp(12), NV_PANEL2);
	nv_text_center(vtext(y, h, 2), 2, NV_TEXT, trunc_name(toast_msg, w - dp(24), 2));
}

static void app_bar(const char *title, int back)
{
	nv_fill(0, 0, W(), top_h(), NV_BG);
	nv_fill(0, top_h() - dp(1), W(), dp(1), NV_DIVIDER);
	int tx = margin;
	if (back) {
		int bs = dp(40);
		nv_icon(margin + bs / 2, sbh + dp(56) / 2, dp(22), NV_TEXT, 0xE5C4);
		tx = margin + bs + dp(2);
	}
	nv_text(tx, vtext(sbh, dp(56), 4), 4, NV_TEXT,
		trunc_name(title, W() - margin - tx, 4));
}

static void panel_fill(int x, int w, int y0, int y1, int rt, int rb, uint32_t col)
{
	if (y1 <= y0 || w <= 0)
		return;
	int h = y1 - y0;
	int rmax = w / 2;
	if (rt > rmax)
		rt = rmax;
	if (rb > rmax)
		rb = rmax;
	if (h <= rt + rb) {
		nv_rrect(x, y0, w, h, rt < rb ? rt : rb, col);
		return;
	}
	nv_fill(x, y0 + rt, w, h - rt - rb, col);
	if (rt > 0)
		nv_rrect(x, y0, w, rt * 2, rt, col);
	if (rb > 0)
		nv_rrect(x, y1 - rb * 2, w, rb * 2, rb, col);
}

static void draw_row(int i, int y)
{
	struct media *m = &items[i];
	int x = margin, w = W() - 2 * margin, h = row_h();
	int ts = dp(46);
	int tx = x + dp(12);
	int ty = y + (h - ts) / 2;
	draw_thumb_tile(i, tx, ty, ts);
	int lx = tx + ts + dp(12);
	int rw = x + w - dp(12) - dp(12) - lx;
	char meta[160], sz[64];
	human_size(m->size, sz, sizeof(sz));
	snprintf(meta, sizeof(meta), "%s  ·  %s", m->is_video ? "Video" : "Ảnh", sz);
	if ((home_src[0] && !strcmp(home_src, m->path)) ||
	    (lock_src[0] && !strcmp(lock_src, m->path)))
		strncat(meta, "  ·  Đang dùng", sizeof(meta) - strlen(meta) - 1);
	int ny = y + (h - (16 * 3 + dp(4) + 16 * 2)) / 2;
	nv_text(lx, ny, 3, NV_TEXT, trunc_name(m->name, rw, 3));
	nv_text(lx, ny + 16 * 3 + dp(4), 2, NV_DIM, trunc_name(meta, rw, 2));
	nv_icon(x + w - dp(22), y + h / 2, dp(20), NV_FAINT, 0xE5CC);
}

static void draw_summary(void)
{
	int x = margin, y = summary_y(), w = W() - 2 * margin, h = summary_h();
	nv_rrect(x, y, w, h, dp(14), NV_PANEL);
	char hd[64], ld[64];
	slot_desc("wallpaper_home", HOME_STATIC, HOME_LIVE, 0, hd, sizeof(hd));
	slot_desc("lock_wallpaper", LOCK_STATIC, LOCK_LIVE, 1, ld, sizeof(ld));
	int iy = y + dp(8);
	int lh = (h - dp(16) - dp(4)) / 2;
	int lx = x + dp(16) + dp(18) + dp(10);
	int avail = x + w - dp(16) - lx;
	nv_icon(x + dp(16) + dp(9), iy + lh / 2, dp(18), NV_ACCENT, 0xE88A);
	char line[128];
	snprintf(line, sizeof(line), "Màn hình chính: %s", hd);
	nv_text(lx, vtext(iy, lh, 2), 2, NV_TEXT, trunc_name(line, avail, 2));
	int y2 = iy + lh + dp(4);
	nv_icon(x + dp(16) + dp(9), y2 + lh / 2, dp(18), NV_DIM, 0xE897);
	snprintf(line, sizeof(line), "Màn hình chờ: %s", ld);
	nv_text(lx, vtext(y2, lh, 2), 2, NV_DIM, trunc_name(line, avail, 2));
}

static void draw_list_content(void)
{
	draw_summary();
	int top = rows_top(), bottom = rows_bottom();
	int view = bottom - top;
	int n = nitems;
	if (n * row_h() <= view)
		list_scroll = 0;
	int maxs = list_max_scroll();
	if (list_scroll < 0)
		list_scroll = 0;
	if (list_scroll > maxs)
		list_scroll = maxs;
	if (n == 0) {
		int cy = top + view / 2;
		nv_icon(W() / 2, cy - dp(40), dp(44), NV_FAINT, 0xE1BC);
		nv_text_center(cy, 3, NV_DIM, "Chưa có ảnh hoặc video");
		nv_text_center(cy + dp(34), 2, NV_FAINT,
			       "Sao chép tệp vào /opt/storage/Wallpaper");
		return;
	}
	int gy0 = top - list_scroll;
	int gy1 = gy0 + n * row_h();
	panel_fill(margin, W() - 2 * margin,
		   gy0 > top ? gy0 : top, gy1 < bottom ? gy1 : bottom,
		   gy0 >= top ? dp(12) : 0, gy1 <= bottom ? dp(12) : 0, NV_PANEL);
	int first = list_scroll / row_h();
	int x = margin, w = W() - 2 * margin;
	for (int i = first; i < n; i++) {
		int y = top + i * row_h() - list_scroll;
		if (y >= bottom)
			break;
		if (y + row_h() <= top)
			continue;
		draw_row(i, y);
		if (i + 1 < n) {
			int hx = x + dp(12) + dp(46) + dp(12);
			int hw = x + w - dp(12) - hx;
			int hy = y + row_h() - dp(1);
			if (hy > top && hy < bottom && hw > 0)
				nv_fill(hx, hy, hw, dp(1), NV_DIVIDER);
		}
	}
	if (maxs > 0) {
		int sb_h = view * view / (n * row_h());
		if (sb_h < dp(30))
			sb_h = dp(30);
		int sb_y = top + list_scroll * (view - sb_h) / maxs;
		nv_rrect(W() - dp(4), sb_y, dp(3), sb_h, dp(2), NV_ACCENT);
	}
}

static void opt_strings(int is_video, const char *labels[4], const char *subs[4])
{
	labels[0] = "Hình nền";
	labels[1] = "Hình nền động";
	labels[2] = "Hình nền màn hình chờ";
	labels[3] = "Hình nền động màn hình chờ";
	subs[0] = is_video ? "Khung hình video làm ảnh nền" : "Ảnh tĩnh cho màn hình chính";
	subs[1] = is_video ? "Video lặp trên màn hình chính" : "Ảnh chuyển động màn hình chính";
	subs[2] = is_video ? "Khung hình video cho màn hình chờ" : "Ảnh tĩnh cho màn hình chờ";
	subs[3] = is_video ? "Video lặp trên màn hình chờ" : "Ảnh chuyển động màn hình chờ";
}

static void draw_detail_content(void)
{
	if (cur < 0 || cur >= nitems)
		return;
	int x = margin, w = W() - 2 * margin;
	int py = d_base_y(), ph = d_prev_h();
	if (py + ph > top_h() && py < H()) {
		nv_rrect(x, py, w, ph, dp(16), NV_PANEL);
		int pad = dp(8);
		int ix = x + pad, iy = py + pad, iw = w - 2 * pad, ih = ph - 2 * pad;
		if (iw > 0 && ih > 0) {
			if (items[cur].is_video) {
				nv_rrect(ix, iy, iw, ih, dp(12), NV_PANEL3);
				nv_icon(x + w / 2, py + ph / 2 - dp(10), dp(56), NV_ACCENT, 0xE02C);
				nv_text_center(py + ph / 2 + dp(34), 3, NV_DIM, "Video");
			} else if (prev_rgb) {
				draw_cover_rgb(ix, iy, iw, ih, prev_rgb, prev_w, prev_h);
			} else {
				nv_rrect(ix, iy, iw, ih, dp(12), NV_PANEL3);
				nv_icon(x + w / 2, py + ph / 2, dp(52), NV_FAINT, 0xE3F4);
			}
		}
	}
	int iy = d_info_y();
	if (iy + d_info_h() > top_h() && iy < H()) {
		nv_text(margin + dp(4), iy, 3, NV_TEXT,
			trunc_name(items[cur].name, w - dp(8), 3));
		char meta[256], sz[64];
		human_size(items[cur].size, sz, sizeof(sz));
		if (items[cur].is_video)
			snprintf(meta, sizeof(meta), "Video  ·  %s", sz);
		else if (prev_w > 0 && prev_h > 0)
			snprintf(meta, sizeof(meta), "Ảnh  ·  %d × %d  ·  %s", prev_w, prev_h, sz);
		else
			snprintf(meta, sizeof(meta), "Ảnh  ·  %s", sz);
		int my = iy + 16 * 3 + dp(4);
		nv_text(margin + dp(4), my, 2, NV_DIM, trunc_name(meta, w - dp(8), 2));
	}
	const char *labels[4], *subs[4];
	opt_strings(items[cur].is_video, labels, subs);
	for (int k = 0; k < 4; k++) {
		int y = d_opt_y(k);
		int oh = d_opt_h();
		if (y + oh <= top_h() || y >= H())
			continue;
		nv_rrect(x, y, w, oh, dp(14), NV_PANEL);
		int ts = dp(40);
		int tx = x + dp(12);
		int ty = y + (oh - ts) / 2;
		int live = (k == 1 || k == 3);
		nv_rrect(tx, ty, ts, ts, dp(12), live ? NV_ACCENT_SOFT : NV_PANEL3);
		uint32_t ic = live ? NV_ACCENT : NV_TEXT;
		uint32_t cp = k == 0 ? 0xE88A : (k == 2 ? 0xE897 : (k == 1 ? 0xE1BC : 0xE897));
		nv_icon(tx + ts / 2, ty + ts / 2, dp(24), ic, cp);
		if (k == 3) {
			int br = dp(8);
			int bx = tx + ts - br;
			int by = ty + ts - br;
			nv_rrect(bx - br, by - br, br * 2, br * 2, br, NV_ACCENT);
			nv_icon(bx, by, dp(12), NV_ON_ACCENT, 0xE037);
		}
		int lx = tx + ts + dp(12);
		int avail = x + w - dp(12) - lx;
		int ls = 3;
		if (nv_textw(ls, labels[k]) > avail)
			ls = 2;
		int th = 16 * ls + dp(4) + 16 * 2;
		int ty0 = y + (oh - th) / 2;
		nv_text(lx, ty0, ls, NV_TEXT, trunc_name(labels[k], avail, ls));
		nv_text(lx, ty0 + 16 * ls + dp(4), 2, NV_DIM,
			trunc_name(subs[k], avail, 2));
	}
}

static void draw_busy_screen(void)
{
	int cy = H() / 2 - dp(40);
	int ts = dp(92);
	int tx = W() / 2 - ts / 2;
	nv_rrect(tx, cy, ts, ts, dp(26), NV_PANEL);
	nv_icon(W() / 2, cy + ts / 2, dp(48), NV_ACCENT, 0xE1BC);
	char dots[4] = "";
	int nd = (busy_spin / 2) % 4;
	for (int i = 0; i < nd; i++)
		dots[i] = '.';
	dots[nd] = 0;
	char line[200];
	snprintf(line, sizeof(line), "%s%s", busy_msg, dots);
	nv_text_center(cy + ts + dp(34), 3, NV_TEXT, trunc_name(line, W() - 2 * margin, 3));
}

static void done_btn_rect(int *x, int *y, int *w, int *h)
{
	int gs = nv_gesture_strip_height();
	if (gs < dp(8))
		gs = dp(8);
	*w = W() - 2 * margin;
	*h = dp(52);
	*x = margin;
	*y = H() - gs - dp(16) - *h;
}

static void draw_done(void)
{
	int cy = H() / 2 - dp(110);
	int ts = dp(100);
	int tx = W() / 2 - ts / 2;
	nv_rrect(tx, cy, ts, ts, dp(28), NV_ACCENT_SOFT);
	nv_icon(W() / 2, cy + ts / 2, dp(56), NV_ACCENT, 0xE5CA);
	nv_text_center(cy + ts + dp(26), 5, NV_TEXT, "Đã áp dụng");
	nv_text_center(cy + ts + dp(86), 3, NV_DIM,
		       trunc_name(done_detail, W() - 2 * margin, 3));
	if (cur >= 0 && cur < nitems) {
		char src[320];
		snprintf(src, sizeof(src), "Nguồn: %s", items[cur].name);
		nv_text_center(cy + ts + dp(126), 2, NV_FAINT,
			       trunc_name(src, W() - 2 * margin, 2));
	}
	int bx, by, bw, bh;
	done_btn_rect(&bx, &by, &bw, &bh);
	nv_rrect(bx, by, bw, bh, bh / 2, NV_ACCENT);
	int tw = nv_textw(3, "Xong");
	nv_text(bx + (bw - tw) / 2, vtext(by, bh, 3), 3, NV_ON_ACCENT, "Xong");
}

static void debug_frame(void)
{
	if (!ui_active || access(DBG_DIR "/want_frame", F_OK) != 0)
		return;
	unlink(DBG_DIR "/want_frame");
	const struct nv_fb *f = nv_fb();
	const uint8_t *base = (f->dbl && f->mem2) ? f->mem2 : f->mem;
	FILE *fp = fopen(DBG_DIR "/frame.ppm", "wb");
	if (!fp)
		return;
	fprintf(fp, "P6\n%d %d\n255\n", f->w, f->h);
	for (int y = 0; y < f->h; y++) {
		if (f->rgb565) {
			const uint16_t *row = (const uint16_t *)(base + (size_t)y * f->stride);
			for (int x = 0; x < f->w; x++) {
				uint16_t v = row[x];
				unsigned char p[3] = {
					(unsigned char)(((v >> 11) & 0x1f) * 255 / 31),
					(unsigned char)(((v >> 5) & 0x3f) * 255 / 63),
					(unsigned char)((v & 0x1f) * 255 / 31) };
				fwrite(p, 1, 3, fp);
			}
		} else {
			const uint32_t *row = (const uint32_t *)(base + (size_t)y * f->stride);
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
	if (!ui_active)
		return;
	nv_fill(0, 0, W(), H(), NV_BG);
	if (mode == M_DETAIL) {
		draw_detail_content();
		if (cur >= 0 && cur < nitems)
			app_bar(items[cur].name, 1);
		else
			app_bar("Hình nền", 1);
	} else if (mode == M_BUSY) {
		draw_busy_screen();
	} else if (mode == M_DONE) {
		draw_done();
	} else {
		draw_list_content();
		app_bar("Hình nền", 0);
	}
	if (mode != M_BUSY)
		draw_toast();
	draw_status();
	nv_present();
	debug_frame();
}

/* ---------------- applying media ---------------- */

static int copy_to_temp(const char *src, const char *tmp)
{
	FILE *in = fopen(src, "rb");
	if (!in)
		return -1;
	FILE *out = fopen(tmp, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	char buf[65536];
	int ok = 0;
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			ok = -1;
			break;
		}
	}
	if (ferror(in))
		ok = -1;
	if (ok == 0 && fflush(out) != 0)
		ok = -1;
	if (ok == 0)
		fsync(fileno(out));
	fclose(out);
	fclose(in);
	if (ok != 0)
		unlink(tmp);
	return ok;
}

static void put16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v & 0xFF);
	p[1] = (unsigned char)((v >> 8) & 0xFF);
}

static void put32(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)(v & 0xFF);
	p[1] = (unsigned char)((v >> 8) & 0xFF);
	p[2] = (unsigned char)((v >> 16) & 0xFF);
	p[3] = (unsigned char)((v >> 24) & 0xFF);
}

/* Generate a seamless Ken Burns NVLP pack from a still image. */
static int generate_image_pack(const char *src_path, const char *out_path)
{
	int iw = 0, ih = 0, n = 0;
	unsigned char *rgb = stbi_load(src_path, &iw, &ih, &n, 3);
	if (!rgb || iw <= 0 || ih <= 0) {
		stbi_image_free(rgb);
		return -1;
	}
	const int tw = PACK_W, th = PACK_H, frames = PACK_FRAMES;
	double dst_ar = (double)tw / (double)th;
	double cw, ch;
	if ((double)iw / (double)ih > dst_ar) {
		ch = (double)ih;
		cw = ch * dst_ar;
	} else {
		cw = (double)iw;
		ch = cw / dst_ar;
	}
	if (cw > iw)
		cw = iw;
	if (ch > ih)
		ch = ih;
	unsigned char *frame = malloc((size_t)tw * (size_t)th * 2);
	int *xa = malloc((size_t)tw * sizeof(int));
	int *xb = malloc((size_t)tw * sizeof(int));
	int *xf = malloc((size_t)tw * sizeof(int));
	FILE *f = fopen(out_path, "wb");
	if (!frame || !xa || !xb || !xf || !f) {
		if (f)
			fclose(f);
		free(frame);
		free(xa);
		free(xb);
		free(xf);
		stbi_image_free(rgb);
		unlink(out_path);
		return -1;
	}
	unsigned char hdr[64];
	memset(hdr, 0, sizeof(hdr));
	memcpy(hdr, "NVLP", 4);
	put16(hdr + 4, 1);
	put16(hdr + 6, 64);
	put16(hdr + 8, (unsigned)tw);
	put16(hdr + 10, (unsigned)th);
	put16(hdr + 12, PACK_FPS);
	put16(hdr + 14, 0);
	put32(hdr + 16, (unsigned)frames);
	put32(hdr + 20, (unsigned)(tw * th * 2));
	if (fwrite(hdr, 1, sizeof(hdr), f) != sizeof(hdr)) {
		fclose(f);
		free(frame);
		free(xa);
		free(xb);
		free(xf);
		stbi_image_free(rgb);
		unlink(out_path);
		return -1;
	}
	int err = 0;
	for (int k = 0; k < frames && !err; k++) {
		double t = frames > 1 ? (double)k / (double)(frames - 1) : 0.0;
		double ph = 2.0 * 3.14159265358979323846 * (double)k / (double)frames;
		double zoom = 1.0 + 0.10 * sin(3.14159265358979323846 * t);
		double panx = 0.015 * sin(ph);
		double pany = 0.010 * cos(ph);
		double vw = cw / zoom, vh = ch / zoom;
		double cx = (double)iw * 0.5 + cw * panx;
		double cy = (double)ih * 0.5 + ch * pany;
		double vx = cx - vw * 0.5, vy = cy - vh * 0.5;
		if (vx < 0)
			vx = 0;
		if (vy < 0)
			vy = 0;
		if (vx + vw > iw)
			vx = (double)iw - vw;
		if (vy + vh > ih)
			vy = (double)ih - vh;
		if (vx < 0)
			vx = 0;
		if (vy < 0)
			vy = 0;
		for (int x = 0; x < tw; x++) {
			double sx = vx + ((double)x + 0.5) * vw / tw - 0.5;
			if (sx < 0)
				sx = 0;
			if (sx > iw - 1)
				sx = iw - 1;
			int xi = (int)sx;
			double fx = sx - xi;
			int xi1 = xi + 1 < iw ? xi + 1 : xi;
			int fxi = (int)(fx * 256.0 + 0.5);
			if (fxi > 256)
				fxi = 256;
			xa[x] = xi;
			xb[x] = xi1;
			xf[x] = fxi;
		}
		unsigned char *dst = frame;
		for (int y = 0; y < th; y++) {
			double sy = vy + ((double)y + 0.5) * vh / th - 0.5;
			if (sy < 0)
				sy = 0;
			if (sy > ih - 1)
				sy = ih - 1;
			int yi = (int)sy;
			double fy = sy - yi;
			int yi1 = yi + 1 < ih ? yi + 1 : yi;
			int fyi = (int)(fy * 256.0 + 0.5);
			if (fyi > 256)
				fyi = 256;
			int wy0 = 256 - fyi, wy1 = fyi;
			const unsigned char *r0 = rgb + (size_t)yi * iw * 3;
			const unsigned char *r1 = rgb + (size_t)yi1 * iw * 3;
			for (int x = 0; x < tw; x++) {
				int wx0 = 256 - xf[x], wx1 = xf[x];
				const unsigned char *p00 = r0 + xa[x] * 3;
				const unsigned char *p10 = r0 + xb[x] * 3;
				const unsigned char *p01 = r1 + xa[x] * 3;
				const unsigned char *p11 = r1 + xb[x] * 3;
				int tr = p00[0] * wx0 + p10[0] * wx1;
				int br = p01[0] * wx0 + p11[0] * wx1;
				int tg = p00[1] * wx0 + p10[1] * wx1;
				int bg = p01[1] * wx0 + p11[1] * wx1;
				int tb = p00[2] * wx0 + p10[2] * wx1;
				int bb = p01[2] * wx0 + p11[2] * wx1;
				int rr = (tr * wy0 + br * wy1) >> 16;
				int gg = (tg * wy0 + bg * wy1) >> 16;
				int bl = (tb * wy0 + bb * wy1) >> 16;
				uint16_t v = (uint16_t)(((rr >> 3) << 11) |
							((gg >> 2) << 5) | (bl >> 3));
				dst[0] = (unsigned char)(v & 0xFF);
				dst[1] = (unsigned char)(v >> 8);
				dst += 2;
			}
		}
		if (fwrite(frame, 1, (size_t)tw * (size_t)th * 2, f) !=
		    (size_t)tw * (size_t)th * 2)
			err = -1;
	}
	if (err == 0 && fflush(f) == 0)
		fsync(fileno(f));
	else
		err = -1;
	fclose(f);
	free(frame);
	free(xa);
	free(xb);
	free(xf);
	stbi_image_free(rgb);
	if (err)
		unlink(out_path);
	return err;
}

static int validate_pack(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	unsigned char h[64];
	size_t nr = fread(h, 1, sizeof(h), f);
	long sz = 0;
	if (fseek(f, 0, SEEK_END) == 0)
		sz = ftell(f);
	fclose(f);
	if (nr != 64 || memcmp(h, "NVLP", 4) != 0)
		return -1;
	if ((h[4] | (h[5] << 8)) != 1 || (h[6] | (h[7] << 8)) != 64)
		return -1;
	unsigned w = h[8] | (h[9] << 8);
	unsigned ht = h[10] | (h[11] << 8);
	unsigned frames = h[16] | (h[17] << 8) | (h[18] << 16) | ((unsigned)h[19] << 24);
	unsigned fb = h[20] | (h[21] << 8) | (h[22] << 16) | ((unsigned)h[23] << 24);
	if (!w || !ht || !frames || fb != w * ht * 2)
		return -1;
	if ((long long)sz < 64 + (long long)frames * fb)
		return -1;
	return 0;
}

static int validate_bmp(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	unsigned char h[2] = { 0, 0 };
	size_t nr = fread(h, 1, 2, f);
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fclose(f);
	if (nr != 2 || h[0] != 'B' || h[1] != 'M' || sz <= 54)
		return -1;
	return 0;
}

/* Run /usr/bin/nova-livewall. When the UI is active, animate the busy
 * screen while the child decodes video frames. */
static int helper_run(const char *src, const char *out, int live)
{
	if (access("/usr/bin/nova-livewall", X_OK) != 0)
		return -1;
	pid_t p = fork();
	if (p < 0)
		return -1;
	if (p == 0) {
		if (live) {
			execl("/usr/bin/nova-livewall", "nova-livewall", "pack",
			      src, out, "540", "1170", "8", "48", (char *)NULL);
		} else {
			execl("/usr/bin/nova-livewall", "nova-livewall", "still",
			      src, out, "1080", "2340", "0", (char *)NULL);
		}
		_exit(127);
	}
	if (ui_active) {
		for (;;) {
			int st = 0;
			pid_t r = waitpid(p, &st, WNOHANG);
			if (r == p) {
				if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
					return 0;
				return -1;
			}
			if (r < 0)
				return -1;
			busy_spin++;
			draw();
			nv_wait(120);
		}
	}
	int st = 0;
	pid_t r;
	do {
		r = waitpid(p, &st, 0);
	} while (r < 0 && errno == EINTR);
	if (r != p)
		return -1;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
		return 0;
	return -1;
}

/* slot: 0 = home, 1 = lock. live: 1 = NVLP pack, 0 = static image. */
static int apply_media(const char *src, int slot, int live)
{
	int video = is_video_path(src);
	if (!video && !is_image_path(src))
		return -1;
	struct stat st;
	if (stat(src, &st) != 0 || !S_ISREG(st.st_mode))
		return -1;
	const char *static_p = slot ? LOCK_STATIC : HOME_STATIC;
	const char *live_p = slot ? LOCK_LIVE : HOME_LIVE;
	const char *prefix = slot ? "lock_wallpaper" : "wallpaper_home";
	const char *kind = video ? "video" : "image";
	char tmp[160];
	snprintf(tmp, sizeof(tmp), "/opt/state/.wallpaper_tmp_%d.%s",
		 (int)getpid(), live ? "pack" : (video ? "bmp" : "img"));
	unlink(tmp);
	int rc = -1;
	if (live) {
		if (video) {
			if (helper_run(src, tmp, 1) == 0 && validate_pack(tmp) == 0)
				rc = 0;
		} else {
			if (generate_image_pack(src, tmp) == 0 && validate_pack(tmp) == 0)
				rc = 0;
		}
		if (rc == 0) {
			if (rename(tmp, live_p) != 0)
				rc = -1;
			else {
				chmod(live_p, 0644);
				write_info(prefix, "live", kind, src);
				sync();
			}
		}
	} else {
		if (video) {
			if (helper_run(src, tmp, 0) == 0 && validate_bmp(tmp) == 0)
				rc = 0;
		} else {
			if (copy_to_temp(src, tmp) == 0)
				rc = 0;
		}
		if (rc == 0) {
			if (rename(tmp, static_p) != 0)
				rc = -1;
			else {
				chmod(static_p, 0644);
				unlink(live_p);
				write_info(prefix, "static", kind, src);
				sync();
			}
		}
	}
	if (rc != 0)
		unlink(tmp);
	return rc;
}

static void open_detail(int i)
{
	if (i < 0 || i >= nitems)
		return;
	cur = i;
	detail_scroll = 0;
	free(prev_rgb);
	prev_rgb = NULL;
	prev_w = prev_h = 0;
	if (!items[i].is_video) {
		int n = 0;
		prev_rgb = stbi_load(items[i].path, &prev_w, &prev_h, &n, 3);
		if (!prev_rgb)
			prev_w = prev_h = 0;
	}
	mode = M_DETAIL;
}

static void back_to_list(void)
{
	free(prev_rgb);
	prev_rgb = NULL;
	prev_w = prev_h = 0;
	detail_scroll = 0;
	mode = M_LIST;
}

static void apply_option(int opt)
{
	if (cur < 0 || cur >= nitems)
		return;
	if (mode == M_BUSY)
		return;
	int live = (opt == 1 || opt == 3);
	int slot = (opt == 2 || opt == 3) ? 1 : 0;
	const char *what = opt == 0 ? "Đang đặt hình nền..." :
			   opt == 1 ? "Đang tạo hình nền động..." :
			   opt == 2 ? "Đang đặt hình nền màn hình chờ..." :
				      "Đang tạo hình nền động màn hình chờ...";
	snprintf(busy_msg, sizeof(busy_msg), "%s", what);
	busy_spin = 0;
	mode = M_BUSY;
	draw();
	char src[768];
	snprintf(src, sizeof(src), "%s", items[cur].path);
	if (apply_media(src, slot, live) == 0) {
		snprintf(done_detail, sizeof(done_detail), "%s",
			 slot ? (live ? "Hình nền động cho màn hình chờ"
				      : "Hình nền cho màn hình chờ")
			       : (live ? "Hình nền động cho màn hình chính"
				       : "Hình nền cho màn hình chính"));
		load_sources();
		mode = M_DONE;
	} else {
		mode = M_DETAIL;
		toast("Không thể áp dụng tệp này");
	}
	draw();
}

/* ---------------- input ---------------- */

static int top_back_hit(int x, int y)
{
	return y >= sbh && y < top_h() && x >= margin && x < margin + dp(44);
}

static int opt_hit(int x, int y)
{
	if (mode != M_DETAIL)
		return -1;
	if (x < margin || x >= W() - margin)
		return -1;
	if (y < top_h() || y >= H())
		return -1;
	for (int k = 0; k < 4; k++) {
		int oy = d_opt_y(k);
		if (y >= oy && y < oy + d_opt_h())
			return k;
	}
	return -1;
}

static void tap(int x, int y)
{
	if (mode == M_BUSY)
		return;
	if (mode == M_DONE) {
		int bx, by, bw, bh;
		done_btn_rect(&bx, &by, &bw, &bh);
		if (x >= bx && x < bx + bw && y >= by && y < by + bh)
			running = 0;
		return;
	}
	if (mode == M_DETAIL) {
		if (top_back_hit(x, y)) {
			back_to_list();
			return;
		}
		int o = opt_hit(x, y);
		if (o >= 0)
			apply_option(o);
		return;
	}
	if (x >= margin && x < W() - margin && y >= rows_top() && y < rows_bottom()) {
		int rel = y - rows_top() + list_scroll;
		int i = rel / row_h();
		if (i >= 0 && i < nitems)
			open_detail(i);
	}
}

static void scroll_by(int dy)
{
	if (mode == M_LIST) {
		list_scroll += dy;
		int maxs = list_max_scroll();
		if (list_scroll < 0)
			list_scroll = 0;
		if (list_scroll > maxs)
			list_scroll = maxs;
	} else if (mode == M_DETAIL) {
		detail_scroll += dy;
		int maxs = d_max_scroll();
		if (detail_scroll < 0)
			detail_scroll = 0;
		if (detail_scroll > maxs)
			detail_scroll = maxs;
	}
}

static void handle_back(void)
{
	if (mode == M_BUSY)
		return;
	if (mode == M_DETAIL) {
		back_to_list();
		return;
	}
	running = 0;
}

static void write_after_app(const char *dest)
{
	FILE *f = fopen("/opt/state/after_app", "w");
	if (f) {
		fprintf(f, "%s\n", dest);
		fclose(f);
	}
}

static int ui_reacquire(void)
{
	for (int i = 0; i < 60; i++) {
		if (nv_ui_init() == 0)
			return 0;
		usleep(250 * 1000);
	}
	return -1;
}

static void suspend_app(const char *dest)
{
	if (mode == M_BUSY)
		return;
	write_after_app(dest);
	if (!strcmp(dest, "control"))
		nv_save_backdrop();
	sync();
	nv_ui_release();
	raise(SIGSTOP);
	if (ui_reacquire() != 0)
		_exit(1);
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
	if (mode == M_BUSY)
		return;
	switch (kind) {
	case NV_GESTURE_NOTIF:
		suspend_app("control");
		break;
	case NV_GESTURE_HOME:
		suspend_app("home");
		break;
	case NV_GESTURE_RECENTS:
		suspend_app("recents");
		break;
	case NV_GESTURE_APP_PREV:
		suspend_app("prev");
		break;
	case NV_GESTURE_APP_NEXT:
		suspend_app("next");
		break;
	case NV_GESTURE_BACK:
		handle_back();
		break;
	case NV_GESTURE_SCROLL_UP:
		scroll_by(H() / 2);
		draw();
		break;
	case NV_GESTURE_SCROLL_DOWN:
		scroll_by(-H() / 2);
		draw();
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
			if (running)
				draw();
		} else if (!strcmp(buf, "back")) {
			handle_back();
			if (running)
				draw();
		} else if (!strcmp(buf, "quit")) {
			running = 0;
		}
		return;
	}
	fclose(f);
}

/* ---------------- CLI ---------------- */

static int cli_apply(const char *path, const char *what)
{
	int slot = 0, live = 0;
	if (!strcmp(what, "home")) {
		slot = 0;
		live = 0;
	} else if (!strcmp(what, "live")) {
		slot = 0;
		live = 1;
	} else if (!strcmp(what, "lock")) {
		slot = 1;
		live = 0;
	} else if (!strcmp(what, "lock-live")) {
		slot = 1;
		live = 1;
	} else {
		fprintf(stderr, "unknown mode: %s\n", what);
		return 2;
	}
	int r = apply_media(path, slot, live);
	if (r == 0)
		printf("APPLY-OK %s %s\n", what, path);
	else
		fprintf(stderr, "APPLY-ERROR %s %s\n", what, path);
	return r == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "--apply")) {
		if (argc < 4) {
			fprintf(stderr, "usage: nova-wallpaper --apply <file> <home|live|lock|lock-live>\n");
			return 2;
		}
		return cli_apply(argv[2], argv[3]);
	}
	if (argc >= 2 && !strcmp(argv[1], "--list")) {
		scan_media();
		for (int i = 0; i < nitems; i++)
			printf("%s\t%s\n", items[i].is_video ? "video" : "image", items[i].path);
		return 0;
	}
	if (argc >= 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
		printf("usage: nova-wallpaper [--list | --apply <file> <home|live|lock|lock-live>]\n");
		return 0;
	}

	if (nv_ui_init() < 0)
		return 1;
	ui_active = 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	nv_splash_draw("Hình nền", "Đang tìm ảnh và video...", 0xE1BC, 15);
	mkdir(DBG_DIR, 0755);
	scan_media();
	load_sources();
	thumbs_reset();

	time_t now = time(NULL);
	struct tm clock_tm;
	localtime_r(&now, &clock_tm);
	int last_min = clock_tm.tm_min;

	draw();
	while (running) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			tap(x, y);
			if (running)
				draw();
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
			if (running)
				draw();
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else if (toast_until && now_ms() >= toast_until) {
			toast_until = 0;
			draw();
		} else {
			nv_wait(thumb_qn ? 16 : 30);
			debug_cmd();
			if (!running)
				break;
			debug_frame();
			if (thumb_load_one())
				draw();
			now = time(NULL);
			localtime_r(&now, &clock_tm);
			if (clock_tm.tm_min != last_min) {
				last_min = clock_tm.tm_min;
				draw();
			}
		}
	}
	free(prev_rgb);
	return 0;
}
