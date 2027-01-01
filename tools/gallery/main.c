/* nova-gallery - photo and screenshot gallery for NovaLinux.
 *
 * Scans /opt/state/DCIM (camera photos, Screenshots) plus /opt/Pictures,
 * shows a thumbnail grid and a full-screen viewer with left/right swipes.
 * JPEG/PNG decode via stb_image, drawing through the UI kit.
 *
 * Kho bảo mật: the viewer's "Khoá" moves a photo into the nova-vault
 * (encrypted, original deleted) with a BMP thumbnail; the Library tab's
 * "Đã khoá" album lists the vault's images and "Mở khoá" restores one.
 * All vault access goes through the /usr/bin/nova-vault CLI (fork+exec, no
 * shell); with the binary absent (host preview) every feature degrades to
 * "0 ảnh" and a toast.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <signal.h>
#include <ctype.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <math.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-home-indicator.h"
#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

#define MAX_IMG   512
#define THUMB_SLOTS 24
#define THUMB_PX   400
#define DBG_DIR "/opt/state/debug"

#define LOCK_THUMB_PX 256      /* longest side of the thumbnail kept in the vault
				* (24-bit BMP <= 192 KiB, under nova-vault's 256 KiB cap) */
#define LOCK_THUMB_FILE "/tmp/nova-gallery-thumb.bmp"
#define RESTORE_DIR "/opt/state/DCIM"
#define VAULT_LIST_MAX (256 * 1024)
#define FP_VERIFY_MS 15000
#define FP_STATUS_CACHE_MS 2000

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
static int fav[MAX_IMG];
static int viewer_info;
static char toast_msg[160];
static int64_t toast_until;

/* ---- Kho bảo mật (nova-vault) ---- */
enum { VS_NONE = -1, VS_UNLOCKED = 0, VS_LOCKED = 3, VS_INIT = 4 };
struct vitem {
	char id[33];         /* 32 hex chars from `nova-vault list` */
	struct photo ph;     /* name/size/mtime; ph.path is unused */
	char mime[40];
	int has_thumb;
	int fav;
};
static struct vitem vitems[MAX_IMG];
static int nvault;           /* image/* entries in the vault (sorted newest first) */
static int vault_state = VS_NONE;
static int vault_disabled;   /* the CLI could not be executed (host preview) */
static int vault_dirty;      /* re-list wanted on the next idle tick */
static int locked_album;     /* showing the "Đã khoá" grid */
static int lock_scroll;
static int lock_info = -1;   /* vitem index in the long-press info panel */
static int64_t lock_info_until;
static int viewer_vault;     /* viewer shows vitems[cur_v] instead of photos[cur] */
static int cur_v;
static char view_path[512];  /* decrypted temp file behind the vault viewer */
static int fp_overlay;       /* fingerprint prompt is on screen */
static int fp_disabled;
static int vault_gate_ok;    /* locked album opened in this foreground session */
static int64_t vault_at;     /* last `status` poll in the idle loop */

static void close_vault_viewer(void);
static void draw(void);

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

/* Ring of pending indices feeding the lazy thumbnail loaders. */
struct idxq {
	int q[THUMB_QMAX];
	int h, t, n;
};
static void iq_reset(struct idxq *Q) { Q->h = Q->t = Q->n = 0; }
static int iq_has(const struct idxq *Q, int idx)
{
	for (int i = 0; i < Q->n; i++)
		if (Q->q[(Q->h + i) % THUMB_QMAX] == idx)
			return 1;
	return 0;
}
static void iq_push(struct idxq *Q, int idx)
{
	if (idx < 0 || Q->n >= THUMB_QMAX || iq_has(Q, idx))
		return;
	Q->q[Q->t] = idx;
	Q->t = (Q->t + 1) % THUMB_QMAX;
	Q->n++;
}
static int iq_pop(struct idxq *Q)
{
	if (Q->n <= 0)
		return -1;
	int idx = Q->q[Q->h];
	Q->h = (Q->h + 1) % THUMB_QMAX;
	Q->n--;
	return idx;
}
static struct idxq thumb_q, vthumb_q;

static void thumb_enqueue(int idx)
{
	if (idx < nphoto)
		iq_push(&thumb_q, idx);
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
	iq_reset(&thumb_q);
}

/* Same LRU idea for the locked album, keyed by vault id because the list
 * is re-read after every change. */
