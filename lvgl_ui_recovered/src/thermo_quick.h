#ifndef TOON_THERMO_QUICK_H
#define TOON_THERMO_QUICK_H
#include <time.h>
/* Quick thermostat actions (thermo_quick.c): Boost +1 °C for an hour, and a
 * holiday (Away, held) until a return time. Idea: Lourens Meek (PR #16). */
int  thermo_boost_active(void);
int  thermo_boost_start(void);
void thermo_boost_stop(void);
int  thermo_holiday_active(void);
int  thermo_holiday_start(time_t until);
void thermo_holiday_stop(void);
/* "Vandaag/morgen als...": the program of another day, for today (from now) or tomorrow, until the
 * midnight after. One choice at a time. set = chosen (maybe still tomorrow), running = it is that day now,
 * usable = the program is on (not Handmatig) and no holiday. A change from outside (app, web) stops it. */
int    thermo_dayas_set(void);
int    thermo_dayas_running(void);
int    thermo_dayas_usable(void);
int    thermo_dayas_start(int day, int tomorrow);   /* day 0 = Monday .. 6; tomorrow 0/1; -1 when not possible */
void   thermo_dayas_stop(void);
time_t thermo_day_start(int days_ahead);
/* The day whose program it follows (0 = Monday .. 6 = Sunday). */
int    thermo_dayas_day(void);
void thermo_quick_tick(void);     /* UI idle tick: ends boost / holiday on time */
#endif
