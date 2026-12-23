/* NovaGesture Core - navigation gesture engine (see nova-gesture.h). */
#include "nova-gesture.h"
#include "nova-home-indicator.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONF_PATH "/opt/state/gesture.conf"

static struct ng_config cfg;
static int cfg_loaded;
static int sw = 1080, sh = 2340;

struct ng_ctx {
	int state;
	int zone;
	int sx, sy, cx, cy;
	long long t0, tlast, cross_t, last_move_t;
	int last_mx, last_my;
	int cross_mx, cross_my;   /* position when commit distance was crossed */
	int fingers;
	int crossed;
	int committed;
	int action;
	int multi;
};
static struct ng_ctx g;
static nv_hi_gesture_t hi;

/* ---------- configuration ---------- */

void ng_config_defaults(struct ng_config *c)
{
	memset(c, 0, sizeof(*c));
	c->enabled = 1;
	c->home = c->recents = c->back = c->app_switch = 1;
	c->left_edge = c->right_edge = c->top_edge = 1;
}

static int key_int(const char *line, const char *key, int *out)
{
	size_t kl = strlen(key);
	if(strncmp(line, key, kl) || line[kl] != '=')
		return 0;
	*out = atoi(line + kl + 1);
	return 1;
}

int ng_config_load(struct ng_config *c)
{
	ng_config_defaults(c);
	FILE *f = fopen(CONF_PATH, "r");
	if(!f)
		return 0;
	char line[128];
	while(fgets(line, sizeof(line), f)) {
		char *nl = strchr(line, '\n');
		if(nl) *nl = 0;
		key_int(line, "enabled", &c->enabled);
		key_int(line, "home", &c->home);
		key_int(line, "recents", &c->recents);
		key_int(line, "back", &c->back);
		key_int(line, "app_switch", &c->app_switch);
		key_int(line, "left_edge", &c->left_edge);
		key_int(line, "right_edge", &c->right_edge);
		key_int(line, "top_edge", &c->top_edge);
		key_int(line, "edge_w", &c->edge_w);
		key_int(line, "top_h", &c->top_h);
		key_int(line, "commit_px", &c->commit_px);
		key_int(line, "hold_ms", &c->hold_ms);
	}
	fclose(f);
	return 1;
}

int ng_config_save(const struct ng_config *c)
{
	FILE *f = fopen(CONF_PATH, "w");
	if(!f)
		return -1;
	fprintf(f,
		"enabled=%d\nhome=%d\nrecents=%d\nback=%d\napp_switch=%d\n"
		"left_edge=%d\nright_edge=%d\ntop_edge=%d\n"
		"edge_w=%d\ntop_h=%d\ncommit_px=%d\nhold_ms=%d\n",
		c->enabled, c->home, c->recents, c->back, c->app_switch,
		c->left_edge, c->right_edge, c->top_edge,
		c->edge_w, c->top_h, c->commit_px, c->hold_ms);
	fclose(f);
	return 0;
}

static const struct ng_config *conf(void)
{
	if(!cfg_loaded) {
		ng_config_load(&cfg);
		cfg_loaded = 1;
	}
	return &cfg;
}

void ng_reload_config(void)
{
	ng_config_load(&cfg);
	cfg_loaded = 1;
}

/* ---------- geometry ---------- */

void ng_set_screen(int w, int h)
{
	int nw = w > 0 ? w : sw;
	int nh = h > 0 ? h : sh;
	if(nw != sw || nh != sh) {
		/* Rotation/size change: drop any in-flight gesture so edge
		 * coordinates from the old orientation can never commit. The
		 * logical screen (and thus which edge is left/top/bottom) swaps
		 * here; app input maps raw panel coords through nv_touch_map. */
		sw = nw;
		sh = nh;
		memset(&g, 0, sizeof(g));
		g.state = NG_IDLE;
	}
}

static int unit(void)
{
	int m = sw < sh ? sw : sh;
	return m / 360 > 0 ? m / 360 : 1;
}

/* All zone sizes derive from live logical sw/sh and are clamped so a
 * rotated or unusual panel never turns most of the screen into a zone. */