struct vthumb {
	char id[33];
	int64_t used;
	unsigned char *rgb;
	int w, h;
	int failed;
};
static struct vthumb vthumbs[THUMB_SLOTS];
static void vthumbs_reset(void)
{
	for (int i = 0; i < THUMB_SLOTS; i++) {
		free(vthumbs[i].rgb);
		memset(&vthumbs[i], 0, sizeof(vthumbs[i]));
	}
	iq_reset(&vthumb_q);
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
	int idx = iq_pop(&thumb_q);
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

static void load_full_path(const char *path)
{
	free(full_img);
	full_img = NULL;
	fw = fh = 0;
	full_img = load_scaled(path, &fw, &fh, 0);
	if (!full_img) {
		/* fall back to fit-scaled decode for very large images */
		full_img = load_scaled(path, &fw, &fh, 1800);
	}
}

static void load_full(int i)
{
	if (i < 0 || i >= nphoto) {
		free(full_img);
		full_img = NULL;
		fw = fh = 0;
		return;
	}
	load_full_path(photos[i].path);
}

/* ---------------- vault thumbnail ---------------- */

/* Box-averaged downscale of an RGB buffer so its longest side is maxdim.
 * load_scaled() only picks single pixels, which turns a 12 MP photo into
 * an aliased 256 px thumbnail. Returns a new buffer, or NULL when no
 * scaling is needed / possible (caller keeps the source). */
static unsigned char *shrink_box(const unsigned char *px, int w, int h,
				 int maxdim, int *ow, int *oh)
{
	if (!px || maxdim <= 0 || (w <= maxdim && h <= maxdim))
		return NULL;
	int nw, nh;
	if (w >= h) {
		nw = maxdim;
		nh = (int)((long)h * maxdim / w);
	} else {
		nh = maxdim;
		nw = (int)((long)w * maxdim / h);
	}
	if (nw < 1)
		nw = 1;
	if (nh < 1)
		nh = 1;
	unsigned char *out = malloc((size_t)nw * nh * 3);
	if (!out)
		return NULL;
	for (int y = 0; y < nh; y++) {
		int y0 = (int)((long)y * h / nh);
		int y1 = (int)((long)(y + 1) * h / nh);
		if (y1 <= y0)
			y1 = y0 + 1;
		for (int x = 0; x < nw; x++) {
			int x0 = (int)((long)x * w / nw);
			int x1 = (int)((long)(x + 1) * w / nw);
			if (x1 <= x0)
				x1 = x0 + 1;
			unsigned r = 0, g = 0, b = 0;
			for (int sy = y0; sy < y1; sy++) {
				const unsigned char *s = px + ((size_t)sy * w + x0) * 3;
				for (int sx = x0; sx < x1; sx++, s += 3) {
					r += s[0];
					g += s[1];
					b += s[2];
				}
			}
			unsigned n = (unsigned)(y1 - y0) * (unsigned)(x1 - x0);
			unsigned char *d = out + ((size_t)y * nw + x) * 3;
			d[0] = (unsigned char)(r / n);
			d[1] = (unsigned char)(g / n);
			d[2] = (unsigned char)(b / n);
		}
	}
	*ow = nw;
	*oh = nh;
	return out;
}

static void put32le(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

/* 24-bit uncompressed BMP: 14-byte BITMAPFILEHEADER + 40-byte
 * BITMAPINFOHEADER, rows stored bottom-up and padded to 4 bytes, BGR
 * order. 0600 so the plaintext thumbnail is not world-readable. */
static int write_bmp24(const char *path, const unsigned char *rgb, int w, int h)
{
	if (!rgb || w <= 0 || h <= 0)
		return -1;
	int stride = (w * 3 + 3) & ~3;
	uint32_t data = (uint32_t)stride * (uint32_t)h;
	unsigned char hdr[54];
	memset(hdr, 0, sizeof(hdr));
	hdr[0] = 'B';
	hdr[1] = 'M';
	put32le(hdr + 2, 54 + data);          /* bfSize */
	put32le(hdr + 10, 54);                /* bfOffBits */
	put32le(hdr + 14, 40);                /* biSize */
	put32le(hdr + 18, (uint32_t)w);       /* biWidth */
	put32le(hdr + 22, (uint32_t)h);       /* biHeight (>0: bottom-up) */
	hdr[26] = 1;                          /* biPlanes */
	hdr[28] = 24;                         /* biBitCount */
	put32le(hdr + 30, 0);                 /* BI_RGB */
	put32le(hdr + 34, data);              /* biSizeImage */
	put32le(hdr + 38, 2835);              /* 72 dpi */
	put32le(hdr + 42, 2835);
	unsigned char *row = malloc((size_t)stride);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "wb") : NULL;
	int ok = f && row;
	if (ok) {
		ok = fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr);
		memset(row, 0, (size_t)stride);
		for (int y = h - 1; ok && y >= 0; y--) {
			const unsigned char *s = rgb + (size_t)y * w * 3;
			for (int x = 0; x < w; x++) {
				row[x * 3] = s[2];
				row[x * 3 + 1] = s[1];
				row[x * 3 + 2] = s[0];
				s += 3;
			}
			ok = fwrite(row, 1, (size_t)stride, f) == (size_t)stride;
		}
	}
	free(row);
	if (f)
		fclose(f);
	else if (fd >= 0)
		close(fd);
	if (!ok)
		unlink(path);
	return ok ? 0 : -1;
}

/* Thumbnail handed to `nova-vault add --thumb`: an averaged LOCK_THUMB_PX
 * downscale of the photo already decoded for the viewer (a fresh fit-scaled
 * decode when the viewer has no pixels), written as a 24-bit BMP. */
static int make_thumb_bmp(const char *src, const char *path)
{
	int w = 0, h = 0, tw = 0, th = 0;
	unsigned char *small = NULL;
	unsigned char *tmp = NULL;
	const unsigned char *px = full_img;
	if (!px || fw <= 0 || fh <= 0) {
		px = tmp = load_scaled(src, &w, &h, LOCK_THUMB_PX * 4);
	} else {
		w = fw;
		h = fh;
	}
	if (!px)
		return -1;
	small = shrink_box(px, w, h, LOCK_THUMB_PX, &tw, &th);
	if (!small) {
		/* shrink_box() returns NULL when the image already fits: store
		 * the pixels as they are so small photos get a thumbnail too. */
		int rc = (w <= LOCK_THUMB_PX && h <= LOCK_THUMB_PX)
				 ? write_bmp24(path, px, w, h) : -1;
		free(tmp);
		return rc;
	}
	free(tmp);
	int rc = write_bmp24(path, small, tw, th);
	free(small);
	return rc;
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
#define IC_LOCK 0xE897
#define IC_LOCK_OPEN 0xE898
#define IC_FINGERPRINT 0xE90D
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
	/* notices long enough to wrap onto a second line stay a bit longer */
	toast_until = now_ms() + 2200 + (strlen(msg) > 48 ? 1200 : 0);
}

/* ---------------- child processes (nova-vault, nova-fingerprint) ---------------- */

/* Fork + exec argv[] without a shell (pattern of tools/files run_unzip_p()).
 * stdin/stderr always go to /dev/null, stdout to `outfd` (a pipe write end)
 * or /dev/null. Returns the child pid, or -1. */
static pid_t spawn(char *const argv[], int outfd)
{
	pid_t pid = fork();
	if (pid != 0)
		return pid;
	int nul = open("/dev/null", O_RDWR);
	if (nul >= 0) {
		dup2(nul, 0);
		dup2(nul, 2);
		dup2(outfd >= 0 ? outfd : nul, 1);
		if (nul > 2)
			close(nul);
	}
	if (outfd >= 0)
		close(outfd);
	execvp(argv[0], argv);
	_exit(127);
}

/* Run argv[] and wait for it. Returns the exit code, 127 when the binary
 * could not be executed, -1 when fork/pipe failed or the child died from a
 * signal. `out` (outn > 0) receives the child's stdout, truncated at outn-1
 * bytes; anything past it is drained so the child never hits a closed pipe. */
