/* NovaLinux UI kit - direct DRM/KMS framebuffer + evdev touch, no external libs */
#ifndef NOVA_UI_H
#define NOVA_UI_H

#include <stdint.h>

/* QEAFIVELS Fluent Minimal design tokens.
 *
 * Palette roles resolve at runtime so every screen renders in both the
 * charcoal (dark) and neutral (light) themes; accent is the QEAFIVELS teal.
 * Per-app icon hues stay fixed, only surfaces/text/accent are themed. */
struct nv_theme_t {
	uint32_t bg;          /* app background                  */
	uint32_t surface;     /* card / panel                    */
	uint32_t surface_hi;  /* elevated surface, inputs, tiles */
	uint32_t surface_lo;  /* wells and slider tracks         */
	uint32_t border;
	uint32_t divider;
	uint32_t text;
	uint32_t text2;       /* secondary text                  */
	uint32_t text3;       /* tertiary text / disabled        */
	uint32_t accent;      /* QEAFIVELS teal                  */
	uint32_t accent_hi;
	uint32_t accent_soft; /* tinted accent surface           */
	uint32_t on_accent;
	uint32_t danger, warn, success, info;
	uint32_t scrim;
	int dark;
};

extern struct nv_theme_t nv_theme_state;

const struct nv_theme_t *nv_theme(void);
/* Loads /opt/state/theme (dark|light); charcoal when absent. */
void nv_theme_init(void);
/* Switch theme, persist it and repaint on the next present. */
void nv_theme_set_dark(int dark);
int  nv_theme_is_dark(void);

#define NV_BG          (nv_theme()->bg)
#define NV_PANEL       (nv_theme()->surface)
#define NV_PANEL2      (nv_theme()->surface_hi)
#define NV_PANEL3      (nv_theme()->surface_lo)
#define NV_BORDER      (nv_theme()->border)
#define NV_DIVIDER     (nv_theme()->divider)
#define NV_TEXT        (nv_theme()->text)
#define NV_DIM         (nv_theme()->text2)
#define NV_FAINT       (nv_theme()->text3)
#define NV_ACCENT      (nv_theme()->accent)
#define NV_ACCENT2     (nv_theme()->accent_hi)
#define NV_ACCENT_SOFT (nv_theme()->accent_soft)
#define NV_ON_ACCENT   (nv_theme()->on_accent)
#define NV_DANGER      (nv_theme()->danger)
#define NV_WARN        (nv_theme()->warn)
#define NV_DONE        (nv_theme()->success)
#define NV_BLUE        0x4cb8ff

struct nv_fb {
	int fd, w, h, bpp, stride, rgb565, drm;
	int dbl;                     /* double buffered via DRM page flip */
	uint8_t *mem;                /* current back buffer (draw here) */
	uint8_t *mem2;               /* second buffer for page flips */
	size_t len;
	uint32_t drm_fb_id, drm_fb_id2, pf_crtc;
	/* software rotation: apps draw on a logical canvas (w/h) that is
	 * rotated into the physical scanout buffers (pw/ph) at present time */
	int rot;                     /* 0, 90, 180, 270 degrees */
	int pw, ph;                  /* physical panel size */
	size_t pstride, scan_len;
	uint8_t *scan[2];
	uint32_t scan_id[2];
	int cur;
};

/* fb_init + input_scan + backlight on. 0 = ok. */
int nv_ui_init(void);
/* Drop DRM master and close fb; used before handing the display to an app. */
void nv_ui_release(void);

const struct nv_fb *nv_fb(void);
void nv_present(void);

/* Screen rotation. nv_ui_init() applies /opt/state/rotation; nv_set_rotation()
 * re-modesets to that angle and persists it for the next process. Apps keep
 * drawing in their normal coordinates: w/h become the logical canvas (so
 * 90/270 swap them) and touches are mapped back automatically. */
void nv_set_rotation(int deg);
int  nv_rotation(void);
/* Map a raw panel touch position to the current logical canvas. */
void nv_touch_map(int *x, int *y);

