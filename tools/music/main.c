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
static int64_t played_ms, play_since;
static int shuffle_on, repeat_on;
static int player_view;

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

static int next_index(int delta)
{
	if (nsong <= 0)
		return -1;
	if (shuffle_on && nsong > 1) {
		unsigned h = (unsigned)time(NULL) ^ (unsigned)(now_ms() >> 2) | 1u;
		int nx = cur;
		for (int t = 0; t < 8 && nx == cur; t++) {
			h = h * 1664525u + 1013904223u;
			nx = (int)((h >> 16) % (unsigned)nsong);
		}
		if (nx == cur)
			nx = (cur + 1) % nsong;
		return nx;
	}
	int i = cur < 0 ? (delta >= 0 ? 0 : nsong - 1) : cur + delta;
	if (i < 0)
		i = nsong - 1;
	if (i >= nsong)
		i = 0;
	return i;
}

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
		/* natural end: advance (or repeat-one) */
		if ((nsong > 1 || repeat_on) && cur >= 0) {
			int nx = repeat_on ? cur : next_index(1);
			if (nx >= 0) {
				cur = nx;
				player_start(cur);
			}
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
	played_ms = 0;
	play_since = player_t0;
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
		play_since = now_ms();
	} else {
		played_ms += now_ms() - play_since;
		kill(player_pid, SIGSTOP);
		player_paused = 1;
	}
}

static void player_step(int delta)
{
	if (!nsong)
		return;
	int i = next_index(delta);
	if (i >= 0)
		player_start(i);
}

/* ---------------- drawing ---------------- */

#define IC_SEARCH 0xE8B6
#define IC_MORE 0xE5D4
#define IC_BACK 0xE5C4
#define IC_NOTE 0xE405
#define IC_PLAY 0xE037
#define IC_PAUSE 0xE034
#define IC_PREV 0xE045
#define IC_NEXT 0xE044
#define IC_SHUFFLE 0xE043
#define IC_REPEAT 0xE040
#define IC_QUEUE 0xE03D
#define IC_LYRICS 0xEC0B
#define IC_EQUALIZER 0xE01D
#define IC_CHEVRON 0xE5CC

