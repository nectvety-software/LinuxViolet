/* vqg_gles.h - optional GLES2 rendering backend for VQE.
 *
 * CPU remains the default and the fallback. Set VQG_BACKEND=gles to request
 * the GLES path; if EGL/GLES is unavailable or initialisation fails the
 * caller keeps using the CPU path.
 *
 * The backend renders 2D primitives into an offscreen ARGB framebuffer and
 * presents the result into the caller's framebuffer with one read-back. That
 * is deliberately the same surface the CPU renderer writes, so switching
 * backends cannot change the display contract; primitive batching on the GPU
 * is the next step.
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

/* Creates the EGL context/FBO for a w x h ARGB surface.
 * Returns 0 when the CPU backend is requested (nothing to do) or the GLES
 * context is ready, -1 when GLES fails (caller must fall back to CPU). */
int vqg_gles_init(int w, int h);
int vqg_gles_ready(void);
const char *vqg_gles_renderer(void);

/* Starts a frame: binds the FBO and clears it. */
void vqg_gles_begin(void);
void vqg_gles_fill_rect(int x, int y, int w, int h, uint32_t argb);
/* Draws an 8-bit alpha mask (glyph/icon) tinted with argb. */
void vqg_gles_draw_a8(int x, int y, int w, int h, const uint8_t *alpha,
                     uint32_t argb);

/* Reads the rendered frame back into dst (0xAARRGGBB, stride in pixels).
 * Returns 0 on success, -1 when the backend is not active. */
int vqg_gles_present(uint32_t *dst, int stride);

void vqg_gles_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif
