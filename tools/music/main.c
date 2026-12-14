/* nova-music - music library and player for NovaLinux.
 *
 * Scans /opt/music for MP3/WAV files, plays them through mpg123 / aplay and
 * keeps a proper player state (play, pause, next, prev) with a now-playing
 * bar. The violet kernel currently exposes no ALSA soundcard, so the app
 * reports that condition instead of pretending to play.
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
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "nova-ui.h"

#define MAX_SONGS 1024
#define MUSIC_DIR "/opt/music"

static int ui_u;
static int margin, sbh;
static int running = 1;

static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }
static int top_h(void) { return sbh + dp(52); }
static int bar_h(void) { return dp(96); }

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
	toast_until = now_ms() + 2800;
}

struct song {
	char path[512];
	char name[128];
	long long size;
};

static struct song songs[MAX_SONGS];
static int nsong;
static int scroll_px;

static pid_t player_pid = -1;
static int player_paused;
static int player_was_stopped;
static int64_t player_t0;
static int cur = -1;
static int audio_ok = 1;

static int ends_ci(const char *s, const char *suf)
{
	size_t ls = strlen(s), lf = strlen(suf);
	if (ls < lf)
		return 0;
	return strcasecmp(s + ls - lf, suf) == 0;
}

static int is_audio(const char *name)
{
	return ends_ci(name, ".mp3") || ends_ci(name, ".wav");
}

static int song_cmp(const void *pa, const void *pb)
{
	const struct song *a = pa, *b = pb;
	return strcasecmp(a->name, b->name);
}

static void scan_dir(const char *dir, int depth)
{
	if (nsong >= MAX_SONGS || depth > 3)
		return;
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) && nsong < MAX_SONGS) {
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
		if (!is_audio(de->d_name))
			continue;
		struct song *s = &songs[nsong];
		snprintf(s->path, sizeof(s->path), "%s", p);
		snprintf(s->name, sizeof(s->name), "%s", de->d_name);
		s->size = (long long)st.st_size;
		nsong++;
	}
	closedir(d);
}

static void scan_all(void)
{
	nsong = 0;
	scan_dir(MUSIC_DIR, 0);
	qsort(songs, nsong, sizeof(songs[0]), song_cmp);
	scroll_px = 0;
}

static int audio_present(void)
{
	DIR *d = opendir("/dev/snd");
	if (!d)
		return 0;
	int ok = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (!strncmp(de->d_name, "pcmC", 4)) {
			ok = 1;
			break;
		}
	}
	closedir(d);
	return ok;
}

/* ---------------- player ---------------- */

static void player_start(int i);

static void player_reap(void)
{
	if (player_pid <= 0)
		return;
	int st = 0;
	pid_t r = waitpid(player_pid, &st, WNOHANG);
	if (r != player_pid)
		return;
	pid_t done = player_pid;
	player_pid = -1;
	int paused = player_paused;
	player_paused = 0;
	if (player_was_stopped) {
		player_was_stopped = 0;
		return;
	}
	(void)done;
	if (paused)
		return;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
		/* natural end: advance */
		if (nsong > 1 && cur >= 0) {
			int nx = (cur + 1) % nsong;
			cur = nx;
			player_start(cur);
		}
		return;
	}
	if (now_ms() - player_t0 < 1500) {
		audio_ok = 0;
		toast("Không phát được: thiết bị âm thanh chưa sẵn sàng");
	}
}

static void player_stop(void)
{
	if (player_pid > 0) {
		player_was_stopped = 1;
		kill(player_pid, SIGKILL);
		int st;
		waitpid(player_pid, &st, 0);
		player_pid = -1;
		player_paused = 0;
	}
}

void player_start(int i);

void player_start(int i)
{
	if (i < 0 || i >= nsong)
		return;
	player_stop();
	const struct song *s = &songs[i];
	pid_t p = fork();
	if (p < 0) {
		toast("Không tạo được tiến trình phát");
		return;
	}
	if (p == 0) {
		setsid();
		int dn = open("/dev/null", O_RDWR);
		if (dn >= 0) {
			dup2(dn, 0);
			dup2(dn, 1);
			dup2(dn, 2);
			if (dn > 2)
				close(dn);
		}
		if (ends_ci(s->name, ".wav"))
			execlp("aplay", "aplay", "-q", s->path, (char *)NULL);
		else
			execlp("mpg123", "mpg123", "-q", s->path, (char *)NULL);
		_exit(127);
	}
	player_pid = p;
	player_paused = 0;
	player_was_stopped = 0;
	player_t0 = now_ms();
	cur = i;
}

