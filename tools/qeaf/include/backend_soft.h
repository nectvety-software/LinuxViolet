/* backend_soft.h - software RGB565 backend for qeaf_render.h.
 *
 * This backend wraps the existing software rasterizer in qeaf_game3d.h without
 * changing its algorithm: mesh drawing goes straight through
 * qeaf_g3_begin()/qeaf_g3_draw_mesh(), and presentation is the same row-wise
 * nearest-neighbour upscale + blit_pixels() the demos already used. Anything
 * that draws into the exposed target (a sector renderer, a HUD, a debug
 * overlay) keeps writing RGB565 exactly as before, which makes this backend
 * the regression reference for the render interface.
 *
 * Header-only C11, freestanding: no libc, no allocation. The caller owns the
 * colour buffer, the depth buffer and the presentation row scratch.
 */
#ifndef VQEAF_BACKEND_SOFT_H
#define VQEAF_BACKEND_SOFT_H

#include "qeaf_api.h"
#include "qeaf_game3d.h"
#include "qeaf_render.h"

/* Fixed pools: a .qen has no heap, so backend handles come from .bss. */
#define QEAF_SOFT_MAX_MESHES 8
#define QEAF_SOFT_MAX_TEXTURES 8

/* The soft vertex stream is qeaf_g3_vertex_t (Q16.16 position + RGB565). */
#define QEAF_SOFT_VERTEX_STRIDE ((uint16_t)sizeof(qeaf_g3_vertex_t))

typedef struct {
    uint32_t id;
    const qeaf_g3_vertex_t *vertices;
    const uint16_t *indices;
    uint32_t vertex_count;
    uint32_t index_count;
} qeaf_soft_mesh_slot;

typedef struct {
    uint32_t id;
    qeaf_texture_desc desc;
} qeaf_soft_texture_slot;

/* Backend context. Fill the configuration fields before calling init():
 *
 *   soft.api          = the ABI v6 call table (used by end_frame)
 *   soft.color        = RGB565 target, width * height
 *   soft.depth        = depth target for depth_format (may be NULL)
 *   soft.depth_format = QEAF_RENDER_DEPTH_NONE / _U16 / _Q16
 *   soft.present_row  = scratch for one upscaled row (scale*width*scale)
 *   soft.scale        = integer upscale factor used by end_frame (1 = 1:1)
 *
 * Mesh drawing needs QEAF_RENDER_DEPTH_Q16 (qeaf_game3d's depth buffer). The
 * U16 target exists for apps with their own 16-bit sector rasterizer, such as
 * examples/fps-shooter-qeapp-native.
 */
typedef struct {
    /* configuration */
    const qeaf_app_api_v6 *api;
    uint16_t *color;
    void *depth;
    uint8_t depth_format;
    uint16_t *present_row;
    int32_t scale;

    /* runtime state */
    int32_t width;
    int32_t height;
    qeaf_render_target target;
    qeaf_render_camera camera;
    qeaf_g3_renderer_t renderer;
    int32_t frame_active;
    uint32_t next_mesh;
    uint32_t next_texture;
    qeaf_soft_mesh_slot meshes[QEAF_SOFT_MAX_MESHES];
    qeaf_soft_texture_slot textures[QEAF_SOFT_MAX_TEXTURES];
} qeaf_soft_backend;

static inline int qeaf_soft_init(void *ctx, int32_t width, int32_t height)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || width <= 0 || height <= 0) return QEAF_RENDER_BAD_ARG;
    if(soft->color == NULL) return QEAF_RENDER_BAD_ARG;
    if(soft->depth_format != QEAF_RENDER_DEPTH_NONE &&
       soft->depth_format != QEAF_RENDER_DEPTH_U16 &&
       soft->depth_format != QEAF_RENDER_DEPTH_Q16) return QEAF_RENDER_BAD_ARG;
    if(soft->depth_format != QEAF_RENDER_DEPTH_NONE && soft->depth == NULL)
        return QEAF_RENDER_BAD_ARG;
    if(soft->scale < 1 || soft->present_row == NULL) return QEAF_RENDER_BAD_ARG;

    soft->width = width;
    soft->height = height;
    soft->target.width = width;
    soft->target.height = height;
    soft->target.color = soft->color;
    soft->target.depth = soft->depth;
    soft->target.depth_format = soft->depth_format;
    soft->frame_active = 0;
    soft->next_mesh = 1;
    soft->next_texture = 1;
    for(int32_t i = 0; i < QEAF_SOFT_MAX_MESHES; i++) {
        soft->meshes[i].id = 0;
        soft->meshes[i].vertices = NULL;
        soft->meshes[i].indices = NULL;
        soft->meshes[i].vertex_count = 0;
        soft->meshes[i].index_count = 0;
    }
    for(int32_t i = 0; i < QEAF_SOFT_MAX_TEXTURES; i++) {
        soft->textures[i].id = 0;
        soft->textures[i].desc.rgb565 = NULL;
        soft->textures[i].desc.width = 0;
        soft->textures[i].desc.height = 0;
        soft->textures[i].desc.mipmaps = 0;
    }
    return QEAF_RENDER_OK;
}

