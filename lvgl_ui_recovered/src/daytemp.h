#ifndef TOON_DAYTEMP_H
#define TOON_DAYTEMP_H
/*
 * daytemp: the average outdoor temperature of every day, ten years back, of the KNMI station nearest to the
 * weather location. For gas use corrected for the weather (degday.h, docs/DEGREE-DAYS-PLAN.md).
 *
 * The files come from the FreeToon server (server/daytemp/README.md), not from KNMI. The Toon picks the station
 * itself: its place is not sent. It keeps that station while the place stays the same and the server offers it;
 * another station would change every past winter a little.
 *
 * Nothing happens until a screen asks: no thread, no fetch, no file. daytemp_want() then reads the copy in
 * /mnt/data and, when that is behind, fetches a new one (15 KB, at most once an hour).
 */
#include "degday.h"

typedef enum {
    DAYTEMP_NONE = 0,       /* not asked for yet, or still busy the first time */
    DAYTEMP_OK,
    DAYTEMP_NO_PLACE,       /* the weather location is not known (yet) */
    DAYTEMP_TOO_FAR,        /* no station within DAYTEMP_MAX_KM */
    DAYTEMP_FAILED          /* server not reached, or a file that is not sound */
} daytemp_state_t;
#define DAYTEMP_MAX_KM 75

typedef struct {
    daytemp_state_t state;  /* how the last try went; an older copy can still be there: look at temps.n */
    int        busy;        /* a try is running */
    unsigned   data;        /* changes when the temperatures do */
    int        station;     /* KNMI's number, 0 = none */
    char       name[40];    /* "De Bilt" */
    dd_temps_t temps;       /* temps.n = 0: no temperatures */
} daytemp_t;

/* Any thread; returns at once. Call it when a screen that needs the temperatures opens, and while it is open. */
void daytemp_want(void);
/* What there is now. buf has room for DD_MAX_DAYS values, and out->temps points into it; NULL = only the rest (and
 * temps.n). Any thread. */
void daytemp_get(daytemp_t * out, short * buf);
/* Changes when daytemp_get() would give something else: a screen compares it each second. */
unsigned daytemp_version(void);

/* ---- for the web version, which cannot fetch by itself: GET /api/daytemp of its Toon (docs/API.md) ----
 *   daytemp-toon 1 <state> <busy> <station> <name>        then, when there are temperatures, a file as the server's:
 *   daytemp 1 260 20160101 4012 ... end */
#define DAYTEMP_TEXT_MAX 32768
int daytemp_text(char * out, size_t sz);           /* writes it; the length, or -1 when it does not fit */
int daytemp_from_text(const char * text);          /* takes it over; 0, or -1 when it is not sound (nothing changes) */

/* ---- for the host test ---- */
/* The station to use from the server's list: `keep` when it is still in the list (0 = none), else the nearest.
 * 1 = found, 0 = none within DAYTEMP_MAX_KM, -1 = not a sound list. */
int daytemp_pick(const char * list, double lat, double lon, int keep, int * station, char * name, int namesz);
#ifdef SIM
/* Another server and a fixed place, for `nettest`. */
void daytemp_sim(const char * base_url, double lat, double lon);
#endif

#endif /* TOON_DAYTEMP_H */
