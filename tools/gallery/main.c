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
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>

#include "nova-ui.h"
#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

#define MAX_IMG   512
#define THUMB_SLOTS 18
#define THUMB_PX   360
#define DBG_DIR "/opt/state/debug"

static int ui_u;
static int margin, sbh;
static int running = 1;

static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }
static int top_h(void) { return sbh + dp(52); }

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

struct thumb {
	int idx;
	int64_t used;
	unsigned char *rgb;
	int w, h;
};
static struct thumb thumbs[THUMB_SLOTS];
static int64_t thumb_clock;

static void free_thumb(struct thumb *t)
{
	free(t->rgb);
	t->rgb = NULL;
	t->idx = -1;
}
static void thumbs_reset(void)
{
	for (int i = 0; i < THUMB_SLOTS; i++)
		free_thumb(&thumbs[i]);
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

static unsigned char *thumb_for(int idx, int *out_w, int *out_h)
{
	if (idx < 0 || idx >= nphoto)
		return NULL;
	for (int i = 0; i < THUMB_SLOTS; i++)
		if (thumbs[i].idx == idx) {
			thumbs[i].used = ++thumb_clock;
			*out_w = thumbs[i].w;
			*out_h = thumbs[i].h;
			return thumbs[i].rgb;
		}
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
	*out_w = w;
	*out_h = h;
	return rgb;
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

static const char *trunc_text(const char *s, int maxw, int scale)
{
	static char out[256];
	snprintf(out, sizeof(out), "%s", s);
	while (out[0] && nv_textw(scale, out) > maxw)
		out[strlen(out) - 1] = 0;
	return out;
}

static void fmt_date(time_t t, char *out, int n)
{
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(out, n, "%02d/%02d/%04d %02d:%02d",
		 tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900,
		 tm.tm_hour, tm.tm_min);
}

static void draw_top(const char *title, const char *sub)
{
	nv_fill(0, 0, W(), top_h(), NV_BG);
	nv_fill(0, top_h() - dp(1), W(), dp(1), NV_DIVIDER);
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
	int bd = dp(40);
	int bx = margin, by = sbh + dp(6);
	nv_rrect(bx, by, bd, bd, bd / 2, NV_PANEL2);
	nv_text(bx + dp(11), by + dp(4), 3, NV_TEXT, "<");
	int tx = bx + bd + dp(12);
	nv_text(tx, sbh + dp(2), 2, NV_TEXT, title);
	if (sub)
		nv_text(tx, sbh + dp(30), 1, NV_DIM, sub);
}

static void draw_grid(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	char sub[64];
	if (nphoto)
		snprintf(sub, sizeof(sub), "%d mục · mới nhất trước", nphoto);
	else
		snprintf(sub, sizeof(sub), "Chưa có ảnh");
	draw_top("Gallery", sub);

	int gy = top_h() + dp(4);
	int gh = H() - gy - dp(8);
	int gap = dp(6);
	int cell = (W() - 2 * margin - 2 * gap) / 3;
	int ch = cell + dp(8);
	int rows = (nphoto + 2) / 3;
	int maxs = rows * ch - gh;
	if (maxs < 0)
		maxs = 0;
	if (grid_scroll > maxs)
		grid_scroll = maxs;
	if (grid_scroll < 0)
		grid_scroll = 0;

	int first_row = grid_scroll / ch;
	int tw = 0, th = 0;
	for (int i = first_row * 3; i < nphoto; i++) {
		int r = i / 3, c = i % 3;
		int x = margin + c * (cell + gap);
		int y = gy + r * ch - grid_scroll;
		if (y >= gy + gh)
			break;
		if (y + ch <= gy)
			continue;
		unsigned char *t = thumb_for(i, &tw, &th);
		if (t && tw > 0 && th > 0) {
			int dw = cell, dh = cell;
			if (tw >= th)
				dh = th * cell / tw;
			else
				dw = tw * cell / th;
			if (dh < 1)
				dh = 1;
			if (dw < 1)
				dw = 1;
			int ox = x + (cell - dw) / 2;
			int oy = y + (cell - dh) / 2;
			nv_rrect(x, y, cell, cell, dp(6), NV_PANEL2);
			draw_rgb_rect(ox, oy, dw, dh, t, tw, th,
				      x, y, x + cell, y + cell);
		} else {
			nv_rrect(x, y, cell, cell, dp(6), NV_PANEL2);
			circle(x + cell / 2, y + cell / 2, cell / 6, NV_BORDER);
		}
		char idxs[24];
		snprintf(idxs, sizeof(idxs), "%d", i + 1);
		nv_text(x + dp(3), y + cell - dp(18), 1, 0xffffff, idxs);
	}
	if (!nphoto) {
		nv_text_center(H() / 2 - dp(20), 2, NV_DIM,
			       "Chưa có ảnh trong DCIM");
		nv_text_center(H() / 2 + dp(12), 1, NV_FAINT,
			       "Ảnh chụp từ Camera và ảnh chụp màn hình");
	}
	if (maxs > 0) {
		int sb_h = gh * gh / (rows * ch);
		if (sb_h < dp(30))
			sb_h = dp(30);
		int sb_y = gy + grid_scroll * (gh - sb_h) / maxs;
		nv_rrect(W() - dp(5), sb_y, dp(3), sb_h, dp(2), NV_BORDER);
	}
}

static void draw_viewer(void)
{
	nv_fill(0, 0, W(), H(), 0x000000);
	if (full_img && cur >= 0 && cur < nphoto) {
		int dw = W(), dh = W() * fh / fw;
		if (dh > H()) {
			dh = H();
			dw = H() * fw / fh;
		}
		int ox = (W() - dw) / 2;
		int oy = (H() - dh) / 2;
		draw_rgb_rect(ox, oy, dw, dh, full_img, fw, fh, 0, 0, W(), H());
	} else {
		nv_text_center(H() / 2, 2, NV_DIM, "Không mở được ảnh");
	}
	if (!chrome)
		return;

	nv_fill(0, 0, W(), top_h(), 0x0f1317);
	nv_fill(0, top_h() - dp(1), W(), dp(1), NV_DIVIDER);
	int bd = dp(40);
	int bx = margin, by = sbh + dp(6);
	nv_rrect(bx, by, bd, bd, bd / 2, NV_PANEL2);
	nv_text(bx + dp(11), by + dp(4), 3, NV_TEXT, "<");
	if (cur >= 0 && cur < nphoto) {
		nv_text(bx + bd + dp(12), sbh + dp(2), 1, NV_TEXT,
			trunc_text(photos[cur].name, W() - 2 * margin -
				   bd - dp(120), 1));
		char meta[96];
		char hz[32];
		if (photos[cur].size >= 1000000)
			snprintf(hz, sizeof(hz), "%.1f MB",
				 (double)photos[cur].size / 1e6);
		else
			snprintf(hz, sizeof(hz), "%.1f KB",
				 (double)photos[cur].size / 1e3);
		snprintf(meta, sizeof(meta), "%d/%d · %dx%d · %s", cur + 1,
			 nphoto, fw, fh, hz);
		nv_text(bx + bd + dp(12), sbh + dp(26), 1, NV_DIM, meta);
	}
	/* bottom hint */
	int hy = H() - dp(44);
	nv_fill(0, hy, W(), dp(44), 0x1a1f26);
	char hint[128];
	char d[40];
	if (cur >= 0 && cur < nphoto) {
		fmt_date(photos[cur].mtime, d, sizeof(d));
		snprintf(hint, sizeof(hint), "%s · vuốt để chuyển ảnh", d);
	} else {
		snprintf(hint, sizeof(hint), "vuốt để chuyển ảnh");
	}
	nv_text_center(hy + dp(13), 1, 0xcfd8df, hint);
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
	else
		draw_grid();
	nv_present();
	debug_frame();
}

/* ---------------- input ---------------- */

static int in_top_back(int x, int y)
{
	int bd = dp(40);
	return y >= sbh && y < sbh + bd + dp(12) && x >= margin &&
	       x < margin + bd + dp(4);
}

static void open_viewer(int i)
{
	if (i < 0 || i >= nphoto)
		return;
	cur = i;
	chrome = 1;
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
	load_full(cur);
}

static void tap(int x, int y)
{
	if (viewer) {
		if (in_top_back(x, y)) {
			viewer = 0;
			return;
		}
		chrome = !chrome;
		return;
	}
	if (in_top_back(x, y)) {
		running = 0;
		return;
	}
	int gy = top_h() + dp(4);
	if (y < gy)
		return;
	int gap = dp(6);
	int cell = (W() - 2 * margin - 2 * gap) / 3;
	int ch = cell + dp(8);
	int r = (y - gy + grid_scroll) / ch;
	int col = (x - margin) / (cell + gap);
	if (col > 2 || x < margin)
		return;
	int i = r * 3 + col;
	if (i >= 0 && i < nphoto)
		open_viewer(i);
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_HOME:
	case NV_GESTURE_BACK:
		running = 0;
		break;
	case NV_GESTURE_RECENTS: {
		FILE *f = fopen("/opt/state/after_app", "w");
		if (f) {
			fprintf(f, "recents\n");
			fclose(f);
		}
		running = 0;
		break;
	}
	case NV_GESTURE_PAGE_NEXT:
		if (viewer)
			viewer_step(1);
		break;
	case NV_GESTURE_PAGE_PREV:
		if (viewer)
			viewer_step(-1);
		break;
	case NV_GESTURE_SCROLL_UP:
		if (!viewer) {
			int gh = H() - top_h() - dp(12);
			int gap = dp(6);
			int cell = (W() - 2 * margin - 2 * gap) / 3;
			int ch = cell + dp(8);
			int maxs = ((nphoto + 2) / 3) * ch - gh;
			grid_scroll += gh / 2;
			if (grid_scroll > maxs)
				grid_scroll = maxs;
			if (grid_scroll < 0)
				grid_scroll = 0;
		}
		break;
	case NV_GESTURE_SCROLL_DOWN:
		if (!viewer) {
			int gh = H() - top_h() - dp(12);
			int gap = dp(6);
			int cell = (W() - 2 * margin - 2 * gap) / 3;
			int ch = cell + dp(8);
			int maxs = ((nphoto + 2) / 3) * ch - gh;
			grid_scroll -= gh / 2;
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
	sbh = dp(24);
	for (int i = 0; i < THUMB_SLOTS; i++)
		thumbs[i].idx = -1;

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
			nv_wait(40);
			debug_cmd();
			debug_frame();
		}
	}
	free(full_img);
	thumbs_reset();
	return 0;
}
