/* QEAF gamepad UI: a polished, multi-touch virtual stick + A/B/X/Y face
 * buttons. Header-only, no libc, no allocation.
 *
 * The library owns layout, multi-touch tracking, dead zone, edge masks and
 * drawing. An app feeds every qeaf_input_event_t and draws once per frame:
 *
 *   qeaf_gamepad_t gp;
 *   qeaf_gamepad_init(&gp);
 *   qeaf_gamepad_layout_landscape(&gp, 1560, 720);
 *   ...
 *   qeaf_gamepad_feed(&gp, event);
 *   qeaf_gamepad_tick(&gp, dt_ms);
 *   qeaf_gamepad_draw(api, &gp);
 *   if (qeaf_gamepad_pressed(&gp, QEAF_GP_A)) { ... }
 *   qeaf_gamepad_clear_edges(&gp);
 *
 * Two fingers can hold the stick and a face button at the same time. Button
 * meaning is app-defined; the visual colours follow the common Xbox layout
 * (A green, B red, X blue, Y yellow).
 */
#ifndef QEAF_GAMEPAD_UI_H
#define QEAF_GAMEPAD_UI_H

#include <stdint.h>

#include "qeaf_api.h"
#include "qeaf_native_abi.h"

#define QEAF_GP_MAX_POINTERS 6

enum {
	QEAF_GP_A = 0,
	QEAF_GP_B = 1,
	QEAF_GP_X = 2,
	QEAF_GP_Y = 3,
	QEAF_GP_BUTTONS = 4
};

#define QEAF_GP_BIT(i) (1u << (unsigned)(i))

typedef struct {
	int32_t cx, cy;
	int32_t radius;
	int32_t active;
	int32_t pointer;
	int32_t dx, dy;
	int32_t press_x, press_y;
} qeaf_gp_stick_t;

typedef struct {
	int32_t cx, cy;
	int32_t radius;
	uint16_t color;
	char label;
	int32_t active;
	int32_t pointer;
	uint32_t press_ms;
} qeaf_gp_button_t;

typedef struct {
	int32_t id;
	int32_t kind;      /* 0 free, 1 stick, 2 button */
	int32_t button;
} qeaf_gp_pointer_t;

typedef struct {
	qeaf_gp_stick_t stick;
	qeaf_gp_button_t btn[QEAF_GP_BUTTONS];
	qeaf_gp_pointer_t ptr[QEAF_GP_MAX_POINTERS];
	uint32_t down;
	uint32_t pressed;
	uint32_t released;
	uint32_t anim_ms;
} qeaf_gamepad_t;

static inline int32_t qeaf_gp_abs(int32_t v) { return v < 0 ? -v : v; }

static inline void qeaf_gamepad_init(qeaf_gamepad_t *gp)
{
	if (gp == NULL)
		return;
	for (size_t i = 0; i < sizeof(*gp); i++)
		((uint8_t *)gp)[i] = 0;
	gp->stick.pointer = -1;
	static const char labels[QEAF_GP_BUTTONS] = {'A', 'B', 'X', 'Y'};
	static const uint16_t colors[QEAF_GP_BUTTONS] = {
		0x07E0, 0xF800, 0x033F, 0xFFE0
	};
	for (int i = 0; i < QEAF_GP_BUTTONS; i++) {
		gp->btn[i].label = labels[i];
		gp->btn[i].color = colors[i];
		gp->btn[i].pointer = -1;
	}
	for (int i = 0; i < QEAF_GP_MAX_POINTERS; i++)
		gp->ptr[i].id = -1;
}

static inline void qeaf_gamepad_layout(qeaf_gamepad_t *gp,
				       int32_t scx, int32_t scy, int32_t sr,
				       int32_t bcx, int32_t bcy, int32_t gap,
				       int32_t br)
{
	if (gp == NULL || sr <= 0 || br <= 0)
		return;
	gp->stick.cx = scx;
	gp->stick.cy = scy;
	gp->stick.radius = sr;
	gp->stick.dx = gp->stick.dy = 0;
	gp->stick.active = 0;
	gp->stick.pointer = -1;
	/* Diamond: Y top, X left, B right, A bottom. */
	gp->btn[QEAF_GP_Y].cx = bcx;
	gp->btn[QEAF_GP_Y].cy = bcy - gap;
	gp->btn[QEAF_GP_X].cx = bcx - gap;
	gp->btn[QEAF_GP_X].cy = bcy;
	gp->btn[QEAF_GP_B].cx = bcx + gap;
	gp->btn[QEAF_GP_B].cy = bcy;
	gp->btn[QEAF_GP_A].cx = bcx;
	gp->btn[QEAF_GP_A].cy = bcy + gap;
	for (int i = 0; i < QEAF_GP_BUTTONS; i++) {
		gp->btn[i].radius = br;
		gp->btn[i].active = 0;
		gp->btn[i].pointer = -1;
	}
}

