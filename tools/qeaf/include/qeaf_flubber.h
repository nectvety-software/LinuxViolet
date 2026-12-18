/* Animation presets and curves for the QEAF native API.
 *
 * Header-only C11 port of the Rust `flubber.rs` source in the same .vqe
 * package, itself a port of Flubber
 * (<https://github.com/Appolica/Flubber>, Apache-2.0):
 *
 *   - 41 animation presets and 31 curves (29 cubic-bezier, spring, linear);
 *   - a curve evaluator matching PathInterpolatorCompat (Newton solve of the
 *     cubic bezier) and SpringInterpolator
 *     (1 - e^(-damping*x*10) * cos(velocity*x*10));
 *   - a body (force, damping, velocity, start/end translation and scale,
 *     duration, delay, repeat count/mode) mirroring AnimationBody;
 *   - an animator with start/repeat/end/cancel events and a sampled
 *     transform instead of an Android View.
 *
 * Freestanding: no libc, no libm. cos/exp are polynomial approximations
 * (same maths as the Rust port). Lengths are dp scaled by body.density.
 */
#ifndef VQEAF_QEAF_FLUBBER_H
#define VQEAF_QEAF_FLUBBER_H

#include <stdint.h>

#define QEAF_FL_FRAME_COUNT 6
#define QEAF_FL_MAX_EVENTS 8

typedef enum {
    QEAF_FL_PRESET_SLIDE_LEFT = 0,
    QEAF_FL_PRESET_SLIDE_OUT_LEFT,
    QEAF_FL_PRESET_SLIDE_RIGHT,
    QEAF_FL_PRESET_SLIDE_OUT_RIGHT,
    QEAF_FL_PRESET_SLIDE_DOWN,
    QEAF_FL_PRESET_SLIDE_OUT_DOWN,
    QEAF_FL_PRESET_SLIDE_UP,
    QEAF_FL_PRESET_SLIDE_OUT_UP,
    QEAF_FL_PRESET_SQUEEZE_LEFT,
    QEAF_FL_PRESET_SQUEEZE_RIGHT,
    QEAF_FL_PRESET_SQUEEZE_DOWN,
    QEAF_FL_PRESET_SQUEEZE_UP,
    QEAF_FL_PRESET_FADE_IN,
    QEAF_FL_PRESET_FADE_OUT,
    QEAF_FL_PRESET_FADE_OUT_IN,
    QEAF_FL_PRESET_FADE_IN_LEFT,
    QEAF_FL_PRESET_FADE_OUT_LEFT,
    QEAF_FL_PRESET_FADE_IN_RIGHT,
    QEAF_FL_PRESET_FADE_OUT_RIGHT,
    QEAF_FL_PRESET_FADE_IN_DOWN,
    QEAF_FL_PRESET_FADE_OUT_DOWN,
    QEAF_FL_PRESET_FADE_IN_UP,
    QEAF_FL_PRESET_FADE_OUT_UP,
    QEAF_FL_PRESET_ZOOM_IN,
    QEAF_FL_PRESET_ZOOM_OUT,
    QEAF_FL_PRESET_FALL,
    QEAF_FL_PRESET_SHAKE,
    QEAF_FL_PRESET_POP,
    QEAF_FL_PRESET_FLIP_X,
    QEAF_FL_PRESET_FLIP_Y,
    QEAF_FL_PRESET_MORPH,
    QEAF_FL_PRESET_SQUEEZE,
    QEAF_FL_PRESET_FLASH,
    QEAF_FL_PRESET_WOBBLE,
    QEAF_FL_PRESET_SWING,
    QEAF_FL_PRESET_ALPHA,
    QEAF_FL_PRESET_ROTATION,
    QEAF_FL_PRESET_TRANSLATION_X,
    QEAF_FL_PRESET_TRANSLATION_Y,
    QEAF_FL_PRESET_SCALE_X,
    QEAF_FL_PRESET_SCALE_Y,
    QEAF_FL_PRESET_COUNT
} qeaf_fl_preset_t;