int ng_edge_width(void)
{
	const struct ng_config *c = conf();
	int e = c->edge_w > 0 ? c->edge_w : NG_EDGE_DP * unit();
	int max = sw / 5;
	if(max < 1) max = 1;
	return e > max ? max : e;
}
int ng_top_height(void)
{
	const struct ng_config *c = conf();
	int t = c->top_h > 0 ? c->top_h : NG_TOP_DP * unit();
	int max = sh / 4;
	if(max < 1) max = 1;
	return t > max ? max : t;
}
int ng_bottom_height(void)
{
	int b = NG_BOTTOM_DP * unit();
	int max = sh / 4;
	if(max < 1) max = 1;
	return b > max ? max : b;
}

int ng_commit_distance(int zone)
{
	const struct ng_config *c = conf();
	int cm;
	if(c->commit_px > 0) {
		cm = c->commit_px;
	} else {
		switch(zone) {
		case NG_ZONE_BOTTOM: cm = NG_COMMIT_BOTTOM_DP * unit(); break;
		case NG_ZONE_TOP:    cm = NG_COMMIT_TOP_DP * unit(); break;
		default:             cm = NG_COMMIT_SIDE_DP * unit(); break;
		}
	}
	int lim = (zone == NG_ZONE_TOP || zone == NG_ZONE_BOTTOM) ?
	          sh / 2 : sw / 2;
	if(lim < 1) lim = 1;
	if(cm > lim) cm = lim;
	return cm;
}

int ng_hold_ms(void)
{
	const struct ng_config *c = conf();
	return c->hold_ms > 0 ? c->hold_ms : NG_RECENT_HOLD_MS;
}

static int commit_px(int zone) { return ng_commit_distance(zone); }
static int hold_ms(void) { return ng_hold_ms(); }
static int hold_slop(void) { return NG_HOLD_MOVE_DP * unit(); }

/* ---------- state machine ---------- */

static void reset(void)
{
	memset(&g, 0, sizeof(g));
	g.state = NG_IDLE;
	nv_hi_cancel(&hi);
}

/* Build the Home Indicator config for the live logical screen, honouring
 * NovaGesture's configured bottom inset/commit/hold overrides. */
static nv_hi_config_t hi_config(void)
{
	nv_hi_config_t c;
	nv_hi_config_default(&c);
	const struct ng_config *nc = conf();
	c.enabled = nc->enabled;
	c.gesture_inset_px = ng_bottom_height();
	c.commit_px = ng_commit_distance(NG_ZONE_BOTTOM);
	c.hold_ms = ng_hold_ms();
	return c;
}

int ng_state(void) { return g.state; }
int ng_zone(void) { return g.zone; }

void ng_begin(int x, int y, long long t_ms, int fingers)
{
	reset();
	const struct ng_config *c = conf();
	g.sx = g.cx = x;
	g.sy = g.cy = y;
	g.t0 = g.tlast = t_ms;
	g.last_move_t = t_ms;
	g.last_mx = x;
	g.last_my = y;
	g.fingers = fingers;
	g.state = NG_TOUCH_STARTED;
	if(!c->enabled || fingers != 1)
		return;

	int ew = ng_edge_width(), th = ng_top_height(), bh = ng_bottom_height();
	if(c->top_edge && y < th)
		g.zone = NG_ZONE_TOP;
	else if(y >= sh - bh)
		g.zone = NG_ZONE_BOTTOM;
	else if(c->left_edge && x < ew)
		g.zone = NG_ZONE_LEFT;
	else if(c->right_edge && x > sw - ew)
		g.zone = NG_ZONE_RIGHT;
	if(g.zone != NG_ZONE_NONE)
		g.state = NG_EDGE_DETECTED;
	if(g.zone == NG_ZONE_BOTTOM) {
		nv_hi_config_t hc = hi_config();
		nv_hi_gesture_init(&hi, &hc);
		nv_hi_touch_down(&hi, x, y, t_ms, sw, sh);
	}
}

