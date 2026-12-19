/* qeaf_moments.h - UI micro-interaction animation engine.
 *
 * Ported from the concepts of the "UI Moments" collection
 * (github.com/guanno-ai/ui-moments, Episode 11 - 36 interactions): orbit pairs,
 * switches, likes, play/pause, checkboxes, dash rings, send, segmented, bookmark,
 * search, submit, menu, copy, slider, dark mode, wire cube, cart, follow,
 * pendulum, download, twist lines, favourite, dot ring, mute, stepper, page dots,
 * star trace, notify, refresh, lock, dot grid, add, constellation, pin, thumbs
 * up and square trace.
 *
 * WHAT THIS IS: the animation maths and a preset catalogue, not 36 painters.
 * It gives an app integer easing, a fixed-point spring, a looping/ping-pong
 * tween timeline, stagger delays and one phase value per preset so a renderer
 * can draw whichever shapes it wants.
 *
 * Header-only C11, freestanding: no libc, no allocation, no float.
 */
#ifndef VQEAF_QEAF_MOMENTS_H
#define VQEAF_QEAF_MOMENTS_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_MOMENT_ONE 256
#define QEAF_MOMENT_PRESET_COUNT 36

/* ---- easing ----------------------------------------------------------------- */
#define QEAF_EASE_LINEAR 0u
#define QEAF_EASE_OUT_QUAD 1u
#define QEAF_EASE_IN_OUT_QUAD 2u
#define QEAF_EASE_OUT_CUBIC 3u
#define QEAF_EASE_IN_OUT_CUBIC 4u
#define QEAF_EASE_OUT_BACK 5u
#define QEAF_EASE_OUT_SINE 6u
#define QEAF_EASE_IN_OUT_SINE 7u
#define QEAF_EASE_COUNT 8u

/* ---- preset kinds ----------------------------------------------------------- */
#define QEAF_MOMENT_TOGGLE 0u
#define QEAF_MOMENT_MOMENTARY 1u
#define QEAF_MOMENT_LOOP 2u

typedef struct {
    const char *name;
    uint16_t duration_ms;
    uint8_t easing;
    uint8_t loop;
    uint8_t ping_pong;
    uint8_t kind;
} qeaf_moment_preset_t;

/* ---- spring ----------------------------------------------------------------- */
typedef struct {
    int32_t value;      /* Q8 */
    int32_t velocity;   /* Q8 per second */
    int32_t target;     /* Q8 */
    uint16_t stiffness;
    uint16_t damping;   /* 0..1000 */
} qeaf_moment_spring_t;

/* ---- tween timeline --------------------------------------------------------- */
typedef struct {
    uint32_t duration_ms;
    uint32_t delay_ms;
    uint32_t elapsed_ms;
    uint8_t easing;
    uint8_t loop;
    uint8_t ping_pong;
    uint8_t done;
} qeaf_moment_tween_t;

/* ---- integer easing --------------------------------------------------------- */
/* Quarter sine, 0..256 in, 0..256 out, parabola approximation (no libm). */
static inline uint32_t qeaf_moment_sin_quarter(uint32_t p)
{
    if(p > 256u) p = 256u;
    uint32_t half = p / 2u;
    return 4u * half * (256u - half) / 256u;
}

static inline uint32_t qeaf_moment_ease(uint8_t easing, uint32_t t)
{
    if(t > 256u) t = 256u;
    switch(easing) {
    case QEAF_EASE_OUT_QUAD: {
        uint32_t inv = 256u - t;
        return 256u - inv * inv / 256u;
    }
    case QEAF_EASE_IN_OUT_QUAD:
        if(t < 128u) return 2u * t * t / 256u;
        {
            uint32_t inv = 256u - t;
            return 256u - 2u * inv * inv / 256u;
        }
    case QEAF_EASE_OUT_CUBIC: {
        uint32_t inv = 256u - t;
        return 256u - inv * inv * inv / 65536u;
    }
    case QEAF_EASE_IN_OUT_CUBIC:
        if(t < 128u) return 4u * t * t * t / 65536u;
        {
            uint32_t inv = 256u - t;
            return 256u - 4u * inv * inv * inv / 65536u;
        }
    case QEAF_EASE_OUT_BACK: {
        int32_t u = (int32_t)t - 256;
        int32_t c1 = 435;
        int32_t c3 = 691;
        int32_t value = 256 + (u * u * ((c3 * u) / 256 + c1)) / 65536;
        return (uint32_t)value;
    }
    case QEAF_EASE_OUT_SINE:
        return qeaf_moment_sin_quarter(t);
    case QEAF_EASE_IN_OUT_SINE:
        if(t < 128u)
            return (256u - qeaf_moment_sin_quarter(256u - 2u * t)) / 2u;
        return (256u + qeaf_moment_sin_quarter(2u * t - 256u)) / 2u;
    default:
        return t;
    }
}

