/* qeaf_haptic.h - non-visual feedback: haptic patterns and UI click sounds.
 *
 * Touch feedback that is not a pixel:
 *
 *   - haptics: a very short tick (5-15 ms), light/heavy impact, toggle, two-pulse
 *     pattern, long-press and success/error patterns, with amplitude and gap;
 *   - audio: an optional, quiet click/pop/toggle/error sample, played only when
 *     the user enabled touch sounds and the system volume allows it.
 *
 * ABI v9 exposes neither a vibrator nor an audio sink. The library is the
 * policy + pattern model; the app installs emitters (function pointers) that a
 * future OS service, or the Redmi Note 7 Pro drv-power vibrator / drv-audio
 * codec path, can implement. With no emitter nothing happens and nothing
 * crashes.
 *
 * Respects the user's settings: haptics on/off, touch sounds on/off, click
 * gain, and a reduced-feedback mode (battery saver) that halves the amplitude
 * and mutes click sounds. A 30 ms per-channel cooldown stops machine-gunning.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_HAPTIC_H
#define VQEAF_QEAF_HAPTIC_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_HAPTIC_COOLDOWN_MS 30u
#define QEAF_HAPTIC_LONG_PRESS_MS 500u

/* ---- haptic patterns --------------------------------------------------- */
#define QEAF_HAPTIC_NONE 0u
#define QEAF_HAPTIC_TICK 1u
#define QEAF_HAPTIC_LIGHT 2u
#define QEAF_HAPTIC_HEAVY 3u
#define QEAF_HAPTIC_TOGGLE 4u
#define QEAF_HAPTIC_DOUBLE 5u
#define QEAF_HAPTIC_LONG_PRESS 6u
#define QEAF_HAPTIC_SUCCESS 7u
#define QEAF_HAPTIC_ERROR 8u
#define QEAF_HAPTIC_COUNT 9u

/* ---- audio click samples ----------------------------------------------- */
#define QEAF_AUDIO_NONE 0u
#define QEAF_AUDIO_CLICK 1u
#define QEAF_AUDIO_TOGGLE 2u
#define QEAF_AUDIO_POP 3u
#define QEAF_AUDIO_ERROR 4u
#define QEAF_AUDIO_COUNT 5u

typedef struct {
    uint16_t duration_ms;
    uint16_t gap_ms;     /* delay of the second pulse; 0 = one pulse */
    uint8_t amplitude;   /* 0..255 motor drive */
    uint8_t pulses;      /* 1 or 2 */
} qeaf_haptic_pattern_t;

typedef struct {
    uint16_t duration_ms;
    uint8_t sample;      /* QEAF_AUDIO_* id the host maps to a sound */
    uint8_t gain;        /* 0..255, already a quiet UI level */
} qeaf_audio_click_t;

typedef struct {
    uint8_t haptics;       /* system haptics allowed */
    uint8_t touch_sounds;  /* system touch sounds allowed */
    uint8_t sound_gain;    /* 0..255 user gain for UI clicks */
    uint8_t reduced;       /* battery saver / reduce feedback */
} qeaf_feedback_settings_t;

typedef void (*qeaf_haptic_emit_fn)(void *user,
                                    const qeaf_haptic_pattern_t *pattern);
typedef void (*qeaf_audio_emit_fn)(void *user, const qeaf_audio_click_t *click);

typedef struct {
    void *user;
    qeaf_haptic_emit_fn haptic;
    qeaf_audio_emit_fn audio;
    qeaf_feedback_settings_t settings;
    uint32_t last_haptic_ms;
    uint32_t last_audio_ms;
    uint32_t haptic_fired;
    uint32_t audio_fired;
    uint32_t suppressed;
} qeaf_feedback_t;

/* Pattern table. Durations are the short tick range (5-15 ms), except the
 * deliberate heavy/error pulses. */
static const qeaf_haptic_pattern_t qeaf_haptic_patterns[QEAF_HAPTIC_COUNT] = {
    { 0,  0,   0, 0 },   /* none */
    { 8,  0,  90, 1 },   /* tick: ~35% */
    { 12, 0, 128, 1 },   /* light: 50% */
    { 25, 0, 204, 1 },   /* heavy: 80% */
    { 10, 0, 115, 1 },   /* toggle: 45% */
    { 8, 20,  90, 2 },   /* two pulses */
    { 18, 0, 153, 1 },   /* long press: 60% */
    { 8, 40, 128, 2 },   /* success */
    { 30, 0, 230, 1 },   /* error: 90% */
};

static const qeaf_audio_click_t qeaf_audio_clicks[QEAF_AUDIO_COUNT] = {
    { 0,  0,  0 },      /* none */
    { 12, 1, 64 },      /* click */
    { 18, 2, 56 },      /* toggle */
    { 10, 3, 48 },      /* pop */
    { 40, 4, 96 },      /* error */
};

static inline qeaf_feedback_settings_t qeaf_feedback_default_settings(void)
{
    qeaf_feedback_settings_t settings;
    settings.haptics = 1;
    settings.touch_sounds = 0;   /* opt-in, like a phone's sound settings */
    settings.sound_gain = 64;
    settings.reduced = 0;
    return settings;
}

static inline void qeaf_feedback_init(qeaf_feedback_t *fb,
                                      qeaf_feedback_settings_t settings)
{
    if(fb == NULL) return;
    for(size_t i = 0; i < sizeof(*fb); i++) ((uint8_t *)fb)[i] = 0;
    fb->settings = settings;
}

static inline void qeaf_feedback_set_emitters(qeaf_feedback_t *fb, void *user,
                                              qeaf_haptic_emit_fn haptic,
                                              qeaf_audio_emit_fn audio)
{
    if(fb == NULL) return;
    fb->user = user;
    fb->haptic = haptic;
    fb->audio = audio;
}

static inline void qeaf_feedback_set_settings(qeaf_feedback_t *fb,
                                              qeaf_feedback_settings_t settings)
{
    if(fb == NULL) return;
    if(settings.sound_gain > 255u) settings.sound_gain = 255u;
    fb->settings = settings;
}

static inline const qeaf_haptic_pattern_t *qeaf_haptic_pattern(uint8_t kind)
{
    if(kind >= QEAF_HAPTIC_COUNT) return NULL;
    return &qeaf_haptic_patterns[kind];
}

static inline const qeaf_audio_click_t *qeaf_audio_click(uint8_t kind)
{
    if(kind >= QEAF_AUDIO_COUNT) return NULL;
    return &qeaf_audio_clicks[kind];
}

static inline const char *qeaf_haptic_name(uint8_t kind)
{
    switch(kind) {
    case QEAF_HAPTIC_TICK: return "tick";
    case QEAF_HAPTIC_LIGHT: return "light";
    case QEAF_HAPTIC_HEAVY: return "heavy";
    case QEAF_HAPTIC_TOGGLE: return "toggle";
    case QEAF_HAPTIC_DOUBLE: return "double";
    case QEAF_HAPTIC_LONG_PRESS: return "long-press";
    case QEAF_HAPTIC_SUCCESS: return "success";
    case QEAF_HAPTIC_ERROR: return "error";
    default: return "none";
    }
}

static inline const char *qeaf_audio_click_name(uint8_t kind)
{
    switch(kind) {
    case QEAF_AUDIO_CLICK: return "click";
    case QEAF_AUDIO_TOGGLE: return "toggle";
    case QEAF_AUDIO_POP: return "pop";
    case QEAF_AUDIO_ERROR: return "error";
    default: return "none";
    }
}

/* Amplitude after the reduce-feedback policy. */
static inline uint8_t qeaf_feedback_amplitude(const qeaf_feedback_t *fb,
                                              const qeaf_haptic_pattern_t *pattern)
{
    if(pattern == NULL) return 0;
    uint32_t amplitude = pattern->amplitude;
    if(fb != NULL && fb->settings.reduced) amplitude /= 2u;
    return (uint8_t)amplitude;
}

/* Motor drive envelope at `elapsed_ms`: 2 ms attack, linear decay, 0 after the
 * pulse. A driver can sample this to shape the vibration. */
static inline uint8_t qeaf_haptic_envelope(const qeaf_haptic_pattern_t *pattern,
                                          uint32_t elapsed_ms)
{
    if(pattern == NULL || pattern->duration_ms == 0u) return 0;
    uint32_t duration = pattern->duration_ms;
    if(elapsed_ms >= duration) return 0;
    if(elapsed_ms < 2u) return (uint8_t)(pattern->amplitude * elapsed_ms / 2u);
    if(duration <= 2u) return 0;
    return (uint8_t)((uint32_t)pattern->amplitude * (duration - elapsed_ms) /
                     (duration - 2u));
}

static inline int qeaf_feedback_should_long_press(uint32_t held_ms)
{
    return held_ms >= QEAF_HAPTIC_LONG_PRESS_MS;
}

/* Fires one haptic and/or audio cue inside the cooldown and user settings.
 * Returns 0 when at least one channel fired, -1 when everything was muted or
 * rate-limited. */
static inline int qeaf_feedback_play(qeaf_feedback_t *fb, uint8_t haptic_kind,
                                     uint8_t audio_kind, uint32_t now_ms)
{
    if(fb == NULL) return -1;
    int fired = 0;

    const qeaf_haptic_pattern_t *pattern = qeaf_haptic_pattern(haptic_kind);
    if(pattern != NULL && pattern->duration_ms > 0u && fb->settings.haptics &&
       fb->haptic != NULL) {
        if(fb->haptic_fired == 0u ||
           now_ms - fb->last_haptic_ms >= QEAF_HAPTIC_COOLDOWN_MS) {
            qeaf_haptic_pattern_t adjusted = *pattern;
            adjusted.amplitude = qeaf_feedback_amplitude(fb, pattern);
            fb->haptic(fb->user, &adjusted);
            fb->last_haptic_ms = now_ms;
            fb->haptic_fired++;
            fired = 1;
        } else {
            fb->suppressed++;
        }
    }

    const qeaf_audio_click_t *click = qeaf_audio_click(audio_kind);
    if(click != NULL && click->duration_ms > 0u && fb->settings.touch_sounds &&
       fb->settings.sound_gain > 0u && !fb->settings.reduced &&
       fb->audio != NULL) {
        if(fb->audio_fired == 0u ||
           now_ms - fb->last_audio_ms >= QEAF_HAPTIC_COOLDOWN_MS) {
            qeaf_audio_click_t adjusted = *click;
            adjusted.gain = (uint8_t)((uint32_t)click->gain *
                                      fb->settings.sound_gain / 255u);
            fb->audio(fb->user, &adjusted);
            fb->last_audio_ms = now_ms;
            fb->audio_fired++;
            fired = 1;
        } else {
            fb->suppressed++;
        }
    }
    return fired ? 0 : -1;
}

/* ACTION_DOWN on any button: short tick plus (optional) click. */
static inline int qeaf_feedback_press(qeaf_feedback_t *fb, uint32_t now_ms)
{
    return qeaf_feedback_play(fb, QEAF_HAPTIC_TICK, QEAF_AUDIO_CLICK, now_ms);
}

/* A toggle changed state (Wi-Fi, Bluetooth, torch, rotation). */
static inline int qeaf_feedback_toggle(qeaf_feedback_t *fb, uint32_t now_ms)
{
    return qeaf_feedback_play(fb, QEAF_HAPTIC_TOGGLE, QEAF_AUDIO_TOGGLE, now_ms);
}

/* Held past QEAF_HAPTIC_LONG_PRESS_MS, e.g. opening a tile's submenu. */
static inline int qeaf_feedback_long_press(qeaf_feedback_t *fb, uint32_t now_ms)
{
    return qeaf_feedback_play(fb, QEAF_HAPTIC_LONG_PRESS, QEAF_AUDIO_POP, now_ms);
}

static inline int qeaf_feedback_success(qeaf_feedback_t *fb, uint32_t now_ms)
{
    return qeaf_feedback_play(fb, QEAF_HAPTIC_SUCCESS, QEAF_AUDIO_CLICK, now_ms);
}

static inline int qeaf_feedback_error(qeaf_feedback_t *fb, uint32_t now_ms)
{
    return qeaf_feedback_play(fb, QEAF_HAPTIC_ERROR, QEAF_AUDIO_ERROR, now_ms);
}

#endif /* VQEAF_QEAF_HAPTIC_H */
