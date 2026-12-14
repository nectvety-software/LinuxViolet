/* QEAF native ABI v6 host implementation for NovaLinux.
 *
 * The app canvas is 720x1560 RGB565 (the QEAF engine profile "violet"); it is
 * scaled 1.5x onto the phone's 1080x2340 XRGB8888 framebuffer at present time.
 * All drawing goes through the v6 function table so a module built against the
 * VQEAF SDK runs unmodified.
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

const qeaf_app_api_v6 *qeaf_host_api(void);

/* Clears the canvas to the module's starting background. */
void qeaf_host_clear(void);

/* Scales the canvas onto the DRM framebuffer and page-flips it. */
void qeaf_host_present(void);

/* Writes the canvas as a binary PPM (P6 720x1560) for offline verification. */
int qeaf_host_snapshot(const char *path);

#endif
