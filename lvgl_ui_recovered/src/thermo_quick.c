/*
 * thermo_quick.c - quick thermostat actions on top of the programme.
 * The idea and the first version are by Lourens Meek (PR #16).
 *
 * Boost: +1 °C for one hour, as a temporary setpoint (the same as tapping +).
 * After the hour, if the setpoint is still the boost's, the thermostat goes
 * back to what it was doing: the previous manual setpoint, the held preset,
 * or the weekly programme. If the setpoint was changed meanwhile (by hand,
 * or by the programme's next switch point) it is left alone. Tap again to
 * stop early.
 *
 * Holiday: Away, held (as tapping "Weg" twice), until a return day and hour;
 * then the weekly programme resumes. Changing the preset by hand ends it.
 *
 * The end times live in settings, so a UI restart still ends them. On a
 * client Toon the commands go to the master (boxtalk.c), and this Toon keeps
 * the clock.
 */
#include "thermo_quick.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "settings.h"
#include "schedule.h"      /* "Vandaag/morgen als": the chosen day's preset at this time */
#include <stdio.h>
#include <time.h>

#define BOOST_SECONDS   3600
#define BOOST_STEP      100      /* centi-°C */
#define AWAY_PRESET     3
#define HOLIDAY_GRACE_S 60       /* let the thermostat report the hold first */

static time_t holiday_check_from = 0;   /* no "changed by hand" check before this */
static void dayas_forget(void);         /* "Vandaag/morgen als", below */

static int centi_now(void) { return (int)(toon_state.setpoint * 100.0f + 0.5f); }

int thermo_boost_active(void) {
    return settings.boost_until > 0 && time(NULL) < (time_t)settings.boost_until;
}

int thermo_boost_holds(void) {
    int d = centi_now() - settings.boost_target_centi;
    return thermo_boost_active() && d > -6 && d < 6;
}

int thermo_boost_start(void) {
    if (thermo_boost_active() || thermo_holiday_active() || thermo_dayas_running()) return -1;
    int cur = centi_now();
    if (cur < 500) return -1;                       /* no setpoint known yet */
    int target = cur + BOOST_STEP;
    if (target > 3000) target = 3000;
    if (target == cur) return -1;
    if (thermostat_set_setpoint(target / 100.0f) != 0) {
        fprintf(stderr, "[quick] boost not started: the setpoint was not taken\n");
        return -1;
    }
    settings.boost_prev_centi  = cur;
    settings.boost_prev_mode   = toon_state.program_state;
    settings.boost_prev_preset = toon_state.active_state;
    settings.boost_target_centi = target;
    settings.boost_until = (int)(time(NULL) + BOOST_SECONDS);
    settings_save();
    fprintf(stderr, "[quick] boost %.1f -> %.1f for an hour\n", cur / 100.0f, target / 100.0f);
    return 0;
}

/* Back to what the thermostat did before the boost. */
static void boost_restore(void) {
    int p = settings.boost_prev_preset;
    if (settings.boost_prev_mode == PROG_MANUAL)
        thermostat_set_setpoint(settings.boost_prev_centi / 100.0f);
    else if (settings.boost_prev_mode == PROG_LOCKEDBASE && p >= 0 && p <= 3)
        thermostat_hold_preset(p);
    else
        thermostat_resume_schedule();
}

void thermo_boost_stop(void) {
    if (!settings.boost_until) return;
    int still = centi_now() == settings.boost_target_centi;
    settings.boost_until = 0;
    settings_save();
    if (still) boost_restore();
    fprintf(stderr, "[quick] boost stopped (%s)\n", still ? "restored" : "setpoint changed meanwhile, left as is");
}

void thermo_boost_forget(void) {
    if (!settings.boost_until) return;
    settings.boost_until = 0;
    settings_save();
    fprintf(stderr, "[quick] boost ended by a change, the new temperature stays\n");
}

int thermo_boost_minutes(void) {
    if (!thermo_boost_active()) return 0;
    return (int)(((time_t)settings.boost_until - time(NULL) + 59) / 60);
}

int thermo_holiday_active(void) {
    return settings.holiday_until > 0;
}

/* With the programme on: Away held (programState 8), the programme after.
 * In manual mode a hold does not take (measured on a Toon 1: state=8 from
 * manual stays manual), and the programme afterwards would be wrong for
 * someone who does not use one: then manual on the Away temperature, and the
 * previous manual setpoint after. */
static int holiday_manual(void) { return settings.holiday_prev_mode == PROG_MANUAL; }

