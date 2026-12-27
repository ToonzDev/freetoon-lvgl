#ifndef TOON_DEGDAY_H
#define TOON_DEGDAY_H
/*
 * degday: gas use corrected for the weather, in m3 per weighted degree day
 * (docs/DEGREE-DAYS-PLAN.md). Only the calculation: no LVGL, network or files.
 *
 *   weighted degree days of a day = max(0, 18 - average outdoor temperature)
 *                                   x 1.1 (Nov-Feb), 1.0 (Mar, Oct), 0.8 (Apr-Sep)
 *   figure of a period            = (gas - baseload x days) / weighted degree days
 *
 * A day is a day number: whole days since 1 Jan 1970, in UTC. KNMI's days and
 * the history's "10yrdays" bins both run from 0 to 24 h UTC, so they match. A
 * bin is labelled with its END: the reading at ts is the meter at the start of
 * day ts / 86400.
 *
 * Only stretches between two meter readings count of which every day has a
 * temperature. A gap, or a meter that was replaced, so drops out of the gas AND
 * the degree days, and does not bend the figure.
 *
 * Whole numbers where it matters: the Toon 1 has no FPU.
 */
#include "hist.h"       /* hist_pt_t */

/* ---- dates ---- */
int  dd_day(int y, int m, int d);                         /* day number; 29 Feb in a normal year = 1 Mar */
void dd_date(int day, int * y, int * m, int * d);

/* ---- temperatures ---- */
#define DD_NO_TEMP   (-32768)
#define DD_MAX_DAYS  4096                                 /* a good 11 years; the history keeps 10 */
typedef struct {
    int first;                                            /* day number of t[0] */
    int n;
    const short * t;                                      /* daily averages in 0.1 °C, DD_NO_TEMP = unknown */
} dd_temps_t;

/* Reads the server's file for one station (server/daytemp/README.md) into out[0..max-1]. Returns the number of
 * days and fills *first and *station, or -1 for anything that is not a whole, sound file (cut off, a value
 * outside -30..+40 °C, more days than fit): then keep what you had. */
int dd_parse_temps(const char * text, short * out, int max, int * first, int * station);

/* Weighted degree days of one day in hundredths; t10 in 0.1 °C, month 1..12. */
int dd_weighted(int t10, int month);

/* ---- a period ---- */
typedef struct {
    double gas;                                           /* m3, over the days that count */
    long   gd;                                            /* weighted degree days x 100, over the same days */
    int    days;                                          /* days that count */
    int    span;                                          /* days in the period */
} dd_sum_t;

/* Day from (included) up to day to (not included). r = "10yrdays" readings of gas_quantity in litres, oldest
 * first, NaN = none. t NULL = the gas only. */
void dd_sum(const hist_pt_t * r, int n, const dd_temps_t * t, int from, int to, dd_sum_t * out);

/* m3 per weighted degree day; base = baseload in m3 per day (< 0 = none). NaN when less than DD_MIN_COVER % of
 * the period counts, or it was hardly cold (< DD_MIN_GD weighted degree days). */
#define DD_MIN_COVER  80
#define DD_MIN_GD     60
double dd_figure(const dd_sum_t * s, double base);

/* Hot water and cooking for the winter that starts in `year`, in m3 per day: the average of July and August in
 * the summer before it, else in the nearest summer that is complete enough; -1 when there is none at all (then
 * there is none for any winter, so winters stay comparable). */
double dd_baseload(const hist_pt_t * r, int n, int year);

/* ---- a winter: October to April ---- */
#define DD_WINTER_MONTHS 7
typedef struct {
    int      year;                                        /* the year it starts in: 2026 = winter 2026/2027 */
    int      upto;                                        /* counted up to this day (not included) */
    double   base;                                        /* dd_baseload() */
    dd_sum_t month[DD_WINTER_MONTHS];                     /* Oct .. Apr */
    dd_sum_t total;
} dd_winter_t;

/* Up to which day (not included) both a meter reading and a temperature are known; 0 = nothing. */
int  dd_known_upto(const hist_pt_t * r, int n, const dd_temps_t * t);
/* The winter that starts in `year`, up to day upto (not included; pass dd_known_upto()). */
void dd_winter(const hist_pt_t * r, int n, const dd_temps_t * t, int year, int upto, dd_winter_t * out);
/* The winter before `cur`, up to the same date. */
void dd_winter_before(const hist_pt_t * r, int n, const dd_temps_t * t, const dd_winter_t * cur, dd_winter_t * out);

/* May a difference between two winters be shown, and how? The figure also moves with sun, wind, visitors and a
 * week away: measured, not guessed (see the plan). */
#define DD_MIN_COMPARE_DAYS 56                            /* 8 weeks */
#define DD_SAME_PCT         10
typedef enum {
    DD_CMP_NONE = 0,                                      /* no figure for one of the two */
    DD_CMP_SHORT,                                         /* less than 8 weeks: "nog te kort om te vergelijken" */
    DD_CMP_SAME,                                          /* within 10 %: "ongeveer gelijk" */
    DD_CMP_LESS,                                          /* clearly less gas for the same cold */
    DD_CMP_MORE
} dd_cmp_t;
/* *pct = the difference in % (negative = less), filled for SAME, LESS and MORE. */
dd_cmp_t dd_compare(const dd_winter_t * cur, const dd_winter_t * prev, double * pct);

#endif /* TOON_DEGDAY_H */
