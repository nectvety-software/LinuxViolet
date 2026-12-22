/* vqg_gles.h - optional GLES2 rendering backend for VQE / Nova UI.
 *
 * CPU remains the default and the fallback. Set VQG_BACKEND=gles to request
 * the GLES path; if EGL/GLES is unavailable or initialization fails callers
 * keep using the CPU path.
 *
 * The backend renders VQE primitives into an offscreen EGL/GLES2 framebuffer
 * (via Mesa Zink on Turnip/KGSL on violet) and presents the frame back into
 * the caller's 0x00RRGGBB canvas with one read-back. That keeps the same
 * display contract as the CPU renderer.
 */
#ifndef VQG_GLES_H
#define VQG_GLES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VQG_BACKEND_CPU = 0,
    VQG_BACKEND_GLES = 1,
} vqg_backend_t;

/* Reads VQG_BACKEND ("cpu" default, "gles"). */
vqg_backend_t vqg_backend_requested(void);
const char *vqg_backend_name(vqg_backend_t backend);

/* Creates the EGL context/FBO for a w x h surface.
 * Returns 0 when the CPU backend is requested (nothing to do) or the GLES
 * context is ready, -1 when GLES fails (caller must fall back to CPU). */
int vqg_gles_init(int w, int h);
int vqg_gles_ready(void);
const char *vqg_gles_renderer(void);

/* Per-canvas clip/opacity state (pixel coordinates, x2/y2 inclusive). */
void vqg_gles_set_state(int x1, int y1, int x2, int y2,
                        int clip_radius, int opa);

/* Starts a frame: binds the FBO and clears it. */
void vqg_gles_begin(void);

/* Primitives. x/y/w/h are screen pixel coordinates; radius in pixels;
 * colour is 0xAARRGGBB. opa is the primitive opacity 0..255. */
void vqg_gles_fill_rect(int x, int y, int w, int h, uint32_t argb);
void vqg_gles_fill_rounded(int x, int y, int w, int h, int radius,
                           uint32_t argb, int opa);
void vqg_gles_fill_grad(int x, int y, int w, int h, int radius,
                        uint32_t top, uint32_t bottom, int opa);
void vqg_gles_draw_border(int x, int y, int w, int h, int radius, int width,
                          uint32_t argb, int opa);
void vqg_gles_fill_circle(int cx, int cy, int r, uint32_t argb, int opa);
void vqg_gles_draw_line(int x1, int y1, int x2, int y2, int width,
                        uint32_t argb, int opa);
void vqg_gles_draw_arc(int cx, int cy, int r, int start_deg, int end_deg,
                       int width, uint32_t argb, int opa);

/* Draws an 8-bit alpha mask (glyph/icon) tinted with argb. */
void vqg_gles_draw_a8(int x, int y, int w, int h, const uint8_t *alpha,
                     uint32_t argb);
void vqg_gles_draw_a8_shear(int x, int y, int w, int h,
                            const uint8_t *alpha, uint32_t argb, int shear);

/* Draws a VQE image node (mode 1 = 16-bit mask, 2 = ARGB, 3 = opaque ARGB). */
void vqg_gles_draw_image(int x, int y, int w, int h, const void *pixels,
                         int sw, int sh, int mode, uint32_t tint);

/* GPU composition/present of a ready 0x00RRGGBB canvas (nova-ui): uploads
 * the frame as a texture, runs it through Zink/Turnip and reads the result
 * back into the same buffer. Returns 0 on success, -1 to keep CPU pixels. */
int vqg_gles_blit_frame(uint32_t *fb, int w, int h, int stride);

/* Reads the rendered frame back into dst (0x00RRGGBB, stride in pixels).
 * Returns 0 on success, -1 when the backend is not active. */
int vqg_gles_present(uint32_t *dst, int stride);

void vqg_gles_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif
