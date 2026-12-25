/* NovaLinux UI kit - direct DRM/KMS framebuffer + evdev touch, no external libs */
#ifndef NOVA_UI_H
#define NOVA_UI_H

#define NOVA_UI_COMPONENT_VERSION "0.1.0"

#include <stddef.h>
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

/* WSI: import an external dma-buf (e.g. GPU-rendered, exported via
 * VK_KHR_external_memory_fd / SCM_RIGHTS) into a DRM framebuffer on the
 * master fd and page-flip it to the panel, waiting for vblank. `width`,
 * `height` and `pitch` are the buffer's physical pixel geometry. Returns 0
 * on success, -1 on failure. The imported fb/handle are tracked and released
 * on the next call or on nv_ui_release(). */
int nv_flip_dmabuf(int dmabuf_fd, uint32_t width, uint32_t height,
                   uint32_t pitch);
/* DRM framebuffer id of the last imported dma-buf (0 if none). */
uint32_t nv_wsi_fb_id(void);

/* Interval between the last two vblanks, in microseconds, measured from the
 * timestamps DRM_IOCTL_WAIT_VBLANK returns (0 until the first flip waits on
 * one). Use it to pace app ticks to the panel instead of assuming 60.00 Hz:
 * 16 ms ticks against a 60 Hz panel drift a whole frame every ~24 frames. */
int nv_vblank_interval_us(void);

/* Cheap first-frame launch splash: call immediately after nv_ui_init()
 * before expensive loading/drawing. Fills the theme background, draws a
 * rounded app badge (Material icon `icon_cp`, or a neutral N mark when 0),
 * title, optional subtitle and a progress bar (percent 0..100), then
 * presents. Reuses cached fonts so the first launch frame stays cheap. */
void nv_splash_draw(const char *title, const char *subtitle,
                    unsigned icon_cp, int percent);

/* Save the currently displayed logical canvas to /run/nova_cc_backdrop so
 * the shell can slide Control Center down over the live app frame while
 * the app process keeps its state (suspended, not closed). */
void nv_save_backdrop(void);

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

/* Font customization (Settings > Display > Customize): family index,
 * weight (0 regular, 1 medium, 2 bold) and italic flag persist in
 * /opt/state/font_{family,weight,italic}. nv_text() and the VQE shell both
 * read them; family paths resolve through NOVA_FONT_DIR / NOVA_FONT_FILE
 * on host previews and /usr/share/fonts on the device. The style is
 * synthetic (extra ink for weight, a shear for italic) so one TTF covers
 * every choice. */
int  nv_font_family_count(void);
const char *nv_font_family_label(int i);
const char *nv_font_family_path(int i);
int  nv_font_family_index(void);
void nv_font_family_set(int i);
int  nv_font_weight(void);
void nv_font_weight_set(int w);
int  nv_font_italic(void);
void nv_font_italic_set(int on);
void nv_font_reset(void);

/* True Tone: warm the display in low ambient light so white looks the same
 * in a dark room, a lit room and daylight. The toggle lives in
 * /opt/state/true_tone; ambient lux comes from an IIO illuminance channel or
 * /opt/state/ambient_lux (written by a sensor daemon or host preview).
 * nv_ambient_lux() returns -1 when no sensor is available. */
int  nv_true_tone_enabled(void);
void nv_true_tone_set(int on);
int  nv_ambient_lux(void);

/* Google Material Icons glyph, centred in a size x size box.  `cp` is the
 * icon's codepoint (e.g. 0xE043 shuffle).  Loaded from
 * /usr/share/fonts/MaterialIcons.ttf; a no-op when the font is absent. */
void nv_icon(int cx, int cy, int size, uint32_t rgb, unsigned cp);
void nv_backlight(int level);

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
/* Optional capture-region touch-down notification (nv_capture_down_event):
 * fired once at the start of a touch inside the capture region so scroll
 * surfaces can cancel fling inertia before the finger moves. */
#define NV_EV_DOWN        10
#define NV_LONG_MS    500  /* hold time before a drag starts */
#define NV_DRAG_SLOP  60   /* px of movement that cancels the long press */
int nv_poll(int *x, int *y);

/* System volume overlay: the one OS volume HUD for every app. nv_poll()
 * itself feeds the volume keys here and swallows taps/drags on the HUD,
 * and nv_present() paints it last, so apps normally wire nothing; the
 * explicit calls remain for apps that want manual control. Levels live in
 * in the central nova-volume state (media, ring/notification, alarm,
 * call), applied by /usr/bin/volume-set. Collapsed is the slim pill with
 * a mute button; tapping it expands the four-stream panel. */
#include "nova-volume.h"

int  nv_volume_level(void);                 /* media stream level */
int  nv_volume_ring_level(void);            /* ring/notification level */
int  nv_volume_call_level(void);
int  nv_volume_alarm_level(void);
int  nv_volume_stream_level(int stream);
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

/* Shared-state entry points for Control Center and apps. */
int  nv_volume_selected_stream(void);
int  nv_volume_route_stream(void);
int  nv_volume_set_stream(int stream, int level);       /* apply + HUD */
int  nv_volume_set_stream_ex(int stream, int level, int flags);
int  nv_volume_select_stream(int stream);               /* no HUD */
void nv_volume_set_override(int stream);                /* -1 clears */
void nv_volume_set_active(int stream, int active);      /* playback marker */
int  nv_volume_stream_active(int stream);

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
/* Safe area for the Home Indicator bar (from org.novalinux.home-indicator);
 * apps may also include "nova-home-indicator.h" directly. */
int nv_back_strip_width(void);      /* left/right Back strip */
int nv_status_strip_height(void);   /* top shade pull-down strip */

/* Touches that start inside this region stream as drag events (NV_EV_DRAG)
 * instead of navigation gestures, ending with NV_EV_DROP on release; a
 * release without movement is still reported as a tap. Used by sliders and
 * for finger-follow page scrolling. w <= 0 clears the region. */
void nv_capture_region(int x, int y, int w, int h);

/* Enable/disable NV_EV_DOWN for touches starting inside the capture region.
 * Default 0 to preserve existing pollers; scroll screens turn it on. */
void nv_capture_down_event(int on);

/* When enabled, a finger held still inside the capture region still emits
 * NV_EV_LONG after NV_LONG_MS (then streams NV_EV_DRAG on movement and
 * NV_EV_DROP on release). Off by default so sliders/sheets stay silent. */
void nv_capture_long_press(int on);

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
	NV_GESTURE_APP_SWITCH, /* side edge swipe inward, held */
	NV_GESTURE_APP_PREV,   /* swipe right along bottom bar: newer/prev app */
	NV_GESTURE_APP_NEXT    /* swipe left along bottom bar: older/next app */
};
int nv_gesture_kind(void);
/* Wait up to ms for an event (select on input fds before polling). */
int nv_wait(int ms);
void nv_drain_input(void);

/* Small helpers */
int nv_read_int(const char *path, int def);
int nv_read_str(const char *path, char *buf, int len);

#endif
