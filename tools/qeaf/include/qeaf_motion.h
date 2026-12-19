/* qeaf_motion.h - motion-graphics and video-editing effect model.
 *
 * The effect families a short-video editor exposes:
 *
 *   transform   slide / zoom / rotate / flip / fade, in / out / combo;
 *   transition  cross dissolve, push, whip pan, page flip, glitch, zoom blur;
 *   text        typewriter, per-character bounce, karaoke / word-by-word;
 *   time        speed ramp, reverse, freeze frame;
 *   vfx         camera shake, motion blur, motion tracking, Ken Burns.
 *
 * The core mechanisms are the portable ones: keyframes with interpolation,
 * easing (including cubic Bezier), layer compositing order, frame-blend
 * weights and a tracked point path. A QEN module cannot run fragment shaders
 * (ABI v9 has no GPU call), so shader-style effects are parameter generators,
 * not pixels; optical flow is reported as unsupported rather than faked.
 *
 * Header-only C11, freestanding: no libc, no allocation, no float.
 */
#ifndef VQEAF_QEAF_MOTION_H
#define VQEAF_QEAF_MOTION_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_MOTION_ONE 65536          /* Q16.16 1.0 */
#define QEAF_MOTION_MAX_KEYS 16
#define QEAF_MOTION_MAX_POINTS 16

/* ---- easing ------------------------------------------------------------ */
#define QEAF_MOTION_LINEAR 0u
#define QEAF_MOTION_EASE_IN 1u
#define QEAF_MOTION_EASE_OUT 2u
#define QEAF_MOTION_EASE_IN_OUT 3u
#define QEAF_MOTION_SPRING 4u
#define QEAF_MOTION_BEZIER 5u

/* ---- effect groups ----------------------------------------------------- */
#define QEAF_MOTION_GROUP_TRANSFORM 0u
#define QEAF_MOTION_GROUP_TRANSITION 1u
#define QEAF_MOTION_GROUP_TEXT 2u
#define QEAF_MOTION_GROUP_TIME 3u
#define QEAF_MOTION_GROUP_VFX 4u

/* ---- transition kinds -------------------------------------------------- */
#define QEAF_MOTION_TR_DISSOLVE 0u
#define QEAF_MOTION_TR_PUSH 1u
#define QEAF_MOTION_TR_WHIP 2u
#define QEAF_MOTION_TR_PAGE 3u
#define QEAF_MOTION_TR_GLITCH 4u
#define QEAF_MOTION_TR_ZOOM 5u
#define QEAF_MOTION_TR_COUNT 6u

/* ---- frame blending ---------------------------------------------------- */
#define QEAF_MOTION_BLEND_NONE 0u
#define QEAF_MOTION_BLEND_FRAMES 1u
#define QEAF_MOTION_BLEND_OPTICAL 2u

/* ---- keyframes --------------------------------------------------------- */
typedef struct {
    uint32_t time_ms;
    int32_t value;      /* Q16.16 for transforms, plain integer otherwise */
    uint8_t easing;
} qeaf_motion_key_t;

typedef struct {
    qeaf_motion_key_t keys[QEAF_MOTION_MAX_KEYS];
    int32_t count;
    int32_t default_value;
} qeaf_motion_track_t;

/* ---- transform --------------------------------------------------------- */
typedef struct {
    int32_t x, y;         /* Q16.16 pixels */
    int32_t scale_x, scale_y; /* Q16.16, ONE = 1.0 */
    int32_t rotate;       /* Q16.16 turn, ONE = 360 degrees */
    int32_t opacity;      /* 0..ONE */
    uint8_t flip_x, flip_y;
} qeaf_motion_transform_t;

typedef struct {
    int32_t x, y, w, h;
} qeaf_motion_rect_t;

/* ---- clip (five transform tracks) -------------------------------------- */
typedef struct {
    qeaf_motion_track_t x;
    qeaf_motion_track_t y;
    qeaf_motion_track_t scale;
    qeaf_motion_track_t rotate;
    qeaf_motion_track_t opacity;
    uint32_t duration_ms;
    uint8_t loop;
} qeaf_motion_clip_t;

