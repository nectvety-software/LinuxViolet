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
#include <signal.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <math.h>
#ifdef __linux__
#include <sys/statvfs.h>
#endif

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-home-indicator.h"
#include "nova-kb.h"
#include "nova-kb-voice.h"
#include "nova-clipboard.h"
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
#define ROW_H     56          /* file row: 40 dp tile + 2 x 8       */
#define SET_ROW   56          /* settings row                       */
#define TILE      40          /* leading type tile                  */
#define PAD_ROW   16          /* row horizontal padding             */
#define RAD_CARD  12

/* Declared here because the frame grid below asks which tab is showing:
 * only the Files tab carries the breadcrumb and the filter row, so the list
 * starts higher on the other tabs. */
enum { TAB_FILES, TAB_DL, TAB_FAV, TAB_RECENT, TAB_VAULT, TAB_SETTINGS };
static int tab = TAB_FILES;

static int list_count(void);
static void draw_settings(void);
static void sel_action_bar(void);
static void sel_batch_move_apply(const char *dest_dir);
/* Kho bảo mật (nova-vault): the pieces the chrome and the input handlers
 * call are defined further down. */
static void draw_list(void);
static int vault_list_visible(void);
static int vault_tick(void);
static void vault_gate_forget(void);
static void vault_pin_cancel(void);
static void draw_vault_state(void);
static void draw_vault_row(int i, int y);
static int vault_card_tap(int x, int y);
static void vault_activate(int i);
static void vault_encrypt_one(const char *path);
static void sel_batch_encrypt(void);
static void lock_glyph(int cx, int cy, int sz, uint32_t col);
static void open_image_path(const char *p, const char *name, int recent, int from_vault);

static int top_h(void) { return sbh + dp(BAR_TOP); }
static int row_h(void) { return dp(ROW_H); }
static int row_pitch(void) { return row_h(); }
static int nav_h(void) { return dp(BAR_NAV); }
static int nav_y(void) { return H() - dp(BAR_NAV) - nv_hi_default_safe_bottom(W(), H()); }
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
#define SORT_FILE "/opt/state/files_sort"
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
static int drag_last = -1;
enum { M_LIST, M_TEXT, M_IMAGE, M_INFO, M_INSTALL, M_CTX, M_INPUT, M_CONFIRM, M_MENU, M_PICK, M_EDIT };
static int mode = M_LIST;

/* Multi-select mode, entered from the 3-dot menu ("Chọn nhiều"). sel_flags[]
 * is indexed by the visible list row: vis[] on Files/Downloads, fav_paths[]
 * and rec_paths[] on the other list tabs. Rebuilt lists clear it. */
static unsigned char sel_flags[MAX_ENT];
static int sel_count;
static int sel_mode;

static void sel_clear(void)
{
	memset(sel_flags, 0, sizeof(sel_flags));
	sel_count = 0;
}

static void sel_exit(void)
{
	sel_mode = 0;
	sel_clear();
}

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
static char inst_name[256];
static char inst_path[640];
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

/* Per-file PIN lock: lines of "path<TAB>fnv1a-hex" in PIN_FILE. A correct
 * PIN also exempts the path for the rest of this app session. */
#define PIN_FILE "/opt/state/files_pins"
#define MAX_PINS 64
static char pin_paths[MAX_PINS][512];
static unsigned pin_hashes[MAX_PINS];
static int npins;
static char pin_exempt[16][512];
static int npin_exempt;

