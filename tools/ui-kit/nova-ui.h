/* NovaLinux UI kit - direct DRM/KMS framebuffer + evdev touch, no external libs */
#ifndef NOVA_UI_H
#define NOVA_UI_H

#include <stdint.h>

#define NV_BG      0x0b0f14
#define NV_PANEL   0x141c25
#define NV_PANEL2  0x1b2733
#define NV_BORDER  0x2a3a49
#define NV_TEXT    0xe8eef4
#define NV_DIM     0x8fa1b3
#define NV_ACCENT  0x00c853
#define NV_DANGER  0xff5252
#define NV_WARN    0xffb300
#define NV_BLUE    0x40c4ff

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
void nv_text(int x, int y, int s, uint32_t rgb, const char *str);
int  nv_textw(int s, const char *str);
void nv_text_center(int y, int s, uint32_t rgb, const char *str);
void nv_text_right(int xr, int y, int s, uint32_t rgb, const char *str);
void nv_backlight(int level);

/* 1 = tap(x,y), 2 = key(code in x), 3 = gesture (see nv_gesture_kind).
 * Holding a finger still starts a drag: 4 = long press(x,y), then
 * 5 = drag move(x,y) while it moves, and 6 = drop(x,y) on release.
 * 7 = three-finger swipe (screenshot; x/y = centroid).  8 = two-finger
 * pinch (x/y = centroid); the zoom factor is the ratio of the current
 * finger spread to the spread when the gesture began, see
 * nv_pinch_scale().  A drag never fires a tap or a navigation gesture;
 * neither does multi-finger contact. */
#define NV_EV_TAP         1
#define NV_EV_KEY         2
#define NV_EV_GESTURE     3
#define NV_EV_LONG        4
#define NV_EV_DRAG        5
#define NV_EV_DROP        6
#define NV_EV_SCREENSHOT  7
#define NV_EV_PINCH       8
#define NV_LONG_MS    500  /* hold time before a drag starts */
#define NV_DRAG_SLOP  60   /* px of movement that cancels the long press */
int nv_poll(int *x, int *y);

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
	NV_GESTURE_SCROLL_DOWN /* vertical swipe down, mid screen */
};
int nv_gesture_kind(void);
/* Wait up to ms for an event (select on input fds before polling). */
int nv_wait(int ms);
void nv_drain_input(void);

/* Small helpers */
int nv_read_int(const char *path, int def);
int nv_read_str(const char *path, char *buf, int len);

#endif