/* ---- effect catalogue -------------------------------------------------- */
typedef struct {
    const char *name;
    uint8_t group;
} qeaf_motion_effect_t;

static const qeaf_motion_effect_t qeaf_motion_effects[] = {
    { "Slide In",      QEAF_MOTION_GROUP_TRANSFORM },
    { "Slide Out",     QEAF_MOTION_GROUP_TRANSFORM },
    { "Zoom In",       QEAF_MOTION_GROUP_TRANSFORM },
    { "Zoom Out",      QEAF_MOTION_GROUP_TRANSFORM },
    { "Rotate In",     QEAF_MOTION_GROUP_TRANSFORM },
    { "Flip X",        QEAF_MOTION_GROUP_TRANSFORM },
    { "Flip Y",        QEAF_MOTION_GROUP_TRANSFORM },
    { "Fade In",       QEAF_MOTION_GROUP_TRANSFORM },
    { "Fade Out",      QEAF_MOTION_GROUP_TRANSFORM },
    { "Fade Combo",    QEAF_MOTION_GROUP_TRANSFORM },
    { "Cross Dissolve", QEAF_MOTION_GROUP_TRANSITION },
    { "Push",          QEAF_MOTION_GROUP_TRANSITION },
    { "Whip Pan",      QEAF_MOTION_GROUP_TRANSITION },
    { "Page Flip",     QEAF_MOTION_GROUP_TRANSITION },
    { "Glitch",        QEAF_MOTION_GROUP_TRANSITION },
    { "Zoom Blur",     QEAF_MOTION_GROUP_TRANSITION },
    { "Typewriter",    QEAF_MOTION_GROUP_TEXT },
    { "Bounce Chars",  QEAF_MOTION_GROUP_TEXT },
    { "Karaoke Words", QEAF_MOTION_GROUP_TEXT },
    { "Word Slide",    QEAF_MOTION_GROUP_TEXT },
    { "Speed Ramp",    QEAF_MOTION_GROUP_TIME },
    { "Reverse",       QEAF_MOTION_GROUP_TIME },
    { "Freeze Frame",  QEAF_MOTION_GROUP_TIME },
    { "Camera Shake",  QEAF_MOTION_GROUP_VFX },
    { "Motion Blur",   QEAF_MOTION_GROUP_VFX },
    { "Motion Tracking", QEAF_MOTION_GROUP_VFX },
    { "Ken Burns",     QEAF_MOTION_GROUP_VFX },
    { "3D Zoom",       QEAF_MOTION_GROUP_VFX },
};

#define QEAF_MOTION_EFFECT_COUNT \
    ((int32_t)(sizeof(qeaf_motion_effects) / sizeof(qeaf_motion_effects[0])))

static inline const qeaf_motion_effect_t *qeaf_motion_effect(int32_t index)
{
    if(index < 0 || index >= QEAF_MOTION_EFFECT_COUNT) return NULL;
    return &qeaf_motion_effects[index];
}

static inline const char *qeaf_motion_group_name(uint8_t group)
{
    switch(group) {
    case QEAF_MOTION_GROUP_TRANSITION: return "transition";
    case QEAF_MOTION_GROUP_TEXT: return "text";
    case QEAF_MOTION_GROUP_TIME: return "time";
    case QEAF_MOTION_GROUP_VFX: return "vfx";
    default: return "transform";
    }
}

/* ---- easing and Bezier -------------------------------------------------- */
static inline uint32_t qeaf_motion_ease(uint8_t easing, uint32_t t)
{
    if(t > 256u) t = 256u;
    switch(easing) {
    case QEAF_MOTION_EASE_IN:
        return t * t / 256u;
    case QEAF_MOTION_EASE_OUT: {
        uint32_t inv = 256u - t;
        return 256u - inv * inv / 256u;
    }
    case QEAF_MOTION_EASE_IN_OUT:
        if(t < 128u) return 2u * t * t / 256u;
        {
            uint32_t inv = 256u - t;
            return 256u - 2u * inv * inv / 256u;
        }
    case QEAF_MOTION_SPRING: {
        int32_t u = (int32_t)t - 256;
        return (uint32_t)(256 + (u * u * ((691 * u) / 256 + 435)) / 65536);
    }
    case QEAF_MOTION_BEZIER:
        /* placeholder; the real call takes control points */
        return t;
    default:
        return t;
    }
}

