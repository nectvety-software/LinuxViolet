/* qeaf_render.h - backend-agnostic rendering interface for VQEAFEngine.
 *
 * The QEAF ABI only guarantees a software RGB565 path (`blit_pixels`); a GPU
 * backend is an OS/runtime service, not something an app module can open by
 * itself. This header is the seam: the software rasterizer (qeaf_game3d.h /
 * VQGraphies) is one backend, a future `qeaf_gpu_api` adapter is another, and
 * gameplay code only ever sees this interface.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_RENDER_H
#define VQEAF_QEAF_RENDER_H

#include <stddef.h>
#include <stdint.h>

/* Backend status: 0 success, negative error. */
#define QEAF_RENDER_OK 0
#define QEAF_RENDER_UNSUPPORTED (-1)
#define QEAF_RENDER_BAD_ARG (-2)
#define QEAF_RENDER_NO_MEMORY (-3)

typedef struct {
    int32_t x, y, z;   /* Q16.16 position */
} qeaf_render_vec3;

typedef struct {
    qeaf_render_vec3 eye;
    int32_t yaw;       /* QEAF_G3_TURN units (1024 per turn) */
    int32_t pitch;
    int32_t fov;       /* vertical field, same units as qeaf_game3d */
    int32_t near_z, far_z;
} qeaf_render_camera;

typedef struct {
    const void *vertices;     /* backend-specific vertex stream */
    uint32_t vertex_count;
    const uint16_t *indices;
    uint32_t index_count;
    uint16_t stride;
} qeaf_mesh_desc;

typedef struct {
    const uint16_t *rgb565;
    uint16_t width, height;
    uint8_t mipmaps;
} qeaf_texture_desc;

typedef struct {
    uint32_t id;              /* backend handle */
} qeaf_mesh;

typedef struct {
    uint32_t id;
} qeaf_texture;

typedef struct {
    uint16_t color;
    qeaf_texture texture;
    uint8_t lit;
    uint8_t alpha;
} qeaf_material;

typedef struct {
    int32_t m[16];            /* row-major Q16.16 model matrix */
} qeaf_mat4;

/* Depth encodings a backend target can expose. A backend accepts the formats
 * it can rasterise; callers pick one when they hand buffers to init(). */
#define QEAF_RENDER_DEPTH_NONE 0u
#define QEAF_RENDER_DEPTH_U16  1u  /* uint16_t 1/z, 0 empty, larger = nearer */
#define QEAF_RENDER_DEPTH_Q16  2u  /* int32_t Q16.16 1/z, larger = nearer */

/* One drawable RGB565 surface, valid between begin_frame and end_frame.
 *
 * `depth` is uint16_t* for QEAF_RENDER_DEPTH_U16 and int32_t* (Q16.16) for
 * QEAF_RENDER_DEPTH_Q16; it is NULL for QEAF_RENDER_DEPTH_NONE. The buffers
 * belong to the caller: a .qen has no heap, so the backend never allocates
 * them.
 */
typedef struct {
    int32_t width;
    int32_t height;
    uint16_t *color;          /* width * height RGB565 pixels */
    void *depth;
    uint8_t depth_format;
} qeaf_render_target;

/* Typed depth views. Return NULL when the target does not use that format. */
static inline uint16_t *qeaf_render_depth_u16(const qeaf_render_target *t)
{
    if(t == NULL || t->depth_format != QEAF_RENDER_DEPTH_U16) return NULL;
    return (uint16_t *)t->depth;
}

static inline int32_t *qeaf_render_depth_q16(const qeaf_render_target *t)
{
    if(t == NULL || t->depth_format != QEAF_RENDER_DEPTH_Q16) return NULL;
    return (int32_t *)t->depth;
}

/* One backend instance. Function pointers may be NULL when a backend does not
 * implement that stage; callers must check `supports`. */
typedef struct qeaf_render_backend {
    const char *name;         /* "soft", "gpu", ... */

    int (*init)(void *ctx, int32_t width, int32_t height);
    void (*shutdown)(void *ctx);

    int (*create_mesh)(void *ctx, const qeaf_mesh_desc *desc, qeaf_mesh *out);
    void (*destroy_mesh)(void *ctx, qeaf_mesh mesh);
    int (*create_texture)(void *ctx, const qeaf_texture_desc *desc,
                         qeaf_texture *out);
    void (*destroy_texture)(void *ctx, qeaf_texture texture);

    int (*begin_frame)(void *ctx, const qeaf_render_camera *camera);
    /* The surface the caller draws into, or NULL for an off-screen backend. */
    qeaf_render_target *(*target)(void *ctx);
    int (*draw_mesh)(void *ctx, qeaf_mesh mesh, const qeaf_material *material,
                     const qeaf_mat4 *model);
    int (*end_frame)(void *ctx, int32_t present_x, int32_t present_y);
} qeaf_render_backend;

/* True when the vtable has every stage a caller needs. This says nothing
 * about the image: a complete backend still reports QEAF_RENDER_UNSUPPORTED
 * from init() when the OS/runtime cannot provide it (see backend_gpu.h). */
static inline int qeaf_render_supports(const qeaf_render_backend *b)
{
    return b != NULL && b->init != NULL && b->begin_frame != NULL &&
           b->draw_mesh != NULL && b->end_frame != NULL;
}

/* A backend that cannot run on this image (e.g. GPU without qeaf_gpu_api)
 * reports this instead of crashing. */
static inline const char *qeaf_render_error_name(int status)
{
    switch(status) {
    case QEAF_RENDER_OK: return "ok";
    case QEAF_RENDER_UNSUPPORTED: return "unsupported";
    case QEAF_RENDER_BAD_ARG: return "bad-arg";
    case QEAF_RENDER_NO_MEMORY: return "no-memory";
    default: return "error";
    }
}

#endif /* VQEAF_QEAF_RENDER_H */
