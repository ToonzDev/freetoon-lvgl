/*
 * hist_retry.h — a history write that is refused is tried again shortly after.
 *
 * hcb_rrd refuses a write to a bin it has not closed yet ("trying to write
 * <ts> which is after RRA range"), and it only moves on to the next bin with
 * its own step just after the mark. The pollers write on their first tick
 * after the mark: when that falls in the same second, the write can come first
 * and the value was lost (seen on a Toon 1: about 1% of the 5-minute power
 * values, now and then an hour or a day). gas_quantity steps 60 s later
 * (sampleOffset, see gas_rewrite.h), so its write of the day was always too
 * early: the day kept hcb_rrd's own sample.
 *
 * So: again 5, 15 and 90 s after the first try, with the same value; then it
 * is dropped. One queue per writing thread, no locking. Header-only; tested by
 * tests/hist_retry_test.c.
 */
#ifndef HIST_RETRY_H
#define HIST_RETRY_H
#include "hist.h"

#define HIST_RETRY_MAX 12      /* more than one round of writes at midnight */

typedef struct {
    struct {
        const char * series, * res;   /* string constants; series NULL = free */
        long   ts, first;             /* the bin, and when it was first tried */
        double v;
        int    tries;                 /* tries again so far */
    } e[HIST_RETRY_MAX];
} hist_retry_t;

static inline long hist_retry_delay(int tries) { return tries == 0 ? 5 : tries == 1 ? 15 : 90; }

/* Write now; refused = remember it. series and res must be string constants. */
static inline void hist_put_retry(hist_retry_t * q, long now, const char * series, const char * res, long ts, double v) {
    if (v != v || hist_put(series, res, ts, v) == 0) return;       /* NaN: nothing to write */
    for (int i = 0; i < HIST_RETRY_MAX; i++) {
        if (q->e[i].series) continue;
        q->e[i].series = series; q->e[i].res = res;
        q->e[i].ts = ts; q->e[i].v = v;
        q->e[i].first = now; q->e[i].tries = 0;
        return;
    }
}

/* Every tick: what is due. A clock that was set back drops the entry. */
static inline void hist_retry_run(hist_retry_t * q, long now) {
    for (int i = 0; i < HIST_RETRY_MAX; i++) {
        if (!q->e[i].series) continue;
        if (now >= q->e[i].first && now < q->e[i].first + hist_retry_delay(q->e[i].tries)) continue;
        if (now < q->e[i].first || hist_put(q->e[i].series, q->e[i].res, q->e[i].ts, q->e[i].v) == 0 ||
            ++q->e[i].tries >= 3)
            q->e[i].series = 0;
    }
}

/* Forget the writes of one series, or of all (NULL): its source changed. */
static inline void hist_retry_drop(hist_retry_t * q, const char * series) {
    for (int i = 0; i < HIST_RETRY_MAX; i++) {
        const char * a = q->e[i].series, * b = series;
        if (!a) continue;
        while (b && *a && *a == *b) { a++; b++; }
        if (!b || *a == *b) q->e[i].series = 0;
    }
}

#endif /* HIST_RETRY_H */