/* One Bezier axis, u/p1/p2 in Q8 (0..256). */
static inline uint32_t qeaf_motion_bezier_axis(uint32_t u, uint32_t p1,
                                              uint32_t p2)
{
    int64_t inv = 256 - u;
    int64_t value = 3 * inv * inv * u * (int64_t)p1 +
                    3 * inv * u * u * (int64_t)p2 +
                    (int64_t)u * u * u * 256;
    return (uint32_t)(value / 16777216);
}

/* CSS-style cubic Bezier: find u with x(u) = t, then return y(u). */
static inline uint32_t qeaf_motion_bezier(uint32_t t, uint32_t x1, uint32_t y1,
                                         uint32_t x2, uint32_t y2)
{
    if(t == 0u) return 0;
    if(t >= 256u) return 256;
    uint32_t low = 0, high = 256;
    for(int i = 0; i < 8; i++) {
        uint32_t mid = (low + high) / 2;
        if(qeaf_motion_bezier_axis(mid, x1, x2) < t) low = mid;
        else high = mid;
    }
    return qeaf_motion_bezier_axis(low, y1, y2);
}

/* ---- keyframe tracks ---------------------------------------------------- */
static inline void qeaf_motion_track_init(qeaf_motion_track_t *track,
                                          int32_t default_value)
{
    if(track == NULL) return;
    track->count = 0;
    track->default_value = default_value;
}

static inline int qeaf_motion_track_add(qeaf_motion_track_t *track,
                                        uint32_t time_ms, int32_t value,
                                        uint8_t easing)
{
    if(track == NULL) return -1;
    int32_t at = 0;
    while(at < track->count && track->keys[at].time_ms < time_ms) at++;
    if(at < track->count && track->keys[at].time_ms == time_ms) {
        track->keys[at].value = value;
        track->keys[at].easing = easing;
        return at;
    }
    if(track->count >= QEAF_MOTION_MAX_KEYS) return -1;
    for(int32_t i = track->count; i > at; i--) track->keys[i] = track->keys[i - 1];
    track->keys[at].time_ms = time_ms;
    track->keys[at].value = value;
    track->keys[at].easing = easing;
    track->count++;
    return at;
}

static inline int32_t qeaf_motion_track_sample(const qeaf_motion_track_t *track,
                                               uint32_t time_ms)
{
    if(track == NULL || track->count == 0) return track != NULL ? track->default_value : 0;
    if(time_ms <= track->keys[0].time_ms) return track->keys[0].value;
    if(time_ms >= track->keys[track->count - 1].time_ms)
        return track->keys[track->count - 1].value;
    for(int32_t i = 0; i + 1 < track->count; i++) {
        const qeaf_motion_key_t *a = &track->keys[i];
        const qeaf_motion_key_t *b = &track->keys[i + 1];
        if(time_ms < a->time_ms || time_ms > b->time_ms) continue;
        uint32_t span = b->time_ms - a->time_ms;
        uint32_t local = span == 0 ? 256u : (time_ms - a->time_ms) * 256u / span;
        uint32_t eased = qeaf_motion_ease(a->easing, local);
        int64_t value = a->value +
            ((int64_t)b->value - a->value) * (int64_t)eased / 256;
        return (int32_t)value;
    }
    return track->keys[track->count - 1].value;
}

/* ---- transforms -------------------------------------------------------- */
static inline qeaf_motion_transform_t qeaf_motion_identity(void)
{
    qeaf_motion_transform_t t;
    t.x = t.y = 0;
    t.scale_x = t.scale_y = QEAF_MOTION_ONE;
    t.rotate = 0;
    t.opacity = QEAF_MOTION_ONE;
    t.flip_x = 0;
    t.flip_y = 0;
    return t;
}

static inline int32_t qeaf_motion_lerp(int32_t a, int32_t b, uint32_t amount)
{
    return (int32_t)((int64_t)a + ((int64_t)b - a) * (int64_t)amount / 256);
}

static inline qeaf_motion_transform_t qeaf_motion_transform_lerp(
    qeaf_motion_transform_t a, qeaf_motion_transform_t b, uint32_t amount)
{
    qeaf_motion_transform_t out;
    out.x = qeaf_motion_lerp(a.x, b.x, amount);
    out.y = qeaf_motion_lerp(a.y, b.y, amount);
    out.scale_x = qeaf_motion_lerp(a.scale_x, b.scale_x, amount);
    out.scale_y = qeaf_motion_lerp(a.scale_y, b.scale_y, amount);
    out.rotate = qeaf_motion_lerp(a.rotate, b.rotate, amount);
    out.opacity = qeaf_motion_lerp(a.opacity, b.opacity, amount);
    out.flip_x = amount < 128u ? a.flip_x : b.flip_x;
    out.flip_y = amount < 128u ? a.flip_y : b.flip_y;
    return out;
}

/* Maps a local point through scale, flip and translation (rotation is kept
 * for the renderer; a 2D rect cannot express it). */
static inline void qeaf_motion_apply_point(const qeaf_motion_transform_t *t,
                                           int32_t x, int32_t y, int32_t *out_x,
                                           int32_t *out_y)
{
    if(t == NULL) {
        if(out_x != NULL) *out_x = x;
        if(out_y != NULL) *out_y = y;
        return;
    }
    int64_t sx = (int64_t)x * t->scale_x / QEAF_MOTION_ONE;
    int64_t sy = (int64_t)y * t->scale_y / QEAF_MOTION_ONE;
    if(t->flip_x) sx = -sx;
    if(t->flip_y) sy = -sy;
    if(out_x != NULL) *out_x = t->x + (int32_t)sx;
    if(out_y != NULL) *out_y = t->y + (int32_t)sy;
}

static inline qeaf_motion_rect_t qeaf_motion_apply_rect(
    qeaf_motion_rect_t rect, const qeaf_motion_transform_t *t)
{
    int32_t x0, y0, x1, y1;
    qeaf_motion_rect_t out;
    qeaf_motion_apply_point(t, rect.x, rect.y, &x0, &y0);
    qeaf_motion_apply_point(t, rect.x + rect.w, rect.y + rect.h, &x1, &y1);
    if(x1 < x0) { int32_t swap = x0; x0 = x1; x1 = swap; }
    if(y1 < y0) { int32_t swap = y0; y0 = y1; y1 = swap; }
    out.x = x0;
    out.y = y0;
    out.w = x1 - x0;
    out.h = y1 - y0;
    return out;
}

/* ---- clip: five tracks sampled together -------------------------------- */
static inline void qeaf_motion_clip_init(qeaf_motion_clip_t *clip,
                                         uint32_t duration_ms, int loop)
{
    if(clip == NULL) return;
    qeaf_motion_track_init(&clip->x, 0);
    qeaf_motion_track_init(&clip->y, 0);
    qeaf_motion_track_init(&clip->scale, QEAF_MOTION_ONE);
    qeaf_motion_track_init(&clip->rotate, 0);
    qeaf_motion_track_init(&clip->opacity, QEAF_MOTION_ONE);
    clip->duration_ms = duration_ms;
    clip->loop = loop ? 1u : 0u;
}

static inline qeaf_motion_transform_t qeaf_motion_clip_sample(
    const qeaf_motion_clip_t *clip, uint32_t time_ms)
{
    qeaf_motion_transform_t out = qeaf_motion_identity();
    if(clip == NULL) return out;
    uint32_t t = time_ms;
    if(clip->duration_ms > 0) {
        if(clip->loop) t %= clip->duration_ms;
        else if(t > clip->duration_ms) t = clip->duration_ms;
    }
    out.x = qeaf_motion_track_sample(&clip->x, t);
    out.y = qeaf_motion_track_sample(&clip->y, t);
    int32_t scale = qeaf_motion_track_sample(&clip->scale, t);
    out.scale_x = scale;
    out.scale_y = scale;
    out.rotate = qeaf_motion_track_sample(&clip->rotate, t);
    out.opacity = qeaf_motion_track_sample(&clip->opacity, t);
    return out;
}

