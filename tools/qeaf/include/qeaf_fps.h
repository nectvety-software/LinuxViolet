/* qeaf_fps.h - frame-time and FPS measurement for games.
 *
 * A rolling window of frame durations with the numbers a performance test
 * needs: min / average / max, p50 / p95 / p99, worst frame, jank count over a
 * budget, lifetime average and a pass/fail helper.
 *
 * Header-only C11, freestanding: no libc, no allocation. The window is a
 * fixed ring so a frame costs one store and the percentile sort only runs
 * when asked.
 */
#ifndef VQEAF_QEAF_FPS_H
#define VQEAF_QEAF_FPS_H

#include <stddef.h>
#include <stdint.h>

#define QEAF_FPS_WINDOW 120
#define QEAF_FPS_BUDGET_MS 16u
#define QEAF_FPS_MAX_MS 1000u

typedef struct {
    uint32_t frame_ms[QEAF_FPS_WINDOW];
    int32_t head;
    int32_t count;
    uint32_t last_ms;
    uint32_t frames;
    uint32_t jank;
    uint32_t budget_ms;
    uint32_t worst_ms;
    uint64_t total_ms;
    uint8_t started;
} qeaf_fps_t;

static inline qeaf_fps_t qeaf_fps(uint32_t budget_ms)
{
    qeaf_fps_t fps;
    for(size_t i = 0; i < sizeof(fps); i++) ((uint8_t *)&fps)[i] = 0;
    fps.budget_ms = budget_ms == 0 ? QEAF_FPS_BUDGET_MS : budget_ms;
    return fps;
}

static inline void qeaf_fps_reset(qeaf_fps_t *fps, uint32_t budget_ms)
{
    if(fps == NULL) return;
    *fps = qeaf_fps(budget_ms);
}

/* Records one measured frame duration and returns it. */
static inline uint32_t qeaf_fps_sample(qeaf_fps_t *fps, uint32_t frame_ms)
{
    if(fps == NULL) return 0;
    if(frame_ms > QEAF_FPS_MAX_MS) frame_ms = QEAF_FPS_MAX_MS;
    fps->frame_ms[fps->head] = frame_ms;
    fps->head = (fps->head + 1) % QEAF_FPS_WINDOW;
    if(fps->count < QEAF_FPS_WINDOW) fps->count++;
    fps->frames++;
    fps->total_ms += frame_ms;
    if(frame_ms > fps->budget_ms) fps->jank++;
    if(frame_ms > fps->worst_ms) fps->worst_ms = frame_ms;
    return frame_ms;
}

/* Records a frame from a monotonic timestamp; 0 on the first call. */
static inline uint32_t qeaf_fps_push(qeaf_fps_t *fps, uint32_t now_ms)
{
    if(fps == NULL) return 0;
    if(!fps->started) {
        fps->started = 1;
        fps->last_ms = now_ms;
        return 0;
    }
    uint32_t delta = now_ms - fps->last_ms;
    fps->last_ms = now_ms;
    return qeaf_fps_sample(fps, delta);
}

/* 0 = oldest sample still in the window. */
static inline uint32_t qeaf_fps_at(const qeaf_fps_t *fps, int32_t index)
{
    if(fps == NULL || index < 0 || index >= fps->count) return 0;
    int32_t oldest = (fps->head - fps->count + QEAF_FPS_WINDOW) % QEAF_FPS_WINDOW;
    return fps->frame_ms[(oldest + index) % QEAF_FPS_WINDOW];
}

static inline uint32_t qeaf_fps_min_ms(const qeaf_fps_t *fps)
{
    if(fps == NULL || fps->count == 0) return 0;
    uint32_t low = qeaf_fps_at(fps, 0);
    for(int32_t i = 1; i < fps->count; i++) {
        uint32_t value = qeaf_fps_at(fps, i);
        if(value < low) low = value;
    }
    return low;
}

static inline uint32_t qeaf_fps_max_ms(const qeaf_fps_t *fps)
{
    if(fps == NULL || fps->count == 0) return 0;
    uint32_t high = qeaf_fps_at(fps, 0);
    for(int32_t i = 1; i < fps->count; i++) {
        uint32_t value = qeaf_fps_at(fps, i);
        if(value > high) high = value;
    }
    return high;
}

static inline uint32_t qeaf_fps_avg_ms(const qeaf_fps_t *fps)
{
    uint64_t sum = 0;
    if(fps == NULL || fps->count == 0) return 0;
    for(int32_t i = 0; i < fps->count; i++) sum += qeaf_fps_at(fps, i);
    return (uint32_t)(sum / (uint32_t)fps->count);
}

/* Lifetime average over every frame, not just the window. */
static inline uint32_t qeaf_fps_lifetime_avg_ms(const qeaf_fps_t *fps)
{
    if(fps == NULL || fps->frames == 0) return 0;
    return (uint32_t)(fps->total_ms / fps->frames);
}