/* ---- spring integrator ------------------------------------------------------ */
static inline void qeaf_moment_spring_init(qeaf_moment_spring_t *spring,
                                           int32_t value, uint16_t stiffness,
                                           uint16_t damping)
{
    if(spring == NULL) return;
    spring->value = value;
    spring->velocity = 0;
    spring->target = value;
    spring->stiffness = stiffness;
    spring->damping = damping;
}

static inline void qeaf_moment_spring_target(qeaf_moment_spring_t *spring,
                                             int32_t target)
{
    if(spring != NULL) spring->target = target;
}

/* Semi-implicit Euler with integer damping; dt is clamped to 50 ms so a long
 * frame cannot explode the integrator. */
static inline int32_t qeaf_moment_spring_step(qeaf_moment_spring_t *spring,
                                              uint32_t dt_ms)
{
    if(spring == NULL) return 0;
    if(dt_ms > 50u) dt_ms = 50u;
    int32_t force = (spring->target - spring->value) * (int32_t)spring->stiffness;
    spring->velocity += force * (int32_t)dt_ms / 1000;
    int32_t damp = 1000 - (int32_t)spring->damping * (int32_t)dt_ms / 1000;
    if(damp < 0) damp = 0;
    spring->velocity = spring->velocity * damp / 1000;
    spring->value += spring->velocity * (int32_t)dt_ms / 1000;
    return spring->value;
}

/* ---- tween timeline --------------------------------------------------------- */
static inline void qeaf_moment_tween_init(qeaf_moment_tween_t *tween,
                                          uint32_t duration_ms,
                                          uint32_t delay_ms, uint8_t easing,
                                          int loop, int ping_pong)
{
    if(tween == NULL) return;
    tween->duration_ms = duration_ms == 0 ? 1 : duration_ms;
    tween->delay_ms = delay_ms;
    tween->elapsed_ms = 0;
    tween->easing = easing;
    tween->loop = loop ? 1u : 0u;
    tween->ping_pong = ping_pong ? 1u : 0u;
    tween->done = 0;
}

static inline uint32_t qeaf_moment_tween_phase(const qeaf_moment_tween_t *tween)
{
    uint32_t t;
    if(tween == NULL || tween->duration_ms == 0) return 0;
    t = tween->elapsed_ms;
    if(tween->ping_pong) {
        uint32_t span = tween->duration_ms * 2u;
        t %= span;
        if(t >= tween->duration_ms) t = span - t;
    } else if(t > tween->duration_ms) {
        t = tween->duration_ms;
    }
    return t * 256u / tween->duration_ms;
}

static inline uint32_t qeaf_moment_tween_value(const qeaf_moment_tween_t *tween)
{
    uint32_t phase = qeaf_moment_tween_phase(tween);
    return tween == NULL ? phase : qeaf_moment_ease(tween->easing, phase);
}

/* Advances; returns the eased value 0..256. */
static inline uint32_t qeaf_moment_tween_step(qeaf_moment_tween_t *tween,
                                              uint32_t dt_ms)
{
    if(tween == NULL) return 0;
    if(tween->done) return qeaf_moment_tween_value(tween);
    if(tween->delay_ms > 0) {
        if(dt_ms < tween->delay_ms) {
            tween->delay_ms -= dt_ms;
            return 0;
        }
        dt_ms -= tween->delay_ms;
        tween->delay_ms = 0;
    }
    tween->elapsed_ms += dt_ms;
    uint32_t span = tween->ping_pong ? tween->duration_ms * 2u
                                    : tween->duration_ms;
    if(tween->loop) {
        tween->elapsed_ms %= span;
    } else if(tween->elapsed_ms >= span) {
        tween->elapsed_ms = span;
        tween->done = 1;
    }
    return qeaf_moment_tween_value(tween);
}