/* ---- transitions ------------------------------------------------------- */
static inline uint32_t qeaf_motion_hash(uint32_t value);

typedef struct {
    int32_t offset_x, offset_y;
    int32_t scale;      /* Q16.16 */
    uint8_t opacity;    /* 0..255 */
    uint8_t blur;       /* 0..255, a weight for the renderer */
    uint8_t glitch;     /* 0..255 */
} qeaf_motion_transition_t;

static inline const char *qeaf_motion_transition_name(uint8_t kind)
{
    switch(kind) {
    case QEAF_MOTION_TR_PUSH: return "push";
    case QEAF_MOTION_TR_WHIP: return "whip-pan";
    case QEAF_MOTION_TR_PAGE: return "page-flip";
    case QEAF_MOTION_TR_GLITCH: return "glitch";
    case QEAF_MOTION_TR_ZOOM: return "zoom-blur";
    default: return "cross-dissolve";
    }
}

/* Parameter generator, not a shader: the renderer applies these. */
static inline void qeaf_motion_transition_sample(
    uint8_t kind, uint32_t progress, qeaf_motion_transition_t *out)
{
    if(out == NULL) return;
    if(progress > 256u) progress = 256u;
    out->offset_x = 0;
    out->offset_y = 0;
    out->scale = QEAF_MOTION_ONE;
    out->opacity = (uint8_t)(progress * 255u / 256u);
    out->blur = 0;
    out->glitch = 0;
    uint32_t eased = qeaf_motion_ease(QEAF_MOTION_EASE_OUT, progress);
    switch(kind) {
    case QEAF_MOTION_TR_PUSH:
        out->offset_x = (int32_t)((256u - eased) * 720u / 256u);
        out->opacity = 255;
        break;
    case QEAF_MOTION_TR_WHIP:
        out->offset_x = (int32_t)((256u - eased) * 900u / 256u);
        out->blur = (uint8_t)(256u - progress);
        out->opacity = 255;
        break;
    case QEAF_MOTION_TR_PAGE:
        out->scale = QEAF_MOTION_ONE -
                     (int32_t)((uint64_t)progress * QEAF_MOTION_ONE / 2u / 256u);
        out->offset_x = (int32_t)(progress * 360u / 256u);
        break;
    case QEAF_MOTION_TR_GLITCH: {
        uint32_t hash = qeaf_motion_hash(progress * 2654435761u);
        out->offset_x = (int32_t)(hash % 33u) - 16;
        out->glitch = (uint8_t)(progress > 200u ? 256u - progress : progress / 2u);
        break;
    }
    case QEAF_MOTION_TR_ZOOM:
        out->scale = QEAF_MOTION_ONE +
                     (int32_t)((uint64_t)progress * QEAF_MOTION_ONE / 4u / 256u);
        out->blur = (uint8_t)(progress / 4u);
        break;
    default:
        break;
    }
}

/* ---- text animation ---------------------------------------------------- */
static inline uint32_t qeaf_motion_typewriter(uint32_t length,
                                              uint32_t progress)
{
    if(length == 0 || progress == 0u) return 0;
    if(progress >= 256u) return length;
    return length * progress / 256u;
}

/* Phase 0..256 of character `index`; each character takes 128 progress units. */
static inline uint32_t qeaf_motion_char_phase(uint32_t index,
                                              uint32_t progress,
                                              uint32_t stagger)
{
    uint32_t start = index * stagger;
    if(progress <= start) return 0;
    uint32_t p = (progress - start) * 256u / 128u;
    return p > 256u ? 256u : p;
}

/* Current karaoke word and its 0..256 progress. */
static inline uint32_t qeaf_motion_karaoke_word(uint32_t progress,
                                                uint32_t words,
                                                uint32_t *word_progress)
{
    if(words == 0) {
        if(word_progress != NULL) *word_progress = 0;
        return 0;
    }
    if(progress > 256u) progress = 256u;
    uint32_t scaled = progress * words;
    uint32_t index = scaled / 256u;
    if(index >= words) index = words - 1;
    if(word_progress != NULL) *word_progress = scaled % 256u;
    return index;
}

