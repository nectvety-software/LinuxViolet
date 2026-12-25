/* Host stand-in for nova-ui so the shell can be rendered to PPM offline. */
#ifndef HOST_SHIM_H
#define HOST_SHIM_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    void *mem;
    int32_t w, h, stride;
} gal_fb_t;

void gal_fb(gal_fb_t *out);

struct nv_fb {
    int fd, w, h, bpp, stride, rgb565, drm, dbl;
    int rot, pw, ph, cur;
    uint8_t *mem, *mem2;
    size_t len, pstride, scan_len;
    uint8_t *scan[2];
    uint32_t scan_id[2];
};

#define NV_EV_TAP         1
#define NV_EV_KEY         2
#define NV_EV_GESTURE     3
#define NV_EV_LONG        4
#define NV_EV_DRAG        5
#define NV_EV_DROP        6
#define NV_EV_SCREENSHOT  7
#define NV_EV_PINCH       8
#define NV_EV_KEYUP       9
#define NV_EV_DOWN        10

/* Theme token used by the folder rename/PIN screens (dark panel colour). */
#define NV_PANEL 0x171C22

enum {
    NV_GESTURE_NONE = 0,
    NV_GESTURE_BACK,
    NV_GESTURE_HOME,
    NV_GESTURE_RECENTS,
    NV_GESTURE_NOTIF,
    NV_GESTURE_PAGE_NEXT,
    NV_GESTURE_PAGE_PREV,
    NV_GESTURE_SCROLL_UP,
    NV_GESTURE_SCROLL_DOWN,
    NV_GESTURE_APP_SWITCH,
    NV_GESTURE_APP_PREV,
    NV_GESTURE_APP_NEXT
};

int  nv_ui_init(void);
void nv_ui_release(void);
const struct nv_fb *nv_fb(void);
void nv_present(void);
void nv_backlight(int level);
int  nv_poll(int *x, int *y);
int  nv_wait(int ms);
int  nv_gesture_kind(void);
void nv_capture_region(int x, int y, int w, int h);
void nv_capture_long_press(int on);
void nv_capture_down_event(int on);
void nv_drag_origin(int *x, int *y);
void nv_drag_velocity(int *x, int *y);
int  nv_gesture_strip_height(void);
#include "../ui-kit/nova-volume.h"
int  nv_volume_level(void);
int  nv_volume_ring_level(void);
int  nv_volume_call_level(void);
int  nv_volume_alarm_level(void);
int  nv_volume_stream_level(int stream);
int  nv_volume_muted(void);
int  nv_volume_dnd(void);
int  nv_volume_tick(void);
int  nv_volume_active(void);
int  nv_volume_holding(void);
int  nv_volume_selected_stream(void);
int  nv_volume_route_stream(void);
int  nv_volume_set_stream(int stream, int level);
int  nv_volume_set_stream_ex(int stream, int level, int flags);
int  nv_volume_select_stream(int stream);
void nv_volume_set_override(int stream);
void nv_volume_set_active(int stream, int active);
int  nv_volume_stream_active(int stream);
int  nv_volume_step(int delta);
void nv_drain_input(void);
int  nv_back_strip_width(void);
int  nv_status_strip_height(void);
int  nv_read_int(const char *path, int def);
int  nv_read_str(const char *path, char *buf, int len);

/* Font customization published by nova-ui.h on device; the host preview
 * links this shim instead of nova-ui.c, so it provides the same entry
 * points (readable state files + env overrides for rendering tests). */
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
int  nv_true_tone_enabled(void);
void nv_true_tone_set(int on);
int  nv_ambient_lux(void);
void nv_set_rotation(int deg);
int  nv_rotation(void);

/* shared status strip (nova-status.c) */
#include "../ui-kit/nova-status.h"

#endif