typedef enum {
    QEAF_FL_CURVE_BZR_EASE_IN = 0,
    QEAF_FL_CURVE_BZR_EASE_OUT,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT,
    QEAF_FL_CURVE_BZR_LINEAR,
    QEAF_FL_CURVE_BZR_SPRING,
    QEAF_FL_CURVE_BZR_EASE_IN_SINE,
    QEAF_FL_CURVE_BZR_EASE_OUT_SINE,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_SINE,
    QEAF_FL_CURVE_BZR_EASE_IN_QUAD,
    QEAF_FL_CURVE_BZR_EASE_OUT_QUAD,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_QUAD,
    QEAF_FL_CURVE_BZR_EASE_IN_CUBIC,
    QEAF_FL_CURVE_BZR_EASE_OUT_CUBIC,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_CUBIC,
    QEAF_FL_CURVE_BZR_EASE_IN_QUART,
    QEAF_FL_CURVE_BZR_EASE_OUT_QUART,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_QUART,
    QEAF_FL_CURVE_BZR_EASE_IN_QUINT,
    QEAF_FL_CURVE_BZR_EASE_OUT_QUINT,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_QUINT,
    QEAF_FL_CURVE_BZR_EASE_IN_EXPO,
    QEAF_FL_CURVE_BZR_EASE_OUT_EXPO,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_EXPO,
    QEAF_FL_CURVE_BZR_EASE_IN_CIRC,
    QEAF_FL_CURVE_BZR_EASE_OUT_CIRC,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_CIRC,
    QEAF_FL_CURVE_BZR_EASE_IN_BACK,
    QEAF_FL_CURVE_BZR_EASE_OUT_BACK,
    QEAF_FL_CURVE_BZR_EASE_IN_OUT_BACK,
    QEAF_FL_CURVE_SPRING,
    QEAF_FL_CURVE_LINEAR,
    QEAF_FL_CURVE_COUNT
} qeaf_fl_curve_t;

typedef enum {
    QEAF_FL_REPEAT_RESTART = 0,
    QEAF_FL_REPEAT_REVERSE
} qeaf_fl_repeat_mode_t;

typedef enum {
    QEAF_FL_EVENT_START = 0,
    QEAF_FL_EVENT_REPEAT,
    QEAF_FL_EVENT_END,
    QEAF_FL_EVENT_CANCEL
} qeaf_fl_event_t;

typedef enum {
    QEAF_FL_STATE_IDLE = 0,
    QEAF_FL_STATE_RUNNING,
    QEAF_FL_STATE_ENDED,
    QEAF_FL_STATE_CANCELLED
} qeaf_fl_state_t;

typedef struct {
    float alpha;
    float rotation;
    float rotation_x;
    float rotation_y;
    float translation_x;
    float translation_y;
    float scale_x;
    float scale_y;
} qeaf_fl_transform_t;

typedef struct {
    uint8_t preset;
    uint8_t curve;
    uint32_t duration_ms;
    uint32_t delay_ms;
    uint32_t repeat_count;
    uint8_t repeat_mode;
    float force;
    float damping;
    float velocity;
    float start_x, end_x;
    float start_y, end_y;
    float start_scale_x, end_scale_x;
    float start_scale_y, end_scale_y;
    float fall_distance;
    float density;
    uint8_t auto_start;
} qeaf_fl_body_t;

typedef struct {
    qeaf_fl_body_t body;
    uint32_t elapsed_ms;
    uint8_t state;
    uint8_t events[QEAF_FL_MAX_EVENTS];
    uint8_t event_head;
    uint8_t event_tail;
    uint32_t last_cycle;
} qeaf_fl_animator_t;

static const float qeaf_fl_fractions[QEAF_FL_FRAME_COUNT] = { 0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f };

/* ---------------------------------------------------------------- maths */

static inline float qeaf_fl_fabs(float x) { return x < 0.0f ? -x : x; }
static inline float qeaf_fl_min(float a, float b) { return a < b ? a : b; }
static inline float qeaf_fl_max(float a, float b) { return a > b ? a : b; }

static inline float qeaf_fl_lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

/* e^(-x) for x >= 0: Taylor series scaled by repeated squaring. */
static inline float qeaf_fl_exp_neg(float x)
{
    float u, term, sum, result;
    int n, i;
    if(x < 0.0f) x = 0.0f;
    u = x / 16.0f;
    term = 1.0f;
    sum = 1.0f;
    for(n = 1; n <= 6; n++) {
        term *= -u / (float)n;
        sum += term;
    }
    result = sum;
    for(i = 0; i < 4; i++) result *= result;
    return result;
}

/* cos(x) with range reduction and a Taylor series. */
static inline float qeaf_fl_cos(float x)
{
    const float two_pi = 6.2831855f;
    const float pi = 3.1415927f;
    float x2, term, sum;
    int n;
    x = x - (float)(int)(x / two_pi) * two_pi;
    if(x < 0.0f) x += two_pi;
    if(x > pi) x = two_pi - x;
    x2 = x * x;
    term = 1.0f;
    sum = 1.0f;
    for(n = 1; n <= 8; n++) {
        term *= -x2 / ((float)(2 * n) * (float)(2 * n - 1));
        sum += term;
    }
    return sum;
}

/* Cubic bezier with p0=0, p3=1. */
static inline float qeaf_fl_bezier_at(float t, float p1, float p2)
{
    float inv = 1.0f - t;
    return 3.0f * inv * inv * t * p1 + 3.0f * inv * t * t * p2 + t * t * t;
}

static inline float qeaf_fl_bezier_slope(float t, float p1, float p2)
{
    float inv = 1.0f - t;
    return 3.0f * inv * inv * p1 + 6.0f * inv * t * (p2 - p1) + 3.0f * t * t * (1.0f - p2);
}

