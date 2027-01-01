/* qeaf_sfx.h - game sound-effect synthesis, ported from Kawaiiak.
 *
 * Source: D:\noolechi\kawaiiak\src\8bit\sfxEngine.ts (pure TypeScript DSP,
 * no Web Audio). The model is kept:
 *
 *   - envelope attack -> hold -> release;
 *   - square / saw / triangle / sine oscillators with frequency glide;
 *   - seeded noise (mulberry32), so a sound is bit-identical on replay;
 *   - a resonant-style filter, DC blocker and soft limiter;
 *   - layers mixed into one buffer, optional peak normalization;
 *   - PCM16 mono WAV output.
 *
 * Differences from the TypeScript source, because a .qen is freestanding and
 * cannot use float/libm:
 *   - all maths is integer Q16;
 *   - the RBJ biquad is a one-pole low/high/band approximation;
 *   - exponential release is a first-order decay, not exp();
 *   - tanh limiting is a soft knee;
 *   - synthesis runs at 16 kHz directly instead of 48 kHz + Kaiser decimation.
 *
 * WHAT THIS IS NOT: ABI v9 has no audio sink. This renders PCM into a caller
 * buffer; an app plays it through an OS audio service when one exists.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_SFX_H
#define VQEAF_QEAF_SFX_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_SFX_RATE 16000
#define QEAF_SFX_MAX_LAYERS 4

#define QEAF_SFX_OSC_SQUARE 0u
#define QEAF_SFX_OSC_SAW 1u
#define QEAF_SFX_OSC_TRI 2u
#define QEAF_SFX_OSC_SINE 3u
#define QEAF_SFX_OSC_NOISE 4u

#define QEAF_SFX_FILTER_NONE 0u
#define QEAF_SFX_FILTER_LOW 1u
#define QEAF_SFX_FILTER_HIGH 2u
#define QEAF_SFX_FILTER_BAND 3u

typedef struct {
    uint8_t osc;
    uint8_t filter;
    uint16_t freq_start;   /* Hz */
    uint16_t freq_end;     /* Hz, glide target (0 = same as start) */
    uint16_t glide_ms;
    uint16_t attack_ms;
    uint16_t hold_ms;
    uint16_t release_ms;
    uint16_t level;        /* 0..256, 256 = full */
    uint16_t cutoff;       /* filter cutoff Hz */
    uint16_t delay_ms;     /* layer start offset */
    uint32_t seed;         /* noise seed */
} qeaf_sfx_layer_t;

typedef struct {
    qeaf_sfx_layer_t layers[QEAF_SFX_MAX_LAYERS];
    int32_t count;
    uint16_t length_ms;
    uint8_t normalize;
    uint16_t peak;         /* target peak after normalize, 0..32767 */
} qeaf_sfx_spec_t;

typedef struct {
    uint32_t phase;       /* Q16 cycle, 0..65535 */
    int32_t freq_q16;     /* Hz in Q16 */
    int32_t freq_step;    /* per sample */
    int32_t freq_target;
    int32_t env;          /* 0..65536 */
    int32_t attack_left;
    int32_t hold_left;
    int32_t release_left;
    int32_t attack_step;
    int32_t release_decay;
    int32_t lowpass;
    int32_t dc_x1;
    int32_t dc_y1;
    uint32_t rng;
} qeaf_sfx_state_t;

/* ---- integer helpers --------------------------------------------------- */
static inline int32_t qeaf_sfx_clamp(int32_t value, int32_t low, int32_t high)
{
    if(value < low) return low;
    if(value > high) return high;
    return value;
}

static inline int32_t qeaf_sfx_abs(int32_t value)
{
    return value < 0 ? -value : value;
}

/* Q16 multiply. */
static inline int32_t qeaf_sfx_mul(int32_t a, int32_t b)
{
    return (int32_t)(((int64_t)a * b) >> 16);
}

