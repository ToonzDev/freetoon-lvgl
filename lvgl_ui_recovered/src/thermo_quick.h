#ifndef TOON_THERMO_QUICK_H
#define TOON_THERMO_QUICK_H
#include <time.h>
/* Quick thermostat actions (thermo_quick.c): Boost +1 °C for an hour, and a
 * holiday (Away, held) until a return time. Idea: Lourens Meek (PR #16). */
int  thermo_boost_active(void);
int  thermo_boost_start(void);
void thermo_boost_stop(void);
/* The boost ends without going back: +/- (or a stand) took over, so the new temperature stays until the next change. */
void thermo_boost_forget(void);
/* The boost runs and the setpoint is still its own: not after another stand, the program's next switch or the app changed it
 * (the clock then goes on until the hour is over, and nothing is put back). For what the tiles show. */
int  thermo_boost_holds(void);
int  thermo_boost_minutes(void);      /* minutes left (rounded up), 0 when none */
int  thermo_holiday_active(void);
int  thermo_holiday_start(time_t until);
void thermo_holiday_stop(void);
/* "Vandaag/morgen als...": the program of another day, for today (from now), tomorrow or both, until the
 * midnight after. One choice at a time. set = chosen (maybe still tomorrow), running = it is that day now,
 * tomorrow = it (also) covers tomorrow,
 * usable = the program is on (not Handmatig) and no holiday. A change from outside (app, web) stops it. */
int    thermo_dayas_set(void);
int    thermo_dayas_running(void);
int    thermo_dayas_usable(void);
int    thermo_dayas_tomorrow(void);
enum { DAYAS_TODAY = 0, DAYAS_TOMORROW, DAYAS_BOTH };
int    thermo_dayas_start(int day, int when);       /* day 0 = Monday .. 6; when = DAYAS_xxx; -1 when not possible */
void   thermo_dayas_stop(void);
time_t thermo_day_start(int days_ahead);
/* The day whose program it follows (0 = Monday .. 6 = Sunday). */
int    thermo_dayas_day(void);
void thermo_quick_tick(void);     /* UI idle tick: ends boost / holiday on time */
#endif
