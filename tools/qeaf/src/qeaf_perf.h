/* qeaf_perf.h - lightweight, env-gated timing for the QEAF runtime.
 *
 * QEAF_PERF=1 makes every translation unit that uses this header print one
 * line per second with avg and p95 (in microseconds) for its own metrics.
 * The same line is appended to QEAF_PERF_FILE (default
 * /opt/state/debug/qeaf_perf.log) so measurements survive app stdout being
 * redirected. Header-only: each TU gets its own registry.
 *
 * Zero cost when the env var is unset (qeaf_perf_on() is cached).
 */
#ifndef QEAF_PERF_H
#define QEAF_PERF_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define QEAF_PM_MAX 128

struct qeaf_pm {
    const char *name;
    uint32_t s[QEAF_PM_MAX];
    uint32_t n;
    uint64_t sum;
};

static inline int qeaf_perf_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("QEAF_PERF");
        on = (e && *e && strcmp(e, "0") != 0) ? 1 : 0;
    }
    return on;
}

static inline uint64_t qeaf_perf_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static inline void qeaf_pm_add(struct qeaf_pm *m, uint64_t us)
{
    if (!qeaf_perf_on() || m == NULL)
        return;
    if (m->n < QEAF_PM_MAX)
        m->s[m->n++] = (uint32_t)us;
    m->sum += us;
}

/* Writes " name:avg=..,p95=.." (no reset). */
static inline void qeaf_pm_emit(FILE *f, struct qeaf_pm *m)
{
    if (m->n == 0) {
        fprintf(f, " %s:0", m->name);
        return;
    }
    uint32_t a[QEAF_PM_MAX];
    memcpy(a, m->s, m->n * sizeof(uint32_t));
    /* Insertion sort: n <= 128, only once per second. */
    for (uint32_t i = 1; i < m->n; i++) {
        uint32_t v = a[i];
        int j = (int)i - 1;
        while (j >= 0 && a[j] > v) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = v;
    }
    uint32_t idx = (m->n * 95u) / 100u;
    if (idx >= m->n)
        idx = m->n - 1;
    fprintf(f, " %s:avg=%.1f,p95=%.1f", m->name,
            (double)m->sum / (double)m->n, (double)a[idx]);
}

static inline void qeaf_pm_reset(struct qeaf_pm *m)
{
    m->n = 0;
    m->sum = 0;
}

/* Call once per loop iteration; reports when a second has elapsed. */
static inline void qeaf_pm_report(const char *tag, uint64_t *last_ms,
                                 struct qeaf_pm *list, int count)
{
    if (!qeaf_perf_on())
        return;
    uint64_t now = qeaf_perf_us() / 1000u;
    if (now - *last_ms < 1000u)
        return;
    *last_ms = now;
    const char *path = getenv("QEAF_PERF_FILE");
    if (path == NULL || *path == 0)
        path = "/opt/state/debug/qeaf_perf.log";
    FILE *lf = path[0] ? fopen(path, "a") : NULL;
    printf("[perf] %s", tag);
    if (lf)
        fprintf(lf, "[perf] %s", tag);
    for (int i = 0; i < count; i++) {
        qeaf_pm_emit(stdout, &list[i]);
        if (lf)
            qeaf_pm_emit(lf, &list[i]);
        qeaf_pm_reset(&list[i]);
    }
    printf("\n");
    if (lf) {
        fprintf(lf, "\n");
        fclose(lf);
    }
    fflush(stdout);
}

#endif /* QEAF_PERF_H */