/* ---- oscillators ------------------------------------------------------- */
static inline int32_t qeaf_sfx_sine(uint32_t phase)
{
    /* Parabolic half sine, -65536..65536. */
    uint32_t half = phase & 32767u;
    uint32_t u = half >> 7;   /* 0..255 */
    int32_t s = (int32_t)(4u * u * (256u - u) / 256u) * 256;
    return (phase & 32768u) ? -s : s;
}

static inline uint32_t qeaf_sfx_rand(uint32_t *state)
{
    uint32_t x = *state + 0x6D2B79F5u;
    uint32_t t = x;
    t = (t ^ (t >> 15)) * (t | 1u);
    t ^= t + (t ^ (t >> 7)) * (t | 61u);
    *state = x;
    return t ^ (t >> 14);
}

static inline int32_t qeaf_sfx_noise(uint32_t *state)
{
    return (int32_t)(qeaf_sfx_rand(state) >> 16) - 32768;
}

static inline int32_t qeaf_sfx_osc(uint8_t osc, uint32_t phase, uint32_t *rng)
{
    switch(osc) {
    case QEAF_SFX_OSC_SAW:
        return (int32_t)phase * 2 - 65536;
    case QEAF_SFX_OSC_TRI:
        if(phase < 32768u) return (int32_t)phase * 4 - 65536;
        return 196608 - (int32_t)phase * 4;
    case QEAF_SFX_OSC_SINE:
        return qeaf_sfx_sine(phase);
    case QEAF_SFX_OSC_NOISE:
        return qeaf_sfx_noise(rng) * 2;
    default:
        return phase < 32768u ? 65536 : -65536;
    }
}

/* One-pole cutoff coefficient, Q16. */
static inline int32_t qeaf_sfx_cutoff_q16(uint16_t cutoff)
{
    int32_t fc = cutoff;
    if(fc < 1) fc = 1;
    return qeaf_sfx_clamp((int32_t)((int64_t)fc * 65536 / (fc + 2560)), 64,
                         65536);
}

/* ---- layer state ------------------------------------------------------- */
static inline void qeaf_sfx_state_init(qeaf_sfx_state_t *state,
                                       const qeaf_sfx_layer_t *layer)
{
    if(state == NULL || layer == NULL) return;
    for(size_t i = 0; i < sizeof(*state); i++) ((uint8_t *)state)[i] = 0;
    int32_t attack = (int32_t)layer->attack_ms * QEAF_SFX_RATE / 1000;
    int32_t hold = (int32_t)layer->hold_ms * QEAF_SFX_RATE / 1000;
    int32_t release = (int32_t)layer->release_ms * QEAF_SFX_RATE / 1000;
    if(attack < 1) attack = 1;
    if(hold < 0) hold = 0;
    if(release < 1) release = 1;
    state->attack_left = attack;
    state->hold_left = hold;
    state->release_left = release;
    state->attack_step = 65536 / attack;
    state->release_decay = qeaf_sfx_clamp(5 * 65536 / release, 1, 65535);
    state->freq_q16 = (int32_t)layer->freq_start << 16;
    state->freq_target = (int32_t)(layer->freq_end != 0 ? layer->freq_end
                                                        : layer->freq_start) << 16;
    int32_t glide = (int32_t)layer->glide_ms * QEAF_SFX_RATE / 1000;
    if(glide > 0) state->freq_step = (state->freq_target - state->freq_q16) / glide;
    state->rng = layer->seed != 0 ? layer->seed : 0x9E3779B9u;
}

static inline int32_t qeaf_sfx_soft_clip(int32_t value)
{
    const int32_t knee = 28000;
    if(value > knee)
        return knee + (32767 - knee) * (value - knee) /
                      (value - knee + (32767 - knee));
    if(value < -knee)
        return -knee - (32767 - knee) * (-value - knee) /
                       (-value - knee + (32767 - knee));
    return value;
}

