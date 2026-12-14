/* nova-files - file browser for NovaLinux.
 *
 * Browses the userdata volume (starts at /opt), opens text files in a
 * scrollable reader and images in a fit viewer. Drives DRM/KMS directly
 * through the UI kit, like nova-camera.
 *
 * Layout follows the QEAFIVELS frame grid used by the rest of the shell:
 * 16 dp side margins, a 56 dp top app bar, a 64 dp full-width nav bar and
 * a joined file list whose rows own their separators. Every surface, ink
 * and accent comes from nv_theme() so the app renders in both themes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/statvfs.h>
#endif

#include "nova-ui.h"
#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

#define MAX_ENT   4096
#define MAX_LINES 4000
#define LINE_CAP  200
#define START_DIR "/opt"

static int ui_u;
static int margin, sbh;

static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

/* ---- frame grid ------------------------------------------------------- */

#define BAR_TOP   56          /* top app bar, below the status bar  */
#define BAR_NAV   64          /* bottom nav bar                     */
#define ROW_H     64          /* file row: 40 dp tile + 2 x 12      */
#define SET_ROW   56          /* settings row                       */
#define TILE      40          /* leading type tile                  */
#define PAD_ROW   16          /* row horizontal padding             */
#define RAD_CARD  12

/* Declared here because the frame grid below asks which tab is showing:
 * only the Files tab carries the breadcrumb and the filter row, so the list
 * starts higher on the other three. */
enum { TAB_FILES, TAB_FAV, TAB_RECENT, TAB_SETTINGS };
static int tab = TAB_FILES;

static int list_count(void);
static void draw_settings(void);

static int top_h(void) { return sbh + dp(BAR_TOP); }
static int row_h(void) { return dp(ROW_H); }
static int row_pitch(void) { return row_h(); }
static int nav_h(void) { return dp(BAR_NAV); }
static int nav_y(void) { return H() - dp(BAR_NAV + 8); }
static int body_top(void) { return top_h() + dp(8); }
static int crumb_h(void) { return dp(32); }
static int seg_h(void) { return dp(34); }
static int sect_h(void) { return dp(28); }
static int seg_y(void) { return body_top() + crumb_h() + dp(12); }
static int sect_y(void)
{
	return tab == TAB_FILES ? seg_y() + seg_h() + dp(12) : body_top();
}
static int list_top(void) { return sect_y() + sect_h() + dp(4); }
static int list_bottom(void) { return nav_y() - dp(8); }

/* ---- palette ---------------------------------------------------------- */

/* Surfaces, ink and accent are theme roles. File-type hues are fixed: a
 * folder is amber in both themes, the tile behind it is that hue mixed
 * into the current panel so the tint tracks the surface. */
#define TONE_DIR  0xFFC24B
#define TONE_IMG  0x63E6BE
#define TONE_TXT  0xF2B8C6

enum { FILTER_ALL, FILTER_DIR, FILTER_IMG, FILTER_TXT };
static int filter = FILTER_ALL;
enum { SORT_NAME, SORT_DATE, SORT_SIZE };
static int sort_mode = SORT_NAME;
static int show_hidden;

#define FAV_FILE  "/opt/state/files_favorites"
#define REC_FILE  "/opt/state/files_recent"
#define HID_FILE  "/opt/state/files_hidden"
#define MAX_PATHS 64
static char fav_paths[MAX_PATHS][512];
static int nfav;
static char rec_paths[MAX_PATHS][512];
static int nrec;

static int running = 1;

static char toast_msg[160];
static int64_t toast_until;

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
	toast_until = now_ms() + 2500;
}

/* ---------------- model ---------------- */

struct ent {
	char name[256];
	int isdir;
	long long size;
	time_t mtime;
	int children;
};

static char cwd[512];
static struct ent ents[MAX_ENT];
static int nent;
static int vis[MAX_ENT];      /* indices surviving the filter */
static int nvis;
static int scroll_px;

enum { M_LIST, M_TEXT, M_IMAGE, M_INFO };
static int mode = M_LIST;

static char *txt;
static size_t txtlen;
static int txt_scroll;
static char *lines[MAX_LINES];
static int nlines;
static char txt_name[256];

static unsigned char *img;
static int iw, ih;
static char img_name[256];

static char info_name[256];
static long long info_size;
static time_t info_mtime;
static int info_isdir;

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
	/* Vietnamese writes the decimal separator as a comma. */
	for (char *p = out; *p; p++)
		if (*p == '.')
			*p = ',';
}

/* Secondary line: today and this year read better as a relative date than
 * as a full timestamp, and it keeps the row meta short enough to survive a
 * long Vietnamese file name. */
static void fmt_when(time_t t, char *out, int n)
{
	struct tm tm, tn;
	localtime_r(&t, &tm);
	time_t now = time(NULL);
	localtime_r(&now, &tn);
	if (tm.tm_year == tn.tm_year && tm.tm_yday == tn.tm_yday)
		snprintf(out, n, "Hôm nay, %02d:%02d", tm.tm_hour, tm.tm_min);
	else if (tm.tm_year == tn.tm_year)
		snprintf(out, n, "%02d/%02d, %02d:%02d", tm.tm_mday,
			 tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
	else
		snprintf(out, n, "%02d/%02d/%04d", tm.tm_mday,
			 tm.tm_mon + 1, tm.tm_year + 1900);
}

static void fmt_time(time_t t, char *out, int n)
{
	struct tm tm;
	localtime_r(&t, &tm);
	snprintf(out, n, "%02d/%02d/%04d %02d:%02d",
		 tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900,
		 tm.tm_hour, tm.tm_min);
}

/* ---------------- persistent state (favorites, recents, settings) ------- */

static int state_read_lines(const char *path, char (*out)[512], int max)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	int n = 0;
	while (n < max && fgets(out[n], 512, f)) {
		size_t l = strlen(out[n]);
		while (l && (out[n][l - 1] == '\n' || out[n][l - 1] == '\r'))
			out[n][--l] = 0;
		if (l)
			n++;
	}
	fclose(f);
	return n;
}

static void state_write_lines(const char *path, char (*lines)[512], int n)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	for (int i = 0; i < n; i++)
		fprintf(f, "%s\n", lines[i]);
	fclose(f);
}

static int state_int(const char *path, int def)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return def;
	int v = def;
	if (fscanf(f, "%d", &v) != 1)
		v = def;
	fclose(f);
	return v;
}