static void player_toggle(void)
{
	if (cur < 0)
		return;
	if (player_pid <= 0) {
		player_start(cur);
		return;
	}
	if (player_paused) {
		kill(player_pid, SIGCONT);
		player_paused = 0;
	} else {
		kill(player_pid, SIGSTOP);
		player_paused = 1;
	}
}

static void player_step(int delta)
{
	if (!nsong)
		return;
	int i = cur < 0 ? 0 : cur + delta;
	if (i < 0)
		i = nsong - 1;
	if (i >= nsong)
		i = 0;
	player_start(i);
}

/* ---------------- drawing ---------------- */

static const char *trunc_text(const char *s, int maxw, int scale)
{
	static char out[256];
	snprintf(out, sizeof(out), "%s", s);
	while (out[0] && nv_textw(scale, out) > maxw)
		out[strlen(out) - 1] = 0;
	return out;
}

static void note_glyph(int x, int y, int sz, uint32_t col)
{
	int r = sz / 5;
	nv_fill(x + r, y + sz - r, r + dp(2), r, col);
	nv_fill(x + sz / 2, y + r, sz / 10, sz - 2 * r, col);
	nv_fill(x + sz / 2, y + r, sz / 2, sz / 8, col);
}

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

static void draw_top(void)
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
	nv_text(tx, sbh + dp(2), 2, NV_TEXT, "Music");
	char sub[96];
	if (nsong)
		snprintf(sub, sizeof(sub), "%d bài · %s", nsong, MUSIC_DIR);
	else
		snprintf(sub, sizeof(sub), "Chưa có tệp nhạc");
	nv_text(tx, sbh + dp(30), 1, NV_DIM, sub);
}

static void draw_bar(void)
{
	int bh = bar_h();
	int by = H() - bh;
	nv_fill(0, by, W(), bh, NV_PANEL);
	nv_fill(0, by, W(), dp(1), NV_DIVIDER);

	int bs = dp(44);
	int cy = by + bh / 2;

	/* prev */
	int px = margin + dp(6);
	nv_rrect(px, cy - bs / 2, bs, bs, bs / 2, NV_PANEL2);
	nv_fill(px + dp(12), cy - dp(6), dp(8), dp(12), NV_TEXT);
	nv_fill(px + dp(24), cy - dp(6), dp(8), dp(12), NV_TEXT);

	/* play / pause */
	int mx = W() / 2 - bs / 2;
	int playing = player_pid > 0 && !player_paused;
	nv_rrect(mx, cy - bs / 2, bs, bs, bs / 2, NV_ACCENT);
	if (playing) {
		nv_fill(mx + dp(14), cy - dp(8), dp(5), dp(16), NV_ON_ACCENT);
		nv_fill(mx + dp(24), cy - dp(8), dp(5), dp(16), NV_ON_ACCENT);
	} else {
		int t = dp(8);
		for (int i = 0; i < t; i++)
			nv_fill(mx + dp(16) + i, cy - t + i, 1, 2 * (t - i),
				NV_ON_ACCENT);
	}

	/* next */
	int nx = W() - margin - dp(6) - bs;
	nv_rrect(nx, cy - bs / 2, bs, bs, bs / 2, NV_PANEL2);
	nv_fill(nx + dp(13), cy - dp(6), dp(8), dp(12), NV_TEXT);
	nv_fill(nx + dp(25), cy - dp(6), dp(8), dp(12), NV_TEXT);

	/* title */
	int tx0 = px + bs + dp(12);
	int tw = nx - tx0 - dp(16);
	const char *label = cur >= 0 && cur < nsong ? songs[cur].name :
			    "Chọn một bài hát";
	nv_text(tx0, cy - dp(18), 2, NV_TEXT, trunc_text(label, tw, 2));
	const char *st = playing ? "Đang phát" :
			 player_paused ? "Tạm dừng" :
			 cur >= 0 ? "Sẵn sàng" : "Chưa phát";
	nv_text(tx0, cy + dp(8), 1,
		playing ? NV_DONE : NV_DIM, st);
	if (!audio_ok) {
		nv_text(tx0, cy + dp(24), 1, NV_WARN,
			"không có thiết bị âm thanh");
	}
}

