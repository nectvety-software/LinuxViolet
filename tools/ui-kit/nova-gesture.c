/* NovaGesture Core - navigation gesture engine (see nova-gesture.h). */
#include "nova-gesture.h"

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
	long long t0, tlast, cross_t;
	int fingers;
	int crossed;
	int committed;
	int action;
	int multi;
};
static struct ng_ctx g;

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
	if(w > 0) sw = w;
	if(h > 0) sh = h;
}

static int unit(void)
{
	int m = sw < sh ? sw : sh;
	return m / 360 > 0 ? m / 360 : 1;
}

int ng_edge_width(void)
{
	const struct ng_config *c = conf();
	return c->edge_w > 0 ? c->edge_w : 30 * unit();
}
int ng_top_height(void)
{
	const struct ng_config *c = conf();
	return c->top_h > 0 ? c->top_h : 50 * unit();
}
int ng_bottom_height(void) { return 57 * unit(); }

static int commit_px(int zone)
{
	const struct ng_config *c = conf();
	if(c->commit_px > 0)
		return c->commit_px;
	switch(zone) {
	case NG_ZONE_BOTTOM: return 87 * unit();
	case NG_ZONE_TOP:    return 80 * unit();
	default:             return 73 * unit();
	}
}

static int hold_ms(void)
{
	const struct ng_config *c = conf();
	return c->hold_ms > 0 ? c->hold_ms : 350;
}

/* ---------- state machine ---------- */

static void reset(void)
{
	memset(&g, 0, sizeof(g));
	g.state = NG_IDLE;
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
	if(!g.crossed && reached(g.zone, x, y)) {
		g.crossed = 1;
		g.cross_t = t_ms;
		g.state = NG_SWIPE_DETECTED;
	}
}

static int held(long long t_ms)
{
	return g.crossed && t_ms - g.cross_t >= hold_ms();
}

int ng_peek(long long t_ms)
{
	if(g.state == NG_IDLE || g.committed)
		return NG_NONE;
	if(held(t_ms) && g.zone != NG_ZONE_NONE && g.zone != NG_ZONE_TOP) {
		g.state = NG_HOLD_DETECTED;
		return g.zone == NG_ZONE_BOTTOM ? NG_RECENTS : NG_APP_SWITCH;
	}
	if(g.crossed) {
		if(g.zone == NG_ZONE_BOTTOM) return NG_HOME;
		if(g.zone == NG_ZONE_TOP) return NG_NOTIF;
		return NG_BACK;
	}
	return NG_NONE;
}

int ng_holding(long long t_ms)
{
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

	int d = dist_for(g.zone, x, y);
	(void)d;
	if(g.zone != NG_ZONE_NONE && !g.crossed && reached(g.zone, x, y)) {
		g.crossed = 1;
		g.cross_t = t_ms;
	}

	switch(g.zone) {
	case NG_ZONE_BOTTOM:
		if(g.crossed && (c->home || c->recents))
			action = held(t_ms) && c->recents ? NG_RECENTS :
			         c->home ? NG_HOME : NG_CANCEL;
		break;
	case NG_ZONE_TOP:
		if(g.crossed && c->top_edge)
			action = NG_NOTIF;
		break;
	case NG_ZONE_LEFT:
	case NG_ZONE_RIGHT:
		if(g.crossed) {
			if(held(t_ms) && c->app_switch)
				action = NG_APP_SWITCH;
			else if(c->back)
				action = NG_BACK;
		}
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