static int dist_for(int zone, int x, int y)
{
	switch(zone) {
	case NG_ZONE_BOTTOM: return g.sy - y;           /* up */
	case NG_ZONE_TOP:    return y - g.sy;           /* down */
	case NG_ZONE_LEFT:   return x - g.sx;           /* right */
	case NG_ZONE_RIGHT:  return g.sx - x;           /* left */
	}
	return 0;
}

/* The swipe must be clearly along the zone's axis (same rule the old
 * classifier used: dominant axis at least twice the other). */
static int dominant(int zone, int x, int y)
{
	int dx = x - g.sx, dy = y - g.sy;
	int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
	switch(zone) {
	case NG_ZONE_BOTTOM:
	case NG_ZONE_TOP: return ady > 2 * adx;
	default:          return adx > 2 * ady;
	}
}

static int reached(int zone, int x, int y)
{
	return dist_for(zone, x, y) >= commit_px(zone) && dominant(zone, x, y);
}

void ng_move(int x, int y, long long t_ms)
{
	if(g.state == NG_IDLE || g.state == NG_GESTURE_COMMITTED ||
	   g.state == NG_GESTURE_CANCELLED)
		return;
	g.cx = x;
	g.cy = y;
	g.tlast = t_ms;
	if(g.zone == NG_ZONE_NONE) {
		g.state = NG_TRACKING;
		return;
	}
	if(g.zone == NG_ZONE_BOTTOM) {
		nv_hi_touch_move(&hi, x, y, t_ms);
		g.crossed = nv_hi_crossed(&hi);
		int ax = nv_hi_axis(&hi);
		if(ax == 1)
			g.state = g.crossed ? NG_SWIPE_DETECTED : NG_TRACKING;
		else if(ax == 2)
			g.state = NG_TRACKING;
		else
			g.state = NG_EDGE_DETECTED;
		return;
	}
	/* Only a real move (beyond jitter) resets the hold timer, so holding
	 * a finger still after crossing the bottom threshold becomes Recents
	 * after 350 ms; a slow continuous drag stays Home. */
	int dx = x - g.last_mx, dy = y - g.last_my;
	if(dx < 0) dx = -dx;
	if(dy < 0) dy = -dy;
	if(dx + dy >= hold_slop()) {
		g.last_mx = x;
		g.last_my = y;
		g.last_move_t = t_ms;
	}
	if(!g.crossed && reached(g.zone, x, y)) {
		g.crossed = 1;
		g.cross_t = t_ms;
		g.last_move_t = t_ms;
		g.last_mx = x;
		g.last_my = y;
		g.cross_mx = x;
		g.cross_my = y;
		g.state = NG_SWIPE_DETECTED;
	}
}

static int held(long long t_ms)
{
	if(!g.crossed) return 0;
	if(t_ms - g.last_move_t >= hold_ms()) return 1;
	if(t_ms - g.cross_t < hold_ms()) return 0;
	/* Panel jitter during a hold used to reset the clock; accept a still
	 * finger that has stayed near the crossing point for the hold window,
	 * while a slow continuous drag still ends as Home. */
	int dx = g.last_mx - g.cross_mx, dy = g.last_my - g.cross_my;
	if(dx < 0) dx = -dx;
	if(dy < 0) dy = -dy;
	return dx + dy <= 3 * hold_slop();
}

int ng_peek(long long t_ms)
{
	if(g.state == NG_IDLE || g.committed)
		return NG_NONE;
	const struct ng_config *c = conf();
	if(g.zone == NG_ZONE_BOTTOM) {
		int a = nv_hi_peek(&hi, t_ms);
		if(a == NV_HI_ACTION_RECENTS && c->recents) {
			g.state = NG_HOLD_DETECTED;
			return NG_RECENTS;
		}
		return NG_NONE;
	}
	if(g.crossed) {
		if(g.zone == NG_ZONE_BOTTOM && c->home) return NG_HOME;
		if(g.zone == NG_ZONE_TOP && c->top_edge) return NG_NOTIF;
		if((g.zone == NG_ZONE_LEFT || g.zone == NG_ZONE_RIGHT) && c->back)
			return NG_BACK;
	}
	return NG_NONE;
}

int ng_holding(long long t_ms)
{
	if(g.zone == NG_ZONE_BOTTOM)
		return nv_hi_holding(&hi, t_ms);
	return held(t_ms);
}

