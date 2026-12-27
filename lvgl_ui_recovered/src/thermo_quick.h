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
/* "Als zondag": Sunday's program from `from` to `until` (thermo_day_start(n) = local midnight n days
 * ahead). set = chosen (maybe still to come), running = now inside it, usable = the program is on
 * (not Handmatig) and no holiday. */
int    thermo_dayas_set(void);
int    thermo_dayas_running(void);
int    thermo_dayas_usable(void);
int    thermo_dayas_start(time_t from, time_t until);
void   thermo_dayas_stop(void);
time_t thermo_day_start(int days_ahead);
/* The same for any day (0 = Monday .. 6 = Sunday), and the day the running / chosen program is. */
int    thermo_dayas_start_day(int day, time_t from, time_t until);
int    thermo_dayas_day(void);
void thermo_quick_tick(void);     /* UI idle tick: ends boost / holiday on time */
#endif
