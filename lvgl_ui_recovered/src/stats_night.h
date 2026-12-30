#ifndef TOON_STATS_NIGHT_H
#define TOON_STATS_NIGHT_H
/*
 * stats_night: the numbers behind Statistieken > Elektriciteit > Sluipverbruik, and the message when a house starts to
 * use more at night (docs/BACKLOG.md 153). Reads the hourly electricity counters and works out every night
 * (nightuse.h) on a worker thread: first the last months, so there is something to see, then the years before them.
 */
#include "nightuse.h"

#define SNI_MAX 1830                    /* nights: the hourly history keeps five years */

typedef struct {
    int   done;                         /* the last months are in */
    int   all;                          /* and the years before them */
    int   failed;                       /* the history cannot be read (a client whose master is off): it tries again */
    int   still;                        /* the last weeks: nights in which the meter stood still (a home battery) */
    int   until;                        /* the nights run from 0 to this hour: 6, or 5 with solar panels */
    int   last;                         /* the last night, a day number: that of w[SNI_MAX - 1] */
    int   oldest;                       /* the first night with a reading, 0 = none */
    short w[SNI_MAX];                   /* W, NU_NONE = no reading */
} snight_t;

void     snight_want(int all);          /* when the view opens, and every second while it is open; returns at once */
void     snight_get(snight_t * out);
unsigned snight_version(void);          /* changes when snight_get() may give something else */
nu_nights_t snight_nights(const snight_t * s);

/* For the monthly report (month_report.h), on its own thread: the nights of the mornings from .. from + n - 1 into w;
 * waits for the history. until: snight_until(). 0 = ok, -1 = the history cannot be read. */
int      snight_until(void);
int      snight_read(int from, int n, int until, short * w);

/* Every morning after seven: a message in Berichten when the house uses more at night than it did
 * (settings.night_check). Not on a client: its master tells it. main.c / sim.c. */
void     snight_start(void);
void     snight_message(const nu_state_t * s, char * out, size_t n);       /* the text of that message */
void     snight_message_clear(void);                                       /* the switch goes off */

#ifdef SIM
/* A made-up house, no history needed: "more" (since a week), "lasting", "same", "less", "new" (12 nights), "battery",
 * "failed", "loading"; NULL = the real thing. */
void     snight_sim(const char * kind);
int      snight_sim_morning(void);      /* the morning check, now: 1 = a message was raised, -1 = taken away */
#endif

#endif /* TOON_STATS_NIGHT_H */