/* ---- time: speed ramp, reverse, freeze ---------------------------------- */
typedef struct {
    uint32_t elapsed_ms;
    int64_t source_ms;
    uint32_t speed_start;   /* Q8, 256 = 1x */
    uint32_t speed_end;
    uint32_t ramp_ms;       /* 0 = constant speed_end */
    uint8_t reverse;
    uint8_t freeze;
    uint8_t paused;
} qeaf_motion_time_t;

static inline void qeaf_motion_time_init(qeaf_motion_time_t *time,
                                         uint32_t speed_start,
                                         uint32_t speed_end, uint32_t ramp_ms,
                                         int reverse)
{
    if(time == NULL) return;
    for(size_t i = 0; i < sizeof(*time); i++) ((uint8_t *)time)[i] = 0;
    time->speed_start = speed_start;
    time->speed_end = speed_end;
    time->ramp_ms = ramp_ms;
    time->reverse = reverse ? 1u : 0u;
}

static inline uint32_t qeaf_motion_speed_at(const qeaf_motion_time_t *time,
                                            uint32_t elapsed_ms)
{
    if(time == NULL) return 256;
    if(time->ramp_ms == 0 || elapsed_ms >= time->ramp_ms) return time->speed_end;
    int64_t delta = (int64_t)time->speed_end - time->speed_start;
    int64_t speed = time->speed_start + delta * elapsed_ms / time->ramp_ms;
    return speed < 0 ? 0 : (uint32_t)speed;
}

/* Advances clip time and integrates speed into media time. */
static inline int64_t qeaf_motion_time_step(qeaf_motion_time_t *time,
                                            uint32_t dt_ms)
{
    if(time == NULL) return 0;
    time->elapsed_ms += dt_ms;
    if(time->paused || time->freeze) return time->source_ms;
    uint32_t speed = qeaf_motion_speed_at(time, time->elapsed_ms);
    int64_t delta = (int64_t)speed * dt_ms / 256;
    if(time->reverse) time->source_ms -= delta;
    else time->source_ms += delta;
    if(time->source_ms < 0) time->source_ms = 0;
    return time->source_ms;
}

/* ---- motion tracking --------------------------------------------------- */
typedef struct {
    uint32_t time_ms;
    int32_t x, y;
} qeaf_motion_point_t;

typedef struct {
    qeaf_motion_point_t points[QEAF_MOTION_MAX_POINTS];
    int32_t count;
} qeaf_motion_path_t;

static inline void qeaf_motion_path_init(qeaf_motion_path_t *path)
{
    if(path != NULL) path->count = 0;
}

static inline int qeaf_motion_path_add(qeaf_motion_path_t *path,
                                       uint32_t time_ms, int32_t x, int32_t y)
{
    if(path == NULL) return -1;
    int32_t at = 0;
    while(at < path->count && path->points[at].time_ms < time_ms) at++;
    if(at < path->count && path->points[at].time_ms == time_ms) {
        path->points[at].x = x;
        path->points[at].y = y;
        return at;
    }
    if(path->count >= QEAF_MOTION_MAX_POINTS) return -1;
    for(int32_t i = path->count; i > at; i--) path->points[i] = path->points[i - 1];
    path->points[at].time_ms = time_ms;
    path->points[at].x = x;
    path->points[at].y = y;
    path->count++;
    return at;
}

static inline int qeaf_motion_path_sample(const qeaf_motion_path_t *path,
                                          uint32_t time_ms, int32_t *x,
                                          int32_t *y)
{
    if(path == NULL || path->count == 0) return -1;
    if(time_ms <= path->points[0].time_ms) {
        if(x != NULL) *x = path->points[0].x;
        if(y != NULL) *y = path->points[0].y;
        return 0;
    }
    if(time_ms >= path->points[path->count - 1].time_ms) {
        if(x != NULL) *x = path->points[path->count - 1].x;
        if(y != NULL) *y = path->points[path->count - 1].y;
        return 0;
    }
    for(int32_t i = 0; i + 1 < path->count; i++) {
        const qeaf_motion_point_t *a = &path->points[i];
        const qeaf_motion_point_t *b = &path->points[i + 1];
        if(time_ms < a->time_ms || time_ms > b->time_ms) continue;
        uint32_t span = b->time_ms - a->time_ms;
        uint32_t local = span == 0 ? 0u : (time_ms - a->time_ms) * 256u / span;
        if(x != NULL) *x = qeaf_motion_lerp(a->x, b->x, local);
        if(y != NULL) *y = qeaf_motion_lerp(a->y, b->y, local);
        return 0;
    }
    return -1;
}

