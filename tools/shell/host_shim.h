/* Host stand-in for nova-ui so the shell can be rendered to PPM offline. */
#ifndef HOST_SHIM_H
#define HOST_SHIM_H

#include <stdint.h>
#include <stddef.h>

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
    NV_GESTURE_APP_SWITCH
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
void nv_drag_origin(int *x, int *y);
void nv_drag_velocity(int *x, int *y);
int  nv_gesture_strip_height(void);
int  nv_volume_level(void);
int  nv_volume_call_level(void);
int  nv_volume_alarm_level(void);
int  nv_volume_muted(void);
int  nv_volume_dnd(void);
int  nv_volume_tick(void);
int  nv_volume_active(void);
void nv_drain_input(void);
int  nv_back_strip_width(void);
int  nv_status_strip_height(void);
int  nv_read_int(const char *path, int def);
int  nv_read_str(const char *path, char *buf, int len);
void nv_set_rotation(int deg);
int  nv_rotation(void);

/* shared status strip (nova-status.c) */
struct nv_status_info {
	int cap;
	int charging;
	int wifi;
	int wifi_bars;
	int bars;
};
int  nv_status_height(void);
void nv_status_collect(struct nv_status_info *si);
int  nv_batt_capacity(void);

#endif