static const char *trunc_text(const char *s, int maxw, int scale)
{
	static char out[256];
	snprintf(out, sizeof(out), "%s", s);
	while (out[0] && nv_textw(scale, out) > maxw)
		out[strlen(out) - 1] = 0;
	return out;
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

static void mic(int cx, int cy, int size, uint32_t cp, uint32_t col)
{
	nv_icon(cx, cy, size, col, cp);
}

static uint32_t hue_color(unsigned h, int sat, int val)
{
	int c = val * sat / 100;
	int hp = (int)(h % 120);
	int x = c * (hp < 60 ? hp : 120 - hp) / 60;
	int m = val - c;
	int r, g, b;
	switch (h / 60) {
	case 0: r = c; g = x; b = 0; break;
	case 1: r = x; g = c; b = 0; break;
	case 2: r = 0; g = c; b = x; break;
	case 3: r = 0; g = x; b = c; break;
	case 4: r = x; g = 0; b = c; break;
	default: r = c; g = 0; b = x; break;
	}
	return ((uint32_t)(r + m) << 16) | ((uint32_t)(g + m) << 8) |
	       (uint32_t)(b + m);
}

static uint32_t color_hash(const char *s)
{
	unsigned h = 2166136261u;
	for (; *s; s++) {
		h ^= (unsigned char)*s;
		h *= 16777619u;
	}
	return hue_color(h % 360, 58, 66);
}

static void split_song(const char *name, char *title, int tn, char *artist,
		       int an)
{
	char tmp[160];
	snprintf(tmp, sizeof(tmp), "%s", name);
	char *dot = strrchr(tmp, '.');
	if (dot && dot != tmp)
		*dot = 0;
	char *sep = strstr(tmp, " - ");
	if (sep) {
		*sep = 0;
		snprintf(artist, an, "%s", tmp);
		snprintf(title, tn, "%s", sep + 3);
	} else {
		snprintf(title, tn, "%s", tmp);
		snprintf(artist, an, "Chưa rõ nghệ sĩ");
	}
}

static int64_t current_elapsed(void)
{
	if (player_pid > 0 && !player_paused)
		return played_ms + (now_ms() - play_since);
	return played_ms;
}

static void fmt_elapsed(int64_t ms, char *out, int n)
{
	if (ms < 0)
		ms = 0;
	snprintf(out, n, "%lld:%02lld", (long long)(ms / 60000),
		 (long long)((ms / 1000) % 60));
}

static int song_playing(void)
{
	return cur >= 0 && cur < nsong && player_pid > 0 && !player_paused;
}

static void draw_header(void)
{
	nv_fill(0, 0, W(), top_h(), NV_BG);
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
	int iy = sbh + dp(30);
	mic(margin + dp(12), iy, dp(34), IC_BACK, NV_TEXT);
	nv_text(margin + dp(56), sbh + dp(10), 5, NV_TEXT, "Âm nhạc");
	mic(W() - margin - dp(74), iy, dp(34), IC_SEARCH, NV_DIM);
	mic(W() - margin - dp(24), iy, dp(34), IC_MORE, NV_DIM);
}

static void draw_mini_bar(void)
{
	int bh = bar_h();
	int by = H() - bh;
	int cy = by + bh / 2;
	nv_fill(0, by, W(), bh, NV_PANEL);
	nv_fill(0, by, W(), 1, NV_DIVIDER);
	uint32_t ac = cur >= 0 && cur < nsong ? color_hash(songs[cur].path)
					      : (uint32_t)NV_ACCENT;
	int d = dp(48);
	int tx = margin + dp(4);
	nv_rrect(tx, cy - d / 2, d, d, dp(14), nv_mix(ac, 0x000000, 80));
	mic(tx + d / 2, cy, dp(24), IC_NOTE, 0xFFFFFF);

	int play_x = W() - margin - dp(72);
	int next_x = W() - margin - dp(20);
	int text_x = tx + d + dp(14);
	int maxw = play_x - dp(30) - text_x - dp(10);
	char title[128], artist[128];
	if (cur >= 0 && cur < nsong) {
		split_song(songs[cur].name, title, sizeof(title), artist,
			   sizeof(artist));
		nv_text(text_x, cy - dp(24), 3, NV_TEXT,
			trunc_text(title, maxw, 3));
		nv_text(text_x, cy + dp(8), 2, NV_DIM,
			trunc_text(song_playing() ? "Đang phát" : player_paused ?
				   "Tạm dừng" : "Sẵn sàng", maxw, 2));
	} else {
		nv_text(text_x, cy - dp(24), 3, NV_TEXT,
			trunc_text("Chọn một bài hát", maxw, 3));
		nv_text(text_x, cy + dp(8), 2, NV_DIM,
			trunc_text(nsong ? "Nhấn để phát" : "Chưa có nhạc", maxw, 2));
	}

	circle(play_x, cy, dp(24), NV_ACCENT);
	mic(play_x, cy, dp(26),
	    song_playing() ? IC_PAUSE : IC_PLAY, NV_ON_ACCENT);
	mic(next_x, cy, dp(28), IC_NEXT, NV_TEXT);
}

static void draw_library(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_header();
	int y = top_h() + dp(4);

	/* chips */
	const char *chips[] = { "Bài hát", "Gần đây", "Yêu thích" };
	int x = margin;
	for (int i = 0; i < 3; i++) {
		int cw = nv_textw(2, chips[i]) + dp(30);
		nv_rrect(x, y, cw, dp(36), dp(18),
			 i == 0 ? NV_ACCENT_SOFT : NV_PANEL);
		nv_text(x + dp(15), y + (dp(36) - 32) / 2, 2,
			i == 0 ? NV_ACCENT : NV_TEXT, chips[i]);
		x += cw + dp(10);
	}
	y += dp(44);

	/* feature banner */
	int bh = dp(112);
	uint32_t base = nsong ? color_hash(songs[0].path) : (uint32_t)NV_ACCENT;
	nv_rrect(margin, y, W() - 2 * margin, bh, dp(22),
		 nv_mix(base, 0x000000, 70));
	circle(W() - margin - dp(90), y + dp(55), dp(50),
	       nv_mix(base, 0xFFFFFF, 60));
	circle(W() - margin - dp(44), y + bh - dp(30), dp(30),
	       nv_mix(base, 0x000000, 30));
	nv_text(margin + dp(20), y + dp(20), 4, 0xFFFFFF, "Nghe tất cả");
	char sub[96];
	snprintf(sub, sizeof(sub), "%d bài hát · /opt/music", nsong);
	nv_text(margin + dp(20), y + dp(68), 2, 0xE8E8EC, sub);
	circle(W() - margin - dp(46), y + bh / 2, dp(24), 0xFFFFFF);
	mic(W() - margin - dp(46), y + bh / 2, dp(28), IC_PLAY, 0x101014);
	y += bh + dp(12);

	nv_text(margin, y, 3, NV_TEXT, "Bài hát");
	y += dp(46);
	int ly = y;
	int lh = H() - bar_h() - ly;
	int rh = dp(74);
	int maxs = nsong * rh - lh;
	if (maxs < 0)
		maxs = 0;
	if (scroll_px > maxs)
		scroll_px = maxs;
	if (scroll_px < 0)
		scroll_px = 0;

	for (int i = 0; i < nsong; i++) {
		int ry = ly + i * rh - scroll_px;
		if (ry + rh > ly + lh)
			break;
		if (ry + rh <= ly)
			continue;
		int cy = ry + dp(4);
		int chh = dp(66);
		uint32_t row_bg = i == cur ? (uint32_t)NV_ACCENT_SOFT
					   : (uint32_t)NV_PANEL;
		nv_rrect(margin, cy, W() - 2 * margin, chh, dp(18), row_bg);
		uint32_t ac = color_hash(songs[i].path);
		int d = dp(48);
		int tx = margin + dp(14);
		nv_rrect(tx, cy + (chh - d) / 2, d, d, dp(14),
			 nv_mix(ac, 0x000000, 70));
		mic(tx + d / 2, cy + chh / 2, dp(24), IC_NOTE, 0xFFFFFF);
		char title[128], artist[128];
		split_song(songs[i].name, title, sizeof(title), artist,
			   sizeof(artist));
		char sub2[96];
		const char *ext = ends_ci(songs[i].name, ".wav") ? "WAV" : "MP3";
		snprintf(sub2, sizeof(sub2), "%s · %s · %.1f MB", artist, ext,
			 (double)songs[i].size / 1e6);
		int text_x = tx + d + dp(14);
		int maxw = W() - margin - dp(62) - text_x;
		nv_text(text_x, cy + dp(16), 3,
			i == cur ? NV_ACCENT : NV_TEXT,
			trunc_text(title, maxw, 3));
		nv_text(text_x, cy + dp(46), 2, NV_DIM,
			trunc_text(sub2, maxw, 2));
		mic(W() - margin - dp(28), cy + chh / 2, dp(26),
		    i == cur ? IC_EQUALIZER : IC_MORE,
		    i == cur ? NV_ACCENT : NV_DIM);
	}

	if (!nsong) {
		mic(W() / 2, ly + dp(110), dp(70), IC_NOTE, NV_FAINT);
		nv_text_center(ly + dp(170), 3, NV_TEXT, "Chưa có nhạc");
		nv_text_center(ly + dp(208), 2, NV_DIM,
			       "Chép tệp .mp3 hoặc .wav vào /opt/music");
	}
	draw_mini_bar();
}

static void draw_player(void)
{
	int i = cur;
	uint32_t ac = i >= 0 && i < nsong ? color_hash(songs[i].path)
					  : (uint32_t)0x2ED573;
	uint32_t top = nv_mix(ac, 0x000000, 42);
	uint32_t bot = nv_mix(ac, 0x07070A, 196);
	for (int y = 0; y < H(); y++)
		nv_fill(0, y, W(), 1, nv_mix(top, bot, y * 255 / (H() - 1)));

	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, 0xFFFFFF, 0xFFE8DC);
	int ty = sbh + dp(28);
	mic(margin + dp(12), ty, dp(34), IC_BACK, 0xFFFFFF);
	int nw = nv_textw(3, "ĐANG PHÁT");
	nv_text((W() - nw) / 2, sbh + dp(12), 3, 0xECECEF, "ĐANG PHÁT");
	mic(W() - margin - dp(16), ty, dp(32), IC_MORE, 0xFFFFFF);

	int ax = margin + dp(8);
	int ay = sbh + dp(60);
	int aw = W() - 2 * ax;
	int ah = aw;
	nv_rrect(ax - dp(2), ay + dp(8), aw + dp(4), ah, dp(28), 0x07070A);
	nv_rrect(ax, ay, aw, ah, dp(28), nv_mix(ac, 0xFFFFFF, 50));
	circle(ax + aw / 2, ay + ah / 2, aw / 3, nv_mix(ac, 0xFFFFFF, 90));
	mic(ax + aw / 2, ay + ah / 2, dp(110), IC_NOTE,
	    nv_mix(ac, 0x000000, 95));

	char title[128], artist[128], title2[128], artist2[128];
	if (i >= 0 && i < nsong) {
		split_song(songs[i].name, title, sizeof(title), artist,
			   sizeof(artist));
		snprintf(title2, sizeof(title2), "%s", title);
		snprintf(artist2, sizeof(artist2), "%s", artist);
	} else {
		snprintf(title2, sizeof(title2), "Chưa phát bài nào");
		snprintf(artist2, sizeof(artist2), "Chọn một bài hát trong thư viện");
	}
	int yy = ay + ah + dp(26);
	nv_text(ax, yy, 5, 0xFFFFFF, trunc_text(title2, aw, 5));
	yy += 16 * 5 + dp(6);
	nv_text(ax, yy, 3, 0xE0E0E6, trunc_text(artist2, aw, 3));

	int py = yy + dp(44);
	nv_fill(ax, py, aw, dp(3), 0x56565D);
	int seg = aw / 4;
	int pos = (int)((now_ms() / 12) % (aw + seg)) - seg;
	int sx = pos < 0 ? 0 : pos;
	int sw = seg;
	if (sx + sw > aw)
		sw = aw - sx;
	if (sw > 0)
		nv_fill(ax + sx, py, sw, dp(3), 0xFFFFFF);
	char et[24];
	fmt_elapsed(current_elapsed(), et, sizeof(et));
	nv_text(ax, py + dp(12), 2, 0xE8E8CE, et);
	const char *st = song_playing() ? "Đang phát" :
			 player_paused ? "Tạm dừng" : "Sẵn sàng";
	int sw2 = nv_textw(2, st);
	nv_text(ax + aw - sw2, py + dp(12), 2, 0xE0E0E6, st);

	int tcy = py + dp(72);
	int pcx = W() / 2;
	mic(ax + dp(6), tcy, dp(24), IC_SHUFFLE,
	    shuffle_on ? ac : 0xC3C7CE);
	mic(W() - margin - dp(10), tcy, dp(24), IC_REPEAT,
	    repeat_on ? ac : 0xC3C7CE);
	circle(pcx - dp(86), tcy, dp(26), 0x24242B);
	mic(pcx - dp(86), tcy, dp(24), IC_PREV, 0xFFFFFF);
	circle(pcx + dp(86), tcy, dp(26), 0x24242B);
	mic(pcx + dp(86), tcy, dp(24), IC_NEXT, 0xFFFFFF);
	circle(pcx, tcy, dp(40), 0xFFFFFF);
	mic(pcx, tcy, dp(34), song_playing() ? IC_PAUSE : IC_PLAY, 0x101014);

	/* bottom destination bar, matching the standalone player */
	int ny = H() - dp(78);
	nv_fill(0, ny, W(), dp(78), 0x141416);
	nv_fill(0, ny, W(), 1, 0x3A3A40);
	static const unsigned ncp[3] = { IC_NOTE, IC_QUEUE, IC_LYRICS };
	static const char *nlabels[3] = { "Đang phát", "Danh sách", "Lời bài hát" };
	for (int k = 0; k < 3; k++) {
		int cx = W() / 6 + k * (W() / 3);
		uint32_t c = k == 0 ? 0xFFFFFF : 0x8D9199;
		mic(cx, ny + dp(28), dp(28), ncp[k], c);
		int lw = nv_textw(2, nlabels[k]);
		nv_text(cx - lw / 2, ny + dp(50), 2, c, nlabels[k]);
	}
}

