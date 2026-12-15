/* nova-music-player - standalone local audio player UI.
 *
 * Built on the UI-independent nova-music library (mpg123 remote mode for
 * MP3, aplay for WAV). The playlist is every audio file in the same folder
 * as the tapped file, sorted by name, starting at the tapped file.
 * Launched by NovaFiles when an audio file is tapped; Files releases the
 * display before exec'ing this and re-acquires it on exit.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>

#include "nova-ui.h"
#include "nova-music-player.h"

static int ui_u, margin, sbh;
static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static nv_music_t *mus;
static int running = 1;
static char **tracks;
static int ntracks;
static char title_buf[256];

/* hit rectangles, filled in by draw() */
static int r_back, r_prev, r_play, r_next, r_seek;
static int seek_x, seek_w;

static int ends_ci(const char *s, const char *suf)
{
	size_t ls = strlen(s), lf = strlen(suf);
	return ls >= lf && !strcasecmp(s + ls - lf, suf);
}

static int is_audio(const char *n)
{
	return ends_ci(n, ".mp3") || ends_ci(n, ".wav") || ends_ci(n, ".ogg") ||
	       ends_ci(n, ".flac") || ends_ci(n, ".m4a") || ends_ci(n, ".aac") ||
	       ends_ci(n, ".opus");
}

static int cmp_str(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

static int vtext(int y, int h, int s) { return y + (h - 16 * s) / 2; }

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

static void fmt_ms(int64_t ms, char *out, size_t n)
{
	if (ms < 0)
		ms = 0;
	snprintf(out, n, "%lld:%02lld", (long long)(ms / 60000),
		 (long long)((ms / 1000) % 60));
}

static char *trunc_str(const char *s, int maxw, int sz)
{
	static char buf[256];
	snprintf(buf, sizeof(buf), "%s", s);
	while (buf[0] && nv_textw(sz, buf) > maxw)
		buf[strlen(buf) - 1] = 0;
	return buf;
}

static void draw_status(void)
{
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, NV_TEXT, NV_DIM);
}