static inline void qeaf_gamepad_layout_landscape(qeaf_gamepad_t *gp,
						 int32_t w, int32_t h)
{
	int32_t r = h * 15 / 100;
	int32_t gap = h * 12 / 100;
	int32_t br = h * 6 / 100;
	qeaf_gamepad_layout(gp, w * 13 / 100, h / 2, r,
			    w * 89 / 100, h / 2, gap, br);
}

static inline void qeaf_gamepad_layout_portrait(qeaf_gamepad_t *gp,
						int32_t w, int32_t h)
{
	int32_t r = w * 18 / 100;
	int32_t gap = w * 11 / 100;
	int32_t br = w * 7 / 100;
	qeaf_gamepad_layout(gp, w * 20 / 100, h * 80 / 100, r,
			    w * 80 / 100, h * 78 / 100, gap, br);
}

static inline void qeaf_gamepad_tick(qeaf_gamepad_t *gp, uint32_t dt_ms)
{
	if (gp == NULL)
		return;
	gp->anim_ms += dt_ms;
}

static inline int32_t qeaf_gp_axis(const qeaf_gamepad_t *gp, int x_axis)
{
	if (gp == NULL || !gp->stick.active || gp->stick.radius <= 0)
		return 0;
	int32_t v = x_axis ? gp->stick.dx : gp->stick.dy;
	int32_t dead = gp->stick.radius / 6;
	int32_t av = qeaf_gp_abs(v);
	if (av < dead)
		return 0;
	int32_t scaled = (av - dead) * 1000 / (gp->stick.radius - dead);
	if (scaled > 1000)
		scaled = 1000;
	return v < 0 ? -scaled : scaled;
}

static inline int32_t qeaf_gamepad_axis_x(const qeaf_gamepad_t *gp)
{
	return qeaf_gp_axis(gp, 1);
}

static inline int32_t qeaf_gamepad_axis_y(const qeaf_gamepad_t *gp)
{
	return qeaf_gp_axis(gp, 0);
}

static inline int qeaf_gamepad_held(const qeaf_gamepad_t *gp, int button)
{
	return gp != NULL && button >= 0 && button < QEAF_GP_BUTTONS &&
	       (gp->down & QEAF_GP_BIT(button)) != 0;
}

static inline int qeaf_gamepad_pressed(const qeaf_gamepad_t *gp, int button)
{
	return gp != NULL && button >= 0 && button < QEAF_GP_BUTTONS &&
	       (gp->pressed & QEAF_GP_BIT(button)) != 0;
}

static inline int qeaf_gamepad_released(const qeaf_gamepad_t *gp, int button)
{
	return gp != NULL && button >= 0 && button < QEAF_GP_BUTTONS &&
	       (gp->released & QEAF_GP_BIT(button)) != 0;
}

static inline void qeaf_gamepad_clear_edges(qeaf_gamepad_t *gp)
{
	if (gp != NULL) {
		gp->pressed = 0;
		gp->released = 0;
	}
}

/* ---------------- touch tracking ---------------- */

static inline qeaf_gp_pointer_t *qeaf_gp_find(qeaf_gamepad_t *gp, int32_t id)
{
	for (int i = 0; i < QEAF_GP_MAX_POINTERS; i++)
		if (gp->ptr[i].kind != 0 && gp->ptr[i].id == id)
			return &gp->ptr[i];
	return NULL;
}

static inline qeaf_gp_pointer_t *qeaf_gp_alloc(qeaf_gamepad_t *gp, int32_t id)
{
	for (int i = 0; i < QEAF_GP_MAX_POINTERS; i++) {
		if (gp->ptr[i].kind == 0) {
			gp->ptr[i].id = id;
			gp->ptr[i].kind = 1;
			return &gp->ptr[i];
		}
	}
	return NULL;
}

static inline void qeaf_gp_stick_move(qeaf_gamepad_t *gp, int32_t x, int32_t y)
{
	qeaf_gp_stick_t *s = &gp->stick;
	int32_t dx = x - s->cx, dy = y - s->cy;
	int64_t len2 = (int64_t)dx * dx + (int64_t)dy * dy;
	int64_t r2 = (int64_t)s->radius * s->radius;
	if (len2 > r2) {
		int32_t len = 0;
		while ((int64_t)(len + 1) * (len + 1) <= len2)
			len++;
		if (len > 0) {
			dx = dx * s->radius / len;
			dy = dy * s->radius / len;
		}
	}
	s->dx = dx;
	s->dy = dy;
}

