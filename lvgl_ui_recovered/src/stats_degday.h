#ifndef TOON_STATS_DEGDAY_H
#define TOON_STATS_DEGDAY_H
/*
 * stats_degday: the numbers behind Statistieken > Gas > Per graaddag (docs/DEGREE-DAYS-PLAN.md). Reads the gas
 * history and the daily temperatures (daytemp.h) and works out every winter (degday.h), on a worker thread: ten
 * years of days, and a Toon 1 has no FPU. The screen only asks and draws.
 */
#include "daytemp.h"

#define SDD_MAX 11                      /* winters: the history keeps ten years */

typedef struct {
    int    year;                        /* the year it starts in: 2026 = winter 2026/27 */
    int    upto;                        /* day number, not included: 1 May, or what is known of the running winter */
    int    running;
    double fig;                         /* m3 per weighted degree day; NaN = too little */
    double gas, gd;                     /* m3 and weighted degree days it is made of */
    double month[DD_WINTER_MONTHS];     /* Oct .. Apr, NaN = no bar */
    double before[DD_WINTER_MONTHS];    /* the winter before; the running month over the same dates */
    double fig_before;                  /* the winter before over the same dates; NaN = none */
    dd_cmp_t cmp;
    double pct;                         /* the difference, for DD_CMP_SAME, _LESS and _MORE */
} sdd_winter_t;

typedef struct {
    daytemp_state_t temp_state;         /* why there are no temperatures, when `temps` is 0 */
    int  temps;                         /* there are temperatures */
    int  done;                          /* the winters have been worked out */
    int  gas;                           /* there is a gas history */
    int  failed;                        /* it cannot be read (a client whose master is off): it tries again */
    char station[40];                   /* "De Bilt" */
    int  n;
    sdd_winter_t w[SDD_MAX];            /* oldest first */
} sdd_t;

void     sdd_want(void);                /* when the view opens, and every second while it is open; returns at once */
void     sdd_get(sdd_t * out);
unsigned sdd_version(void);             /* changes when sdd_get() may give something else */

#ifdef SIM
/* A made-up house and weather up to a fixed day, no network: "full", "short" (mid October), "first" (no winter
 * before this one), "nogas", "far", "noplace", "failed", "loading"; NULL = the real thing. */
void sdd_sim(const char * kind);
#endif

#endif /* TOON_STATS_DEGDAY_H */