/* Box filter over a window of `radius` neighbours, in place. */
static inline void qeaf_motion_path_smooth(qeaf_motion_path_t *path,
                                           int32_t radius)
{
    qeaf_motion_point_t copy[QEAF_MOTION_MAX_POINTS];
    if(path == NULL || path->count == 0 || radius < 0) return;
    for(int32_t i = 0; i < path->count; i++) copy[i] = path->points[i];
    for(int32_t i = 0; i < path->count; i++) {
        int32_t low = i - radius < 0 ? 0 : i - radius;
        int32_t high = i + radius >= path->count ? path->count - 1 : i + radius;
        int64_t sx = 0, sy = 0;
        for(int32_t j = low; j <= high; j++) {
            sx += copy[j].x;
            sy += copy[j].y;
        }
        int32_t n = high - low + 1;
        path->points[i].x = (int32_t)(sx / n);
        path->points[i].y = (int32_t)(sy / n);
    }
}

/* ---- camera shake and Ken Burns ---------------------------------------- */
static inline uint32_t qeaf_motion_hash(uint32_t value)
{
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    return value;
}

/* Deterministic shake at 30 Hz; `amount` is the current amplitude in pixels. */
static inline void qeaf_motion_shake(uint32_t time_ms, uint32_t seed,
                                    int32_t amount, int32_t *dx, int32_t *dy)
{
    if(amount < 0) amount = 0;
    uint32_t tick = time_ms / 33u;
    uint32_t hx = qeaf_motion_hash(seed + tick * 2654435761u);
    uint32_t hy = qeaf_motion_hash(hx + 0x9E3779B9u);
    int32_t ox = (int32_t)(hx % (uint32_t)(amount * 2 + 1)) - amount;
    int32_t oy = (int32_t)(hy % (uint32_t)(amount * 2 + 1)) - amount;
    if(dx != NULL) *dx = ox;
    if(dy != NULL) *dy = oy;
}

/* Slow zoom + pan over a still; progress 0..256. Scale is Q16.16. */
static inline void qeaf_motion_ken_burns(uint32_t progress, int32_t *scale,
                                         int32_t *x, int32_t *y)
{
    if(progress > 256u) progress = 256u;
    if(scale != NULL)
        *scale = QEAF_MOTION_ONE +
                 (int32_t)((uint64_t)progress * (QEAF_MOTION_ONE / 4u) / 256u);
    int32_t pan = (int32_t)(progress * 40u / 256u);
    if(x != NULL) *x = -pan;
    if(y != NULL) *y = -pan;
}

/* Weight 0..256 of the next frame, or -1 when the mode needs optical flow
 * analysis that this ABI cannot provide. */
static inline int32_t qeaf_motion_frame_blend(uint8_t mode, uint32_t progress)
{
    if(mode == QEAF_MOTION_BLEND_OPTICAL) return -1;
    if(mode != QEAF_MOTION_BLEND_FRAMES) return 0;
    if(progress > 256u) progress = 256u;
    return (int32_t)progress;
}

static inline const char *qeaf_motion_easing_name(uint8_t easing)
{
    switch(easing) {
    case QEAF_MOTION_EASE_IN: return "ease-in";
    case QEAF_MOTION_EASE_OUT: return "ease-out";
    case QEAF_MOTION_EASE_IN_OUT: return "ease-in-out";
    case QEAF_MOTION_SPRING: return "spring";
    case QEAF_MOTION_BEZIER: return "bezier";
    default: return "linear";
    }
}

#endif /* VQEAF_QEAF_MOTION_H */