static void state_set_int(const char *path, int v)
{
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	fprintf(f, "%d\n", v);
	fclose(f);
}

static int path_index(char (*lines)[512], int n, const char *value)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(lines[i], value))
			return i;
	return -1;
}

static void favorite_toggle(const char *path)
{
	int idx = path_index(fav_paths, nfav, path);
	if (idx >= 0) {
		for (int i = idx; i < nfav - 1; i++)
			memcpy(fav_paths[i], fav_paths[i + 1], 512);
		nfav--;
	} else if (nfav < MAX_PATHS) {
		snprintf(fav_paths[nfav], 512, "%s", path);
		nfav++;
	}
	state_write_lines(FAV_FILE, fav_paths, nfav);
}

#define REC_MAX 20
static void recent_add(const char *path)
{
	int idx = path_index(rec_paths, nrec, path);
	int n = idx >= 0 ? idx : (nrec < REC_MAX ? nrec : REC_MAX - 1);
	for (int i = n; i > 0; i--)
		memcpy(rec_paths[i], rec_paths[i - 1], 512);
	snprintf(rec_paths[0], 512, "%s", path);
	nrec = n + 1;
	state_write_lines(REC_FILE, rec_paths, nrec);
}

static void load_state(void)
{
	nfav = state_read_lines(FAV_FILE, fav_paths, MAX_PATHS);
	nrec = state_read_lines(REC_FILE, rec_paths, REC_MAX);
	show_hidden = state_int(HID_FILE, 0);
}

static int count_children(const char *path)
{
	DIR *d = opendir(path);
	if (!d)
		return 0;
	int n = 0;
	struct dirent *de;
	while ((de = readdir(d)))
		if (strcmp(de->d_name, ".") && strcmp(de->d_name, ".."))
			n++;
	closedir(d);
	return n;
}

static void path_join(char *out, size_t n, const char *base, const char *name)
{
	snprintf(out, n, "%s%s%s", base,
		 strcmp(base, "/") ? "/" : "", name);
}

static const char *base_name(const char *path)
{
	const char *slash = strrchr(path, '/');
	return slash && slash[1] ? slash + 1 : path;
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

static int is_text(const char *name)
{
	return ends_ci(name, ".txt") || ends_ci(name, ".md") ||
	       ends_ci(name, ".conf") || ends_ci(name, ".cfg") ||
	       ends_ci(name, ".json") || ends_ci(name, ".sh") ||
	       ends_ci(name, ".log") || ends_ci(name, ".ini") ||
	       ends_ci(name, ".c") || ends_ci(name, ".h") ||
	       ends_ci(name, ".csv") || ends_ci(name, ".xml");
}

static int ci_cmp(const char *a, const char *b)
{
	for (;; a++, b++) {
		int ca = (unsigned char)*a, cb = (unsigned char)*b;
		if (ca >= 'A' && ca <= 'Z')
			ca += 32;
		if (cb >= 'A' && cb <= 'Z')
			cb += 32;
		if (ca != cb)
			return ca - cb;
		if (!ca)
			return 0;
	}
}

/* Directories always sort first; the order inside each group is the one the
 * section header names. The descending flag never reorders the groups. */
static int ent_cmp(const void *pa, const void *pb)
{
	const struct ent *a = pa, *b = pb;
	if (a->isdir != b->isdir)
		return a->isdir ? -1 : 1;
	int r = 0;
	if (sort_mode == SORT_DATE)
		r = a->mtime < b->mtime ? -1 : a->mtime > b->mtime ? 1 : 0;
	else if (sort_mode == SORT_SIZE)
		r = a->size < b->size ? -1 : a->size > b->size ? 1 : 0;
	if (r == 0)
		r = ci_cmp(a->name, b->name);
	return sort_mode == SORT_NAME ? r : -r;
}

static int ent_kind(const char *name, int isdir)
{
	if (isdir)
		return 0;
	if (is_image(name))
		return 1;
	if (is_text(name))
		return 2;
	return 3;
}

static void refilter(void)
{
	nvis = 0;
	for (int i = 0; i < nent && i < MAX_ENT; i++) {
		int k = ent_kind(ents[i].name, ents[i].isdir);
		if (filter == FILTER_DIR && k != 0)
			continue;
		if (filter == FILTER_IMG && k != 1)
			continue;
		if (filter == FILTER_TXT && k != 2)
			continue;
		vis[nvis++] = i;
	}
}

#define DBG_DIR "/opt/state/debug"

static int load_dir(void)
{
	DIR *d = opendir(cwd);
	if (!d)
		return -1;
	struct dirent *de;
	nent = 0;
	while ((de = readdir(d)) && nent < MAX_ENT) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (de->d_name[0] == '.' && !show_hidden)
			continue;
		struct stat st;
		char p[768];
		path_join(p, sizeof(p), cwd, de->d_name);
		if (stat(p, &st) != 0)
			continue;
		struct ent *e = &ents[nent];
		snprintf(e->name, sizeof(e->name), "%s", de->d_name);
		e->isdir = S_ISDIR(st.st_mode);
		e->size = (long long)st.st_size;
		e->mtime = st.st_mtime;
		e->children = e->isdir ? count_children(p) : 0;
		nent++;
	}
	closedir(d);
	qsort(ents, nent, sizeof(ents[0]), ent_cmp);
	refilter();
	scroll_px = 0;
	return 0;
}

static int push_dir(const char *name)
{
	if (!strcmp(name, "..")) {
		if (!strcmp(cwd, "/"))
			return 0;
		char *sl = strrchr(cwd, '/');
		if (sl == cwd)
			cwd[1] = 0;
		else if (sl)
			*sl = 0;
	} else {
		size_t used = strlen(cwd);
		size_t need = strlen(name) + 2;
		if (used + need > sizeof(cwd)) {
			toast("Đường dẫn quá dài");
			return 0;
		}
		snprintf(cwd + used, sizeof(cwd) - used, "/%s", name);
	}
	load_dir();
	recent_add(cwd);
	return 1;
}

static int up_dir(void)
{
	if (!strcmp(cwd, START_DIR) || !strcmp(cwd, "/"))
		return 0;
	return push_dir("..");
}

