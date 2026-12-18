/* nova-music-player - standalone local audio player UI.
 *
 * Built on the UI-independent nova-music library (mpg123 remote mode for
 * MP3, aplay for WAV). The playlist is every audio file in the same folder
 * as the tapped file, sorted by name, starting at the tapped file.
 * Launched by NovaFiles when an audio file is tapped; Files releases the
 * display before exec'ing this and re-acquires it on exit.
 *
 * Presentation follows the reference player card: a rounded modal card
 * over the track's embedded cover art (plain near-black when the file has
 * none), ID3 title/artist, a waveform progress bar, times, and transport
 * controls (shuffle / prev / play-pause / next / favourite).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <math.h>
#include <signal.h>
#include <sys/stat.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-music-player.h"

#define STB_IMAGE_IMPLEMENTATION
#include "vendor/stb_image.h"

static int ui_u, margin, sbh;
static int dp(int v) { return v * ui_u; }
static int W(void) { return nv_fb()->w; }
static int H(void) { return nv_fb()->h; }

static nv_music_t *mus;
static int running = 1;
static char **tracks;
static int ntracks;
static int order[1024];
static int order_pos;
static int shuffle_on;
static char title_buf[256];
static volatile sig_atomic_t meta_dirty = 1;

/* hit rectangles, filled in by draw() */
static int r_prev, r_play, r_next, r_shuffle, r_fav, r_seek_y;
static int seek_x, seek_w, seek_y;

/* ---------------- metadata (ID3v2 title/artist/album/cover) ------------ */

struct meta {
	char title[160];
	char artist[160];
	char album[160];
	unsigned char *cover;	/* RGBA decoded */
	int cover_w, cover_h;
};

static struct meta cur_meta;

