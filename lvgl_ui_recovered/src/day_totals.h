#ifndef TOON_DAY_TOTALS_H
#define TOON_DAY_TOTALS_H
/*
 * Today's totals for a house with solar panels: what the panels made and what the house itself used (BACKLOG #147).
 *
 * The sum and its rules are in day_balance.h. The counters at 00:00 are taken by a thread, all at the same moment just
 * after midnight, and kept in freetoon_daytotals.txt for a restart later that day. Without that file (the first day,
 * or a Toon that was off at midnight) they come from the history at 00:00 as far as it has them: with a P1 meter it has
 * no export, so the house's use then starts the next day.
 *
 * With a home battery (chosen in Energiestroom) the house's use is not known: what went into the battery would count
 * as used. A client Toon shows its master's totals (state frame: day_solar, day_house, day_in, day_out).
 */
typedef struct {
    float sun_kwh;      /* made by the panels today, < 0 = not known */
    float house_kwh;    /* used by the house today, < 0 = not known */
    float in_kwh;       /* bought from the grid today, < 0 = not known (a house without solar panels: never) */
    float out_kwh;      /* delivered back today, < 0 = not known */
} day_totals_t;

/* Any thread; cheap (no I/O). */
void day_totals_get(day_totals_t * out);
/* A client Toon: its master's values, < 0 = not known; battery: the master has a home battery. */
void day_totals_master(const day_totals_t * t, int battery);
/* A home battery is chosen in Energiestroom, here or on the master: then what the house uses is not known. */
int  day_totals_battery(void);
/* The thread, once at the start (not on a client). 0 = ok. */
int  day_totals_start(void);

#endif
