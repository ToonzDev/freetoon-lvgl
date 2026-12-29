#ifndef TOON_NIGHTUSE_H
#define TOON_NIGHTUSE_H
/*
 * nightuse: what a house uses while everybody sleeps ("sluipverbruik"), from the electricity counters (docs/BACKLOG.md
 * 153). Only the calculation: no LVGL, network or files.
 *
 *   a night   = the lowest hour between 0:00 and 6:00 (local time), in W. With solar panels 0:00 to 5:00, all year:
 *               the sun is up before six in summer. It is called after its morning.
 *   normal    = the highest of the medians of the three blocks of 28 nights before it. The highest, else every
 *               holiday is followed by a false alarm.
 *   the quick check   the last 4 nights all more than 15 % and 25 W above normal
 *   the slow check    the last 28 nights together more than 10 % and 25 W above the blocks before them, and the
 *                     last 14 too: a rise that is small, but stays
 * Tuned on five years of a real house: three quick messages and one slow one.
 *
 * Whole numbers: the Toon 1 has no FPU.
 */
#include "degday.h"     /* dd_day(), dd_date(), hist_pt_t */

#define NU_NONE   (-1)                  /* no reading */
#define NU_BLOCK  28
#define NU_BACK   (NU_BLOCK * 4)        /* nights before a day that its judgement looks at */

/* ---- from counter to nights ---- */
/* Adds the rises of one counter (Wh, hourly readings, oldest first) to use[0..nh-1]: hour h0 + i since 1970, in Wh.
 * Start with NU_NONE everywhere; call it once per tariff. Gaps, a drop and more than 20 kWh in an hour do not count. */
void nu_add_counter(const hist_pt_t * r, int n, long h0, int nh, int * use);
/* The night before the morning of `day` (dd_day), up to `until` o'clock: its lowest hour in W, NU_NONE when more than
 * one hour is missing. An hour of exactly 0 is missing too: a meter that is not read stands still. */
int  nu_night(const int * use, long h0, int nh, int day, int until);

/* ---- the nights ---- */
typedef struct {
    int first;                          /* day number of w[0] */
    int n;
    const short * w;                    /* W, NU_NONE = no reading */
} nu_nights_t;

int  nu_get(const nu_nights_t * t, int day);
/* The median from day `from` up to `to` (not included) and how many nights it is made of; NU_NONE below `need`. */
int  nu_median(const nu_nights_t * t, int from, int to, int need, int * count);
/* Normal for the nights from `day` on. blocks: how many of the three must have readings (1 or 2). */
int  nu_normal(const nu_nights_t * t, int day, int blocks);

typedef enum {
    NU_NEW,                             /* too few nights to know what is normal */
    NU_SAME,
    NU_LESS,
    NU_MORE,                            /* the last night, or more of them: `since` */
    NU_LASTING                          /* the slow check */
} nu_kind_t;
typedef enum { NU_QUIET, NU_QUICK, NU_SLOW } nu_alarm_t;
typedef struct {
    int        now;                     /* the last night, W */
    int        normal;                  /* W; for NU_LASTING what it was before the last 28 nights */
    nu_kind_t  kind;
    int        pct;                     /* compared with normal; NU_LASTING: the last 14 nights */
    int        since;                   /* NU_MORE: the first of the nights above it, a day number */
    nu_alarm_t alarm;
    int        more;                    /* with an alarm: how many W above normal */
} nu_state_t;
/* What the night before the morning of `day` says. */
void nu_judge(const nu_nights_t * t, int day, nu_state_t * out);

/* ---- the message ---- */
/* 1 = tell it: there is an alarm and the last message was long enough ago. told: its day, 0 = never. */
#define NU_AGAIN_QUICK 28               /* days; by then the new level has become normal */
#define NU_AGAIN_SLOW  56
int  nu_tell(const nu_state_t * s, int day, int told);
/* 1 = the message can go: the last four nights are back at what was normal then. */
int  nu_over(const nu_nights_t * t, int day, int told_normal);

/* ---- months and years ---- */
/* The median of a month; the month of day `last` needs 5 nights, the others 10. */
int  nu_month(const nu_nights_t * t, int year, int month, int last);
/* The median of a year up to and including day `last`, and in *before that of the year before it over the same
 * dates; NU_NONE when fewer than 8 in 10 of this year's nights have a reading on the same date in that year. */
int  nu_year(const nu_nights_t * t, int year, int last, int * before);
/* now compared with then in %, rounded; then > 0 */
int  nu_pct(int now, int then);

#endif /* TOON_NIGHTUSE_H */