/* PathInterpolatorCompat.create(x1, y1, x2, y2) evaluated at x. */
static inline float qeaf_fl_bezier(float x1, float y1, float x2, float y2, float x)
{
    float t;
    int i;
    if(x <= 0.0f) return 0.0f;
    if(x >= 1.0f) return 1.0f;
    t = x;
    for(i = 0; i < 8; i++) {
        float error = qeaf_fl_bezier_at(t, x1, x2) - x;
        float slope = qeaf_fl_bezier_slope(t, x1, x2);
        if(qeaf_fl_fabs(slope) < 1.0e-6f) break;
        t -= error / slope;
        t = qeaf_fl_min(qeaf_fl_max(t, 0.0f), 1.0f);
    }
    return qeaf_fl_bezier_at(t, y1, y2);
}

/* ---------------------------------------------------------------- curves */

/* Bezier control points for the 29 bezier curves (rows 0..28);
 * SPRING and LINEAR rows are unused. */
static const float qeaf_fl_curve_points[QEAF_FL_CURVE_COUNT][4] = {
    { 0.42f, 0.0f, 1.0f, 1.0f },
    { 0.0f, 0.0f, 0.58f, 1.0f },
    { 0.42f, 0.0f, 0.58f, 1.0f },
    { 0.0f, 0.0f, 1.0f, 1.0f },
    { 0.5f, 1.4333f, 1.0f, 1.0f },   /* BZR_SPRING uses force; see ease */
    { 0.47f, 0.0f, 0.745f, 0.715f },
    { 0.39f, 0.575f, 0.565f, 1.0f },
    { 0.445f, 0.05f, 0.55f, 0.95f },
    { 0.55f, 0.085f, 0.68f, 0.53f },
    { 0.25f, 0.46f, 0.45f, 0.94f },
    { 0.455f, 0.03f, 0.515f, 0.955f },
    { 0.55f, 0.055f, 0.675f, 0.19f },
    { 0.215f, 0.61f, 0.355f, 1.0f },
    { 0.645f, 0.045f, 0.355f, 1.0f },
    { 0.895f, 0.03f, 0.685f, 0.22f },
    { 0.165f, 0.84f, 0.44f, 1.0f },
    { 0.77f, 0.0f, 0.175f, 1.0f },
    { 0.755f, 0.05f, 0.855f, 0.06f },
    { 0.23f, 1.0f, 0.32f, 1.0f },
    { 0.86f, 0.0f, 0.07f, 1.0f },
    { 0.95f, 0.05f, 0.795f, 0.035f },
    { 0.19f, 1.0f, 0.22f, 1.0f },
    { 1.0f, 0.0f, 0.0f, 1.0f },
    { 0.6f, 0.04f, 0.98f, 0.335f },
    { 0.075f, 0.82f, 0.165f, 1.0f },
    { 0.785f, 0.135f, 0.15f, 0.86f },
    { 0.6f, -0.28f, 0.735f, 0.045f },
    { 0.175f, 0.885f, 0.32f, 1.275f },
    { 0.68f, -0.55f, 0.265f, 1.55f },
    { 0.0f, 0.0f, 0.0f, 0.0f },   /* SPRING */
    { 0.0f, 0.0f, 0.0f, 0.0f },   /* LINEAR */
};

static inline const char *qeaf_fl_curve_name(qeaf_fl_curve_t curve)
{
    static const char *names[QEAF_FL_CURVE_COUNT] = {
        "BZR_EASE_IN", "BZR_EASE_OUT", "BZR_EASE_IN_OUT", "BZR_LINEAR",
        "BZR_SPRING", "BZR_EASE_IN_SINE", "BZR_EASE_OUT_SINE",
        "BZR_EASE_IN_OUT_SINE", "BZR_EASE_IN_QUAD", "BZR_EASE_OUT_QUAD",
        "BZR_EASE_IN_OUT_QUAD", "BZR_EASE_IN_CUBIC", "BZR_EASE_OUT_CUBIC",
        "BZR_EASE_IN_OUT_CUBIC", "BZR_EASE_IN_QUART", "BZR_EASE_OUT_QUART",
        "BZR_EASE_IN_OUT_QUART", "BZR_EASE_IN_QUINT", "BZR_EASE_OUT_QUINT",
        "BZR_EASE_IN_OUT_QUINT", "BZR_EASE_IN_EXPO", "BZR_EASE_OUT_EXPO",
        "BZR_EASE_IN_OUT_EXPO", "BZR_EASE_IN_CIRC", "BZR_EASE_OUT_CIRC",
        "BZR_EASE_IN_OUT_CIRC", "BZR_EASE_IN_BACK", "BZR_EASE_OUT_BACK",
        "BZR_EASE_IN_OUT_BACK", "SPRING", "LINEAR",
    };
    return curve < QEAF_FL_CURVE_COUNT ? names[curve] : "";
}