static void draw_toast(void)
{
	if (!toast_until || now_ms() >= toast_until)
		return;
	int h = dp(42);
	int y = player_view ? H() - dp(130) : H() - bar_h() - dp(48);
	int tw = nv_textw(2, toast_msg);
	int w = tw + dp(36);
	if (w > W() - 2 * margin)
		w = W() - 2 * margin;
	int x = (W() - w) / 2;
	nv_rrect(x, y, w, h, h / 2, NV_PANEL2);
	nv_text(x + dp(18), y + (h - 32) / 2, 2, NV_TEXT,
		trunc_text(toast_msg, w - dp(36), 2));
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
	if (player_view)
		draw_player();
	else
		draw_library();
	draw_toast();
	nv_present();
	debug_frame();
}

/* ---------------- input ---------------- */

static int list_y(void)
{
	return top_h() + dp(218);
}

static int player_tcy(void)
{
	int ax = margin + dp(8);
	int aw = W() - 2 * ax;
	int ay = sbh + dp(60);
	return ay + aw + dp(26) + 16 * 5 + dp(6) + dp(44) + dp(72);
}

static void tap(int x, int y)
{
	player_reap();
	if (player_view) {
		if (y < sbh + dp(56) && x < margin + dp(56)) {
			player_view = 0;
			return;
		}
		int tcy = player_tcy();
		int dx = x - W() / 2;
		int dy = y - tcy;
		if (dx * dx + dy * dy <= dp(46) * dp(46)) {
			player_toggle();
			return;
		}
		dx = x - (W() / 2 - dp(86));
		if (dx * dx + dy * dy <= dp(40) * dp(40)) {
			player_step(-1);
			return;
		}
		dx = x - (W() / 2 + dp(86));
		if (dx * dx + dy * dy <= dp(40) * dp(40)) {
			player_step(1);
			return;
		}
		dx = x - (margin + dp(14));
		if (dx * dx + dy * dy <= dp(34) * dp(34)) {
			shuffle_on = !shuffle_on;
			toast(shuffle_on ? "Phát ngẫu nhiên: Bật"
					 : "Phát ngẫu nhiên: Tắt");
			return;
		}
		dx = x - (W() - margin - dp(10));
		if (dx * dx + dy * dy <= dp(34) * dp(34)) {
			repeat_on = !repeat_on;
			toast(repeat_on ? "Lặp lại: Bật" : "Lặp lại: Tắt");
			return;
		}
		if (y >= H() - dp(78)) {
			int slot = x / (W() / 3);
			if (slot == 1) {
				player_view = 0;
			} else if (slot == 2) {
				toast("Chưa có lời bài hát");
			}
		}
		return;
	}

	if (y < top_h()) {
		if (x < margin + dp(56)) {
			running = 0;
			return;
		}
		if (x > W() - margin - dp(100) &&
		    x < W() - margin - dp(48)) {
			toast("Tìm kiếm đang phát triển");
			return;
		}
		if (x >= W() - margin - dp(48)) {
			toast("Đang phát từ /opt/music");
			return;
		}
		return;
	}
	if (y >= H() - bar_h()) {
		int play_x = W() - margin - dp(72);
		int dx = x - play_x;
		if (dx * dx <= dp(34) * dp(34)) {
			if (cur < 0 && nsong > 0)
				player_start(0);
			else
				player_toggle();
			return;
		}
		if (x >= W() - margin - dp(48)) {
			player_step(1);
			return;
		}
		if (cur >= 0)
			player_view = 1;
		return;
	}

	int y0 = top_h() + dp(4);
	if (y >= y0 && y < y0 + dp(36)) {
		if (x >= W() - margin - dp(100) &&
		    x < W() - margin - dp(48)) {
			toast("Tìm kiếm đang phát triển");
			return;
		}
		toast("Bộ lọc đang phát triển");
		return;
	}
	int by = y0 + dp(44);
	int bh = dp(112);
	if (y >= by && y < by + bh) {
		if (nsong > 0) {
			player_start(0);
			player_view = 1;
		} else {
			toast("Chưa có nhạc trong /opt/music");
		}
		return;
	}
	int ly = list_y();
	if (y < ly)
		return;
	int rh = dp(74);
	int i = (y - ly + scroll_px) / rh;
	if (i >= 0 && i < nsong) {
		int ry = ly + i * rh - scroll_px;
		if (y >= ry + dp(4) && y < ry + dp(70)) {
			player_start(i);
			player_view = 1;
		}
	}
}

static void gesture(int kind)
{
	switch (kind) {
	case NV_GESTURE_BACK:
		if (player_view)
			player_view = 0;
		else
			running = 0;
		break;
	case NV_GESTURE_HOME:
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
		if (player_view)
			player_step(1);
		break;
	case NV_GESTURE_PAGE_PREV:
		if (player_view)
			player_step(-1);
		break;
	case NV_GESTURE_SCROLL_UP: {
		if (player_view)
			break;
		int lh = H() - bar_h() - list_y();
		int maxs = nsong * dp(74) - lh;
		if (maxs < 0)
			maxs = 0;
		scroll_px += lh / 2;
		if (scroll_px > maxs)
			scroll_px = maxs;
		break;
	}
	case NV_GESTURE_SCROLL_DOWN: {
		if (player_view)
			break;
		scroll_px -= (H() - bar_h() - list_y()) / 2;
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
	sbh = nv_status_height();
	if (sbh < dp(20))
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