int ng_end(int x, int y, long long t_ms)
{
	if(g.state == NG_IDLE || g.committed)
		return NG_NONE;
	const struct ng_config *c = conf();
	int action = NG_CANCEL;

	if(g.multi || g.fingers != 1) {
		g.state = NG_GESTURE_CANCELLED;
		return NG_CANCEL;
	}

	if(g.zone == NG_ZONE_BOTTOM) {
		int a = nv_hi_touch_up(&hi, x, y, t_ms);
		int action = NG_CANCEL;
		if(a == NV_HI_ACTION_HOME)
			action = c->home ? NG_HOME : NG_CANCEL;
		else if(a == NV_HI_ACTION_RECENTS)
			action = c->recents ? NG_RECENTS :
			         c->home ? NG_HOME : NG_CANCEL;
		else if(a == NV_HI_ACTION_PREV_APP)
			action = c->app_switch ? NG_PREV_APP : NG_CANCEL;
		else if(a == NV_HI_ACTION_NEXT_APP)
			action = c->app_switch ? NG_NEXT_APP : NG_CANCEL;
		if(action != NG_CANCEL && action != NG_NONE) {
			g.action = action;
			g.committed = 1;
			g.state = NG_GESTURE_COMMITTED;
		} else {
			g.state = NG_GESTURE_CANCELLED;
		}
		return action;
	}

	/* If move samples were coalesced, still recognize a fast release that
	 * already lies past the commit distance. */
	if(g.zone != NG_ZONE_NONE && !g.crossed && reached(g.zone, x, y)) {
		g.crossed = 1;
		g.cross_t = t_ms;
		g.last_move_t = t_ms;
		g.last_mx = x;
		g.last_my = y;
		g.cross_mx = x;
		g.cross_my = y;
	}
	/* The finger must finish inside the gesture corridor (forward swipe,
	 * or held past threshold); reversing back cancels. */
	int crossed_ok = g.crossed && g.zone != NG_ZONE_NONE &&
			 reached(g.zone, x, y);

	switch(g.zone) {
	case NG_ZONE_BOTTOM:
		if(crossed_ok && (c->home || c->recents)) {
			/* Hold stationary ~350 ms after crossing -> Recent Apps;
			 * quick swipe up and release -> Home. */
			action = (held(t_ms) && c->recents) ? NG_RECENTS :
			         c->home ? NG_HOME : NG_CANCEL;
		}
		break;
	case NG_ZONE_TOP:
		/* Top edge pulls Control Center over the app without closing it. */
		if(crossed_ok && c->top_edge)
			action = NG_NOTIF;
		break;
	case NG_ZONE_LEFT:
	case NG_ZONE_RIGHT:
		/* Both side edges always map to Back; holding never changes the
		 * action (rules 1 and 2). */
		if(crossed_ok && c->back)
			action = NG_BACK;
		break;
	default:
		action = NG_CANCEL;
		break;
	}

	if(action != NG_CANCEL && action != NG_NONE) {
		g.action = action;
		g.committed = 1;
		g.state = NG_GESTURE_COMMITTED;
	} else {
		g.state = NG_GESTURE_CANCELLED;
	}
	return action;
}

void ng_cancel(void)
{
	if(!g.committed)
		g.state = NG_GESTURE_CANCELLED;
	nv_hi_cancel(&hi);
}

void ng_set_multitouch(int multi)
{
	if(multi)
		g.multi = 1;
}

int ng_progress(void)
{
	if(g.zone == NG_ZONE_NONE)
		return 0;
	if(g.zone == NG_ZONE_BOTTOM)
		return nv_hi_progress(&hi);
	int cm = commit_px(g.zone);
	int d = dist_for(g.zone, g.cx, g.cy);
	if(d < 0) d = 0;
	int p = d * 100 / (cm > 0 ? cm : 1);
	return p > 100 ? 100 : p;
}

int ng_side_progress(void)
{
	if(g.zone != NG_ZONE_LEFT && g.zone != NG_ZONE_RIGHT)
		return 0;
	return ng_progress();
}