int thermo_holiday_start(time_t until) {
    if (until <= time(NULL)) return -1;
    if (settings.holiday_until) {                          /* it runs: only another date. Starting it again would keep Away's
                                                            * temperature as the one to go back to in Handmatig */
        settings.holiday_until = (int)until;
        settings_save();
        fprintf(stderr, "[quick] holiday now until %ld\n", (long)until);
        return 0;
    }
    int was_manual = toon_state.program_state == PROG_MANUAL &&
                     boxtalk_temp_override_origin() < 0;
    int prev_centi = centi_now();
    if (settings.boost_until && centi_now() == settings.boost_target_centi)
        prev_centi = settings.boost_prev_centi;            /* not the boost's setpoint */
    int rc = was_manual ? thermostat_set_manual_preset(AWAY_PRESET) : thermostat_hold_preset(AWAY_PRESET);
    if (rc != 0) {
        fprintf(stderr, "[quick] holiday not started: the thermostat did not take Away\n");
        return -1;
    }
    if (settings.boost_until) settings.boost_until = 0;   /* the holiday replaces it */
    if (settings.dayas_until) { settings.dayas_from = settings.dayas_until = 0; dayas_forget(); }   /* and this */
    settings.holiday_prev_mode  = was_manual ? PROG_MANUAL : PROG_BASE;
    settings.holiday_prev_centi = prev_centi;
    settings.holiday_until = (int)until;
    settings_save();
    holiday_check_from = time(NULL) + HOLIDAY_GRACE_S;
    fprintf(stderr, "[quick] holiday (Away, %s) until %ld\n", was_manual ? "manual" : "held", (long)until);
    return 0;
}

void thermo_holiday_stop(void) {
    if (!settings.holiday_until) return;
    settings.holiday_until = 0;
    settings_save();
    if (holiday_manual() && settings.holiday_prev_centi >= 500) {
        thermostat_set_setpoint(settings.holiday_prev_centi / 100.0f);
        fprintf(stderr, "[quick] holiday over -> manual %.1f again\n", settings.holiday_prev_centi / 100.0f);
    } else {
        thermostat_resume_schedule();
        fprintf(stderr, "[quick] holiday over -> programme\n");
    }
}


/* ---- "Vandaag/morgen als": the program of another day -----------------------------
 * From dayas_from to dayas_until (local midnights, or now for "vandaag")
 * FreeToon holds the preset the chosen day's program (dayas_day) has at this
 * time of day, and moves the hold at each of its switch points. At the end the weekly
 * program resumes. The program itself is not edited: a restart or a Toon that
 * is off at midnight cannot leave a wrong week behind. Changing the
 * thermostat by hand ends it, as with the holiday. Only with the program on
 * (not Handmatig); not together with the holiday or a boost. */
#define SUNDAY_DAY 6                    /* Toon convention: 0 = Monday */

static int    sun_held = -1;            /* the preset this run held last, -1 = none yet */
static time_t sun_check_from = 0;       /* no "changed by hand" check before this */
static time_t sun_load_at = 0;          /* last schedule_load() try for it */
static void dayas_forget(void) { sun_held = -1; }

int thermo_dayas_set(void)     { return settings.dayas_until > 0; }
int thermo_dayas_running(void) {
    time_t now = time(NULL);
    return settings.dayas_until > 0 && now >= (time_t)settings.dayas_from && now < (time_t)settings.dayas_until;
}

time_t thermo_day_start(int days_ahead) {
    time_t t = time(NULL);
    struct tm tm; localtime_r(&t, &tm);
    tm.tm_mday += days_ahead;
    tm.tm_hour = 0; tm.tm_min = 0; tm.tm_sec = 0; tm.tm_isdst = -1;
    return mktime(&tm);
}

int thermo_dayas_usable(void) {
    return toon_state.program_state != PROG_MANUAL && !thermo_holiday_active();
}

int thermo_dayas_day(void) { return settings.dayas_day >= 0 && settings.dayas_day <= 6 ? settings.dayas_day : SUNDAY_DAY; }

int thermo_dayas_tomorrow(void) { return thermo_dayas_set() && (time_t)settings.dayas_until > thermo_day_start(1); }

