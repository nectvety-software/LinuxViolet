/* backend_gpu.h - GPU adapter stub for qeaf_render.h.
 *
 * A QEN module cannot open a GPU itself: it runs sandboxed with no libc, no
 * syscall and no dlopen. The GPU surface/buffer/draw API therefore has to be
 * an OS/runtime service, like blit_pixels. docs/RENDER_BACKEND.md proposes
 * `qeaf_gpu.h` for a later ABI revision; ABI v9 does not provide it.
 *
 * This adapter is deliberately thin: when the OS has no qeaf_gpu_api every
 * entry point returns QEAF_RENDER_UNSUPPORTED (or QEAF_RENDER_BAD_ARG for a
 * malformed call) and target() is NULL. Nothing crashes, nothing allocates,
 * and shutdown() is safe to call at any point. When the runtime API lands,
 * qeaf_gpu.h is included here and the entry points forward to it.
 *
 * Header-only C11, freestanding.
 */
#ifndef VQEAF_BACKEND_GPU_H
#define VQEAF_BACKEND_GPU_H

#include <stdint.h>

#include "qeaf_render.h"

#if defined(__has_include)
#  if __has_include("qeaf_gpu.h")
#    include "qeaf_gpu.h"
#    define QEAF_GPU_HEADER_PRESENT 1
#  endif
#endif
#ifndef QEAF_GPU_HEADER_PRESENT
#define QEAF_GPU_HEADER_PRESENT 0
#endif

typedef struct {
#if QEAF_GPU_HEADER_PRESENT
    const qeaf_gpu_api *api;
#else
    const void *api;          /* always NULL until the runtime ships one */
#endif
    int32_t width;
    int32_t height;
} qeaf_gpu_backend;

/* True when the OS/runtime table was supplied. It still does not promise a
 * working driver: init() reports QEAF_RENDER_UNSUPPORTED until the adapter
 * forwards real calls. */
static inline int qeaf_gpu_backend_available(const qeaf_gpu_backend *gpu)
{
    return gpu != NULL && gpu->api != NULL;
}

/* Capability negotiation. OpenGL ES 3.x is the first GPU target; Vulkan is
 * reported only once the runtime is verified compatible. Without qeaf_gpu.h
 * there is no GPU service and the mask is 0, so callers fall back to the CPU
 * backend. */
#ifndef QEAF_GPU_VULKAN_VERIFIED
#define QEAF_GPU_VULKAN_VERIFIED 0
#endif

static inline uint32_t qeaf_gpu_capabilities(void *ctx)
{
    (void)ctx;
#if QEAF_GPU_HEADER_PRESENT
    return QEAF_RENDER_CAP_GPU | QEAF_RENDER_CAP_GLES3 |
           (QEAF_GPU_VULKAN_VERIFIED ? QEAF_RENDER_CAP_VULKAN : 0u) |
           QEAF_RENDER_CAP_TEXTURE | QEAF_RENDER_CAP_DEPTH |
           QEAF_RENDER_CAP_BATCH;
#else
    return 0u;
#endif
}

static inline int qeaf_gpu_init(void *ctx, int32_t width, int32_t height)
{
    qeaf_gpu_backend *gpu = (qeaf_gpu_backend *)ctx;
    if(gpu == NULL || width <= 0 || height <= 0) return QEAF_RENDER_BAD_ARG;
    gpu->width = width;
    gpu->height = height;
    /* No driver in this image: even with a table, the forwarding calls are
     * not implemented yet. This is the clean-failure contract. */
    return QEAF_RENDER_UNSUPPORTED;
}

static inline void qeaf_gpu_shutdown(void *ctx)
{
    qeaf_gpu_backend *gpu = (qeaf_gpu_backend *)ctx;
    if(gpu == NULL) return;
    gpu->width = 0;
    gpu->height = 0;
}

static inline int qeaf_gpu_create_mesh(void *ctx, const qeaf_mesh_desc *desc,
                                       qeaf_mesh *out)
{
    (void)ctx;
    if(out != NULL) out->id = 0;
    if(desc == NULL || out == NULL) return QEAF_RENDER_BAD_ARG;
    return QEAF_RENDER_UNSUPPORTED;
}

static inline void qeaf_gpu_destroy_mesh(void *ctx, qeaf_mesh mesh)
{
    (void)ctx;
    (void)mesh;
}

static inline int qeaf_gpu_create_texture(void *ctx,
                                          const qeaf_texture_desc *desc,
                                          qeaf_texture *out)
{
    (void)ctx;
    if(out != NULL) out->id = 0;
    if(desc == NULL || out == NULL) return QEAF_RENDER_BAD_ARG;
    return QEAF_RENDER_UNSUPPORTED;
}

static inline void qeaf_gpu_destroy_texture(void *ctx, qeaf_texture texture)
{
    (void)ctx;
    (void)texture;
}

static inline int qeaf_gpu_begin_frame(void *ctx,
                                       const qeaf_render_camera *camera)
{
    (void)ctx;
    if(camera == NULL) return QEAF_RENDER_BAD_ARG;
    return QEAF_RENDER_UNSUPPORTED;
}

static inline qeaf_render_target *qeaf_gpu_target(void *ctx)
{
    (void)ctx;
    return NULL;   /* the GPU backend presents without a CPU-visible target */
}

static inline int qeaf_gpu_draw_mesh(void *ctx, qeaf_mesh mesh,
                                     const qeaf_material *material,
                                     const qeaf_mat4 *model)
{
    (void)ctx;
    (void)mesh;
    (void)material;
    (void)model;
    return QEAF_RENDER_UNSUPPORTED;
}

static inline int qeaf_gpu_end_frame(void *ctx, int32_t present_x,
                                     int32_t present_y)
{
    (void)ctx;
    (void)present_x;
    (void)present_y;
    return QEAF_RENDER_UNSUPPORTED;
}

/* Fills a backend vtable with the GPU stub. */
static inline void qeaf_gpu_backend_make(qeaf_render_backend *out)
{
    if(out == NULL) return;
    out->name = "gpu";
    out->init = qeaf_gpu_init;
    out->shutdown = qeaf_gpu_shutdown;
    out->create_mesh = qeaf_gpu_create_mesh;
    out->destroy_mesh = qeaf_gpu_destroy_mesh;
    out->create_texture = qeaf_gpu_create_texture;
    out->destroy_texture = qeaf_gpu_destroy_texture;
    out->begin_frame = qeaf_gpu_begin_frame;
    out->target = qeaf_gpu_target;
    out->capabilities = qeaf_gpu_capabilities;
    out->draw_mesh = qeaf_gpu_draw_mesh;
    out->end_frame = qeaf_gpu_end_frame;
}

#endif /* VQEAF_BACKEND_GPU_H */
