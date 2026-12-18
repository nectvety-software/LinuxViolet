/* QEAF music player model + Material now-playing card (framework API v6+).
 *
 * IMPORTANT: QEAPP ABI v7 has no audio output and no decoder. This component
 * does NOT make sound. It is the transport/queue model and the now-playing UI
 * that a native app (or a future ABI with an audio sink) can drive:
 *
 *   qeaf_musicplayer_init(&mp, api);
 *   qeaf_musicplayer_set_queue(&mp, index, count);
 *   qeaf_musicplayer_set_track(&mp, "Tên bài", "Nghệ sĩ", 214000);
 *   qeaf_musicplayer_play(&mp);
 *   qeaf_musicplayer_tick(&mp, dt_ms);
 *   qeaf_musicplayer_draw(&mp, 24, 200, 672, 220);
 *
 * Real playback for OS apps lives in tools/media/nova-music-player.h
 * (mpg123/aplay). Keeping this header honest avoids a fake "playing" state.
 */
#ifndef QEAF_MUSICPLAYER_H
#define QEAF_MUSICPLAYER_H

#include <stdint.h>

#include "qeaf_api.h"
#include "qeaf_material.h"

#define QEAF_MUSICPLAYER_HAS_AUDIO 0

enum qeaf_mp_state {
	QEAF_MP_STOPPED = 0,
	QEAF_MP_PLAYING = 1,
	QEAF_MP_PAUSED = 2
};

enum qeaf_mp_repeat {
	QEAF_MP_REPEAT_OFF = 0,
	QEAF_MP_REPEAT_ALL = 1,
	QEAF_MP_REPEAT_ONE = 2
};

typedef struct {
	const qeaf_app_api_v6 *api;
	int state;
	int index;
	int count;
	int repeat;
	int volume;
	int pos_ms;
	int dur_ms;
	char title[128];
	char subtitle[96];
	uint16_t surface;
	uint16_t ink;
	uint16_t accent;
} qeaf_musicplayer_t;

static inline void qeaf_mp_copy(char *dst, size_t cap, const char *src)
{
	size_t i = 0;
	if (dst == NULL || cap == 0)
		return;
	if (src != NULL) {
		while (src[i] != '\0' && i + 1 < cap) {
			dst[i] = src[i];
			i++;
		}
	}
	dst[i] = '\0';
}

/* Returns 0 for a v6-or-later table, -1 otherwise. */
static inline int qeaf_musicplayer_init(qeaf_musicplayer_t *mp,
					const qeaf_app_api_v2 *api)
{
	if (mp == NULL || api == NULL)
		return -1;
	if (api->abi_version < 6u ||
	    api->size < (uint32_t)sizeof(qeaf_app_api_v6))
		return -1;
	for (size_t i = 0; i < sizeof(*mp); i++)
		((uint8_t *)mp)[i] = 0;
	mp->api = (const qeaf_app_api_v6 *)api;
	mp->state = QEAF_MP_STOPPED;
	mp->index = 0;
	mp->count = 0;
	mp->repeat = QEAF_MP_REPEAT_OFF;
	mp->volume = 100;
	mp->surface = QEAF_MD_SURFACE;
	mp->ink = QEAF_MD_ON_SURFACE;
	mp->accent = QEAF_MD_PRIMARY;
	return 0;
}

static inline void qeaf_musicplayer_set_queue(qeaf_musicplayer_t *mp, int index,
					      int count)
{
	if (mp == NULL)
		return;
	mp->index = index < 0 ? 0 : index;
	mp->count = count < 0 ? 0 : count;
	if (mp->count > 0 && mp->index >= mp->count)
		mp->index = mp->count - 1;
}

static inline void qeaf_musicplayer_set_track(qeaf_musicplayer_t *mp,
					      const char *title,
					      const char *subtitle,
					      int duration_ms)
{
	if (mp == NULL)
		return;
	qeaf_mp_copy(mp->title, sizeof(mp->title), title);
	qeaf_mp_copy(mp->subtitle, sizeof(mp->subtitle), subtitle);
	mp->dur_ms = duration_ms > 0 ? duration_ms : 0;
	if (mp->pos_ms > mp->dur_ms)
		mp->pos_ms = mp->dur_ms;
}