static unsigned pin_hash_of(const char *path, const char *pin)
{
	unsigned h = 2166136261u;
	const char *s;
	for (s = path; *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
	h ^= 0xFFu; h *= 16777619u;
	for (s = pin; *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
	return h;
}

static int pin_index(const char *path)
{
	for (int i = 0; i < npins; i++)
		if (!strcmp(pin_paths[i], path))
			return i;
	return -1;
}

static int pin_exempted(const char *path)
{
	for (int i = 0; i < npin_exempt; i++)
		if (!strcmp(pin_exempt[i], path))
			return 1;
	return 0;
}

static int has_pin_entry(const char *path) { return pin_index(path) >= 0; }
static int has_pin(const char *path)
{
	return has_pin_entry(path) && !pin_exempted(path);
}

static void pin_save_all(void)
{
	FILE *f = fopen(PIN_FILE, "w");
	if (!f)
		return;
	for (int i = 0; i < npins; i++)
		fprintf(f, "%s\t%08x\n", pin_paths[i], pin_hashes[i]);
	fclose(f);
}

static void pin_load(void)
{
	char lines[64][512];
	int n = state_read_lines(PIN_FILE, lines, 64);
	npins = 0;
	for (int i = 0; i < n && npins < MAX_PINS; i++) {
		char *tab = strchr(lines[i], '\t');
		if (!tab)
			continue;
		*tab = 0;
		snprintf(pin_paths[npins], 512, "%s", lines[i]);
		pin_hashes[npins] = (unsigned)strtoul(tab + 1, NULL, 16);
		npins++;
	}
}

/* Drop the per-file PIN of a path that no longer lives in the file tree
 * (it moved into the vault). */
static void pin_forget(const char *path)
{
	int idx = pin_index(path);
	if (idx < 0)
		return;
	for (int j = idx; j < npins - 1; j++) {
		memcpy(pin_paths[j], pin_paths[j + 1], 512);
		pin_hashes[j] = pin_hashes[j + 1];
	}
	npins--;
	pin_save_all();
}

/* ---------------- vault model (Kho bảo mật) ----------------
 *
 * The encrypted vault is nova-vault (tools/vault/vault.c); this app only
 * drives its CLI. Every call execs the binary named by NOVA_VAULT_BIN
 * (default /usr/bin/nova-vault) with a plain argv, so file names need no
 * shell quoting, and the passcode reaches `unlock` through a pipe: never
 * argv, never a file. The helpers that spawn it live further down.
 *
 * Nothing spawns from draw(): `status` is cached for VAULT_STATUS_MS and
 * refreshed by vault_tick() from the idle loop plus on tab switches;
 * thumbnails are extracted one per idle pass. nova-fingerprint is an
 * optional gate: when its binary is missing (host preview) it is skipped. */

#define VAULT_BIN_DEFAULT "/usr/bin/nova-vault"
#define VAULT_FP_DEFAULT  "/usr/bin/nova-fingerprint"
#define VAULT_RUN_DEFAULT "/run/nova-vault"
#define VAULT_MAX         1024	/* entries kept in memory */
#define VAULT_OUT_MAX     (2u << 20)
#define VAULT_STATUS_MS   2000
#define VAULT_FP_MS       10000
#define VAULT_ARG_BYTES   (128u * 1024)	/* argv budget per `add` */
#define VAULT_CANCELLED   (-2)	/* busy overlay dismissed by a tap */

enum { VS_UNAVAILABLE, VS_INIT, VS_LOCKED, VS_UNLOCKED };

struct vent {
	char id[33];
	char name[256];
	char mime[40];
	long long size;
	time_t mtime;
	int hasthumb;
	int thumb_state;	/* 0 = not extracted yet, 1 = extracted, -1 = none */
};

static struct vent vents[VAULT_MAX];
static int nvent;
static int vault_state;		/* VS_* */
static int vault_n;		/* item count as reported by `status` */
static int64_t vault_status_at = -1000000;
static int vault_list_state = -1;	/* VS_* that vents[] reflects, -1 none */
static int vault_fp;		/* 0 unknown, 1 ready with templates, -1 none */
static int64_t vault_fp_at = -1000000;
static int vault_pass;		/* this foreground session cleared the gate */
static void (*vault_cont)(void);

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
	pin_load();
	nfav = state_read_lines(FAV_FILE, fav_paths, MAX_PATHS);
	nrec = state_read_lines(REC_FILE, rec_paths, REC_MAX);
	show_hidden = state_int(HID_FILE, 0);
	sort_mode = state_int(SORT_FILE, SORT_NAME);
	if (sort_mode < SORT_NAME || sort_mode > SORT_SIZE)
		sort_mode = SORT_NAME;
}

/* Shared downloads folder used by the browser and other apps. */
static void download_dir(char *out, size_t n)
{
	snprintf(out, n, "/opt/state/Downloads");
}

/* Keep the downloads folder one tap away in Favourites. */
static void seed_download_fav(void){
	static const char *dirs[] = {
		"/opt/state/Downloads",
	};
	int changed = 0;
	int ndirs = (int)(sizeof(dirs) / sizeof(dirs[0]));
	for (int i = 0; i < ndirs; i++) {
		if (access(dirs[i], F_OK) != 0)
			continue;
		if (path_index(fav_paths, nfav, dirs[i]) >= 0)
			continue;
		if (nfav >= MAX_PATHS)
			break;
		memmove(fav_paths[1], fav_paths[0], (size_t)nfav * 512);
		snprintf(fav_paths[0], 512, "%s", dirs[i]);
		nfav++;
		changed = 1;
	}
	if (changed)
		state_write_lines(FAV_FILE, fav_paths, nfav);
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

static void path_parent(const char *path, char *out, size_t n)
{
	char tmp[768];
	snprintf(tmp, sizeof(tmp), "%s", path);
	size_t l = strlen(tmp);
	while (l > 1 && tmp[l - 1] == '/')
		tmp[--l] = 0;
	char *sl = strrchr(tmp, '/');
	if (!sl)
		snprintf(out, n, ".");
	else if (sl == tmp)
		snprintf(out, n, "/");
	else {
		*sl = 0;
		snprintf(out, n, "%s", tmp);
	}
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

static int is_audio(const char *name)
{
	return ends_ci(name, ".mp3") || ends_ci(name, ".wav") ||
	       ends_ci(name, ".ogg") || ends_ci(name, ".flac") ||
	       ends_ci(name, ".m4a") || ends_ci(name, ".aac") ||
	       ends_ci(name, ".opus");
}

static int is_video(const char *name)
{
	return ends_ci(name, ".mp4") || ends_ci(name, ".mkv") ||
	       ends_ci(name, ".webm") || ends_ci(name, ".mov") ||
	       ends_ci(name, ".avi");
}

static int is_archive(const char *name)
{
	return ends_ci(name, ".zip") || ends_ci(name, ".tar.gz") ||
	       ends_ci(name, ".tgz") || ends_ci(name, ".tar.bz2") ||
	       ends_ci(name, ".tar.xz") || ends_ci(name, ".tar");
}

static int is_qeapp(const char *name)
{
	return ends_ci(name, ".vqg");
}

static int ent_kind(const char *name, int isdir)
{
	if (isdir)
		return 0;
	if (is_image(name) || is_qeapp(name))
		return 1;
	if (is_text(name))
		return 2;
	if (is_video(name))
		return 3;
	if (is_audio(name))
		return 4;
	return 5;
}

static void refilter(void)
{
	sel_clear();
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

static void thumb_q_clear(void);

static int load_dir(void)
{
	thumb_q_clear();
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

/* Read-only reader for a text file by full path. */
static void open_text_path(const char *p, const char *name)
{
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

/* img_path is the file behind the viewer, so the long-press copy works for
 * images opened from outside cwd (vault items) as well. img_vault marks a
 * decrypted RAM copy from the vault: its path must not be copied around. */
static char img_path[768];
static int img_vault;

static void open_image_path(const char *p, const char *name, int recent,
			    int from_vault)
{
	if (recent)
		recent_add(p);
	stbi_uc *px = stbi_load(p, &iw, &ih, NULL, 3);
	if (!px) {
		toast("Không giải mã được ảnh");
		return;
	}
	free(img);
	img = px;
	snprintf(img_name, sizeof(img_name), "%s", name);
	snprintf(img_path, sizeof(img_path), "%s", p);
	img_vault = from_vault;
	mode = M_IMAGE;
}

static void open_image(const char *name)
{
	char p[768];
	path_join(p, sizeof(p), cwd, name);
	open_image_path(p, name, 1, 0);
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

static void check_glyph(int cx, int cy, int sz, uint32_t col)
{
	int t = sz / 7 > 1 ? sz / 7 : 2;
	line(cx - sz / 3, cy + sz / 12, cx - sz / 10, cy + sz / 3, t, col);
	line(cx - sz / 10, cy + sz / 3, cx + sz / 3, cy - sz / 3, t, col);
}

static void select_glyph(int cx, int cy, int sz, uint32_t col)
{
	int r = sz / 2, t = sz / 9 > 1 ? sz / 9 : 2;
	nv_rrect_outline(cx - r, cy - r, sz, sz, r, t, col);
	check_glyph(cx, cy, sz * 2 / 3, col);
}

static void sel_checkbox(int cx, int cy, int sz, int on)
{
	if (on) {
		circle(cx, cy, sz / 2, NV_ACCENT);
		check_glyph(cx, cy, sz * 2 / 3, NV_ON_ACCENT);
	} else {
		select_glyph(cx, cy, sz, NV_FAINT);
	}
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

static void dl_glyph(int cx, int cy, int sz, uint32_t col)
{
	int t = sz / 9 > 1 ? sz / 9 : 2;
	int r = sz / 3;
	line(cx, cy - r, cx, cy + r / 3, t, col);
	line(cx, cy + r / 3, cx - r / 2, cy - r / 6, t, col);
	line(cx, cy + r / 3, cx + r / 2, cy - r / 6, t, col);
	nv_fill(cx - r, cy + r * 2 / 3, 2 * r, t, col);
}

/* Leading tile: a 12 % wash of the type hue with the glyph in the hue
 * itself. The wash is mixed into the current panel, so the tile stays a
 * tint of whatever surface the row sits on rather than a fixed swatch. */
static void type_tile(int kind, int x, int y, int sz)
{
	uint32_t tone = kind == 0 ? TONE_DIR : kind == 1 ? TONE_IMG :
			kind == 2 ? TONE_TXT : kind == 3 ? 0x74C0FC :
			kind == 4 ? 0xE599F7 : NV_FAINT;
	nv_rrect(x, y, sz, sz, dp(4), mix(NV_PANEL, tone, 42));
	int g = sz * 2 / 3;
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
	} else if (kind == 3) {
		/* video: frame outline with a play triangle */
		nv_rrect_outline(gx, gy + g / 8, g, g * 3 / 4, g / 8, t, tone);
		line(gx + g / 3, gy + g / 3, gx + g / 3, gy + g * 2 / 3, t * 2, tone);
		line(gx + g / 3, gy + g / 3, gx + g * 2 / 3, gy + g / 2, t * 2, tone);
		line(gx + g / 3, gy + g * 2 / 3, gx + g * 2 / 3, gy + g / 2, t * 2, tone);
	} else if (kind == 4) {
		/* audio: eighth note */
		int nx1 = gx + g / 5, nx2 = gx + g * 4 / 5;
		line(nx1, gy + g / 5, nx1, gy + g * 3 / 4, t * 2, tone);
		line(nx2, gy + g / 8, nx2, gy + g * 5 / 8, t * 2, tone);
		line(nx1, gy + g / 5, nx2, gy + g / 8, t * 3, tone);
		circle(nx1, gy + g * 4 / 5, g / 6 > 0 ? g / 6 : 1, tone);
		circle(nx2, gy + g * 11 / 16, g / 6 > 0 ? g / 6 : 1, tone);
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
	int bs = dp(40), by = more_btn_y();
	if (sel_mode) {
		nv_fill(0, 0, W(), top_h(), NV_BG);
		nv_fill(0, top_h() - dp(1), W(), dp(1), NV_DIVIDER);
		nv_text(margin, vtext(sbh, dp(BAR_TOP), 3), 3, NV_ACCENT, "Huỷ");
		char tt[64];
		snprintf(tt, sizeof(tt), "Đã chọn %d", sel_count);
		nv_text(margin + dp(58), vtext(sbh, dp(BAR_TOP), 4), 4,
			NV_TEXT, tt);
		int rx = more_btn_x();
		int all = list_count() > 0 && sel_count == list_count();
		if (all) {
			nv_rrect(rx, by, bs, bs, dp(10), NV_ACCENT_SOFT);
			check_glyph(rx + bs / 2, by + bs / 2, dp(18), NV_ACCENT);
		} else {
			select_glyph(rx + bs / 2, by + bs / 2, dp(20), NV_DIM);
		}
		return;
	}
	const char *title = tab == TAB_FILES ? "Tệp của tôi" :
			    tab == TAB_FAV ? "Yêu thích" :
			    tab == TAB_RECENT ? "Gần đây" :
			    tab == TAB_VAULT ? "Kho bảo mật" : "Cài đặt";
	app_bar(title, 0);
	int bx = more_btn_x();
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
	nv_text(lx, vtext(y, h, 3), 3, NV_DIM, trunc_name(cwd, maxw, 3));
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
		int tw = nv_textw(3, FILTER_LABEL[i]);
		nv_text(sx + (sw - tw) / 2, vtext(y, h, 3), 3,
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
	if (sel_mode)
		snprintf(buf, sizeof(buf), "Đã chọn %d / %d", sel_count, n);
	else if (tab == TAB_FILES)
		snprintf(buf, sizeof(buf), "%d mục", n);
	else if (tab == TAB_FAV)
		snprintf(buf, sizeof(buf), "%d mục yêu thích", n);
	else if (tab == TAB_VAULT)
		snprintf(buf, sizeof(buf), "%d mục", vault_list_visible() ? n : vault_n);
	else
		snprintf(buf, sizeof(buf), "%d mục gần đây", n);
	nv_text(margin, vtext(y, h, 3), 3, NV_FAINT, buf);
	if (tab == TAB_FILES && !sel_mode)
		nv_text_right(W() - margin, vtext(y, h, 3), 3, NV_ACCENT, sort_label());
}

static void bottom_nav(void)
{
	int y = nav_y(), h = nav_h();
	static const char *labels[6] = {
		"Thư mục", "Tải xuống", "Yêu thích", "Gần đây", "Kho", "Cài đặt"
	};
	nv_fill(0, y, W(), h, NV_PANEL);
	nv_fill(0, y, W(), dp(1), NV_DIVIDER);
	int cw = W() / 6;
	for (int i = 0; i < 6; i++) {
		int cx = i * cw + cw / 2;
		int active = i == tab;
		if (active) {
			int pw = dp(52), ph = dp(28);
			nv_rrect(cx - pw / 2, y + dp(6), pw, ph, ph / 2, NV_ACCENT_SOFT);
		}
		uint32_t col = active ? NV_ACCENT : NV_DIM;
		int isz = dp(18);
		int iy = y + dp(6) + (dp(28) - isz) / 2;
		if (i == 0)
			folder_glyph(cx - isz / 2, iy, isz, col, col);
		else if (i == 1)
			dl_glyph(cx, iy + isz / 2, isz, col);
		else if (i == 2)
			star_glyph(cx, iy + isz / 2, isz, col);
		else if (i == 3)
			clock_glyph(cx, iy + isz / 2, isz, col);
		else if (i == 4)
			lock_glyph(cx, iy + isz / 2, isz, col);
		else
			gear_glyph(cx, iy + isz / 2, isz, col);
		/* Six cells are narrow: fall to the smaller scale only where the
		 * label would touch its neighbours (large font settings). */
		int ls = nv_textw(3, labels[i]) > cw - dp(4) ? 2 : 3;
		int tw = nv_textw(ls, labels[i]);
		nv_text(cx - tw / 2, vtext(y + dp(36), 16 * 3, ls), ls, col, labels[i]);
	}
}

/* ---------------- list ---------------- */

static int list_count(void)
{
	return tab == TAB_FAV ? nfav :
	       tab == TAB_RECENT ? nrec :
	       tab == TAB_VAULT ? (vault_list_visible() ? nvent : 0) : nvis;
}

/* Full path of a visible list row, across all list tabs. */
static int row_full_path(int i, char *buf, size_t n)
{
	if (i < 0 || i >= list_count())
		return 0;
	if (tab == TAB_FILES || tab == TAB_DL)
		path_join(buf, n, cwd, ents[vis[i]].name);
	else if (tab == TAB_FAV)
		snprintf(buf, n, "%s", fav_paths[i]);
	else if (tab == TAB_RECENT)
		snprintf(buf, n, "%s", rec_paths[i]);
	else
		buf[0] = 0;
	return buf[0] != 0;
}

static void sel_enter(void)
{
	/* The vault tab has no multi-select: its rows act one at a time. */
	if (tab == TAB_SETTINGS || tab == TAB_VAULT || list_count() == 0) {
		toast("Không có mục để chọn");
		return;
	}
	sel_clear();
	sel_mode = 1;
}

static void sel_toggle(int i)
{
	if (i < 0 || i >= list_count())
		return;
	if (sel_flags[i]) {
		sel_flags[i] = 0;
		sel_count--;
	} else {
		sel_flags[i] = 1;
		sel_count++;
	}
	if (sel_count == 0)
		sel_exit();
}

static void sel_select_all(void)
{
	int n = list_count();
	if (sel_count == n) {
		sel_exit();
		return;
	}
	sel_clear();
	for (int i = 0; i < n; i++)
		sel_flags[i] = 1;
	sel_count = n;
}

static int sel_selected_rows(int *out, int cap)
{
	int n = 0, total = list_count();
	for (int i = 0; i < total && n < cap; i++)
		if (sel_flags[i])
			out[n++] = i;
	return n;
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


/* ---------------- thumbnails (images + .vqg icons) --------------------- */

/* Small LRU cache of decoded RGBA thumbnails. Images decode through
 * stb_image; .vqg packages are ZIPs whose manifest.json names an
 * icon entry (usually raw RGBA, sometimes PNG) extracted with unzip -p. */
struct thumb {
	char key[640];
	long long size;
	time_t mtime;
	unsigned char *rgba;	/* NULL = not decoded, (void*)-1 = failed */
	int w, h;
	unsigned seq;
};

#define THUMB_SLOTS 16
#define THUMB_QMAX 64
struct thumb_qent { char path[640]; int kind; };
static struct thumb thumbs[THUMB_SLOTS];
static unsigned thumb_clock;
static struct thumb_qent thumb_q[THUMB_QMAX];
static int thumb_q_head, thumb_q_tail, thumb_q_n;

static void thumb_q_clear(void)
{
	thumb_q_head = thumb_q_tail = thumb_q_n = 0;
}
static int thumb_q_has(const char *path)
{
	for (int i = 0; i < thumb_q_n; i++)
		if (!strcmp(thumb_q[(thumb_q_head + i) % THUMB_QMAX].path, path))
			return 1;
	return 0;
}
static void thumb_enqueue(const char *path, int kind)
{
	if (thumb_q_n >= THUMB_QMAX || thumb_q_has(path))
		return;
	struct thumb_qent *e = &thumb_q[thumb_q_tail];
	snprintf(e->path, sizeof(e->path), "%s", path);
	e->kind = kind;
	thumb_q_tail = (thumb_q_tail + 1) % THUMB_QMAX;
	thumb_q_n++;
}
static int thumb_pop(char *path, size_t cap, int *kind)
{
	if (thumb_q_n <= 0)
		return 0;
	struct thumb_qent *e = &thumb_q[thumb_q_head];
	snprintf(path, cap, "%s", e->path);
	*kind = e->kind;
	thumb_q_head = (thumb_q_head + 1) % THUMB_QMAX;
	thumb_q_n--;
	return 1;
}

static struct thumb *thumb_slot(const char *key, long long size, time_t mtime)
{
	struct thumb *lru = &thumbs[0];
	for (int i = 0; i < THUMB_SLOTS; i++) {
		struct thumb *t = &thumbs[i];
		if (!strcmp(t->key, key) && t->size == size && t->mtime == mtime) {
			t->seq = ++thumb_clock;
			return t;
		}
		if (t->seq < lru->seq)
			lru = t;
	}
	free(lru->rgba == (unsigned char *)-1 ? NULL : lru->rgba);
	lru->rgba = NULL;
	lru->w = lru->h = 0;
	snprintf(lru->key, sizeof(lru->key), "%s", key);
	lru->size = size;
	lru->mtime = mtime;
	lru->seq = ++thumb_clock;
	return lru;
}

static unsigned char *run_unzip_p(const char *arch, const char *entry,
				  size_t *outlen)
{
	int fds[2];
	if (pipe(fds) != 0)
		return NULL;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(fds[1], 1);
		close(fds[0]);
		close(fds[1]);
		execlp("unzip", "unzip", "-p", arch, entry, (char *)NULL);
		_exit(127);
	}
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return NULL;
	}
	close(fds[1]);
	size_t cap = 1 << 16, len = 0;
	unsigned char *buf = malloc(cap);
	if (!buf) {
		close(fds[0]);
		int st;
		waitpid(pid, &st, 0);
		return NULL;
	}
	for (;;) {
		if (len == cap) {
			if (cap >= (4u << 20))
				break;
			cap *= 2;
			unsigned char *nb = realloc(buf, cap);
			if (!nb)
				break;
			buf = nb;
		}
		ssize_t r = read(fds[0], buf + len, cap - len);
		if (r <= 0)
			break;
		len += (size_t)r;
	}
	close(fds[0]);
	int st;
	waitpid(pid, &st, 0);
	if (len == 0) {
		free(buf);
		return NULL;
	}
	*outlen = len;
	return buf;
}

/* Find a JSON string field by key without depending on a JSON library. */
static int json_str_field(const char *txt, size_t len, const char *key,
			  char *out, size_t cap)
{
	char pat[64];
	int pl = snprintf(pat, sizeof(pat), "\"%s\"", key);
	if (pl <= 0 || pl >= (int)sizeof(pat) || !cap)
		return -1;
	out[0] = 0;
	const char *end = txt + len;
	const char *p = txt;
	while (p < end) {
		const char *hit = NULL;
		for (const char *q = p; q + pl <= end; q++)
			if (!memcmp(q, pat, (size_t)pl)) {
				hit = q;
				break;
			}
		if (!hit)
			break;
		const char *q = hit + pl;
		while (q < end && (*q == ' ' || *q == '\t' ||
				   *q == '\r' || *q == '\n'))
			q++;
		if (q < end && *q == ':') {
			q++;
			while (q < end && (*q == ' ' || *q == '\t' ||
					   *q == '\r' || *q == '\n'))
				q++;
			if (q < end && *q == '"') {
				q++;
				size_t n = 0;
				while (q < end && *q != '"') {
					char c = *q++;
					if (c == '\\' && q < end)
						c = *q++;
					if (n + 1 >= cap)
						return -1;
					out[n++] = c;
				}
				if (q >= end)
					return -1;
				out[n] = 0;
				return 0;
			}
		}
		p = hit + pl;
	}
	return -1;
}

static int icon_path_ok(const char *p)
{
	if (!p || !*p || p[0] == '/' || strlen(p) > 220)
		return 0;
	if (strstr(p, "..") || strchr(p, '\\'))
		return 0;
	return 1;
}

/* Decode a .vqg icon entry. Per docs/qeaf.md and qeaf-verify, raw
 * assets/icon.rgba is 64x64 BGRA; PNG icons are also accepted by the
 * existing thumbnail path. Output is always RGBA so drawing can blend alpha. */
static unsigned char *decode_package_icon(const char *entry,
					  unsigned char *raw, size_t len,
					  int *ow, int *oh)
{
	if (!raw || !len || !ow || !oh)
		return NULL;
	if (ends_ci(entry, ".rgba") && len % 4 == 0) {
		size_t np = len / 4;
		int side = (int)sqrt((double)np);
		if (side >= 8 && side <= 1024 &&
		    (size_t)side * (size_t)side == np) {
			unsigned char *out = malloc(len);
			if (!out)
				return NULL;
			for (size_t k = 0; k < np; k++) {
				/* raw is B,G,R,A -> output R,G,B,A */
				out[4 * k + 0] = raw[4 * k + 2];
				out[4 * k + 1] = raw[4 * k + 1];
				out[4 * k + 2] = raw[4 * k + 0];
				out[4 * k + 3] = raw[4 * k + 3];
			}
			*ow = *oh = side;
			return out;
		}
	}
	int iw = 0, ih = 0;
	unsigned char *px = stbi_load_from_memory(raw, (int)len, &iw, &ih,
						  NULL, 4);
	if (px && iw > 0 && ih > 0 && iw <= 1024 && ih <= 1024) {
		*ow = iw;
		*oh = ih;
		return px;
	}
	if (px)
		stbi_image_free(px);
	return NULL;
}

/* Read manifest.json "icon" (default assets/icon.rgba) and return RGBA pixels. */
static unsigned char *load_package_icon_rgba(const char *pkg, int depth,
					     int *ow, int *oh)
{
	if (!pkg || depth > 1 || !ow || !oh)
		return NULL;
	size_t mlen = 0;
	unsigned char *man = run_unzip_p(pkg, "manifest.json", &mlen);
	if (man) {
		char entry[256] = "assets/icon.rgba";
		char val[256];
		char *txt = malloc(mlen + 1);
		if (txt) {
			memcpy(txt, man, mlen);
			txt[mlen] = 0;
			if (json_str_field(txt, mlen, "icon", val,
					   sizeof(val)) == 0 &&
			    icon_path_ok(val))
				snprintf(entry, sizeof(entry), "%s", val);
			free(txt);
		}
		free(man);
		size_t ilen = 0;
		unsigned char *raw = run_unzip_p(pkg, entry, &ilen);
		if (!raw)
			return NULL;
		unsigned char *px = decode_package_icon(entry, raw, ilen, ow, oh);
		free(raw);
		return px;
	}
	return NULL;
}

static unsigned char *thumb_scale(unsigned char *src, int sw, int sh, int *ow,
				  int *oh)
{
	int maxside = 256;
	int s = sw > sh ? sw : sh;
	if (s <= maxside) {
		*ow = sw;
		*oh = sh;
		return src;
	}
	int nw = sw * maxside / s, nh = sh * maxside / s;
	unsigned char *out = malloc((size_t)nw * nh * 4);
	if (!out) {
		free(src);
		return NULL;
	}
	for (int y = 0; y < nh; y++) {
		const unsigned char *srow = src + (size_t)(y * sh / nh) * sw * 4;
		unsigned char *drow = out + (size_t)y * nw * 4;
		for (int x = 0; x < nw; x++)
			memcpy(drow + x * 4, srow + (size_t)(x * sw / nw) * 4, 4);
	}
	free(src);
	*ow = nw;
	*oh = nh;
	return out;
}

static int thumb_decode_now(const char *path, int kind)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return 0;
	int qeapp = is_qeapp(path);
	/* Large .vqg packages must still show their icon; only direct
	 * image thumbnails keep the 32 MiB decode guard (streams via unzip). */
	if (!qeapp && (kind != 1 || st.st_size > 32 * 1024 * 1024))
		return 0;
	struct thumb *t = thumb_slot(path, (long long)st.st_size, st.st_mtime);
	if (t->w < 0)
		return 0;
	if (t->rgba && t->rgba != (unsigned char *)-1)
		return 1;
	if (qeapp) {
		int iw = 0, ih = 0;
		unsigned char *px = load_package_icon_rgba(path, 0, &iw, &ih);
		if (!px) {
			t->w = t->h = -1;
			return 0;
		}
		t->rgba = thumb_scale(px, iw, ih, &t->w, &t->h);
		if (t->rgba)
			return 1;
		t->w = t->h = -1;
		return 0;
	}
	int iw = 0, ih = 0;
	unsigned char *px = stbi_load(path, &iw, &ih, NULL, 4);
	if (!px) {
		t->w = t->h = -1;
		return 0;
	}
	t->rgba = thumb_scale(px, iw, ih, &t->w, &t->h);
	if (!t->rgba) {
		t->w = t->h = -1;
		return 0;
	}
	return 1;
}

/* Cache-only lookup: a miss is queued and a placeholder tile is drawn on
 * this frame, so opening a folder never blocks on image/package decoding. */
static struct thumb *thumb_for(const char *path, int kind)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return NULL;
	int qeapp = is_qeapp(path);
	if (!qeapp && (kind != 1 || st.st_size > 32 * 1024 * 1024))
		return NULL;
	struct thumb *t = thumb_slot(path, (long long)st.st_size, st.st_mtime);
	if (t->w < 0)
		return NULL;
	if (t->rgba && t->rgba != (unsigned char *)-1)
		return t;
	thumb_enqueue(path, kind);
	return NULL;
}

static int thumb_load_one(void)
{
	char path[640];
	int kind = 0;
	if (!thumb_pop(path, sizeof(path), &kind))
		return 0;
	(void)thumb_decode_now(path, kind);
	return 1;
}

/* Draw RGBA pixels cover-fitted into a square slot, alpha-blending over
 * whatever is already on the framebuffer. Handles 32-bit and RGB565 scanout. */
static void draw_rgba_fit(const unsigned char *rgba, int iw, int ih,
			  int x, int y, int sz)
{
	const struct nv_fb *fb = nv_fb();
	if (!rgba || !fb || !fb->mem || iw <= 0 || ih <= 0 || sz <= 0)
		return;
	int side = iw < ih ? iw : ih;
	int ox = (iw - side) / 2, oy = (ih - side) / 2;
	for (int dy = 0; dy < sz; dy++) {
		int yy = y + dy;
		if (yy < 0 || yy >= fb->h)
			continue;
		const unsigned char *srow = rgba +
			(size_t)(oy + dy * side / sz) * (size_t)iw * 4;
		for (int dx = 0; dx < sz; dx++) {
			int xx = x + dx;
			if (xx < 0 || xx >= fb->w)
				continue;
			const unsigned char *p = srow +
				(size_t)(ox + dx * side / sz) * 4;
			int a = p[3];
			if (a <= 0)
				continue;
			int r = p[0], g = p[1], b = p[2];
			if (fb->rgb565) {
				uint16_t *dp = (uint16_t *)(fb->mem +
					(size_t)yy * (size_t)fb->stride) + xx;
				int dr = ((*dp >> 11) & 0x1f) << 3;
				int dg = ((*dp >> 5) & 0x3f) << 2;
				int db = (*dp & 0x1f) << 3;
				if (a < 255) {
					dr += (r - dr) * a / 255;
					dg += (g - dg) * a / 255;
					db += (b - db) * a / 255;
				} else {
					dr = r; dg = g; db = b;
				}
				*dp = (uint16_t)(((dr >> 3) << 11) |
						 ((dg >> 2) << 5) | (db >> 3));
			} else {
				uint32_t *dp = (uint32_t *)(fb->mem +
					(size_t)yy * (size_t)fb->stride) + xx;
				uint32_t bg = *dp;
				int dr = (int)((bg >> 16) & 255);
				int dg = (int)((bg >> 8) & 255);
				int db = (int)(bg & 255);
				if (a < 255) {
					dr += (r - dr) * a / 255;
					dg += (g - dg) * a / 255;
					db += (b - db) * a / 255;
				} else {
					dr = r; dg = g; db = b;
				}
				*dp = ((uint32_t)dr << 16) |
				      ((uint32_t)dg << 8) | (uint32_t)db;
			}
		}
	}
}

/* Cover-fit a cached thumbnail into its square tile slot. */
static void draw_thumb_cover(struct thumb *t, int x, int y, int sz)
{
	if (!t || !t->rgba || t->w <= 0 || t->h <= 0)
		return;
	draw_rgba_fit(t->rgba, t->w, t->h, x, y, sz);
}

static void lock_glyph(int cx, int cy, int sz, uint32_t col)
{
	nv_rrect_outline(cx - sz / 3, cy - sz / 2, sz * 2 / 3, sz * 2 / 3,
			 sz / 3, sz / 6 > 0 ? sz / 6 : 1, col);
	nv_rrect(cx - sz / 2, cy - sz / 6, sz, sz * 5 / 6, sz / 6, col);
	circle(cx, cy + sz / 3, sz / 8 > 0 ? sz / 8 : 1, NV_PANEL);
}

static void draw_file_row(int i, int y)
{
	struct ent *e = &ents[vis[i]];
	int x = margin, w = W() - 2 * margin, h = row_h();
	int ts = dp(TILE);
	int sel_pad = sel_mode ? dp(22) + dp(8) : 0;
	int tx = x + dp(PAD_ROW) + sel_pad;
	int ty = y + (h - ts) / 2;
	int kind = ent_kind(e->name, e->isdir);
	char full[768];
	path_join(full, sizeof(full), cwd, e->name);
	struct thumb *th = thumb_for(full, kind);
	if (th)
		draw_thumb_cover(th, tx, ty, ts);
	else
		type_tile(kind, tx, ty, ts);
	if (has_pin(full))
		lock_glyph(tx + ts - dp(9), ty + ts - dp(9), dp(18), NV_ACCENT);
	int lx = tx + ts + dp(PAD_ROW);
	int rw = x + w - dp(PAD_ROW) - (e->isdir && !sel_mode ? dp(18) : 0) - lx;
	int ny = y + (h - (16 * 4 + dp(4) + 16 * 3)) / 2;
	nv_text(lx, ny, 4, NV_TEXT, trunc_name(e->name, rw, 4));
	char meta[96];
	row_meta(e, meta, sizeof(meta));
	nv_text(lx, ny + 16 * 4 + dp(4), 3, NV_DIM, meta);
	if (!sel_mode && e->isdir)
		chevron(x + w - dp(PAD_ROW) - dp(7), y + h / 2 - dp(6),
			dp(7), dp(12), dp(2), 1, NV_FAINT);
	if (sel_mode)
		sel_checkbox(x + dp(PAD_ROW) + dp(11), y + h / 2, dp(22),
			     i < MAX_ENT && sel_flags[i]);
}

static void draw_path_row(int i, int y, const char *path)
{
	int x = margin, w = W() - 2 * margin, h = row_h();
	struct stat st;
	int isdir = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
	int ts = dp(TILE);
	int sel_pad = sel_mode ? dp(22) + dp(8) : 0;
	int tx = x + dp(PAD_ROW) + sel_pad;
	int ty = y + (h - ts) / 2;
	int kind = ent_kind(path, isdir);
	struct thumb *th = thumb_for(path, kind);
	if (th)
		draw_thumb_cover(th, tx, ty, ts);
	else
		type_tile(kind, tx, ty, ts);
	if (has_pin(path))
		lock_glyph(tx + ts - dp(9), ty + ts - dp(9), dp(18), NV_ACCENT);
	int lx = tx + ts + dp(PAD_ROW);
	int rw = x + w - dp(PAD_ROW) - (sel_mode ? 0 : dp(18)) - lx;
	int ny = y + (h - (16 * 4 + dp(4) + 16 * 3)) / 2;
	nv_text(lx, ny, 4, NV_TEXT, trunc_name(base_name(path), rw, 4));
	nv_text(lx, ny + 16 * 4 + dp(4), 3, NV_DIM, trunc_name(path, rw, 3));
	if (!sel_mode)
		chevron(x + w - dp(PAD_ROW) - dp(7), y + h / 2 - dp(6),
			dp(7), dp(12), dp(2), 1, NV_FAINT);
	if (sel_mode)
		sel_checkbox(x + dp(PAD_ROW) + dp(11), y + h / 2, dp(22),
			     i < MAX_ENT && sel_flags[i]);
}

static void empty_state(const char *msg, const char *hint)
{
	int top = list_top(), bot = list_bottom();
	int cy = top + (bot - top) / 2;
	nv_text_center(cy - 16 * 3 - dp(6), 3, NV_DIM, msg);
	if (hint)
		nv_text_center(cy + dp(12), 2, NV_FAINT, hint);
}

static void draw_rows(void)
{
	if (tab == TAB_SETTINGS) {
		draw_settings();
		return;
	}
	/* The vault shows its state cards until it is unlocked and listed. */
	if (tab == TAB_VAULT && !vault_list_visible()) {
		draw_vault_state();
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
		else if (tab == TAB_VAULT)
			empty_state("Kho trống", "Dùng menu giữ tay trên một tệp và chọn Mã hoá");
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
		if (sel_mode && i < MAX_ENT && sel_flags[i])
			nv_rrect(margin, y + dp(1), W() - 2 * margin,
				 row_h() - dp(2), dp(8), NV_ACCENT_SOFT);
		if (tab == TAB_FILES || tab == TAB_DL)
			draw_file_row(i, y);
		else if (tab == TAB_FAV)
			draw_path_row(i, y, fav_paths[i]);
		else if (tab == TAB_VAULT)
			draw_vault_row(i, y);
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
			snprintf(val, sizeof(val), "1.0 · ABI v9");
			break;
		}
		nv_text(margin + dp(16), vtext(y, h, 3), 3, NV_TEXT, label);
		nv_text_right(W() - margin - dp(16), vtext(y, h, 3), 3,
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
	if (sel_mode)
		sel_action_bar();
	else
		bottom_nav();
}

static void draw_text(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	app_bar(txt_name, 1);

	int ty = top_h() + dp(8);
	int th = H() - ty - dp(12);
	int lh = dp(20);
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
		nv_text(margin, y, 3, NV_TEXT, trunc_name(lines[i], maxw, 3));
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
	int tw = nv_textw(3, "Đóng");
	nv_text(bxx + (bw - tw) / 2, vtext(byy, bh, 3), 3, NV_ON_ACCENT, "Đóng");
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(48);
	int y = nav_y() - h - dp(12);
	int w = W() - 2 * margin;
	nv_rrect(margin, y, w, h, dp(RAD_CARD), NV_PANEL2);
	nv_text_center(vtext(y, h, 3), 3, NV_TEXT, toast_msg);
}

static void debug_frame(void)
{
	if (access(DBG_DIR "/want_frame", F_OK) != 0)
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
			const uint16_t *row = (const uint16_t *)(base +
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
			const uint32_t *row = (const uint32_t *)(base +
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

/* ---------------- package install ---------------- */

static void draw(void);
static void draw_menu_more(void);
static void draw_pick(void);
static void pick_open(int action, const char *dir);
static void draw_edit(void);
static void open_editor(const char *name);
static void open_path(const char *p);

static const char *INST_STEPS[5] = {
	"Xác minh chữ ký số",
	"Kiểm tra gói & kiến trúc",
	"Giải nén ứng dụng",
	"Đăng ký với hệ thống",
	"Hoàn tất cài đặt",
};
enum { INST_CONFIRM, INST_BUSY, INST_OK, INST_ERROR };
static int inst_step;       /* stage in progress, 5 = done */
static int inst_progress;   /* 0..100 */
static int inst_busy;
static int inst_state = INST_CONFIRM;
static int inst_pid = -1;
static int inst_done;
static char inst_ver[32] = "?";
static char inst_type[16] = "QEAF";
static long long inst_bytes;
static char inst_id[160];
static char inst_err_code[48];
static char inst_err_msg[320];
static char inst_sig_scheme[64];
static char inst_pub_name[128];
static char inst_pub_fp[65];
static int inst_pub_signed;
static int inst_pub_trusted;
static int inst_abi;
static char inst_perms[256];

static unsigned char *inst_icon_px;
static int inst_icon_w, inst_icon_h, inst_icon_tried;

static void inst_icon_free(void)
{
	free(inst_icon_px);
	inst_icon_px = NULL;
	inst_icon_w = inst_icon_h = 0;
	inst_icon_tried = 0;
}

static int inst_icon_ensure(void)
{
	if (inst_icon_tried)
		return inst_icon_px != NULL;
	inst_icon_tried = 1;
	if (!inst_path[0])
		return 0;
	int w = 0, h = 0;
	unsigned char *px = load_package_icon_rgba(inst_path, 0, &w, &h);
	if (px) {
		inst_icon_px = px;
		inst_icon_w = w;
		inst_icon_h = h;
	}
	return inst_icon_px != NULL;
}

static void inst_meta_reset(const struct ent *e)
{
	inst_icon_free();
	inst_step = 0;
	inst_progress = 0;
	inst_busy = 0;
	inst_state = INST_CONFIRM;
	inst_done = 0;
	inst_pid = -1;
	snprintf(inst_ver, sizeof(inst_ver), "?");
	snprintf(inst_type, sizeof(inst_type), "%s", "VQG");
	inst_bytes = e->size;
	inst_id[0] = 0;
	inst_err_code[0] = 0;
	inst_err_msg[0] = 0;
	inst_sig_scheme[0] = 0;
	inst_pub_name[0] = 0;
	inst_pub_fp[0] = 0;
	inst_pub_signed = 0;
	inst_pub_trusted = 0;
	inst_abi = 0;
	inst_perms[0] = 0;
}

static int inst_field(const char *line, const char *key, char *out, size_t cap)
{
	size_t kl = strlen(key);
	if (strncmp(line, "VERIFY ", 7) != 0 || strncmp(line + 7, key, kl) != 0 ||
	    line[7 + kl] != '=')
		return 0;
	snprintf(out, cap, "%s", line + 7 + kl + 1);
	return 1;
}

static int draw_wrap_text(const char *s, int x, int y, int maxw, int lh,
			  int sc, uint32_t col)
{
	const char *p = s;
	int lines = 0;
	while (*p && lines < 12) {
		while (*p == ' ' || *p == '\n')
			p++;
		if (!*p)
			break;
		const char *start = p, *end = p, *last_space = NULL;
		char buf[256];
		while (*end && *end != '\n') {
			unsigned char c = (unsigned char)*end;
			size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
			size_t cand = (size_t)(end - start) + n;
			if (cand >= sizeof(buf))
				break;
			memcpy(buf, start, cand);
			buf[cand] = 0;
			if (nv_textw(sc, buf) > maxw && end > start) {
				if (last_space && last_space > start)
					end = last_space;
				break;
			}
			if (c == ' ')
				last_space = end + 1;
			end += n;
		}
		size_t len = (size_t)(end - start);
		while (len > 0 && (start[len - 1] == ' ' ||
				   start[len - 1] == '\n'))
			len--;
		if (len == 0) {
			len = 1;
			if ((unsigned char)start[0] >= 0x80)
				while (len < 4 &&
				       ((unsigned char)start[len] & 0xC0) == 0x80)
					len++;
		}
		if (len >= sizeof(buf))
			len = sizeof(buf) - 1;
		memcpy(buf, start, len);
		buf[len] = 0;
		int lw = nv_textw(sc, buf);
		nv_text(x + (maxw - lw) / 2, y, sc, col, buf);
		y += lh;
		lines++;
		p = end;
		if (*p == '\n')
			p++;
		while (*p == ' ')
			p++;
	}
	return y;
}

static void inst_rects(int *cx, int *cy, int *cw, int *ch,
		       int *by, int *bw, int *bh)
{
	int x = dp(20), w = W() - 2 * dp(20);
	int y = dp(78), h = H() - y - dp(20);
	if (cx) *cx = x;
	if (cy) *cy = y;
	if (cw) *cw = w;
	if (ch) *ch = h;
	*bw = (w - dp(44)) / 2;
	*bh = dp(52);
	*by = y + h - *bh - dp(14);
}

static void install_start(void)
{
	if (inst_busy)
		return;
	int pfd[2];
	if (pipe(pfd) != 0) {
		inst_state = INST_ERROR;
		snprintf(inst_err_code, sizeof(inst_err_code), "PIPE_FAILED");
		snprintf(inst_err_msg, sizeof(inst_err_msg),
			 "Không thể khởi động tiến trình cài đặt");
		return;
	}
	pid_t pid = fork();
	if (pid == 0) {
		dup2(pfd[1], 1);
		dup2(pfd[1], 2);
		close(pfd[0]);
		close(pfd[1]);
		setenv("QEAF_INSTALLER", "files", 1);
		execl("/usr/bin/qeaf-install", "qeaf-install", inst_path, (char *)NULL);
		_exit(127);
	}
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		inst_state = INST_ERROR;
		snprintf(inst_err_code, sizeof(inst_err_code), "FORK_FAILED");
		snprintf(inst_err_msg, sizeof(inst_err_msg),
			 "Không thể chạy tiến trình cài đặt");
		return;
	}
	close(pfd[1]);
	inst_pid = pid;
	inst_busy = 1;
	inst_state = INST_BUSY;
	inst_done = 0;
	inst_step = 0;
	inst_progress = 0;
	inst_err_code[0] = 0;
	inst_err_msg[0] = 0;
	inst_sig_scheme[0] = 0;
	inst_pub_name[0] = 0;
	inst_pub_fp[0] = 0;
	inst_pub_signed = 0;
	inst_pub_trusted = 0;
	inst_perms[0] = 0;
	draw();

	char line[512];
	FILE *r = fdopen(pfd[0], "r");
	while (r && fgets(line, sizeof(line), r)) {
		char *nl = strchr(line, '\n');
		if (nl)
			*nl = 0;
		if (!strncmp(line, "META ", 5)) {
			char *v = strstr(line, "version=");
			if (v)
				sscanf(v + 8, "%31s", inst_ver);
			char *ty = strstr(line, "type=");
			if (ty)
				sscanf(ty + 5, "%15s", inst_type);
			char *sz = strstr(line, "size=");
			if (sz)
				inst_bytes = atoll(sz + 5);
			char *nm = strstr(line, "name=");
			if (nm)
				sscanf(nm + 5, "%255s", inst_name);
		} else if (!strncmp(line, "VERIFY ", 7)) {
			char val[256];
			inst_field(line, "id", inst_id, sizeof(inst_id));
			inst_field(line, "name", inst_name, sizeof(inst_name));
			inst_field(line, "version", inst_ver, sizeof(inst_ver));
			inst_field(line, "signature", inst_sig_scheme,
				   sizeof(inst_sig_scheme));
			inst_field(line, "publisher_name", inst_pub_name,
				   sizeof(inst_pub_name));
			inst_field(line, "publisher_fingerprint", inst_pub_fp,
				   sizeof(inst_pub_fp));
			inst_field(line, "permissions", inst_perms,
				   sizeof(inst_perms));
			if (inst_field(line, "publisher_signed", val, sizeof(val)))
				inst_pub_signed = atoi(val);
			if (inst_field(line, "publisher_trusted", val, sizeof(val)))
				inst_pub_trusted = atoi(val);
			if (inst_field(line, "abi", val, sizeof(val)))
				inst_abi = atoi(val);
		} else if (!strncmp(line, "STAGE ", 6)) {
			const char *s = line + 6;
			int idx = !strcmp(s, "verify") ? 0 :
				  !strcmp(s, "structure") ? 1 :
				  !strcmp(s, "extract") ? 2 :
				  !strcmp(s, "register") ? 3 : 4;
			inst_step = idx;
			if (inst_progress < idx * 20)
				inst_progress = idx * 20;
			draw();
		} else if (!strncmp(line, "ERROR ", 6)) {
			const char *p = line + 6;
			const char *sp = strchr(p, ' ');
			size_t cn = sp ? (size_t)(sp - p) : strlen(p);
			if (cn >= sizeof(inst_err_code))
				cn = sizeof(inst_err_code) - 1;
			memcpy(inst_err_code, p, cn);
			inst_err_code[cn] = 0;
			snprintf(inst_err_msg, sizeof(inst_err_msg), "%s",
				 sp ? sp + 1 : "");
		} else if (!strncmp(line, "INSTALL-OK", 10)) {
			inst_done = 1;
			inst_step = 5;
			inst_progress = 100;
			draw();
		}
	}
	if (r)
		fclose(r);
	int stt = 0;
	waitpid(pid, &stt, 0);
	inst_pid = -1;
	inst_busy = 0;
	int ok = WIFEXITED(stt) && WEXITSTATUS(stt) == 0;
	if (ok && inst_done) {
		inst_state = INST_OK;
	} else {
		inst_state = INST_ERROR;
		if (!inst_err_code[0]) {
			snprintf(inst_err_code, sizeof(inst_err_code),
				 "INSTALL_FAILED");
			if (WIFEXITED(stt))
				snprintf(inst_err_msg, sizeof(inst_err_msg),
					 "Trình cài đặt kết thúc với mã %d",
					 WEXITSTATUS(stt));
			else
				snprintf(inst_err_msg, sizeof(inst_err_msg),
					 "Trình cài đặt dừng bất thường");
		}
	}
	draw();
}

static void install_cancel(void)
{
	if (inst_busy && inst_pid > 0) {
		kill(inst_pid, SIGTERM);
		int stt = 0;
		waitpid(inst_pid, &stt, 0);
		inst_pid = -1;
		inst_busy = 0;
		toast("Đã huỷ cài đặt");
	}
	mode = M_LIST;
}

static void draw_install_error(int x, int y, int w, int h, int by, int bw,
			       int bh)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	const char *title = "Không thể cài đặt";
	int tw = nv_textw(5, title);
	nv_text((W() - tw) / 2, dp(32), 5, NV_TEXT, title);

	nv_rrect(x, y, w, h, dp(RAD_CARD), NV_PANEL);
	nv_rrect_outline(x, y, w, h, dp(RAD_CARD), 1, NV_PANEL2);

	int isz = dp(78), ix = W() / 2 - isz / 2, iy = y + dp(12);
	if (inst_icon_ensure()) {
		draw_rgba_fit(inst_icon_px, inst_icon_w, inst_icon_h,
			      ix, iy, isz);
	} else {
		nv_rrect(ix, iy, isz, isz, dp(18), 0x4A2020);
		const char *mark = "!";
		int lw = nv_textw(4, mark);
		nv_text(ix + (isz - lw) / 2, iy + (isz - dp(64)) / 2, 4,
			0xFF8A80, mark);
	}

	int ty = iy + isz + dp(8);
	const char *nm_show = trunc_name(inst_name, w - dp(40), 4);
	int nw = nv_textw(4, nm_show);
	nv_text((W() - nw) / 2, ty, 4, NV_TEXT, nm_show);
	ty += dp(36);

	char code[80];
	snprintf(code, sizeof(code), "Mã lỗi: %s",
		 inst_err_code[0] ? inst_err_code : "INSTALL_FAILED");
	int cw = nv_textw(4, code);
	nv_text((W() - cw) / 2, ty, 4, 0xFF8A80, code);
	ty += dp(38);

	ty = draw_wrap_text(inst_err_msg[0] ? inst_err_msg :
				    "Cài đặt thất bại. Ứng dụng chưa được cài.",
			    x + dp(26), ty, w - dp(52), dp(28), 4, NV_TEXT);
	ty += dp(12);
	draw_wrap_text("Ứng dụng đã cài trước đó (nếu có) không bị thay đổi.",
		       x + dp(26), ty, w - dp(52), dp(24), 3, NV_DIM);

	/* Buttons: Đóng / Thử lại */
	nv_rrect(x + dp(16), by, bw, bh, bh / 2, NV_PANEL2);
	const char *cl = "Đóng";
	int clw = nv_textw(4, cl);
	nv_text(x + dp(16) + (bw - clw) / 2, by + dp(15), 4, NV_TEXT, cl);
	int rx = x + dp(28) + bw;
	nv_rrect(rx, by, bw, bh, bh / 2, NV_ACCENT);
	const char *rl = "Thử lại";
	int rw = nv_textw(4, rl);
	nv_text(rx + (bw - rw) / 2, by + dp(15), 4, NV_ON_ACCENT, rl);
}

static void draw_install(void)
{
	int x, y, w, h, by, bw, bh;
	inst_rects(&x, &y, &w, &h, &by, &bw, &bh);
	if (inst_state == INST_ERROR) {
		draw_install_error(x, y, w, h, by, bw, bh);
		return;
	}
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();

	const char *title = inst_state == INST_OK ? "Đã cài đặt" :
			    inst_busy ? "Đang cài đặt" : "Cài đặt ứng dụng";
	int tw = nv_textw(5, title);
	nv_text((W() - tw) / 2, dp(32), 5, NV_TEXT, title);

	nv_rrect(x, y, w, h, dp(RAD_CARD), NV_PANEL);
	nv_rrect_outline(x, y, w, h, dp(RAD_CARD), 1, NV_PANEL2);

	/* Real package icon from manifest "icon" metadata (raw BGRA / PNG).
	 * Fall back to the old letter/OK tile only if metadata cannot load. */
	int isz = dp(78), ix = W() / 2 - isz / 2, iy = y + dp(12);
	if (inst_icon_ensure()) {
		draw_rgba_fit(inst_icon_px, inst_icon_w, inst_icon_h,
			      ix, iy, isz);
	} else {
		nv_rrect(ix, iy, isz, isz, dp(18),
			 inst_state == INST_OK ? 0x1E4D2B : NV_ACCENT_SOFT);
		const char *letter = inst_state == INST_OK ? "OK" :
			(inst_name[0] ? inst_name : "?");
		char letter_buf[2];
		if (inst_state != INST_OK) {
			letter_buf[0] = inst_name[0] ? inst_name[0] : '?';
			letter_buf[1] = 0;
			letter = letter_buf;
		}
		int lw = nv_textw(4, letter);
		nv_text(ix + (isz - lw) / 2, iy + (isz - dp(64)) / 2, 4,
			inst_state == INST_OK ? 0x7EE787 : NV_ACCENT, letter);
	}

	int ty = iy + isz + dp(8);
	const char *nm_show = trunc_name(inst_name, w - dp(40), 4);
	int nw = nv_textw(4, nm_show);
	nv_text((W() - nw) / 2, ty, 4, NV_TEXT, nm_show);

	char meta[256], sz[32];
	human_size((size_t)inst_bytes, sz, sizeof(sz));
	snprintf(meta, sizeof(meta), "Phiên bản %s", inst_ver);
	int mw = nv_textw(4, meta);
	nv_text((W() - mw) / 2, ty + dp(34), 4, NV_DIM, meta);
	snprintf(meta, sizeof(meta), "Dung lượng: %s", sz);
	mw = nv_textw(4, meta);
	nv_text((W() - mw) / 2, ty + dp(70), 4, NV_DIM, meta);
	snprintf(meta, sizeof(meta), "Loại: %s Package", inst_type);
	mw = nv_textw(4, meta);
	nv_text((W() - mw) / 2, ty + dp(106), 4, NV_DIM, meta);

	if (inst_state == INST_OK) {
		int my = ty + dp(146);
		my = draw_wrap_text(
			"Ứng dụng đã được xác minh và cài đặt thành công.",
			x + dp(26), my, w - dp(52), dp(28), 4, NV_TEXT);
		my += dp(14);
		char sec[256];
		snprintf(sec, sizeof(sec), "Chữ ký số: Đã xác minh (%s)",
			 inst_sig_scheme[0] ? inst_sig_scheme : "hmac-sha256");
		my = draw_wrap_text(sec, x + dp(26), my, w - dp(52),
				    dp(21), 3, NV_DIM);
		if (inst_pub_signed && inst_pub_name[0]) {
			snprintf(sec, sizeof(sec), "Nhà phát triển: %s%s",
				 inst_pub_name,
				 inst_pub_trusted ? " (tin cậy)" : "");
			my = draw_wrap_text(sec, x + dp(26), my, w - dp(52),
					    dp(21), 3, NV_DIM);
		}
		if (inst_id[0]) {
			snprintf(sec, sizeof(sec), "ID: %s · ABI v%d",
				 inst_id, inst_abi);
			draw_wrap_text(sec, x + dp(26), my, w - dp(52),
				       dp(21), 3, NV_FAINT);
		}
		int sxx = x + dp(28), swid = w - dp(56);
		nv_rrect(sxx, by, swid, bh, bh / 2, NV_ACCENT);
		const char *okl = "Xong";
		int olw = nv_textw(4, okl);
		nv_text(sxx + (swid - olw) / 2, by + dp(15), 4, NV_ON_ACCENT,
			okl);
		return;
	}

	/* progress bar */
	int py = ty + dp(136);
	int px = x + dp(24), pw = w - dp(48), ph = dp(10);
	nv_rrect(px, py, pw, ph, ph / 2, NV_PANEL3);
	int fw = pw * inst_progress / 100;
	if (fw > dp(4))
		nv_rrect(px, py, fw, ph, ph / 2, NV_TEXT);
	char ptxt[64];
	snprintf(ptxt, sizeof(ptxt), "%s... %d%%",
		 inst_busy ? "Đang cài đặt" : "Sẵn sàng", inst_progress);
	mw = nv_textw(4, ptxt);
	nv_text((W() - mw) / 2, py + dp(20), 4, NV_TEXT, ptxt);

	/* checklist */
	int ly = py + dp(50);
	for (int i = 0; i < 5; i++) {
		const char *mark = i < inst_step ? "[x]" :
				   i == inst_step && inst_busy ? "[>]" : "[ ]";
		uint32_t col = i < inst_step ? NV_DIM :
			       i == inst_step && inst_busy ? NV_ACCENT : NV_FAINT;
		char row[160];
		snprintf(row, sizeof(row), "%s %s", mark, INST_STEPS[i]);
		nv_text(x + dp(28), ly + i * dp(30), 4, col, row);
	}

	/* Android-like security/permissions summary */
	int sy = ly + 5 * dp(30) + dp(6);
	if (inst_sig_scheme[0]) {
		char sec[256];
		snprintf(sec, sizeof(sec), "Chữ ký số: Đã xác minh (%s)",
			 inst_sig_scheme);
		sy = draw_wrap_text(sec, x + dp(26), sy, w - dp(52),
				    dp(21), 3, NV_DIM);
		if (inst_pub_signed) {
			char pn[160];
			snprintf(pn, sizeof(pn), "Nhà phát triển: %s%s",
				 inst_pub_name[0] ? inst_pub_name : "Không tên",
				 inst_pub_trusted ? " (tin cậy)" : "");
			sy = draw_wrap_text(pn, x + dp(26), sy, w - dp(52),
					    dp(21), 3, NV_DIM);
			if (inst_pub_fp[0]) {
				char fp[110];
				snprintf(fp, sizeof(fp), "Fingerprint: %.16s…",
					 inst_pub_fp);
				sy = draw_wrap_text(fp, x + dp(26), sy,
						    w - dp(52), dp(21), 3,
						    NV_FAINT);
			}
		} else {
			sy = draw_wrap_text(
				"Chưa có chữ ký nhà phát triển (chỉ xác minh toàn vẹn HMAC).",
				x + dp(26), sy, w - dp(52), dp(21), 3,
				0xE0A040);
		}
		if (inst_perms[0]) {
			char pm[320];
			snprintf(pm, sizeof(pm), "Quyền: %s", inst_perms);
			sy = draw_wrap_text(pm, x + dp(26), sy, w - dp(52),
					    dp(21), 3, NV_DIM);
		}
	} else if (inst_state == INST_CONFIRM) {
		draw_wrap_text(
			"Chữ ký số và kiến trúc sẽ được xác minh trước khi giải nén.",
			x + dp(26), sy, w - dp(52), dp(24), 3, NV_DIM);
	}

	/* buttons */
	nv_rrect(x + dp(16), by, bw, bh, bh / 2, NV_PANEL2);
	const char *cl = "Huỷ";
	int cw2 = nv_textw(4, cl);
	nv_text(x + dp(16) + (bw - cw2) / 2, by + dp(15), 4, NV_TEXT, cl);
	int rx = x + dp(28) + bw;
	nv_rrect(rx, by, bw, bh, bh / 2, inst_busy ? NV_PANEL3 : NV_ACCENT);
	const char *rl = inst_busy ? "Đang cài..." : "Cài đặt";
	int rw = nv_textw(4, rl);
	nv_text(rx + (bw - rw) / 2, by + dp(15), 4,
		inst_busy ? NV_DIM : NV_ON_ACCENT, rl);
}

/* ---------------- context menu and file operations ---------------- */

enum { CTX_MOVE, CTX_RENAME, CTX_DELETE, CTX_COPY, CTX_PASTE, CTX_FAV, CTX_ZIP, CTX_INFO, CTX_NEWDIR, CTX_HIDE, CTX_PIN, CTX_TARGZ, CTX_UNZIP, CTX_SETPIN, CTX_UNPIN, CTX_UNLOCK, CTX_TOGGLE_HIDDEN,
       CTX_VAULT, CTX_VAULT_EXTRACT, CTX_VAULT_REMOVE, CTX_VAULT_PIN };

static int ctx_sel = -1;          /* vis[] index the menu acts on */
static int ctx_ax, ctx_ay;        /* anchor point of the long press */
static int ctx_vault;             /* the menu acts on a vault row (ctx_sel = vents[] index) */
/* Copy/paste goes through the shared OS clipboard (nova-clipboard.c):
 * entries persist across apps and reboots, newest first. */
static char inp_text[512];
static char inp_title[64];
static int inp_action;
static int kb_page, kb_shift;
static int kb_clip_open, kb_clip_offset;
static int kb_sel_all;              /* field-wide selection (clipboard panel) */
static struct kb_geo kb_g;

/* Inputs that hold a secret: no clipboard panel, no voice dictation. */
static int inp_is_secret(void)
{
	return inp_action == CTX_SETPIN || inp_action == CTX_UNPIN ||
	       inp_action == CTX_UNLOCK || inp_action == CTX_VAULT_PIN;
}

static void ent_full(int i, char *buf, size_t n)
{
	if (i < 0 || i >= nvis) {
		buf[0] = 0;
		return;
	}
	path_join(buf, n, cwd, ents[vis[i]].name);
}

static int ctx_ids(int *ids)
{
	int n = 0;
	if (ctx_vault) {
		/* A row of the vault tab: extract back to the Files folder, or
		 * remove it from the vault. */
		ids[n++] = CTX_VAULT_EXTRACT;
		ids[n++] = CTX_VAULT_REMOVE;
		return n;
	}
	/* Empty-area long press in a folder: offer paste (when the shared
	 * clipboard has a file/folder/image entry) plus folder actions. */
	if (ctx_sel < 0) {
		if (nv_clip_latest_file_idx() >= 0)
			ids[n++] = CTX_PASTE;
		ids[n++] = CTX_NEWDIR;
		ids[n++] = CTX_TOGGLE_HIDDEN;
		return n;
	}
	const char *nm = (ctx_sel >= 0 && ctx_sel < nvis) ?
			 ents[vis[ctx_sel]].name : "";
	ids[n++] = CTX_MOVE;
	ids[n++] = CTX_RENAME;
	ids[n++] = CTX_DELETE;
	ids[n++] = CTX_COPY;
	if (nv_clip_latest_file_idx() >= 0)
		ids[n++] = CTX_PASTE;
	ids[n++] = CTX_FAV;
	ids[n++] = CTX_HIDE;
	ids[n++] = CTX_PIN;
	/* Only regular files can be encrypted into the vault. */
	if (ctx_sel >= 0 && ctx_sel < nvis && !ents[vis[ctx_sel]].isdir)
		ids[n++] = CTX_VAULT;
	ids[n++] = CTX_ZIP;
	ids[n++] = CTX_TARGZ;
	if (is_archive(nm))
		ids[n++] = CTX_UNZIP;
	ids[n++] = CTX_INFO;
	return n;
}

static const char *ctx_label(int id, char *buf, size_t n)
{
	switch (id) {
	case CTX_MOVE: return "Di chuyển";
	case CTX_RENAME: return "Đổi tên";
	case CTX_DELETE: return "Xoá";
	case CTX_COPY: return "Sao chép";
	case CTX_PASTE: {
		char lab[NV_CLIP_LABEL_CAP];
		int ci = nv_clip_latest_file_idx();
		if (ci >= 0 && nv_clip_label(ci, lab, sizeof(lab)) == 0)
			snprintf(buf, n, "Dán %s", lab);
		else
			snprintf(buf, n, "Dán");
		return buf;
	}
	case CTX_FAV: return "Yêu thích";
	case CTX_ZIP: return "Nén (.zip)";
	case CTX_INFO: return "Chi tiết";
	case CTX_HIDE: {
		const char *nm = (ctx_sel >= 0 && ctx_sel < nvis) ?
				 ents[vis[ctx_sel]].name : "";
		return nm[0] == '.' ? "Hiện tệp" : "Ẩn tệp";
	}
	case CTX_PIN: {
		char path[640];
		ent_full(ctx_sel, path, sizeof(path));
		return has_pin_entry(path) ? "Gỡ mã PIN" : "Đặt mã PIN";
	}
	case CTX_TARGZ: return "Nén (.tar.gz)";
	case CTX_UNZIP: return "Giải nén";
	case CTX_NEWDIR: return "Thư mục mới";
	case CTX_TOGGLE_HIDDEN: return show_hidden ? "Ẩn tệp ẩn" : "Hiện tệp ẩn";
	case CTX_VAULT: return "Mã hoá vào Kho bảo mật";
	case CTX_VAULT_EXTRACT: return "Xuất về thư mục Tệp";
	case CTX_VAULT_REMOVE: return "Xoá khỏi kho";
	}
	return "";
}

static void ctx_glyph(int id, int cx, int cy, int sz, uint32_t col)
{
	int t = sz / 9 > 1 ? sz / 9 : 2;
	int r = sz / 3;
	switch (id) {
	case CTX_MOVE:
		line(cx - r, cy, cx + r, cy, t, col);
		line(cx + r, cy, cx + r / 3, cy - r / 2, t, col);
		line(cx + r, cy, cx + r / 3, cy + r / 2, t, col);
		break;
	case CTX_RENAME:
		line(cx - r, cy + r, cx + r, cy - r, t, col);
		break;
	case CTX_VAULT_REMOVE:
	case CTX_DELETE:
		line(cx - r, cy - r, cx + r, cy + r, t, col);
		line(cx + r, cy - r, cx - r, cy + r, t, col);
		break;
	case CTX_COPY:
		nv_rrect_outline(cx - r, cy - r, r + r / 2, r + r / 2, 3, t, col);
		nv_rrect_outline(cx - r / 2, cy - r / 2, r + r / 2, r + r / 2, 3, t, col);
		break;
	case CTX_PASTE:
		nv_rrect_outline(cx - r, cy - r, 2 * r, 2 * r, 4, t, col);
		nv_fill(cx - r / 2, cy - r / 2, r, t, col);
		break;
	case CTX_FAV:
		star_glyph(cx, cy, sz, col);
		break;
	case CTX_ZIP:
		nv_rrect_outline(cx - r, cy - r, 2 * r, 2 * r, 3, t, col);
		for (int i = -r + 3; i < r - 2; i += 5)
			nv_fill(cx - 1, cy + i, 2, 3, col);
		break;
	case CTX_INFO:
		nv_rrect_outline(cx - r, cy - r, 2 * r, 2 * r, r, t, col);
		nv_fill(cx - 1, cy - r / 2, 2, 2, col);
		nv_fill(cx - 1, cy - r / 6, 2, r, col);
		break;
	case CTX_HIDE: {
		int w = sz, hh = sz * 3 / 5;
		nv_rrect_outline(cx - w / 2, cy - hh / 2, w, hh, hh / 2, t, col);
		circle(cx, cy, sz / 7 > 0 ? sz / 7 : 1, col);
		line(cx - r, cy + r, cx + r, cy - r, t, col);
		break;
	}
	case CTX_PIN:
		lock_glyph(cx, cy, sz, col);
		break;
	case CTX_TARGZ:
		nv_rrect_outline(cx - r, cy - r, 2 * r, 2 * r, 3, t, col);
		line(cx - r / 2, cy - r, cx - r / 2, cy + r, t, col);
		break;
	case CTX_UNZIP:
		nv_rrect_outline(cx - r, cy - r / 2, 2 * r, 3 * r / 2, 3, t, col);
		line(cx, cy - r, cx, cy + r / 2, t, col);
		line(cx, cy - r, cx - r / 2, cy - r / 3, t, col);
		line(cx, cy - r, cx + r / 2, cy - r / 3, t, col);
		break;
	case CTX_NEWDIR:
		line(cx - r, cy, cx + r, cy, t, col);
		line(cx, cy - r, cx, cy + r, t, col);
		break;
	case CTX_TOGGLE_HIDDEN: {
		int w = sz, hh = sz * 3 / 5;
		nv_rrect_outline(cx - w / 2, cy - hh / 2, w, hh, hh / 2, t, col);
		circle(cx, cy, sz / 7 > 0 ? sz / 7 : 1, col);
		break;
	}
	/* A safe (box, dial, handle): reads apart from the per-file padlock
	 * that sits right above it in the same menu. */
	case CTX_VAULT:
		nv_rrect_outline(cx - r, cy - r, 2 * r, 2 * r, r / 3, t, col);
		nv_rrect_outline(cx - r / 2, cy - r / 2, r, r, r / 2, t, col);
		line(cx, cy, cx + r / 2, cy - r / 3, t, col);
		break;
	case CTX_VAULT_EXTRACT:
		line(cx, cy + r / 2, cx, cy - r, t, col);
		line(cx, cy - r, cx - r / 2, cy - r / 2, t, col);
		line(cx, cy - r, cx + r / 2, cy - r / 2, t, col);
		nv_fill(cx - r, cy + r, 2 * r, t, col);
		break;
	}
}

static void ctx_rect(int *x, int *y, int *w, int *h)
{
	int ids[16];
	int n = ctx_ids(ids);
	int cw = dp(250), row = dp(44);
	int ch = n * row + 2 * dp(8);
	int px = ctx_ax - cw / 2;
	if (px < dp(8)) px = dp(8);
	if (px + cw > W() - dp(8)) px = W() - cw - dp(8);
	int py = ctx_ay - ch / 2;
	if (py < sbh + dp(8)) py = sbh + dp(8);
	if (py + ch > H() - dp(8)) py = H() - ch - dp(8);
	*x = px; *y = py; *w = cw; *h = ch;
}

static void draw_ctx(void)
{
	draw_list();
	int x, y, w, h;
	ctx_rect(&x, &y, &w, &h);
	int ids[16];
	int n = ctx_ids(ids);
	nv_rrect(x, y, w, h, dp(14), NV_PANEL);
	nv_rrect_outline(x, y, w, h, dp(14), 1, NV_PANEL2);
	for (int i = 0; i < n; i++) {
		int ry = y + dp(8) + i * dp(44);
		if (i)
			nv_fill(x + dp(14), ry, w - dp(28), 1, NV_PANEL2);
		char lb[80];
		ctx_glyph(ids[i], x + dp(26), ry + dp(22), dp(22), NV_DIM);
		nv_text(x + dp(56), ry + dp(14), 3, NV_TEXT,
			ctx_label(ids[i], lb, sizeof(lb)));
	}
}

/* Bottom quick-actions shown instead of the tabs while selecting.
 * Kept in the same 64 dp bar so the list does not jump when entering mode.
 * Five cells of 72 dp still fit the longest label ("Di chuyển") at 1080 px;
 * Xoá stays last so the danger slot never moves under the thumb. */
#define SEL_SLOTS 5
static void sel_action_bar(void)
{
	int y = nav_y(), h = nav_h();
	static const char *labels[SEL_SLOTS] = {
		"Sao chép", "Di chuyển", "Nén ZIP", "Mã hoá", "Xoá"
	};
	static const int glyphs[SEL_SLOTS] = {
		CTX_COPY, CTX_MOVE, CTX_ZIP, CTX_VAULT, CTX_DELETE
	};
	nv_fill(0, y, W(), h, NV_PANEL);
	nv_fill(0, y, W(), dp(1), NV_DIVIDER);
	int cw = W() / SEL_SLOTS;
	int active = sel_count > 0;
	for (int i = 0; i < SEL_SLOTS; i++) {
		int cx = i * cw + cw / 2;
		uint32_t col = !active ? NV_FAINT :
			       i == SEL_SLOTS - 1 ? NV_DANGER : NV_TEXT;
		int isz = dp(20);
		int cy = y + dp(6) + (dp(28) - isz) / 2 + isz / 2;
		ctx_glyph(glyphs[i], cx, cy, isz, col);
		int ls = nv_textw(3, labels[i]) > cw - dp(6) ? 2 : 3;
		int tw = nv_textw(ls, labels[i]);
		nv_text(cx - tw / 2, vtext(y + dp(36), 16 * 3, ls), ls, col, labels[i]);
	}
}

/* recursive copy / remove ------------------------------------------------ */

/* True when path `target` is `dir` itself or lies underneath it. Handles
 * the filesystem root specially so pasting into a descendant of the copied
 * folder can be rejected before copy_path() recurses forever. */
static int path_inside(const char *dir, const char *target)
{
	size_t n = strlen(dir);
	if (n == 1 && dir[0] == '/')
		return target[0] == '/';
	return !strncmp(target, dir, n) &&
	       (target[n] == '/' || target[n] == '\0');
}

static int copy_path(const char *src, const char *dst)
{
	struct stat st;
	if (lstat(src, &st) != 0)
		return -1;
	if (S_ISLNK(st.st_mode)) {
		char target[1024];
		ssize_t n = readlink(src, target, sizeof(target) - 1);
		if (n < 0)
			return -1;
		target[n] = 0;
		unlink(dst);
		return symlink(target, dst) == 0 ? 0 : -1;
	}
	if (S_ISDIR(st.st_mode)) {
		if (path_inside(src, dst))
			return -1;
		if (mkdir(dst, 0755) != 0 && errno != EEXIST)
			return -1;
		DIR *d = opendir(src);
		if (!d)
			return -1;
		struct dirent *de;
		int rc = 0;
		while ((de = readdir(d))) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			char s[768], t[768];
			snprintf(s, sizeof(s), "%s/%s", src, de->d_name);
			snprintf(t, sizeof(t), "%s/%s", dst, de->d_name);
			if (copy_path(s, t) != 0)
				rc = -1;
		}
		closedir(d);
		if (rc == 0)
			chmod(dst, st.st_mode & 0777);
		return rc;
	}
	if (!S_ISREG(st.st_mode))
		return -1;
	FILE *in = fopen(src, "rb");
	if (!in)
		return -1;
	FILE *out = fopen(dst, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	char buf[65536];
	size_t n;
	int ok = 1;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		if (fwrite(buf, 1, n, out) != n) {
			ok = 0;
			break;
		}
	}
	if (ferror(in))
		ok = 0;
	fclose(in);
	if (fclose(out) != 0)
		ok = 0;
	if (!ok) {
		unlink(dst);
		return -1;
	}
	chmod(dst, st.st_mode & 0777);
	return 0;
}

/* Pick a non-colliding destination name in `dir`: "photo.jpg" becomes
 * "photo (1).jpg" (directories get the suffix at the end). Keeps copied
 * folders intact instead of merging or overwriting existing data. */
static void unique_dest_path(const char *dir, const char *name, int isdir,
			     char *out, size_t n)
{
	char cand[900];
	struct stat st;
	path_join(cand, sizeof(cand), dir, name);
	if (lstat(cand, &st) != 0) {
		snprintf(out, n, "%s", cand);
		return;
	}
	size_t stem = strlen(name);
	const char *ext = "";
	if (!isdir) {
		const char *dot = strrchr(name, '.');
		if (dot && dot != name) {
			stem = (size_t)(dot - name);
			ext = dot;
		}
	}
	for (int i = 1; i < 10000; i++) {
		char tn[400];
		snprintf(tn, sizeof(tn), "%.*s (%d)%s", (int)stem, name, i, ext);
		path_join(cand, sizeof(cand), dir, tn);
		if (lstat(cand, &st) != 0)
			break;
	}
	snprintf(out, n, "%s", cand);
}

/* Paste every path of the newest file/image clipboard entry into `dest_dir`.
 * Uses the shared OS clipboard so copies survive app switches and reboots;
 * the clipboard entry stays intact, so the same file can be pasted into
 * several folders. Returns number of pasted items (0 = nothing). */
static int paste_clipboard_to(const char *dest_dir)
{
	static char paths_buf[32768];
	int ci = nv_clip_latest_file_idx();
	if (ci < 0 || nv_clip_paths(ci, paths_buf, sizeof(paths_buf)) != 0) {
		toast("Clipboard không có tệp");
		return -1;
	}
	struct stat dst_st;
	if (stat(dest_dir, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode)) {
		toast("Thư mục đích không tồn tại");
		return -1;
	}
	int ok = 0, fail = 0, blocked = 0;
	char *save = NULL;
	for (char *line = strtok_r(paths_buf, "\n", &save); line;
	     line = strtok_r(NULL, "\n", &save)) {
		while (*line == ' ' || *line == '\t' || *line == '\r')
			line++;
		size_t ll = strlen(line);
		while (ll > 0 && (line[ll - 1] == ' ' || line[ll - 1] == '\t' ||
				  line[ll - 1] == '\r'))
			line[--ll] = 0;
		if (!line[0])
			continue;
		struct stat st;
		if (stat(line, &st) != 0) {
			fail++;
			continue;
		}
		if (S_ISDIR(st.st_mode) && path_inside(line, dest_dir)) {
			blocked++;
			fail++;
			continue;
		}
		char dst[900];
		unique_dest_path(dest_dir, base_name(line), S_ISDIR(st.st_mode),
				 dst, sizeof(dst));
		if (copy_path(line, dst) == 0)
			ok++;
		else
			fail++;
	}
	if (ok && fail)
		toast("Đã dán %d mục, %d lỗi", ok, fail);
	else if (ok)
		toast(ok == 1 ? "Đã dán" : "Đã dán %d mục", ok);
	else if (blocked)
		toast("Không thể dán thư mục vào chính nó");
	else
		toast("Dán thất bại");
	return ok;
}

static int rm_path(const char *p)
{
	struct stat st;
	if (lstat(p, &st) != 0)
		return -1;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(p);
		if (d) {
			struct dirent *de;
			while ((de = readdir(d))) {
				if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
					continue;
				char c[700];
				snprintf(c, sizeof(c), "%s/%s", p, de->d_name);
				rm_path(c);
			}
			closedir(d);
		}
		return rmdir(p);
	}
	return unlink(p);
}

/* actions ---------------------------------------------------------------- */


/* ---------------- archives (zip / tar.gz, WinRAR-style) ---------------- */

static void archive_compress(const char *path, const char *name, int tar_gz)
{
	char arch[768];
	const char *ext;
	if (!tar_gz && access("/usr/bin/zip", X_OK) == 0)
		ext = ".zip";
	else {
		tar_gz = 1;
		ext = ".tar.gz";
	}
	snprintf(arch, sizeof(arch), "%s%s", path, ext);
	pid_t p = fork();
	if (p == 0) {
		if (tar_gz)
			execlp("tar", "tar", "czf", arch, "-C", cwd, name,
			       (char *)NULL);
		else {
			chdir(cwd);
			execlp("zip", "zip", "-r", "-q", arch, name, (char *)NULL);
		}
		_exit(127);
	}
	int ok = 0;
	if (p > 0) {
		int st;
		waitpid(p, &st, 0);
		ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
	}
	toast(ok ? (tar_gz ? "Đã nén (.tar.gz)" : "Đã nén (.zip)") : "Nén thất bại");
	load_dir();
}

static void archive_stem(const char *name, char *out, size_t n)
{
	snprintf(out, n, "%s", name);
	size_t l = strlen(out);
	static const char *sufs[] = { ".tar.gz", ".tar.bz2", ".tar.xz", ".tgz",
				      ".tar", ".zip" };
	for (size_t i = 0; i < sizeof(sufs) / sizeof(sufs[0]); i++) {
		size_t sl = strlen(sufs[i]);
		if (l > sl && ends_ci(out, sufs[i])) {
			out[l - sl] = 0;
			return;
		}
	}
}

static const char *tar_flag(const char *name)
{
	if (ends_ci(name, ".tar.bz2"))
		return "xjf";
	if (ends_ci(name, ".tar.xz"))
		return "xJf";
	if (ends_ci(name, ".tar"))
		return "xf";
	return "xzf";
}

/* Refuse archives with absolute or parent-escaping member paths. */
static int archive_is_safe(const char *path, const char *name)
{
	const char *lister = is_archive(name) && ends_ci(name, ".zip") ?
			     "unzip" : "tar";
	const char *flag = !strcmp(lister, "unzip") ? "-l" :
			   ends_ci(name, ".tar.bz2") ? "tjf" :
			   ends_ci(name, ".tar.xz") ? "tJf" :
			   ends_ci(name, ".tar") ? "tf" : "tzf";
	char listp[] = "/tmp/nova-archive-list.txt";
	pid_t p = fork();
	if (p == 0) {
		int fd = open(listp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0 && fd != 1) {
			dup2(fd, 1);
			close(fd);
		}
		execlp(lister, lister, flag, path, (char *)NULL);
		_exit(127);
	}
	if (p < 0)
		return 0;
	int st;
	waitpid(p, &st, 0);
	FILE *f = fopen(listp, "r");
	if (!f)
		return 0;
	char line[1024];
	int safe = 1;
	while (fgets(line, sizeof(line), f)) {
		char *nm = line;
		if (!strcmp(lister, "unzip")) {
			/* Header lines ("Archive: path", column titles,
			 * dashed rule, totals) are not entries: the name is
			 * the remainder after Length/Date/Time fields. */
			int fields = 0;
			char *p = line;
			while (*p && fields < 3) {
				while (*p == ' ' || *p == '\t')
					p++;
				if (!*p)
					break;
				while (*p && *p != ' ' && *p != '\t')
					p++;
				fields++;
			}
			if (fields < 3)
				continue;
			while (*p == ' ' || *p == '\t')
				p++;
			nm = p;
		}
		if (nm[0] == '/' || !strncmp(nm, "../", 3) ||
		    !strcmp(nm, "..") || strstr(nm, "/../"))
			safe = 0;
		if (!safe)
			break;
	}
	fclose(f);
	unlink(listp);
	return safe;
}

static void archive_extract(const char *path, const char *name)
{
	char stem[256], dir[700];
	archive_stem(name, stem, sizeof(stem));
	path_join(dir, sizeof(dir), cwd, stem);
	if (!archive_is_safe(path, name)) {
		toast("Lưu trữ không an toàn");
		return;
	}
	mkdir(dir, 0755);
	pid_t p = fork();
	if (p == 0) {
		if (ends_ci(name, ".zip"))
			execlp("unzip", "unzip", "-q", "-o", path, "-d", dir,
			       (char *)NULL);
		else
			execlp("tar", "tar", tar_flag(name), path, "-C", dir,
			       (char *)NULL);
		_exit(127);
	}
	int ok = 0;
	if (p > 0) {
		int st;
		waitpid(p, &st, 0);
		ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
	}
	if (ok) {
		/* WinRAR-style: if the archive held a single top folder, lift
		 * it so its contents land in the destination instead of
		 * nesting (looped for archives nested more than once). */
		for (;;) {
			DIR *d = opendir(dir);
			if (!d)
				break;
			struct dirent *de;
			int count = 0;
			char only[256] = "";
			while ((de = readdir(d))) {
				if (!strcmp(de->d_name, ".") ||
				    !strcmp(de->d_name, ".."))
					continue;
				count++;
				snprintf(only, sizeof(only), "%s", de->d_name);
			}
			closedir(d);
			if (count != 1)
				break;
			char inner[768], tmp[768];
			path_join(inner, sizeof(inner), dir, only);
			struct stat st;
			if (stat(inner, &st) != 0 || !S_ISDIR(st.st_mode))
				break;
			snprintf(tmp, sizeof(tmp), "%s/.flatten-%ld", cwd,
				 (long)getpid());
			if (rename(inner, tmp) != 0)
				break;
			rmdir(dir);
			if (rename(tmp, dir) != 0) {
				rename(tmp, inner);
				break;
			}
		}
	}
	toast(ok ? "Đã giải nén" : "Giải nén thất bại");
	load_dir();
}

static void start_unlock(const char *full);
static char unlock_path[640];

static void start_unlock(const char *full)
{
	snprintf(unlock_path, sizeof(unlock_path), "%s", full);
	snprintf(inp_title, sizeof(inp_title), "Nhập mã PIN");
	inp_text[0] = 0;
	inp_action = CTX_UNLOCK;
	mode = M_INPUT;
}

/* ---------------- vault core (Kho bảo mật) ---------------- */

static const char *vault_bin(void)
{
	const char *b = getenv("NOVA_VAULT_BIN");
	return b && *b ? b : VAULT_BIN_DEFAULT;
}

static const char *vault_fp_bin(void)
{
	const char *b = getenv("NOVA_FINGERPRINT_BIN");
	return b && *b ? b : VAULT_FP_DEFAULT;
}

/* RAM directory of decrypted copies; honours the same override as the CLI. */
static void vault_run_dir(char *out, size_t n)
{
	const char *e = getenv("NOVA_VAULT_RUN");
	snprintf(out, n, "%s", e && *e ? e : VAULT_RUN_DEFAULT);
}

static void vault_thumb_path(const char *id, char *out, size_t n)
{
	char rd[512];
	vault_run_dir(rd, sizeof(rd));
	snprintf(out, n, "%s/thumb-%s.bmp", rd, id);
}

/* Append child output to a growing heap buffer, capped at VAULT_OUT_MAX;
 * whatever does not fit is read and dropped so the child never blocks. */
static void vault_out_append(char **buf, size_t *cap, size_t *len,
			     const char *src, size_t n)
{
	if (*len >= VAULT_OUT_MAX)
		return;
	if (*len + n > VAULT_OUT_MAX)
		n = VAULT_OUT_MAX - *len;
	if (*len + n + 1 > *cap) {
		size_t nc = *cap ? *cap : 4096;
		while (nc < *len + n + 1)
			nc *= 2;
		char *nb = realloc(*buf, nc);
		if (!nb)
			return;
		*buf = nb;
		*cap = nc;
	}
	memcpy(*buf + *len, src, n);
	*len += n;
}

/* Start nova-vault (argv[0] is the binary; the environment is inherited).
 * stdin_text, when given, is a short line written to the child's stdin,
 * which is then closed: the pipe buffer takes it whole, so the parent never
 * waits on the child before reading. stdout comes back on *fd. */
static int vault_spawn(char **argv, const char *stdin_text, pid_t *pid, int *fd)
{
	int po[2] = { -1, -1 }, pi[2] = { -1, -1 };
	*fd = -1;
	*pid = -1;
	if (access(argv[0], X_OK) != 0 || pipe(po) != 0)
		return -1;
	if (stdin_text && pipe(pi) != 0) {
		close(po[0]);
		close(po[1]);
		return -1;
	}
	pid_t p = fork();
	if (p == 0) {
		dup2(po[1], 1);
		close(po[0]);
		close(po[1]);
		if (pi[0] >= 0) {
			dup2(pi[0], 0);
			close(pi[0]);
			close(pi[1]);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	close(po[1]);
	if (pi[0] >= 0)
		close(pi[0]);
	if (p < 0) {
		close(po[0]);
		if (pi[1] >= 0)
			close(pi[1]);
		return -1;
	}
	if (stdin_text) {
		/* A child that exits before reading must not kill the app. */
		signal(SIGPIPE, SIG_IGN);
		size_t l = strlen(stdin_text);
		while (l) {
			ssize_t w = write(pi[1], stdin_text, l);
			if (w < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			stdin_text += w;
			l -= (size_t)w;
		}
	}
	if (pi[1] >= 0)
		close(pi[1]);
	*pid = p;
	*fd = po[0];
	return 0;
}

/* Indeterminate progress card over a dimmed list, for the calls that can
 * take a while on a phone (PBKDF2 unlock, encrypting or decrypting a
 * video). Draws and presents one frame. */
static void vault_busy_draw(const char *title, const char *hint, int64_t elapsed)
{
	draw_list();
	nv_fill(0, 0, W(), H(), nv_theme()->scrim);
	int cw = W() - 2 * dp(40), ch = dp(176);
	int cx = dp(40), cy = (H() - ch) / 2;
	nv_rrect(cx, cy, cw, ch, dp(RAD_CARD), NV_PANEL);
	nv_rrect_outline(cx, cy, cw, ch, dp(RAD_CARD), 1, NV_PANEL2);
	lock_glyph(cx + cw / 2, cy + dp(40), dp(36), NV_ACCENT);
	nv_text_center(cy + dp(74), 4, NV_TEXT, trunc_name(title, cw - dp(32), 4));
	if (hint)
		nv_text_center(cy + dp(108), 3, NV_DIM,
			       trunc_name(hint, cw - dp(32), 3));
	int bw = cw - 2 * dp(40), bh = dp(4);
	int bx = cx + dp(40), by = cy + ch - dp(28);
	nv_rrect(bx, by, bw, bh, bh / 2, NV_PANEL3);
	int seg = bw / 3, ph = (int)(elapsed % 1600);
	int pos = ph < 800 ? ph * (bw - seg) / 800 : (1600 - ph) * (bw - seg) / 800;
	nv_rrect(bx + pos, by, seg, bh, bh / 2, NV_ACCENT);
	draw_status();
	nv_present();
}

/* Drain the child's stdout, then reap it. With `title` the wait shows the
 * progress card, refreshed every 30 ms; `tap_cancel` lets a tap SIGTERM the
 * child (only safe for the fingerprint probe: interrupting `add` could
 * lose the file). *out gets the NUL-terminated output, NULL when nothing
 * was captured. Returns the exit status, VAULT_CANCELLED when tapped away,
 * -1 when the child could not run or died from a signal. */
static int vault_collect(pid_t pid, int fd, char **out, const char *title,
			 const char *hint, int tap_cancel)
{
	char *buf = NULL;
	size_t cap = 0, len = 0;
	int st = 0, rc = -1;
	int64_t t0 = now_ms();

	if (out)
		*out = NULL;
	if (fd >= 0)
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	for (;;) {
		char tmp[4096];
		ssize_t r = fd >= 0 ? read(fd, tmp, sizeof(tmp)) : -1;
		if (r > 0) {
			vault_out_append(&buf, &cap, &len, tmp, (size_t)r);
			continue;
		}
		pid_t w = waitpid(pid, &st, WNOHANG);
		if (w == pid) {
			rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
			break;
		}
		if (w < 0 && errno != EINTR)
			break;
		int x = 0, y = 0;
		if (tap_cancel && nv_poll(&x, &y) == NV_EV_TAP) {
			kill(pid, SIGTERM);
			while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
				;
			rc = VAULT_CANCELLED;
			goto done;
		}
		if (title)
			vault_busy_draw(title, hint, now_ms() - t0);
		nv_wait(30);
	}
	/* The child is gone: whatever it wrote is still in the pipe. */
	for (;;) {
		char tmp[4096];
		ssize_t r = fd >= 0 ? read(fd, tmp, sizeof(tmp)) : -1;
		if (r <= 0)
			break;
		vault_out_append(&buf, &cap, &len, tmp, (size_t)r);
	}
done:
	if (fd >= 0)
		close(fd);
	if (buf) {
		buf[len] = 0;
		if (out)
			*out = buf;
		else
			free(buf);
	}
	return rc;
}

/* Run nova-vault and wait for it. Returns the exit status (-1 = could not
 * run); *out (may be NULL) receives stdout. */
static int vault_run(char **argv, const char *stdin_text, char **out)
{
	pid_t pid;
	int fd;

	if (out)
		*out = NULL;
	if (vault_spawn(argv, stdin_text, &pid, &fd) != 0)
		return -1;
	return vault_collect(pid, fd, out, NULL, NULL, 0);
}

/* Same, with the progress card while the child works. */
static int vault_run_busy(char **argv, const char *stdin_text, char **out,
			  const char *title, const char *hint, int tap_cancel)
{
	pid_t pid;
	int fd;

	if (out)
		*out = NULL;
	if (vault_spawn(argv, stdin_text, &pid, &fd) != 0)
		return -1;
	return vault_collect(pid, fd, out, title, hint, tap_cancel);
}

/* "INIT n=12" | "LOCKED n=12" | "UNLOCKED n=12" on the first line; anything
 * else means the CLI is not usable. */
static int vault_parse_status(const char *out, int *n)
{
	int v = VS_UNAVAILABLE;
	if (!out)
		return v;
	if (!strncmp(out, "INIT", 4))
		v = VS_INIT;
	else if (!strncmp(out, "LOCKED", 6))
		v = VS_LOCKED;
	else if (!strncmp(out, "UNLOCKED", 8))
		v = VS_UNLOCKED;
	const char *eq = strchr(out, '=');
	if (eq && v != VS_UNAVAILABLE)
		*n = atoi(eq + 1);
	return v;
}

static int vault_is_hex32(const char *s)
{
	if (strlen(s) != 32)
		return 0;
	for (; *s; s++) {
		char c = *s;
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
		      (c >= 'A' && c <= 'F')))
			return 0;
	}
	return 1;
}

/* One `list` line: id \t size \t mtime \t mime \t hasthumb \t name. Names
 * that could escape the run directory (`open` builds <run>/tmp/<name>) or
 * the destination folder (extract) are refused rather than displayed. */
static int vent_parse(struct vent *e, char *line)
{
	char *f[5];
	for (int i = 0; i < 5; i++) {
		char *tb = strchr(line, '\t');
		if (!(f[i] = line) || !tb)
			return 0;
		*tb = 0;
		line = tb + 1;
	}
	size_t l = strlen(line);
	while (l && (line[l - 1] == '\r' || line[l - 1] == '\n'))
		line[--l] = 0;
	if (!vault_is_hex32(f[0]) || !*line || l >= sizeof(e->name) ||
	    strchr(line, '/') || !strcmp(line, ".") || !strcmp(line, ".."))
		return 0;
	memset(e, 0, sizeof(*e));
	snprintf(e->id, sizeof(e->id), "%s", f[0]);
	e->size = strtoll(f[1], NULL, 10);
	e->mtime = (time_t)strtoll(f[2], NULL, 10);
	snprintf(e->mime, sizeof(e->mime), "%s", f[3]);
	e->hasthumb = atoi(f[4]) == 1;
	e->thumb_state = e->hasthumb ? 0 : -1;
	snprintf(e->name, sizeof(e->name), "%s", line);
	return 1;
}

/* Newest first, like the Recent list. */
static int vent_cmp(const void *pa, const void *pb)
{
	const struct vent *a = pa, *b = pb;
	if (a->mtime != b->mtime)
		return a->mtime > b->mtime ? -1 : 1;
	return ci_cmp(a->name, b->name);
}

static int vault_list_n = -1;	/* `status` count when vents[] was loaded */

static void vault_reload(void)
{
	char *argv[] = { (char *)vault_bin(), "list", NULL };
	char *out = NULL;

	nvent = 0;
	vault_list_state = -1;
	vault_list_n = -1;
	/* rc 0 = the index was read; an empty vault prints nothing at all. */
	if (vault_run(argv, NULL, &out) == 0) {
		if (out) {
			char *save = NULL;
			for (char *line = strtok_r(out, "\n", &save);
			     line && nvent < VAULT_MAX; line = strtok_r(NULL, "\n", &save))
				if (vent_parse(&vents[nvent], line))
					nvent++;
			qsort(vents, nvent, sizeof(vents[0]), vent_cmp);
		}
		vault_list_state = VS_UNLOCKED;
		vault_list_n = vault_n;
		if (tab == TAB_VAULT)
			scroll_px = 0;
	}
	free(out);
}

/* Decrypt one stored thumbnail into the RAM run directory (next to the
 * copies `open` writes), once per item. nova-vault answers 1 when there is
 * nothing to show, which leaves the type tile in place. */
static void vault_thumb_extract(struct vent *e)
{
	char path[600];
	vault_thumb_path(e->id, path, sizeof(path));
	if (access(path, R_OK) == 0) {
		e->thumb_state = 1;
		return;
	}
	char *argv[] = { (char *)vault_bin(), "thumb", e->id, path, NULL };
	int rc = vault_run(argv, NULL, NULL);
	e->thumb_state = rc == 0 && access(path, R_OK) == 0 ? 1 : -1;
}

/* Idle loop: one thumbnail per pass, the rows on screen first. Returns 1
 * when something changed. */
static int vault_thumb_one(void)
{
	if (!vault_list_visible())
		return 0;
	int first = scroll_px / row_pitch();
	int last = first + (list_bottom() - list_top()) / row_pitch() + 1;
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < nvent; i++) {
			if ((i >= first && i <= last) != (pass == 0))
				continue;
			if (vents[i].thumb_state == 0) {
				vault_thumb_extract(&vents[i]);
				return 1;
			}
		}
	return 0;
}

/* Drop the decrypted thumbnails once the vault is locked again. */
static void vault_thumbs_unlink(void)
{
	char path[600];

	for (int i = 0; i < nvent; i++) {
		if (vents[i].thumb_state != 1)
			continue;
		vault_thumb_path(vents[i].id, path, sizeof(path));
		unlink(path);
		/* The decoded copy sits in the RAM thumbnail cache: drop it too,
		 * or the next unlock would briefly show a stale picture. */
		for (int k = 0; k < THUMB_SLOTS; k++) {
			struct thumb *t = &thumbs[k];
			if (strcmp(t->key, path))
				continue;
			free(t->rgba == (unsigned char *)-1 ? NULL : t->rgba);
			t->rgba = NULL;
			t->w = t->h = 0;
			t->key[0] = 0;
			t->size = 0;
			t->mtime = 0;
			t->seq = 0;
		}
		vents[i].thumb_state = 0;
	}
	thumb_q_clear();
}

/* Refresh the cached `status` (forced, or at most once per
 * VAULT_STATUS_MS) and keep vents[] in step with it. Returns 1 when the
 * vault tab must be redrawn. */
static int vault_poll(int force)
{
	if (!force && now_ms() - vault_status_at < VAULT_STATUS_MS)
		return 0;
	vault_status_at = now_ms();
	char *argv[] = { (char *)vault_bin(), "status", NULL };
	char *out = NULL;
	int was = vault_state, changed = 0;

	vault_state = VS_UNAVAILABLE;
	if (vault_run(argv, NULL, &out) >= 0 && out)
		vault_state = vault_parse_status(out, &vault_n);
	free(out);
	if (vault_state == VS_UNLOCKED) {
		/* Items may have been added from another app (Gallery). */
		if (vault_list_state != VS_UNLOCKED || vault_list_n != vault_n) {
			vault_reload();
			changed = 1;
		}
	} else {
		if (was == VS_UNLOCKED)
			vault_thumbs_unlink();
		nvent = 0;
		vault_list_state = -1;
		vault_list_n = -1;
	}
	return changed || vault_state != was;
}

static int vault_list_visible(void)
{
	return tab == TAB_VAULT && vault_state == VS_UNLOCKED &&
	       vault_list_state == VS_UNLOCKED;
}

/* Idle-loop maintenance while the vault tab shows. This is the only place
 * that spawns from the main loop; draw() never does. */
static int vault_tick(void)
{
	if (tab != TAB_VAULT || mode != M_LIST)
		return 0;
	if (vault_thumb_one())
		return 1;
	return vault_poll(0);
}

/* Fingerprint gate, when nova-fingerprint's daemon is up with at least one
 * template. Probed at most every VAULT_FP_MS and only from actions. A
 * missing binary (host preview) is simply "not enrolled". */
static int vault_fp_enrolled(void)
{
	if (vault_fp && now_ms() - vault_fp_at < VAULT_FP_MS)
		return vault_fp == 1;
	vault_fp_at = now_ms();
	vault_fp = -1;
	char *argv[] = { (char *)vault_fp_bin(), "status", NULL };
	char *out = NULL;
	if (vault_run(argv, NULL, &out) == 0 && out && !strncmp(out, "READY", 5)) {
		int n = -1;
		if (sscanf(out, "READY enrolled=%d", &n) == 1 && n > 0)
			vault_fp = 1;
	}
	free(out);
	return vault_fp == 1;
}

/* Wait for a finger; a tap cancels. 0 = match. */
static int vault_fingerprint_verify(void)
{
	char *argv[] = { (char *)vault_fp_bin(), "verify", "--timeout", "15000", NULL };
	char *out = NULL;
	int rc = vault_run_busy(argv, NULL, &out,
				"Chạm ngón tay lên cảm biến…", "Chạm để huỷ", 1);
	free(out);
	return rc;
}

static void vault_cont_done(void)
{
	void (*c)(void) = vault_cont;
	vault_cont = NULL;
	if (c)
		c();
}

/* Passcode entry for a LOCKED vault: the lock-screen PIN on the number
 * page of the shared keyboard, sent to `unlock` on its stdin. The pending
 * continuation resumes once the vault is open. */
static void vault_start_pin(void (*cont)(void))
{
	vault_cont = cont;
	snprintf(inp_title, sizeof(inp_title), "Nhập mật mã màn hình");
	inp_text[0] = 0;
	kb_page = 1;
	kb_shift = 0;
	kb_clip_open = 0;
	inp_action = CTX_VAULT_PIN;
	mode = M_INPUT;
}

/* Leaving the passcode screen without opening the vault. */
static void vault_pin_cancel(void)
{
	vault_cont = NULL;
	kb_page = 0;
}

static void vault_pin_submit(void)
{
	char pin[16];
	char *argv[] = { (char *)vault_bin(), "unlock", NULL };
	char *out = NULL;

	snprintf(pin, sizeof(pin), "%s\n", inp_text);
	inp_text[0] = 0;
	int rc = vault_run_busy(argv, pin, &out, "Đang mở khoá…", NULL, 0);
	memset(pin, 0, sizeof(pin));
	free(out);
	if (rc == 0) {
		vault_pass = 1;
		kb_page = 0;
		mode = M_LIST;
		vault_list_state = -1;
		vault_poll(1);
		vault_cont_done();
		return;
	}
	if (rc == 4) {
		toast("Chưa có kho bảo mật");
		goto give_up;
	}
	if (rc == -1) {
		toast("Không chạy được nova-vault");
		goto give_up;
	}
	toast("Sai mật mã");
	return;
give_up:
	vault_pin_cancel();
	mode = M_LIST;
}

/* Gate every use of the vault. Two situations:
 *  - LOCKED: the master key is wrapped by the lock-screen PIN, so only the
 *    passcode can open it (`unlock` does the verification).
 *  - UNLOCKED: the decrypted key already lives in /run, so the vault is
 *    readable; a fingerprint, when enrolled, still asks for a finger before
 *    the app's list is shown (a miss falls back to the passcode, which is
 *    checked by `unlock` as well).
 * An UNLOCKED vault without fingerprints opens at once: it was opened behind
 * the lock screen and the gate is remembered until the app goes to the
 * background (vault_gate_forget). `cont` runs once the user is through.
 * need_unlock = 0 (entering the tab) leaves a LOCKED vault on its card. */
static void vault_gate(int need_unlock, void (*cont)(void))
{
	vault_cont = cont;
	vault_poll(1);
	if (vault_state == VS_INIT || vault_state == VS_UNAVAILABLE) {
		toast(vault_state == VS_INIT ? "Chưa có kho bảo mật" :
		      "Không chạy được nova-vault");
		vault_cont = NULL;
		return;
	}
	if (vault_state == VS_LOCKED) {
		if (need_unlock)
			vault_start_pin(cont);
		return;
	}
	if (!vault_pass && vault_fp_enrolled()) {
		int rc = vault_fingerprint_verify();
		if (rc == 0) {
			vault_pass = 1;
			vault_cont_done();
			return;
		}
		if (rc == VAULT_CANCELLED)
			return;	/* tap dismissed the scan: stay put */
		/* no match / timeout / provider gone: ask for the passcode */
		vault_start_pin(cont);
		return;
	}
	vault_pass = 1;
	vault_cont_done();
}

/* Called when the app hands the screen to the shell: the next vault use
 * goes through the gate again. */
static void vault_gate_forget(void)
{
	vault_pass = 0;
}

/* ---------------- vault tab UI ---------------- */

/* File-type tile kind for a vault row, from the mime nova-vault records. */
static int vault_kind(const struct vent *e)
{
	if (!strncmp(e->mime, "image/", 6) || is_image(e->name))
		return 1;
	if (!strncmp(e->mime, "video/", 6) || is_video(e->name))
		return 3;
	if (!strncmp(e->mime, "audio/", 6) || is_audio(e->name))
		return 4;
	if (!strncmp(e->mime, "text/", 5) || is_text(e->name))
		return 2;
	return 5;
}

/* State card + its button; shared by the painter and the hit test. */
static void vault_card_geo(int *cx, int *cy, int *cw, int *ch, int *bw, int *bh)
{
	int top = list_top(), bot = list_bottom();

	*cw = W() - 2 * margin;
	*ch = dp(248);
	*cx = margin;
	*cy = top + (bot - top - *ch) / 2;
	if (*cy < top)
		*cy = top;
	*bw = *cw - 2 * dp(24);
	*bh = dp(48);
}

static void draw_vault_state(void)
{
	int cx, cy, cw, ch, bw, bh;
	const char *title = "Kho bảo mật";
	const char *sub = NULL;
	const char *btn = NULL;
	char cnt[64] = "";

	vault_card_geo(&cx, &cy, &cw, &ch, &bw, &bh);
	if (vault_state == VS_INIT) {
		title = "Chưa tạo kho bảo mật";
		sub = "Vào Cài đặt › Face ID & Mật mã để tạo kho";
	} else if (vault_state == VS_LOCKED) {
		title = "Kho bảo mật đang khoá";
		snprintf(cnt, sizeof(cnt), "%d mục được mã hoá", vault_n);
		sub = cnt;
		btn = "Mở khoá";
	} else if (vault_state == VS_UNLOCKED) {
		title = "Đang mở kho…";
	} else {
		title = "Không chạy được kho";
		sub = "nova-vault không có trên máy";
	}
	panel_fill(cx, cw, cy, cy + ch, dp(RAD_CARD), dp(RAD_CARD), NV_PANEL);
	lock_glyph(W() / 2, cy + dp(56), dp(44), NV_ACCENT);
	nv_text_center(cy + dp(94), 4, NV_TEXT, title);
	if (sub)
		nv_text_center(cy + dp(130), 3, NV_DIM,
			       trunc_name(sub, cw - dp(40), 3));
	if (btn) {
		int by = cy + ch - bh - dp(20);
		int bx = cx + dp(24);
		nv_rrect(bx, by, bw, bh, bh / 2, NV_ACCENT);
		int lw = nv_textw(4, btn);
		nv_text(bx + (bw - lw) / 2, vtext(by, bh, 4), 4, NV_ON_ACCENT, btn);
	}
}

/* Taps on the state card: only the LOCKED card has a button ("Mở khoá"). */
static int vault_card_tap(int x, int y)
{
	int cx, cy, cw, ch, bw, bh;

	if (vault_state != VS_LOCKED)
		return 0;
	vault_card_geo(&cx, &cy, &cw, &ch, &bw, &bh);
	int bx = cx + dp(24), by = cy + ch - bh - dp(20);
	if (x < bx || x >= bx + bw || y < by || y >= by + bh)
		return 0;
	vault_gate(1, NULL);
	return 1;
}

static void draw_vault_row(int i, int y)
{
	if (i < 0 || i >= nvent)
		return;
	struct vent *e = &vents[i];
	int x = margin, w = W() - 2 * margin, h = row_h();
	int ts = dp(TILE);
	int tx = x + dp(PAD_ROW);
	int ty = y + (h - ts) / 2;
	int kind = vault_kind(e);
	struct thumb *th = NULL;

	if (e->thumb_state == 1) {
		char tp[600];
		vault_thumb_path(e->id, tp, sizeof(tp));
		th = thumb_for(tp, 1);
	}
	if (th)
		draw_thumb_cover(th, tx, ty, ts);
	else
		type_tile(kind, tx, ty, ts);
	/* Every row is sealed: a padlock badge, like a PIN-protected file. */
	lock_glyph(tx + ts - dp(9), ty + ts - dp(9), dp(18), NV_ACCENT);
	int lx = tx + ts + dp(PAD_ROW);
	int rw = x + w - dp(PAD_ROW) - lx;
	int ny = y + (h - (16 * 4 + dp(4) + 16 * 3)) / 2;
	nv_text(lx, ny, 4, NV_TEXT, trunc_name(e->name, rw, 4));
	char meta[128], hz[32], ts2[48];
	human_size(e->size, hz, sizeof(hz));
	fmt_when(e->mtime, ts2, sizeof(ts2));
	snprintf(meta, sizeof(meta), "%s · %s", hz, ts2);
	nv_text(lx, ny + 16 * 4 + dp(4), 3, NV_DIM, trunc_name(meta, rw, 3));
}

/* Context-menu action on a vault row: bring the item back to the Files
 * folder, or delete it from the vault. cwd keeps the last folder browsed in
 * the Files tab while the vault tab is open, so "Xuất ra đây" lands there. */
static void vault_row_action(int id, int i)
{
	if (i < 0 || i >= nvent)
		return;
	struct vent *e = &vents[i];
	int rc;

	if (id == CTX_VAULT_EXTRACT) {
		char dest[900];

		unique_dest_path(cwd, e->name, 0, dest, sizeof(dest));
		char *argv[] = { (char *)vault_bin(), "extract", e->id, dest, NULL };
		rc = vault_run_busy(argv, NULL, NULL, "Đang giải mã…", e->name, 0);
		if (rc != 0) {
			toast(rc == 3 ? "Kho đang khoá" : "Không xuất được tệp");
			vault_poll(1);
			return;
		}
		vault_list_state = -1;
		vault_poll(1);
		/* Show the restored file where the user can find it. */
		tab = TAB_FILES;
		scroll_px = 0;
		load_dir();
		toast("Đã xuất %s ra %s", e->name, trunc_name(cwd, dp(150), 3));
	} else if (id == CTX_VAULT_REMOVE) {
		char *argv[] = { (char *)vault_bin(), "remove", e->id, NULL };
		rc = vault_run_busy(argv, NULL, NULL, "Đang xoá…", e->name, 0);
		vault_list_state = -1;
		vault_poll(1);
		if (rc == 0)
			toast("Đã xoá %s khỏi kho", e->name);
		else
			toast(rc == 3 ? "Kho đang khoá" : "Không xoá được");
	}
}

static void ctx_action(int id)
{
	/* Long-press menu acts on the pressed row only, so drop any active
	 * multi-selection before running a single-item operation. */
	if (sel_mode)
		sel_exit();
	char path[640];
	ent_full(ctx_sel, path, sizeof(path));
	mode = M_LIST;
	switch (id) {
	case CTX_MOVE:
		pick_open(CTX_MOVE, cwd);
		break;
	case CTX_RENAME:
		if (ctx_sel >= 0)
			snprintf(inp_text, sizeof(inp_text), "%s", ents[vis[ctx_sel]].name);
		snprintf(inp_title, sizeof(inp_title), "Đổi tên");
		inp_action = CTX_RENAME;
		mode = M_INPUT;
		break;
	case CTX_DELETE:
		inp_action = CTX_DELETE;
		mode = M_CONFIRM;
		break;
	case CTX_COPY:
		if (nv_clip_add_file(path) == 0)
			toast("Đã sao chép %s", base_name(path));
		else
			toast("Sao chép thất bại");
		break;
	case CTX_PASTE:
		/* Direct paste into the folder currently open. Move still uses the
		 * destination picker; Paste is one tap like Android/Windows. */
		paste_clipboard_to(cwd);
		load_dir();
		break;
	case CTX_NEWDIR:
		snprintf(inp_title, sizeof(inp_title), "Thư mục mới");
		inp_text[0] = 0;
		inp_action = CTX_NEWDIR;
		mode = M_INPUT;
		break;
	case CTX_TOGGLE_HIDDEN:
		show_hidden = !show_hidden;
		state_set_int(HID_FILE, show_hidden);
		load_dir();
		toast(show_hidden ? "Đang hiện tệp ẩn" : "Đang ẩn tệp ẩn");
		break;
	case CTX_FAV:
		favorite_toggle(path);
		toast("Đã cập nhật yêu thích");
		break;
	case CTX_ZIP:
		archive_compress(path, ents[vis[ctx_sel]].name, 0);
		break;
	case CTX_TARGZ:
		archive_compress(path, ents[vis[ctx_sel]].name, 1);
		break;
	case CTX_UNZIP:
		archive_extract(path, ents[vis[ctx_sel]].name);
		break;
	case CTX_HIDE: {
		const char *nm = ents[vis[ctx_sel]].name;
		char nn[300], dst[700];
		if (nm[0] == '.')
			snprintf(nn, sizeof(nn), "%s", nm + 1);
		else
			snprintf(nn, sizeof(nn), ".%s", nm);
		path_join(dst, sizeof(dst), cwd, nn);
		toast(rename(path, dst) == 0 ?
		      (nm[0] == '.' ? "Đã hiện tệp" : "Đã ẩn tệp") :
		      "Thao tác thất bại");
		load_dir();
		break;
	}
	case CTX_PIN:
		snprintf(inp_title, sizeof(inp_title), "%s",
			 has_pin_entry(path) ? "Nhập mã PIN để gỡ" : "Đặt mã PIN");
		inp_text[0] = 0;
		inp_action = has_pin_entry(path) ? CTX_UNPIN : CTX_SETPIN;
		mode = M_INPUT;
		break;
	case CTX_INFO:
		if (ctx_sel >= 0) {
			struct ent *e = &ents[vis[ctx_sel]];
			snprintf(info_name, sizeof(info_name), "%s", e->name);
			info_size = e->size;
			info_mtime = e->mtime;
			info_isdir = e->isdir;
			mode = M_INFO;
		}
		break;
	case CTX_VAULT:
		/* Encrypt one file into the vault (gate first, then `add`). */
		if (!ctx_vault && ctx_sel >= 0)
			vault_encrypt_one(path);
		break;
	case CTX_VAULT_EXTRACT:
	case CTX_VAULT_REMOVE:
		if (ctx_vault && ctx_sel >= 0 && ctx_sel < nvent)
			vault_row_action(id, ctx_sel);
		break;
	}
}

static void input_confirm(void)
{
	char path[640], dst[700];
	ent_full(ctx_sel, path, sizeof(path));
	if (inp_action == CTX_VAULT_PIN) {
		/* Passcode for a locked vault: `unlock` verifies it itself and the
		 * pending continuation resumes once the vault is open. */
		vault_pin_submit();
		return;
	}
	if (inp_action == CTX_RENAME) {
		char newp[700];
		path_join(newp, sizeof(newp), cwd, inp_text);
		toast(rename(path, newp) == 0 ? "Đã đổi tên" : "Đổi tên thất bại");
	} else if (inp_action == CTX_NEWDIR) {
		if (!inp_text[0] || strchr(inp_text, '/')) {
			toast("Tên thư mục không hợp lệ");
			return;	/* stay in the input screen to fix the name */
		}
		char newp[700];
		path_join(newp, sizeof(newp), cwd, inp_text);
		if (mkdir(newp, 0755) != 0) {
			toast(errno == EEXIST ? "Thư mục đã tồn tại" :
						"Tạo thư mục thất bại");
			return;
		}
		toast("Đã tạo thư mục");
	} else if (inp_action == CTX_SETPIN) {
		size_t l = strlen(inp_text);
		if (l < 4 || l > 12) {
			toast("PIN cần từ 4 đến 12 ký tự");
			return;
		}
		int idx = pin_index(path);
		if (idx < 0) {
			if (npins >= MAX_PINS) {
				toast("Hết chỗ lưu PIN");
				return;
			}
			idx = npins++;
		}
		snprintf(pin_paths[idx], 512, "%s", path);
		pin_hashes[idx] = pin_hash_of(path, inp_text);
		pin_save_all();
		toast("Đã đặt mã PIN");
	} else if (inp_action == CTX_UNPIN) {
		int idx = pin_index(path);
		if (idx >= 0 && pin_hashes[idx] == pin_hash_of(path, inp_text)) {
			for (int j = idx; j < npins - 1; j++) {
				memcpy(pin_paths[j], pin_paths[j + 1], 512);
				pin_hashes[j] = pin_hashes[j + 1];
			}
			npins--;
			pin_save_all();
			toast("Đã gỡ mã PIN");
		} else {
			toast("Sai mã PIN");
			return;
		}
	} else if (inp_action == CTX_UNLOCK) {
		snprintf(path, sizeof(path), "%s", unlock_path);
		int idx = pin_index(path);
		if (idx >= 0 && pin_hashes[idx] == pin_hash_of(path, inp_text)) {
			if (npin_exempt < 16)
				snprintf(pin_exempt[npin_exempt++], 512, "%s", path);
			mode = M_LIST;
			open_path(path);
			return;
		}
		toast("Sai mã PIN");
		return;
	}
	mode = M_LIST;
	load_dir();
}

/* Keep favorite/recent entries aligned when a selected item is deleted. */
static void state_path_removed(const char *p)
{
	for (int i = nfav - 1; i >= 0; i--) {
		if (!strcmp(fav_paths[i], p)) {
			for (int j = i; j < nfav - 1; j++)
				memcpy(fav_paths[j], fav_paths[j + 1], 512);
			nfav--;
		}
	}
	for (int i = nrec - 1; i >= 0; i--) {
		if (!strcmp(rec_paths[i], p)) {
			for (int j = i; j < nrec - 1; j++)
				memcpy(rec_paths[j], rec_paths[j + 1], 512);
			nrec--;
		}
	}
	state_write_lines(FAV_FILE, fav_paths, nfav);
	state_write_lines(REC_FILE, rec_paths, nrec);
}

static void confirm_ok(void)
{
	if (inp_action == CTX_DELETE && sel_mode) {
		int rows[MAX_ENT];
		int n = sel_selected_rows(rows, MAX_ENT);
		int ok = 0, fail = 0;
		/* Reverse order: on Favorites/Recent the list shifts as items
		 * are removed, so lower indices stay valid. */
		for (int k = n - 1; k >= 0; k--) {
			char p[768];
			if (!row_full_path(rows[k], p, sizeof(p)))
				continue;
			if (rm_path(p) == 0) {
				ok++;
				state_path_removed(p);
			} else {
				fail++;
			}
		}
		sel_exit();
		mode = M_LIST;
		load_dir();
		if (ok && fail)
			toast("Đã xoá %d mục, %d lỗi", ok, fail);
		else if (ok)
			toast("Đã xoá %d mục", ok);
		else
			toast("Xoá thất bại");
		return;
	}
	char path[640];
	ent_full(ctx_sel, path, sizeof(path));
	if (inp_action == CTX_DELETE)
		toast(rm_path(path) == 0 ? "Đã xoá" : "Xoá thất bại");
	mode = M_LIST;
	load_dir();
}

/* Directory used as the destination of batch-created archives and as the
 * starting folder of the batch move picker. */
static void sel_dest_dir(char *out, size_t n)
{
	if (tab == TAB_FILES || tab == TAB_DL) {
		snprintf(out, n, "%s", cwd);
		return;
	}
	int total = list_count();
	for (int i = 0; i < total; i++) {
		if (!sel_flags[i])
			continue;
		char p[768];
		if (!row_full_path(i, p, sizeof(p)))
			continue;
		path_parent(p, out, n);
		return;
	}
	snprintf(out, n, "%s", cwd);
}

static void sel_batch_copy(void)
{
	int rows[MAX_ENT];
	int n = sel_selected_rows(rows, MAX_ENT);
	if (!n) {
		toast("Chưa chọn mục nào");
		return;
	}
	char *blob = malloc((size_t)n * 768);
	const char **ptrs = calloc((size_t)n, sizeof(*ptrs));
	if (!blob || !ptrs) {
		free(blob);
		free(ptrs);
		toast("Hết bộ nhớ");
		return;
	}
	int kept = 0;
	for (int i = 0; i < n; i++) {
		char *slot = blob + (size_t)i * 768;
		if (row_full_path(rows[i], slot, 768))
			ptrs[kept++] = slot;
	}
	int rc = kept ? nv_clip_add_files(ptrs, kept) : -1;
	free(blob);
	free(ptrs);
	if (rc == 0)
		toast("Đã sao chép %d mục", kept);
	else
		toast("Sao chép thất bại");
}

static void sel_batch_delete(void)
{
	if (!sel_count) {
		toast("Chưa chọn mục nào");
		return;
	}
	inp_action = CTX_DELETE;
	mode = M_CONFIRM;
}


/* ---------------- text editor ---------------- */

static char edit_path[640];
static char *edit_buf;
static size_t edit_len, edit_cap, edit_cur;
static int edit_scroll;
static int edit_dirty;

static void edit_line_bounds(int lineidx, size_t *start, size_t *end)
{
	size_t i = 0;
	int line = 0;
	while (line < lineidx && i < edit_len) {
		if (edit_buf[i] == '\n')
			line++;
		i++;
	}
	*start = i;
	while (i < edit_len && edit_buf[i] != '\n')
		i++;
	*end = i;
}

static int edit_line_count(void)
{
	int n = 1;
	for (size_t i = 0; i < edit_len; i++)
		if (edit_buf[i] == '\n')
			n++;
	return n;
}

static void open_editor(const char *name)
{
	char p[768];
	path_join(p, sizeof(p), cwd, name);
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
		toast("Tệp quá lớn để sửa");
		return;
	}
	free(edit_buf);
	edit_buf = malloc((size_t)sz + 2);
	if (!edit_buf) {
		fclose(f);
		toast("Hết bộ nhớ");
		return;
	}
	edit_len = fread(edit_buf, 1, (size_t)sz, f);
	fclose(f);
	edit_buf[edit_len] = 0;
	edit_cap = edit_len + 1;
	for (size_t i = 0; i < edit_len; i++)
		if (edit_buf[i] == '\r' || edit_buf[i] == '\t')
			edit_buf[i] = ' ';
	snprintf(edit_path, sizeof(edit_path), "%s", p);
	edit_cur = 0;
	edit_scroll = 0;
	edit_dirty = 0;
	mode = M_EDIT;
	recent_add(p);
}

static void edit_close(void)
{
	free(edit_buf);
	edit_buf = NULL;
	edit_len = edit_cap = edit_cur = 0;
	edit_dirty = 0;
	mode = M_LIST;
	load_dir();
}

static void edit_save(void)
{
	FILE *f = fopen(edit_path, "wb");
	if (!f) {
		toast("Lưu thất bại");
		return;
	}
	fwrite(edit_buf, 1, edit_len, f);
	fclose(f);
	edit_dirty = 0;
	toast("Đã lưu");
}

/* Editor action row above the shared keyboard: Huỷ / Sao chép / Dán / Lưu.
 * Sao chép copies the whole document to the OS clipboard; Dán inserts the
 * newest text entry at the caret. */
static void edit_btns(int *by, int *bw, int *bh)
{
	kb_layout(kb_page, dp(24), 1, &kb_g);
	*by = kb_g.y - dp(56);
	*bh = dp(46);
	*bw = (W() - 2 * margin - 3 * dp(8)) / 4;
}

static int edit_btn_x(int i, int bw)
{
	return margin + i * (bw + dp(8));
}

static void edit_insert_text(const char *s, size_t n)
{
	if (!edit_buf || !n)
		return;
	const size_t maxcap = (1u << 20) + 2;
	size_t need = edit_len + n + 1;	/* +1 for the terminating NUL */
	if (need > maxcap) {
		if (edit_len + 1 >= maxcap)
			return;
		n = maxcap - 1 - edit_len;
		need = maxcap;
	}
	if (need > edit_cap) {
		size_t nc = edit_cap ? edit_cap : 8192;
		while (nc < need)
			nc *= 2;
		if (nc > maxcap)
			nc = maxcap;
		char *nb = realloc(edit_buf, nc);
		if (!nb)
			return;
		edit_buf = nb;
		edit_cap = nc;
	}
	memmove(edit_buf + edit_cur + n, edit_buf + edit_cur,
		edit_len - edit_cur + 1);
	memcpy(edit_buf + edit_cur, s, n);
	edit_len += n;
	edit_cur += n;
	edit_dirty = 1;
}

/* Paste the newest clipboard text at the caret (CRLF normalised, tabs to
 * spaces like the file loader). */
static void edit_paste(void)
{
	size_t cap = NV_CLIP_TEXT_MAX + 1;
	char *raw = malloc(cap);
	if (!raw)
		return;
	if (!nv_clip_latest_text(raw, cap) || !raw[0]) {
		free(raw);
		toast("Bảng nhớ trống");
		return;
	}
	char *clean = malloc(cap);
	if (!clean) {
		free(raw);
		return;
	}
	size_t o = 0;
	for (size_t i = 0; raw[i]; i++) {
		char c = raw[i];
		if (c == '\r')
			continue;	/* \n follows in CRLF */
		clean[o++] = c == '\t' ? ' ' : c;
	}
	clean[o] = 0;
	edit_insert_text(clean, o);
	free(raw);
	free(clean);
	toast("Đã dán");
}

static void draw_edit(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	char tb[300];
	snprintf(tb, sizeof(tb), "%s%s", base_name(edit_path),
		 edit_dirty ? " *" : "");
	app_bar(tb, 1);

	int by, bw, bh;
	edit_btns(&by, &bw, &bh);
	int ty = top_h() + dp(8), lh = dp(20);
	int th = by - dp(12) - ty;
	int nlines = edit_line_count();
	int maxs = nlines * lh - th;
	if (maxs < 0)
		maxs = 0;
	if (edit_scroll > maxs)
		edit_scroll = maxs;
	if (edit_scroll < 0)
		edit_scroll = 0;

	size_t off = 0;
	int lineidx = 0;
	size_t cur_line_start = 0;
	int cur_line = 0;
	while (off < edit_len || (lineidx == 0 && edit_len == 0)) {
		size_t start = off, end = off;
		while (end < edit_len && edit_buf[end] != '\n')
			end++;
		if (edit_cur >= start && edit_cur <= end) {
			cur_line = lineidx;
			cur_line_start = start;
		}
		int y = ty + lineidx * lh - edit_scroll;
		if (y + lh > ty && y < ty + th) {
			size_t ll = end - start;
			char *tmp = malloc(ll + 1);
			if (tmp) {
				memcpy(tmp, edit_buf + start, ll);
				tmp[ll] = 0;
				nv_text(margin, vtext(y, lh, 3), 3, NV_TEXT,
					trunc_name(tmp, W() - 2 * margin, 3));
				free(tmp);
			}
		}
		off = end + 1;
		lineidx++;
		if (end >= edit_len)
			break;
	}
	/* caret */
	{
		int y = ty + cur_line * lh - edit_scroll;
		if (y + lh > ty && y < ty + th) {
			size_t pl = edit_cur - cur_line_start;
			char tmp[1025];
			if (pl > 1024)
				pl = 1024;
			memcpy(tmp, edit_buf + cur_line_start, pl);
			tmp[pl] = 0;
			int cx = margin + nv_textw(3, tmp);
			if (cx > W() - margin - dp(4))
				cx = W() - margin - dp(4);
			nv_fill(cx, vtext(y, lh, 3), dp(1) > 0 ? dp(1) : 1, 48,
				NV_ACCENT);
		}
	}

	{
		static const char *labels[4] = { "Huỷ", "Sao chép", "Dán", "Lưu" };
		for (int i = 0; i < 4; i++) {
			int bx = edit_btn_x(i, bw);
			uint32_t bg = i == 3 ? NV_ACCENT : NV_PANEL2;
			uint32_t fg = i == 3 ? NV_ON_ACCENT : NV_TEXT;
			int sz = nv_textw(3, labels[i]) > bw - dp(16) ? 2 : 3;
			nv_rrect(bx, by, bw, bh, bh / 2, bg);
			int lw = nv_textw(sz, labels[i]);
			nv_text(bx + (bw - lw) / 2, vtext(by, bh, sz), sz, fg,
				labels[i]);
		}
	}

	if (kb_clip_open) {
		kb_clip_draw(&kb_g, kb_clip_offset);
	} else {
		nv_fill(0, kb_g.y, W(), kb_g.h, NV_BG);
		kb_draw_toolbar(&kb_g, NULL);
		kb_draw(&kb_g, kb_page, kb_shift, 0, NULL);
	}
}

static void edit_insert(int ch)
{
	if (edit_len + 1 >= edit_cap) {
		size_t nc = edit_cap ? edit_cap * 2 : 8192;
		if (nc > (1u << 20) + 2)
			nc = (1u << 20) + 2;
		if (nc <= edit_len + 1)
			return;
		char *nb = realloc(edit_buf, nc);
		if (!nb)
			return;
		edit_buf = nb;
		edit_cap = nc;
	}
	memmove(edit_buf + edit_cur + 1, edit_buf + edit_cur,
		edit_len - edit_cur + 1);
	edit_buf[edit_cur] = (char)ch;
	edit_len++;
	edit_cur++;
	edit_dirty = 1;
}

static void edit_backspace(void)
{
	if (!edit_cur)
		return;
	size_t n = edit_cur - 1;
	while (n > 0 && ((unsigned char)edit_buf[n] & 0xC0) == 0x80)
		n--;
	memmove(edit_buf + n, edit_buf + edit_cur, edit_len - edit_cur + 1);
	edit_len -= edit_cur - n;
	edit_cur = n;
	edit_dirty = 1;
}

static void edit_key(const struct kb_key *k)
{
	if (!k || !edit_buf)
		return;
	if (k->code == K_CHAR) {
		char c = k->label[0];
		if (c >= 'a' && c <= 'z' && kb_shift) {
			c -= 32;
			kb_shift = 0;
		}
		edit_insert((unsigned char)c);
	} else if (k->code == K_SHIFT) {
		kb_shift = !kb_shift;
	} else if (k->code == K_BACK) {
		edit_backspace();
	} else if (k->code == K_PAGE) {
		kb_page = !kb_page;
	} else if (k->code == K_SPACE) {
		edit_insert(' ');
	} else if (k->code == K_ENTER) {
		edit_insert('\n');
	}
}

static void input_key(const struct kb_key *k)
{
	if (!k)
		return;
	if (k->code == K_CHAR) {
		char c = k->label[0];
		if (c >= 'a' && c <= 'z' && kb_shift) {
			c -= 32;
			kb_shift = 0;	/* one-shot shift, like the browser */
		}
		size_t n = strlen(inp_text);
		if (n + 1 < sizeof(inp_text)) {
			inp_text[n] = c;
			inp_text[n + 1] = 0;
		}
	} else if (k->code == K_SHIFT) {
		kb_shift = !kb_shift;
	} else if (k->code == K_BACK) {
		size_t n = strlen(inp_text);
		if (n) {
			do {
				n--;
			} while (n && ((unsigned char)inp_text[n] & 0xC0) == 0x80);
			inp_text[n] = 0;
		}
	} else if (k->code == K_PAGE) {
		kb_page = !kb_page;
	} else if (k->code == K_SPACE) {
		size_t n = strlen(inp_text);
		if (n + 1 < sizeof(inp_text)) {
			inp_text[n] = ' ';
			inp_text[n + 1] = 0;
		}
	} else if (k->code == K_ENTER) {
		input_confirm();
	}
}

/* Paste the newest clipboard text into the single-line input (newlines
 * become spaces; truncated to the field). */
static void input_paste(void)
{
	static char buf[1024];
	if (!nv_clip_latest_text(buf, sizeof(buf)) || !buf[0]) {
		toast("Bảng nhớ trống");
		return;
	}
	for (char *p = buf; *p; p++)
		if (*p == '\n' || *p == '\r' || *p == '\t')
			*p = ' ';
	size_t n = strlen(inp_text);
	size_t room = sizeof(inp_text) - 1 - n;
	size_t add = strlen(buf) < room ? strlen(buf) : room;
	memcpy(inp_text + n, buf, add);
	inp_text[n + add] = 0;
	toast("Đã dán");
}

static void draw_input(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	int y = sbh + dp(10);
	int x = margin, w = W() - 2 * margin;
	nv_text(x, y, 3, NV_TEXT, inp_title);
	y += dp(44);
	nv_rrect(x, y, w, dp(52), dp(12), NV_PANEL);
	int tw = nv_textw(3, inp_text);
	while (tw > w - dp(40) && strlen(inp_text) > 1) {
		memmove(inp_text, inp_text + 1, strlen(inp_text));
		tw = nv_textw(2, inp_text);
	}
	nv_text(x + dp(14), y + dp(18), 3, NV_TEXT, inp_text);
	nv_fill(x + dp(14) + tw + dp(2), y + dp(18), dp(2), dp(16), NV_ACCENT);
	int by = y + dp(64);
	int bw = (w - 2 * dp(8)) / 3;
	{
		static const char *labels[3] = { "Huỷ", "Dán", "Đồng ý" };
		for (int i = 0; i < 3; i++) {
			int bx = x + i * (bw + dp(8));
			uint32_t bg = i == 2 ? NV_ACCENT : NV_PANEL2;
			uint32_t fg = i == 2 ? NV_ON_ACCENT : NV_TEXT;
			nv_rrect(bx, by, bw, dp(46), dp(23), bg);
			int lw = nv_textw(3, labels[i]);
			nv_text(bx + (bw - lw) / 2, by + dp(15), 3, fg, labels[i]);
		}
	}

	kb_layout(kb_page, dp(24), 1, &kb_g);
	if (kb_clip_open) {
		kb_clip_draw(&kb_g, kb_clip_offset);
	} else {
		nv_fill(0, kb_g.y, W(), kb_g.h, NV_BG);
		kb_draw_toolbar(&kb_g, NULL);
		kb_draw(&kb_g, kb_page, kb_shift, 0, NULL);
	}
}

static void draw_confirm(void)
{
	draw_list();
	int w = W() - 2 * dp(30), h = dp(190);
	int x = dp(30), y = (H() - h) / 2;
	nv_rrect(x, y, w, h, dp(16), NV_PANEL);
	nv_rrect_outline(x, y, w, h, dp(16), 1, NV_PANEL2);
	char msg[300];
	if (sel_mode) {
		snprintf(msg, sizeof(msg), "Xoá %d mục?", sel_count);
	} else {
		char path[640];
		ent_full(ctx_sel, path, sizeof(path));
		snprintf(msg, sizeof(msg), "Xoá %s?", base_name(path));
	}
	nv_text(x + dp(20), y + dp(22), 3, NV_TEXT, trunc_name(msg, w - dp(40), 3));
	nv_text(x + dp(20), y + dp(66), 1, NV_FAINT, "Không thể hoàn tác");
	int bw = (w - dp(52)) / 2, bh = dp(46), by = y + h - bh - dp(18);
	nv_rrect(x + dp(18), by, bw, bh, bh / 2, NV_PANEL2);
	int lw = nv_textw(3, "Huỷ");
	nv_text(x + dp(18) + (bw - lw) / 2, by + dp(15), 3, NV_TEXT, "Huỷ");
	nv_rrect(x + dp(34) + bw, by, bw, bh, bh / 2, NV_DANGER);
	lw = nv_textw(3, "Xoá");
	nv_text(x + dp(34) + bw + (bw - lw) / 2, by + dp(15), 3, NV_ON_ACCENT, "Xoá");
}

static void draw(void)
{
	switch (mode) {
	case M_TEXT: draw_text(); break;
	case M_IMAGE: draw_image(); break;
	case M_INFO: draw_info(); break;
	case M_INSTALL: draw_install(); break;
	case M_CTX: draw_ctx(); break;
	case M_MENU: draw_menu_more(); break;
	case M_PICK: draw_pick(); break;
	case M_EDIT: draw_edit(); break;
	case M_INPUT: draw_input(); break;
	case M_CONFIRM: draw_confirm(); break;
	default: draw_list(); break;
	}
	draw_toast();
	/* Last, so the app bars (which fill from y=0) cannot hide it. */
	draw_status();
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
	int i = x / (W() / 6);
	return i < 0 || i > 5 ? -1 : i;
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
	int tw = nv_textw(3, sort_label());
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
	/* Re-acquiring the display can lose a race with the app exiting
	 * (a browser app's shutdown is slow and its processes may linger on
	 * the DRM node); retry for a while instead of drawing into a dead
	 * framebuffer, and give up cleanly if it never comes back. */
	for (int i = 0; i < 60; i++) {
		if (nv_ui_init() == 0)
			return 0;
		usleep(250 * 1000);
	}
	return -1;
}

/* System handoff (top-edge Control Center, bottom swipe Home, or bottom
 * swipe-and-hold Recents): release the display and SIGSTOP ourselves so the
 * shell can show the destination while this process (and the whole Files UI
 * state: folder, editor buffer, dialog) stays alive and is resumed in place
 * from the launcher, Recents card or when Control Center closes. */
static void suspend_app(const char *dest)
{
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
	vault_gate_forget();
	draw();
}

static void play_external(const char *bin, const char *path)
{
	if (access(bin, X_OK) != 0) {
		toast("Chưa hỗ trợ phát tệp này");
		return;
	}
	/* Vault copies live in the RAM run directory: they are not a path the
	 * Recents list could reopen later. */
	{
		char rd[512];
		vault_run_dir(rd, sizeof(rd));
		if (strncmp(path, rd, strlen(rd)))
			recent_add(path);
	}
	nv_ui_release();
	pid_t p = fork();
	if (p == 0) {
		execl(bin, bin, path, (char *)NULL);
		_exit(127);
	}
	if (p > 0) {
		int st = 0;
		pid_t r;
		for (;;) {
			do {
				r = waitpid(p, &st, WUNTRACED);
			} while (r < 0 && errno == EINTR);
			if (r == p && WIFSTOPPED(st)) {
				/* The player handed the screen to the shell (Control
				 * Center / Home / Recents) and suspended itself. Read the
				 * destination it wrote and mirror the same handoff so the
				 * shell wakes; suspend Files too: the player's process,
				 * media session and Files state all stay alive. When the
				 * shell resumes Files (CC close / app reopen) we continue
				 * the same player process. */
				char dest[16] = "control";
				FILE *pf = fopen("/opt/state/after_app", "r");
				if (pf) {
					char line[16] = "";
					if (fgets(line, sizeof(line), pf)) {
						char *nl = strchr(line, '\n');
						if (nl) *nl = 0;
						if (!strcmp(line, "home") ||
						    !strcmp(line, "recents") ||
						    !strcmp(line, "control"))
							snprintf(dest, sizeof(dest), "%s", line);
					}
					fclose(pf);
				}
				write_after_app(dest);
				sync();
				raise(SIGSTOP);
				kill(p, SIGCONT);
				continue;
			}
			break;
		}
	}
	/* A player that exited after writing a handoff destination (Control
	 * Center / Recents) leaves that file for the shell; exit Files without
	 * clearing it or stealing the display back. */
	{
		char nx[16] = "";
		FILE *f = fopen("/opt/state/after_app", "r");
		if (f) {
			if (fgets(nx, sizeof(nx), f)) {
				char *nl = strchr(nx, '\n');
				if (nl)
					*nl = 0;
			}
			fclose(f);
		}
		if (!strcmp(nx, "control") || !strcmp(nx, "recents") ||
		    !strcmp(nx, "home")) {
			running = 0;
			return;
		}
	}
	unlink("/opt/state/after_app");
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
	vault_gate_forget();
	load_dir();
}

static void activate_ent(int i)
{
	struct ent *e = &ents[vis[i]];
	char full[768];
	path_join(full, sizeof(full), cwd, e->name);
	if (has_pin(full)) {
		start_unlock(full);
		return;
	}
	if (e->isdir) {
		push_dir(e->name);
		return;
	}
	snprintf(img_name, sizeof(img_name), "%s", e->name);
	if (is_image(e->name)) {
		open_image(e->name);
		return;
	}
	if (is_audio(e->name)) {
		play_external("/usr/bin/nova-music-player", full);
		return;
	}
	if (is_video(e->name)) {
		play_external("/usr/bin/nova-video", full);
		return;
	}
	if (is_text(e->name) && e->size <= 1024 * 1024) {
		open_editor(e->name);
		return;
	}
	if (ends_ci(e->name, ".vqg")) {
		snprintf(inst_name, sizeof(inst_name), "%s", e->name);
		path_join(inst_path, sizeof(inst_path), cwd, e->name);
		inst_meta_reset(e);
		mode = M_INSTALL;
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
	if (has_pin(p)) {
		start_unlock(p);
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

/* ---------------- vault actions (gate → encrypt / open) ---------------- */

#define VAULT_BATCH_MAX 64
static char vault_queue[VAULT_BATCH_MAX][768];
static int vault_queue_n;

/* Run after the gate passed: `nova-vault add <file>` for every path in the
 * queue. The vault deletes each source once sealed; the matching Files PIN,
 * favorite and recent entries go with it. */
static void vault_do_encrypt(void)
{
	int n = vault_queue_n;
	int ok = 0, fail = 0, stop = 0;
	char single[256] = "";

	vault_queue_n = 0;
	if (n <= 0)
		return;
	mode = M_LIST;
	for (int i = 0; i < n && !stop; i++) {
		const char *p = vault_queue[i];
		char *argv[] = { (char *)vault_bin(), "add", (char *)p, NULL };
		char *out = NULL;
		int rc = vault_run_busy(argv, NULL, &out, "Đang mã hoá…",
					base_name(p), 0);

		if (rc == 0) {
			ok++;
			pin_forget(p);
			state_path_removed(p);
			if (n == 1)
				snprintf(single, sizeof(single), "%s", base_name(p));
		} else {
			fail++;
			/* no binary / vault locked meanwhile: the rest fails too */
			if (rc == -1 || rc == 3)
				stop = 1;
		}
		free(out);
	}
	sel_exit();
	vault_list_state = -1;
	vault_status_at = -1000000;
	vault_poll(1);
	load_dir();
	if (ok && fail)
		toast("Đã mã hoá %d tệp, %d lỗi", ok, fail);
	else if (ok && n == 1 && single[0])
		toast("Đã mã hoá %s vào kho", single);
	else if (ok)
		toast("Đã mã hoá %d tệp vào kho", ok);
	else
		toast("Mã hoá thất bại");
}

/* Single file from the context menu. */
static void vault_encrypt_one(const char *path)
{
	struct stat st;

	if (!path || !*path)
		return;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
		toast("Chỉ mã hoá được tệp");
		return;
	}
	vault_queue_n = 0;
	snprintf(vault_queue[0], sizeof(vault_queue[0]), "%s", path);
	vault_queue_n = 1;
	vault_list_state = -1;
	vault_gate(1, vault_do_encrypt);
}

/* Multi-select action: every selected regular file goes into the vault. */
static void sel_batch_encrypt(void)
{
	int rows[MAX_ENT];
	int n = sel_selected_rows(rows, MAX_ENT);
	int dirs = 0;

	vault_queue_n = 0;
	for (int k = 0; k < n && vault_queue_n < VAULT_BATCH_MAX; k++) {
		char p[768];
		struct stat st;

		if (!row_full_path(rows[k], p, sizeof(p)))
			continue;
		if (stat(p, &st) != 0)
			continue;
		if (!S_ISREG(st.st_mode)) {
			dirs++;
			continue;
		}
		snprintf(vault_queue[vault_queue_n++], sizeof(vault_queue[0]), "%s", p);
	}
	if (!vault_queue_n) {
		if (dirs)
			toast("Chỉ mã hoá được tệp, không phải thư mục");
		return;
	}
	vault_gate(1, vault_do_encrypt);
}

/* Tap on a vault row: decrypt a RAM copy (`nova-vault open`) and show it in
 * the matching viewer. The copy lives in /run until the vault is locked. */
static void vault_activate(int i)
{
	if (i < 0 || i >= nvent)
		return;
	struct vent *e = &vents[i];
	char *argv[] = { (char *)vault_bin(), "open", e->id, NULL };
	char *out = NULL;
	int rc = vault_run_busy(argv, NULL, &out, "Đang giải mã…", e->name, 0);

	if (rc != 0 || !out) {
		toast(rc == 3 ? "Kho đang khoá" : "Không mở được mục này");
		free(out);
		vault_list_state = -1;
		vault_poll(1);
		return;
	}
	char path[900];
	snprintf(path, sizeof(path), "%s", out);
	free(out);
	size_t l = strlen(path);
	while (l && (path[l - 1] == '\n' || path[l - 1] == '\r'))
		path[--l] = 0;
	if (l == 0 || path[0] != '/') {
		toast("Không mở được mục này");
		return;
	}
	int kind = vault_kind(e);
	if (kind == 1) {
		open_image_path(path, e->name, 0, 1);
		return;
	}
	if (kind == 2 && e->size <= 1024 * 1024) {
		open_text_path(path, e->name);
		return;
	}
	if (kind == 3) {
		play_external("/usr/bin/nova-video", path);
		return;
	}
	if (kind == 4) {
		play_external("/usr/bin/nova-music-player", path);
		return;
	}
	snprintf(info_name, sizeof(info_name), "%s", e->name);
	info_size = e->size;
	info_mtime = e->mtime;
	info_isdir = 0;
	mode = M_INFO;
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
		toast("NovaFiles 1.0 · QEAF ABI v9");
	}
}

/* ---------------- top-right menu (create / sort / hidden / FTP) -------- */

/* FTP is served by busybox tcpsvd+ftpd (anonymous, writable) rooted at the
 * same tree MTP exposes. It lives and dies with this app process. */
static pid_t ftp_pid = -1;
static int menu_page;	/* 0 = main rows, 1 = sort choices */

static const char *ftp_root(void)
{
	return access("/opt/storage", F_OK) == 0 ? "/opt/storage" : "/opt";
}

static void ftp_reap(void)
{
	if (ftp_pid > 0) {
		int st;
		if (waitpid(ftp_pid, &st, WNOHANG) == ftp_pid)
			ftp_pid = -1;
	}
}

static void ftp_stop(void)
{
	if (ftp_pid > 0) {
		int st;
		kill(ftp_pid, SIGTERM);
		waitpid(ftp_pid, &st, 0);
		ftp_pid = -1;
	}
}

static void ftp_toggle(void)
{
	if (ftp_pid > 0) {
		ftp_stop();
		toast("FTP đã tắt");
		return;
	}
	pid_t p = fork();
	if (p == 0) {
		int fd = open("/tmp/nova-ftpd.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			dup2(fd, 1);
			dup2(fd, 2);
		}
		execl("/bin/busybox-extras", "tcpsvd", "-vE", "0.0.0.0", "2121",
		      "/bin/busybox-extras", "ftpd", "-w", "-A", ftp_root(),
		      (char *)NULL);
		_exit(127);
	}
	if (p < 0) {
		toast("Không khởi động được FTP");
		return;
	}
	ftp_pid = p;
	usleep(250000);
	ftp_reap();
	toast(ftp_pid > 0 ? "FTP đã bật · cổng 2121" : "FTP khởi động thất bại");
}

enum { MENU_SELECT, MENU_NEWDIR, MENU_SORT, MENU_HIDDEN, MENU_FTP };
static int menu_rows(void) { return tab == TAB_SETTINGS ? 4 : 5; }
static int menu_start(void) { return tab == TAB_SETTINGS ? 1 : 0; }

static void menu_rect(int *x, int *y, int *w, int *h)
{
	int cw = dp(272), row = dp(44);
	int rows = menu_page == 1 ? 4 : menu_rows();
	*x = W() - margin - cw;
	*y = top_h() + dp(6);
	*w = cw;
	*h = rows * row + 2 * dp(8);
}

static void toggle_pill(int cx, int cy, int on)
{
	int w = dp(52), hh = dp(28), r = dp(10);
	nv_rrect(cx - w / 2, cy - hh / 2, w, hh, hh / 2, on ? NV_ACCENT : NV_PANEL3);
	circle(on ? cx + w / 2 - r - dp(3) : cx - w / 2 + r + dp(3), cy, r,
	       on ? 0xFFFFFF : NV_FAINT);
}

static void sort_glyph(int cx, int cy, int sz, uint32_t col)
{
	int t = sz / 9 > 1 ? sz / 9 : 2;
	int r = sz / 3;
	line(cx - r / 2, cy - r, cx - r / 2, cy + r, t, col);
	line(cx - r / 2, cy + r, cx - r, cy + r / 2, t, col);
	line(cx - r / 2, cy + r, cx, cy + r / 2, t, col);
	line(cx + r / 2, cy + r, cx + r / 2, cy - r, t, col);
	line(cx + r / 2, cy - r, cx, cy - r / 2, t, col);
	line(cx + r / 2, cy - r, cx + r, cy - r / 2, t, col);
}

static void eye_glyph(int cx, int cy, int sz, uint32_t col)
{
	int w = sz, h = sz * 3 / 5, t = sz / 9 > 1 ? sz / 9 : 2;
	nv_rrect_outline(cx - w / 2, cy - h / 2, w, h, h / 2, t, col);
	circle(cx, cy, sz / 7 > 1 ? sz / 7 : 2, col);
}

static void ftp_glyph(int cx, int cy, int sz, uint32_t col)
{
	int t = sz / 9 > 1 ? sz / 9 : 2;
	int r = sz / 3, dx = sz / 5;
	line(cx - dx, cy - r, cx - dx, cy + r, t, col);
	line(cx - dx, cy + r, cx - dx - r / 2, cy + r / 2, t, col);
	line(cx - dx, cy + r, cx - dx + r / 2, cy + r / 2, t, col);
	line(cx + dx, cy + r, cx + dx, cy - r, t, col);
	line(cx + dx, cy - r, cx + dx - r / 2, cy - r / 2, t, col);
	line(cx + dx, cy - r, cx + dx + r / 2, cy - r / 2, t, col);
}

static void draw_menu_more(void)
{
	ftp_reap();
	draw_list();
	int x, y, w, h;
	menu_rect(&x, &y, &w, &h);
	nv_rrect(x, y, w, h, dp(14), NV_PANEL);
	nv_rrect_outline(x, y, w, h, dp(14), 1, NV_PANEL2);
	int gx = x + dp(28);
	if (menu_page == 0) {
		static const char *labels[5] = {
			"Chọn nhiều", "Tạo thư mục", "Sắp xếp theo",
			"Hiện tệp ẩn", "FTP"
		};
		int start = menu_start();
		for (int i = start; i < 5; i++) {
			int row = i - start;
			int ry = y + dp(8) + row * dp(44);
			if (row)
				nv_fill(x + dp(14), ry, w - dp(28), 1, NV_PANEL2);
			int cy = ry + dp(22);
			if (i == MENU_SELECT)
				select_glyph(gx, cy, dp(20), NV_ACCENT);
			else if (i == MENU_NEWDIR)
				folder_glyph(gx - dp(12), cy - dp(12), dp(24),
					     NV_ACCENT, NV_DIM);
			else if (i == MENU_SORT)
				sort_glyph(gx, cy, dp(20), NV_DIM);
			else if (i == MENU_HIDDEN)
				eye_glyph(gx, cy, dp(20),
					  show_hidden ? NV_ACCENT : NV_DIM);
			else
				ftp_glyph(gx, cy, dp(20),
					  ftp_pid > 0 ? NV_ACCENT : NV_DIM);
			nv_text(x + dp(56), ry + dp(14), 3, NV_TEXT, labels[i]);
			if (i == MENU_SORT) {
				nv_text_right(x + w - dp(48), ry + dp(14), 3,
					      NV_DIM, sort_label());
				chevron(x + w - dp(30), cy - dp(7), dp(7), dp(14),
					dp(2), 1, NV_DIM);
			} else if (i == MENU_HIDDEN) {
				toggle_pill(x + w - dp(48), cy, show_hidden);
			} else if (i == MENU_FTP) {
				toggle_pill(x + w - dp(48), cy, ftp_pid > 0);
			}
		}
	} else {
		static const char *labels[3] = { "Tên", "Ngày sửa", "Kích cỡ" };
		for (int i = 0; i < 4; i++) {
			int ry = y + dp(8) + i * dp(44);
			if (i)
				nv_fill(x + dp(14), ry, w - dp(28), 1, NV_PANEL2);
			int cy = ry + dp(22);
			if (i == 0) {
				chevron(gx - dp(5), cy - dp(7), dp(7), dp(14),
					dp(2), -1, NV_TEXT);
				nv_text(x + dp(56), ry + dp(14), 3, NV_TEXT,
					"Sắp xếp theo");
			} else {
				nv_text(x + dp(56), ry + dp(14), 3,
					sort_mode == i - 1 ? NV_ACCENT : NV_TEXT,
					labels[i - 1]);
				if (sort_mode == i - 1)
					circle(x + w - dp(28), cy, dp(5), NV_ACCENT);
			}
		}
	}
}

/* ---------------- destination folder picker (move / paste) ------------- */

/* Move and Paste used to ask for a typed destination path. Instead the
 * user browses a folders-only tree (starting in the current directory)
 * and confirms with the footer button. The picker's own scroll state is
 * kept apart from the file list's so returning restores the list. */
struct pick_ent {
	char name[256];
	time_t mtime;
	int children;
};

static struct pick_ent pick_list[512];
static int npick;
static char pick_path[512];
static int pick_action;
static int pick_scroll;

static int pick_cmp(const void *pa, const void *pb)
{
	return ci_cmp(((const struct pick_ent *)pa)->name,
		      ((const struct pick_ent *)pb)->name);
}

static void pick_load(void)
{
	DIR *d = opendir(pick_path);
	npick = 0;
	pick_scroll = 0;
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && npick < 512) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (de->d_name[0] == '.' && !show_hidden)
			continue;
		char p[768];
		path_join(p, sizeof(p), pick_path, de->d_name);
		struct stat st;
		if (stat(p, &st) != 0 || !S_ISDIR(st.st_mode))
			continue;
		struct pick_ent *e = &pick_list[npick++];
		snprintf(e->name, sizeof(e->name), "%s", de->d_name);
		e->mtime = st.st_mtime;
		e->children = count_children(p);
	}
	closedir(d);
	qsort(pick_list, npick, sizeof(pick_list[0]), pick_cmp);
}

static void pick_open(int action, const char *dir)
{
	pick_action = action;
	snprintf(pick_path, sizeof(pick_path), "%s", dir);
	pick_load();
	mode = M_PICK;
}

static int pick_has_up(void) { return strcmp(pick_path, "/") != 0; }

static void pick_parent(char *out, size_t n)
{
	snprintf(out, n, "%s", pick_path);
	char *sl = strrchr(out, '/');
	if (sl == out)
		out[1] = 0;
	else if (sl)
		*sl = 0;
}

static void pick_layout(int *list_top, int *list_bottom, int *by, int *bw,
			int *bh)
{
	int fy = H() - dp(76);
	if (list_top)
		*list_top = body_top() + crumb_h() + dp(12);
	if (list_bottom)
		*list_bottom = fy - dp(12);
	if (by)
		*by = fy;
	if (bh)
		*bh = dp(46);
	if (bw)
		*bw = (W() - 2 * margin - dp(12)) / 2;
}

static int pick_path_inside(const char *dir, const char *target)
{
	size_t n = strlen(dir);
	return !strncmp(target, dir, n) && (target[n] == '/' || target[n] == 0);
}

/* Update saved favorite/recent paths after a batch move so the shortcuts
 * keep pointing at the new locations. */
static void state_path_moved(const char *from, const char *to)
{
	size_t fl = strlen(from);
	int changed = 0;
	for (int i = 0; i < nfav; i++) {
		if (!strncmp(fav_paths[i], from, fl) &&
		    (fav_paths[i][fl] == '/' || fav_paths[i][fl] == 0)) {
			const char *tail = fav_paths[i] + fl;
			char np[512];
			size_t a = strlen(to), b = strlen(tail);
			if (a > sizeof(np) - 1) a = sizeof(np) - 1;
			if (b > sizeof(np) - 1 - a) b = sizeof(np) - 1 - a;
			memcpy(np, to, a);
			memcpy(np + a, tail, b);
			np[a + b] = 0;
			memcpy(fav_paths[i], np, sizeof(fav_paths[i]));
			changed = 1;
		}
	}
	for (int i = 0; i < nrec; i++) {
		if (!strncmp(rec_paths[i], from, fl) &&
		    (rec_paths[i][fl] == '/' || rec_paths[i][fl] == 0)) {
			const char *tail = rec_paths[i] + fl;
			char np[512];
			size_t a = strlen(to), b = strlen(tail);
			if (a > sizeof(np) - 1) a = sizeof(np) - 1;
			if (b > sizeof(np) - 1 - a) b = sizeof(np) - 1 - a;
			memcpy(np, to, a);
			memcpy(np + a, tail, b);
			np[a + b] = 0;
			memcpy(rec_paths[i], np, sizeof(rec_paths[i]));
			changed = 1;
		}
	}
	if (changed) {
		state_write_lines(FAV_FILE, fav_paths, nfav);
		state_write_lines(REC_FILE, rec_paths, nrec);
	}
}

static void sel_batch_move_apply(const char *dest_dir)
{
	int rows[MAX_ENT];
	int n = sel_selected_rows(rows, MAX_ENT);
	int ok = 0, fail = 0, same = 0;
	/* Reverse order for Favorites/Recent, where state_path_moved() may
	 * rewrite the very paths still to be processed. */
	for (int k = n - 1; k >= 0; k--) {
		char p[768], parent[768];
		if (!row_full_path(rows[k], p, sizeof(p)))
			continue;
		path_parent(p, parent, sizeof(parent));
		if (!strcmp(parent, dest_dir)) {
			same++;
			continue;
		}
		struct stat st;
		if (stat(p, &st) == 0 && S_ISDIR(st.st_mode) &&
		    path_inside(p, dest_dir)) {
			fail++;
			continue;
		}
		char dst[900];
		unique_dest_path(dest_dir, base_name(p),
				 stat(p, &st) == 0 && S_ISDIR(st.st_mode),
				 dst, sizeof(dst));
		if (rename(p, dst) == 0) {
			ok++;
			state_path_moved(p, dst);
		} else {
			fail++;
		}
	}
	sel_exit();
	mode = M_LIST;
	load_dir();
	if (ok && fail)
		toast("Đã di chuyển %d mục, %d lỗi", ok, fail);
	else if (ok)
		toast("Đã di chuyển %d mục", ok);
	else if (same)
		toast("Đã ở trong thư mục này");
	else
		toast("Di chuyển thất bại");
}

/* Pack all selected items that live in the archive's folder into one
 * .zip (or .tar.gz when zip is unavailable). Names go through execvp's
 * argv, so spaces and special characters need no shell quoting. */
static void sel_batch_archive(void)
{
	int rows[MAX_ENT];
	int n = sel_selected_rows(rows, MAX_ENT);
	if (!n) {
		toast("Chưa chọn mục nào");
		return;
	}
	char dest[768];
	sel_dest_dir(dest, sizeof(dest));
	int tar_gz = access("/usr/bin/zip", X_OK) != 0;
	char base[256], arch[900];
	snprintf(base, sizeof(base), "selected%s",
		 tar_gz ? ".tar.gz" : ".zip");
	unique_dest_path(dest, base, 0, arch, sizeof(arch));

	char **args = calloc((size_t)n + 8, sizeof(char *));
	char *namebuf = malloc((size_t)n * 256);
	if (!args || !namebuf) {
		free(args);
		free(namebuf);
		toast("Hết bộ nhớ");
		return;
	}
	int name_start = tar_gz ? 5 : 4;
	if (tar_gz) {
		args[0] = "tar"; args[1] = "czf"; args[2] = arch;
		args[3] = "-C"; args[4] = dest;
	} else {
		args[0] = "zip"; args[1] = "-r"; args[2] = "-q"; args[3] = arch;
	}
	struct stat dst_st;
	int dest_ok = stat(dest, &dst_st) == 0 && S_ISDIR(dst_st.st_mode);
	int added = 0;
	for (int i = 0; i < n && added < n; i++) {
		char p[768], parent[768];
		if (!row_full_path(rows[i], p, sizeof(p)))
			continue;
		path_parent(p, parent, sizeof(parent));
		if (strcmp(parent, dest))
			continue;
		char *slot = namebuf + (size_t)added * 256;
		snprintf(slot, 256, "%s", base_name(p));
		args[name_start + added] = slot;
		added++;
	}
	int ok = 0;
	if (dest_ok && added > 0) {
		pid_t pid = fork();
		if (pid == 0) {
			if (!tar_gz)
				(void)!chdir(dest);
			execvp(tar_gz ? "tar" : "zip", args);
			_exit(127);
		}
		if (pid > 0) {
			int st;
			waitpid(pid, &st, 0);
			ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
		}
	}
	free(namebuf);
	free(args);
	if (ok) {
		if (added < n)
			toast("Đã nén %d mục (bỏ qua %d)", added, n - added);
		else
			toast("Đã nén %d mục", added);
	} else if (!added) {
		toast("Chỉ nén được các mục cùng thư mục");
	} else {
		toast("Nén thất bại");
	}
	sel_exit();
	load_dir();
}

static void sel_action(int slot)
{
	if (!sel_count) {
		toast("Chưa chọn mục nào");
		return;
	}
	if (slot == 0)
		sel_batch_copy();
	else if (slot == 1) {
		char dir[768];
		sel_dest_dir(dir, sizeof(dir));
		pick_open(CTX_MOVE, dir);
	} else if (slot == 2)
		sel_batch_archive();
	else if (slot == 3)
		sel_batch_encrypt();
	else if (slot == 4)
		sel_batch_delete();
}

static void pick_confirm(void)
{
	if (sel_mode) {
		sel_batch_move_apply(pick_path);
		return;
	}
	char path[640], dst[700];
	ent_full(ctx_sel, path, sizeof(path));
	if (pick_action == CTX_PASTE) {
		paste_clipboard_to(pick_path);
		mode = M_LIST;
		load_dir();
		return;
	}
	if (!path[0]) {
		mode = M_LIST;
		return;
	}
	path_join(dst, sizeof(dst), pick_path, base_name(path));
	if (pick_action == CTX_MOVE) {
		struct stat st;
		if (!strcmp(pick_path, cwd)) {
			toast("Đã ở trong thư mục này");
			mode = M_LIST;
			return;
		}
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode) &&
		    pick_path_inside(path, pick_path)) {
			toast("Không thể di chuyển vào chính nó");
			mode = M_LIST;
			return;
		}
		toast(rename(path, dst) == 0 ? "Đã di chuyển" : "Di chuyển thất bại");
	}
	mode = M_LIST;
	load_dir();
}

static void draw_pick(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	app_bar(pick_action == CTX_MOVE ? "Di chuyển tới" : "Dán vào", 1);
	int lt, lb, by, bw, bh;
	pick_layout(&lt, &lb, &by, &bw, &bh);

	int py = body_top();
	folder_glyph(margin + dp(2), py + (crumb_h() - dp(20)) / 2, dp(20),
		     NV_ACCENT, NV_DIM);
	nv_text(margin + dp(32), vtext(py, crumb_h(), 3), 3, NV_DIM,
		trunc_name(pick_path, W() - 2 * margin - dp(40), 3));

	int has_up = pick_has_up();
	int n = npick + (has_up ? 1 : 0);
	int view = lb - lt;
	int maxs = n * row_pitch() - view;
	if (maxs < 0)
		maxs = 0;
	if (pick_scroll > maxs)
		pick_scroll = maxs;
	if (pick_scroll < 0)
		pick_scroll = 0;

	if (n == 0) {
		nv_text_center(lt + view / 2, 3, NV_FAINT, "Thư mục trống");
	} else {
		int gy0 = lt - pick_scroll;
		int gy1 = gy0 + n * row_h();
		panel_fill(margin, W() - 2 * margin,
			   gy0 > lt ? gy0 : lt, gy1 < lb ? gy1 : lb,
			   gy0 >= lt ? dp(RAD_CARD) : 0,
			   gy1 <= lb ? dp(RAD_CARD) : 0, NV_PANEL);
		int first = pick_scroll / row_pitch();
		for (int i = first; i < n; i++) {
			int y = lt + i * row_pitch() - pick_scroll;
			if (y >= lb)
				break;
			if (y + row_h() <= lt)
				continue;
			int x = margin, w = W() - 2 * margin, h = row_h();
			int ts = dp(TILE);
			int tx = x + dp(PAD_ROW);
			int ty = y + (h - ts) / 2;
			type_tile(0, tx, ty, ts);
			int lx = tx + ts + dp(PAD_ROW);
			int rw = x + w - dp(PAD_ROW) - dp(18) - lx;
			int ny = y + (h - (16 * 4 + dp(4) + 16 * 3)) / 2;
			if (i == 0 && has_up) {
				char par[512];
				pick_parent(par, sizeof(par));
				nv_text(lx, ny, 4, NV_TEXT, "..");
				nv_text(lx, ny + 16 * 4 + dp(4), 3, NV_DIM,
					trunc_name(par, rw, 3));
			} else {
				struct pick_ent *e =
					&pick_list[i - (has_up ? 1 : 0)];
				char ts2[48], meta[96];
				fmt_when(e->mtime, ts2, sizeof(ts2));
				snprintf(meta, sizeof(meta), "%d mục · %s",
					 e->children, ts2);
				nv_text(lx, ny, 4, NV_TEXT,
					trunc_name(e->name, rw, 4));
				nv_text(lx, ny + 16 * 4 + dp(4), 3, NV_DIM, meta);
			}
			chevron(x + w - dp(PAD_ROW) - dp(7), y + h / 2 - dp(6),
				dp(7), dp(12), dp(2), 1, NV_FAINT);
			if (i + 1 < n) {
				int hx = margin + dp(PAD_ROW) + dp(TILE) + dp(PAD_ROW);
				int hw = W() - margin - dp(PAD_ROW) - hx;
				int hy = y + row_h() - dp(1);
				if (hy > lt && hy < lb && hw > 0)
					nv_fill(hx, hy, hw, dp(1), NV_DIVIDER);
			}
		}
		if (maxs > 0) {
			int sb_h = view * view / (n * row_pitch());
			if (sb_h < dp(30))
				sb_h = dp(30);
			int sb_y = lt + pick_scroll * (view - sb_h) / maxs;
			nv_rrect(W() - dp(4), sb_y, dp(3), sb_h, dp(2), NV_ACCENT);
		}
	}

	nv_rrect(margin, by, bw, bh, bh / 2, NV_PANEL2);
	int lw = nv_textw(3, "Huỷ");
	nv_text(margin + (bw - lw) / 2, vtext(by, bh, 3), 3, NV_TEXT, "Huỷ");
	int rx = margin + bw + dp(12);
	nv_rrect(rx, by, bw, bh, bh / 2, NV_ACCENT);
	const char *cl = "Chọn thư mục này";
	lw = nv_textw(3, cl);
	nv_text(rx + (bw - lw) / 2, vtext(by, bh, 3), 3, NV_ON_ACCENT, cl);
}

static void tap(int x, int y)
{
	if (mode != M_EDIT && mode != M_INPUT)
		kb_clip_open = 0;
	if (mode == M_EDIT) {
		kb_layout(kb_page, dp(24), 1, &kb_g);
		if (y >= kb_g.y) {
			if (kb_clip_open) {
				int rows = kb_clip_rows(&kb_g);
				int r = kb_clip_tap(&kb_g, kb_clip_offset, x, y);
				if (r >= 0) {
					char payload[4096];
					if (kb_clip_payload(r, payload, sizeof(payload)) == 0) {
						edit_insert_text(payload, strlen(payload));
						toast("Đã dán");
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
					int elen = edit_buf ? (int)edit_len : 0;
					int ecur = (int)edit_cur;
					/* panel stays open for Copy/Cut/Paste */
					if (edit_buf)
						kb_edit_apply(r, edit_buf, &elen,
							      (int)edit_cap, &ecur,
							      &kb_sel_all);
				} else if (r == KB_CLIP_COPY ||
					   r == KB_CLIP_CUT ||
					   r == KB_CLIP_PASTE) {
					int elen = edit_buf ? (int)edit_len : 0;
					int ecur = (int)edit_cur;
					if (edit_buf && kb_edit_apply(r, edit_buf, &elen,
								      (int)edit_cap, &ecur,
								      &kb_sel_all) == 0) {
						edit_len = (size_t)elen;
						edit_cur = (size_t)ecur;
						edit_dirty = 1;
						toast(r == KB_CLIP_COPY ? "Đã sao chép toàn bộ" :
						      r == KB_CLIP_CUT ? "Đã cắt toàn bộ" : "Đã dán");
					} else {
						toast(r == KB_CLIP_PASTE ? "Bảng nhớ trống" :
						      "Không có gì để sao chép");
					}
					kb_clip_open = 0;
				}
				return;
			}
			if (kb_panel_tap(&kb_g, x, y)) {
				char ins[512];
				while (kb_panel_take_text(ins, sizeof(ins)))
					edit_insert_text(ins, strlen(ins));
				return;
			}
			if (kb_panel_tap(&kb_g, x, y)) {
				char ins[512];
				while (kb_panel_take_text(ins, sizeof(ins))) {
					if (inp_action == CTX_SETPIN || inp_action == CTX_UNPIN ||
					    inp_action == CTX_UNLOCK)
						continue;
					size_t n = strlen(inp_text);
					for (char *p = ins; *p; p++) {
						unsigned char c = (unsigned char)*p;
						if (c < 32 && c != ' ') continue;
						if (n >= sizeof(inp_text) - 1) break;
						inp_text[n++] = (char)c;
					}
					inp_text[n] = 0;
				}
				return;
			}
			int tool = kb_tool_hit(&kb_g, x, y);
			if (tool >= 0) {
				if (tool == 5) {
					kb_clip_open = 1;
					kb_clip_offset = 0;
				} else if (tool == 6) {
					if (inp_is_secret()) {
						toast("Không dùng giọng nói cho mật mã");
					} else {
						int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
						if (vr < 0)
							toast("Thiếu nova-kb-voice hoặc không mở được mic");
						else if (vr == 1)
							toast("Đang nghe… chạm mic để dừng");
					}
				}
				return;
			}
			edit_key(kb_hit(&kb_g, kb_page, x, y));
			return;
		}
		int by, bw, bh;
		edit_btns(&by, &bw, &bh);
		if (y >= by && y < by + bh) {
			for (int i = 0; i < 4; i++) {
				int bx = edit_btn_x(i, bw);
				if (x < bx || x >= bx + bw)
					continue;
				if (i == 0)
					edit_close();
				else if (i == 1) {
					if (nv_clip_add_text(edit_buf ? edit_buf : "") == 0)
						toast("Đã sao chép toàn bộ");
					else
						toast("Bảng nhớ trống");
				} else if (i == 2)
					edit_paste();
				else
					edit_save();
				break;
			}
			return;
		}
		if (in_top_back(x, y)) {
			if (edit_dirty)
				toast("Chưa lưu — bấm Lưu hoặc Huỷ");
			else
				edit_close();
			return;
		}
		int ty = top_h() + dp(8), lh = dp(20);
		int li = (y - ty + edit_scroll) / lh;
		if (li < 0)
			li = 0;
		if (li >= edit_line_count())
			li = edit_line_count() - 1;
		size_t ls, le;
		edit_line_bounds(li, &ls, &le);
		int colx = x - margin;
		size_t cur = ls;
		while (cur < le) {
			char one[2] = { edit_buf[cur], 0 };
			int wch = nv_textw(3, one);
			if (wch <= 0 || colx < wch / 2)
				break;
			colx -= wch;
			cur++;
		}
		edit_cur = cur;
		return;
	}
	if (mode == M_PICK) {
		if (in_top_back(x, y)) {
			mode = M_LIST;
			return;
		}
		int lt, lb, by, bw, bh;
		pick_layout(&lt, &lb, &by, &bw, &bh);
		if (y >= by && y < by + bh) {
			if (x >= margin && x < margin + bw)
				mode = M_LIST;
			else if (x >= margin + bw + dp(12) &&
				 x < margin + 2 * bw + dp(12))
				pick_confirm();
			return;
		}
		if (y < lt || y >= lb)
			return;
		int has_up = pick_has_up();
		int idx = (y - lt + pick_scroll) / row_pitch();
		int n = npick + (has_up ? 1 : 0);
		if (idx < 0 || idx >= n)
			return;
		char np[768];
		if (idx == 0 && has_up) {
			pick_parent(np, sizeof(np));
		} else {
			struct pick_ent *e = &pick_list[idx - (has_up ? 1 : 0)];
			if (strlen(pick_path) + 1 + strlen(e->name) + 1 >
			    sizeof(pick_path)) {
				toast("Đường dẫn quá dài");
				return;
			}
			path_join(np, sizeof(np), pick_path, e->name);
		}
		snprintf(pick_path, sizeof(pick_path), "%s", np);
		pick_load();
		return;
	}
	if (mode == M_MENU) {
		int x0, y0, w0, h0;
		menu_rect(&x0, &y0, &w0, &h0);
		if (x < x0 || x >= x0 + w0 || y < y0 || y >= y0 + h0) {
			mode = M_LIST;
			return;
		}
		int i = (y - y0 - dp(8)) / dp(44);
		if (menu_page == 1) {
			if (i == 0) {
				menu_page = 0;
			} else if (i >= 1 && i <= 3) {
				sort_mode = i - 1;
				state_set_int(SORT_FILE, sort_mode);
				qsort(ents, nent, sizeof(ents[0]), ent_cmp);
				refilter();
				scroll_px = 0;
				toast("Sắp xếp theo %s",
				      sort_mode == SORT_NAME ? "tên" :
				      sort_mode == SORT_DATE ? "ngày" : "kích thước");
				mode = M_LIST;
			}
			return;
		}
		int start = menu_start();
		if (i < 0 || i >= menu_rows())
			return;
		i += start;
		if (i == MENU_SELECT) {
			sel_enter();
			mode = M_LIST;
		} else if (i == MENU_NEWDIR) {
			snprintf(inp_title, sizeof(inp_title), "Thư mục mới");
			inp_text[0] = 0;
			inp_action = CTX_NEWDIR;
			mode = M_INPUT;
		} else if (i == MENU_SORT) {
			menu_page = 1;
		} else if (i == MENU_HIDDEN) {
			show_hidden = !show_hidden;
			state_set_int(HID_FILE, show_hidden);
			load_dir();
		} else {
			ftp_toggle();
		}
		return;
	}
	if (mode == M_CTX) {
		int x0, y0, w0, h0;
		ctx_rect(&x0, &y0, &w0, &h0);
		if (x < x0 || x >= x0 + w0 || y < y0 || y >= y0 + h0) {
			mode = M_LIST;
			return;
		}
		int i = (y - y0 - dp(8)) / dp(44);
		int ids[16];
		int n = ctx_ids(ids);
		if (i >= 0 && i < n)
			ctx_action(ids[i]);
		return;
	}
	if (mode == M_INPUT) {
		kb_layout(kb_page, dp(24), 1, &kb_g);
		if (y >= kb_g.y) {
			if (kb_clip_open) {
				int rows = kb_clip_rows(&kb_g);
				int r = kb_clip_tap(&kb_g, kb_clip_offset, x, y);
				if (r >= 0) {
					char payload[1024];
					if (kb_clip_payload(r, payload, sizeof(payload)) == 0) {
						for (char *p = payload; *p; p++)
							if (*p == '\n' || *p == '\r' || *p == '\t')
								*p = ' ';
						size_t n = strlen(inp_text);
						size_t room = sizeof(inp_text) - 1 - n;
						size_t add = strlen(payload) < room ? strlen(payload) : room;
						memcpy(inp_text + n, payload, add);
						inp_text[n + add] = 0;
						toast("Đã dán");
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
					/* panel stays open for Copy/Cut/Paste */
					if (!inp_is_secret()) {
						int ilen = (int)strlen(inp_text);
						kb_edit_apply(r, inp_text, &ilen,
							      (int)sizeof(inp_text), &ilen,
							      &kb_sel_all);
					}
				} else if (r == KB_CLIP_COPY ||
					   r == KB_CLIP_CUT ||
					   r == KB_CLIP_PASTE) {
					if (inp_is_secret()) {
						toast("Không dùng với mật mã");
					} else {
						int ilen = (int)strlen(inp_text);
						if (kb_edit_apply(r, inp_text, &ilen,
								  (int)sizeof(inp_text), &ilen,
								  &kb_sel_all) == 0) {
							for (char *p = inp_text; *p; p++)
								if (*p == '\n' || *p == '\r' || *p == '\t')
									*p = ' ';
							toast(r == KB_CLIP_COPY ? "Đã sao chép toàn bộ" :
							      r == KB_CLIP_CUT ? "Đã cắt toàn bộ" : "Đã dán");
						} else {
							toast(r == KB_CLIP_PASTE ? "Bảng nhớ trống" :
							      "Không có gì để sao chép");
						}
					}
					kb_clip_open = 0;
				}
				return;
			}
			int tool = kb_tool_hit(&kb_g, x, y);
			if (tool >= 0) {
				if (tool == 5) {
					kb_clip_open = 1;
					kb_clip_offset = 0;
				} else if (tool == 6) {
					if (inp_is_secret()) {
						toast("Không dùng giọng nói cho mật mã");
					} else {
						int vr = kb_voice_toggle(KB_VOICE_SECS_DEFAULT);
						if (vr < 0)
							toast("Thiếu nova-kb-voice hoặc không mở được mic");
						else if (vr == 1)
							toast("Đang nghe… chạm mic để dừng");
					}
				}
				return;
			}
			input_key(kb_hit(&kb_g, kb_page, x, y));
			return;
		}
		int yy = sbh + dp(10) + dp(44);
		int by = yy + dp(64);
		int bw = (W() - 2 * margin - 2 * dp(8)) / 3;
		if (y >= by && y < by + dp(46)) {
			for (int i = 0; i < 3; i++) {
				int bx = margin + i * (bw + dp(8));
				if (x < bx || x >= bx + bw)
					continue;
				if (i == 0) {
					if (inp_action == CTX_VAULT_PIN)
						vault_pin_cancel();
					mode = M_LIST;
				} else if (i == 1)
					input_paste();
				else
					input_confirm();
				break;
			}
		}
		return;
	}
	if (mode == M_CONFIRM) {
		int w = W() - 2 * dp(30), h = dp(190);
		int x0 = dp(30), y0 = (H() - h) / 2;
		int bw = (w - dp(52)) / 2, bh = dp(46), by = y0 + h - bh - dp(18);
		if (y >= by && y < by + bh) {
			if (x >= x0 + dp(18) && x < x0 + dp(18) + bw)
				mode = M_LIST;
			else if (x >= x0 + dp(34) + bw && x < x0 + dp(34) + 2 * bw)
				confirm_ok();
		}
		return;
	}
	if (mode == M_INSTALL) {
		int x0, y0, w0, h0, by, bw, bh;
		inst_rects(&x0, &y0, &w0, &h0, &by, &bw, &bh);
		if (inst_busy) {
			if (y >= by && y < by + bh &&
			    x >= x0 + dp(16) && x < x0 + dp(16) + bw)
				install_cancel();
			return;
		}
		if (inst_state == INST_ERROR) {
			if (y >= by && y < by + bh) {
				if (x >= x0 + dp(16) &&
				    x < x0 + dp(16) + bw) {
					mode = M_LIST;
				} else if (x >= x0 + dp(28) + bw &&
					   x < x0 + dp(28) + 2 * bw) {
					install_start();
				}
			}
			return;
		}
		if (inst_state == INST_OK) {
			int sxx = x0 + dp(28), swid = w0 - dp(56);
			if (y >= by && y < by + bh && x >= sxx &&
			    x < sxx + swid) {
				mode = M_LIST;
				load_dir();
			}
			return;
		}
		if (y >= by && y < by + bh) {
			if (x >= x0 + dp(16) && x < x0 + dp(16) + bw)
				mode = M_LIST;
			else if (x >= x0 + dp(28) + bw &&
				 x < x0 + dp(28) + 2 * bw)
				install_start();
		}
		return;
	}
	if (mode == M_INFO) {
		mode = M_LIST;
		return;
	}
	if (mode == M_TEXT || mode == M_IMAGE) {
		if (in_top_back(x, y))
			mode = M_LIST;
		return;
	}

	if (mode == M_LIST && sel_mode) {
		int bs = dp(40), by = more_btn_y();
		if (x >= margin && x < margin + dp(56) &&
		    y >= by && y < by + bs) {
			sel_exit();
			return;
		}
		int rx = more_btn_x();
		if (x >= rx && x < rx + bs && y >= by && y < by + bs) {
			sel_select_all();
			return;
		}
		if (y >= nav_y() && y < nav_y() + nav_h()) {
			int slot = x / (W() / SEL_SLOTS);
			if (slot >= 0 && slot < SEL_SLOTS)
				sel_action(slot);
			return;
		}
		/* Breadcrumb, filter and sort are ignored while selecting so a
		 * stray tap cannot switch the list under the selection. */
		if (y < list_top() || y >= list_bottom())
			return;
		int si = row_hit(x, y);
		if (si >= 0)
			sel_toggle(si);
		return;
	}

	int cell = nav_hit(x, y);
	if (cell >= 0) {
		sel_exit();
		tab = cell;
		scroll_px = 0;
		if (tab == TAB_DL) {
			char d[512];
			download_dir(d, sizeof(d));
			snprintf(cwd, sizeof(cwd), "%s", d);
			if (load_dir() != 0) {
				snprintf(cwd, sizeof(cwd), "/opt/state/Downloads");
				load_dir();
			}
		}
		if (tab == TAB_VAULT) {
			/* Entering the vault tab: refresh the state and pass the
			 * gate (fingerprint / passcode for a locked vault). */
			vault_status_at = -1000000;
			vault_gate(0, NULL);
		}
		return;
	}
	if (more_hit(x, y)) {
		menu_page = 0;
		mode = M_MENU;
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
	if (tab == TAB_VAULT && !vault_list_visible()) {
		vault_card_tap(x, y);
		return;
	}
	int i = row_hit(x, y);
	if (i < 0)
		return;
	if (tab == TAB_FILES || tab == TAB_DL)
		activate_ent(i);
	else if (tab == TAB_FAV)
		open_path(fav_paths[i]);
	else if (tab == TAB_VAULT)
		vault_activate(i);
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
	} else if (mode == M_PICK) {
		int lt, lb;
		pick_layout(&lt, &lb, NULL, NULL, NULL);
		int lh = lb - lt;
		int n = npick + (pick_has_up() ? 1 : 0);
		int maxs = n * row_pitch() - lh;
		if (maxs < 0)
			maxs = 0;
		pick_scroll += dy;
		if (pick_scroll < 0)
			pick_scroll = 0;
		if (pick_scroll > maxs)
			pick_scroll = maxs;
	} else if (mode == M_EDIT) {
		int by, bw, bh;
		edit_btns(&by, &bw, &bh);
		int lh = by - dp(12) - (top_h() + dp(8));
		int maxs = edit_line_count() * dp(20) - lh;
		if (maxs < 0)
			maxs = 0;
		edit_scroll += dy;
		if (edit_scroll < 0)
			edit_scroll = 0;
		if (edit_scroll > maxs)
			edit_scroll = maxs;
	} else if (mode == M_TEXT) {
		int lh = H() - top_h() - dp(14);
		txt_scroll += dy;
		int maxs = nlines * dp(20) - lh;
		if (maxs < 0)
			maxs = 0;
		if (txt_scroll < 0)
			txt_scroll = 0;
		if (txt_scroll > maxs)
			txt_scroll = maxs;
	}
}

/* Animate a scroll delta with ease-out so jumps feel like a flick. */
static void scroll_animate(int delta)
{
	if (mode != M_LIST) {
		scroll_by(delta);
		return;
	}
	int from = scroll_px;
	scroll_by(delta);
	int to = scroll_px;
	scroll_px = from;
	if (to == from)
		return;
	const int dur = 220;
	long long t0 = now_ms();
	while (running) {
		long long t = now_ms() - t0;
		if (t >= dur) {
			scroll_px = to;
			draw();
			return;
		}
		long long p = t * 1000 / dur;
		long long inv = 1000 - p;
		long long e = 1000 - inv * inv * inv / 1000000;   /* ease-out cubic */
		scroll_px = from + (int)((to - from) * e / 1000);
		draw();
		nv_wait(8);
	}
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_NOTIF:
		suspend_app("control");
		break;
	case NV_GESTURE_HOME:
		/* Home/Recents preserve the running Files job (and editor). */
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
		if (mode == M_EDIT) {
			if (edit_dirty)
				toast("Chưa lưu — bấm Lưu hoặc Huỷ");
			else
				edit_close();
			draw();
			break;
		}
		if (mode == M_CTX || mode == M_INPUT || mode == M_CONFIRM ||
		    mode == M_MENU || mode == M_PICK) {
			if (mode == M_INPUT && inp_action == CTX_VAULT_PIN)
				vault_pin_cancel();
			mode = M_LIST;
			draw();
			break;
		}
		if (mode == M_LIST && sel_mode) {
			sel_exit();
			draw();
			break;
		}
		running = 0;
		break;
	case NV_GESTURE_SCROLL_UP:
		scroll_animate(H() / 2);
		break;
	case NV_GESTURE_SCROLL_DOWN:
		scroll_animate(-H() / 2);
		break;
	default:
		break;
	}
}

/* Long-press opens the item menu on a row, or the folder menu (Paste / New
 * folder / hidden toggle) on empty list space so an empty destination folder
 * can still receive clipboard items. */
static void open_ctx_at(int x, int y)
{
	if (mode != M_LIST || tab == TAB_SETTINGS)
		return;
	int i = row_hit(x, y);
	if (i >= 0 || ((tab == TAB_FILES || tab == TAB_DL) &&
		       y >= list_top() && y < list_bottom())) {
		ctx_sel = i;
		ctx_ax = x;
		ctx_ay = y;
		ctx_vault = tab == TAB_VAULT && i >= 0;
		mode = M_CTX;
		draw();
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
		} else if (sscanf(buf, "long %d %d", &x, &y) == 2) {
			open_ctx_at(x, y);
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
	nv_splash_draw("Tệp", "Đang tải thư mục...", 0, 15);
	load_state();
	seed_download_fav();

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
			if (mode == M_EDIT) {
				edit_insert_text(vtext, strlen(vtext));
				voice_changed = 1;
			} else if (mode == M_INPUT && !inp_is_secret()) {
				for (const char *q = vtext; q && *q; q++) {
					char c = *q;
					if (c == '\n' || c == '\r' || c == '\t')
						c = ' ';
					if ((unsigned char)c < 32)
						continue;
					size_t n = strlen(inp_text);
					if (n + 1 < sizeof(inp_text)) {
						inp_text[n] = c;
						inp_text[n + 1] = 0;
					}
				}
				voice_changed = 1;
			}
		} else if (vres < 0) {
			toast("%s", verr[0] ? verr : "Không nhận dạng được giọng nói.");
			voice_changed = 1;
		}
		if (voice_changed)
			draw();
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			tap(x, y);
			draw();
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
			if (running)
				draw();
		} else if (ev == NV_EV_LONG) {
			if (mode == M_TEXT && txt) {
				/* Long-press in the reader copies the whole
				 * document (lines were split on '\n'). */
				size_t total = 1;
				for (int i = 0; i < nlines; i++)
					total += strlen(lines[i]) + 1;
				char *all = malloc(total);
				if (all) {
					size_t o = 0;
					for (int i = 0; i < nlines; i++) {
						if (i)
							all[o++] = '\n';
						size_t l = strlen(lines[i]);
						memcpy(all + o, lines[i], l);
						o += l;
					}
					all[o] = 0;
					if (nv_clip_add_text(all) == 0)
						toast("Đã sao chép toàn bộ văn bản");
					else
						toast("Sao chép thất bại");
					free(all);
				}
				draw();
			} else if (mode == M_IMAGE) {
				if (img_vault) {
					/* Decrypted copy in RAM: nothing to hand
					 * to the clipboard. */
					toast("Ảnh đang ở trong kho bảo mật");
				} else if (nv_clip_add_file(img_path) == 0)
					toast("Đã sao chép ảnh %s", img_name);
				else
					toast("Sao chép thất bại");
				draw();
			} else if (mode == M_EDIT && edit_buf) {
				/* Long-press in the editor copies the line
				 * under the finger. */
				int ty = top_h() + dp(8), lh = dp(20);
				int li = (y - ty + edit_scroll) / lh;
				if (li < 0)
					li = 0;
				if (li >= edit_line_count())
					li = edit_line_count() - 1;
				size_t ls, le;
				edit_line_bounds(li, &ls, &le);
				char *line = malloc(le - ls + 1);
				if (line) {
					memcpy(line, edit_buf + ls, le - ls);
					line[le - ls] = 0;
					if (nv_clip_add_text(line) == 0)
						toast("Đã sao chép dòng");
					else
						toast("Sao chép thất bại");
					free(line);
				}
				draw();
			} else if (mode == M_LIST && tab != TAB_SETTINGS) {
				open_ctx_at(x, y);
			}
		} else if (ev == NV_EV_DRAG) {
			if ((mode == M_LIST || mode == M_PICK || mode == M_EDIT) && drag_last >= 0) {
				scroll_by(-(y - drag_last));
				drag_last = y;
				draw();
			}
		} else if (ev == NV_EV_DROP) {
			drag_last = -1;
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else if (toast_until && now_ms() >= toast_until) {
			toast_until = 0;
			draw();
		} else {
			nv_wait(thumb_q_n ? 16 : 30);
			debug_cmd();
			debug_frame();
			if (thumb_load_one() || vault_tick())
				draw();
			now = time(NULL);
			localtime_r(&now, &clock_tm);
			if (clock_tm.tm_min != last_min) {
				last_min = clock_tm.tm_min;
				draw();
			}
		}
	}
	ftp_stop();
	free(txt);
	free(img);
	return 0;
}
