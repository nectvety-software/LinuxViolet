/* Shared OS volume HUD geometry and painting.
 *
 * One renderer for both the DRM framebuffer (tools/ui-kit/nova-ui.c) and the
 * Firefox X11 bridge (tools/display-bridge/phone/nova_ui_x11.c), so the HUD
 * shown over Gecko is the OS volume overlay, not a separate Firefox UI.
 * Every function is static inline because the header is compiled into both
 * translation units; callers pass the current framebuffer via nv_fb().
 */
#ifndef NOVA_VOLUME_HUD_H
#define NOVA_VOLUME_HUD_H

#include <stdio.h>
#include "nova-ui.h"
#include "nova-volume.h"

typedef struct { int x, y, w, h; } nvh_rect_t;

static inline int nvh_unit(const struct nv_fb *fb)
{
	int s = fb->w < fb->h ? fb->w : fb->h;
	int u = s / 360;
	return u < 1 ? 1 : u;
}

static inline int nvh_in(const nvh_rect_t *r, int x, int y)
{
	return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static inline void nvh_pill_geo(const struct nv_fb *fb, nvh_rect_t *pill,
				nvh_rect_t *mute)
{
	int u = nvh_unit(fb);
	int pw = 64 * u, ph = 244 * u;
	int x = fb->w - pw - 10 * u;
	int total = ph + 12 * u + 48 * u;
	int y = (fb->h - total) / 2;
	if (y < 0) y = 0;
	pill->x = x; pill->y = y; pill->w = pw; pill->h = ph;
	mute->x = x + (pw - 48 * u) / 2;
	mute->y = y + ph + 12 * u;
	mute->w = 48 * u; mute->h = 48 * u;
}

static inline void nvh_panel_geo(const struct nv_fb *fb, nvh_rect_t *card,
				 nvh_rect_t bars[NV_VOL_STREAM_COUNT],
				 nvh_rect_t *btns)
{
	int u = nvh_unit(fb);
	int cw = 328 * u, chh = 224 * u;
	int x = fb->w - cw - 12 * u;
	int y = (fb->h - chh - 64 * u) / 2;
	if (y < 0) y = 0;
	card->x = x; card->y = y; card->w = cw; card->h = chh;
	int inner = cw - 32 * u;
	int gap = 10 * u;
	int slot = (inner - (NV_VOL_STREAM_COUNT - 1) * gap) /
		   NV_VOL_STREAM_COUNT;
	for (int i = 0; i < NV_VOL_STREAM_COUNT; i++) {
		bars[i].w = 32 * u;
		bars[i].h = 132 * u;
		bars[i].x = x + 16 * u + i * (slot + gap) +
			    (slot - bars[i].w) / 2;
		bars[i].y = y + 42 * u;
	}
	btns->x = x; btns->y = y + chh + 12 * u;
	btns->w = cw; btns->h = 52 * u;
}

static inline int nvh_level_at(const nvh_rect_t *t, int y)
{
	int v = (t->y + t->h - y) * 100 / t->h;
	return v < 0 ? 0 : v > 100 ? 100 : v;
}

static inline int nvh_hit_stream(const struct nv_fb *fb, int x, int y)
{
	nvh_rect_t card, bars[NV_VOL_STREAM_COUNT], btns;
	int u = nvh_unit(fb);
	nvh_panel_geo(fb, &card, bars, &btns);
	for (int s = 0; s < NV_VOL_STREAM_COUNT; s++) {
		nvh_rect_t t = bars[s];
		t.x -= 8 * u; t.w += 16 * u;
		t.y -= 6 * u; t.h += 12 * u;
		if (nvh_in(&t, x, y))
			return s;
	}
	return -1;
}

/* ---------- HUD icons: Google Material Icons (fonts.google.com/icons) ----------
 * Codepoints verified against tools/ui-kit/fonts/MaterialIcons-Regular.ttf
 * (the same MaterialIcons.ttf shipped at /usr/share/fonts on the device):
 *   music_note E405, notifications E7F4, alarm E855, phone_in_talk E61D,
 *   volume_off E04F, tune E429, graphic_eq E1B8,
 *   do_not_disturb_on E644. */
#define NVH_IC_MEDIA   0xE405u
#define NVH_IC_RING    0xE7F4u
#define NVH_IC_ALARM   0xE855u
#define NVH_IC_CALL    0xE61Du
#define NVH_IC_MUTE    0xE04Fu
#define NVH_IC_TUNE    0xE429u
#define NVH_IC_EQ      0xE1B8u
#define NVH_IC_DND     0xE644u

static inline unsigned nvh_stream_icon(int stream)
{
	switch (stream) {
	case NV_VOL_STREAM_RING: return NVH_IC_RING;
	case NV_VOL_STREAM_ALARM: return NVH_IC_ALARM;
	case NV_VOL_STREAM_CALL: return NVH_IC_CALL;
	default: return NVH_IC_MEDIA;
	}
}

static inline const char *nvh_stream_label(int stream)
{
	switch (stream) {
	case NV_VOL_STREAM_RING: return "Chuông";
	case NV_VOL_STREAM_ALARM: return "Báo thức";
	case NV_VOL_STREAM_CALL: return "Gọi";
	default: return "Nhạc";
	}
}

/* Collapsed: floating vertical Volume Slider Popup. Material stream icon
 * badge at the top, vertical track + thumb, live percent, tune (expand)
 * icon at the bottom, and a round mute button below. */
static inline void nvh_draw_collapsed(const struct nv_fb *fb, int u)
{
	nvh_rect_t pill, mute;
	nvh_pill_geo(fb, &pill, &mute);
	int cx = pill.x + pill.w / 2;
	int s = nv_vol_selected();
	int lvl = nv_vol_get_level(s);
	int muted = nv_vol_is_muted();

	nv_rrect(pill.x, pill.y, pill.w, pill.h, pill.w / 2, NV_PANEL);
	nv_rrect_outline(pill.x, pill.y, pill.w, pill.h, pill.w / 2, 1,
			 NV_BORDER);

	/* Stream badge (Material Icons font). */
	int br = 21 * u;
	int by = pill.y + 34 * u;
	nv_rrect(cx - br, by - br, 2 * br, 2 * br, br,
		 muted ? NV_PANEL2 : NV_ACCENT);
	if (muted)
		nv_rrect_outline(cx - br, by - br, 2 * br, 2 * br, br, 1,
				 NV_BORDER);
	nv_icon(cx, by, 24 * u, muted ? NV_DIM : NV_ON_ACCENT,
		nvh_stream_icon(s));

	/* Vertical slider track, fill and thumb. */
	int tw = 22 * u;
	int ty0 = pill.y + 72 * u;
	int ty1 = pill.y + pill.h - 72 * u;
	nv_rrect(cx - tw / 2, ty0, tw, ty1 - ty0, tw / 2, NV_PANEL2);
	int fh = (ty1 - ty0) * lvl / 100;
	if (fh > 0)
		nv_rrect(cx - tw / 2, ty1 - fh, tw, fh, tw / 2, NV_ACCENT);
	int ky = ty1 - fh;
	if (ky < ty0) ky = ty0;
	if (ky > ty1) ky = ty1;
	int kr = 10 * u;
	nv_rrect(cx - kr, ky - kr, 2 * kr, 2 * kr, kr, NV_TEXT);
	int dr = 4 * u;
	nv_rrect(cx - dr, ky - dr, 2 * dr, 2 * dr, dr,
		 muted ? NV_DIM : NV_ACCENT);

	/* Live percentage (Roboto), adaptive on tiny panels. */
	char pct[8];
	snprintf(pct, sizeof(pct), "%d%%", lvl);
	int psz = u >= 2 ? 2 : 1;
	int ptw = nv_textw(psz, pct);
	nv_text(cx - ptw / 2, ty1 + 10 * u, psz,
		muted ? NV_DIM : NV_TEXT, pct);

	/* Material `tune` icon: tap the pill to open the four-stream dialog. */
	nv_icon(cx, pill.y + pill.h - 24 * u, 16 * u, NV_DIM, NVH_IC_TUNE);

	/* Round mute button below (Material `volume_off`). */
	int mcx = mute.x + mute.w / 2, mcy = mute.y + mute.h / 2;
	int mr = mute.w / 2;
	nv_rrect(mcx - mr, mcy - mr, 2 * mr, 2 * mr, mr,
		 muted ? NV_ACCENT : NV_PANEL);
	if (!muted)
		nv_rrect_outline(mcx - mr, mcy - mr, 2 * mr, 2 * mr, mr, 1,
				 NV_BORDER);
	nv_icon(mcx, mcy, 20 * u, muted ? NV_ON_ACCENT : NV_TEXT,
		NVH_IC_MUTE);
}

/* Expanded: Volume Dialog with Material icon header, four independent
 * stream sliders (icons from Material Icons font in round badges), and
 * mute / do-not-disturb pill buttons with Material icons. */
static inline void nvh_draw_expanded(const struct nv_fb *fb, int u)
{
	nvh_rect_t card, bars[NV_VOL_STREAM_COUNT], btns;
	nvh_panel_geo(fb, &card, bars, &btns);
	int selected = nv_vol_selected();
	int muted = nv_vol_is_muted(), dnd = nv_vol_is_dnd();

	nv_rrect(card.x, card.y, card.w, card.h, 28 * u, NV_PANEL);
	nv_rrect_outline(card.x, card.y, card.w, card.h, 28 * u, 1, NV_BORDER);

	/* Header: graphic_eq icon + title + selected stream/percent. */
	int hs = u >= 2 ? 3 : 2;
	nv_icon(card.x + 24 * u, card.y + (u >= 2 ? 22 * u : 20 * u),
		u >= 2 ? 22 * u : 18 * u, NV_ACCENT, NVH_IC_EQ);
	nv_text(card.x + 40 * u, card.y + (u >= 2 ? 10 * u : 13 * u),
		hs, NV_TEXT, "Âm lượng");
	if (u >= 2) {
		char rt[96];
		snprintf(rt, sizeof(rt), "%s  %d%%", nvh_stream_label(selected),
			 nv_vol_get_level(selected));
		int rw = nv_textw(2, rt);
		nv_text(card.x + card.w - 18 * u - rw, card.y + 15 * u, 2,
			NV_DIM, rt);
	}

	for (int s = 0; s < NV_VOL_STREAM_COUNT; s++) {
		nvh_rect_t *t = &bars[s];
		int lvl = nv_vol_get_level(s);
		nv_rrect(t->x, t->y, t->w, t->h, t->w / 2, NV_PANEL2);
		int fh = t->h * lvl / 100;
		if (fh > 4 * u)
			nv_rrect(t->x, t->y + t->h - fh, t->w, fh, t->w / 2,
				 NV_ACCENT);
		if (s == selected)
			nv_rrect_outline(t->x - 3 * u, t->y - 3 * u, t->w + 6 * u,
					 t->h + 6 * u, t->w / 2 + 3 * u, 2,
					 NV_ACCENT);
		int cx = t->x + t->w / 2;
		int ir = 13 * u;
		int iy = t->y + t->h - 24 * u;
		nv_rrect(cx - ir, iy - ir, 2 * ir, 2 * ir, ir,
			 s == selected ? NV_PANEL : NV_PANEL2);
		nv_icon(cx, iy, 18 * u,
			s == selected ? NV_ACCENT : NV_DIM,
			nvh_stream_icon(s));
		const char *lab = nvh_stream_label(s);
		int lsz = nv_textw(2, lab) > t->w + 24 * u ? 1 : 2;
		int lw = nv_textw(lsz, lab);
		nv_text(cx - lw / 2, t->y + t->h + 8 * u, lsz,
			s == selected ? NV_TEXT : NV_DIM, lab);
	}

	nv_rrect(btns.x, btns.y, btns.w, btns.h, btns.h / 2, NV_PANEL);
	nv_rrect_outline(btns.x, btns.y, btns.w, btns.h, btns.h / 2, 1,
			 NV_BORDER);
	int midx = btns.x + btns.w / 2;
	nv_fill(midx, btns.y + 10 * u, 1, btns.h - 20 * u, NV_DIVIDER);
	if (muted)
		nv_rrect(btns.x + 4 * u, btns.y + 4 * u, btns.w / 2 - 8 * u,
			 btns.h - 8 * u, btns.h / 2 - 4 * u, NV_ACCENT_SOFT);
	if (dnd)
		nv_rrect(midx + 4 * u, btns.y + 4 * u, btns.w / 2 - 8 * u,
			 btns.h - 8 * u, btns.h / 2 - 4 * u, NV_ACCENT_SOFT);

	int ty = btns.y + (btns.h - 32) / 2;
	int iw = 18 * u, gap = 6 * u;
	{
		const char *lab = "Im lặng";
		int lw = nv_textw(2, lab);
		int cx = btns.x + btns.w / 4;
		int x0 = cx - (iw + gap + lw) / 2;
		uint32_t tc = muted ? NV_ACCENT : NV_TEXT;
		nv_icon(x0 + iw / 2, btns.y + btns.h / 2, iw, tc, NVH_IC_MUTE);
		nv_text(x0 + iw + gap, ty, 2, tc, lab);
	}
	{
		const char *lab = "Không làm phiền";
		int lw = nv_textw(2, lab);
		int cx = midx + btns.w / 4;
		int x0 = cx - (iw + gap + lw) / 2;
		uint32_t tc = dnd ? NV_ACCENT : NV_TEXT;
		nv_icon(x0 + iw / 2, btns.y + btns.h / 2, iw, tc, NVH_IC_DND);
		nv_text(x0 + iw + gap, ty, 2, tc, lab);
	}
}

static inline void nvh_draw(const struct nv_fb *fb, int expanded)
{
	if (!fb || fb->w <= 0 || fb->h <= 0)
		return;
	int u = nvh_unit(fb);
	if (expanded)
		nvh_draw_expanded(fb, u);
	else
		nvh_draw_collapsed(fb, u);
}

/* Bounding box of the visible overlay, used for the X11 HUD window and its
 * shape mask. */
static inline void nvh_bounds(const struct nv_fb *fb, int expanded,
			      int *x, int *y, int *w, int *h)
{
	if (x) *x = 0;
	if (y) *y = 0;
	if (w) *w = 0;
	if (h) *h = 0;
	if (!fb || fb->w <= 0 || fb->h <= 0)
		return;
	if (expanded) {
		nvh_rect_t card, bars[NV_VOL_STREAM_COUNT], btns;
		nvh_panel_geo(fb, &card, bars, &btns);
		if (x) *x = card.x;
		if (y) *y = card.y;
		if (w) *w = card.w;
		if (h) *h = btns.y + btns.h - card.y;
	} else {
		nvh_rect_t pill, mute;
		nvh_pill_geo(fb, &pill, &mute);
		if (x) *x = pill.x;
		if (y) *y = pill.y;
		if (w) *w = pill.w;
		if (h) *h = mute.y + mute.h - pill.y;
	}
}

#endif /* NOVA_VOLUME_HUD_H */