static inline void qeaf_musicplayer_set_position(qeaf_musicplayer_t *mp, int ms)
{
	if (mp == NULL)
		return;
	if (ms < 0) ms = 0;
	if (mp->dur_ms > 0 && ms > mp->dur_ms) ms = mp->dur_ms;
	mp->pos_ms = ms;
}

static inline int qeaf_musicplayer_play(qeaf_musicplayer_t *mp)
{
	if (mp == NULL || mp->count <= 0)
		return -1;
	if (mp->state == QEAF_MP_STOPPED && mp->dur_ms > 0 && mp->pos_ms >= mp->dur_ms)
		mp->pos_ms = 0;
	mp->state = QEAF_MP_PLAYING;
	return 0;
}

static inline int qeaf_musicplayer_pause(qeaf_musicplayer_t *mp)
{
	if (mp == NULL || mp->state != QEAF_MP_PLAYING)
		return -1;
	mp->state = QEAF_MP_PAUSED;
	return 0;
}

static inline int qeaf_musicplayer_resume(qeaf_musicplayer_t *mp)
{
	if (mp == NULL || mp->state != QEAF_MP_PAUSED)
		return -1;
	mp->state = QEAF_MP_PLAYING;
	return 0;
}

static inline int qeaf_musicplayer_toggle(qeaf_musicplayer_t *mp)
{
	if (mp == NULL)
		return -1;
	if (mp->state == QEAF_MP_PLAYING)
		return qeaf_musicplayer_pause(mp);
	if (mp->state == QEAF_MP_PAUSED)
		return qeaf_musicplayer_resume(mp);
	return qeaf_musicplayer_play(mp);
}

static inline int qeaf_musicplayer_stop(qeaf_musicplayer_t *mp)
{
	if (mp == NULL)
		return -1;
	mp->state = QEAF_MP_STOPPED;
	mp->pos_ms = 0;
	return 0;
}

static inline int qeaf_musicplayer_next(qeaf_musicplayer_t *mp)
{
	if (mp == NULL || mp->count <= 0)
		return -1;
	mp->index = (mp->index + 1) % mp->count;
	mp->pos_ms = 0;
	mp->state = QEAF_MP_PLAYING;
	return mp->index;
}

static inline int qeaf_musicplayer_prev(qeaf_musicplayer_t *mp)
{
	if (mp == NULL || mp->count <= 0)
		return -1;
	mp->index = (mp->index + mp->count - 1) % mp->count;
	mp->pos_ms = 0;
	mp->state = QEAF_MP_PLAYING;
	return mp->index;
}

static inline int qeaf_musicplayer_seek(qeaf_musicplayer_t *mp, int ms)
{
	if (mp == NULL)
		return -1;
	qeaf_musicplayer_set_position(mp, ms);
	return 0;
}

static inline int qeaf_musicplayer_set_volume(qeaf_musicplayer_t *mp, int pct)
{
	if (mp == NULL)
		return -1;
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	mp->volume = pct;
	return 0;
}

static inline int qeaf_musicplayer_set_repeat(qeaf_musicplayer_t *mp, int mode)
{
	if (mp == NULL || mode < QEAF_MP_REPEAT_OFF ||
	    mode > QEAF_MP_REPEAT_ONE)
		return -1;
	mp->repeat = mode;
	return 0;
}

/* Advances the transport clock. Returns 1 when a non-looping track ended (the
 * caller should load the next track), else 0. */
static inline int qeaf_musicplayer_tick(qeaf_musicplayer_t *mp, int dt_ms)
{
	if (mp == NULL || mp->state != QEAF_MP_PLAYING)
		return 0;
	if (dt_ms > 0)
		mp->pos_ms += dt_ms;
	if (mp->dur_ms <= 0 || mp->pos_ms < mp->dur_ms)
		return 0;
	if (mp->repeat == QEAF_MP_REPEAT_ONE) {
		mp->pos_ms = 0;
		return 0;
	}
	mp->pos_ms = mp->dur_ms;
	mp->state = QEAF_MP_STOPPED;
	return 1;
}

