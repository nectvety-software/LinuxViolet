/* C shim between the Rust nova-ui front-ends (music/video players) and
 * nova-ui (DRM/KMS + evdev).
 * Keeps every nova-ui struct/signature on the C side; Rust only sees plain
 * integers and byte buffers. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nova-ui.h"
#include "nova-status.h"
#include "nova-kb.h"
#include "nova-clipboard.h"
#include "nova-media-volume.h"
#include "nova-home-indicator.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

int vui_init(void) { return nv_ui_init(); }
void vui_release(void) { nv_ui_release(); }
void vui_present(void) { nv_present(); }
void vui_splash(const char *title, const char *subtitle, int percent)
{
	nv_splash_draw(title ? title : "", subtitle ? subtitle : "", 0, percent);
}
int vui_w(void) { return nv_fb()->w; }
int vui_h(void) { return nv_fb()->h; }
int vui_bpp(void) { return nv_fb()->bpp; }

void vui_fill(int x, int y, int w, int h, uint32_t c) { nv_fill(x, y, w, h, c); }
void vui_rrect(int x, int y, int w, int h, int r, uint32_t c)
{
	nv_rrect(x, y, w, h, r, c);
}
void vui_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t c)
{
	nv_rrect_outline(x, y, w, h, r, t, c);
}
void vui_text(int x, int y, int s, uint32_t c, const char *t)
{
	nv_text(x, y, s, c, t);
}
int vui_textw(int s, const char *t) { return nv_textw(s, t); }
void vui_icon(int cx, int cy, int size, unsigned cp, uint32_t c)
{
	nv_icon(cx, cy, size, c, cp);
}
void vui_text_center(int y, int s, uint32_t c, const char *t)
{
	nv_text_center(y, s, c, t);
}
void vui_blit(int x, int y, int w, int h, const uint8_t *rgb, int sw, int sh)
{
	const struct nv_fb *fb = nv_fb();
	if (!rgb || !fb || !fb->mem || w <= 0 || h <= 0 || sw <= 0 || sh <= 0)
		return;
	/* Fast path: the caller already produced a destination-sized RGB888
	 * buffer (video conversion path). Write pixels straight to the
	 * framebuffer instead of going through nv_blit_rgb's per-pixel
	 * source-coordinate scaling math. */
	if (sw == w && sh == h && (fb->bpp == 32 || fb->bpp == 16)) {
		int x0 = x < 0 ? 0 : x;
		int y0 = y < 0 ? 0 : y;
		int x1 = x + w > fb->w ? fb->w : x + w;
		int y1 = y + h > fb->h ? fb->h : y + h;
		if (fb->bpp == 32) {
			for (int yy = y0; yy < y1; yy++) {
				const uint8_t *sp = rgb + ((size_t)(yy - y) * w + (x0 - x)) * 3;
				uint32_t *dp = (uint32_t *)(fb->mem + (size_t)yy * fb->stride) + x0;
				int n = x1 - x0;
				for (int i = 0; i < n; i++) {
					uint32_t r = sp[0], g = sp[1], b = sp[2];
					dp[i] = (r << 16) | (g << 8) | b;
					sp += 3;
				}
			}
		} else {
			for (int yy = y0; yy < y1; yy++) {
				const uint8_t *sp = rgb + ((size_t)(yy - y) * w + (x0 - x)) * 3;
				uint16_t *dp = (uint16_t *)(fb->mem + (size_t)yy * fb->stride) + x0;
				int n = x1 - x0;
				for (int i = 0; i < n; i++) {
					unsigned r = sp[0], g = sp[1], b = sp[2];
					dp[i] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
					sp += 3;
				}
			}
		}
		return;
	}
	/* Streaming/scaled fallback: clip and let nv_blit_rgb scale. */
	nv_blit_rgb(x, y, w, h, rgb, sw, sh, x, y, w, h);
}

/* Alpha-blended RGBA blit (favicons, app icons) onto the current frame. */
void vui_blit_rgba(int x, int y, int w, int h, const uint8_t *rgba, int sw, int sh)
{
	const struct nv_fb *fb = nv_fb();
	if (!rgba || w <= 0 || h <= 0 || sw <= 0 || sh <= 0 || !fb->mem)
		return;
	for (int yy = 0; yy < h; yy++) {
		int dy = y + yy;
		if (dy < 0 || dy >= fb->h)
			continue;
		int sy = (int)((long)yy * sh / h);
		uint32_t *drow = (uint32_t *)(fb->mem + (size_t)dy * fb->stride);
		for (int xx = 0; xx < w; xx++) {
			int dx = x + xx;
			if (dx < 0 || dx >= fb->w)
				continue;
			int sx = (int)((long)xx * sw / w);
			const uint8_t *p = rgba + ((size_t)sy * sw + sx) * 4;
			int a = p[3];
			if (!a)
				continue;
			uint32_t d = drow[dx];
			int r = (int)((d >> 16) & 0xff), g = (int)((d >> 8) & 0xff), b = (int)(d & 0xff);
			r = (p[0] * a + r * (255 - a)) / 255;
			g = (p[1] * a + g * (255 - a)) / 255;
			b = (p[2] * a + b * (255 - a)) / 255;
			drow[dx] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
		}
	}
}
uint32_t vui_mix(uint32_t a, uint32_t b, int t) { return nv_mix(a, b, t); }
void vui_backlight(int l) { nv_backlight(l); }
int vui_status_h(void) { return nv_status_height(); }
void vui_status(uint32_t fg, uint32_t dim)
{
	struct nv_status_info si;
	nv_status_collect(&si);
	nv_status_bar(&si, fg, dim);
}
int vui_poll(int *x, int *y) { return nv_poll(x, y); }
int vui_wait(int ms) { return nv_wait(ms); }
int vui_gesture(void) { return nv_gesture_kind(); }
void vui_capture(int x, int y, int w, int h) { nv_capture_region(x, y, w, h); }
void vui_drag_origin(int *x, int *y) { nv_drag_origin(x, y); }
void vui_drag_velocity(int *x, int *y) { nv_drag_velocity(x, y); }
int vui_back_strip(void) { return nv_back_strip_width(); }
int vui_status_strip(void) { return nv_status_strip_height(); }
int vui_gesture_strip(void) { return nv_gesture_strip_height(); }
int vui_safe_bottom(void)
{
    return nv_hi_default_safe_bottom(nv_fb()->w, nv_fb()->h);
}
int vui_read_int(const char *p, int d) { return nv_read_int(p, d); }
int vui_read_str(const char *p, char *b, int n) { return nv_read_str(p, b, n); }
int vui_dark(void) { return nv_theme_is_dark(); }
int vui_pinch_dist2(void) { return nv_pinch_dist2(); }
int vui_pinch_base_dist2(void) { return nv_pinch_base_dist2(); }

/* ---- suspend/resume helpers (nova-ui.c) ---- */
void vui_drain(void) { nv_drain_input(); }
void vui_save_backdrop(void) { nv_save_backdrop(); }

/* ---- shared OS clipboard (nova-clipboard.c) ---- */
int vui_clip_add_text(const char *t) { return nv_clip_add_text(t); }
int vui_clip_add_uri(const char *t) { return nv_clip_add_uri(t); }
int vui_clip_add_file(const char *t) { return nv_clip_add_file(t); }
int vui_clip_latest_text(char *out, int cap)
{
	return nv_clip_latest_text(out, cap > 0 ? (size_t)cap : 0);
}
int vui_clip_count(void) { return nv_clip_count(); }
int vui_clip_kind(int idx) { return nv_clip_kind(idx); }
int vui_clip_label(int idx, char *out, int cap)
{
	return nv_clip_label(idx, out, cap > 0 ? (size_t)cap : 0);
}
int vui_clip_text(int idx, char *out, int cap)
{
	return nv_clip_text(idx, out, cap > 0 ? (size_t)cap : 0);
}
int vui_clip_paths(int idx, char *out, int cap)
{
	return nv_clip_paths(idx, out, cap > 0 ? (size_t)cap : 0);
}

/* ---- system volume overlay (nova-ui.c) ---- */
int vui_volume_level(void) { return nv_volume_level(); }
int vui_volume_step(int delta) { return nv_volume_step(delta); }
void vui_volume_key(int code, int down) { nv_volume_key(code, down); }
int vui_volume_tick(void) { return nv_volume_tick(); }
int vui_volume_holding(void) { return nv_volume_holding(); }
int vui_volume_active(void) { return nv_volume_active(); }
void vui_volume_draw(void) { nv_volume_draw(); }
void vui_volume_expand(void) { nv_volume_expand(); }
int vui_volume_stream_level(int stream) { return nv_volume_stream_level(stream); }
int vui_volume_selected_stream(void) { return nv_volume_selected_stream(); }
int vui_volume_route_stream(void) { return nv_volume_route_stream(); }
int vui_volume_set_stream(int stream, int level) { return nv_volume_set_stream(stream, level); }
int vui_volume_set_stream_ex(int stream, int level, int flags) { return nv_volume_set_stream_ex(stream, level, flags); }
int vui_volume_select_stream(int stream) { return nv_volume_select_stream(stream); }
void vui_volume_set_active(int stream, int active) { nv_volume_set_active(stream, active); }
int vui_volume_stream_active(int stream) { return nv_volume_stream_active(stream); }

/* ---- media playback volume component (org.novalinux.media-volume) ---- */
int vui_mvol_level(void) { return nv_mvol_level(); }
int vui_mvol_set_level(int level) { return nv_mvol_set_level(level); }
int vui_mvol_adjust(int delta) { return nv_mvol_adjust(delta); }
void vui_mvol_set_active(int active) { nv_mvol_set_active(active); }
int vui_mvol_is_active(void) { return nv_mvol_is_active(); }
void vui_mvol_process_s16(int16_t *samples, int frames, int channels)
{
	nv_mvol_process_s16(samples, (size_t)(frames > 0 ? frames : 0), channels);
}

/* OS theme colours for menus that should match the system UI. */
void vui_os_palette(uint32_t *out)
{
	out[0] = NV_BG;
	out[1] = NV_PANEL;
	out[2] = NV_PANEL2;
	out[3] = NV_TEXT;
	out[4] = NV_DIM;
	out[5] = NV_ACCENT;
	out[6] = NV_ACCENT_SOFT;
}

/* ---- shared OS keyboard (nova-kb.c) ---- */
static struct kb_geo vui_kb_geo;
static int vui_kb_icon(int x, int y, int w, int h, const char *name,
                       uint32_t fg, uint32_t bg)
{
	(void)bg;
	unsigned cp = 0;
	if (!strcmp(name, "search")) cp = 0xE8B6;
	else if (!strcmp(name, "play")) cp = 0xE037;
	else if (!strcmp(name, "gallery")) cp = 0xE3B0;
	else if (!strcmp(name, "apps")) cp = 0xE5C3;
	else if (!strcmp(name, "settings")) cp = 0xE8B8;
	else if (!strcmp(name, "clipboard")) cp = 0xE14F;
	else if (!strcmp(name, "mic")) cp = 0xE029;
	if (!cp) return 0;
	nv_icon(x + w / 2, y + h / 2, (w < h ? w : h) * 2 / 3, fg, cp);
	return 1;
}

void vui_kb_layout(int page, int bottom, int toolbar)
{
	kb_layout(page, bottom, toolbar, &vui_kb_geo);
}
int vui_kb_height(void) { return vui_kb_geo.h; }
int vui_kb_top(void) { return vui_kb_geo.y; }

void vui_kb_draw(int page, int shift, int vi)
{
	nv_fill(0, vui_kb_geo.y, nv_fb()->w, vui_kb_geo.h, NV_BG);
	kb_draw_toolbar(&vui_kb_geo, vui_kb_icon);
	kb_draw(&vui_kb_geo, page, shift, vi, vui_kb_icon);
}
int vui_kb_tool_hit(int x, int y)
{
	return kb_tool_hit(&vui_kb_geo, x, y);
}
void vui_kb_clip_draw(int offset)
{
	kb_clip_draw(&vui_kb_geo, offset);
}
int vui_kb_clip_tap(int offset, int x, int y)
{
	return kb_clip_tap(&vui_kb_geo, offset, x, y);
}
int vui_kb_clip_total(void) { return kb_clip_total(); }
int vui_kb_clip_rows(void) { return kb_clip_rows(&vui_kb_geo); }
int vui_kb_clip_payload(int idx, char *out, int cap)
{
	return kb_clip_payload(idx, out, cap > 0 ? (size_t)cap : 0);
}

/* Returns the K_* code, or -1 when the point misses every key. */
int vui_kb_hit(int page, int x, int y, int *code, char *label, int cap)
{
	const struct kb_key *k = kb_hit(&vui_kb_geo, page, x, y);
	if (!k)
		return -1;
	if (code)
		*code = k->code;
	if (label && cap > 0) {
		const char *l = k->label ? k->label : "";
		int n = 0;
		while (l[n] && n < cap - 1) {
			label[n] = l[n];
			n++;
		}
		label[n] = 0;
	}
	return 0;
}

/* JPEG frame -> RGB888 (malloc'd, free with vui_jpeg_free). */
unsigned char *vui_jpeg(const unsigned char *buf, int len, int *w, int *h)
{
	int comp = 0;
	unsigned char *px = stbi_load_from_memory(buf, len, w, h, &comp, 3);
	return px;
}
void vui_jpeg_free(void *p) { stbi_image_free(p); }

/* Copy the last presented frame to a PPM, same channel as the shell. */
void vui_dump_ppm(const char *path)
{
	const struct nv_fb *fb = nv_fb();
	uint8_t *src = fb->dbl ? fb->mem2 : fb->mem;
	FILE *f = src ? fopen(path, "wb") : NULL;
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", fb->w, fb->h);
	unsigned char *row = malloc((size_t)fb->w * 3);
	if (row) {
		for (int y = 0; y < fb->h; y++) {
			if (fb->bpp == 16) {
				uint16_t *p = (uint16_t *)(src + (size_t)y * fb->stride);
				for (int x = 0; x < fb->w; x++) {
					uint16_t c = p[x];
					row[x * 3] = (unsigned char)(((c >> 11) & 31) * 255 / 31);
					row[x * 3 + 1] = (unsigned char)(((c >> 5) & 63) * 255 / 63);
					row[x * 3 + 2] = (unsigned char)((c & 31) * 255 / 31);
				}
			} else {
				uint32_t *p = (uint32_t *)(src + (size_t)y * fb->stride);
				for (int x = 0; x < fb->w; x++) {
					uint32_t c = p[x];
					row[x * 3] = (c >> 16) & 0xff;
					row[x * 3 + 1] = (c >> 8) & 0xff;
					row[x * 3 + 2] = c & 0xff;
				}
			}
			fwrite(row, 1, (size_t)fb->w * 3, f);
		}
		free(row);
	}
	fclose(f);
}
