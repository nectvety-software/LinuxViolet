/* 3D / 2.5D game engine layer for the QEAPP native API v6.
 *
 * Header-only, exactly like qeaf_game.h and qeaf_material.h: a .qen module is
 * freestanding position-independent code with no libc, no allocator and no
 * implicit frame callback. Everything below is `static inline` integer maths
 * plus calls into the qeaf_app_api_v6 table. ABI v7 adds now_ms/on_tick, but
 * the renderer remains dt-driven and caller-owned.
 *
 * ---------------------------------------------------------------------------
 * WHAT THIS IS
 * ---------------------------------------------------------------------------
 * A small software renderer, in the spirit of the fixed-function parts of
 * Unity/Godot, not a clone of them:
 *
 *   - Q16.16 vectors (vec3) and a row-major 4x4 matrix: translate / scale /
 *     rotate X,Y,Z, multiply, transform a point or a direction;
 *   - a sine table (1024 units per turn, no libm, no floats) and an integer
 *     square root for normalising vectors;
 *   - perspective camera with a view matrix and near-plane clipping;
 *   - triangle rasteriser with a 1/z depth buffer, flat shading from a
 *     directional light, ambient floor and distance fog;
 *   - 2.5D billboards: depth-sorted RGB565 sprites placed in the 3D world;
 *   - isometric helpers for classic 2.5D (x+y depth, diamond projection);
 *   - SFX: a bounded particle system, screen flash and camera shake.
 *
 * SFX here means *visual* special effects. No ABI revision in this round has
 * an audio entry (v7 adds timer/storage only), so sound must wait for a later
 * ABI. This is stated again in docs/GAME_3D.md.
 *
 * ---------------------------------------------------------------------------
 * WHAT IT IS NOT
 * ---------------------------------------------------------------------------
 * The framebuffer is immediate-mode and the app owns the clock. The renderer
 * therefore receives a caller-owned RGB565 colour buffer and a caller-owned
 * depth buffer, draws one frame, and the app blits the result with
 * qeaf_g3_present(). Nothing survives between frames except what the app keeps
 * in its own .bss. There is no scene graph, no asset loader and no editor
 * runtime: those live in the project, not in a header.
 *
 * All lengths are Q16.16 world units. Pick one unit per pixel of your canvas
 * (the demo uses 1 unit = 1 canvas pixel at half resolution) and everything
 * else follows.
 * ---------------------------------------------------------------------------
 */
#ifndef VQEAF_QEAF_GAME3D_H
#define VQEAF_QEAF_GAME3D_H

#include "qeaf_game.h"

/* ===========================================================================
 * Angles and trigonometry
 *
 * A full turn is 1024 units, so 90 degrees is 256, 45 is 128 and 1 degree is
 * (almost) 3. A binary turn keeps every rotation addition exact and avoids
 * degree wrap bugs. QEAF_G3_DEG converts at compile time for readable data.
 * =========================================================================*/
#define QEAF_G3_TURN 1024
#define QEAF_G3_DEG(d) ((int32_t)(((int32_t)(d) * QEAF_G3_TURN) / 360))

/* Q16.16 sine samples for one quadrant, 0..90 degrees, 65 points. Linear
 * interpolation between neighbours keeps the worst error under 0.06 degrees,
 * which is far below one pixel at any camera distance this canvas can show. */
static const int32_t qeaf_g3_sin_quadrant[65] = {
    0, 1608, 3216, 4821, 6424, 8022, 9616, 11204,
    12785, 14359, 15924, 17479, 19024, 20557, 22078, 23586,
    25080, 26558, 28020, 29466, 30893, 32303, 33692, 35062,
    36410, 37736, 39040, 40320, 41576, 42806, 44011, 45190,
    46341, 47464, 48559, 49624, 50660, 51665, 52639, 53581,
    54491, 55368, 56212, 57022, 57798, 58538, 59244, 59914,
    60547, 61145, 61705, 62228, 62714, 63162, 63572, 63944,
    64277, 64571, 64827, 65043, 65220, 65358, 65457, 65516,
    65536
};

/* Interpolates the table at `scaled` in [0, 16320] (16320 = 64 * 255). */
static inline qeaf_g_fix qeaf_g3_sin_span(int32_t scaled)
{
    if(scaled <= 0) return 0;
    if(scaled >= 16320) return QEAF_G_FX_ONE;
    int32_t index = scaled >> 8;
    int32_t frac = scaled & 255;
    int32_t low = qeaf_g3_sin_quadrant[index];
    int32_t high = qeaf_g3_sin_quadrant[index + 1];
    return (qeaf_g_fix)(low + (int32_t)(((int64_t)(high - low) * frac) >> 8));
}

/* sin(turn) and cos(turn), Q16.16, with `turn` in 1/1024 of a circle. */
static inline qeaf_g_fix qeaf_g3_sin(int32_t turn)
{
    /* `turn` is a signed angle in 1024ths of a revolution. Odd symmetry is a
     * hard requirement: a yaw that goes negative must produce the negated
     * sine, or a camera turning left does not mirror one turning right.
     *
     * Two things had to be right for that:
     *
     *   1. Wrap into [0, TURN) first. Taking quadrant/index straight from a
     *      negative `turn` mixes a negative quadrant with a second-quadrant
     *      span, and -30 degrees came out as +29.5 degrees.
     *   2. Mirror around 16384, not 16320. A quadrant is 256 index steps of
     *      64, so the far end of the table is 64 * 256 = 16384. Using 16320
     *      (which is 63.75 * 256) skewed the second and fourth quadrants:
     *      sin(135 degrees) was 46053 instead of 46341, a 0.6% error that no
     *      screenshot would show but that broke sin(-a) == -sin(a).
     *
     * With both fixed, sin(-a) is exactly -sin(a) and the quadrant edges are
     * exact. */
    turn &= (QEAF_G3_TURN - 1);
    int32_t quadrant = (turn >> 8) & 3;
    int32_t index = turn & 255;
    int32_t scaled = index * 64;
    switch(quadrant) {
    case 0:  return qeaf_g3_sin_span(scaled);
    case 1:  return qeaf_g3_sin_span(16384 - scaled);
    case 2:  return -qeaf_g3_sin_span(scaled);
    default: return -qeaf_g3_sin_span(16384 - scaled);
    }
}

static inline qeaf_g_fix qeaf_g3_cos(int32_t turn)
{
    return qeaf_g3_sin(turn + QEAF_G3_TURN / 4);
}

/* Integer square root of a 64-bit value, floor. Bit-by-bit so it is exact,
 * branch-predictable and identical on x86_64 and aarch64 (no libm). */
