/* QEAF native ABI v7-v11 host implementation for NovaLinux.
 *
 * The app canvas is 720x1560 RGB565 (the QEAF engine profile "violet"); it is
 * scaled 1.5x onto the phone's 1080x2340 XRGB8888 framebuffer at present time.
 * v2-v6 modules receive the frozen v6 table; v7 modules receive the v7 table
 * with storage and now_ms; v8 adds shared clipboard/IME/font scale; v9 adds
 * host-brokered TCP/UDP sockets gated on net.internet; v10 adds the OS-owned
 * system overlay gated on ui.overlay; v11 adds OS-brokered PCM playback and
 * capture, media volume and WCD9375/LPASS/TAS2563 routing gated on
 * audio.playback / audio.capture (backed by nova-audiod).
 */
#ifndef QEAF_HOST_H
#define QEAF_HOST_H

#include <stdint.h>

#include "qeaf_api.h"
#include "qeaf_native_abi.h"

#define QEAF_CANVAS_W 720
#define QEAF_CANVAS_H 1560
#define QEAF_LANDSCAPE_W 1560
#define QEAF_LANDSCAPE_H 720

/* Loads manifest.json permissions from app_dir and returns the granted mask.
 * A manifest without a permissions array gets ui.display + input.receive. */
uint32_t qeaf_host_permissions(const char *app_dir);

/* Prepares the canvas and fills the v6 table. Must be called once before
 * create(); the module only stores the table pointer. */
void qeaf_host_init(const char *app_dir, uint32_t granted);

/* Selects the logical canvas. The module draws in these coordinates; the
 * host scales the selected rectangle at present time. The maximum storage is
 * QEAF_CANVAS_W * QEAF_CANVAS_H. */
void qeaf_host_set_canvas(int width, int height);
int qeaf_host_canvas_w(void);
int qeaf_host_canvas_h(void);

/* Manifest "fullscreen": true. The app canvas keeps the whole panel and the
 * OS status bar is not painted over it. The Home Indicator, gesture zones,
 * keyboard, overlays and volume HUD stay exactly as they are. Default off. */
void qeaf_host_set_fullscreen(int on);

const qeaf_app_api_v6 *qeaf_host_api_v6(void);
const qeaf_app_api_v7 *qeaf_host_api_v7(void);
const qeaf_app_api_v8 *qeaf_host_api_v8(void);
const qeaf_app_api_v9 *qeaf_host_api_v9(void);
const qeaf_app_api_v10 *qeaf_host_api_v10(void);
const qeaf_app_api_v11 *qeaf_host_api_v11(void);
const qeaf_app_api_v12 *qeaf_host_api_v12(void);

/* OS audio service streams (ABI v11). Closed when the app stops, crashes or
 * hands off to the shell (SIGSTOP) so the next foreground app can play. */
void qeaf_host_audio_reset(void);

/* System overlay (ABI v10). The host owns the pill queue and pixels; the
 * runtime routes touches through qeaf_host_overlay_touch() first and calls
 * qeaf_host_overlay_reset() when the app stops/dies so nothing outlives it. */
int  qeaf_host_overlay_touch(int x, int y, int phase); /* 1 down, 2 move, 0 up */
void qeaf_host_overlay_reset(void);

/* Clears the canvas to the module's starting background. */
void qeaf_host_clear(void);

/* Returns the accumulated drawing-dirty flag and clears it. */
int qeaf_host_take_dirty(void);
/* Non-zero once the running app has painted into its canvas; lets the runtime
 * keep the OS launch splash up until the app's first real frame exists. */
int qeaf_host_has_frame(void);

/* Scales the canvas onto the DRM framebuffer and page-flips it. */
void qeaf_host_present(void);

/* Writes the canvas as a binary PPM (P6 720x1560) for offline verification. */
int qeaf_host_snapshot(const char *path);

/* System keyboard overlay (ABI v8 qeaf_ime_*). qeaf-run enables the UI
 * backend when a display is owned; headless host preview leaves it disabled
 * so qeaf_ime_request() returns -1. Touch coordinates are panel pixels. */
void qeaf_host_ime_set_ui(int enabled);
int  qeaf_host_ime_active(void);
int  qeaf_host_ime_touch(int x, int y);
int  qeaf_host_ime_tick(void);

#endif