static int run_argv(char *const argv[], char *out, size_t outn)
{
	int fds[2];
	int cap = out && outn;
	if (cap && pipe(fds) != 0)
		return -1;
	pid_t pid = spawn(argv, cap ? fds[1] : -1);
	if (pid < 0) {
		if (cap) {
			close(fds[0]);
			close(fds[1]);
		}
		return -1;
	}
	if (cap) {
		close(fds[1]);
		size_t len = 0;
		char scratch[512];
		for (;;) {
			char *dst = len + 1 < outn ? out + len : scratch;
			size_t room = len + 1 < outn ? outn - 1 - len : sizeof(scratch);
			ssize_t r = read(fds[0], dst, room);
			if (r <= 0)
				break;
			if (dst != scratch)
				len += (size_t)r;
		}
		close(fds[0]);
		out[len] = 0;
	}
	int st;
	pid_t r;
	do {
		r = waitpid(pid, &st, 0);
	} while (r < 0 && errno == EINTR);
	if (r < 0 || !WIFEXITED(st))
		return -1;
	return WEXITSTATUS(st);
}

static const char *vault_bin(void)
{
	const char *b = getenv("NOVA_VAULT_BIN");
	return (b && *b) ? b : "/usr/bin/nova-vault";
}

/* Run `nova-vault tail...`. Exit code: 0 ok, 3 locked, 4 not initialised,
 * 1 error, -1 when the CLI is missing or could not run. `out` captures
 * stdout when given. NOVA_VAULT_DIR / NOVA_VAULT_RUN reach the child with
 * the inherited environment. */
static int vault(char *const tail[], char *out, size_t outn)
{
	if (!vault_disabled && strchr(vault_bin(), '/') &&
	    access(vault_bin(), X_OK) != 0)
		vault_disabled = 1;      /* host preview: nothing to call */
	if (vault_disabled)
		return -1;
	char *argv[12];
	int n = 1;
	argv[0] = (char *)vault_bin();
	for (int i = 0; tail && tail[i] && n < 11; i++)
		argv[n++] = tail[i];
	argv[n] = NULL;
	int rc = run_argv(argv, out, outn);
	if (rc == 127)
		vault_disabled = 1;
	return rc;
}

/* `nova-vault status` → VS_UNLOCKED / VS_LOCKED / VS_INIT, VS_NONE when the
 * CLI is unavailable. Always asks the CLI (input/idle paths only). */
static int vault_status(void)
{
	char out[64];
	char *args[2] = { "status", NULL };
	int rc = vault(args, out, sizeof(out));
	if (rc == 0 && strncmp(out, "UNLOCKED", 8) != 0)
		rc = -1;
	if (rc != 0 && rc != 3 && rc != 4)
		rc = -1;
	return rc;
}

/* Decrypted thumbnails are cached on tmpfs beside the vault's own run files
 * (NOVA_VAULT_RUN, /run/nova-vault by default). `nova-vault lock` wipes its
 * tmp/ dir but not these, so vitems_clear() removes them when not unlocked. */
static void vault_run_dir(char *out, size_t n)
{
	const char *e = getenv("NOVA_VAULT_RUN");
	snprintf(out, n, "%s", (e && *e) ? e : "/run/nova-vault");
}

static void vthumb_path(const char *id, char *out, size_t n)
{
	char rd[512];
	vault_run_dir(rd, sizeof(rd));
	snprintf(out, n, "%s/thumb-%s.bmp", rd, id);
}

/* Delete every thumb-*.bmp the gallery left in the vault run dir. */
static void vthumb_files_wipe(void)
{
	char rd[512];
	vault_run_dir(rd, sizeof(rd));
	DIR *d = opendir(rd);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (strncmp(de->d_name, "thumb-", 6) || !ends_ci(de->d_name, ".bmp"))
			continue;
		char p[600];
		snprintf(p, sizeof(p), "%s/%s", rd, de->d_name);
		unlink(p);
	}
	closedir(d);
}

static void vthumb_free(struct vthumb *t)
{
	free(t->rgb);
	memset(t, 0, sizeof(*t));
}

static int is_hex32(const char *s)
{
	if (strlen(s) != 32)
		return 0;
	for (; *s; s++)
		if (!isxdigit((unsigned char)*s))
			return 0;
	return 1;
}

static int vitem_cmp(const void *pa, const void *pb)
{
	const struct vitem *a = pa, *b = pb;
	if (a->ph.mtime != b->ph.mtime)
		return a->ph.mtime < b->ph.mtime ? 1 : -1;
	return strcmp(a->ph.name, b->ph.name);
}

/* Parse `nova-vault list` (id\tsize\tmtime\tmime\thasthumb\tname) into
 * vitems[], keeping only image/* entries, newest first; favourites are
 * carried over by id because indices move between reads. */
static void vitems_parse(const char *txt)
{
	char (*keep)[33] = NULL;
	int nkeep = 0;
	if (nvault > 0) {
		keep = malloc((size_t)nvault * 33);
		if (keep)
			for (int i = 0; i < nvault; i++)
				if (vitems[i].fav)
					memcpy(keep[nkeep++], vitems[i].id, 33);
	}
	int n = 0;
	const char *p = txt;
	while (*p && n < MAX_IMG) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		char line[512];
		if (len >= sizeof(line))
			len = sizeof(line) - 1;
		memcpy(line, p, len);
		line[len] = 0;
		p = nl ? nl + 1 : p + strlen(p);
		char id[64], mime[64], name[320];
		unsigned long long size = 0;
		long long mt = 0;
		int ht = 0;
		if (sscanf(line, "%63[^\t]\t%llu\t%lld\t%63[^\t]\t%d\t%319[^\n]",
			   id, &size, &mt, mime, &ht, name) != 6)
			continue;
		if (!is_hex32(id) || strncmp(mime, "image/", 6) != 0)
			continue;
		struct vitem *v = &vitems[n];
		memset(v, 0, sizeof(*v));
		snprintf(v->id, sizeof(v->id), "%s", id);
		snprintf(v->ph.name, sizeof(v->ph.name), "%s", name);
		v->ph.size = (long long)size;
		v->ph.mtime = (time_t)mt;
		snprintf(v->mime, sizeof(v->mime), "%s", mime);
		v->has_thumb = ht != 0;
		for (int k = 0; k < nkeep; k++)
			if (!strcmp(keep[k], id))
				v->fav = 1;
		n++;
	}
	free(keep);
	qsort(vitems, n, sizeof(vitems[0]), vitem_cmp);
	nvault = n;
	/* forget cached thumbnails of entries that are gone */
	for (int i = 0; i < THUMB_SLOTS; i++) {
		if (!vthumbs[i].id[0])
			continue;
		int alive = 0;
		for (int k = 0; k < n && !alive; k++)
			alive = !strcmp(vthumbs[i].id, vitems[k].id);
		if (!alive)
			vthumb_free(&vthumbs[i]);
	}
	iq_reset(&vthumb_q);
}