static inline void qeaf_gamepad_feed(qeaf_gamepad_t *gp,
				     const qeaf_input_event_t *ev)
{
	if (gp == NULL || ev == NULL || ev->type != QEAF_INPUT_TOUCH)
		return;
	int32_t id = (int32_t)ev->code;
	qeaf_gp_pointer_t *p = qeaf_gp_find(gp, id);

	if (ev->pressed) {
		if (p != NULL) {
			if (p->kind == 1)
				qeaf_gp_stick_move(gp, ev->x, ev->y);
			return;
		}
		p = qeaf_gp_alloc(gp, id);
		if (p == NULL)
			return;

		int32_t dx = ev->x - gp->stick.cx;
		int32_t dy = ev->y - gp->stick.cy;
		int32_t lim = gp->stick.radius + 14;
		if (dx * dx + dy * dy <= lim * lim) {
			if (gp->stick.active) {
				p->kind = 3;
				return;
			}
			gp->stick.active = 1;
			gp->stick.pointer = id;
			gp->stick.press_x = ev->x;
			gp->stick.press_y = ev->y;
			qeaf_gp_stick_move(gp, ev->x, ev->y);
			p->kind = 1;
			return;
		}
		for (int i = 0; i < QEAF_GP_BUTTONS; i++) {
			qeaf_gp_button_t *b = &gp->btn[i];
			int32_t bx = ev->x - b->cx;
			int32_t by = ev->y - b->cy;
			int32_t br = b->radius + 12;
			if (bx * bx + by * by <= br * br) {
				if (!b->active) {
					b->active = 1;
					b->pointer = id;
					b->press_ms = gp->anim_ms;
					gp->down |= QEAF_GP_BIT(i);
					gp->pressed |= QEAF_GP_BIT(i);
				}
				p->kind = 2;
				p->button = i;
				return;
			}
		}
		p->kind = 3; /* harmless pointer outside any control */
		return;
	}

	if (p == NULL)
		return;
	if (p->kind == 1 && gp->stick.pointer == id) {
		gp->stick.active = 0;
		gp->stick.pointer = -1;
		gp->stick.dx = gp->stick.dy = 0;
	} else if (p->kind == 2) {
		int i = p->button;
		if (i >= 0 && i < QEAF_GP_BUTTONS &&
		    gp->btn[i].pointer == id) {
			gp->btn[i].active = 0;
			gp->btn[i].pointer = -1;
			gp->down &= ~QEAF_GP_BIT(i);
			gp->released |= QEAF_GP_BIT(i);
		}
	}
	p->kind = 0;
	p->id = -1;
}

/* ---------------- drawing ---------------- */

static inline void qeaf_gp_disc(const qeaf_app_api_v6 *api, int32_t cx,
				int32_t cy, int32_t r, uint16_t color)
{
	if (api == NULL || api->fill_rounded_rect == NULL || r <= 0)
		return;
	(void)api->fill_rounded_rect(cx - r, cy - r, r * 2, r * 2, r, color);
}

static inline uint16_t qeaf_gp_mix(uint16_t a, uint16_t b, int t)
{
	int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
	int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
	int r = ar + (br - ar) * t / 100;
	int g = ag + (bg - ag) * t / 100;
	int bl = ab + (bb - ab) * t / 100;
	return (uint16_t)((r << 11) | (g << 5) | bl);
}

static inline void qeaf_gp_glyph(const qeaf_app_api_v6 *api, int32_t cx,
				 int32_t cy, char ch, int32_t scale,
				 uint16_t color)
{
	static const uint8_t A[7] = {14,17,17,31,17,17,17};
	static const uint8_t B[7] = {30,17,17,30,17,17,30};
	static const uint8_t X[7] = {17,17,10,4,10,17,17};
	static const uint8_t Y[7] = {17,17,10,4,4,4,4};
	const uint8_t *g = ch == 'A' ? A : ch == 'B' ? B : ch == 'X' ? X : Y;
	int32_t x0 = cx - 2 * scale;
	int32_t y0 = cy - 3 * scale;
	for (int r = 0; r < 7; r++)
		for (int c = 0; c < 5; c++)
			if (g[r] & (1u << (4 - c)))
				(void)api->fill_rounded_rect(
					x0 + c * scale, y0 + r * scale,
					scale, scale, 0, color);
}

