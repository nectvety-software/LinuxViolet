/* qeaf_shore.h - portable model core ported from ShoreUI (terry65536/ShoreUI,
 * MIT), the LVGL touch-component collection for ESP32-S3.
 *
 * ShoreUI is a large LVGL widget set (coast scene, meter, light, picker,
 * keypad, ruler, time wheel, compare, feed, desk, palette, ...). A QEN module
 * has no LVGL, so this library ports the parts that are pure logic and useful
 * to any renderer:
 *
 *   tide      fictional twice-daily tide for three bays, next high/low
 *   timeline  normalized sample curve, cursor, seek, value at cursor
 *   feed      sensor sequence with duplicates and missing records
 *   light     brightness / colour temperature / power, warm+cool output
 *   keypad    numeric text entry with range, step and decimals
 *   layout    responsive split/stack/compact/round policy
 *   palette   RGB565 quantize, luma, contrast and four themes
 *
 * The LVGL drawing, fonts and simulator are not part of this port.
 *
 * Header-only C11, freestanding: no libc, no allocation.
 */
#ifndef VQEAF_QEAF_SHORE_H
#define VQEAF_QEAF_SHORE_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_SHORE_BAYS 3
#define QEAF_SHORE_MAX_SAMPLES 97
#define QEAF_SHORE_FEED_MAX 96
#define QEAF_SHORE_KEYPAD_MAX 15

/* ---- integer sine ------------------------------------------------------ */
/* One turn is 1024, output -256..256 (Q8). Parabolic approximation, no libm. */
static inline int32_t qeaf_shore_sin(int32_t turn)
{
    turn &= 1023;
    int32_t half = turn & 511;
    int32_t u = half / 2;
    int32_t s = 4 * u * (256 - u) / 256;
    return (turn & 512) ? -s : s;
}

/* ---- tide -------------------------------------------------------------- */
typedef struct {
    int32_t bay;
    int32_t minute;
    int32_t level;        /* 0..1000 */
    int32_t next_minute;  /* minutes from now to the next extreme */
    int32_t next_high;    /* 1 = next is high tide */
} qeaf_shore_tide_t;

static inline int32_t qeaf_shore_tide_phase(int32_t bay)
{
    if(bay < 0) bay = 0;
    if(bay >= QEAF_SHORE_BAYS) bay = QEAF_SHORE_BAYS - 1;
    return (bay * 170) & 1023;
}

/* Two full tide cycles per day, phase-shifted per bay. */
static inline int32_t qeaf_shore_tide_level(int32_t bay, int32_t minute)
{
    int32_t m = minute % 1440;
    if(m < 0) m += 1440;
    int32_t turn = (m * 2048 / 1440 + qeaf_shore_tide_phase(bay)) & 1023;
    int32_t level = 500 + qeaf_shore_sin(turn) * 380 / 256;
    if(level < 0) level = 0;
    if(level > 1000) level = 1000;
    return level;
}

static inline qeaf_shore_tide_t qeaf_shore_tide(int32_t bay, int32_t minute)
{
    qeaf_shore_tide_t tide;
    int32_t m = minute % 1440;
    if(m < 0) m += 1440;
    int32_t turn = (m * 2048 / 1440 + qeaf_shore_tide_phase(bay)) & 1023;
    int32_t to_high = (256 - turn) & 1023;
    int32_t to_low = (768 - turn) & 1023;
    tide.bay = bay;
    tide.minute = m;
    tide.level = qeaf_shore_tide_level(bay, m);
    tide.next_high = to_high < to_low ? 1 : 0;
    int32_t delta = tide.next_high ? to_high : to_low;
    tide.next_minute = delta * 1440 / 2048;
    if(tide.next_minute == 0) tide.next_minute = 1;
    return tide;
}

/* ---- timeline ---------------------------------------------------------- */
typedef struct {
    int32_t count;
    uint16_t normalized[QEAF_SHORE_MAX_SAMPLES];
    uint16_t raw_min;
    uint16_t raw_max;
    int32_t cursor;   /* 0..1000 */
} qeaf_shore_timeline_t;