/* One sample of a layer, Q16-ish, already enveloped and filtered. */
static inline int32_t qeaf_sfx_layer_sample(qeaf_sfx_state_t *state,
                                            const qeaf_sfx_layer_t *layer)
{
    if(state == NULL || layer == NULL) return 0;

    if(state->attack_left > 0) {
        state->env += state->attack_step;
        if(state->env > 65536) state->env = 65536;
        state->attack_left--;
    } else if(state->hold_left > 0) {
        state->env = 65536;
        state->hold_left--;
    } else if(state->release_left > 0) {
        state->env -= (int32_t)(((int64_t)state->env * state->release_decay) >> 16);
        if(state->env < 0) state->env = 0;
        state->release_left--;
    } else {
        state->env = 0;
    }

    if(state->freq_step != 0) {
        state->freq_q16 += state->freq_step;
        if((state->freq_step > 0 && state->freq_q16 > state->freq_target) ||
           (state->freq_step < 0 && state->freq_q16 < state->freq_target))
            state->freq_q16 = state->freq_target;
        if(state->freq_q16 < 0) state->freq_q16 = 0;
    }

    uint32_t phase = state->phase;
    state->phase = (state->phase + (uint32_t)(state->freq_q16 / QEAF_SFX_RATE))
                   & 0xFFFFu;
    int32_t osc = qeaf_sfx_osc(layer->osc, phase, &state->rng);

    if(layer->filter != QEAF_SFX_FILTER_NONE) {
        int32_t coefficient = qeaf_sfx_cutoff_q16(layer->cutoff);
        state->lowpass += (int32_t)(((int64_t)(osc - state->lowpass) *
                                    coefficient) >> 16);
        if(layer->filter == QEAF_SFX_FILTER_LOW) osc = state->lowpass;
        else if(layer->filter == QEAF_SFX_FILTER_HIGH) osc = osc - state->lowpass;
        else osc = state->lowpass - (osc - state->lowpass);
    }

    int32_t dc = osc - state->dc_x1 +
                 (int32_t)(((int64_t)state->dc_y1 * 65208) >> 16);
    state->dc_x1 = osc;
    state->dc_y1 = dc;

    return qeaf_sfx_mul(qeaf_sfx_mul(dc, state->env),
                        (int32_t)layer->level << 8);
}

/* ---- render ------------------------------------------------------------ */
/* Renders into `out`, using `mix` (int32, >= capacity samples) as scratch.
 * Returns the number of samples, or -1 on bad arguments. */
static inline int32_t qeaf_sfx_render(const qeaf_sfx_spec_t *spec,
                                      int16_t *out, int32_t capacity,
                                      int32_t *mix)
{
    if(spec == NULL || out == NULL || mix == NULL || capacity <= 0) return -1;
    int32_t total = (int32_t)QEAF_SFX_RATE * spec->length_ms / 1000;
    if(total > capacity) total = capacity;
    if(total <= 0) return 0;
    for(int32_t i = 0; i < total; i++) mix[i] = 0;

    qeaf_sfx_state_t states[QEAF_SFX_MAX_LAYERS];
    int32_t count = spec->count > QEAF_SFX_MAX_LAYERS ? QEAF_SFX_MAX_LAYERS
                                                     : spec->count;
    for(int32_t l = 0; l < count; l++) {
        const qeaf_sfx_layer_t *layer = &spec->layers[l];
        qeaf_sfx_state_init(&states[l], layer);
        int32_t delay = (int32_t)layer->delay_ms * QEAF_SFX_RATE / 1000;
        for(int32_t i = delay; i < total; i++)
            mix[i] += qeaf_sfx_layer_sample(&states[l], layer);
    }

    int32_t peak = 0;
    for(int32_t i = 0; i < total; i++) {
        int32_t magnitude = qeaf_sfx_abs(mix[i]);
        if(magnitude > peak) peak = magnitude;
    }
    int32_t gain = 65536;
    if(spec->normalize && peak > 0)
        gain = (int32_t)((int64_t)spec->peak * 65536 / peak);
    for(int32_t i = 0; i < total; i++) {
        int32_t value = qeaf_sfx_soft_clip(qeaf_sfx_mul(mix[i], gain));
        out[i] = (int16_t)qeaf_sfx_clamp(value, -32768, 32767);
    }
    return total;
}