static void open_text(const char *name)
{
	char p[768];
	path_join(p, sizeof(p), cwd, name);
	recent_add(p);
	FILE *f = fopen(p, "rb");
	if (!f) {
		toast("Không đọc được tệp");
		return;
	}
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz < 0 || sz > 1024 * 1024) {
		fclose(f);
		toast("Tệp quá lớn để xem");
		return;
	}
	free(txt);
	txt = malloc((size_t)sz + 1);
	if (!txt) {
		fclose(f);
		return;
	}
	txtlen = fread(txt, 1, (size_t)sz, f);
	fclose(f);
	txt[txtlen] = 0;
	for (size_t i = 0; i < txtlen; i++)
		if (txt[i] == '\r' || txt[i] == '\t')
			txt[i] = ' ';
	nlines = 0;
	char *s = txt;
	while (s && *s && nlines < MAX_LINES) {
		char *nl = strchr(s, '\n');
		if (nl)
			*nl = 0;
		lines[nlines++] = s;
		s = nl ? nl + 1 : NULL;
	}
	txt_scroll = 0;
	snprintf(txt_name, sizeof(txt_name), "%s", name);
	mode = M_TEXT;
}

static void open_image(const char *name)
{
	char p[768];
	path_join(p, sizeof(p), cwd, name);
	recent_add(p);
	stbi_uc *px = stbi_load(p, &iw, &ih, NULL, 3);
	if (!px) {
		toast("Không giải mã được ảnh");
		return;
	}
	free(img);
	img = px;
	snprintf(img_name, sizeof(img_name), "%s", name);
	mode = M_IMAGE;
}

/* ---------------- primitives ---------------- */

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