static inline uint64_t qeaf_g3_isqrt64(uint64_t value)
{
    uint64_t root = 0;
    uint64_t bit = (uint64_t)1 << 62;
    while(bit > value) bit >>= 2;
    while(bit != 0) {
        if(value >= root + bit) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

/* Square root of a non-negative Q16.16 value, still Q16.16. */
static inline qeaf_g_fix qeaf_g3_fx_sqrt(qeaf_g_fix value)
{
    if(value <= 0) return 0;
    return (qeaf_g_fix)qeaf_g3_isqrt64((uint64_t)value << QEAF_G_FX_SHIFT);
}

/* ===========================================================================
 * Vectors
 * =========================================================================*/
typedef struct { qeaf_g_fix x, y, z; } qeaf_g3_vec3;

#define QEAF_G3_VEC3_ZERO ((qeaf_g3_vec3){ 0, 0, 0 })

static inline qeaf_g3_vec3 qeaf_g3_vec(qeaf_g_fix x, qeaf_g_fix y, qeaf_g_fix z)
{
    qeaf_g3_vec3 v;
    v.x = x; v.y = y; v.z = z;
    return v;
}

static inline qeaf_g3_vec3 qeaf_g3_vec_add(qeaf_g3_vec3 a, qeaf_g3_vec3 b)
{
    return qeaf_g3_vec(a.x + b.x, a.y + b.y, a.z + b.z);
}

static inline qeaf_g3_vec3 qeaf_g3_vec_sub(qeaf_g3_vec3 a, qeaf_g3_vec3 b)
{
    return qeaf_g3_vec(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline qeaf_g3_vec3 qeaf_g3_vec_scale(qeaf_g3_vec3 v, qeaf_g_fix s)
{
    return qeaf_g3_vec(qeaf_g_fx_mul(v.x, s), qeaf_g_fx_mul(v.y, s),
                      qeaf_g_fx_mul(v.z, s));
}

static inline qeaf_g_fix qeaf_g3_vec_dot(qeaf_g3_vec3 a, qeaf_g3_vec3 b)
{
    return qeaf_g_fx_mul(a.x, b.x) + qeaf_g_fx_mul(a.y, b.y) +
           qeaf_g_fx_mul(a.z, b.z);
}

static inline qeaf_g3_vec3 qeaf_g3_vec_cross(qeaf_g3_vec3 a, qeaf_g3_vec3 b)
{
    return qeaf_g3_vec(qeaf_g_fx_mul(a.y, b.z) - qeaf_g_fx_mul(a.z, b.y),
                      qeaf_g_fx_mul(a.z, b.x) - qeaf_g_fx_mul(a.x, b.z),
                      qeaf_g_fx_mul(a.x, b.y) - qeaf_g_fx_mul(a.y, b.x));
}

static inline qeaf_g_fix qeaf_g3_vec_length(qeaf_g3_vec3 v)
{
    return qeaf_g3_fx_sqrt(qeaf_g3_vec_dot(v, v));
}

/* Unit vector, or the zero vector for a zero-length input (never divides by
 * zero, which on this canvas would be a visible black hole). */
static inline qeaf_g3_vec3 qeaf_g3_vec_normalise(qeaf_g3_vec3 v)
{
    qeaf_g_fix len = qeaf_g3_vec_length(v);
    if(len <= 0) return QEAF_G3_VEC3_ZERO;
    return qeaf_g3_vec(qeaf_g_fx_div(v.x, len), qeaf_g_fx_div(v.y, len),
                      qeaf_g_fx_div(v.z, len));
}

/* ===========================================================================
 * Matrices (row-major, m[row*4 + col])
 *
 * Row-major means a point is a row vector on the left: p' = p * M. Because
 * qeaf_g3_mat_point() contracts rows m[0..10] and then adds m[3], m[7], m[11],
 * mul(a, b) applies **a first, then b**. That is the opposite of the usual
 * column-vector convention, and it is easy to get backwards: composing a scale
 * and a translation reads as mul(scale, translate), not mul(translate, scale).
 * test_game3d.py pins both orders to a number so the convention cannot drift.
 * The layout is private to this header; apps build transforms with the helpers
 * below instead of indexing m[].
 * =========================================================================*/
typedef struct { qeaf_g_fix m[16]; } qeaf_g3_mat4;

static inline qeaf_g3_mat4 qeaf_g3_mat_identity(void)
{
    qeaf_g3_mat4 out;
    for(int32_t i = 0; i < 16; i++) out.m[i] = 0;
    out.m[0] = QEAF_G_FX_ONE;
    out.m[5] = QEAF_G_FX_ONE;
    out.m[10] = QEAF_G_FX_ONE;
    out.m[15] = QEAF_G_FX_ONE;
    return out;
}

static inline qeaf_g3_mat4 qeaf_g3_mat_mul(qeaf_g3_mat4 a, qeaf_g3_mat4 b)
{
    qeaf_g3_mat4 out;
    for(int32_t row = 0; row < 4; row++) {
        for(int32_t col = 0; col < 4; col++) {
            int64_t sum = 0;
            for(int32_t k = 0; k < 4; k++)
                sum += (int64_t)a.m[row * 4 + k] * b.m[k * 4 + col];
            out.m[row * 4 + col] = (qeaf_g_fix)(sum >> QEAF_G_FX_SHIFT);
        }
    }
    return out;
}

static inline qeaf_g3_mat4 qeaf_g3_mat_translate(qeaf_g_fix x, qeaf_g_fix y,
                                                 qeaf_g_fix z)
{
    qeaf_g3_mat4 out = qeaf_g3_mat_identity();
    out.m[3] = x;
    out.m[7] = y;
    out.m[11] = z;
    return out;
}

static inline qeaf_g3_mat4 qeaf_g3_mat_scale(qeaf_g_fix x, qeaf_g_fix y,
                                             qeaf_g_fix z)
{
    qeaf_g3_mat4 out = qeaf_g3_mat_identity();
    out.m[0] = x;
    out.m[5] = y;
    out.m[10] = z;
    return out;
}

static inline qeaf_g3_mat4 qeaf_g3_mat_rot_x(int32_t turn)
{
    qeaf_g_fix c = qeaf_g3_cos(turn);
    qeaf_g_fix s = qeaf_g3_sin(turn);
    qeaf_g3_mat4 out = qeaf_g3_mat_identity();
    out.m[5] = c;  out.m[6] = -s;
    out.m[9] = s;  out.m[10] = c;
    return out;
}

static inline qeaf_g3_mat4 qeaf_g3_mat_rot_y(int32_t turn)
{
    qeaf_g_fix c = qeaf_g3_cos(turn);
    qeaf_g_fix s = qeaf_g3_sin(turn);
    qeaf_g3_mat4 out = qeaf_g3_mat_identity();
    out.m[0] = c;   out.m[2] = s;
    out.m[8] = -s;  out.m[10] = c;
    return out;
}

static inline qeaf_g3_mat4 qeaf_g3_mat_rot_z(int32_t turn)
{
    qeaf_g_fix c = qeaf_g3_cos(turn);
    qeaf_g_fix s = qeaf_g3_sin(turn);
    qeaf_g3_mat4 out = qeaf_g3_mat_identity();
    out.m[0] = c;  out.m[1] = -s;
    out.m[4] = s;  out.m[5] = c;
    return out;
}

/* Transforms a point (w = 1): rotation, scale and translation apply. */
static inline qeaf_g3_vec3 qeaf_g3_mat_point(qeaf_g3_mat4 m, qeaf_g3_vec3 p)
{
    return qeaf_g3_vec(
        (qeaf_g_fix)(((int64_t)m.m[0] * p.x + (int64_t)m.m[1] * p.y +
                      (int64_t)m.m[2] * p.z) >> QEAF_G_FX_SHIFT) + m.m[3],
        (qeaf_g_fix)(((int64_t)m.m[4] * p.x + (int64_t)m.m[5] * p.y +
                      (int64_t)m.m[6] * p.z) >> QEAF_G_FX_SHIFT) + m.m[7],
        (qeaf_g_fix)(((int64_t)m.m[8] * p.x + (int64_t)m.m[9] * p.y +
                      (int64_t)m.m[10] * p.z) >> QEAF_G_FX_SHIFT) + m.m[11]);
}

/* Transforms a direction (w = 0): no translation. */
static inline qeaf_g3_vec3 qeaf_g3_mat_dir(qeaf_g3_mat4 m, qeaf_g3_vec3 v)
{
    return qeaf_g3_vec(
        (qeaf_g_fix)(((int64_t)m.m[0] * v.x + (int64_t)m.m[1] * v.y +
                      (int64_t)m.m[2] * v.z) >> QEAF_G_FX_SHIFT),
        (qeaf_g_fix)(((int64_t)m.m[4] * v.x + (int64_t)m.m[5] * v.y +
                      (int64_t)m.m[6] * v.z) >> QEAF_G_FX_SHIFT),
        (qeaf_g_fix)(((int64_t)m.m[8] * v.x + (int64_t)m.m[9] * v.y +
                      (int64_t)m.m[10] * v.z) >> QEAF_G_FX_SHIFT));
}

/* ===========================================================================
 * Colour helpers (RGB565, the only format blit_pixels accepts)
 * =========================================================================*/

/* A sprite pixel with this value is skipped by the billboard blitter, which is
 * what gives sprites their cut-out silhouette. It is the RGB565 encoding of
 * pure magenta (31,0,31): a colour no sane artist paints, and one that is exact
 * through every path here (mix, shade and tint never produce it by accident
 * from a non-magenta source because they only ever scale channels down or
 * toward another colour). There is no alpha channel in RGB565 and no negative
 * stride, so a real mask would cost another buffer per frame. */
#define QEAF_G3_TRANSPARENT ((uint16_t)0xF81F)

static inline uint16_t qeaf_g3_rgb(int32_t r, int32_t g, int32_t b)
{
    if(r < 0) r = 0; if(r > 31) r = 31;
    if(g < 0) g = 0; if(g > 63) g = 63;
    if(b < 0) b = 0; if(b > 31) b = 31;
    return (uint16_t)(((r & 31) << 11) | ((g & 63) << 5) | (b & 31));
}

/* Scales a colour by `level` in [0, 256]; 256 keeps it unchanged. */
static inline uint16_t qeaf_g3_shade(uint16_t color, int32_t level)
{
    if(level < 0) level = 0;
    if(level > 256) level = 256;
    int32_t r = ((color >> 11) & 31) * level / 256;
    int32_t g = ((color >> 5) & 63) * level / 256;
    int32_t b = (color & 31) * level / 256;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Mixes a toward b by `amount` in [0, 256]; 0 returns a, 256 returns b. */
static inline uint16_t qeaf_g3_mix(uint16_t a, uint16_t b, int32_t amount)
{
    if(amount <= 0) return a;
    if(amount >= 256) return b;
    int32_t ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
    int32_t br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
    int32_t r = ar + (br - ar) * amount / 256;
    int32_t g = ag + (bg - ag) * amount / 256;
    int32_t bl = ab + (bb - ab) * amount / 256;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

/* ===========================================================================
 * Camera
 *
 * Look direction: with yaw = pitch = 0 the camera looks along +Z in view
 * space, +X is right on screen, +Y is up on screen. `pitch` is positive when
 * the view tilts upward, `yaw` is positive when the world turns to the right.
 * `fov` is the *vertical* field of view in turn units; 192 is about 67 degrees.
 * =========================================================================*/
typedef struct {
    qeaf_g3_vec3 eye;
    int32_t yaw;
    int32_t pitch;
    int32_t fov;
    qeaf_g_fix near_z;
    qeaf_g_fix far_z;
} qeaf_g3_camera_t;

/* View matrix: rotate by the camera angles, then translate by -eye. */
static inline qeaf_g3_mat4 qeaf_g3_camera_view(const qeaf_g3_camera_t *cam)
{
    qeaf_g3_mat4 rot = qeaf_g3_mat_mul(qeaf_g3_mat_rot_x(cam->pitch),
                                       qeaf_g3_mat_rot_y(cam->yaw));
    qeaf_g3_mat4 move = qeaf_g3_mat_translate(-cam->eye.x, -cam->eye.y,
                                              -cam->eye.z);
    return qeaf_g3_mat_mul(rot, move);
}

/* ===========================================================================
 * Renderer and target
 *
 * The two buffers belong to the app and must stay alive for the whole frame:
 * `color` holds w*h RGB565 pixels, `depth` holds w*h Q16.16 reciprocal view Z
 * values (0 = empty, larger = nearer).
 *
 * Size is not free. The runtime refuses a module whose arena exceeds 2 MiB, and
 * the two buffers cost 2 + 4 = 6 bytes per pixel, so the pixel count is capped
 * near 349000. That is why a demo renders at half canvas resolution and blits
 * the result rather than filling the 720x1560 frame: 720x700 alone would be
 * 3.03 MB of .bss and fail at load with "module arena exceeds bound".
 * =========================================================================*/
typedef struct {
    int32_t w;
    int32_t h;
    uint16_t *color;
    qeaf_g_fix *depth;
    qeaf_g_fix focal;      /* pixels per world unit at distance 1 */
    int32_t cx;
    int32_t cy;
    qeaf_g3_mat4 view;
    qeaf_g3_camera_t cam;
    qeaf_g3_vec3 light;    /* unit vector pointing toward the light */
    int32_t ambient;       /* 0..256 floor applied to every shaded face */
    uint16_t fog;          /* RGB565 fog colour */
    qeaf_g_fix fog_near;   /* distance where fog starts, 0 disables fog */
    qeaf_g_fix fog_far;    /* distance where fog is full */
    int32_t cull;          /* 1 = drop back-facing triangles */
    int32_t aa;            /* 1 = coverage-blended edges */
    int32_t triangles;     /* frames stats, useful for a HUD */
    int32_t clipped;       /* triangles that needed near-plane clipping */
    int32_t culled;        /* objects rejected by qeaf_g3_cull_* */
} qeaf_g3_renderer_t;

/* Prepares a frame. Returns 0, or -1 on a NULL/degenerate target. */
static inline int qeaf_g3_begin(qeaf_g3_renderer_t *r, uint16_t *color,
                                qeaf_g_fix *depth, int32_t w, int32_t h,
                                const qeaf_g3_camera_t *cam)
{
    if(r == NULL || color == NULL || depth == NULL || cam == NULL) return -1;
    if(w <= 0 || h <= 0 || cam->near_z <= 0) return -1;
    for(int32_t i = 0; i < 16; i++) r->view.m[i] = 0;
    r->w = w;
    r->h = h;
    r->color = color;
    r->depth = depth;
    r->cam = *cam;
    r->view = qeaf_g3_camera_view(cam);
    r->cx = w / 2;
    r->cy = h / 2;
    /* focal = (h/2) / tan(fov/2), in Q16.16 pixels. */
    qeaf_g_fix half = cam->fov / 2;
    qeaf_g_fix sin_half = qeaf_g3_sin(half);
    qeaf_g_fix cos_half = qeaf_g3_cos(half);
    if(cos_half == 0) return -1;
    qeaf_g_fix tan_half = qeaf_g_fx_div(sin_half, cos_half);
    if(tan_half <= 0) return -1;
    r->focal = qeaf_g_fx_div((qeaf_g_fix)(((int64_t)h * QEAF_G_FX_ONE) / 2),
                             tan_half);
    r->light = qeaf_g3_vec(0, QEAF_G_FX_ONE, 0);
    r->ambient = 64;
    r->fog = 0;
    r->fog_near = 0;
    r->fog_far = 0;
    r->cull = 0;
    r->aa = 1;
    r->triangles = 0;
    r->clipped = 0;
    r->culled = 0;
    return 0;
}

/* Fills the colour buffer with a vertical sky gradient and clears depth. */
static inline void qeaf_g3_clear(qeaf_g3_renderer_t *r, uint16_t top,
                                 uint16_t bottom)
{
    if(r == NULL || r->color == NULL || r->depth == NULL) return;
    qeaf_g_paint_vgradient(r->color, r->w, r->h, r->w, top, bottom);
    for(int32_t i = 0; i < r->w * r->h; i++) r->depth[i] = 0;
    r->triangles = 0;
    r->clipped = 0;
}

/* Projects a view-space point to the target. Returns 0, or -1 behind near. */
static inline int qeaf_g3_project_view(const qeaf_g3_renderer_t *r,
                                       qeaf_g3_vec3 view, int32_t *sx,
                                       int32_t *sy, qeaf_g_fix *inv_z)
{
    if(r == NULL || view.z < r->cam.near_z) return -1;
    qeaf_g_fix x = qeaf_g_fx_div(qeaf_g_fx_mul(view.x, r->focal), view.z);
    qeaf_g_fix y = qeaf_g_fx_div(qeaf_g_fx_mul(view.y, r->focal), view.z);
    if(sx != NULL) *sx = r->cx + qeaf_g_fx_round(x);
    if(sy != NULL) *sy = r->cy - qeaf_g_fx_round(y);
    if(inv_z != NULL) *inv_z = qeaf_g_fx_div(QEAF_G_FX_ONE, view.z);
    return 0;
}

/* Projects a world-space point through the current camera. Returns -1 when
 * the point is behind the near plane (do not draw it). */
static inline int qeaf_g3_project(qeaf_g3_renderer_t *r, qeaf_g3_vec3 world,
                                  int32_t *sx, int32_t *sy, qeaf_g_fix *inv_z)
{
    if(r == NULL) return -1;
    return qeaf_g3_project_view(r, qeaf_g3_mat_point(r->view, world), sx, sy,
                                inv_z);
}

/* ===========================================================================
 * Frustum culling
 *
 * Conservative sphere test in view space using the renderer's focal and
 * target centre, so the side planes match the real projection. The radius is
 * used un-normalised, which only makes the test more forgiving. Call before
 * transforming a whole object; qeaf_g3_renderer_t.culled counts rejections.
 * =========================================================================*/
static inline int qeaf_g3_cull_sphere(qeaf_g3_renderer_t *r,
                                      qeaf_g3_vec3 center, qeaf_g_fix radius)
{
    if(r == NULL) return 0;
    if(radius < 0) radius = 0;
    qeaf_g3_vec3 view = qeaf_g3_mat_point(r->view, center);
    if(view.z + radius < r->cam.near_z ||
       view.z - radius > r->cam.far_z) {
        r->culled++;
        return 1;
    }
    if(view.z <= radius) return 0;   /* eye inside the sphere: keep */
    qeaf_g_fix tan_h = qeaf_g_fx_div((qeaf_g_fix)r->cx, r->focal);
    qeaf_g_fix tan_v = qeaf_g_fx_div((qeaf_g_fix)r->cy, r->focal);
    qeaf_g_fix limit = qeaf_g_fx_mul(view.z, tan_h);
    if(view.x - radius > limit || -view.x - radius > limit) {
        r->culled++;
        return 1;
    }
    limit = qeaf_g_fx_mul(view.z, tan_v);
    if(view.y - radius > limit || -view.y - radius > limit) {
        r->culled++;
        return 1;
    }
    return 0;
}

static inline int qeaf_g3_cull_box(qeaf_g3_renderer_t *r, qeaf_g3_vec3 center,
                                   qeaf_g3_vec3 half)
{
    return qeaf_g3_cull_sphere(r, center, qeaf_g3_vec_length(half));
}

/* ===========================================================================
 * Meshes and triangle rasterising
 *
 * A mesh is a flat vertex array plus a triangle index array; both live in
 * .rodata and are shared by every instance. Shading is flat (one intensity per
 * face) on purpose: it costs one normalise per triangle instead of one per
 * vertex, which is what keeps a frame inside the ABI budget.
 * =========================================================================*/
typedef struct {
    qeaf_g3_vec3 pos;
    uint16_t color;
} qeaf_g3_vertex_t;

typedef struct {
    int32_t a, b, c;
} qeaf_g3_tri_t;

typedef struct {
    const qeaf_g3_vertex_t *vertices;
    const qeaf_g3_tri_t *triangles;
    int32_t vertex_count;
    int32_t triangle_count;
} qeaf_g3_mesh_t;

/* Screen-space vertex plus the interpolated depth key. */
typedef struct {
    int32_t x, y;
    qeaf_g_fix inv_z;
} qeaf_g3_pt_t;

static inline int64_t qeaf_g3_edge(int32_t ax, int32_t ay, int32_t bx,
                                   int32_t by, int32_t px, int32_t py)
{
    return (int64_t)(bx - ax) * (py - ay) - (int64_t)(by - ay) * (px - ax);
}

/* Fills one triangle with a single colour, depth-tested. Returns 1 when at
 * least one pixel passed the depth test. Screen-space coordinates are integer
 * pixels; the half-pixel bias is invisible on this canvas and keeps the inner
 * loop division-free except for the depth interpolate. */
static inline int qeaf_g3_fill_triangle(qeaf_g3_renderer_t *r,
                                        qeaf_g3_pt_t p0, qeaf_g3_pt_t p1,
                                        qeaf_g3_pt_t p2, uint16_t color)
{
    if(r == NULL || r->color == NULL || r->depth == NULL) return 0;
    int64_t area = qeaf_g3_edge(p0.x, p0.y, p1.x, p1.y, p2.x, p2.y);
    if(area == 0) return 0;
    if(area < 0) {
        if(r->cull) return 0;
        qeaf_g3_pt_t swap = p1;
        p1 = p2;
        p2 = swap;
        area = -area;
    }
    int32_t min_x = p0.x < p1.x ? (p0.x < p2.x ? p0.x : p2.x)
                                : (p1.x < p2.x ? p1.x : p2.x);
    int32_t max_x = p0.x > p1.x ? (p0.x > p2.x ? p0.x : p2.x)
                                : (p1.x > p2.x ? p1.x : p2.x);
    int32_t min_y = p0.y < p1.y ? (p0.y < p2.y ? p0.y : p2.y)
                                : (p1.y < p2.y ? p1.y : p2.y);
    int32_t max_y = p0.y > p1.y ? (p0.y > p2.y ? p0.y : p2.y)
                                : (p1.y > p2.y ? p1.y : p2.y);
    if(min_x < 0) min_x = 0;
    if(min_y < 0) min_y = 0;
    if(max_x >= r->w) max_x = r->w - 1;
    if(max_y >= r->h) max_y = r->h - 1;
    if(min_x > max_x || min_y > max_y) return 0;

    int32_t drawn = 0;
    for(int32_t y = min_y; y <= max_y; y++) {
        for(int32_t x = min_x; x <= max_x; x++) {
            int64_t w0 = qeaf_g3_edge(p1.x, p1.y, p2.x, p2.y, x, y);
            int64_t w1 = qeaf_g3_edge(p2.x, p2.y, p0.x, p0.y, x, y);
            int64_t w2 = qeaf_g3_edge(p0.x, p0.y, p1.x, p1.y, x, y);
            if(w0 < 0 || w1 < 0 || w2 < 0) continue;
            qeaf_g_fix z = (qeaf_g_fix)((w0 * p0.inv_z + w1 * p1.inv_z +
                                         w2 * p2.inv_z) / area);
            int32_t index = y * r->w + x;
            if(z <= r->depth[index]) continue;
            r->depth[index] = z;
            r->color[index] = color;
            drawn = 1;
        }
    }
    if(drawn) r->triangles++;
    return drawn;
}

/* Edge function in quarter-pixel space. Vertices stay integer pixels; the
 * sample point is (x*4 + ox, y*4 + oy), so the result is 4x the integer edge. */
static inline int64_t qeaf_g3_edge4(int32_t ax, int32_t ay, int32_t bx,
                                    int32_t by, int32_t px4, int32_t py4)
{
    return (int64_t)(bx - ax) * (py4 - ay * 4) -
           (int64_t)(by - ay) * (px4 - ax * 4);
}

/* Two-by-two coverage rasteriser. Each pixel is sampled at four quarter
 * positions; the depth test runs per sample, the colour is blended by the
 * number of samples that passed. This is the anti-aliased twin of
 * qeaf_g3_fill_triangle() and keeps the same culling and clipping rules. */
static inline int qeaf_g3_fill_triangle_aa(qeaf_g3_renderer_t *r,
                                            qeaf_g3_pt_t p0, qeaf_g3_pt_t p1,
                                            qeaf_g3_pt_t p2, uint16_t color)
{
    if(r == NULL || r->color == NULL || r->depth == NULL) return 0;
    int64_t area4 = qeaf_g3_edge4(p0.x, p0.y, p1.x, p1.y, p2.x * 4, p2.y * 4);
    if(area4 == 0) return 0;
    if(area4 < 0) {
        if(r->cull) return 0;
        qeaf_g3_pt_t swap = p1;
        p1 = p2;
        p2 = swap;
        area4 = -area4;
    }
    int32_t min_x = p0.x < p1.x ? (p0.x < p2.x ? p0.x : p2.x)
                                : (p1.x < p2.x ? p1.x : p2.x);
    int32_t max_x = p0.x > p1.x ? (p0.x > p2.x ? p0.x : p2.x)
                                : (p1.x > p2.x ? p1.x : p2.x);
    int32_t min_y = p0.y < p1.y ? (p0.y < p2.y ? p0.y : p2.y)
                                : (p1.y < p2.y ? p1.y : p2.y);
    int32_t max_y = p0.y > p1.y ? (p0.y > p2.y ? p0.y : p2.y)
                                : (p1.y > p2.y ? p1.y : p2.y);
    if(min_x < 0) min_x = 0;
    if(min_y < 0) min_y = 0;
    if(max_x >= r->w) max_x = r->w - 1;
    if(max_y >= r->h) max_y = r->h - 1;
    if(min_x > max_x || min_y > max_y) return 0;

    static const int8_t offsets[4][2] = { { 1, 1 }, { 3, 1 }, { 1, 3 }, { 3, 3 } };
    int32_t drawn = 0;
    for(int32_t y = min_y; y <= max_y; y++) {
        for(int32_t x = min_x; x <= max_x; x++) {
            int32_t index = y * r->w + x;
            int32_t z_max = 0;
            int32_t count = 0;
            for(int32_t s = 0; s < 4; s++) {
                int32_t px4 = x * 4 + offsets[s][0];
                int32_t py4 = y * 4 + offsets[s][1];
                int64_t w0 = qeaf_g3_edge4(p1.x, p1.y, p2.x, p2.y, px4, py4);
                int64_t w1 = qeaf_g3_edge4(p2.x, p2.y, p0.x, p0.y, px4, py4);
                int64_t w2 = qeaf_g3_edge4(p0.x, p0.y, p1.x, p1.y, px4, py4);
                if(w0 < 0 || w1 < 0 || w2 < 0) continue;
                int32_t z = (int32_t)((w0 * p0.inv_z + w1 * p1.inv_z +
                                       w2 * p2.inv_z) / area4);
                if(z <= r->depth[index]) continue;
                count++;
                if(z > z_max) z_max = z;
            }
            if(count == 0) continue;
            uint32_t alpha = (uint32_t)count * 255u / 4u;
            r->color[index] = qeaf_g3_mix(r->color[index], color,
                                         (int32_t)alpha);
            r->depth[index] = z_max;
            drawn = 1;
        }
    }
    if(drawn) r->triangles++;
    return drawn;
}

/* Screen-space vertex for a clipped view-space vertex. */
static inline qeaf_g3_pt_t qeaf_g3_screen_point(const qeaf_g3_renderer_t *r,
                                                qeaf_g3_vec3 view)
{
    qeaf_g3_pt_t out;
    out.x = 0;
    out.y = 0;
    out.inv_z = 1;
    if(r == NULL || view.z < r->cam.near_z) return out;
    qeaf_g_fix inv = qeaf_g_fx_div(QEAF_G_FX_ONE, view.z);
    qeaf_g_fix sx = qeaf_g_fx_div(qeaf_g_fx_mul(view.x, r->focal), view.z);
    qeaf_g_fix sy = qeaf_g_fx_div(qeaf_g_fx_mul(view.y, r->focal), view.z);
    out.x = r->cx + qeaf_g_fx_round(sx);
    out.y = r->cy - qeaf_g_fx_round(sy);
    out.inv_z = inv;
    return out;
}

/* Clips a view-space polygon against the near plane (Sutherland-Hodgman).
 * `in` and `out` must not alias. Returns the new vertex count, 0..4. */
static inline int32_t qeaf_g3_clip_near(const qeaf_g3_vec3 *in, int32_t count,
                                        qeaf_g3_vec3 *out,
                                        qeaf_g_fix near_z)
{
    if(count <= 0) return 0;
    int32_t produced = 0;
    for(int32_t i = 0; i < count && produced < 4; i++) {
        qeaf_g3_vec3 current = in[i];
        qeaf_g3_vec3 next = in[(i + 1) % count];
        int32_t inside_current = current.z >= near_z;
        int32_t inside_next = next.z >= near_z;
        if(inside_current) out[produced++] = current;
        if(inside_current != inside_next && produced < 4) {
            qeaf_g_fix denom = next.z - current.z;
            if(denom != 0) {
                qeaf_g_fix t = qeaf_g_fx_div(near_z - current.z, denom);
                out[produced++] = qeaf_g3_vec(
                    current.x + qeaf_g_fx_mul(t, next.x - current.x),
                    current.y + qeaf_g_fx_mul(t, next.y - current.y),
                    near_z);
            }
        }
    }
    return produced;
}

/* Draws a mesh with a model transform. `model` may be the identity. */static inline void qeaf_g3_draw_mesh(qeaf_g3_renderer_t *r,
                                     const qeaf_g3_mesh_t *mesh,
                                     qeaf_g3_mat4 model)
{
    if(r == NULL || mesh == NULL || mesh->vertices == NULL ||
       mesh->triangles == NULL) return;
    if(mesh->triangle_count <= 0 || mesh->vertex_count <= 0) return;

    for(int32_t t = 0; t < mesh->triangle_count; t++) {
        qeaf_g3_tri_t tri = mesh->triangles[t];
        if(tri.a < 0 || tri.b < 0 || tri.c < 0) continue;
        if(tri.a >= mesh->vertex_count || tri.b >= mesh->vertex_count ||
           tri.c >= mesh->vertex_count) continue;

        qeaf_g3_vertex_t va = mesh->vertices[tri.a];
        qeaf_g3_vertex_t vb = mesh->vertices[tri.b];
        qeaf_g3_vertex_t vc = mesh->vertices[tri.c];

        qeaf_g3_vec3 wa = qeaf_g3_mat_point(model, va.pos);
        qeaf_g3_vec3 wb = qeaf_g3_mat_point(model, vb.pos);
        qeaf_g3_vec3 wc = qeaf_g3_mat_point(model, vc.pos);

        /* Flat shading: world-space face normal against the light vector. */
        qeaf_g3_vec3 normal = qeaf_g3_vec_normalise(
            qeaf_g3_vec_cross(qeaf_g3_vec_sub(wb, wa),
                              qeaf_g3_vec_sub(wc, wa)));
        qeaf_g_fix dot = qeaf_g3_vec_dot(normal, r->light);
        if(dot < 0) dot = -dot;   /* two-sided: a plane lights from below too */
        int32_t level = r->ambient +
                        (int32_t)(((int64_t)(256 - r->ambient) * dot) >>
                                  QEAF_G_FX_SHIFT);
        if(level > 256) level = 256;
        if(level < 0) level = 0;

        qeaf_g3_vec3 view_a = qeaf_g3_mat_point(r->view, wa);
        qeaf_g3_vec3 view_b = qeaf_g3_mat_point(r->view, wb);
        qeaf_g3_vec3 view_c = qeaf_g3_mat_point(r->view, wc);

        uint16_t color = qeaf_g3_shade(va.color, level);
        /* Fog by the triangle centre in view space. */
        if(r->fog_near > 0 && r->fog_far > r->fog_near) {
            qeaf_g_fix centre = (view_a.z + view_b.z + view_c.z) / 3;
            if(centre >= r->fog_far) {
                color = r->fog;
            } else if(centre > r->fog_near) {
                qeaf_g_fix span = r->fog_far - r->fog_near;
                int32_t amount = (int32_t)(((int64_t)(centre - r->fog_near) *
                                            256) / span);
                color = qeaf_g3_mix(color, r->fog, amount);
            }
        }

        qeaf_g3_vec3 tri_in[3];
        tri_in[0] = view_a;
        tri_in[1] = view_b;
        tri_in[2] = view_c;
        if(view_a.z < r->cam.near_z && view_b.z < r->cam.near_z &&
           view_c.z < r->cam.near_z) continue;

        qeaf_g3_vec3 poly[4];
        int32_t count = 3;
        int32_t needed_clip = 0;
        if(view_a.z < r->cam.near_z || view_b.z < r->cam.near_z ||
           view_c.z < r->cam.near_z) {
            count = qeaf_g3_clip_near(tri_in, 3, poly, r->cam.near_z);
            needed_clip = 1;
        } else {
            poly[0] = view_a;
            poly[1] = view_b;
            poly[2] = view_c;
        }
        if(count < 3) continue;
        if(needed_clip) r->clipped++;

        qeaf_g3_pt_t pts[4];
        for(int32_t i = 0; i < count; i++)
            pts[i] = qeaf_g3_screen_point(r, poly[i]);
        for(int32_t i = 1; i + 1 < count; i++) {
            if(r->aa)
                (void)qeaf_g3_fill_triangle_aa(r, pts[0], pts[i], pts[i + 1],
                                              color);
            else
                (void)qeaf_g3_fill_triangle(r, pts[0], pts[i], pts[i + 1],
                                           color);
        }
    }
}

/* ===========================================================================
 * 2.5D billboards
 *
 * A billboard is a camera-facing RGB565 sprite standing at a world point. It
 * is what a 3D world uses for characters, trees and pickups ("2.5D"), and it
 * costs one scaled blit per sprite instead of a mesh. `pos` is the ground
 * point (feet), `lift` raises the sprite bottom above it, `width` is the world
 * width. Colour 0 is transparent, so paint sprite backgrounds with 0.
 * =========================================================================*/
typedef struct {
    qeaf_g3_vec3 pos;
    const uint16_t *pixels;
    int32_t src_w;
    int32_t src_h;
    int32_t src_stride;   /* 0 means src_w */
    qeaf_g_fix width;     /* world width */
    qeaf_g_fix lift;      /* height of the sprite bottom above pos.y */
    uint16_t tint;        /* overlay colour */
    int32_t tint_amount;  /* 0..256; 0 disables the tint */
} qeaf_g3_billboard_t;

/* Depth of a billboard's anchor, used to sort far to near. */
static inline qeaf_g_fix qeaf_g3_billboard_depth(const qeaf_g3_renderer_t *r,
                                                 const qeaf_g3_billboard_t *b)
{
    if(r == NULL || b == NULL) return 0;
    return qeaf_g3_mat_point(r->view, b->pos).z;
}

/* Sorts billboards far to near (painter order) before drawing. Insertion sort:
 * a level has a few dozen sprites, and a .qen cannot call qsort. */
static inline void qeaf_g3_sort_billboards(qeaf_g3_renderer_t *r,
                                           qeaf_g3_billboard_t *list,
                                           int32_t count)
{
    if(r == NULL || list == NULL || count <= 1) return;
    for(int32_t i = 1; i < count; i++) {
        qeaf_g3_billboard_t current = list[i];
        qeaf_g_fix key = qeaf_g3_billboard_depth(r, &current);
        int32_t j = i - 1;
        while(j >= 0 && qeaf_g3_billboard_depth(r, &list[j]) < key) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = current;
    }
}

/* Draws one billboard, depth-tested against the mesh layer. */
static inline int qeaf_g3_draw_billboard(qeaf_g3_renderer_t *r,
                                         const qeaf_g3_billboard_t *b)
{
    if(r == NULL || b == NULL || b->pixels == NULL) return -1;
    if(b->src_w <= 0 || b->src_h <= 0) return -1;
    qeaf_g3_vec3 view = qeaf_g3_mat_point(r->view, b->pos);
    if(view.z < r->cam.near_z) return -1;

    int32_t anchor_x = 0, anchor_y = 0;
    qeaf_g_fix inv_z = 0;
    (void)qeaf_g3_project_view(r, view, &anchor_x, &anchor_y, &inv_z);

    int32_t width = qeaf_g_fx_round(
        qeaf_g_fx_div(qeaf_g_fx_mul(b->width, r->focal), view.z));
    if(width <= 0) return -1;
    int32_t height = (int32_t)(((int64_t)width * b->src_h) / b->src_w);
    if(height <= 0) return -1;
    int32_t lift = qeaf_g_fx_round(
        qeaf_g_fx_div(qeaf_g_fx_mul(b->lift, r->focal), view.z));

    int32_t left = anchor_x - width / 2;
    int32_t top = anchor_y - lift - height;
    int32_t stride = b->src_stride > 0 ? b->src_stride : b->src_w;
    int32_t x0 = left < 0 ? 0 : left;
    int32_t y0 = top < 0 ? 0 : top;
    int32_t x1 = left + width > r->w ? r->w : left + width;
    int32_t y1 = top + height > r->h ? r->h : top + height;
    if(x0 >= x1 || y0 >= y1) return -1;

    for(int32_t y = y0; y < y1; y++) {
        int32_t sy = (y - top) * b->src_h / height;
        const uint16_t *src_row = b->pixels + sy * stride;
        int32_t index = y * r->w;
        for(int32_t x = x0; x < x1; x++) {
            int32_t sx = (x - left) * b->src_w / width;
            uint16_t pixel = src_row[sx];
            if(pixel == QEAF_G3_TRANSPARENT) continue;
            if(b->tint_amount > 0)
                pixel = qeaf_g3_mix(pixel, b->tint, b->tint_amount);
            if(inv_z <= r->depth[index + x]) continue;
            r->depth[index + x] = inv_z;
            r->color[index + x] = pixel;
        }
    }
    return 0;
}

/* Sorts a copy of the list in place, then draws every sprite. */
static inline void qeaf_g3_draw_billboards(qeaf_g3_renderer_t *r,
                                           qeaf_g3_billboard_t *list,
                                           int32_t count)
{
    if(r == NULL || list == NULL || count <= 0) return;
    qeaf_g3_sort_billboards(r, list, count);
    for(int32_t i = 0; i < count; i++)
        (void)qeaf_g3_draw_billboard(r, &list[i]);
}

/* ===========================================================================
 * Isometric 2.5D helpers
 *
 * For a fixed three-quarter view (no camera matrix), the classic diamond
 * projection is cheaper and reads better than a real perspective camera.
 * Depth is x + y: draw larger depths later. This is the "2.5D" mode of the
 * engine; the camera + billboard path above is the full 3D mode.
 * =========================================================================*/
static inline void qeaf_g3_iso_project(int32_t x, int32_t y, int32_t z,
                                       int32_t tile_w, int32_t tile_h,
                                       int32_t level_h,
                                       int32_t *sx, int32_t *sy)
{
    if(sx != NULL) *sx = (x - y) * tile_w / 2;
    if(sy != NULL) *sy = (x + y) * tile_h / 2 - z * level_h;
}

static inline int32_t qeaf_g3_iso_depth(int32_t x, int32_t y)
{
    return x + y;
}

/* ===========================================================================
 * SFX: particles, flash, shake
 *
 * Visual effects only. The particle pool is a fixed .bss array, so a burst can
 * never allocate and the cost of a frame is bounded by QEAF_G3_MAX_PARTICLES
 * quads. Everything is dt-driven, like the rest of the engine.
 * =========================================================================*/
#define QEAF_G3_MAX_PARTICLES 96

typedef struct {
    qeaf_g3_vec3 pos;
    qeaf_g_fix vx, vy, vz;   /* world units per second */
    qeaf_g_fix size;         /* world radius */
    uint16_t color;
    int32_t life_ms;
    int32_t max_life_ms;
    int32_t active;
} qeaf_g3_particle_t;

typedef struct {
    qeaf_g3_particle_t items[QEAF_G3_MAX_PARTICLES];
    int32_t count;
    qeaf_g_fix gravity;      /* negative pulls down, world units per second^2 */
    uint32_t rng;
} qeaf_g3_particles_t;

static inline void qeaf_g3_particles_init(qeaf_g3_particles_t *p,
                                          uint32_t seed)
{
    if(p == NULL) return;
    p->count = 0;
    p->gravity = -QEAF_G_FX(320);
    p->rng = seed != 0 ? seed : 0x9E3779B9u;
    for(int32_t i = 0; i < QEAF_G3_MAX_PARTICLES; i++) {
        p->items[i].active = 0;
        p->items[i].life_ms = 0;
    }
}

static inline uint32_t qeaf_g3_particles_rand(qeaf_g3_particles_t *p)
{
    uint32_t x = p->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    p->rng = x;
    return x;
}

/* Spawns one particle at `pos`. Returns its index, or -1 when the pool is
 * full (oldest-free policy: no replacement, so a burst never stalls a frame).
 * `speed` is the horizontal spread; upward speed is speed..2*speed. */
static inline int32_t qeaf_g3_particle_spawn(qeaf_g3_particles_t *p,
                                             qeaf_g3_vec3 pos,
                                             qeaf_g_fix speed,
                                             uint16_t color,
                                             int32_t life_ms,
                                             qeaf_g_fix size)
{
    if(p == NULL || life_ms <= 0) return -1;
    for(int32_t i = 0; i < QEAF_G3_MAX_PARTICLES; i++) {
        qeaf_g3_particle_t *particle = &p->items[i];
        if(particle->active) continue;
        int32_t spread = p->count;
        int32_t dx = (int32_t)(qeaf_g3_particles_rand(p) % 2001u) - 1000;
        int32_t dz = (int32_t)(qeaf_g3_particles_rand(p) % 2001u) - 1000;
        particle->pos = pos;
        particle->vx = (qeaf_g_fix)(((int64_t)speed * dx) / 1000);
        particle->vz = (qeaf_g_fix)(((int64_t)speed * dz) / 1000);
        particle->vy = speed + (qeaf_g_fix)(((int64_t)speed *
                                            (spread % 1000)) / 1000);
        particle->size = size;
        particle->color = color;
        particle->life_ms = life_ms;
        particle->max_life_ms = life_ms;
        particle->active = 1;
        if(i >= p->count) p->count = i + 1;
        return i;
    }
    return -1;
}

/* Deterministic burst: same seed and same count give the same particles. */
static inline int32_t qeaf_g3_particles_burst(qeaf_g3_particles_t *p,
                                              qeaf_g3_vec3 pos, int32_t count,
                                              qeaf_g_fix speed,
                                              uint16_t color,
                                              int32_t life_ms,
                                              qeaf_g_fix size)
{
    if(p == NULL || count <= 0) return 0;
    if(count > QEAF_G3_MAX_PARTICLES) count = QEAF_G3_MAX_PARTICLES;
    int32_t spawned = 0;
    for(int32_t i = 0; i < count; i++) {
        if(qeaf_g3_particle_spawn(p, pos, speed, color, life_ms, size) >= 0)
            spawned++;
    }
    return spawned;
}

/* Integrates positions, gravity and lifetime for dt_ms. */
static inline void qeaf_g3_particles_step(qeaf_g3_particles_t *p,
                                          int32_t dt_ms)
{
    if(p == NULL || dt_ms <= 0) return;
    for(int32_t i = 0; i < p->count; i++) {
        qeaf_g3_particle_t *particle = &p->items[i];
        if(!particle->active) continue;
        particle->vy += (qeaf_g_fix)(((int64_t)p->gravity * dt_ms) / 1000);
        particle->pos.x += (qeaf_g_fix)(((int64_t)particle->vx * dt_ms) / 1000);
        particle->pos.y += (qeaf_g_fix)(((int64_t)particle->vy * dt_ms) / 1000);
        particle->pos.z += (qeaf_g_fix)(((int64_t)particle->vz * dt_ms) / 1000);
        particle->life_ms -= dt_ms;
        if(particle->life_ms <= 0) {
            particle->active = 0;
            particle->life_ms = 0;
        }
    }
    while(p->count > 0 && !p->items[p->count - 1].active) p->count--;
}

/* Draws particles as depth-tested squares, faded by remaining life. */
static inline void qeaf_g3_particles_draw(qeaf_g3_renderer_t *r,
                                          const qeaf_g3_particles_t *p)
{
    if(r == NULL || p == NULL) return;
    for(int32_t i = 0; i < p->count; i++) {
        const qeaf_g3_particle_t *particle = &p->items[i];
        if(!particle->active) continue;
        qeaf_g3_vec3 view = qeaf_g3_mat_point(r->view, particle->pos);
        if(view.z < r->cam.near_z) continue;
        int32_t sx = 0, sy = 0;
        qeaf_g_fix inv_z = 0;
        (void)qeaf_g3_project_view(r, view, &sx, &sy, &inv_z);
        int32_t radius = qeaf_g_fx_round(
            qeaf_g_fx_div(qeaf_g_fx_mul(particle->size, r->focal), view.z));
        if(radius < 1) radius = 1;
        int32_t fade = particle->max_life_ms > 0
                           ? particle->life_ms * 256 / particle->max_life_ms
                           : 256;
        uint16_t color = qeaf_g3_shade(particle->color, fade);
        int32_t x0 = sx - radius < 0 ? 0 : sx - radius;
        int32_t y0 = sy - radius < 0 ? 0 : sy - radius;
        int32_t x1 = sx + radius >= r->w ? r->w - 1 : sx + radius;
        int32_t y1 = sy + radius >= r->h ? r->h - 1 : sy + radius;
        for(int32_t y = y0; y <= y1; y++) {
            int32_t index = y * r->w;
            for(int32_t x = x0; x <= x1; x++) {
                if(inv_z <= r->depth[index + x]) continue;
                r->depth[index + x] = inv_z;
                r->color[index + x] = color;
            }
        }
    }
}

/* Full-target colour flash, used for a hit or an explosion. `amount` is
 * 0..256; 0 leaves the frame unchanged. */
static inline void qeaf_g3_tint(qeaf_g3_renderer_t *r, uint16_t color,
                                int32_t amount)
{
    if(r == NULL || r->color == NULL || amount <= 0) return;
    for(int32_t i = 0; i < r->w * r->h; i++)
        r->color[i] = qeaf_g3_mix(r->color[i], color, amount);
}

/* Camera shake offsets in pixels, deterministic for a given rng state. */
static inline void qeaf_g3_shake(uint32_t *rng, int32_t amount, int32_t *dx,
                                 int32_t *dy)
{
    if(rng == NULL || amount <= 0) {
        if(dx != NULL) *dx = 0;
        if(dy != NULL) *dy = 0;
        return;
    }
    uint32_t x = *rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *rng = x;
    if(dx != NULL) *dx = (int32_t)(x % (uint32_t)(amount * 2 + 1)) - amount;
    if(dy != NULL)
        *dy = (int32_t)((x >> 16) % (uint32_t)(amount * 2 + 1)) - amount;
}

/* Sends the finished frame to the canvas. ABI v6 can only blit 1:1, so the
 * caller picks the target size and the canvas offset. Returns the API result,
 * or -1 without a blit entry. */
static inline int qeaf_g3_present(const qeaf_app_api_v6 *api,
                                  const qeaf_g3_renderer_t *r, int32_t x,
                                  int32_t y)
{
    if(api == NULL || api->blit_pixels == NULL) return -1;
    if(r == NULL || r->color == NULL || r->w <= 0 || r->h <= 0) return -1;
    return api->blit_pixels(x, y, r->w, r->h, r->w, r->color);
}

#endif /* VQEAF_QEAF_GAME3D_H */