/* Evaluates a curve at x in 0..=1 like Interpolator.getInterpolation. */
static inline float qeaf_fl_ease(qeaf_fl_curve_t curve, float x,
                                  float force, float damping, float velocity)
{
    if(curve < QEAF_FL_CURVE_SPRING) {
        const float *p = qeaf_fl_curve_points[curve];
        if(curve == QEAF_FL_CURVE_BZR_SPRING) {
            float control = 1.1f + force / 3.0f;
            return qeaf_fl_bezier(0.5f, control, 1.0f, 1.0f, x);
        }
        return qeaf_fl_bezier(p[0], p[1], p[2], p[3], x);
    }
    if(curve == QEAF_FL_CURVE_SPRING) {
        float normalized = qeaf_fl_exp_neg(damping * x * 10.0f) * qeaf_fl_cos(velocity * x * 10.0f);
        return 1.0f - normalized;
    }
    return x;
}

/* --------------------------------------------------------------- presets */

static inline const char *qeaf_fl_preset_name(qeaf_fl_preset_t preset)
{
    static const char *names[QEAF_FL_PRESET_COUNT] = {
        "SLIDE_LEFT", "SLIDE_OUT_LEFT", "SLIDE_RIGHT", "SLIDE_OUT_RIGHT",
        "SLIDE_DOWN", "SLIDE_OUT_DOWN", "SLIDE_UP", "SLIDE_OUT_UP",
        "SQUEEZE_LEFT", "SQUEEZE_RIGHT", "SQUEEZE_DOWN", "SQUEEZE_UP",
        "FADE_IN", "FADE_OUT", "FADE_OUT_IN", "FADE_IN_LEFT", "FADE_OUT_LEFT",
        "FADE_IN_RIGHT", "FADE_OUT_RIGHT", "FADE_IN_DOWN", "FADE_OUT_DOWN",
        "FADE_IN_UP", "FADE_OUT_UP", "ZOOM_IN", "ZOOM_OUT", "FALL", "SHAKE",
        "POP", "FLIP_X", "FLIP_Y", "MORPH", "SQUEEZE", "FLASH", "WOBBLE",
        "SWING", "ALPHA", "ROTATION", "TRANSLATION_X", "TRANSLATION_Y",
        "SCALE_X", "SCALE_Y",
    };
    return preset < QEAF_FL_PRESET_COUNT ? names[preset] : "";
}