/* ---- builders and presets --------------------------------------------- */
static inline qeaf_sfx_layer_t qeaf_sfx_layer(uint8_t osc, uint16_t start,
                                              uint16_t end, uint16_t glide,
                                              uint16_t attack, uint16_t hold,
                                              uint16_t release,
                                              uint16_t level)
{
    qeaf_sfx_layer_t layer;
    for(size_t i = 0; i < sizeof(layer); i++) ((uint8_t *)&layer)[i] = 0;
    layer.osc = osc;
    layer.freq_start = start;
    layer.freq_end = end;
    layer.glide_ms = glide;
    layer.attack_ms = attack;
    layer.hold_ms = hold;
    layer.release_ms = release;
    layer.level = level;
    layer.seed = 0x9E3779B9u;
    return layer;
}

static inline qeaf_sfx_spec_t qeaf_sfx_spec(uint16_t length_ms, int normalize,
                                            uint16_t peak)
{
    qeaf_sfx_spec_t spec;
    for(size_t i = 0; i < sizeof(spec); i++) ((uint8_t *)&spec)[i] = 0;
    spec.length_ms = length_ms;
    spec.normalize = normalize ? 1u : 0u;
    spec.peak = peak;
    return spec;
}

static inline qeaf_sfx_spec_t qeaf_sfx_click(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(30, 1, 22000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_SQUARE, 2000, 1200, 8, 1, 3, 18,
                                220);
    s.count = 1;
    return s;
}

static inline qeaf_sfx_spec_t qeaf_sfx_coin(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(140, 1, 24000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_SQUARE, 988, 1319, 50, 1, 15, 70,
                                220);
    s.count = 1;
    return s;
}

static inline qeaf_sfx_spec_t qeaf_sfx_jump(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(160, 1, 24000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_SQUARE, 300, 760, 120, 1, 20, 90,
                                220);
    s.count = 1;
    return s;
}

static inline qeaf_sfx_spec_t qeaf_sfx_laser(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(220, 1, 22000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_SAW, 1400, 160, 180, 1, 5, 180,
                                220);
    s.layers[0].filter = QEAF_SFX_FILTER_HIGH;
    s.layers[0].cutoff = 1200;
    s.count = 1;
    return s;
}

static inline qeaf_sfx_spec_t qeaf_sfx_explosion(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(400, 1, 26000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_NOISE, 1, 1, 0, 1, 30, 320, 240);
    s.layers[0].filter = QEAF_SFX_FILTER_LOW;
    s.layers[0].cutoff = 900;
    s.layers[0].seed = 0x51ED270Bu;
    s.count = 1;
    return s;
}

static inline qeaf_sfx_spec_t qeaf_sfx_hit(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(140, 1, 25000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_NOISE, 1, 1, 0, 1, 10, 90, 200);
    s.layers[0].filter = QEAF_SFX_FILTER_LOW;
    s.layers[0].cutoff = 1400;
    s.layers[1] = qeaf_sfx_layer(QEAF_SFX_OSC_SQUARE, 220, 120, 60, 1, 5, 60,
                                180);
    s.count = 2;
    return s;
}

static inline qeaf_sfx_spec_t qeaf_sfx_powerup(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(300, 1, 25000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_TRI, 523, 523, 0, 1, 20, 80, 180);
    s.layers[1] = qeaf_sfx_layer(QEAF_SFX_OSC_TRI, 659, 659, 0, 1, 20, 80, 180);
    s.layers[2] = qeaf_sfx_layer(QEAF_SFX_OSC_TRI, 784, 784, 0, 1, 20, 80, 180);
    s.layers[1].delay_ms = 70;
    s.layers[2].delay_ms = 140;
    s.count = 3;
    return s;
}