static void draw_list(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_top();

	int ly = top_h() + dp(4);
	int lh = H() - bar_h() - ly - dp(6);
	int rh = dp(60);
	int maxs = nsong * rh - lh;
	if (maxs < 0)
		maxs = 0;
	if (scroll_px > maxs)
		scroll_px = maxs;
	if (scroll_px < 0)
		scroll_px = 0;

	for (int i = scroll_px / rh; i < nsong; i++) {
		int y = ly + i * rh - scroll_px;
		if (y >= ly + lh)
			break;
		if (y + rh <= ly)
			continue;
		if (i == cur)
			nv_fill(0, y, W(), rh, NV_ACCENT_SOFT);
		else if (i & 1)
			nv_fill(0, y, W(), rh, NV_PANEL);
		int ps = dp(38);
		int pxx = margin + dp(4);
		int pyy = y + (rh - ps) / 2;
		nv_rrect(pxx, pyy, ps, ps, ps / 2, NV_PANEL2);
		note_glyph(pxx + dp(8), pyy + dp(8), ps - dp(16), NV_ACCENT2);

		char meta[32];
		snprintf(meta, sizeof(meta), "%.1f MB",
			 (double)songs[i].size / 1e6);
		int tw = W() - (pxx + ps + dp(12)) - margin - dp(110);
		nv_text(pxx + ps + dp(12), y + dp(6), 2, NV_TEXT,
			trunc_text(songs[i].name, tw, 2));
		nv_text_right(W() - margin, y + dp(22), 1, NV_FAINT, meta);
		nv_fill(margin, y + rh - dp(1), W() - 2 * margin, dp(1),
			NV_DIVIDER);
	}

	if (!nsong) {
		nv_text_center(H() / 2 - dp(30), 2, NV_DIM,
			       "Chưa có nhạc trong /opt/music");
		nv_text_center(H() / 2 + dp(10), 1, NV_FAINT,
			       "Chép tệp .mp3 hoặc .wav vào /opt/music");
	}
	if (maxs > 0) {
		int sb_h = lh * lh / (nsong * rh);
		if (sb_h < dp(30))
			sb_h = dp(30);
		int sb_y = ly + scroll_px * (lh - sb_h) / maxs;
		nv_rrect(W() - dp(5), sb_y, dp(3), sb_h, dp(2), NV_BORDER);
	}
	draw_bar();
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(40);
	int y = H() - bar_h() - h - dp(16);
	int w = W() - 2 * margin;
	nv_rrect(margin, y, w, h, dp(8), NV_PANEL2);
	nv_text_center(y + (h - dp(17)) / 2, 2, NV_TEXT, toast_msg);
}

#define DBG_DIR "/opt/state/debug"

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
	draw_list();
	draw_toast();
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

static void tap(int x, int y)
{
	player_reap();
	if (in_top_back(x, y)) {
		running = 0;
		return;
	}
	int bh = bar_h();
	if (y >= H() - bh) {
		int bs = dp(44);
		int cy = H() - bh + bh / 2;
		int dx;
		dx = x - (margin + dp(6) + bs / 2);
		if (dx * dx + (y - cy) * (y - cy) <= bs * bs)
			player_step(-1);
		dx = x - W() / 2;
		if (dx * dx + (y - cy) * (y - cy) <= bs * bs)
			player_toggle();
		dx = x - (W() - margin - dp(6) - bs / 2);
		if (dx * dx + (y - cy) * (y - cy) <= bs * bs)
			player_step(1);
		if (y >= H() - bh)
			return;
	}
	int ly = top_h() + dp(4);
	if (y < ly)
		return;
	int i = (y - ly + scroll_px) / dp(60);
	if (i >= 0 && i < nsong)
		player_start(i);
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
	case NV_GESTURE_SCROLL_UP: {
		int lh = H() - bar_h() - top_h() - dp(10);
		int maxs = nsong * dp(60) - lh;
		if (maxs < 0)
			maxs = 0;
		scroll_px += lh / 2;
		if (scroll_px > maxs)
			scroll_px = maxs;
		break;
	}
	case NV_GESTURE_SCROLL_DOWN: {
		int lh = H() - bar_h() - top_h() - dp(10);
		scroll_px -= lh / 2;
		if (scroll_px < 0)
			scroll_px = 0;
		break;
	}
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

	audio_ok = audio_present();
	scan_all();
	draw();
	while (running) {
		int x = 0, y = 0;
		debug_cmd();
		int ev = nv_poll(&x, &y);
		int was_pid = player_pid;
		player_reap();
		if (ev == NV_EV_TAP) {
			tap(x, y);
			draw();
		} else if (ev == NV_EV_GESTURE) {
			gesture(nv_gesture_kind());
			if (running)
				draw();
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else if (player_pid > 0) {
			/* playing: keep the status label fresh */
			nv_wait(150);
			draw();
		} else if (toast_until && now_ms() >= toast_until) {
			toast_until = 0;
			draw();
		} else if (was_pid != player_pid) {
			draw();
		} else {
			nv_wait(60);
			debug_frame();
		}
	}
	player_stop();
	return 0;
}
