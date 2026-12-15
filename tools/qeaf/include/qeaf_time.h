/* QEAF v7 time helpers.
 *
 * The v7 table exposes a monotonic millisecond clock. A v7 module may also
 * export on_tick(handle, now_ms, dt_ms); the host calls it at roughly 60 Hz.
 * These helpers turn that callback into a fixed-step accumulator so physics and
 * animation stay deterministic even when the host is busy or paused.
 *
 * Header-only and freestanding, like qeaf_game.h.
 */
#ifndef VQEAF_QEAF_TIME_H
#define VQEAF_QEAF_TIME_H

#include "qeaf_api.h"

typedef struct {
    uint64_t last_ms;
    uint32_t dt_ms;
    int primed;
} qeaf_time_clock_t;

/* The host passed us a v7 table with a clock entry. */
static inline int qeaf_time_available(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v7 *v7 = qeaf_api_v7(api);
    return v7 != 0 && v7->now_ms != 0;
}

/* Monotonic milliseconds, or 0 when the host is v6-only. */
static inline uint64_t qeaf_time_now_ms(const qeaf_app_api_v6 *api)
{
    const qeaf_app_api_v7 *v7 = qeaf_api_v7(api);
    if(v7 == 0 || v7->now_ms == 0) return 0;
    return v7->now_ms();
}

static inline void qeaf_time_begin(qeaf_time_clock_t *clock)
{
    if(clock == 0) return;
    clock->last_ms = 0;
    clock->dt_ms = 0;
    clock->primed = 0;
}

/* Returns the elapsed milliseconds since the previous call. The first call
 * returns 0 and only seeds the clock. Values above max_dt are clamped so a
 * background pause cannot create a catch-up spiral. */
static inline uint32_t qeaf_time_dt(qeaf_time_clock_t *clock, uint64_t now_ms,
                                    uint32_t max_dt)
{
    if(clock == 0) return 0;
    if(!clock->primed) {
        clock->primed = 1;
        clock->last_ms = now_ms;
        clock->dt_ms = 0;
        return 0;
    }
    if(now_ms <= clock->last_ms) {
        clock->dt_ms = 0;
        return 0;
    }
    uint64_t delta = now_ms - clock->last_ms;
    if(max_dt > 0 && delta > max_dt) delta = max_dt;
    clock->last_ms = now_ms;
    clock->dt_ms = (uint32_t)delta;
    return clock->dt_ms;
}

/* Fixed-step accumulator. Call qeaf_time_steps_add() with the dt from
 * on_tick; it returns how many whole simulation steps to run. The remainder is
 * retained, and catch-up is clamped. */
typedef struct {
    uint32_t step_ms;
    uint32_t max_catchup_ms;
    uint32_t accumulator_ms;
    uint32_t clock_ms;
    uint32_t steps;
} qeaf_time_steps_t;

static inline void qeaf_time_steps_begin(qeaf_time_steps_t *steps,
                                         uint32_t step_ms,
                                         uint32_t max_catchup_ms)
{
    if(steps == 0) return;
    steps->step_ms = step_ms > 0 ? step_ms : 16u;
    steps->max_catchup_ms = max_catchup_ms > 0 ? max_catchup_ms : 250u;
    steps->accumulator_ms = 0;
    steps->clock_ms = 0;
    steps->steps = 0;
}

static inline uint32_t qeaf_time_steps_add(qeaf_time_steps_t *steps,
                                           uint32_t dt_ms)
{
    if(steps == 0 || dt_ms == 0) return 0;
    if(dt_ms > steps->max_catchup_ms) dt_ms = steps->max_catchup_ms;
    steps->accumulator_ms += dt_ms;
    uint32_t count = steps->accumulator_ms / steps->step_ms;
    if(count == 0) return 0;
    steps->accumulator_ms -= count * steps->step_ms;
    steps->steps += count;
    steps->clock_ms += count * steps->step_ms;
    return count;
}

#endif /* VQEAF_QEAF_TIME_H */