static uint32_t mix(uint32_t a, uint32_t b, int t)
{
	int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
	int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
	int r = ar + (br - ar) * t / 255;
	int g = ag + (bg - ag) * t / 255;
	int bl = ab + (bb - ab) * t / 255;
	return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

static void line(int x0, int y0, int x1, int y1, int t, uint32_t col)
{
	int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
	int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	for (;;) {
		nv_fill(x0 - t / 2, y0 - t / 2, t, t, col);
		if (x0 == x1 && y0 == y1)
			break;
		int e2 = 2 * err;
		if (e2 >= dy) { err += dy; x0 += sx; }
		if (e2 <= dx) { err += dx; y0 += sy; }
	}
}

/* Vertical centring for an em box of 16*s px inside a band. nv_text takes
 * the top of the em box, not a baseline, so this is the only conversion the
 * screens need. */
static int vtext(int band_y, int band_h, int s)
{
	return band_y + (band_h - 16 * s) / 2;
}

/* A rounded panel clipped to the viewport. rt/rb are 0 when the group's own
 * edge is scrolled out of view, which keeps the corners off the clip line
 * and the join between the panel and the scrolled rows invisible. */
static void panel_fill(int x, int w, int y0, int y1, int rt, int rb, uint32_t col)
{
	if (y1 <= y0 || w <= 0)
		return;
	int h = y1 - y0;
	int rmax = w / 2;
	if (rt > rmax) rt = rmax;
	if (rb > rmax) rb = rmax;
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

/* ---------------- glyphs ---------------- */

static void folder_glyph(int x, int y, int sz, uint32_t body, uint32_t hi)
{
	int rad = sz / 6;
	nv_rrect(x, y + sz / 4, sz / 2, sz / 4, rad, body);
	nv_rrect(x, y + sz / 3, sz, sz * 2 / 3, rad, body);
	nv_fill(x + sz / 6, y + sz / 3 + sz / 10, sz - sz / 3, sz / 10, hi);
}

/* dir = +1 points right (drill in), -1 points left (back / up). x is the
 * left edge of the glyph box either way. */
static void chevron(int x, int y, int w, int h, int t, int dir, uint32_t col)
{
	int ax = dir > 0 ? x : x + w;
	int ex = dir > 0 ? x + w : x;
	line(ax, y, ex, y + h / 2, t, col);
	line(ex, y + h / 2, ax, y + h, t, col);
}

static void dots_glyph(int cx, int cy, int sz, uint32_t col)
{
	int r = sz / 10 > 1 ? sz / 10 : 2;
	circle(cx - sz / 4, cy, r, col);
	circle(cx, cy, r, col);
	circle(cx + sz / 4, cy, r, col);
}

/* A five-point star as a filled polygon. The previous 12x12 bitmap scaled
 * to the icon box and read as a jagged blob next to the vector folder and
 * gear, so the outline is drawn at the real size instead. */
static const int STAR_UX[10] = { 0, 588, 951, 951, 588, 0, -588, -951, -951, -588 };
static const int STAR_UY[10] = { -1000, -809, -309, 309, 809, 1000, 809, 309, -309, -809 };

static void poly_fill(const int *xs, const int *ys, int n, uint32_t col)
{
	int miny = ys[0], maxy = ys[0];
	for (int i = 1; i < n; i++) {
		if (ys[i] < miny) miny = ys[i];
		if (ys[i] > maxy) maxy = ys[i];
	}
	int nodes[12];
	for (int y = miny; y <= maxy; y++) {
		int cnt = 0;
		for (int i = 0, j = n - 1; i < n; j = i++) {
			if ((ys[i] < y && ys[j] >= y) || (ys[j] < y && ys[i] >= y)) {
				if (cnt < 12)
					nodes[cnt++] = xs[i] + (y - ys[i]) *
						(xs[j] - xs[i]) / (ys[j] - ys[i]);
			}
		}
		for (int a = 0; a < cnt; a++)
			for (int b = a + 1; b < cnt; b++)
				if (nodes[b] < nodes[a]) {
					int t = nodes[a];
					nodes[a] = nodes[b];
					nodes[b] = t;
				}
		for (int a = 0; a + 1 < cnt; a += 2)
			nv_fill(nodes[a], y, nodes[a + 1] - nodes[a] + 1, 1, col);
	}
}

static void star_glyph(int cx, int cy, int sz, uint32_t col)
{
	int R = sz / 2, r = sz * 38 / 100;
	int xs[10], ys[10];
	for (int i = 0; i < 10; i++) {
		int rad = (i & 1) ? r : R;
		xs[i] = cx + STAR_UX[i] * rad / 1000;
		ys[i] = cy + STAR_UY[i] * rad / 1000;
	}
	poly_fill(xs, ys, 10, col);
}

static void clock_glyph(int cx, int cy, int sz, uint32_t col)
{
	int r = sz / 2;
	int t = sz / 10 > 1 ? sz / 10 : 2;
	nv_rrect_outline(cx - r, cy - r, 2 * r, 2 * r, r, t, col);
	line(cx, cy, cx, cy - r * 2 / 3, t, col);
	line(cx, cy, cx + r / 2, cy + r / 4, t, col);
}

static void gear_glyph(int cx, int cy, int sz, uint32_t col)
{
	int r = sz / 3;
	int t = sz / 9 > 1 ? sz / 9 : 2;
	int tooth = sz / 6;
	for (int i = 0; i < 8; i++) {
		static const int ox[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
		static const int oy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
		int px = cx + ox[i] * (r + tooth / 3) - tooth / 2;
		int py = cy + oy[i] * (r + tooth / 3) - tooth / 2;
		nv_rrect(px, py, tooth, tooth, tooth / 3, col);
	}
	nv_rrect_outline(cx - r, cy - r, 2 * r, 2 * r, r, t, col);
}

/* Leading tile: a 12 % wash of the type hue with the glyph in the hue
 * itself. The wash is mixed into the current panel, so the tile stays a
 * tint of whatever surface the row sits on rather than a fixed swatch. */
static void type_tile(int kind, int x, int y, int sz)
{
	uint32_t tone = kind == 0 ? TONE_DIR : kind == 1 ? TONE_IMG :
			kind == 2 ? TONE_TXT : NV_FAINT;
	nv_rrect(x, y, sz, sz, dp(4), mix(NV_PANEL, tone, 42));
	int g = sz / 2;
	int gx = x + (sz - g) / 2, gy = y + (sz - g) / 2;
	int t = dp(1) > 0 ? dp(1) : 1;
	if (kind == 0) {
		folder_glyph(gx, gy, g, tone, mix(tone, 0xFFFFFF, 100));
	} else if (kind == 1) {
		nv_rrect_outline(gx, gy + g / 10, g, g * 3 / 4, g / 8, t, tone);
		circle(gx + g / 3, gy + g / 3, g / 10 > 0 ? g / 10 : 1, tone);
		nv_fill(gx + g / 6, gy + g * 3 / 5, g / 3, g / 8, tone);
	} else if (kind == 2) {
		for (int i = 0; i < 4; i++) {
			int ww = g - g / 4 - (i == 3 ? g / 3 : 0);
			int lh = g / 12 > 0 ? g / 12 : 1;
			nv_fill(gx + g / 8, gy + g / 8 + i * g / 5, ww, lh, tone);
		}
	} else {
		nv_rrect_outline(gx + g / 6, gy + g / 6, g * 2 / 3, g * 2 / 3,
				 g / 10, t, tone);
	}
}

static const char *trunc_name(const char *nm, int maxw, int s)
{
	static char out[256];
	int i = 0;
	snprintf(out, sizeof(out), "%s", nm);
	while (i < (int)strlen(out) && nv_textw(s, out) > maxw)
		out[strlen(out) - 1] = 0;
	return out;
}

/* ---------------- chrome ---------------- */

static void draw_status(void)
{
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
}

static void app_bar(const char *title, int back)
{
	nv_fill(0, 0, W(), top_h(), NV_BG);
	nv_fill(0, top_h() - dp(1), W(), dp(1), NV_DIVIDER);
	int bx = margin;
	if (back) {
		int bs = dp(40);
		chevron(bx + dp(15), sbh + (dp(BAR_TOP) - dp(16)) / 2,
			dp(9), dp(16), dp(2), -1, NV_TEXT);
		bx += bs + dp(4);
	}
	nv_text(bx, vtext(sbh, dp(BAR_TOP), 4), 4, NV_TEXT,
		trunc_name(title, W() - margin - bx - dp(48), 4));
}

static int more_btn_x(void) { return W() - margin - dp(40); }
static int more_btn_y(void) { return sbh + (dp(BAR_TOP) - dp(40)) / 2; }

static void app_bar_list(void)
{
	const char *title = tab == TAB_FILES ? "Tệp của tôi" :
			    tab == TAB_FAV ? "Yêu thích" :
			    tab == TAB_RECENT ? "Gần đây" : "Cài đặt";
	app_bar(title, 0);
	int bs = dp(40);
	int bx = more_btn_x(), by = more_btn_y();
	dots_glyph(bx + bs / 2, by + bs / 2, dp(18),
		   show_hidden ? NV_ACCENT : NV_DIM);
}

static void breadcrumb(void)
{
	int y = body_top(), h = crumb_h();
	int x = margin, w = W() - 2 * margin;
	int btn = dp(32);
	if (strcmp(cwd, START_DIR))
		chevron(x + dp(12), y + (h - dp(16)) / 2, dp(9), dp(16), dp(2), -1, NV_DIM);
	int lx = x + btn + dp(4);
	int maxw = x + w - lx - btn - dp(8);
	nv_text(lx, vtext(y, h, 2), 2, NV_DIM, trunc_name(cwd, maxw, 2));
	int fav = path_index(fav_paths, nfav, cwd) >= 0;
	star_glyph(x + w - btn + btn / 2, y + h / 2, dp(18),
		   fav ? NV_ACCENT : NV_FAINT);
}

static const char *const FILTER_LABEL[4] = {
	"Tất cả", "Thư mục", "Ảnh", "Văn bản"
};

static void segmented(void)
{
	int y = seg_y(), h = seg_h();
	int x = margin, w = W() - 2 * margin;
	int sw = (w - dp(4)) / 4;
	nv_rrect(x, y, w, h, dp(10), NV_PANEL3);
	for (int i = 0; i < 4; i++) {
		int sx = x + dp(2) + i * sw;
		if (i == filter)
			nv_rrect(sx, y + dp(2), sw, h - dp(4), dp(8), NV_PANEL);
		int tw = nv_textw(2, FILTER_LABEL[i]);
		nv_text(sx + (sw - tw) / 2, vtext(y, h, 2), 2,
			i == filter ? NV_TEXT : NV_DIM, FILTER_LABEL[i]);
	}
}

static const char *sort_label(void)
{
	return sort_mode == SORT_NAME ? "Tên" :
	       sort_mode == SORT_DATE ? "Ngày" : "Cỡ";
}

static void section_header(void)
{
	int y = sect_y(), h = sect_h();
	char buf[64];
	int n = list_count();
	if (tab == TAB_FILES)
		snprintf(buf, sizeof(buf), "%d mục", n);
	else if (tab == TAB_FAV)
		snprintf(buf, sizeof(buf), "%d mục yêu thích", n);
	else
		snprintf(buf, sizeof(buf), "%d mục gần đây", n);
	nv_text(margin, vtext(y, h, 2), 2, NV_FAINT, buf);
	if (tab == TAB_FILES)
		nv_text_right(W() - margin, vtext(y, h, 2), 2, NV_ACCENT, sort_label());
}

static void bottom_nav(void)
{
	int y = nav_y(), h = nav_h();
	static const char *labels[4] = { "Thư mục", "Yêu thích", "Gần đây", "Cài đặt" };
	nv_fill(0, y, W(), h, NV_PANEL);
	nv_fill(0, y, W(), dp(1), NV_DIVIDER);
	int cw = W() / 4;
	for (int i = 0; i < 4; i++) {
		int cx = i * cw + cw / 2;
		int active = i == tab;
		if (active) {
			int pw = dp(56), ph = dp(28);
			nv_rrect(cx - pw / 2, y + dp(6), pw, ph, ph / 2, NV_ACCENT_SOFT);
		}
		uint32_t col = active ? NV_ACCENT : NV_DIM;
		int isz = dp(18);
		int iy = y + dp(6) + (dp(28) - isz) / 2;
		if (i == 0)
			folder_glyph(cx - isz / 2, iy, isz, col, col);
		else if (i == 1)
			star_glyph(cx, iy + isz / 2, isz, col);
		else if (i == 2)
			clock_glyph(cx, iy + isz / 2, isz, col);
		else
			gear_glyph(cx, iy + isz / 2, isz, col);
		int tw = nv_textw(2, labels[i]);
		nv_text(cx - tw / 2, y + dp(38), 2, col, labels[i]);
	}
}

/* ---------------- list ---------------- */

static int list_count(void)
{
	return tab == TAB_FAV ? nfav : tab == TAB_RECENT ? nrec : nvis;
}

static void row_meta(const struct ent *e, char *out, size_t n)
{
	char ts[48];
	fmt_when(e->mtime, ts, sizeof(ts));
	if (e->isdir) {
		snprintf(out, n, "%d mục · %s", e->children, ts);
	} else {
		char hz[32];
		human_size(e->size, hz, sizeof(hz));
		snprintf(out, n, "%s · %s", hz, ts);
	}
}

static void draw_file_row(int i, int y)
{
	struct ent *e = &ents[vis[i]];
	int x = margin, w = W() - 2 * margin, h = row_h();
	int ts = dp(TILE);
	int tx = x + dp(PAD_ROW);
	int ty = y + (h - ts) / 2;
	int kind = ent_kind(e->name, e->isdir);
	type_tile(kind, tx, ty, ts);
	int lx = tx + ts + dp(PAD_ROW);
	int rw = x + w - dp(PAD_ROW) - (e->isdir ? dp(18) : 0) - lx;
	int ny = y + (h - (16 * 3 + dp(4) + 16 * 2)) / 2;
	nv_text(lx, ny, 3, NV_TEXT, trunc_name(e->name, rw, 3));
	char meta[96];
	row_meta(e, meta, sizeof(meta));
	nv_text(lx, ny + 16 * 3 + dp(4), 2, NV_DIM, meta);
	if (e->isdir)
		chevron(x + w - dp(PAD_ROW) - dp(7), y + h / 2 - dp(6),
			dp(7), dp(12), dp(2), 1, NV_FAINT);
}

static void draw_path_row(int i, int y, const char *path)
{
	int x = margin, w = W() - 2 * margin, h = row_h();
	struct stat st;
	int isdir = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
	int ts = dp(TILE);
	int tx = x + dp(PAD_ROW);
	int ty = y + (h - ts) / 2;
	int kind = ent_kind(path, isdir);
	type_tile(kind, tx, ty, ts);
	int lx = tx + ts + dp(PAD_ROW);
	int rw = x + w - dp(PAD_ROW) - dp(18) - lx;
	int ny = y + (h - (16 * 3 + dp(4) + 16 * 2)) / 2;
	nv_text(lx, ny, 3, NV_TEXT, trunc_name(base_name(path), rw, 3));
	nv_text(lx, ny + 16 * 3 + dp(4), 2, NV_DIM, trunc_name(path, rw, 2));
	chevron(x + w - dp(PAD_ROW) - dp(7), y + h / 2 - dp(6),
		dp(7), dp(12), dp(2), 1, NV_FAINT);
	(void)i;
}

static void empty_state(const char *msg, const char *hint)
{
	int top = list_top(), bot = list_bottom();
	int cy = top + (bot - top) / 2;
	nv_text_center(cy - 16 * 2 - dp(4), 2, NV_DIM, msg);
	if (hint)
		nv_text_center(cy + dp(8), 2, NV_FAINT, hint);
}

static void draw_rows(void)
{
	if (tab == TAB_SETTINGS) {
		draw_settings();
		return;
	}
	int top = list_top(), bottom = list_bottom();
	int view = bottom - top;
	int n = list_count();
	if (n * row_pitch() <= view)
		scroll_px = 0;
	int maxs = n * row_pitch() - view;
	if (maxs < 0)
		maxs = 0;
	if (scroll_px > maxs)
		scroll_px = maxs;
	if (scroll_px < 0)
		scroll_px = 0;

	if (n == 0) {
		if (tab == TAB_FAV)
			empty_state("Chưa có mục yêu thích", "Nhấn ngôi sao để ghim thư mục");
		else if (tab == TAB_RECENT)
			empty_state("Chưa có mục gần đây", NULL);
		else if (filter == FILTER_ALL)
			empty_state("Thư mục trống", NULL);
		else
			empty_state("Không có mục phù hợp", "Chọn “Tất cả” để xem hết");
		return;
	}

	/* One panel behind the whole group; the corners only round where the
	 * group's own edge is on screen. */
	int gy0 = top - scroll_px;
	int gy1 = gy0 + n * row_h();
	panel_fill(margin, W() - 2 * margin,
		   gy0 > top ? gy0 : top, gy1 < bottom ? gy1 : bottom,
		   gy0 >= top ? dp(RAD_CARD) : 0,
		   gy1 <= bottom ? dp(RAD_CARD) : 0, NV_PANEL);

	int first = scroll_px / row_pitch();
	for (int i = first; i < n; i++) {
		int y = top + i * row_pitch() - scroll_px;
		if (y >= bottom)
			break;
		if (y + row_h() <= top)
			continue;
		if (tab == TAB_FILES)
			draw_file_row(i, y);
		else if (tab == TAB_FAV)
			draw_path_row(i, y, fav_paths[i]);
		else
			draw_path_row(i, y, rec_paths[i]);
		/* The separator belongs between rows: the last one never has it,
		 * and it starts at the text, not at the tile. */
		if (i + 1 < n) {
			int hx = margin + dp(PAD_ROW) + dp(TILE) + dp(PAD_ROW);
			int hw = W() - margin - dp(PAD_ROW) - hx;
			int hy = y + row_h() - dp(1);
			if (hy > top && hy < bottom && hw > 0)
				nv_fill(hx, hy, hw, dp(1), NV_DIVIDER);
		}
	}
	if (maxs > 0) {
		int sb_h = view * view / (n * row_pitch());
		if (sb_h < dp(30))
			sb_h = dp(30);
		int sb_y = top + scroll_px * (view - sb_h) / maxs;
		nv_rrect(W() - dp(4), sb_y, dp(3), sb_h, dp(2), NV_ACCENT);
	}
}

/* ---------------- settings ---------------- */

/* Settings is two labelled groups: the volume, then the options. The labels
 * are what stop the screen reading as two cards floating in a void. */
static int set_card_y(void) { return body_top() + dp(28) + dp(4); }
static int set_opt_y(void) { return set_card_y() + dp(64) + dp(16); }
static int set_top(void) { return set_opt_y() + dp(28) + dp(4); }
static int set_row_h(void) { return dp(SET_ROW); }

static void sect_label(const char *t, int y)
{
	nv_text(margin, vtext(y, dp(28), 2), 2, NV_FAINT, t);
}

/* Volume usage for the settings card. The device always takes the statvfs
 * branch; the host preview has no statvfs, so it reports a fixed volume and
 * the card can still be reviewed. */
static void fs_usage(long long *used, long long *total)
{
#ifdef __linux__
	const char *probe = "/opt";
	struct statvfs vfs;
	if (statvfs(probe, &vfs) != 0 || !vfs.f_blocks) {
		probe = "/";
		if (statvfs(probe, &vfs) != 0 || !vfs.f_blocks) {
			*used = *total = 0;
			return;
		}
	}
	*total = (long long)vfs.f_blocks * (long long)vfs.f_frsize;
	*used = *total - (long long)vfs.f_bavail * (long long)vfs.f_frsize;
#else
	*used = 45700000000LL;
	*total = 68719000000LL;
#endif
}

static void storage_card(int y)
{
	int x = margin, w = W() - 2 * margin, h = dp(64);
	nv_rrect(x, y, w, h, dp(RAD_CARD), NV_PANEL);
	int ty = y + dp(17);
	nv_text(x + dp(16), ty, 3, NV_TEXT, "Bộ nhớ");
	long long total = 0, used = 0;
	fs_usage(&used, &total);
	char a[32], b[32], line[80];
	if (total > 0) {
		human_size(used, a, sizeof(a));
		human_size(total, b, sizeof(b));
		snprintf(line, sizeof(line), "%s / %s", a, b);
	} else {
		snprintf(line, sizeof(line), "Không đọc được");
	}
	/* 0.927 em is Roboto's ascender, so dp(5) lands the caption on the
	 * heading's baseline instead of on its top edge. */
	nv_text_right(x + w - dp(16), ty + dp(5), 2, NV_DIM, line);
	int my = y + dp(39), th = dp(8);
	nv_rrect(x + dp(16), my, w - dp(32), th, th / 2, NV_PANEL3);
	if (total > 0) {
		int fw = (int)((w - dp(32)) * used / total);
		if (fw < th) fw = th;
		if (fw > w - dp(32)) fw = w - dp(32);
		nv_rrect(x + dp(16), my, fw, th, th / 2, NV_ACCENT);
	}
}

static void draw_settings(void)
{
	sect_label("DUNG LƯỢNG", body_top());
	storage_card(set_card_y());
	sect_label("TÙY CHỌN", set_opt_y());
	int y0 = set_top();
	int n = 5;
	int h = set_row_h();
	panel_fill(margin, W() - 2 * margin, y0, y0 + n * h,
		   dp(RAD_CARD), dp(RAD_CARD), NV_PANEL);
	char b[32];
	for (int i = 0; i < n; i++) {
		int y = y0 + i * h;
		const char *label;
		char val[48];
		int acc = 0;
		switch (i) {
		case 0:
			label = "Hiện tệp ẩn";
			snprintf(val, sizeof(val), "%s", show_hidden ? "Bật" : "Tắt");
			acc = show_hidden;
			break;
		case 1:
			label = "Giao diện";
			snprintf(val, sizeof(val), "%s", nv_theme_is_dark() ? "Tối" : "Sáng");
			break;
		case 2:
			label = "Xóa danh sách gần đây";
			snprintf(val, sizeof(val), "%d mục", nrec);
			acc = nrec > 0;
			break;
		case 3:
			label = "Xóa danh sách yêu thích";
			snprintf(val, sizeof(val), "%d mục", nfav);
			acc = nfav > 0;
			break;
		default:
			label = "NovaFiles";
			snprintf(val, sizeof(val), "1.0 · ABI v6");
			break;
		}
		nv_text(margin + dp(16), vtext(y, h, 3), 3, NV_TEXT, label);
		nv_text_right(W() - margin - dp(16), vtext(y, h, 2), 2,
			      acc ? NV_ACCENT : NV_DIM, val);
		if (i + 1 < n) {
			int hx = margin + dp(16);
			nv_fill(hx, y + h - dp(1), W() - 2 * margin - dp(32), dp(1),
				NV_DIVIDER);
		}
	}
	(void)b;
}

/* ---------------- screens ---------------- */

static void draw_list(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	app_bar_list();
	if (tab == TAB_FILES) {
		breadcrumb();
		segmented();
	}
	/* Settings draws its own group labels, so the count header would land
	 * on top of the first one. */
	if (tab != TAB_SETTINGS)
		section_header();
	draw_rows();
	bottom_nav();
}

static void draw_text(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	app_bar(txt_name, 1);

	int ty = top_h() + dp(8);
	int th = H() - ty - dp(12);
	int lh = dp(15);
	int maxs = nlines * lh - th;
	if (maxs < 0)
		maxs = 0;
	if (txt_scroll > maxs)
		txt_scroll = maxs;
	if (txt_scroll < 0)
		txt_scroll = 0;
	int first = txt_scroll / lh;
	int maxw = W() - 2 * margin;
	for (int i = first; i < nlines; i++) {
		int y = ty + i * lh - txt_scroll;
		if (y >= ty + th)
			break;
		if (y < ty - lh)
			continue;
		nv_text(margin, y, 2, NV_TEXT, trunc_name(lines[i], maxw, 2));
	}
	if (!nlines)
		nv_text_center(H() / 2, 2, NV_FAINT, "Tệp trống");
}

static void draw_image(void)
{
	nv_fill(0, 0, W(), H(), 0x000000);
	if (img) {
		int ay = sbh + dp(BAR_TOP);
		int ah = H() - ay - dp(8);
		int dw = W(), dh = W() * ih / iw;
		if (dh > ah) {
			dh = ah;
			dw = ah * iw / ih;
		}
		int ox = (W() - dw) / 2;
		int oy = ay + (ah - dh) / 2;
		const struct nv_fb *fb = nv_fb();
		for (int y = 0; y < dh; y++) {
			int sy = y * ih / dh;
			const unsigned char *s = img + (size_t)sy * iw * 3;
			if (fb->rgb565) {
				uint16_t *row = (uint16_t *)(fb->mem +
					(size_t)(oy + y) * fb->stride) + ox;
				for (int x = 0; x < dw; x++) {
					const unsigned char *p = s + (size_t)(x * iw / dw) * 3;
					row[x] = (uint16_t)(((p[0] >> 3) << 11) |
							   ((p[1] >> 2) << 5) | (p[2] >> 3));
				}
			} else {
				uint32_t *row = (uint32_t *)(fb->mem +
					(size_t)(oy + y) * fb->stride) + ox;
				for (int x = 0; x < dw; x++) {
					const unsigned char *p = s + (size_t)(x * iw / dw) * 3;
					row[x] = ((uint32_t)p[0] << 16) |
						 ((uint32_t)p[1] << 8) | p[2];
				}
			}
		}
	}
	draw_status();
	app_bar(img_name, 1);
	char meta[64];
	snprintf(meta, sizeof(meta), "%d × %d", iw, ih);
	nv_text_right(W() - margin, vtext(sbh, dp(BAR_TOP), 2), 2, NV_DIM, meta);
}

static void draw_info(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	app_bar("Thông tin", 1);

	int cw = W() - 2 * margin;
	int cx = margin;
	int ch = dp(268);
	int cy = (H() - ch) / 2 - dp(20);
	panel_fill(cx, cw, cy, cy + ch, dp(RAD_CARD), dp(RAD_CARD), NV_PANEL);

	char sz[32], ts[48];
	human_size(info_size, sz, sizeof(sz));
	fmt_time(info_mtime, ts, sizeof(ts));

	int lx = cx + dp(16);
	int y = cy + dp(16);
	nv_text(lx, y, 3, NV_TEXT, trunc_name(info_name, cw - dp(32), 3));
	y += 16 * 3 + dp(12);
	struct { const char *k; const char *v; } rows[3];
	rows[0].k = "Kích thước"; rows[0].v = sz;
	rows[1].k = "Sửa đổi";    rows[1].v = ts;
	rows[2].k = "Đường dẫn";  rows[2].v = cwd;
	for (int i = 0; i < 3; i++) {
		nv_text(lx, y, 2, NV_FAINT, rows[i].k);
		y += 16 * 2 + dp(4);
		nv_text(lx, y, 2, NV_TEXT, trunc_name(rows[i].v, cw - dp(32), 2));
		y += 16 * 2 + dp(10);
	}

	int bw = dp(120), bh = dp(44);
	int bxx = cx + (cw - bw) / 2;
	int byy = cy + ch - bh - dp(16);
	nv_rrect(bxx, byy, bw, bh, bh / 2, NV_ACCENT);
	int tw = nv_textw(2, "Đóng");
	nv_text(bxx + (bw - tw) / 2, vtext(byy, bh, 2), 2, NV_ON_ACCENT, "Đóng");
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(48);
	int y = nav_y() - h - dp(12);
	int w = W() - 2 * margin;
	nv_rrect(margin, y, w, h, dp(RAD_CARD), NV_PANEL2);
	nv_text_center(vtext(y, h, 2), 2, NV_TEXT, toast_msg);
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
	switch (mode) {
	case M_TEXT: draw_text(); break;
	case M_IMAGE: draw_image(); break;
	case M_INFO: draw_info(); break;
	default: draw_list(); break;
	}
	draw_toast();
	nv_present();
	debug_frame();
}

/* ---------------- input ---------------- */

static int in_top_back(int x, int y)
{
	return y >= sbh && y < sbh + dp(BAR_TOP) && x >= margin &&
	       x < margin + dp(44);
}

static int more_hit(int x, int y)
{
	int bx = more_btn_x(), by = more_btn_y();
	return x >= bx && x < bx + dp(40) && y >= by && y < by + dp(40);
}

static int nav_hit(int x, int y)
{
	if (y < nav_y() || y >= nav_y() + nav_h())
		return -1;
	int i = x / (W() / 4);
	return i < 0 || i > 3 ? -1 : i;
}

static int seg_hit(int x, int y)
{
	int y0 = seg_y(), h = seg_h();
	if (y < y0 || y >= y0 + h)
		return -1;
	int w = W() - 2 * margin;
	if (x < margin || x >= margin + w)
		return -1;
	int i = (x - margin - dp(2)) / ((w - dp(4)) / 4);
	return i < 0 || i > 3 ? -1 : i;
}

static int sort_hit(int x, int y)
{
	int y0 = sect_y(), h = sect_h();
	if (tab != TAB_FILES || y < y0 || y >= y0 + h)
		return 0;
	int tw = nv_textw(2, sort_label());
	return x >= W() - margin - tw - dp(8);
}

static int row_hit(int x, int y)
{
	(void)x;
	if (y < list_top() || y >= list_bottom())
		return -1;
	int rel = y - list_top() + scroll_px;
	int i = rel / row_pitch();
	if (i < 0 || i >= list_count())
		return -1;
	return i;
}

enum { CRUMB_NONE, CRUMB_BACK, CRUMB_STAR };
static int crumb_hit(int x, int y)
{
	int y0 = body_top(), h = crumb_h();
	if (y < y0 || y >= y0 + h)
		return CRUMB_NONE;
	int btn = dp(32);
	if (x >= margin && x < margin + btn && strcmp(cwd, START_DIR))
		return CRUMB_BACK;
	int sx = W() - margin - btn;
	if (x >= sx && x < sx + btn)
		return CRUMB_STAR;
	return CRUMB_NONE;
}

static void activate_ent(int i)
{
	struct ent *e = &ents[vis[i]];
	if (e->isdir) {
		push_dir(e->name);
		return;
	}
	snprintf(img_name, sizeof(img_name), "%s", e->name);
	if (is_image(e->name)) {
		open_image(e->name);
		return;
	}
	if (is_text(e->name) && e->size <= 1024 * 1024) {
		open_text(e->name);
		return;
	}
	snprintf(info_name, sizeof(info_name), "%s", e->name);
	info_size = e->size;
	info_mtime = e->mtime;
	info_isdir = e->isdir;
	mode = M_INFO;
}

static void open_path(const char *p)
{
	struct stat st;
	if (stat(p, &st) != 0) {
		toast("Không mở được");
		return;
	}
	if (S_ISDIR(st.st_mode)) {
		snprintf(cwd, sizeof(cwd), "%s", p);
		load_dir();
		tab = TAB_FILES;
		recent_add(cwd);
		return;
	}
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", p);
	char *slash = strrchr(dir, '/');
	const char *nm = slash ? slash + 1 : p;
	if (slash == dir)
		dir[1] = 0;
	else if (slash)
		*slash = 0;
	snprintf(cwd, sizeof(cwd), "%s", dir);
	load_dir();
	for (int i = 0; i < nvis; i++) {
		if (!strcmp(ents[vis[i]].name, nm)) {
			activate_ent(i);
			return;
		}
	}
	toast("Không tìm thấy tệp");
}

static void settings_tap(int x, int y)
{
	(void)x;
	int y0 = set_top(), h = set_row_h();
	if (y < y0 || y >= y0 + 5 * h)
		return;
	int i = (y - y0) / h;
	if (i == 0) {
		show_hidden = !show_hidden;
		state_set_int(HID_FILE, show_hidden);
		load_dir();
	} else if (i == 1) {
		nv_theme_set_dark(!nv_theme_is_dark());
	} else if (i == 2) {
		unlink(REC_FILE);
		nrec = 0;
		toast("Đã xóa danh sách gần đây");
	} else if (i == 3) {
		unlink(FAV_FILE);
		nfav = 0;
		toast("Đã xóa danh sách yêu thích");
	} else {
		toast("NovaFiles 1.0 · QEAF ABI v6");
	}
}

static void tap(int x, int y)
{
	if (mode == M_INFO) {
		mode = M_LIST;
		return;
	}
	if (mode == M_TEXT || mode == M_IMAGE) {
		if (in_top_back(x, y))
			mode = M_LIST;
		return;
	}

	int cell = nav_hit(x, y);
	if (cell >= 0) {
		tab = cell;
		scroll_px = 0;
		return;
	}
	if (more_hit(x, y)) {
		show_hidden = !show_hidden;
		state_set_int(HID_FILE, show_hidden);
		load_dir();
		return;
	}
	if (tab == TAB_SETTINGS) {
		settings_tap(x, y);
		return;
	}
	if (tab == TAB_FILES) {
		int crumb = crumb_hit(x, y);
		if (crumb == CRUMB_BACK) {
			up_dir();
			return;
		}
		if (crumb == CRUMB_STAR) {
			favorite_toggle(cwd);
			return;
		}
		int s = seg_hit(x, y);
		if (s >= 0) {
			filter = s;
			refilter();
			scroll_px = 0;
			return;
		}
	}
	if (sort_hit(x, y)) {
		sort_mode = (sort_mode + 1) % 3;
		qsort(ents, nent, sizeof(ents[0]), ent_cmp);
		refilter();
		scroll_px = 0;
		toast("Sắp xếp theo %s", sort_mode == SORT_NAME ? "tên" :
					sort_mode == SORT_DATE ? "ngày" : "kích thước");
		return;
	}
	int i = row_hit(x, y);
	if (i < 0)
		return;
	if (tab == TAB_FILES)
		activate_ent(i);
	else if (tab == TAB_FAV)
		open_path(fav_paths[i]);
	else
		open_path(rec_paths[i]);
}

static void scroll_by(int dy)
{
	if (mode == M_LIST) {
		if (tab == TAB_SETTINGS)
			return;
		int lh = list_bottom() - list_top();
		scroll_px += dy;
		int maxs = list_count() * row_pitch() - lh;
		if (maxs < 0)
			maxs = 0;
		if (scroll_px < 0)
			scroll_px = 0;
		if (scroll_px > maxs)
			scroll_px = maxs;
	} else if (mode == M_TEXT) {
		int lh = H() - top_h() - dp(14);
		txt_scroll += dy;
		int maxs = nlines * dp(15) - lh;
		if (maxs < 0)
			maxs = 0;
		if (txt_scroll < 0)
			txt_scroll = 0;
		if (txt_scroll > maxs)
			txt_scroll = maxs;
	}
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
	case NV_GESTURE_SCROLL_UP:
		scroll_by(H() / 2);
		break;
	case NV_GESTURE_SCROLL_DOWN:
		scroll_by(-H() / 2);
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
	load_state();

	snprintf(cwd, sizeof(cwd), "%s", START_DIR);
	if (load_dir() != 0) {
		snprintf(cwd, sizeof(cwd), "/");
		if (load_dir() != 0)
			return 1;
	}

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
			nv_wait(30);
			debug_cmd();
			debug_frame();
			now = time(NULL);
			localtime_r(&now, &clock_tm);
			if (clock_tm.tm_min != last_min) {
				last_min = clock_tm.tm_min;
				draw();
			}
		}
	}
	free(txt);
	free(img);
	return 0;
}