static void vitems_clear(void)
{
	if (nvault)
		vthumb_files_wipe();
	nvault = 0;
	vthumbs_reset();
}

/* Re-read the vault (status, then list when unlocked). Returns 1 when
 * something on screen may have changed. Spawns processes: call from input
 * and idle paths only, never from draw(). The list is only read when the
 * state changed or `vault_dirty` asked for it, so a plain 2 s status poll
 * never resets the thumbnail queue. */
static int vault_refresh(void)
{
	int st = vault_status();
	int changed = 0;
	if (st == VS_UNLOCKED) {
		if (st != vault_state || vault_dirty) {
			static char buf[VAULT_LIST_MAX];
			char *args[2] = { "list", NULL };
			vault_dirty = 0;
			if (vault(args, buf, sizeof(buf)) == 0) {
				vitems_parse(buf);
				changed = 1;
			} else {
				st = VS_NONE;
			}
		}
	}
	if (st != VS_UNLOCKED) {
		changed |= nvault != 0;
		vitems_clear();
	}
	changed |= st != vault_state;
	vault_state = st;
	if (st != VS_UNLOCKED && (locked_album || (viewer && viewer_vault))) {
		/* locked elsewhere (Files, or while we were suspended) with its
		 * content on screen: back out to the Library tab */
		locked_album = 0;
		if (viewer_vault)
			close_vault_viewer();
		viewer_info = 0;
		tab = 2;
		toast(st == VS_LOCKED ? "Kho bảo mật đang khoá" :
		      st == VS_INIT ? "Kho bảo mật chưa được tạo" :
				      "Kho bảo mật không khả dụng");
		changed = 1;
	}
	return changed;
}

static struct vthumb *vthumb_find(const char *id)
{
	for (int i = 0; i < THUMB_SLOTS; i++)
		if (vthumbs[i].id[0] && !strcmp(vthumbs[i].id, id)) {
			vthumbs[i].used = ++thumb_clock;
			return &vthumbs[i];
		}
	return NULL;
}

/* Draw path: cache only; misses are queued for vthumb_load_one(). */
static unsigned char *vthumb_for(int idx, int *out_w, int *out_h)
{
	if (idx < 0 || idx >= nvault)
		return NULL;
	struct vthumb *t = vthumb_find(vitems[idx].id);
	if (t) {
		if (t->failed || !t->rgb)
			return NULL;
		*out_w = t->w;
		*out_h = t->h;
		return t->rgb;
	}
	iq_push(&vthumb_q, idx);
	return NULL;
}

static void vthumb_store(const char *id, unsigned char *rgb, int w, int h)
{
	int slot = 0;
	for (int i = 1; i < THUMB_SLOTS; i++)
		if (vthumbs[i].used < vthumbs[slot].used)
			slot = i;
	vthumb_free(&vthumbs[slot]);
	if (!rgb || w <= 0 || h <= 0) {
		free(rgb);
		rgb = NULL;
		w = h = 0;
	}
	snprintf(vthumbs[slot].id, sizeof(vthumbs[slot].id), "%s", id);
	vthumbs[slot].rgb = rgb;
	vthumbs[slot].w = w;
	vthumbs[slot].h = h;
	vthumbs[slot].used = ++thumb_clock;
	vthumbs[slot].failed = rgb ? 0 : 1;
}

/* Idle path: decrypt one queued thumbnail with `nova-vault thumb` — once
 * per item, later cache misses reuse the <run>/thumb-<id>.bmp copy — and
 * decode it. Returns 1 when the frame should be redrawn. */
static int vthumb_load_one(void)
{
	int idx = iq_pop(&vthumb_q);
	if (idx < 0 || idx >= nvault)
		return 0;
	struct vitem *v = &vitems[idx];
	if (vthumb_find(v->id))
		return 0;
	unsigned char *rgb = NULL;
	int w = 0, h = 0;
	if (v->has_thumb) {
		char dest[600];
		struct stat st;
		vthumb_path(v->id, dest, sizeof(dest));
		int have = stat(dest, &st) == 0 && st.st_size > 0;
		if (!have) {
			char *args[4] = { "thumb", v->id, dest, NULL };
			have = vault(args, NULL, 0) == 0;
		}
		if (have)
			rgb = load_scaled(dest, &w, &h, THUMB_PX);
	}
	vthumb_store(v->id, rgb, w, h);
	return 1;
}

/* /opt/state/DCIM/<name>, or "<stem> (n)<ext>" while that name is taken. */
static void restore_dest(const char *name, char *out, size_t n)
{
	size_t bl = strlen(name);
	const char *dot = strrchr(name, '.');
	if (dot && dot != name)
		bl = (size_t)(dot - name);
	const char *ext = dot && dot != name ? dot : "";
	struct stat st;
	for (int k = 0; k < 10000; k++) {
		if (!k)
			snprintf(out, n, "%s/%s", RESTORE_DIR, name);
		else
			snprintf(out, n, "%s/%.*s (%d)%s", RESTORE_DIR, (int)bl, name,
				 k, ext);
		if (stat(out, &st) != 0)
			return;
	}
	out[0] = 0;
}

static const char *fp_bin(void)
{
	const char *b = getenv("NOVA_FINGERPRINT_BIN");
	return (b && *b) ? b : "/usr/bin/nova-fingerprint";
}

/* `nova-fingerprint status` → "READY enrolled=N" (exit 0) with N > 0.
 * Cached for FP_STATUS_CACHE_MS so repeated taps never respawn it; only
 * called from the album's tap path, never from draw(). */