static void utf8_putc(char *out, size_t cap, size_t *n, unsigned cp)
{
	if (cp < 0x80) {
		if (*n + 1 < cap) out[(*n)++] = (char)cp;
	} else if (cp < 0x800) {
		if (*n + 2 < cap) {
			out[(*n)++] = (char)(0xC0 | (cp >> 6));
			out[(*n)++] = (char)(0x80 | (cp & 0x3F));
		}
	} else {
		if (*n + 3 < cap) {
			out[(*n)++] = (char)(0xE0 | (cp >> 12));
			out[(*n)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
			out[(*n)++] = (char)(0x80 | (cp & 0x3F));
		}
	}
}

static void meta_text_decode(const unsigned char *in, size_t len, int enc,
			     char *out, size_t cap)
{
	size_t n = 0;
	out[0] = 0;
	if (enc == 1 || enc == 2) {
		int le = 1;
		size_t i = 0;
		if (enc == 1 && len >= 2) {
			if (in[0] == 0xFF && in[1] == 0xFE) le = 1;
			else if (in[0] == 0xFE && in[1] == 0xFF) le = 0;
			i = 2;
		}
		for (; i + 1 < len; i += 2) {
			unsigned cp = le ? (in[i] | (in[i + 1] << 8))
					 : ((in[i] << 8) | in[i + 1]);
			if (!cp)
				break;
			if (cp >= 0xD800 && cp <= 0xDBFF && i + 3 < len) {
				unsigned lo = le ? (in[i + 2] | (in[i + 3] << 8))
						 : ((in[i + 2] << 8) | in[i + 3]);
				if (lo >= 0xDC00 && lo <= 0xDFFF) {
					cp = 0x10000 + ((cp - 0xD800) << 10) +
					     (lo - 0xDC00);
					i += 2;
				}
			}
			utf8_putc(out, cap, &n, cp);
		}
	} else {
		for (size_t i = 0; i < len && in[i]; i++) {
			if (enc == 0 && in[i] >= 0x80) {
				utf8_putc(out, cap, &n, in[i]);
				if (n >= cap - 3)
					break;
			} else {
				if (n + 1 < cap)
					out[n++] = (char)in[i];
			}
		}
	}
	out[n] = 0;
	/* trim trailing spaces */
	while (n > 0 && out[n - 1] == ' ')
		out[--n] = 0;
}

static void meta_clear(struct meta *m)
{
	memset(m, 0, sizeof(*m));
}

static void meta_load(const char *path)
{
	meta_clear(&cur_meta);
	FILE *f = fopen(path, "rb");
	if (!f)
		return;
	unsigned char *buf = malloc(1 << 20);
	if (!buf) {
		fclose(f);
		return;
	}
	size_t len = fread(buf, 1, 1 << 20, f);
	fclose(f);
	if (len < 10 || memcmp(buf, "ID3", 3)) {
		free(buf);
		return;
	}
	int ver = buf[3];
	size_t tag_size = ((size_t)(buf[6] & 0x7F) << 21) |
			  ((size_t)(buf[7] & 0x7F) << 14) |
			  ((size_t)(buf[8] & 0x7F) << 7) |
			  (size_t)(buf[9] & 0x7F);
	size_t off = 10;
	size_t end = off + tag_size;
	if (end > len)
		end = len;
	/* extended header (v2.3/v2.4 flag 0x40) */
	if (buf[5] & 0x40) {
		if (ver == 4 && off + 4 <= end) {
			size_t eh = ((size_t)(buf[off] & 0x7F) << 21) |
				    ((size_t)(buf[off + 1] & 0x7F) << 14) |
				    ((size_t)(buf[off + 2] & 0x7F) << 7) |
				    (size_t)(buf[off + 3] & 0x7F);
			off += eh;
		} else if (off + 4 <= end) {
			off += 4 + (((size_t)buf[off] << 24) |
				  ((size_t)buf[off + 1] << 16) |
				  ((size_t)buf[off + 2] << 8) | buf[off + 3]);
		}
	}
	while (off + 10 <= end) {
		const unsigned char *fh = buf + off;
		if (!fh[0] || fh[0] == 0xFF)
			break;
		char id[5] = { 0 };
		memcpy(id, fh, 4);
		size_t fsize;
		if (ver == 4)
			fsize = ((size_t)(fh[4] & 0x7F) << 21) |
				((size_t)(fh[5] & 0x7F) << 14) |
				((size_t)(fh[6] & 0x7F) << 7) |
				(size_t)(fh[7] & 0x7F);
		else
			fsize = ((size_t)fh[4] << 24) | ((size_t)fh[5] << 16) |
				((size_t)fh[6] << 8) | fh[7];
		off += 10;
		if (off + fsize > end + 2)
			break;
		const unsigned char *data = buf + off;
		size_t dlen = fsize < end - off ? fsize : end - off;
		if (!strcmp(id, "TIT2") && dlen > 1)
			meta_text_decode(data + 1, dlen - 1, data[0],
					 cur_meta.title, sizeof(cur_meta.title));
		else if (!strcmp(id, "TPE1") && dlen > 1)
			meta_text_decode(data + 1, dlen - 1, data[0],
					 cur_meta.artist, sizeof(cur_meta.artist));
		else if (!strcmp(id, "TALB") && dlen > 1)
			meta_text_decode(data + 1, dlen - 1, data[0],
					 cur_meta.album, sizeof(cur_meta.album));
		else if (!strcmp(id, "APIC") && dlen > 4 && !cur_meta.cover) {
			int enc = data[0];
			size_t i = 1;
			while (i < dlen && data[i])
				i++;	/* mime */
			i++;
			if (i < dlen)
				i++;	/* picture type */
			if (enc == 1 || enc == 2) {
				while (i + 1 < dlen &&
				       !(data[i] == 0 && data[i + 1] == 0))
					i += 2;
				i += 2;
			} else {
				while (i < dlen && data[i])
					i++;
				i++;
			}
			if (i < dlen) {
				int iw = 0, ih = 0;
				unsigned char *px = stbi_load_from_memory(
					data + i, (int)(dlen - i), &iw, &ih, NULL, 4);
				if (px) {
					int s = iw > ih ? iw : ih;
					if (s > 512) {
						int nw = iw * 512 / s;
						int nh = ih * 512 / s;
						unsigned char *sm = malloc(
							(size_t)nw * nh * 4);
						if (sm) {
							for (int y = 0; y < nh; y++)
								for (int x = 0; x < nw; x++)
									memcpy(sm + ((size_t)y * nw + x) * 4,
									       px + ((size_t)(y * ih / nh) * iw + (x * iw / nw)) * 4, 4);
							free(px);
							px = sm;
							iw = nw;
							ih = nh;
						}
					}
					cur_meta.cover = px;
					cur_meta.cover_w = iw;
					cur_meta.cover_h = ih;
				}
			}
		}
		off += fsize;
	}
	free(buf);
}

/* ---------------- small helpers ---------------- */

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

static uint32_t mixc(uint32_t a, uint32_t b, int t)
{
	int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
	int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
	int r = ar + (br - ar) * t / 255;
	int g = ag + (bg - ag) * t / 255;
	int bl = ab + (bb - ab) * t / 255;
	return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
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

/* ---------------- favourites ---------------- */

#define FAV_FILE "/opt/state/music_favorites"

static int is_favourite(const char *path)
{
	FILE *f = fopen(FAV_FILE, "r");
	if (!f)
		return 0;
	char line[768];
	int found = 0;
	while (fgets(line, sizeof(line), f)) {
		size_t l = strlen(line);
		while (l && (line[l - 1] == '\n' || line[l - 1] == '\r'))
			line[--l] = 0;
		if (!strcmp(line, path)) {
			found = 1;
			break;
		}
	}
	fclose(f);
	return found;
}

static void favourite_toggle(const char *path)
{
	char lines[256][768];
	int n = 0, found = 0;
	FILE *f = fopen(FAV_FILE, "r");
	if (f) {
		while (n < 256 && fgets(lines[n], sizeof(lines[n]), f)) {
			size_t l = strlen(lines[n]);
			while (l && (lines[n][l - 1] == '\n' ||
				    lines[n][l - 1] == '\r'))
				lines[n][--l] = 0;
			if (!strcmp(lines[n], path))
				found = 1;
			n++;
		}
		fclose(f);
	}
	f = fopen(FAV_FILE, "w");
	if (!f)
		return;
	for (int i = 0; i < n; i++) {
		if (found && !strcmp(lines[i], path))
			continue;
		fprintf(f, "%s\n", lines[i]);
	}
	if (!found)
		fprintf(f, "%s\n", path);
	fclose(f);
}

/* ---------------- waveform peaks (deterministic per track) -------------- */

static float peaks[240];
static int npeaks;

static void peaks_build(const char *path)
{
	unsigned h = 2166136261u;
	for (const char *s = path; *s; s++) {
		h ^= (unsigned char)*s;
		h *= 16777619u;
	}
	float tmp[240];
	for (int i = 0; i < 240; i++) {
		h = h * 1664525u + 1013904223u;
		float v = ((h >> 9) & 0xFFFF) / 65535.0f;
		tmp[i] = 0.18f + 0.82f * v * v;
	}
	npeaks = 240;
	for (int i = 0; i < npeaks; i++) {
		float a = tmp[i > 0 ? i - 1 : i], b = tmp[i];
		float c = tmp[i + 1 < npeaks ? i + 1 : i];
		peaks[i] = (a + b * 2 + c) / 4;
	}
}

/* ---------------- drawing ---------------- */

static void note_glyph(int cx, int cy, int sz, uint32_t col)
{
	int r = sz / 3, t = sz / 18 > 0 ? sz / 18 : 2;
	line(cx - r, cy - r, cx - r, cy + r / 2, t, col);
	line(cx + r, cy - r - sz / 9, cx + r, cy + r / 2, t, col);
	line(cx - r, cy - r, cx + r, cy - r - sz / 9, t, col);
	circle(cx - r, cy + r / 2 + sz / 7, sz / 6, col);
	circle(cx + r, cy + r / 2 + sz / 7, sz / 6, col);
}

static void draw_cover_bg(int x, int y, int w, int h)
{
	const struct nv_fb *fb = nv_fb();
	int rad = dp(36);
	if (!cur_meta.cover) {
		nv_rrect(x, y, w, h, rad, 0x0B0B0D);
		note_glyph(x + w / 2, y + h / 2 - dp(60), dp(120), 0x1E1E24);
		return;
	}
	int sw = cur_meta.cover_w, sh = cur_meta.cover_h;
	double scale = (double)w / sw > (double)h / sh ? (double)w / sw
							: (double)h / sh;
	int cw = (int)(w / scale), chh = (int)(h / scale);
	int ox = (sw - cw) / 2, oy = (sh - chh) / 2;
	for (int dy = 0; dy < h; dy++) {
		int yy = y + dy;
		if (yy < 0 || yy >= fb->h)
			continue;
		int inset = 0;
		int corner_y = dy < rad ? dy : (h - 1 - dy < rad ? h - 1 - dy : -1);
		if (corner_y >= 0) {
			int dd = rad - corner_y;
			int ins = rad - (int)sqrt((double)(rad * rad - dd * dd));
			if (ins > inset)
				inset = ins;
		}
		const unsigned char *srow =
			cur_meta.cover + (size_t)(oy + dy * chh / h) * sw * 4;
		/* vertical gradient: 0.62 at top -> 0.30 at bottom */
		int shade = 158 - dy * 70 / (h > 1 ? h - 1 : 1);
		if (fb->rgb565) {
			uint16_t *row = (uint16_t *)(fb->mem +
				(size_t)yy * fb->stride) + x;
			for (int dx = inset; dx < w - inset; dx++) {
				const unsigned char *p =
					srow + (size_t)(ox + dx * cw / w) * 4;
				unsigned r = p[0] * shade / 255;
				unsigned g = p[1] * shade / 255;
				unsigned b = p[2] * shade / 255;
				row[dx] = (uint16_t)(((r >> 3) << 11) |
						     ((g >> 2) << 5) | (b >> 3));
			}
		} else {
			uint32_t *row = (uint32_t *)(fb->mem +
				(size_t)yy * fb->stride) + x;
			for (int dx = inset; dx < w - inset; dx++) {
				const unsigned char *p =
					srow + (size_t)(ox + dx * cw / w) * 4;
				unsigned r = p[0] * shade / 255;
				unsigned g = p[1] * shade / 255;
				unsigned b = p[2] * shade / 255;
				row[dx] = (r << 16) | (g << 8) | b;
			}
		}
	}
}

static void draw(void)
{
	nv_fill(0, 0, W(), H(), NV_BG);
	draw_status();
	int top = sbh;
	/* slim app bar: back chevron only; the player card sits below it */
	line(margin + dp(16), top + dp(28), margin + dp(6), top + dp(40), dp(3),
	     NV_TEXT);
	line(margin + dp(6), top + dp(40), margin + dp(16), top + dp(52), dp(3),
	     NV_TEXT);

	int cx0 = margin, cy0 = top + dp(68);
	int cw = W() - 2 * margin, chh = H() - cy0 - dp(16);
	draw_cover_bg(cx0, cy0, cw, chh);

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
	int pad = dp(22);
	/* output label + cast glyph */
	{
		/* The ALSA card id (sm6150-idp-snd-card) reads like noise in
		 * this spot; brand the OS audio output instead. */
		nv_text(cx0 + pad, cy0 + dp(20), 3, 0xE8E8EA,
			trunc_str("NovaLinux Audio", cw - 2 * pad - dp(60), 3));
		int gx = cx0 + cw - pad - dp(28), gy = cy0 + dp(22);
		nv_rrect_outline(gx - dp(20), gy - dp(3), dp(40), dp(30), dp(5),
				 dp(2), 0xE8E8EA);
		line(gx - dp(12), gy + dp(16), gx - dp(4), gy + dp(8), dp(2),
		     0xE8E8EA);
		line(gx + dp(6), gy + dp(16), gx + dp(14), gy + dp(8), dp(2),
		     0xE8E8EA);
	}

	/* title / artist anchored above the transport block */
	int title_y = cy0 + chh - dp(214);
	const char *title = cur_meta.title[0] ? cur_meta.title
			: (cur ? base_name(cur) : title_buf);
	nv_text(cx0 + pad, title_y, 5, 0xFFFFFF,
		trunc_str(title, cw - 2 * pad, 5));
	char sub[256];
	if (cur_meta.artist[0] && cur_meta.album[0])
		snprintf(sub, sizeof(sub), "%s • %s", cur_meta.artist,
			 cur_meta.album);
	else if (cur_meta.artist[0])
		snprintf(sub, sizeof(sub), "%s", cur_meta.artist);
	else if (cur_meta.album[0])
		snprintf(sub, sizeof(sub), "%s", cur_meta.album);
	else
		sub[0] = 0;
	nv_text(cx0 + pad, title_y + 16 * 5 + dp(6), 3, 0xB9BDC4,
		trunc_str(sub, cw - 2 * pad, 3));

	/* waveform progress */
	int wy = title_y + 16 * 5 + dp(6) + 16 * 3 + dp(14);
	seek_x = cx0 + pad;
	seek_w = cw - 2 * pad;
	seek_y = wy;
	r_seek_y = wy - dp(16);
	int wave_h = dp(22);
	float frac = dur > 0 ? (float)pos / (float)dur : 0;
	if (frac < 0)
		frac = 0;
	if (frac > 1)
		frac = 1;
	/* track line */
	nv_fill(seek_x, wy + wave_h / 2 - dp(1), seek_w, dp(2), 0x3A3A40);
	for (int x = 0; x < seek_w; x += dp(2)) {
		float pf = npeaks > 0 ? peaks[x * npeaks / seek_w] : 0.3f;
		int hh = (int)(pf * wave_h);
		if (hh < dp(3))
			hh = dp(3);
		uint32_t col = (float)x / seek_w <= frac
				   ? mixc(0x1ED760, 0x7CFFB2, (int)(pf * 160))
				   : 0x3F3F46;
		nv_fill(seek_x + x, wy + (wave_h - hh) / 2, dp(2), hh, col);
	}
	int kx = seek_x + (int)(seek_w * frac);
	circle(kx, wy + wave_h / 2, dp(14), mixc(0x0B0B0D, 0x1ED760, 90));
	circle(kx, wy + wave_h / 2, dp(10), 0x1ED760);
	circle(kx, wy + wave_h / 2, dp(6), 0xFFFFFF);
	char t1[24], t2[24];
	fmt_ms(pos, t1, sizeof(t1));
	fmt_ms(dur, t2, sizeof(t2));
	nv_text(seek_x, wy + wave_h + dp(8), 3, 0xB9BDC4, t1);
	nv_text_right(seek_x + seek_w, wy + wave_h + dp(8), 3, 0xB9BDC4, t2);

	/* transport controls */
	int cyy = wy + wave_h + dp(8) + 16 * 3 + dp(10);
	int bs = dp(52);
	int pcx = cx0 + cw / 2;
	r_shuffle = r_prev = r_play = r_next = r_fav = cyy;
	uint32_t bcol = 0x232329, wcol = 0xFFFFFF;
	/* shuffle */
	{
		int gx = cx0 + dp(46), gy = cyy + bs / 2;
		uint32_t gc = shuffle_on ? 0x1ED760 : 0xC9CDD3;
		line(gx - dp(16), gy - dp(12), gx + dp(10), gy + dp(10), dp(3), gc);
		line(gx + dp(10), gy + dp(10), gx - dp(2), gy + dp(16), dp(3), gc);
		line(gx - dp(16), gy + dp(12), gx + dp(16), gy - dp(10), dp(3), gc);
		line(gx + dp(16), gy - dp(10), gx + dp(4), gy - dp(16), dp(3), gc);
	}
	/* prev */
	{
		int gx = pcx - dp(88);
		circle(gx, cyy + bs / 2, bs / 2, bcol);
		line(gx + dp(10), cyy + bs / 2 - dp(13), gx + dp(10),
		     cyy + bs / 2 + dp(13), dp(4), wcol);
		line(gx + dp(10), cyy + bs / 2, gx - dp(14), cyy + bs / 2 - dp(11),
		     dp(4), wcol);
		line(gx + dp(10), cyy + bs / 2, gx - dp(14), cyy + bs / 2 + dp(11),
		     dp(4), wcol);
	}
	/* next */
	{
		int gx = pcx + dp(88);
		circle(gx, cyy + bs / 2, bs / 2, bcol);
		line(gx - dp(10), cyy + bs / 2 - dp(13), gx - dp(10),
		     cyy + bs / 2 + dp(13), dp(4), wcol);
		line(gx - dp(10), cyy + bs / 2, gx + dp(14), cyy + bs / 2 - dp(11),
		     dp(4), wcol);
		line(gx - dp(10), cyy + bs / 2, gx + dp(14), cyy + bs / 2 + dp(11),
		     dp(4), wcol);
	}
	/* play/pause */
	{
		int pr = dp(42);
		circle(pcx, cyy + bs / 2, pr, bcol);
		if (state == NV_MUSIC_PLAYING) {
			nv_fill(pcx - dp(13), cyy + bs / 2 - dp(16), dp(9), dp(32),
				wcol);
			nv_fill(pcx + dp(4), cyy + bs / 2 - dp(16), dp(9), dp(32),
				wcol);
		} else {
			line(pcx - dp(10), cyy + bs / 2 - dp(17), pcx - dp(10),
			     cyy + bs / 2 + dp(17), dp(5), wcol);
			line(pcx - dp(10), cyy + bs / 2 - dp(17), pcx + dp(16),
			     cyy + bs / 2, dp(5), wcol);
			line(pcx - dp(10), cyy + bs / 2 + dp(17), pcx + dp(16),
			     cyy + bs / 2, dp(5), wcol);
		}
	}
	/* favourite (+) */
	{
		int gx = cx0 + cw - dp(46), gy = cyy + bs / 2;
		int fav = cur && is_favourite(cur);
		uint32_t gc = fav ? 0x1ED760 : 0xC9CDD3;
		circle(gx, gy, dp(22), fav ? 0x123524 : (uint32_t)0);
		if (!fav) {
			/* outline ring approximated by 4 arcs of dots */
			for (int a = 0; a < 360; a += 10) {
				double rad = a * 3.14159265 / 180.0;
				circle(gx + (int)(dp(22) * cos(rad)),
				       gy + (int)(dp(22) * sin(rad)), dp(2), gc);
			}
		}
		line(gx - dp(12), gy, gx + dp(12), gy, dp(3), gc);
		line(gx, gy - dp(12), gx, gy + dp(12), dp(3), gc);
	}
	if (mus && nv_music_error(mus) && nv_music_error(mus)[0])
		nv_text_center(cyy + bs + dp(14), 3, NV_DANGER,
			       trunc_str(nv_music_error(mus),
					 cw - 2 * pad, 3));
	nv_present();
}

static void order_build(int shuffle)
{
	if (!shuffle) {
		for (int i = 0; i < ntracks; i++)
			order[i] = i;
		return;
	}
	for (int i = 0; i < ntracks; i++)
		order[i] = i;
	unsigned h = (unsigned)time(NULL) ^ (unsigned)getpid();
	for (int i = ntracks - 1; i > 0; i--) {
		h = h * 1664525u + 1013904223u;
		int j = (h >> 16) % (i + 1);
		int t = order[i];
		order[i] = order[j];
		order[j] = t;
	}
}

static void play_at_order_pos(int pos)
{
	if (pos < 0 || pos >= ntracks)
		return;
	order_pos = pos;
	nv_music_play(mus, order[pos]);
}

static void tap(int x, int y)
{
	int top = sbh;
	if (y >= top && y < top + dp(56) && x < margin + dp(44)) {
		running = 0;
		return;
	}
	int pcx = W() / 2;
	int bs = dp(52);
	if (y >= r_seek_y && y < r_seek_y + dp(60) && x >= seek_x &&
	    x <= seek_x + seek_w) {
		int64_t dur = nv_music_duration(mus);
		if (dur > 0)
			nv_music_seek(mus, dur * (x - seek_x) / seek_w);
		return;
	}
	if (y >= r_play && y < r_play + bs) {
		if (abs(x - pcx) <= dp(42)) {
			if (nv_music_state(mus) == NV_MUSIC_PLAYING)
				nv_music_pause(mus);
			else if (nv_music_state(mus) == NV_MUSIC_PAUSED)
				nv_music_resume(mus);
			else
				play_at_order_pos(order_pos);
			return;
		}
		if (abs(x - (pcx - dp(88))) <= dp(34)) {
			if (ntracks > 1)
				play_at_order_pos((order_pos - 1 + ntracks) % ntracks);
			return;
		}
		if (abs(x - (pcx + dp(88))) <= dp(34)) {
			if (ntracks > 1)
				play_at_order_pos((order_pos + 1) % ntracks);
			return;
		}
		int gx = margin + dp(46);
		if (abs(x - gx) <= dp(30)) {
			shuffle_on = !shuffle_on;
			order_build(shuffle_on);
			int cur = nv_music_index(mus);
			for (int i = 0; i < ntracks; i++)
				if (order[i] == cur)
					order_pos = i;
			return;
		}
		int fx = W() - margin - dp(46);
		if (abs(x - fx) <= dp(30)) {
			int idx = nv_music_index(mus);
			if (idx >= 0)
				favourite_toggle(nv_music_path(mus, idx));
			return;
		}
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

static void on_track(void *user, int index, const char *path)
{
	(void)user;
	(void)index;
	(void)path;
	meta_dirty = 1;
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
		char *want = tracks[start];
		qsort(tracks, ntracks, sizeof(char *), cmp_str);
		for (int i = 0; i < ntracks; i++)
			if (tracks[i] == want)
				start = i;
	}
	order_build(0);
	order_pos = start;

	mus = nv_music_create();
	if (!mus)
		return 1;
	nv_music_set_callbacks(mus, on_track, NULL, NULL);
	nv_music_set_playlist(mus, (const char *const *)tracks, ntracks);
	meta_load(tracks[start]);
	peaks_build(tracks[start]);
	if (nv_music_play(mus, start) != 0) {
		/* keep the UI up so the error line is visible */
	}

	draw();
	while (running) {
		int x = 0, y = 0;
		int ev = nv_poll(&x, &y);
		nv_music_poll(mus);
		if (meta_dirty) {
			int idx = nv_music_index(mus);
			if (idx >= 0) {
				free(cur_meta.cover);
				meta_load(nv_music_path(mus, idx));
				peaks_build(nv_music_path(mus, idx));
			}
			meta_dirty = 0;
			draw();
		}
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
	free(cur_meta.cover);
	nv_music_destroy(mus);
	for (int i = 0; i < ntracks; i++)
		free(tracks[i]);
	free(tracks);
	nv_ui_release();
	return 0;
}