/* Delay for the n-th item of a staggered list. */
static inline uint32_t qeaf_moment_stagger(uint32_t index, uint32_t step_ms)
{
    return index * step_ms;
}

/* ---- preset catalogue ------------------------------------------------------- */
static const qeaf_moment_preset_t qeaf_moment_presets[QEAF_MOMENT_PRESET_COUNT] = {
    { "Orbit Pair",    2400, QEAF_EASE_LINEAR,       1, 0, QEAF_MOMENT_LOOP },
    { "Switch",         320, QEAF_EASE_OUT_CUBIC,    0, 0, QEAF_MOMENT_TOGGLE },
    { "Like",           520, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_MOMENTARY },
    { "Play/Pause",     320, QEAF_EASE_IN_OUT_QUAD,  0, 0, QEAF_MOMENT_TOGGLE },
    { "Checkbox",       260, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_TOGGLE },
    { "Dash Ring",     1200, QEAF_EASE_LINEAR,       1, 0, QEAF_MOMENT_LOOP },
    { "Send",           520, QEAF_EASE_OUT_CUBIC,    0, 0, QEAF_MOMENT_MOMENTARY },
    { "Segmented",      260, QEAF_EASE_OUT_QUAD,     0, 0, QEAF_MOMENT_TOGGLE },
    { "Bookmark",       300, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_TOGGLE },
    { "Search",         400, QEAF_EASE_OUT_QUAD,     0, 0, QEAF_MOMENT_MOMENTARY },
    { "Submit",         700, QEAF_EASE_IN_OUT_CUBIC, 0, 0, QEAF_MOMENT_MOMENTARY },
    { "Menu",           300, QEAF_EASE_IN_OUT_QUAD,  0, 0, QEAF_MOMENT_TOGGLE },
    { "Copy",           420, QEAF_EASE_OUT_QUAD,     0, 0, QEAF_MOMENT_MOMENTARY },
    { "Slider",        1600, QEAF_EASE_IN_OUT_SINE,  1, 1, QEAF_MOMENT_LOOP },
    { "Dark Mode",      420, QEAF_EASE_IN_OUT_CUBIC, 0, 0, QEAF_MOMENT_TOGGLE },
    { "Wire Cube",     2600, QEAF_EASE_LINEAR,       1, 0, QEAF_MOMENT_LOOP },
    { "Add to Cart",    520, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_MOMENTARY },
    { "Follow",         360, QEAF_EASE_OUT_CUBIC,    0, 0, QEAF_MOMENT_TOGGLE },
    { "Pendulum",      1400, QEAF_EASE_IN_OUT_SINE,  1, 1, QEAF_MOMENT_LOOP },
    { "Download",       800, QEAF_EASE_OUT_CUBIC,    0, 0, QEAF_MOMENT_MOMENTARY },
    { "Twist Lines",   1100, QEAF_EASE_IN_OUT_QUAD,  1, 0, QEAF_MOMENT_LOOP },
    { "Favorite",       360, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_TOGGLE },
    { "Dot Ring",      1600, QEAF_EASE_LINEAR,       1, 0, QEAF_MOMENT_LOOP },
    { "Mute",           300, QEAF_EASE_OUT_QUAD,     0, 0, QEAF_MOMENT_TOGGLE },
    { "Stepper",        180, QEAF_EASE_OUT_QUAD,     0, 0, QEAF_MOMENT_MOMENTARY },
    { "Page Dots",     1800, QEAF_EASE_OUT_CUBIC,    1, 0, QEAF_MOMENT_LOOP },
    { "Star Trace",    1300, QEAF_EASE_IN_OUT_QUAD,  1, 0, QEAF_MOMENT_LOOP },
    { "Notify",         600, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_MOMENTARY },
    { "Refresh",        900, QEAF_EASE_LINEAR,       1, 0, QEAF_MOMENT_LOOP },
    { "Lock",           320, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_TOGGLE },
    { "Dot Grid",      1500, QEAF_EASE_OUT_QUAD,     1, 0, QEAF_MOMENT_LOOP },
    { "Add",            300, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_TOGGLE },
    { "Constellation", 2200, QEAF_EASE_IN_OUT_SINE,  1, 0, QEAF_MOMENT_LOOP },
    { "Pin",            360, QEAF_EASE_OUT_CUBIC,    0, 0, QEAF_MOMENT_MOMENTARY },
    { "Thumbs Up",      500, QEAF_EASE_OUT_BACK,     0, 0, QEAF_MOMENT_MOMENTARY },
    { "Square Trace",  1200, QEAF_EASE_IN_OUT_QUAD,  1, 0, QEAF_MOMENT_LOOP },
};