static inline void qeaf_soft_shutdown(void *ctx)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL) return;
    soft->frame_active = 0;
    soft->width = 0;
    soft->height = 0;
    soft->target.width = 0;
    soft->target.height = 0;
    soft->target.color = NULL;
    soft->target.depth = NULL;
    soft->target.depth_format = QEAF_RENDER_DEPTH_NONE;
}

static inline int qeaf_soft_create_mesh(void *ctx, const qeaf_mesh_desc *desc,
                                        qeaf_mesh *out)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || desc == NULL || out == NULL) return QEAF_RENDER_BAD_ARG;
    if(desc->vertices == NULL || desc->indices == NULL) return QEAF_RENDER_BAD_ARG;
    if(desc->vertex_count == 0 || desc->index_count < 3 ||
       desc->index_count % 3 != 0) return QEAF_RENDER_BAD_ARG;
    if(desc->stride != 0 && desc->stride != QEAF_SOFT_VERTEX_STRIDE)
        return QEAF_RENDER_BAD_ARG;
    for(int32_t i = 0; i < QEAF_SOFT_MAX_MESHES; i++) {
        qeaf_soft_mesh_slot *slot = &soft->meshes[i];
        if(slot->id != 0) continue;
        slot->id = soft->next_mesh++;
        if(soft->next_mesh == 0) soft->next_mesh = 1;
        slot->vertices = (const qeaf_g3_vertex_t *)desc->vertices;
        slot->indices = desc->indices;
        slot->vertex_count = desc->vertex_count;
        slot->index_count = desc->index_count;
        out->id = slot->id;
        return QEAF_RENDER_OK;
    }
    return QEAF_RENDER_NO_MEMORY;
}

static inline void qeaf_soft_destroy_mesh(void *ctx, qeaf_mesh mesh)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || mesh.id == 0) return;
    for(int32_t i = 0; i < QEAF_SOFT_MAX_MESHES; i++) {
        if(soft->meshes[i].id != mesh.id) continue;
        soft->meshes[i].id = 0;
        soft->meshes[i].vertices = NULL;
        soft->meshes[i].indices = NULL;
        soft->meshes[i].vertex_count = 0;
        soft->meshes[i].index_count = 0;
        return;
    }
}

static inline int qeaf_soft_create_texture(void *ctx,
                                           const qeaf_texture_desc *desc,
                                           qeaf_texture *out)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || desc == NULL || out == NULL) return QEAF_RENDER_BAD_ARG;
    if(desc->rgb565 == NULL || desc->width == 0 || desc->height == 0)
        return QEAF_RENDER_BAD_ARG;
    for(int32_t i = 0; i < QEAF_SOFT_MAX_TEXTURES; i++) {
        qeaf_soft_texture_slot *slot = &soft->textures[i];
        if(slot->id != 0) continue;
        slot->id = soft->next_texture++;
        if(soft->next_texture == 0) soft->next_texture = 1;
        slot->desc = *desc;
        out->id = slot->id;
        return QEAF_RENDER_OK;
    }
    return QEAF_RENDER_NO_MEMORY;
}

static inline void qeaf_soft_destroy_texture(void *ctx, qeaf_texture texture)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || texture.id == 0) return;
    for(int32_t i = 0; i < QEAF_SOFT_MAX_TEXTURES; i++) {
        if(soft->textures[i].id != texture.id) continue;
        soft->textures[i].id = 0;
        soft->textures[i].desc.rgb565 = NULL;
        soft->textures[i].desc.width = 0;
        soft->textures[i].desc.height = 0;
        soft->textures[i].desc.mipmaps = 0;
        return;
    }
}

static inline int qeaf_soft_begin_frame(void *ctx,
                                        const qeaf_render_camera *camera)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || camera == NULL) return QEAF_RENDER_BAD_ARG;
    if(soft->width <= 0 || soft->height <= 0) return QEAF_RENDER_BAD_ARG;
    if(soft->depth_format == QEAF_RENDER_DEPTH_Q16) {
        qeaf_g3_camera_t cam;
        cam.eye = qeaf_g3_vec(camera->eye.x, camera->eye.y, camera->eye.z);
        cam.yaw = camera->yaw;
        cam.pitch = camera->pitch;
        cam.fov = camera->fov > 0 ? camera->fov : 192;
        cam.near_z = camera->near_z > 0 ? camera->near_z : QEAF_G_FX(1);
        cam.far_z = camera->far_z > cam.near_z ? camera->far_z
                                               : cam.near_z + QEAF_G_FX(1);
        if(qeaf_g3_begin(&soft->renderer, soft->target.color,
                         (qeaf_g_fix *)soft->target.depth, soft->width,
                         soft->height, &cam) != 0)
            return QEAF_RENDER_BAD_ARG;
    }
    soft->camera = *camera;
    soft->frame_active = 1;
    return QEAF_RENDER_OK;
}