static inline void qeaf_mp_fmt_time(char *out, size_t cap, int ms)
{
	if (ms < 0) ms = 0;
	int total = ms / 1000;
	int m = total / 60;
	int s = total % 60;
	size_t i = 0;
	if (m >= 100 && i + 1 < cap) out[i++] = (char)('0' + m / 100 % 10);
	if (m >= 10 && i + 1 < cap) out[i++] = (char)('0' + m / 10 % 10);
	if (i + 1 < cap) out[i++] = (char)('0' + m % 10);
	if (i + 1 < cap) out[i++] = ':';
	if (i + 1 < cap) out[i++] = (char)('0' + s / 10);
	if (i + 1 < cap) out[i++] = (char)('0' + s % 10);
	out[i] = '\0';
}

/* Draws a Material now-playing card. Returns 0, or -1 without v6 display. */
static inline int qeaf_musicplayer_draw(qeaf_musicplayer_t *mp, int x, int y,
					int w, int h)
{
	if (mp == NULL || mp->api == NULL || w < 160 || h < 96)
		return -1;
	const qeaf_app_api_v6 *api = mp->api;
	if (api->fill_rounded_rect == NULL || api->draw_text_ex == NULL ||
	    api->draw_elevation == NULL)
		return -1;

	api->draw_elevation(x, y, w, h, QEAF_MD_RADIUS_LG,
			    QEAF_ELEVATION_LOW);
	if (api->fill_rounded_rect(x, y, w, h, QEAF_MD_RADIUS_LG,
				   mp->surface) != 0)
		return -1;

	int pad = QEAF_MD_SPACE_3;
	const char *state = mp->state == QEAF_MP_PLAYING ? "PLAYING" :
			    mp->state == QEAF_MP_PAUSED ? "PAUSED" :
			    "READY";
	api->draw_text_ex(x + pad, y + pad, state, QEAF_TEXT_SIZE_CAPTION,
			  400u, mp->accent, mp->surface);
	api->draw_text_ex(x + pad, y + pad + 20, mp->title,
			  QEAF_TEXT_SIZE_TITLE, 700u, mp->ink, mp->surface);
	if (mp->subtitle[0] != '\0')
		api->draw_text_ex(x + pad, y + pad + 58, mp->subtitle,
				  QEAF_TEXT_SIZE_LABEL, 400u,
				  QEAF_MD_ON_VARIANT, mp->surface);

	int bar_x = x + pad;
	int bar_y = y + h - pad - 36;
	int bar_w = w - 2 * pad;
	if (bar_w > 0) {
		api->fill_rounded_rect(bar_x, bar_y, bar_w, 6,
				       QEAF_MD_RADIUS_PILL, QEAF_MD_OUTLINE);
		int fill = mp->dur_ms > 0 ? bar_w * mp->pos_ms / mp->dur_ms : 0;
		if (fill < 0) fill = 0;
		if (fill > bar_w) fill = bar_w;
		if (fill > 0)
			api->fill_rounded_rect(bar_x, bar_y, fill, 6,
					       QEAF_MD_RADIUS_PILL, mp->accent);
		char cur[16], dur[16];
		qeaf_mp_fmt_time(cur, sizeof(cur), mp->pos_ms);
		qeaf_mp_fmt_time(dur, sizeof(dur), mp->dur_ms);
		api->draw_text_ex(bar_x, bar_y + 10, cur,
				  QEAF_TEXT_SIZE_CAPTION, 400u,
				  QEAF_MD_ON_VARIANT, mp->surface);
		int dw = 0;
		if (api->measure_text != NULL) {
			qeaf_text_metrics_t mt;
			if (api->measure_text(dur, QEAF_TEXT_SIZE_CAPTION,
					      &mt) == 0)
				dw = mt.width;
		}
		api->draw_text_ex(bar_x + bar_w - dw, bar_y + 10, dur,
				  QEAF_TEXT_SIZE_CAPTION, 400u,
				  QEAF_MD_ON_VARIANT, mp->surface);
	}
	return 0;
}

#endif /* QEAF_MUSICPLAYER_H */