static inline int qeaf_fl_streq_ci(const char *a, const char *b)
{
    while(*a != '\0' && *b != '\0') {
        char ca = *a, cb = *b;
        if(ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if(cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if(ca != cb) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static inline int qeaf_fl_preset_from_name(const char *name, qeaf_fl_preset_t *out)
{
    int i;
    for(i = 0; i < QEAF_FL_PRESET_COUNT; i++) {
        if(qeaf_fl_streq_ci(name, qeaf_fl_preset_name((qeaf_fl_preset_t)i))) {
            *out = (qeaf_fl_preset_t)i;
            return 1;
        }
    }
    return 0;
}

static inline int qeaf_fl_curve_from_name(const char *name, qeaf_fl_curve_t *out)
{
    int i;
    for(i = 0; i < QEAF_FL_CURVE_COUNT; i++) {
        if(qeaf_fl_streq_ci(name, qeaf_fl_curve_name((qeaf_fl_curve_t)i))) {
            *out = (qeaf_fl_curve_t)i;
            return 1;
        }
    }
    return 0;
}

/* The interpolator each provider defaults to. */
static inline qeaf_fl_curve_t qeaf_fl_preset_default_curve(qeaf_fl_preset_t preset)
{
    switch(preset) {
    case QEAF_FL_PRESET_ROTATION:
        return QEAF_FL_CURVE_LINEAR;
    case QEAF_FL_PRESET_SLIDE_LEFT: case QEAF_FL_PRESET_SLIDE_OUT_LEFT:
    case QEAF_FL_PRESET_SLIDE_RIGHT: case QEAF_FL_PRESET_SLIDE_OUT_RIGHT:
    case QEAF_FL_PRESET_SLIDE_DOWN: case QEAF_FL_PRESET_SLIDE_OUT_DOWN:
    case QEAF_FL_PRESET_SLIDE_UP: case QEAF_FL_PRESET_SLIDE_OUT_UP:
    case QEAF_FL_PRESET_SQUEEZE_LEFT: case QEAF_FL_PRESET_SQUEEZE_RIGHT:
    case QEAF_FL_PRESET_SQUEEZE_DOWN: case QEAF_FL_PRESET_SQUEEZE_UP:
    case QEAF_FL_PRESET_FADE_IN_LEFT: case QEAF_FL_PRESET_FADE_OUT_LEFT:
    case QEAF_FL_PRESET_FADE_IN_RIGHT: case QEAF_FL_PRESET_FADE_OUT_RIGHT:
    case QEAF_FL_PRESET_FADE_IN_DOWN: case QEAF_FL_PRESET_FADE_OUT_DOWN:
    case QEAF_FL_PRESET_FADE_IN_UP: case QEAF_FL_PRESET_FADE_OUT_UP:
        return QEAF_FL_CURVE_SPRING;
    default:
        return QEAF_FL_CURVE_BZR_EASE_IN;
    }
}

/* ------------------------------------------------------------------ body */

static inline void qeaf_fl_body_init(qeaf_fl_body_t *body, qeaf_fl_preset_t preset)
{
    body->preset = (uint8_t)preset;
    body->curve = (uint8_t)qeaf_fl_preset_default_curve(preset);
    body->duration_ms = 700;
    body->delay_ms = 0;
    body->repeat_count = 0;
    body->repeat_mode = QEAF_FL_REPEAT_RESTART;
    body->force = 1.0f;
    body->damping = 0.7f;
    body->velocity = 0.7f;
    body->start_x = 0.0f; body->end_x = 0.0f;
    body->start_y = 0.0f; body->end_y = 0.0f;
    body->start_scale_x = 1.0f; body->end_scale_x = 1.0f;
    body->start_scale_y = 1.0f; body->end_scale_y = 1.0f;
    body->fall_distance = 1000.0f;
    body->density = 1.0f;
    body->auto_start = 0;
}

static inline void qeaf_fl_body_set_curve(qeaf_fl_body_t *body, qeaf_fl_curve_t curve)
{
    body->curve = (uint8_t)curve;
}

static inline void qeaf_fl_body_set_duration(qeaf_fl_body_t *body, uint32_t ms)
{
    body->duration_ms = ms;
}

static inline void qeaf_fl_body_set_delay(qeaf_fl_body_t *body, uint32_t ms)
{
    body->delay_ms = ms;
}

static inline void qeaf_fl_body_set_repeat(qeaf_fl_body_t *body, uint32_t count,
                                            qeaf_fl_repeat_mode_t mode)
{
    body->repeat_count = count;
    body->repeat_mode = (uint8_t)mode;
}

static inline void qeaf_fl_body_set_force(qeaf_fl_body_t *body, float force)
{
    body->force = force;
}

static inline void qeaf_fl_body_set_damping(qeaf_fl_body_t *body, float damping)
{
    body->damping = damping;
}

static inline void qeaf_fl_body_set_velocity(qeaf_fl_body_t *body, float velocity)
{
    body->velocity = velocity;
}

static inline void qeaf_fl_body_set_translate_x(qeaf_fl_body_t *body, float start, float end)
{
    body->start_x = start;
    body->end_x = end;
}

static inline void qeaf_fl_body_set_translate_y(qeaf_fl_body_t *body, float start, float end)
{
    body->start_y = start;
    body->end_y = end;
}

static inline void qeaf_fl_body_set_scale_x(qeaf_fl_body_t *body, float start, float end)
{
    body->start_scale_x = start;
    body->end_scale_x = end;
}

static inline void qeaf_fl_body_set_scale_y(qeaf_fl_body_t *body, float start, float end)
{
    body->start_scale_y = start;
    body->end_scale_y = end;
}

static inline void qeaf_fl_body_set_density(qeaf_fl_body_t *body, float density)
{
    body->density = density;
}

static inline void qeaf_fl_body_set_fall_distance(qeaf_fl_body_t *body, float distance)
{
    body->fall_distance = distance;
}

/* Repeat count/mode actually used (FadeOutIn and Flash override them). */
static inline void qeaf_fl_body_effective_repeat(const qeaf_fl_body_t *body,
                                                   uint32_t *count, uint8_t *mode)
{
    if(body->preset == QEAF_FL_PRESET_FADE_OUT_IN) {
        *count = body->repeat_count * 2 + 1;
        *mode = QEAF_FL_REPEAT_REVERSE;
    } else if(body->preset == QEAF_FL_PRESET_FLASH) {
        *count = body->repeat_count == 0 ? 3 : body->repeat_count * 3;
        *mode = QEAF_FL_REPEAT_REVERSE;
    } else {
        *count = body->repeat_count;
        *mode = body->repeat_mode;
    }
}

/* ------------------------------------------------------------- transform */

static inline qeaf_fl_transform_t qeaf_fl_transform_identity(void)
{
    qeaf_fl_transform_t out;
    out.alpha = 1.0f;
    out.rotation = 0.0f;
    out.rotation_x = 0.0f;
    out.rotation_y = 0.0f;
    out.translation_x = 0.0f;
    out.translation_y = 0.0f;
    out.scale_x = 1.0f;
    out.scale_y = 1.0f;
    return out;
}

/* Linear interpolation between six key values. */
static inline float qeaf_fl_keyframe(const float *values, float t)
{
    int i = 0;
    float span, local;
    if(t < 0.0f) t = 0.0f;
    if(t > 1.0f) t = 1.0f;
    while(i + 1 < QEAF_FL_FRAME_COUNT && t > qeaf_fl_fractions[i + 1]) i++;
    if(i + 1 >= QEAF_FL_FRAME_COUNT) return values[QEAF_FL_FRAME_COUNT - 1];
    span = qeaf_fl_fractions[i + 1] - qeaf_fl_fractions[i];
    local = span > 0.0f ? (t - qeaf_fl_fractions[i]) / span : 0.0f;
    return qeaf_fl_lerp(values[i], values[i + 1], local);
}

#define QEAF_FL_DEG 57.2957795f

/* Samples a preset at eased fraction t (0..=1). */
static inline qeaf_fl_transform_t qeaf_fl_sample(qeaf_fl_preset_t preset,
                                                 const qeaf_fl_body_t *body,
                                                 float t)
{
    qeaf_fl_transform_t out = qeaf_fl_transform_identity();
    float force = body->force;
    float density = body->density;
    if(t < 0.0f) t = 0.0f;
    if(t > 1.0f) t = 1.0f;
    switch(preset) {
    case QEAF_FL_PRESET_SLIDE_LEFT:
        out.translation_x = qeaf_fl_lerp(800.0f * density, 0.0f, t); break;
    case QEAF_FL_PRESET_SLIDE_OUT_LEFT:
        out.translation_x = qeaf_fl_lerp(0.0f, -800.0f * density, t); break;
    case QEAF_FL_PRESET_SLIDE_RIGHT:
        out.translation_x = qeaf_fl_lerp(-800.0f * density, 0.0f, t); break;
    case QEAF_FL_PRESET_SLIDE_OUT_RIGHT:
        out.translation_x = qeaf_fl_lerp(0.0f, 800.0f * density, t); break;
    case QEAF_FL_PRESET_SLIDE_DOWN:
        out.translation_y = qeaf_fl_lerp(-800.0f * density, 0.0f, t); break;
    case QEAF_FL_PRESET_SLIDE_OUT_DOWN:
        out.translation_y = qeaf_fl_lerp(0.0f, 800.0f * density, t); break;
    case QEAF_FL_PRESET_SLIDE_UP:
        out.translation_y = qeaf_fl_lerp(800.0f * density, 0.0f, t); break;
    case QEAF_FL_PRESET_SLIDE_OUT_UP:
        out.translation_y = qeaf_fl_lerp(0.0f, -800.0f * density, t); break;
    case QEAF_FL_PRESET_SQUEEZE_LEFT:
        out.translation_x = qeaf_fl_lerp(800.0f * density, 0.0f, t);
        out.scale_x = qeaf_fl_lerp(3.0f * force, 1.0f, t); break;
    case QEAF_FL_PRESET_SQUEEZE_RIGHT:
        out.translation_x = qeaf_fl_lerp(-800.0f * density, 0.0f, t);
        out.scale_x = qeaf_fl_lerp(3.0f * force, 1.0f, t); break;
    case QEAF_FL_PRESET_SQUEEZE_DOWN:
        out.translation_y = qeaf_fl_lerp(-800.0f * density, 0.0f, t);
        out.scale_y = qeaf_fl_lerp(3.0f * force, 1.0f, t); break;
    case QEAF_FL_PRESET_SQUEEZE_UP:
        out.translation_y = qeaf_fl_lerp(800.0f * density, 0.0f, t);
        out.scale_y = qeaf_fl_lerp(3.0f * force, 1.0f, t); break;
    case QEAF_FL_PRESET_FADE_IN:
        out.alpha = t; break;
    case QEAF_FL_PRESET_FADE_OUT:
    case QEAF_FL_PRESET_FADE_OUT_IN:
    case QEAF_FL_PRESET_FLASH:
        out.alpha = 1.0f - t; break;
    case QEAF_FL_PRESET_FADE_IN_LEFT:
        out.alpha = t;
        out.translation_x = qeaf_fl_lerp(300.0f * density * force, 0.0f, t); break;
    case QEAF_FL_PRESET_FADE_OUT_LEFT:
        out.alpha = 1.0f - t;
        out.translation_x = qeaf_fl_lerp(0.0f, -300.0f * density * force, t); break;
    case QEAF_FL_PRESET_FADE_IN_RIGHT:
        out.alpha = t;
        out.translation_x = qeaf_fl_lerp(-300.0f * density * force, 0.0f, t); break;
    case QEAF_FL_PRESET_FADE_OUT_RIGHT:
        out.alpha = 1.0f - t;
        out.translation_x = qeaf_fl_lerp(0.0f, 300.0f * density * force, t); break;
    case QEAF_FL_PRESET_FADE_IN_DOWN:
        out.alpha = t;
        out.translation_y = qeaf_fl_lerp(-300.0f * density * force, 0.0f, t); break;
    case QEAF_FL_PRESET_FADE_OUT_DOWN:
        out.alpha = 1.0f - t;
        out.translation_y = qeaf_fl_lerp(0.0f, 300.0f * density * force, t); break;
    case QEAF_FL_PRESET_FADE_IN_UP:
        out.alpha = t;
        out.translation_y = qeaf_fl_lerp(300.0f * density * force, 0.0f, t); break;
    case QEAF_FL_PRESET_FADE_OUT_UP:
        out.alpha = 1.0f - t;
        out.translation_y = qeaf_fl_lerp(0.0f, -300.0f * density * force, t); break;
    case QEAF_FL_PRESET_ZOOM_IN:
        out.alpha = t;
        out.scale_x = qeaf_fl_lerp(2.0f * force, 1.0f, t);
        out.scale_y = out.scale_x; break;
    case QEAF_FL_PRESET_ZOOM_OUT:
        out.alpha = 1.0f - t;
        out.scale_x = qeaf_fl_lerp(1.0f, 2.0f * force, t);
        out.scale_y = out.scale_x; break;
    case QEAF_FL_PRESET_FALL:
        out.translation_y = qeaf_fl_lerp(0.0f, body->fall_distance * force, t);
        out.rotation = qeaf_fl_lerp(0.0f, 15.0f, t); break;
    case QEAF_FL_PRESET_SHAKE: {
        static const float shake[6] = { 0.0f, 30.0f, -30.0f, 30.0f, 0.0f, 0.0f };
        out.translation_x = qeaf_fl_keyframe(shake, t); break;
    }
    case QEAF_FL_PRESET_POP: {
        const float pop[6] = { 0.0f, 0.2f * force, -0.2f * force, 0.2f * force, 0.0f, 0.0f };
        float value = qeaf_fl_keyframe(pop, t);
        out.scale_x = 1.0f + value;
        out.scale_y = 1.0f + value; break;
    }
    case QEAF_FL_PRESET_FLIP_X:
        out.rotation_x = 180.0f * t; break;
    case QEAF_FL_PRESET_FLIP_Y:
        out.rotation_y = 180.0f * t; break;
    case QEAF_FL_PRESET_MORPH: {
        const float x[6] = { 1.0f, 1.3f * force, 0.7f, 1.3f * force, 1.0f, 1.0f };
        const float y[6] = { 1.0f, 0.7f, 1.3f * force, 0.7f, 1.0f, 1.0f };
        out.scale_x = qeaf_fl_keyframe(x, t);
        out.scale_y = qeaf_fl_keyframe(y, t); break;
    }
    case QEAF_FL_PRESET_SQUEEZE: {
        const float x[6] = { 1.0f, 1.5f * force, 0.5f, 1.5f * force, 1.0f, 1.0f };
        const float y[6] = { 1.0f, 0.5f, 1.0f, 0.5f, 1.0f, 1.0f };
        out.scale_x = qeaf_fl_keyframe(x, t);
        out.scale_y = qeaf_fl_keyframe(y, t); break;
    }
    case QEAF_FL_PRESET_WOBBLE: {
        const float rot[6] = { 0.0f, 0.3f, -0.3f, 0.3f, 0.0f, 0.0f };
        const float shake[6] = { 0.0f, 30.0f, -30.0f, 30.0f, 0.0f, 0.0f };
        out.rotation = qeaf_fl_keyframe(rot, t) * force * QEAF_FL_DEG;
        out.translation_x = qeaf_fl_keyframe(shake, t); break;
    }
    case QEAF_FL_PRESET_SWING:
    case QEAF_FL_PRESET_ROTATION: {
        const float rot[6] = { 0.0f, 0.3f, -0.3f, 0.3f, 0.0f, 0.0f };
        out.rotation = qeaf_fl_keyframe(rot, t) * force * QEAF_FL_DEG; break;
    }
    case QEAF_FL_PRESET_ALPHA:
        out.alpha = t; break;
    case QEAF_FL_PRESET_TRANSLATION_X:
        out.translation_x = qeaf_fl_lerp(body->start_x, body->end_x, t); break;
    case QEAF_FL_PRESET_TRANSLATION_Y:
        out.translation_y = qeaf_fl_lerp(body->start_y, body->end_y, t); break;
    case QEAF_FL_PRESET_SCALE_X:
        out.scale_x = qeaf_fl_lerp(body->start_scale_x, body->end_scale_x, t); break;
    case QEAF_FL_PRESET_SCALE_Y:
        out.scale_y = qeaf_fl_lerp(body->start_scale_y, body->end_scale_y, t); break;
    default:
        break;
    }
    return out;
}

/* -------------------------------------------------------------- animator */

static inline void qeaf_fl_push(qeaf_fl_animator_t *animator, qeaf_fl_event_t event)
{
    uint8_t next = (uint8_t)((animator->event_head + 1) % QEAF_FL_MAX_EVENTS);
    if(next == animator->event_tail)
        animator->event_tail = (uint8_t)((animator->event_tail + 1) % QEAF_FL_MAX_EVENTS);
    animator->events[animator->event_head] = (uint8_t)event;
    animator->event_head = next;
}

static inline int qeaf_fl_next_event(qeaf_fl_animator_t *animator, qeaf_fl_event_t *out)
{
    if(animator->event_tail == animator->event_head) return 0;
    *out = (qeaf_fl_event_t)animator->events[animator->event_tail];
    animator->event_tail = (uint8_t)((animator->event_tail + 1) % QEAF_FL_MAX_EVENTS);
    return 1;
}

static inline void qeaf_fl_animator_init(qeaf_fl_animator_t *animator, const qeaf_fl_body_t *body)
{
    uint8_t i;
    animator->body = *body;
    animator->elapsed_ms = 0;
    animator->state = QEAF_FL_STATE_IDLE;
    for(i = 0; i < QEAF_FL_MAX_EVENTS; i++) animator->events[i] = 0xFF;
    animator->event_head = 0;
    animator->event_tail = 0;
    animator->last_cycle = 0;
}

static inline uint32_t qeaf_fl_total_ms(const qeaf_fl_animator_t *animator)
{
    uint32_t count;
    uint8_t mode;
    uint32_t duration = animator->body.duration_ms > 0 ? animator->body.duration_ms : 1;
    qeaf_fl_body_effective_repeat(&animator->body, &count, &mode);
    return duration * (count + 1);
}

/* Starts the animation (Animator.start()). */
static inline void qeaf_fl_start(qeaf_fl_animator_t *animator)
{
    if(animator->state == QEAF_FL_STATE_RUNNING) return;
    animator->elapsed_ms = 0;
    animator->last_cycle = 0;
    animator->state = QEAF_FL_STATE_RUNNING;
    qeaf_fl_push(animator, QEAF_FL_EVENT_START);
}

/* Cancels a running animation (Animator.cancel()). */
static inline void qeaf_fl_cancel(qeaf_fl_animator_t *animator)
{
    if(animator->state == QEAF_FL_STATE_RUNNING) {
        animator->state = QEAF_FL_STATE_CANCELLED;
        qeaf_fl_push(animator, QEAF_FL_EVENT_CANCEL);
    }
}

/* Current raw fraction 0..=1 within the timeline. */
static inline float qeaf_fl_fraction(const qeaf_fl_animator_t *animator)
{
    uint32_t duration = animator->body.duration_ms > 0 ? animator->body.duration_ms : 1;
    uint32_t elapsed = animator->elapsed_ms > animator->body.delay_ms
                           ? animator->elapsed_ms - animator->body.delay_ms : 0;
    uint32_t count;
    uint8_t mode;
    uint32_t total = qeaf_fl_total_ms(animator);
    uint32_t cycle, within;
    qeaf_fl_body_effective_repeat(&animator->body, &count, &mode);
    if(elapsed >= total)
        return (mode == QEAF_FL_REPEAT_REVERSE && (count + 1) % 2 == 0) ? 0.0f : 1.0f;
    cycle = elapsed / duration;
    within = elapsed % duration;
    if(mode == QEAF_FL_REPEAT_REVERSE && cycle % 2 == 1)
        return 1.0f - (float)within / (float)duration;
    return (float)within / (float)duration;
}

/* The interpolated transform at the current time. */
static inline qeaf_fl_transform_t qeaf_fl_value(const qeaf_fl_animator_t *animator)
{
    float raw = qeaf_fl_fraction(animator);
    float eased = qeaf_fl_ease((qeaf_fl_curve_t)animator->body.curve, raw,
                                animator->body.force, animator->body.damping,
                                animator->body.velocity);
    return qeaf_fl_sample((qeaf_fl_preset_t)animator->body.preset, &animator->body, eased);
}

/* Advances the timeline by dt_ms and returns the new value. */
static inline qeaf_fl_transform_t qeaf_fl_advance(qeaf_fl_animator_t *animator, uint32_t dt_ms)
{
    uint32_t duration, total, elapsed, cycle;
    if(animator->state != QEAF_FL_STATE_RUNNING) return qeaf_fl_value(animator);
    duration = animator->body.duration_ms > 0 ? animator->body.duration_ms : 1;
    total = qeaf_fl_total_ms(animator);
    animator->elapsed_ms = animator->elapsed_ms > 0xFFFFFFFFu - dt_ms
                               ? 0xFFFFFFFFu : animator->elapsed_ms + dt_ms;
    elapsed = animator->elapsed_ms > animator->body.delay_ms
                  ? animator->elapsed_ms - animator->body.delay_ms : 0;
    cycle = elapsed / duration;
    /* Repeats fire at the boundaries between cycles only: the last
     * boundary ends the animation (End), it does not repeat. */
    {
        uint32_t count;
        uint8_t mode;
        uint32_t limit;
        qeaf_fl_body_effective_repeat(&animator->body, &count, &mode);
        limit = cycle < count ? cycle : count;
        if(count > 0 || elapsed > 0) {
            while(animator->last_cycle < limit) {
                animator->last_cycle++;
                qeaf_fl_push(animator, QEAF_FL_EVENT_REPEAT);
            }
        }
    }
    if(elapsed >= total) {
        animator->state = QEAF_FL_STATE_ENDED;
        qeaf_fl_push(animator, QEAF_FL_EVENT_END);
    }
    return qeaf_fl_value(animator);
}

#endif /* VQEAF_QEAF_FLUBBER_H */