static inline void qeaf_gamepad_draw(const qeaf_app_api_v6 *api,
				     const qeaf_gamepad_t *gp)
{
	if (api == NULL || gp == NULL || api->fill_rounded_rect == NULL)
		return;

	const qeaf_gp_stick_t *s = &gp->stick;
	int32_t r = s->radius;
	uint32_t t = gp->anim_ms;

	/* Stick glow: a breathing ring while held. */
	if (s->active) {
		int32_t pulse = (int32_t)((t / 9) % 10);
		qeaf_gp_disc(api, s->cx, s->cy, r + 12 + pulse,
			     qeaf_gp_mix(0x0A5F, 0x0000, 55));
	} else {
		qeaf_gp_disc(api, s->cx, s->cy, r + 8, 0x0841);
	}
	qeaf_gp_disc(api, s->cx, s->cy, r, 0x10B4);
	qeaf_gp_disc(api, s->cx, s->cy, r - 5, 0x2196);
	qeaf_gp_disc(api, s->cx, s->cy, r - 13, 0x0842);
	qeaf_gp_disc(api, s->cx, s->cy, r - 21, 0x0021);

	/* Cardinal ticks; the active directions light up cyan. */
	int32_t tick = r / 7 + 2;
	int32_t off = r - tick - 6;
	int32_t adx = qeaf_gp_abs(s->dx), ady = qeaf_gp_abs(s->dy);
	int32_t dead = r / 6;
	uint16_t on = 0x07FF, offc = 0x3186;
	(void)api->fill_rounded_rect(s->cx - 3, s->cy - off - tick, 6, tick,
				    3, s->dy < -dead ? on : offc);
	(void)api->fill_rounded_rect(s->cx - 3, s->cy + off, 6, tick,
				    3, s->dy > dead ? on : offc);
	(void)api->fill_rounded_rect(s->cx - off - tick, s->cy - 3, tick, 6,
				    3, s->dx < -dead ? on : offc);
	(void)api->fill_rounded_rect(s->cx + off, s->cy - 3, tick, 6,
				    3, s->dx > dead ? on : offc);
	(void)adx; (void)ady;

	/* Dotted trail from centre to the knob. */
	if (s->active) {
		int32_t kx = s->cx + s->dx / 2;
		int32_t ky = s->cy + s->dy / 2;
		for (int i = 1; i <= 4; i++) {
			int32_t px = s->cx + (kx - s->cx) * i / 5;
			int32_t py = s->cy + (ky - s->cy) * i / 5;
			qeaf_gp_disc(api, px, py, 2, 0x067F);
		}
	}

	/* Knob with a soft shadow and a specular highlight. */
	int32_t kx = s->cx + (s->active ? s->dx / 2 : 0);
	int32_t ky = s->cy + (s->active ? s->dy / 2 : 0);
	int32_t kr = r * 46 / 100;
	qeaf_gp_disc(api, kx + 3, ky + 4, kr + 3, 0x0000);
	qeaf_gp_disc(api, kx, ky, kr, s->active ? 0xB6FF : 0x9CF3);
	qeaf_gp_disc(api, kx - kr / 4, ky - kr / 4, kr / 2, 0xE71C);
	qeaf_gp_disc(api, kx, ky, kr / 5, s->active ? 0x07FF : 0x630C);

	for (int i = 0; i < QEAF_GP_BUTTONS; i++) {
		const qeaf_gp_button_t *b = &gp->btn[i];
		int32_t br = b->radius;
		int held = b->active != 0;
		int32_t by = b->cy + (held ? 3 : 0);
		int32_t rr = br - (held ? 2 : 0);
		uint32_t age = t - b->press_ms;

		/* Ripple behind the button: the base disc covers its middle,
		 * leaving a thin expanding halo. */
		if (held && age < 600)
			qeaf_gp_disc(api, b->cx, by, rr + 8 + (int32_t)(age / 18),
				     qeaf_gp_mix(b->color, 0x0000, 55));
		if (api->draw_elevation != NULL)
			(void)api->draw_elevation(b->cx - br - 4, by - br,
						  br * 2 + 8, br * 2 + 8, br,
						  QEAF_ELEVATION_LOW);

		qeaf_gp_disc(api, b->cx, by, br + 3, 0x0000);
		qeaf_gp_disc(api, b->cx, by, br, 0x10B4);
		qeaf_gp_disc(api, b->cx, by, br - 5, b->color);
		qeaf_gp_disc(api, b->cx, by, br - 12, 0x0842);
		qeaf_gp_disc(api, b->cx - br / 3, by - br / 3, br / 4, 0xE71C);
		qeaf_gp_disc(api, b->cx, by, br - 20, 0x0000);
		qeaf_gp_glyph(api, b->cx, by, b->label, br / 6,
			      held ? 0xFFFF : qeaf_gp_mix(b->color, 0xFFFF, 62));
	}
}

#endif /* QEAF_GAMEPAD_UI_H */