static inline qeaf_sfx_spec_t qeaf_sfx_chime(void)
{
    qeaf_sfx_spec_t s = qeaf_sfx_spec(420, 1, 22000);
    s.layers[0] = qeaf_sfx_layer(QEAF_SFX_OSC_SINE, 880, 880, 0, 2, 60, 300,
                                180);
    s.layers[1] = qeaf_sfx_layer(QEAF_SFX_OSC_TRI, 1320, 1320, 0, 2, 40, 260,
                                120);
    s.count = 2;
    return s;
}

#define QEAF_SFX_PRESET_COUNT 8

static inline const char *qeaf_sfx_preset_name(int32_t index)
{
    switch(index) {
    case 0: return "click";
    case 1: return "coin";
    case 2: return "jump";
    case 3: return "laser";
    case 4: return "explosion";
    case 5: return "hit";
    case 6: return "powerup";
    case 7: return "chime";
    default: return "unknown";
    }
}

static inline qeaf_sfx_spec_t qeaf_sfx_preset(int32_t index)
{
    switch(index) {
    case 1: return qeaf_sfx_coin();
    case 2: return qeaf_sfx_jump();
    case 3: return qeaf_sfx_laser();
    case 4: return qeaf_sfx_explosion();
    case 5: return qeaf_sfx_hit();
    case 6: return qeaf_sfx_powerup();
    case 7: return qeaf_sfx_chime();
    default: return qeaf_sfx_click();
    }
}

/* ---- WAV --------------------------------------------------------------- */
static inline void qeaf_sfx_le16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value & 0xFFu);
    out[1] = (uint8_t)(value >> 8);
}

static inline void qeaf_sfx_le32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value & 0xFFu);
    out[1] = (uint8_t)((value >> 8) & 0xFFu);
    out[2] = (uint8_t)((value >> 16) & 0xFFu);
    out[3] = (uint8_t)(value >> 24);
}

/* PCM16 mono 16 kHz WAV. Returns bytes written or -1. */
static inline int32_t qeaf_sfx_wav(const int16_t *pcm, int32_t samples,
                                  uint8_t *out, int32_t capacity)
{
    if(pcm == NULL || out == NULL || samples < 0) return -1;
    int32_t data = samples * 2;
    int32_t total = 44 + data;
    if(total > capacity) return -1;
    qeaf_sfx_le32(out + 0, 0x46464952u);         /* RIFF */
    qeaf_sfx_le32(out + 4, (uint32_t)(36 + data));
    qeaf_sfx_le32(out + 8, 0x45564157u);         /* WAVE */
    qeaf_sfx_le32(out + 12, 0x20746D66u);        /* fmt  */
    qeaf_sfx_le32(out + 16, 16);
    qeaf_sfx_le16(out + 20, 1);                  /* PCM */
    qeaf_sfx_le16(out + 22, 1);                  /* mono */
    qeaf_sfx_le32(out + 24, QEAF_SFX_RATE);
    qeaf_sfx_le32(out + 28, QEAF_SFX_RATE * 2u);
    qeaf_sfx_le16(out + 32, 2);                  /* block align */
    qeaf_sfx_le16(out + 34, 16);                 /* bits */
    qeaf_sfx_le32(out + 36, 0x61746164u);        /* data */
    qeaf_sfx_le32(out + 40, (uint32_t)data);
    for(int32_t i = 0; i < samples; i++) {
        uint16_t value = (uint16_t)pcm[i];
        out[44 + i * 2] = (uint8_t)(value & 0xFFu);
        out[45 + i * 2] = (uint8_t)(value >> 8);
    }
    return total;
}

#endif /* VQEAF_QEAF_SFX_H */