/* Today starts now, tomorrow at midnight; it ends at the midnight after the (last) day. */
int thermo_dayas_start(int day, int when) {
    if (day < 0 || day > 6 || when < DAYAS_TODAY || when > DAYAS_BOTH) return -1;
    time_t now = time(NULL);
    time_t from = when == DAYAS_TOMORROW ? thermo_day_start(1) : now, until = thermo_day_start(when == DAYAS_TODAY ? 1 : 2);
    if (until <= now || until <= from) return -1;
    if (!thermo_dayas_usable()) return -1;
    if (settings.boost_until) thermo_boost_stop();          /* it replaces the boost */
    settings.dayas_from  = (int)from;
    settings.dayas_until = (int)until;
    settings.dayas_day   = day;
    settings_save();
    sun_held = -1;                                          /* the tick takes the first hold */
    fprintf(stderr, "[quick] program of day %d, %ld .. %ld\n", day, (long)from, (long)until);
    return 0;
}

/* resume: 1 = give the thermostat back to the weekly program (it was holding ours) */
static void dayas_clear(int resume) {
    settings.dayas_from = settings.dayas_until = settings.dayas_day = 0;
    settings_save();
    if (resume && sun_held >= 0) thermostat_resume_schedule();
    sun_held = -1;
}

void thermo_dayas_stop(void) {
    if (!settings.dayas_until) return;
    int ran = time(NULL) >= (time_t)settings.dayas_from;
    if (ran && sun_held < 0) sun_held = 0;                  /* after a restart: still resume */
    dayas_clear(ran);
    fprintf(stderr, "[quick] other day's program stopped -> %s\n", ran ? "programme" : "not started yet");
}

static void dayas_tick(time_t now) {
    if (settings.dayas_until <= 0) return;
    if (now >= (time_t)settings.dayas_until) {
        if (sun_held < 0) sun_held = 0;                     /* it ran (maybe before a restart): resume */
        dayas_clear(1);
        fprintf(stderr, "[quick] other day's program over -> programme\n");
        return;
    }
    if (now < (time_t)settings.dayas_from || !toon_state.connected) return;
    if (sun_held < 0 && toon_state.program_state == PROG_MANUAL) {
        /* set to Handmatig since it was chosen ("Morgen"): someone who does not want the program now */
        fprintf(stderr, "[quick] other day's program not started: the thermostat is on manual\n");
        dayas_clear(0);
        return;
    }
    if (schedule_count <= 0) {                              /* not loaded since the start: once in 5 min */
        if (now - sun_load_at < 300) return;
        sun_load_at = now;
        schedule_load();
        if (schedule_count <= 0) return;
    }
    struct tm tm; localtime_r(&now, &tm);
    int p = schedule_program_at(thermo_dayas_day(), tm.tm_hour * 60 + tm.tm_min);
    if (p < 0 || p > 3) return;
    if (sun_held >= 0 && now >= sun_check_from &&
        (toon_state.program_state != PROG_LOCKEDBASE || toon_state.active_state != sun_held)) {
        fprintf(stderr, "[quick] thermostat changed during the other day's program (mode %d, preset %d) -> off\n",
                toon_state.program_state, toon_state.active_state);
        sun_held = -1;
        dayas_clear(0);                                    /* leave it as it was set */
        return;
    }
    if (p != sun_held) {
        if (thermostat_hold_preset(p) != 0) return;         /* try again next tick */
        fprintf(stderr, "[quick] other day's program: hold preset %d\n", p);
        sun_held = p;
        sun_check_from = now + HOLIDAY_GRACE_S;
    }
}

void thermo_quick_tick(void) {
    static time_t last = 0;
    time_t now = time(NULL);
    if (now >= last && now - last < 10) return;   /* every 10 s is plenty; a clock set back (NTP) does not stop it */
    last = now;
    if (!holiday_check_from) holiday_check_from = now + HOLIDAY_GRACE_S;   /* after a start-up */

    if (settings.boost_until > 0 && now >= (time_t)settings.boost_until)
        thermo_boost_stop();

    if (settings.holiday_until > 0) {
        if (now >= (time_t)settings.holiday_until) {
            thermo_holiday_stop();
        } else if (now >= holiday_check_from && toon_state.connected &&
                   (toon_state.program_state != (holiday_manual() ? PROG_MANUAL : PROG_LOCKEDBASE) ||
                    toon_state.active_state != AWAY_PRESET)) {
            /* changed by hand (here, the app, the web page): holiday off,
             * and leave the thermostat as it was set */
            fprintf(stderr, "[quick] thermostat changed during the holiday (mode %d, preset %d) -> holiday off\n",
                    toon_state.program_state, toon_state.active_state);
            settings.holiday_until = 0;
            settings_save();
        }
    }
    dayas_tick(now);
}