/* 2..97 equal-spaced samples, normalized to 0..1000. Returns 0 or -1. */
static inline int qeaf_shore_timeline_init(qeaf_shore_timeline_t *timeline,
                                           const uint16_t *samples,
                                           int32_t count)
{
    if(timeline == NULL || samples == NULL || count < 2 ||
       count > QEAF_SHORE_MAX_SAMPLES) return -1;
    uint16_t low = samples[0];
    uint16_t high = samples[0];
    for(int32_t i = 1; i < count; i++) {
        if(samples[i] < low) low = samples[i];
        if(samples[i] > high) high = samples[i];
    }
    int32_t span = (int32_t)high - low;
    if(span == 0) span = 1;
    timeline->count = count;
    timeline->raw_min = low;
    timeline->raw_max = high;
    timeline->cursor = 1000;
    for(int32_t i = 0; i < count; i++)
        timeline->normalized[i] =
            (uint16_t)((int32_t)(samples[i] - low) * 1000 / span);
    return 0;
}

static inline int32_t qeaf_shore_timeline_index(
    const qeaf_shore_timeline_t *timeline)
{
    if(timeline == NULL || timeline->count < 2) return 0;
    int32_t index = (timeline->cursor * (timeline->count - 1) + 500) / 1000;
    if(index < 0) index = 0;
    if(index >= timeline->count) index = timeline->count - 1;
    return index;
}

static inline int32_t qeaf_shore_timeline_value(
    const qeaf_shore_timeline_t *timeline)
{
    if(timeline == NULL || timeline->count < 2) return 0;
    return timeline->normalized[qeaf_shore_timeline_index(timeline)];
}

static inline int32_t qeaf_shore_timeline_seek(qeaf_shore_timeline_t *timeline,
                                               int32_t position)
{
    if(timeline == NULL) return 0;
    if(position < 0) position = 0;
    if(position > 1000) position = 1000;
    timeline->cursor = position;
    return qeaf_shore_timeline_index(timeline);
}

/* ---- light dimmer ------------------------------------------------------ */
typedef struct {
    int32_t brightness;   /* 0..100 */
    int32_t temperature;  /* 0 warm .. 100 cool */
    int32_t on;
} qeaf_shore_light_t;

static inline int32_t qeaf_shore_clamp(int32_t value, int32_t low, int32_t high)
{
    if(value < low) return low;
    if(value > high) return high;
    return value;
}

static inline qeaf_shore_light_t qeaf_shore_light_init(void)
{
    qeaf_shore_light_t light;
    light.brightness = 50;
    light.temperature = 50;
    light.on = 1;
    return light;
}

static inline void qeaf_shore_light_brightness(qeaf_shore_light_t *light,
                                               int32_t value)
{
    if(light == NULL) return;
    light->brightness = qeaf_shore_clamp(value, 0, 100);
    if(light->brightness > 0) light->on = 1;
}

static inline void qeaf_shore_light_temperature(qeaf_shore_light_t *light,
                                                int32_t value)
{
    if(light == NULL) return;
    light->temperature = qeaf_shore_clamp(value, 0, 100);
}

static inline int qeaf_shore_light_toggle(qeaf_shore_light_t *light)
{
    if(light == NULL) return 0;
    light->on = light->on ? 0 : 1;
    return light->on;
}

/* Relative output 0..1000 for each channel. They sum to brightness*10. */
static inline int32_t qeaf_shore_light_warm(const qeaf_shore_light_t *light)
{
    if(light == NULL || !light->on) return 0;
    return light->brightness * (100 - light->temperature) * 10 / 100;
}

static inline int32_t qeaf_shore_light_cool(const qeaf_shore_light_t *light)
{
    if(light == NULL || !light->on) return 0;
    return light->brightness * light->temperature * 10 / 100;
}

/* ---- keypad ------------------------------------------------------------ */
typedef struct {
    char text[QEAF_SHORE_KEYPAD_MAX + 1];
    int32_t length;
    int32_t min;
    int32_t max;
    int32_t step;
    int32_t decimals;
} qeaf_shore_keypad_t;

static inline int32_t qeaf_shore_pow10(int32_t digits)
{
    int32_t value = 1;
    while(digits-- > 0) value *= 10;
    return value;
}

/* min/max/step/initial are scaled by 10^decimals (e.g. -1230 = -12.30 dB). */
static inline void qeaf_shore_keypad_init(qeaf_shore_keypad_t *keypad,
                                          int32_t min, int32_t max,
                                          int32_t step, int32_t decimals,
                                          int32_t initial)
{
    if(keypad == NULL) return;
    for(size_t i = 0; i < sizeof(*keypad); i++) ((uint8_t *)keypad)[i] = 0;
    keypad->min = min;
    keypad->max = max;
    keypad->step = step > 0 ? step : 1;
    keypad->decimals = qeaf_shore_clamp(decimals, 0, 3);
    if(initial < min) initial = min;
    if(initial > max) initial = max;
    char *p = keypad->text;
    uint32_t abs = initial < 0 ? (uint32_t)(-(initial + 1)) + 1u
                              : (uint32_t)initial;
    if(initial < 0) *p++ = '-';
    int32_t scale = qeaf_shore_pow10(keypad->decimals);
    int32_t whole = (int32_t)(abs / (uint32_t)scale);
    int32_t frac = (int32_t)(abs % (uint32_t)scale);
    char digits[12];
    int n = 0;
    if(whole == 0) digits[n++] = '0';
    while(whole > 0) {
        digits[n++] = (char)('0' + whole % 10);
        whole /= 10;
    }
    while(n > 0) *p++ = digits[--n];
    if(keypad->decimals > 0) {
        *p++ = '.';
        int32_t div = qeaf_shore_pow10(keypad->decimals - 1);
        while(div > 0) {
            *p++ = (char)('0' + (frac / div) % 10);
            div /= 10;
        }
    }
    *p = '\0';
    keypad->length = (int32_t)(p - keypad->text);
}

static inline int32_t qeaf_shore_keypad_dot_index(
    const qeaf_shore_keypad_t *keypad)
{
    if(keypad == NULL) return -1;
    for(int32_t i = 0; i < keypad->length; i++)
        if(keypad->text[i] == '.') return i;
    return -1;
}

static inline int qeaf_shore_keypad_digit(qeaf_shore_keypad_t *keypad,
                                          int32_t digit)
{
    if(keypad == NULL || digit < 0 || digit > 9) return 0;
    if(keypad->length >= QEAF_SHORE_KEYPAD_MAX) return 0;
    int32_t dot = qeaf_shore_keypad_dot_index(keypad);
    if(dot >= 0 && keypad->length - dot - 1 >= keypad->decimals) return 0;
    keypad->text[keypad->length++] = (char)('0' + digit);
    keypad->text[keypad->length] = '\0';
    return 1;
}

static inline int qeaf_shore_keypad_dot(qeaf_shore_keypad_t *keypad)
{
    if(keypad == NULL || keypad->decimals <= 0) return 0;
    if(keypad->length >= QEAF_SHORE_KEYPAD_MAX) return 0;
    if(qeaf_shore_keypad_dot_index(keypad) >= 0) return 0;
    keypad->text[keypad->length++] = '.';
    keypad->text[keypad->length] = '\0';
    return 1;
}

static inline int qeaf_shore_keypad_sign(qeaf_shore_keypad_t *keypad)
{
    if(keypad == NULL || keypad->length == 0) return 0;
    if(keypad->text[0] == '-') {
        for(int32_t i = 0; i < keypad->length; i++)
            keypad->text[i] = keypad->text[i + 1];
        keypad->length--;
    } else if(keypad->length < QEAF_SHORE_KEYPAD_MAX) {
        for(int32_t i = keypad->length; i >= 0; i--)
            keypad->text[i + 1] = keypad->text[i];
        keypad->text[0] = '-';
        keypad->length++;
    } else {
        return 0;
    }
    return 1;
}

static inline int qeaf_shore_keypad_backspace(qeaf_shore_keypad_t *keypad)
{
    if(keypad == NULL || keypad->length == 0) return 0;
    keypad->text[--keypad->length] = '\0';
    return 1;
}

static inline void qeaf_shore_keypad_clear(qeaf_shore_keypad_t *keypad)
{
    if(keypad == NULL) return;
    keypad->length = 0;
    keypad->text[0] = '\0';
}

static inline int32_t qeaf_shore_keypad_value(
    const qeaf_shore_keypad_t *keypad)
{
    if(keypad == NULL || keypad->length == 0) return 0;
    int32_t sign = 1;
    int32_t i = 0;
    int32_t dot = 0;
    int32_t frac_digits = 0;
    int64_t whole = 0;
    int64_t frac = 0;
    if(keypad->text[0] == '-') {
        sign = -1;
        i = 1;
    }
    for(; i < keypad->length; i++) {
        char c = keypad->text[i];
        if(c == '.') {
            dot = 1;
            continue;
        }
        if(c < '0' || c > '9') continue;
        if(!dot) {
            whole = whole * 10 + (c - '0');
        } else if(frac_digits < keypad->decimals) {
            frac = frac * 10 + (c - '0');
            frac_digits++;
        }
    }
    while(frac_digits < keypad->decimals) {
        frac *= 10;
        frac_digits++;
    }
    return (int32_t)(sign * (whole * qeaf_shore_pow10(keypad->decimals) + frac));
}

static inline int qeaf_shore_keypad_valid(const qeaf_shore_keypad_t *keypad)
{
    if(keypad == NULL || keypad->length == 0) return 0;
    int32_t value = qeaf_shore_keypad_value(keypad);
    if(value < keypad->min || value > keypad->max) return 0;
    if(keypad->step > 0 && (value - keypad->min) % keypad->step != 0) return 0;
    return 1;
}

static inline int qeaf_shore_keypad_commit(const qeaf_shore_keypad_t *keypad,
                                           int32_t *out)
{
    if(!qeaf_shore_keypad_valid(keypad)) return -1;
    if(out != NULL) *out = qeaf_shore_keypad_value(keypad);
    return 1;
}

/* ---- responsive layout policy ----------------------------------------- */
#define QEAF_SHORE_SHAPE_RECT 0
#define QEAF_SHORE_SHAPE_ROUND 1

#define QEAF_SHORE_LAYOUT_SPLIT 1u
#define QEAF_SHORE_LAYOUT_STACK 2u
#define QEAF_SHORE_LAYOUT_COMPACT 4u
#define QEAF_SHORE_LAYOUT_CLOCK_CENTER 8u
#define QEAF_SHORE_LAYOUT_TEXT 16u
#define QEAF_SHORE_LAYOUT_LARGE_TOUCH 32u

typedef struct {
    int32_t width;
    int32_t height;
    int32_t shape;
    int32_t columns;
    int32_t pad;
    int32_t touch_target;
    uint32_t flags;
} qeaf_shore_layout_t;

/* Mirrors ShoreUI's responsive rules: split when wide enough and landscape
 * enough, compact on small screens, clock centered on round panels, larger
 * targets as the short side grows. */
static inline qeaf_shore_layout_t qeaf_shore_layout(int32_t width,
                                                   int32_t height,
                                                   int32_t shape)
{
    qeaf_shore_layout_t layout;
    for(size_t i = 0; i < sizeof(layout); i++) ((uint8_t *)&layout)[i] = 0;
    if(width <= 0 || height <= 0) return layout;
    layout.width = width;
    layout.height = height;
    layout.shape = shape;
    int32_t short_side = width < height ? width : height;
    int32_t long_side = width > height ? width : height;
    int32_t aspect = long_side * 100 / (short_side > 0 ? short_side : 1);
    layout.columns = (width >= 256 && aspect >= 190) ? 2 : 1;
    layout.flags = layout.columns == 2 ? QEAF_SHORE_LAYOUT_SPLIT
                                      : QEAF_SHORE_LAYOUT_STACK;
    if(short_side <= 160) layout.flags |= QEAF_SHORE_LAYOUT_COMPACT;
    if(shape == QEAF_SHORE_SHAPE_ROUND) layout.flags |= QEAF_SHORE_LAYOUT_CLOCK_CENTER;
    if(short_side >= 200) layout.flags |= QEAF_SHORE_LAYOUT_TEXT;
    if(short_side >= 240) layout.flags |= QEAF_SHORE_LAYOUT_LARGE_TOUCH;
    layout.pad = 8 + short_side / 40;
    layout.touch_target = short_side / 6;
    if(layout.touch_target < 24) layout.touch_target = 24;
    if(layout.touch_target > 64) layout.touch_target = 64;
    return layout;
}

/* ---- palette ----------------------------------------------------------- */
typedef struct {
    uint16_t bg;
    uint16_t panel;
    uint16_t text;
    uint16_t muted;
    uint16_t accent;
    uint16_t curve;
} qeaf_shore_theme_t;

static inline uint16_t qeaf_shore_rgb565(int32_t r, int32_t g, int32_t b)
{
    r = qeaf_shore_clamp(r, 0, 255);
    g = qeaf_shore_clamp(g, 0, 255);
    b = qeaf_shore_clamp(b, 0, 255);
    return (uint16_t)(((r * 31 / 255) << 11) | ((g * 63 / 255) << 5) |
                      (b * 31 / 255));
}

static inline int32_t qeaf_shore_luma(uint16_t color)
{
    int32_t r = ((color >> 11) & 31) * 255 / 31;
    int32_t g = ((color >> 5) & 63) * 255 / 63;
    int32_t b = (color & 31) * 255 / 31;
    return (r * 77 + g * 150 + b * 29) >> 8;
}

/* 0..1000, a rough WCAG-style difference for a settings preview. */
static inline int32_t qeaf_shore_contrast(uint16_t a, uint16_t b)
{
    int32_t diff = qeaf_shore_luma(a) - qeaf_shore_luma(b);
    if(diff < 0) diff = -diff;
    return diff * 1000 / 255;
}

static inline qeaf_shore_theme_t qeaf_shore_theme(int32_t index)
{
    qeaf_shore_theme_t theme;
    switch(index) {
    case 1: /* deep */
        theme.bg = qeaf_shore_rgb565(10, 24, 40);
        theme.panel = qeaf_shore_rgb565(18, 40, 60);
        theme.text = qeaf_shore_rgb565(240, 248, 255);
        theme.muted = qeaf_shore_rgb565(130, 150, 170);
        theme.accent = qeaf_shore_rgb565(84, 225, 206);
        theme.curve = qeaf_shore_rgb565(255, 174, 108);
        break;
    case 2: /* oled */
        theme.bg = 0x0000u;
        theme.panel = 0x1082u;
        theme.text = 0xFFFFu;
        theme.muted = 0x4208u;
        theme.accent = 0x07FFu;
        theme.curve = 0xFD20u;
        break;
    case 3: /* amber */
        theme.bg = qeaf_shore_rgb565(30, 20, 10);
        theme.panel = qeaf_shore_rgb565(50, 34, 18);
        theme.text = 0xFFFFu;
        theme.muted = qeaf_shore_rgb565(180, 150, 110);
        theme.accent = 0xFD20u;
        theme.curve = qeaf_shore_rgb565(255, 120, 40);
        break;
    default: /* sand */
        theme.bg = qeaf_shore_rgb565(245, 238, 225);
        theme.panel = qeaf_shore_rgb565(255, 250, 240);
        theme.text = qeaf_shore_rgb565(40, 35, 30);
        theme.muted = qeaf_shore_rgb565(140, 130, 120);
        theme.accent = qeaf_shore_rgb565(80, 140, 160);
        theme.curve = qeaf_shore_rgb565(200, 120, 80);
        break;
    }
    return theme;
}

typedef struct {
    uint32_t seq;
    int32_t value;
    uint8_t valid;
} qeaf_shore_feed_sample_t;

typedef struct {
    qeaf_shore_feed_sample_t samples[QEAF_SHORE_FEED_MAX];
    int32_t count;
    uint32_t last_seq;
    uint32_t missing;
    uint32_t duplicates;
    uint8_t started;
} qeaf_shore_feed_t;

static inline void qeaf_shore_feed_init(qeaf_shore_feed_t *feed)
{
    if(feed == NULL) return;
    for(size_t i = 0; i < sizeof(*feed); i++) ((uint8_t *)feed)[i] = 0;
}

/* Recomputes missing from the stored sequence span. */
static inline void qeaf_shore_feed_recount(qeaf_shore_feed_t *feed)
{
    if(feed == NULL || feed->count == 0) return;
    uint32_t span = feed->samples[feed->count - 1].seq -
                    feed->samples[0].seq + 1u;
    feed->missing = span > (uint32_t)feed->count
                    ? span - (uint32_t)feed->count : 0u;
}

/* 1 accepted, 0 duplicate, -1 full. Out-of-order records are inserted in
 * sequence order, so a late backfill closes its gap. */
static inline int qeaf_shore_feed_push(qeaf_shore_feed_t *feed, uint32_t seq,
                                       int32_t value, int valid)
{
    if(feed == NULL) return -1;
    for(int32_t i = 0; i < feed->count; i++) {
        if(feed->samples[i].seq == seq) {
            feed->duplicates++;
            return 0;
        }
    }
    if(feed->count >= QEAF_SHORE_FEED_MAX) return -1;
    int32_t at = feed->count;
    while(at > 0 && feed->samples[at - 1].seq > seq) {
        feed->samples[at] = feed->samples[at - 1];
        at--;
    }
    feed->samples[at].seq = seq;
    feed->samples[at].value = value;
    feed->samples[at].valid = valid ? 1u : 0u;
    feed->count++;
    if(!feed->started || seq > feed->last_seq) {
        feed->last_seq = seq;
        feed->started = 1;
    }
    qeaf_shore_feed_recount(feed);
    return 1;
}

#endif /* VQEAF_QEAF_SHORE_H */