static int fp_ready_enrolled(void)
{
	static int valid, ready;
	static int64_t at;
	int64_t now = now_ms();
	if (valid && now >= at && now - at < FP_STATUS_CACHE_MS)
		return ready;
	valid = 1;
	at = now;
	ready = 0;
	if (fp_disabled)
		return ready;
	char out[160];
	char *argv[3] = { (char *)fp_bin(), "status", NULL };
	int rc = run_argv(argv, out, sizeof(out));
	if (rc == 127)
		fp_disabled = 1;
	if (rc == 0 && !strncmp(out, "READY", 5)) {
		int n = 0;
		if (sscanf(out, "READY enrolled=%d", &n) == 1)
			ready = n > 0;
	}
	return ready;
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

/* Remove the last (whole) UTF-8 character of s. */
static void utf8_pop(char *s)
{
	size_t l = strlen(s);
	while (l > 0 && ((unsigned char)s[l - 1] & 0xc0) == 0x80)
		l--;
	if (l > 0)
		s[l - 1] = 0;
}

/* Greedy word wrap of s to maxw px at scale; fills lines[] (160 bytes each,
 * at most maxl) and returns how many were used. A word wider than a line is
 * cut. The vault notices run to ~60 characters, too long for one line. */
static int wrap_text(const char *s, int maxw, int scale, char lines[][160],
		     int maxl)
{
	int n = 0;
	const char *p = s;
	while (*p && n < maxl) {
		while (*p == ' ')
			p++;
		if (!*p)
			break;
		char *dst = lines[n];
		dst[0] = 0;
		size_t dl = 0;
		const char *q = p;
		while (*q && dl + 2 < 160) {
			const char *w = q;
			while (*q && *q != ' ')
				q++;
			size_t wl = (size_t)(q - w);
			char probe[160];
			size_t pl = dl ? dl + 1 + wl : wl;
			if (pl >= sizeof(probe)) {
				q = w;
				break;
			}
			if (dl) {
				memcpy(probe, dst, dl);
				probe[dl] = ' ';
				memcpy(probe + dl + 1, w, wl);
			} else {
				memcpy(probe, w, wl);
			}
			probe[pl] = 0;
			if (nv_textw(scale, probe) > maxw) {
				q = w;      /* next line starts at this word */
				break;
			}
			memcpy(dst, probe, pl + 1);
			dl = pl;
			while (*q == ' ')
				q++;
		}
		if (!dl) {
			/* a single word wider than the line: take what fits */
			size_t wl = (size_t)(q - p);
			if (wl > 158)
				wl = 158;
			memcpy(dst, p, wl);
			dst[wl] = 0;
			while (dst[0] && nv_textw(scale, dst) > maxw)
				utf8_pop(dst);
			q = p + strlen(dst);
		}
		n++;
		p = q;
	}
	return n;
}

static void draw_toast(void)
{
	if (!toast_msg[0] || now_ms() > toast_until)
		return;
	char lines[3][160];
	int nl = wrap_text(toast_msg, W() - dp(24) - dp(28), 2, lines, 3);
	if (!nl)
		return;
	int tw = 0;
	for (int i = 0; i < nl; i++) {
		int w = nv_textw(2, lines[i]);
		if (w > tw)
			tw = w;
	}
	int bw = tw + dp(28);
	int lh = 16 * 2 + dp(4);          /* extra lines sit below the first */
	int bh = dp(38) + (nl - 1) * lh;
	int x = (W() - bw) / 2;
	/* same anchor as the single-line pill; more lines grow upwards */
	int y = (viewer ? H() - dp(100) : H() - bottom_h() - dp(52)) +
		dp(38) - bh;
	uint32_t bgc = nv_mix(NV_TEXT, NV_BG, 72);
	nv_rrect(x, y, bw, bh, bh / 2, bgc);
	for (int i = 0; i < nl; i++)
		nv_text(x + dp(14), y + (dp(38) - 16 * 2) / 2 + i * lh, 2, NV_BG,
			lines[i]);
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

/* Top of album row i (0 screenshots, 1 camera, 2 locked) on the Library tab;
 * tap() hit-tests the locked row against this very layout. */
#define LIB_ROW_H dp(74)
static int lib_album_row_y(int i)
{
	return top_h() + dp(4) + dp(86) + dp(20) + dp(44) +
	       i * (LIB_ROW_H + dp(10));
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

	nv_text(margin, lib_album_row_y(0) - dp(44), 3, NV_TEXT, "Album");
	y = lib_album_row_y(0);
	int shots = count_screenshots();
	int cams = count_camera();
	/* nvault counts the vault's image entries; 0 whenever it is not unlocked */
	const char *names[3] = { "Ảnh chụp màn hình", "Máy ảnh", "Đã khoá" };
	int counts[3] = { shots, cams > shots ? cams - shots : cams, nvault };
	static const unsigned aicp[3] = { IC_PHOTO, IC_CAMERA, IC_LOCK };
	for (int i = 0; i < 3; i++) {
		int rh = LIB_ROW_H;
		nv_rrect(margin, y, w, rh, dp(16), NV_PANEL);
		circle(margin + dp(36), y + rh / 2, dp(22), NV_PANEL2);
		mic(margin + dp(36), y + rh / 2, dp(26), aicp[i],
		    i == 2 ? NV_ACCENT : NV_DIM);
		nv_text(margin + dp(72), y + dp(10), 3, NV_TEXT, names[i]);
		char cbuf[48];
		snprintf(cbuf, sizeof(cbuf), "%d ảnh", counts[i]);
		nv_text(margin + dp(72), y + dp(42), 2, NV_DIM, cbuf);
		mic(W() - margin - dp(24), y + rh / 2, dp(24), IC_CHEVRON, NV_DIM);
		y += rh + dp(10);
	}
	draw_bottom();
}

/* What the viewer shows: a library photo (photos[cur]) or, after
 * open_vault_viewer(), the decrypted copy of vitems[cur_v]. Every viewer
 * read goes through these so nothing indexes photos[] for a vault item. */
static const struct photo *view_item(void)
{
	if (viewer_vault)
		return (cur_v >= 0 && cur_v < nvault) ? &vitems[cur_v].ph : NULL;
	return (cur >= 0 && cur < nphoto) ? &photos[cur] : NULL;
}

static int *view_fav(void)
{
	if (viewer_vault)
		return (cur_v >= 0 && cur_v < nvault) ? &vitems[cur_v].fav : NULL;
	return (cur >= 0 && cur < nphoto) ? &fav[cur] : NULL;
}

static void draw_info_panel(void)
{
	const struct photo *it = view_item();
	if (!viewer_info || !it)
		return;
	int w = W() - 2 * margin;
	int h = dp(180);
	int x = margin;
	int y = H() - dp(78) - dp(18) - h;
	nv_rrect(x, y, w, h, dp(18), NV_PANEL);
	nv_text(x + dp(20), y + dp(16), 3, NV_TEXT,
		trunc_text(it->name, w - dp(40), 3));
	char line[128];
	snprintf(line, sizeof(line), "%dx%d  ·  %.2f MB", fw, fh,
		 (double)it->size / 1e6);
	nv_text(x + dp(20), y + dp(56), 2, NV_DIM, line);
	char df[96];
	date_full(it->mtime, df, sizeof(df));
	nv_text(x + dp(20), y + dp(86), 2, NV_DIM, df);
	/* location: the scanned path, or the vault for a locked photo (its
	 * decrypted copy lives in a temp dir that is not worth showing) */
	nv_text(x + dp(20), y + dp(116), 2, NV_DIM,
		viewer_vault ? "Kho bảo mật"
			     : trunc_text(it->path, w - dp(40), 2));
	nv_text(x + dp(20), y + dp(146), 2, NV_ACCENT, "Thông tin ảnh");
}

static void draw_viewer(void)
{
	nv_fill(0, 0, W(), H(), 0x000000);
	const struct photo *it = view_item();
	int *vf = view_fav();
	int isfav = vf && *vf;
	if (full_img && it) {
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
	if (it) {
		char d[64];
		date_full(it->mtime, d, sizeof(d));
		int dw = nv_textw(2, d);
		nv_text((W() - dw) / 2, sbh + dp(8), 2, 0xFFFFFF, d);
		int namew = W() - 2 * margin - dp(150);
		mic(W() - margin - dp(76), sbh + dp(30), dp(32),
		    isfav ? IC_FAVORITE : IC_FAVORITE_BORDER,
		    isfav ? 0xFF6B6B : 0xFFFFFF);
		mic(W() - margin - dp(24), sbh + dp(30), dp(32),
		    IC_MORE, 0xFFFFFF);
		int nw = nv_textw(2, it->name);
		int nx = (W() - nw) / 2;
		if (nx < margin + dp(48))
			nx = margin + dp(48);
		nv_text(nx, sbh + dp(34), 2, 0xC8C8CE,
			trunc_text(it->name, namew, 2));
	}

	int by = H() - dp(78);
	nv_fill(0, by, W(), dp(78), 0x080808);
	/* slot 0: "Khoá" moves the photo into the vault, or "Mở khoá" restores
	 * it when the viewer is showing a vault item; the rest is unchanged */
	unsigned cp[4] = { IC_LOCK, IC_EDIT, IC_FAVORITE, IC_INFO };
	const char *labels[4] = { "Khoá", "Sửa", "Yêu thích", "Thông tin" };
	if (viewer_vault) {
		cp[0] = IC_LOCK_OPEN;
		labels[0] = "Mở khoá";
	}
	for (int i = 0; i < 4; i++) {
		int cx = W() / 8 + i * (W() / 4);
		int isinfo = i == 3 && viewer_info;
		uint32_t col = i == 2 && isfav ? 0xFF6B6B
						   : (isinfo ? NV_ACCENT : 0xFFFFFF);
		unsigned c = i == 2 && isfav ? IC_FAVORITE : cp[i];
		mic(cx, by + dp(26), dp(30), c, col);
		int lw = nv_textw(2, labels[i]);
		nv_text(cx - lw / 2, by + dp(50), 2, col, labels[i]);
	}
	draw_info_panel();
}

/* ---------------- "Đã khoá" album ---------------- */

static int lock_top_h(void) { return sbh + dp(64); }

static int lock_total_h(void)
{
	int rows = (nvault + COLS - 1) / COLS;
	return rows * (grid_cell() + grid_gap()) + dp(8);
}

static int lock_max_scroll(void)
{
	int gh = H() - lock_top_h() - bottom_h();
	int maxs = lock_total_h() - gh;
	return maxs > 0 ? maxs : 0;
}

static void lock_clamp_scroll(void)
{
	int maxs = lock_max_scroll();
	if (lock_scroll > maxs)
		lock_scroll = maxs;
	if (lock_scroll < 0)
		lock_scroll = 0;
}

/* Grid cell under (x, y), or -1. Shares the main grid's geometry (4 columns,
 * gap px margins) but has no date headers. */
static int lock_cell_index(int x, int y)
{
	int cell = grid_cell(), gap = grid_gap();
	if (x < gap || y < lock_top_h() || y >= H() - bottom_h())
		return -1;
	int sy = y - lock_top_h() + lock_scroll;
	int row = sy / (cell + gap);
	int col = (x - gap) / (cell + gap);
	if (col < 0 || col >= COLS || sy - row * (cell + gap) > cell)
		return -1;
	int idx = row * COLS + col;
	return idx < nvault ? idx : -1;
}

/* Long-press info: name, size and date of one locked item above the tab bar. */
static void draw_lock_info(void)
{
	if (lock_info < 0 || lock_info >= nvault || now_ms() > lock_info_until)
		return;
	const struct photo *p = &vitems[lock_info].ph;
	int w = W() - 2 * margin, h = dp(84);
	int x = margin, y = H() - bottom_h() - h - dp(12);
	nv_rrect(x, y, w, h, dp(16), NV_PANEL);
	nv_text(x + dp(16), y + dp(12), 3, NV_TEXT,
		trunc_text(p->name, w - dp(32), 3));
	char line[128], df[96];
	date_full(p->mtime, df, sizeof(df));
	snprintf(line, sizeof(line), "%.2f MB  ·  %s  ·  Kho bảo mật",
		 (double)p->size / 1e6, df);
	nv_text(x + dp(16), y + dp(50), 2, NV_DIM,
		trunc_text(line, w - dp(32), 2));
}

static void draw_locked_album(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	int th = lock_top_h();
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
	mic(margin + dp(8), sbh + dp(32), dp(34), IC_BACK, NV_TEXT);
	mic(margin + dp(56), sbh + dp(32), dp(28), IC_LOCK, NV_ACCENT);
	nv_text(margin + dp(80), sbh + dp(12), 4, NV_TEXT, "Đã khoá");
	char sub[64];
	snprintf(sub, sizeof(sub), "%d ảnh  ·  Kho bảo mật", nvault);
	nv_text(margin + dp(80), sbh + dp(46), 2, NV_DIM, sub);

	int gy = th, gh = H() - th - bottom_h();
	int cell = grid_cell(), gap = grid_gap();
	lock_clamp_scroll();
	for (int i = 0; i < nvault; i++) {
		int x = gap + (i % COLS) * (cell + gap);
		int y = gy + (i / COLS) * (cell + gap) - lock_scroll;
		if (y + cell <= gy || y >= gy + gh)
			continue;
		int tw = 0, thh = 0;
		unsigned char *t = vthumb_for(i, &tw, &thh);
		if (t && tw > 0 && thh > 0) {
			draw_rgb_cover(x, y, cell, cell, t, tw, thh, dp(8), gy, gy + gh);
		} else {
			nv_rrect(x, y, cell, cell, dp(8), NV_PANEL2);
			mic(x + cell / 2, y + cell / 2, dp(30), IC_IMAGE, NV_DIM);
		}
		if (i == lock_info)
			nv_rrect_outline(x, y, cell, cell, dp(8), dp(2), NV_ACCENT);
	}
	if (!nvault) {
		mic(W() / 2, gy + dp(130), dp(70), IC_LOCK, NV_FAINT);
		nv_text_center(gy + dp(190), 3, NV_TEXT, "Chưa có ảnh khoá");
		nv_text_center(gy + dp(228), 2, NV_DIM,
			       "Nhấn Khoá khi đang xem ảnh để chuyển vào đây");
	}
	draw_lock_info();
	draw_bottom();
}

/* Fingerprint prompt painted while `nova-fingerprint verify` waits. */
static void draw_fp_overlay(void)
{
	int w = W() - 2 * dp(36), h = dp(260);
	int x = dp(36), y = (H() - h) / 2;
	nv_fill(0, 0, W(), H(), nv_mix(NV_BG, 0x000000, 55));
	nv_rrect(x, y, w, h, dp(28), NV_PANEL);
	int cx = W() / 2, cy = y + dp(78);
	int pulse = (int)(now_ms() / 500) % 2;
	circle(cx, cy, dp(44), pulse ? NV_ACCENT_SOFT : NV_ACCENT);
	mic(cx, cy, dp(48), IC_FINGERPRINT, pulse ? NV_ACCENT : NV_ON_ACCENT);
	nv_text_center(y + dp(150), 3, NV_TEXT, "Chạm ngón tay lên cảm biến…");
	nv_text_center(y + dp(196), 2, NV_DIM, "Chạm để huỷ");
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
	else if (locked_album)
		draw_locked_album();
	else if (tab == 1)
		draw_search_tab();
	else if (tab == 2)
		draw_library_tab();
	else
		draw_grid();
	if (fp_overlay)
		draw_fp_overlay();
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
	viewer_vault = 0;
	load_full(cur);
	viewer = 1;
}

/* ---- vault viewer and actions ("Khoá" / "Mở khoá") ---- */

static void close_vault_viewer(void)
{
	viewer = 0;
	viewer_vault = 0;
	viewer_info = 0;
	/* The decrypted copy sits in the vault's RAM run dir; drop it as soon
	 * as the viewer lets go of it. */
	if (view_path[0]) {
		unlink(view_path);
		view_path[0] = 0;
	}
	free(full_img);
	full_img = NULL;
	fw = fh = 0;
}

/* `nova-vault open ID` decrypts vitems[i] into the RAM run dir and prints
 * the path; decode it full-size for the viewer. Returns 0 on success. */
static int vault_viewer_load(int i)
{
	if (i < 0 || i >= nvault)
		return -1;
	if (view_path[0]) {
		unlink(view_path);
		view_path[0] = 0;
	}
	char out[800];
	char *args[] = { "open", vitems[i].id, NULL };
	int rc = vault(args, out, sizeof(out));
	if (rc != 0) {
		free(full_img);
		full_img = NULL;
		fw = fh = 0;
		vault_dirty = 1;
		if (rc == 3)
			toast("Kho bảo mật đang khoá");
		return -1;
	}
	size_t l = strlen(out);
	while (l && (out[l - 1] == '\n' || out[l - 1] == '\r'))
		out[--l] = 0;
	if (out[0] != '/' || l >= sizeof(view_path)) {
		free(full_img);
		full_img = NULL;
		fw = fh = 0;
		return -1;
	}
	snprintf(view_path, sizeof(view_path), "%s", out);
	load_full_path(view_path);
	return full_img ? 0 : -1;
}

static void open_vault_viewer(int i)
{
	if (i < 0 || i >= nvault)
		return;
	cur_v = i;
	chrome = 1;
	viewer_info = 0;
	viewer_vault = 1;
	if (vault_viewer_load(i) != 0) {
		viewer_vault = 0;
		toast("Không mở được ảnh");
		return;
	}
	viewer = 1;
}

/* "Khoá" in the viewer: seal the photo into the vault. nova-vault deletes
 * the source once it is sealed; a small BMP thumbnail rides along so the
 * "Đã khoá" album has something to show without another decrypt. */
static void vault_lock_current(void)
{
	if (cur < 0 || cur >= nphoto)
		return;
	int st = vault_status();
	vault_state = st;
	if (st == VS_LOCKED) {
		toast("Kho bảo mật đang khoá — nhập mật mã màn hình để mở khoá");
		return;
	}
	if (st == VS_INIT) {
		toast("Chưa có kho bảo mật — tạo trong Cài đặt › Face ID & Mật mã");
		return;
	}
	if (st != VS_UNLOCKED) {
		toast("nova-vault không có trên máy");
		return;
	}
	char path[512];
	snprintf(path, sizeof(path), "%s", photos[cur].path);
	int have_thumb = make_thumb_bmp(path, LOCK_THUMB_FILE) == 0;
	char *args[6];
	int n = 0;
	args[n++] = "add";
	if (have_thumb) {
		args[n++] = "--thumb";
		args[n++] = LOCK_THUMB_FILE;
	}
	args[n++] = path;
	args[n] = NULL;
	int rc = vault(args, NULL, 0);
	if (have_thumb)
		unlink(LOCK_THUMB_FILE);
	if (rc != 0) {
		toast(rc == 3 ? "Kho bảo mật đang khoá" : "Không khoá được ảnh");
		if (rc == 3) {
			vault_dirty = 1;
			vault_refresh();
		}
		return;
	}
	viewer = 0;
	viewer_info = 0;
	vault_dirty = 1;
	scan_all();
	vault_refresh();
	toast("Đã khoá ảnh vào kho bảo mật");
}

/* "Mở khoá" in a vault item's viewer: decrypt back into DCIM under a free
 * name, then drop it from the vault. */
static void vault_restore_current(void)
{
	if (cur_v < 0 || cur_v >= nvault)
		return;
	char dest[700];
	restore_dest(vitems[cur_v].ph.name, dest, sizeof(dest));
	if (!dest[0]) {
		toast("Không tạo được tên tệp");
		return;
	}
	char id[33];
	snprintf(id, sizeof(id), "%s", vitems[cur_v].id);
	char *args[] = { "extract", id, dest, NULL };
	int rc = vault(args, NULL, 0);
	if (rc != 0) {
		toast(rc == 3 ? "Kho bảo mật đang khoá" : "Không khôi phục được ảnh");
		vault_dirty = 1;
		return;
	}
	char *rargs[] = { "remove", id, NULL };
	int rr = vault(rargs, NULL, 0);
	close_vault_viewer();
	vault_dirty = 1;
	scan_all();
	vault_refresh();
	if (rr == 0)
		toast("Đã mở khoá ảnh — trả về DCIM");
	else
		toast("Đã khôi phục ảnh nhưng chưa gỡ khỏi kho");
}

/* Library tab → "Đã khoá": needs the vault unlocked (it was opened by the
 * lock-screen passcode) and, when fingerprints are enrolled, a finger tap
 * in this foreground session. */
static void open_locked_album(void)
{
	vault_dirty = 1;
	vault_refresh();
	if (vault_state == VS_LOCKED) {
		toast("Kho bảo mật đang khoá — nhập mật mã màn hình hoặc mở trong Tệp");
		return;
	}
	if (vault_state == VS_INIT) {
		toast("Chưa có kho bảo mật — tạo trong Cài đặt › Face ID & Mật mã");
		return;
	}
	if (vault_state != VS_UNLOCKED) {
		toast("nova-vault không có trên máy");
		return;
	}
	if (!vault_gate_ok && fp_ready_enrolled()) {
		fp_overlay = 1;
		draw();
		char *argv[] = { (char *)fp_bin(), "verify", "--timeout", "15000", NULL };
		int rc = run_argv(argv, NULL, 0);
		fp_overlay = 0;
		if (rc != 0) {
			toast(rc == 2 ? "Không dùng được cảm biến vân tay"
				      : "Vân tay không khớp");
			return;
		}
		vault_gate_ok = 1;
	}
	locked_album = 1;
	lock_scroll = 0;
	lock_info = -1;
}

static void viewer_step(int delta)
{
	if (viewer_vault) {
		int i = cur_v + delta;
		if (i < 0)
			i = 0;
		if (i >= nvault)
			i = nvault - 1;
		if (i == cur_v)
			return;
		cur_v = i;
		chrome = 1;
		viewer_info = 0;
		if (vault_viewer_load(cur_v) != 0)
			toast("Không mở được ảnh");
		return;
	}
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
			if (viewer_vault)
				close_vault_viewer();
			else {
				viewer = 0;
				viewer_info = 0;
			}
			return;
		}
		if (x > W() - margin - dp(100) && x < W() - margin - dp(50)) {
			int *vf = view_fav();
			if (vf) {
				*vf = !*vf;
				toast(*vf ? "Đã thêm vào yêu thích"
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
			/* "Khoá" a library photo, or "Mở khoá" a vault item */
			if (viewer_vault)
				vault_restore_current();
			else
				vault_lock_current();
		} else if (slot == 1) {
			toast("Chưa hỗ trợ chỉnh sửa");
		} else if (slot == 2) {
			int *vf = view_fav();
			if (vf) {
				*vf = !*vf;
				toast(*vf ? "Đã thêm vào yêu thích"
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
	if (locked_album && y < H() - bottom_h()) {
		lock_info = -1;
		if (y < lock_top_h()) {
			/* header: back arrow leaves the album, the rest is inert */
			if (x < margin + dp(56))
				locked_album = 0;
			return;
		}
		int idx = lock_cell_index(x, y);
		if (idx >= 0)
			open_vault_viewer(idx);
		return;
	}
	if (y >= H() - bottom_h()) {
		locked_album = 0;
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
		if (y < top_h() + dp(100)) {
			tab = 0;
			return;
		}
		/* album rows: 0 screenshots, 1 camera, 2 "Đã khoá" */
		int ly = lib_album_row_y(2);
		if (y >= ly && y < ly + LIB_ROW_H) {
			open_locked_album();
			return;
		}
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
	/* Back in the foreground: the vault may have been locked while we
	 * were away (screen lock), and the album gate starts over. */
	vault_gate_ok = 0;
	vault_dirty = 1;
	vault_refresh();
	draw();
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_BACK:
		if (viewer) {
			if (viewer_vault)
				close_vault_viewer();
			else {
				viewer = 0;
				viewer_info = 0;
			}
		} else if (locked_album) {
			locked_album = 0;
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
		if (!viewer && locked_album) {
			lock_scroll += (H() - lock_top_h() - bottom_h()) / 2;
			lock_clamp_scroll();
		} else if (!viewer && tab == 0) {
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
		if (!viewer && locked_album) {
			lock_scroll -= (H() - lock_top_h() - bottom_h()) / 2;
			lock_clamp_scroll();
		} else if (!viewer && tab == 0) {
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
	vault_dirty = 1;
	vault_refresh();
	draw();
	while (running) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		if (ev == NV_EV_TAP) {
			tap(x, y);
			draw();
		} else if (ev == NV_EV_LONG) {
			/* Long-press in the "Đã khoá" album: brief info card. */
			if (!viewer && locked_album) {
				int idx = lock_cell_index(x, y);
				if (idx >= 0) {
					lock_info = idx;
					lock_info_until = now_ms() + 2500;
					draw();
				}
			}
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
			if (running)
				draw();
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else {
			int pending = thumb_q.n || (locked_album && vthumb_q.n);
			nv_wait(pending ? 16 : 40);
			debug_cmd();
			debug_frame();
			if (thumb_load_one())
				draw();
			if (locked_album && vthumb_load_one())
				draw();
			if (vault_dirty || now_ms() - vault_at >= 2000) {
				vault_at = now_ms();
				if (vault_refresh())
					draw();
			}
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