/* 0..100, nearest-rank over a sorted copy of the window. */
static inline uint32_t qeaf_fps_percentile(const qeaf_fps_t *fps,
                                           int32_t percent)
{
    uint32_t sorted[QEAF_FPS_WINDOW];
    if(fps == NULL || fps->count == 0) return 0;
    if(percent < 0) percent = 0;
    if(percent > 100) percent = 100;
    for(int32_t i = 0; i < fps->count; i++) sorted[i] = qeaf_fps_at(fps, i);
    for(int32_t i = 1; i < fps->count; i++) {
        uint32_t value = sorted[i];
        int32_t j = i - 1;
        while(j >= 0 && sorted[j] > value) {
            sorted[j + 1] = sorted[j];
            j--;
        }
        sorted[j + 1] = value;
    }
    int32_t index = (percent * (fps->count - 1) + 50) / 100;
    return sorted[index];
}

/* Frames per second, Q16.16. */
static inline uint32_t qeaf_fps_q16(const qeaf_fps_t *fps)
{
    uint32_t average = qeaf_fps_avg_ms(fps);
    if(average == 0) return 0;
    return (uint32_t)(((uint64_t)1000 << 16) / average);
}

static inline uint32_t qeaf_fps_jank(const qeaf_fps_t *fps)
{
    return fps != NULL ? fps->jank : 0;
}

/* Pass when the window has enough samples and both limits hold. */
static inline int qeaf_fps_pass(const qeaf_fps_t *fps, uint32_t max_avg_ms,
                                uint32_t max_p99_ms)
{
    if(fps == NULL || fps->count < 2) return 0;
    return qeaf_fps_avg_ms(fps) <= max_avg_ms &&
           qeaf_fps_percentile(fps, 99) <= max_p99_ms;
}

/* "60.1fps 16.6ms p95=18 max=24 jank=0" */
static inline char *qeaf_fps_format(char *out, size_t capacity,
                                    const qeaf_fps_t *fps)
{
    char buf[96];
    char *p = buf;
    if(out == NULL || capacity == 0) return out;
    uint32_t average = qeaf_fps_avg_ms(fps);
    uint32_t fps10 = average > 0 ? (uint32_t)((10000u + average / 2) / average)
                                : 0;
    {
        char digits[12];
        int n = 0;
        uint32_t value = fps10 / 10;
        if(value == 0) digits[n++] = '0';
        while(value > 0) {
            digits[n++] = (char)('0' + value % 10);
            value /= 10;
        }
        while(n > 0) *p++ = digits[--n];
    }
    *p++ = '.';
    *p++ = (char)('0' + fps10 % 10);
    *p++ = 'f';
    *p++ = 'p';
    *p++ = 's';
    *p++ = ' ';
    {
        char digits[12];
        int n = 0;
        uint32_t value = average;
        if(value == 0) digits[n++] = '0';
        while(value > 0) {
            digits[n++] = (char)('0' + value % 10);
            value /= 10;
        }
        while(n > 0) *p++ = digits[--n];
    }
    *p++ = 'm';
    *p++ = 's';
    *p++ = ' ';
    *p++ = 'p';
    *p++ = '9';
    *p++ = '5';
    *p++ = '=';
    {
        char digits[12];
        int n = 0;
        uint32_t value = qeaf_fps_percentile(fps, 95);
        if(value == 0) digits[n++] = '0';
        while(value > 0) {
            digits[n++] = (char)('0' + value % 10);
            value /= 10;
        }
        while(n > 0) *p++ = digits[--n];
    }
    *p++ = ' ';
    *p++ = 'm';
    *p++ = 'a';
    *p++ = 'x';
    *p++ = '=';
    {
        char digits[12];
        int n = 0;
        uint32_t value = qeaf_fps_max_ms(fps);
        if(value == 0) digits[n++] = '0';
        while(value > 0) {
            digits[n++] = (char)('0' + value % 10);
            value /= 10;
        }
        while(n > 0) *p++ = digits[--n];
    }
    *p++ = ' ';
    *p++ = 'j';
    *p++ = 'a';
    *p++ = 'n';
    *p++ = 'k';
    *p++ = '=';
    {
        char digits[12];
        int n = 0;
        uint32_t value = qeaf_fps_jank(fps);
        if(value == 0) digits[n++] = '0';
        while(value > 0) {
            digits[n++] = (char)('0' + value % 10);
            value /= 10;
        }
        while(n > 0) *p++ = digits[--n];
    }
    *p = '\0';
    size_t i = 0;
    while(buf[i] != '\0' && i + 1 < capacity) {
        out[i] = buf[i];
        i++;
    }
    out[i] = '\0';
    return out;
}

#endif /* VQEAF_QEAF_FPS_H */
