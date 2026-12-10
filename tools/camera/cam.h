/* UVC camera core for nova-camera: V4L2 capture, JPEG stills, AVI writer. */
#ifndef NOVA_CAM_H
#define NOVA_CAM_H

#include <stdint.h>

/* Enumerate capture devices under /dev. Returns count (<= max). */
int cam_scan(char paths[][32], char names[][32], int max);

int cam_open(const char *path);      /* 0 = ok, streams configured */
void cam_close(void);
int cam_is_open(void);

int cam_width(void);
int cam_height(void);
int cam_is_mjpeg(void);
int cam_fps(void);

/* Stream control (buffers allocated by cam_open/cam_start). */
int cam_start(void);
void cam_stop(void);

/* Fetch the next frame within timeout_ms into an internal copy.
 * Returns 1 = frame ready (data/len valid until next call),
 * 0 = timeout, -1 = device error. */
int cam_frame(int timeout_ms, const void **data, int *len);

/* Decode a frame to packed RGB (top-down). Returns 1 on success and sets
 * *rgb (internal buffer), *w, *h. */
int cam_decode(const void *data, int len, const unsigned char **rgb,
	       int *w, int *h);

/* Save a full-resolution still. Stops/restores the preview stream itself.
 * Returns 1 on success. */
int cam_save_still(const char *path);
/* Fallback: save the last preview frame (JPEG stream copied, or RGB encoded). */
int cam_save_preview(const char *path);

/* Recording: MJPEG frames are stored raw, YUYV frames as YUY2. */
int cam_record_start(const char *path);
int cam_record_frame(const void *data, int len);
void cam_record_stop(void);
int cam_is_recording(void);
int cam_record_seconds(void);

#endif