static inline qeaf_render_target *qeaf_soft_target(void *ctx)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || !soft->frame_active) return NULL;
    return &soft->target;
}

static inline int qeaf_soft_draw_mesh(void *ctx, qeaf_mesh mesh,
                                      const qeaf_material *material,
                                      const qeaf_mat4 *model)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    (void)material;   /* texturing/lighting stages arrive in Phase 2 */
    if(soft == NULL || !soft->frame_active) return QEAF_RENDER_BAD_ARG;
    if(soft->depth_format != QEAF_RENDER_DEPTH_Q16)
        return QEAF_RENDER_UNSUPPORTED;
    qeaf_soft_mesh_slot *slot = NULL;
    for(int32_t i = 0; i < QEAF_SOFT_MAX_MESHES; i++) {
        if(soft->meshes[i].id == mesh.id && mesh.id != 0) {
            slot = &soft->meshes[i];
            break;
        }
    }
    if(slot == NULL) return QEAF_RENDER_BAD_ARG;

    qeaf_g3_mat4 transform = qeaf_g3_mat_identity();
    if(model != NULL)
        for(int32_t i = 0; i < 16; i++) transform.m[i] = model->m[i];

    for(uint32_t i = 0; i + 2 < slot->index_count; i += 3) {
        qeaf_g3_tri_t tri;
        tri.a = slot->indices[i];
        tri.b = slot->indices[i + 1];
        tri.c = slot->indices[i + 2];
        qeaf_g3_mesh_t draw;
        draw.vertices = slot->vertices;
        draw.triangles = &tri;
        draw.vertex_count = (int32_t)slot->vertex_count;
        draw.triangle_count = 1;
        qeaf_g3_draw_mesh(&soft->renderer, &draw, transform);
    }
    return QEAF_RENDER_OK;
}

static inline int qeaf_soft_end_frame(void *ctx, int32_t present_x,
                                      int32_t present_y)
{
    qeaf_soft_backend *soft = (qeaf_soft_backend *)ctx;
    if(soft == NULL || !soft->frame_active) return QEAF_RENDER_BAD_ARG;
    soft->frame_active = 0;
    if(soft->api == NULL || soft->api->blit_pixels == NULL)
        return QEAF_RENDER_UNSUPPORTED;
    if(soft->target.color == NULL || soft->present_row == NULL)
        return QEAF_RENDER_UNSUPPORTED;

    int32_t scale = soft->scale;
    int32_t out_w = soft->width * scale;
    for(int32_t y = 0; y < soft->height; y++) {
        const uint16_t *src = &soft->target.color[y * soft->width];
        uint16_t *row = soft->present_row;
        if(scale == 2) {
            /* The common case, kept identical to the pre-backend demo loop:
             * duplicate each pixel horizontally, then copy the row once for
             * the vertical 2x. */
            for(int32_t x = 0; x < soft->width; x++) {
                uint16_t pixel = src[x];
                row[x * 2] = pixel;
                row[x * 2 + 1] = pixel;
            }
            for(int32_t i = 0; i < out_w; i++) row[out_w + i] = row[i];
        } else {
            for(int32_t x = 0; x < soft->width; x++) {
                uint16_t pixel = src[x];
                for(int32_t k = 0; k < scale; k++)
                    row[x * scale + k] = pixel;
            }
            for(int32_t r = 1; r < scale; r++)
                for(int32_t i = 0; i < out_w; i++)
                    row[r * out_w + i] = row[i];
        }
        if(soft->api->blit_pixels(present_x, present_y + y * scale, out_w,
                                  scale, out_w, row) != 0)
            return QEAF_RENDER_UNSUPPORTED;
    }
    return QEAF_RENDER_OK;
}

/* Fills a backend vtable with the software implementation. */
static inline void qeaf_soft_backend_make(qeaf_render_backend *out)
{
    if(out == NULL) return;
    out->name = "soft";
    out->init = qeaf_soft_init;
    out->shutdown = qeaf_soft_shutdown;
    out->create_mesh = qeaf_soft_create_mesh;
    out->destroy_mesh = qeaf_soft_destroy_mesh;
    out->create_texture = qeaf_soft_create_texture;
    out->destroy_texture = qeaf_soft_destroy_texture;
    out->begin_frame = qeaf_soft_begin_frame;
    out->target = qeaf_soft_target;
    out->draw_mesh = qeaf_soft_draw_mesh;
    out->end_frame = qeaf_soft_end_frame;
}

#endif /* VQEAF_BACKEND_SOFT_H */
