/*
 * day_balance.h: the house's own electricity use today, from counters (BACKLOG #147).
 *
 *   house = bought from the grid + made by the panels - delivered back
 *
 * Each is a counter now minus the same counter at 00:00. Pure code without I/O, used by day_totals.c and tested on the
 * host by tests/day_balance_test.c. When one of the three is not known the answer is "not known": a missing export
 * counter would make the use too high, a missing solar counter too low.
 */
#ifndef TOON_DAY_BALANCE_H
#define TOON_DAY_BALANCE_H

#include <math.h>

/* Counters in Wh, NAN = not known. */
typedef struct {
    double in_nt, in_lt;      /* import, normal and low tariff */
    double out_nt, out_lt;    /* export */
    double sun;               /* production, all solar sources (solar_rrd.c) */
} day_regs_t;

#define DAY_MAX_WH      300000.0   /* more in a day is another meter, not use (as energy.c's ELEC_MAX_DAY_KWH) */
#define DAY_FIRST_WH    100000.0   /* a counter without a 00:00 value that is below this started today */

/* The rise of one counter since 00:00; NAN = not known. */
static inline double day_rise(double now, double at0) {
    if (isnan(now)) return NAN;
    if (isnan(at0)) return now <= DAY_FIRST_WH ? now : NAN;
    double d = now - at0;
    return d >= -0.5 && d <= DAY_MAX_WH ? (d > 0 ? d : 0) : NAN;
}

/* Two tariffs together. A register that is not there now nor at 00:00 (a meter with one tariff, or nothing delivered
 * in the low hours yet) counts as 0; none of the two there = not known. */
static inline double day_rise2(double nt, double lt, double nt0, double lt0) {
    if (isnan(nt) && isnan(lt)) return NAN;
    double a = isnan(nt) && isnan(nt0) ? 0 : day_rise(nt, nt0);
    double b = isnan(lt) && isnan(lt0) ? 0 : day_rise(lt, lt0);
    return a + b;                               /* NAN when either is */
}

/* bought + made - delivered since 00:00 in Wh, NAN = one of them is not known. */
static inline double day_house_sum(const day_regs_t * now, const day_regs_t * at0) {
    double in  = day_rise2(now->in_nt, now->in_lt, at0->in_nt, at0->in_lt);
    double out = day_rise2(now->out_nt, now->out_lt, at0->out_nt, at0->out_lt);
    double sun = isnan(at0->sun) ? NAN : day_rise(now->sun, at0->sun);
    return in + sun - out;
}
/* The house's use since 00:00 in Wh, NAN = not known. */
static inline double day_house_wh(const day_regs_t * now, const day_regs_t * at0) {
    double h = day_house_sum(now, at0);
    if (isnan(h) || h < -500.0) return NAN;     /* clearly below 0: the counters do not belong together */
    return h > 0 ? h : 0;                       /* a little below 0: the meters are read some seconds apart */
}

/* An inverter's app gives a new solar counter only every few minutes, while the meter counts what is delivered at once:
 * in between the sum goes down, and it jumps back at the next solar reading. The use of a day never goes down, so as
 * long as the solar counter stands still the highest value stays. Each new solar reading starts afresh, so a value
 * that was too high does not stay. */
typedef struct { double sun, wh; } day_hold_t;  /* start with { NAN, NAN }, also at a new day */
static inline double day_house_hold(day_hold_t * k, const day_regs_t * now, const day_regs_t * at0) {
    if (isnan(day_house_sum(now, at0))) return NAN;
    double v = day_house_wh(now, at0);
    if (k->sun == now->sun && !isnan(k->wh) && !(v > k->wh)) return k->wh;
    k->sun = now->sun;
    k->wh = v;
    return v;
}

#endif