static void draw(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	int top = sbh;
	/* app bar: back chevron + title */
	r_back = top;
	line(margin + dp(6), top + dp(28), margin + dp(16), top + dp(40), dp(3), NV_TEXT);
	line(margin + dp(16), top + dp(40), margin + dp(6), top + dp(52), dp(3), NV_TEXT);
	nv_text(margin + dp(48), vtext(top + dp(10), dp(56), 4), 4, NV_TEXT,
		trunc_str(title_buf, W() - margin - dp(48), 4));
	nv_fill(0, top + dp(56), W(), dp(1), NV_DIVIDER);

	/* cover tile with a note glyph */
	int cv = dp(190);
	int cvx = (W() - cv) / 2, cvy = top + dp(96);
	nv_rrect(cvx, cvy, cv, cv, dp(28), NV_ACCENT_SOFT);
	int cx = cvx + cv / 2, cy = cvy + cv / 2, r = dp(26), t = dp(6);
	line(cx - r, cy - r, cx - r, cy + r / 2, t, NV_ACCENT);
	line(cx + r, cy - r - dp(8), cx + r, cy + r / 2, t, NV_ACCENT);
	line(cx - r, cy - r, cx + r, cy - r - dp(8), t, NV_ACCENT);
	circle(cx - r, cy + r / 2 + dp(6), dp(11), NV_ACCENT);
	circle(cx + r, cy + r / 2 + dp(6), dp(11), NV_ACCENT);

	const char *cur = NULL;
	int64_t pos = 0, dur = 0;
	int state = NV_MUSIC_STOPPED;
	if (mus) {
		int idx = nv_music_index(mus);
		if (idx >= 0)
			cur = nv_music_path(mus, idx);
		pos = nv_music_position(mus);
		dur = nv_music_duration(mus);
		state = nv_music_state(mus);
	}
	char sub[128];
	if (cur && nv_music_count(mus) > 0)
		snprintf(sub, sizeof(sub), "%d/%d", nv_music_index(mus) + 1,
			 nv_music_count(mus));
	else
		snprintf(sub, sizeof(sub), "—");
	nv_text_center(cvy + cv + dp(20), 4, NV_TEXT,
		       trunc_str(cur ? base_name(cur) : title_buf, W() - 2 * margin, 4));
	nv_text_center(cvy + cv + dp(20) + 16 * 4 + dp(8), 3, NV_DIM, sub);

	/* progress */
	int sy = cvy + cv + dp(20) + 16 * 4 + dp(8) + 16 * 3 + dp(24);
	seek_x = margin;
	seek_w = W() - 2 * margin;
	r_seek = sy - dp(12);
	nv_rrect(seek_x, sy, seek_w, dp(10), dp(5), NV_PANEL3);
	if (dur > 0 && pos > 0) {
		int fw = (int)((int64_t)seek_w * pos / dur);
		if (fw < dp(10))
			fw = dp(10);
		nv_rrect(seek_x, sy, fw, dp(10), dp(5), NV_ACCENT);
	}
	char t1[24], t2[24];
	fmt_ms(pos, t1, sizeof(t1));
	fmt_ms(dur, t2, sizeof(t2));
	nv_text(margin, sy + dp(18), 3, NV_DIM, t1);
	nv_text_right(W() - margin, sy + dp(18), 3, NV_DIM, t2);

	/* transport controls */
	int cyy = sy + dp(18) + 16 * 3 + dp(28);
	int pcx = W() / 2;
	int bs = dp(56);
	r_prev = cyy; r_play = cyy; r_next = cyy;
	/* prev */
	circle(pcx - dp(120), cyy + bs / 2, bs / 2, NV_PANEL2);
	line(pcx - dp(120) + dp(12), cyy + bs / 2 - dp(14),
	     pcx - dp(120) + dp(12), cyy + bs / 2 + dp(14), dp(4), NV_TEXT);
	line(pcx - dp(120) + dp(12), cyy + bs / 2, pcx - dp(120) - dp(14),
	     cyy + bs / 2 - dp(12), dp(4), NV_TEXT);
	line(pcx - dp(120) + dp(12), cyy + bs / 2, pcx - dp(120) - dp(14),
	     cyy + bs / 2 + dp(12), dp(4), NV_TEXT);
	/* next */
	circle(pcx + dp(120), cyy + bs / 2, bs / 2, NV_PANEL2);
	line(pcx + dp(120) - dp(12), cyy + bs / 2 - dp(14),
	     pcx + dp(120) - dp(12), cyy + bs / 2 + dp(14), dp(4), NV_TEXT);
	line(pcx + dp(120) - dp(12), cyy + bs / 2, pcx + dp(120) + dp(14),
	     cyy + bs / 2 - dp(12), dp(4), NV_TEXT);
	line(pcx + dp(120) - dp(12), cyy + bs / 2, pcx + dp(120) + dp(14),
	     cyy + bs / 2 + dp(12), dp(4), NV_TEXT);
	/* play/pause */
	int pr = dp(42);
	circle(pcx, cyy + bs / 2, pr, NV_ACCENT);
	if (state == NV_MUSIC_PLAYING) {
		nv_fill(pcx - dp(13), cyy + bs / 2 - dp(16), dp(9), dp(32), NV_ON_ACCENT);
		nv_fill(pcx + dp(4), cyy + bs / 2 - dp(16), dp(9), dp(32), NV_ON_ACCENT);
	} else {
		line(pcx - dp(10), cyy + bs / 2 - dp(17), pcx - dp(10),
		     cyy + bs / 2 + dp(17), dp(5), NV_ON_ACCENT);
		line(pcx - dp(10), cyy + bs / 2 - dp(17), pcx + dp(16),
		     cyy + bs / 2, dp(5), NV_ON_ACCENT);
		line(pcx - dp(10), cyy + bs / 2 + dp(17), pcx + dp(16),
		     cyy + bs / 2, dp(5), NV_ON_ACCENT);
	}
	if (mus && nv_music_error(mus) && nv_music_error(mus)[0])
		nv_text_center(cyy + bs + dp(16), 3, NV_DANGER,
			       trunc_str(nv_music_error(mus), W() - 2 * margin, 3));
	nv_present();
}

static void tap(int x, int y)
{
	int top = sbh;
	if (y >= top && y < top + dp(56) && x < margin + dp(44)) {
		running = 0;
		return;
	}
	int cyy = r_play;
	int bs = dp(56);
	int pcx = W() / 2;
	if (y >= cyy && y < cyy + bs) {
		if (abs(x - pcx) <= dp(42)) {
			if (nv_music_state(mus) == NV_MUSIC_PLAYING)
				nv_music_pause(mus);
			else if (nv_music_state(mus) == NV_MUSIC_PAUSED)
				nv_music_resume(mus);
			else
				nv_music_play(mus, -1);
			return;
		}
		if (abs(x - (pcx - dp(120))) <= bs / 2) {
			nv_music_prev(mus);
			return;
		}
		if (abs(x - (pcx + dp(120))) <= bs / 2) {
			nv_music_next(mus);
			return;
		}
	}
	if (y >= r_seek && y < r_seek + dp(34) && x >= seek_x &&
	    x <= seek_x + seek_w) {
		int64_t dur = nv_music_duration(mus);
		if (dur > 0)
			nv_music_seek(mus, dur * (x - seek_x) / seek_w);
	}
}