static inline int32_t qeaf_moment_count(void)
{
    return QEAF_MOMENT_PRESET_COUNT;
}

static inline const qeaf_moment_preset_t *qeaf_moment_preset(uint8_t index)
{
    if(index >= QEAF_MOMENT_PRESET_COUNT) return NULL;
    return &qeaf_moment_presets[index];
}

static inline const char *qeaf_moment_name(uint8_t index)
{
    const qeaf_moment_preset_t *preset = qeaf_moment_preset(index);
    return preset != NULL ? preset->name : "unknown";
}

static inline uint16_t qeaf_moment_duration(uint8_t index)
{
    const qeaf_moment_preset_t *preset = qeaf_moment_preset(index);
    return preset != NULL ? preset->duration_ms : 0;
}

static inline int qeaf_moment_is_loop(uint8_t index)
{
    const qeaf_moment_preset_t *preset = qeaf_moment_preset(index);
    return preset != NULL && preset->loop != 0u;
}

static inline const char *qeaf_moment_easing_name(uint8_t easing)
{
    switch(easing) {
    case QEAF_EASE_OUT_QUAD: return "out-quad";
    case QEAF_EASE_IN_OUT_QUAD: return "in-out-quad";
    case QEAF_EASE_OUT_CUBIC: return "out-cubic";
    case QEAF_EASE_IN_OUT_CUBIC: return "in-out-cubic";
    case QEAF_EASE_OUT_BACK: return "out-back";
    case QEAF_EASE_OUT_SINE: return "out-sine";
    case QEAF_EASE_IN_OUT_SINE: return "in-out-sine";
    default: return "linear";
    }
}

static inline const char *qeaf_moment_kind_name(uint8_t kind)
{
    switch(kind) {
    case QEAF_MOMENT_TOGGLE: return "toggle";
    case QEAF_MOMENT_MOMENTARY: return "momentary";
    case QEAF_MOMENT_LOOP: return "loop";
    default: return "unknown";
    }
}

/* Raw phase 0..256 at elapsed_ms. Loops wrap (ping-pong mirrors), one-shot
 * interactions clamp at 256. */
static inline uint32_t qeaf_moment_phase(uint8_t index, uint32_t elapsed_ms)
{
    const qeaf_moment_preset_t *preset = qeaf_moment_preset(index);
    if(preset == NULL || preset->duration_ms == 0) return 0;
    uint32_t duration = preset->duration_ms;
    uint32_t t;
    if(preset->loop) {
        uint32_t span = preset->ping_pong ? duration * 2u : duration;
        t = elapsed_ms % span;
        if(preset->ping_pong && t > duration) t = span - t;
    } else {
        t = elapsed_ms > duration ? duration : elapsed_ms;
    }
    return t * 256u / duration;
}

/* Eased 0..256 value a painter uses for the current moment. */
static inline uint32_t qeaf_moment_phase_value(uint8_t index,
                                               uint32_t elapsed_ms)
{
    const qeaf_moment_preset_t *preset = qeaf_moment_preset(index);
    if(preset == NULL) return 0;
    return qeaf_moment_ease(preset->easing, qeaf_moment_phase(index, elapsed_ms));
}

#endif /* VQEAF_QEAF_MOMENTS_H */