void nv_fill(int x, int y, int w, int h, uint32_t rgb);
/* nearest-neighbour RGB (3 bytes/px) blit, clipped to the given rect */
void nv_blit_rgb(int x, int y, int w, int h, const uint8_t *rgb, int sw, int sh,
		 int cx, int cy, int cw, int ch);
void nv_frame(int x, int y, int w, int h, int t, uint32_t rgb);
/* Filled rounded rectangle and its outline (thickness t). */
void nv_rrect(int x, int y, int w, int h, int r, uint32_t rgb);
void nv_rrect_outline(int x, int y, int w, int h, int r, int t, uint32_t rgb);
/* Blend a toward b; t is 0..255 (0 = a, 255 = b). */
uint32_t nv_mix(uint32_t a, uint32_t b, int t);
/* Text is rendered from the Roboto TrueType face (anti-aliased, real
 * Vietnamese glyphs) when /usr/share/fonts/Roboto.ttf is available; the
 * built-in 8x16 bitmap is the fallback.  s keeps the old bitmap scale: the
 * bitmap cell is 16*s px and TTF is scaled to 16*s px ascent+descent, so
 * existing layout code keeps working. */
void nv_text(int x, int y, int s, uint32_t rgb, const char *str);
int  nv_textw(int s, const char *str);
void nv_text_center(int y, int s, uint32_t rgb, const char *str);
void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str);

/* System font size (Settings > Accessibility > "Kích thước chữ"), stored
 * as a percent in /opt/state/font_scale (70..200, default 100). nv_text()
 * and nv_textw() scale every glyph by it, so all nova-ui apps follow the
 * one setting without changing their layouts; callers keep using the
 * unscaled size parameter s for geometry. The value is cached per process
 * (apps restart when the user changes it) unless set through
 * nv_font_scale_set(), which persists and applies it immediately. */
int  nv_font_scale_percent(void);
void nv_font_scale_set(int pct);

/* Google Material Icons glyph, centred in a size x size box.  `cp` is the
 * icon's codepoint (e.g. 0xE043 shuffle).  Loaded from
 * /usr/share/fonts/MaterialIcons.ttf; a no-op when the font is absent. */
void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp);
void nv_backlight(int level);

/* ---------- shared system status bar ----------
 * One implementation for system and developer apps, so clock, signal,
 * Wi-Fi and battery look the same everywhere (24 dp tall). */
struct nv_status_info {
	int cap;        /* battery 0..100, -1 unknown */
	int charging;
	int wifi;       /* a wlan0..3 interface is up */
	int wifi_bars;  /* 0..4 from RSSI, -1 = Wi-Fi off */
	int bars;       /* cellular/default-route signal 0..4 */
};

int  nv_status_height(void);
void nv_status_collect(struct nv_status_info *si);
/* Battery percent for display. Corrects gross fuel-gauge errors (violet QG
 * keeps a stale SOC across quick reboots) using the relaxed OCV. */
int  nv_batt_capacity(void);
/* Paints the strip at the top of the logical canvas; caller owns the
 * background it is drawn over. */
void nv_status_bar(const struct nv_status_info *si, uint32_t fg, uint32_t dim);

/* 1 = tap(x,y), 2 = key(code in x), 3 = gesture (see nv_gesture_kind).
 * Holding a finger still starts a drag: 4 = long press(x,y), then
 * 5 = drag move(x,y) while it moves, and 6 = drop(x,y) on release.
 * 7 = three-finger swipe (screenshot; x/y = centroid).  8 = two-finger
 * pinch (x/y = centroid); the zoom factor is the ratio of the current
 * finger spread to the spread when the gesture began, see
 * nv_pinch_scale().  9 = key release (code in x) so apps can implement
 * hold-to-repeat.  A drag never fires a tap or a navigation gesture;
 * neither does multi-finger contact. */
#define NV_EV_TAP         1
#define NV_EV_KEY         2
#define NV_EV_GESTURE     3
#define NV_EV_LONG        4
#define NV_EV_DRAG        5
#define NV_EV_DROP        6
#define NV_EV_SCREENSHOT  7
#define NV_EV_PINCH       8
#define NV_EV_KEYUP       9
#define NV_LONG_MS    500  /* hold time before a drag starts */
#define NV_DRAG_SLOP  60   /* px of movement that cancels the long press */
int nv_poll(int *x, int *y);

/* System volume overlay: the one OS volume HUD for every app. nv_poll()
 * itself feeds the volume keys here and swallows taps/drags on the HUD,
 * and nv_present() paints it last, so apps normally wire nothing; the
 * explicit calls remain for apps that want manual control. Levels live in
 * /opt/state/volume (media), volume_call (ring/call) and volume_alarm,
 * applied by /usr/bin/volume-set. Collapsed is the slim pill with a mute
 * button; tapping it expands the three-stream panel. */
int  nv_volume_level(void);
int  nv_volume_call_level(void);
int  nv_volume_alarm_level(void);
int  nv_volume_muted(void);
int  nv_volume_dnd(void);
int  nv_volume_step(int delta);
void nv_volume_key(int code, int down);
int  nv_volume_tick(void);
int  nv_volume_holding(void);
int  nv_volume_active(void);
void nv_volume_draw(void);
int  nv_volume_tap(int x, int y);
int  nv_volume_drag(int x, int y);
void nv_volume_drop(void);
void nv_volume_expand(void);

/* Pinch spread for the last NV_EV_PINCH: squared distance between the two
 * fingers now and when the contact began.  The app multiplies its start
 * zoom by sqrt(now / base); scaling is absolute so polling cannot lose
 * intermediate motion. */
int nv_pinch_dist2(void);
int nv_pinch_base_dist2(void);

/* Navigation gesture areas in display pixels - the single source of truth
 * for layout that must keep interactive controls out of the system strips
 * (same constants gesture_classify() uses). */
int nv_gesture_strip_height(void);  /* bottom Home/Recents strip */
int nv_back_strip_width(void);      /* left/right Back strip */
int nv_status_strip_height(void);   /* top shade pull-down strip */

/* Touches that start inside this region stream as drag events (NV_EV_DRAG)
 * instead of navigation gestures, ending with NV_EV_DROP on release; a
 * release without movement is still reported as a tap. Used by sliders and
 * for finger-follow page scrolling. w <= 0 clears the region. */
void nv_capture_region(int x, int y, int w, int h);

/* Origin (down point) and release velocity of the current/last drag, in
 * display pixels and pixels per second (positive = right/down). The
 * velocity is measured over the last ~120 ms of movement up to the drop,
 * so it stays valid while NV_EV_DROP is being handled. */
void nv_drag_origin(int *x, int *y);
void nv_drag_velocity(int *x, int *y);

/* Gesture navigation. nv_poll returns 3 when a swipe crossed a threshold; the
 * completed gesture is then read here. Recognition is done on the touch
 * release, using the down point, the swipe direction/distance and, for the
 * bottom-edge swipe, how long the finger stayed down after the threshold. */
enum {
	NV_GESTURE_NONE = 0,
	NV_GESTURE_BACK,       /* inward swipe from left or right edge */
	NV_GESTURE_HOME,       /* bottom edge swipe up */
	NV_GESTURE_RECENTS,    /* bottom edge swipe up, held >= 350 ms */
	NV_GESTURE_NOTIF,      /* top edge swipe down */
	NV_GESTURE_PAGE_NEXT,  /* horizontal swipe left, mid screen */
	NV_GESTURE_PAGE_PREV,  /* horizontal swipe right, mid screen */
	NV_GESTURE_SCROLL_UP,  /* vertical swipe up, mid screen */
	NV_GESTURE_SCROLL_DOWN, /* vertical swipe down, mid screen */
	NV_GESTURE_APP_SWITCH  /* side edge swipe inward, held */
};
int nv_gesture_kind(void);
/* Wait up to ms for an event (select on input fds before polling). */
int nv_wait(int ms);
void nv_drain_input(void);

/* Small helpers */
int nv_read_int(const char *path, int def);
int nv_read_str(const char *path, char *buf, int len);

#endif