static void debug_cmd(void)
{
	FILE *f = fopen("/opt/state/debug/appcmd", "r");
	if (!f)
		return;
	char buf[128];
	if (fgets(buf, sizeof(buf), f)) {
		char *nl = strchr(buf, '\n');
		if (nl)
			*nl = 0;
		fclose(f);
		unlink("/opt/state/debug/appcmd");
		int x, y;
		if (sscanf(buf, "tap %d %d", &x, &y) == 2)
			tap(x, y);
		else if (!strcmp(buf, "quit"))
			running = 0;
		return;
	}
	fclose(f);
}

static void debug_frame(void)
{
	if (access("/opt/state/debug/want_frame", F_OK) != 0)
		return;
	unlink("/opt/state/debug/want_frame");
	const struct nv_fb *f = nv_fb();
	FILE *fp = fopen("/opt/state/debug/frame.ppm", "wb");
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
					(unsigned char)(((v >> 5) & 0x1f) * 255 / 63),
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

int main(int argc, char **argv)
{
	if (argc < 2)
		return 2;
	if (nv_ui_init() < 0)
		return 1;
	ui_u = (nv_fb()->w < nv_fb()->h ? nv_fb()->w : nv_fb()->h) / 360;
	if (ui_u < 1)
		ui_u = 1;
	margin = dp(16);
	sbh = nv_status_height();
	if (sbh < dp(20))
		sbh = dp(24);
	snprintf(title_buf, sizeof(title_buf), "%s", base_name(argv[1]));

	/* playlist: audio siblings of the tapped file, sorted by name */
	char dir[512];
	snprintf(dir, sizeof(dir), "%s", argv[1]);
	char *slash = strrchr(dir, '/');
	if (slash == dir)
		dir[1] = 0;
	else if (slash)
		*slash = 0;
	else
		snprintf(dir, sizeof(dir), ".");
	DIR *d = opendir(dir);
	int cap = 0, start = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d))) {
			if (!is_audio(de->d_name))
				continue;
			if (ntracks == cap) {
				cap = cap ? cap * 2 : 16;
				tracks = realloc(tracks, cap * sizeof(char *));
				if (!tracks)
					break;
			}
			char p[768];
			if (!strcmp(dir, "/"))
				snprintf(p, sizeof(p), "/%s", de->d_name);
			else
				snprintf(p, sizeof(p), "%s/%s", dir, de->d_name);
			tracks[ntracks] = strdup(p);
			if (!strcmp(de->d_name, base_name(argv[1])))
				start = ntracks;
			ntracks++;
		}
		closedir(d);
	}
	if (ntracks == 0) {
		tracks = malloc(sizeof(char *));
		tracks[0] = strdup(argv[1]);
		ntracks = 1;
		start = 0;
	} else {
		/* re-sort, keeping the start index correct */
		char *want = tracks[start];
		qsort(tracks, ntracks, sizeof(char *), cmp_str);
		for (int i = 0; i < ntracks; i++)
			if (tracks[i] == want)
				start = i;
	}

	mus = nv_music_create();
	if (!mus)
		return 1;
	nv_music_set_playlist(mus, (const char *const *)tracks, ntracks);
	if (nv_music_play(mus, start) != 0) {
		/* keep the UI up so the error line is visible */
	}

	draw();
	while (running) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		nv_music_poll(mus);
		if (ev == NV_EV_TAP) {
			tap(x, y);
			if (running)
				draw();
		} else if (ev == NV_EV_GESTURE) {
			int g = nv_gesture_kind();
			if (g == NV_GESTURE_BACK || g == NV_GESTURE_HOME)
				running = 0;
			else if (running)
				draw();
		} else if (ev == NV_EV_KEY && x == 116) {
			running = 0;
		} else if (!ev) {
			nv_wait(60);
			debug_cmd();
			if (nv_music_state(mus) == NV_MUSIC_PLAYING)
				draw();
		}
		debug_frame();
	}
	nv_music_destroy(mus);
	for (int i = 0; i < ntracks; i++)
		free(tracks[i]);
	free(tracks);
	nv_ui_release();
	return 0;
}
