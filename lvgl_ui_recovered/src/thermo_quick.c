/*
 * thermo_quick.c - two quick thermostat actions on top of the programme.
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
#include <stdio.h>
#include <time.h>

#define BOOST_SECONDS   3600
#define BOOST_STEP      100      /* centi-°C */
#define AWAY_PRESET     3
#define HOLIDAY_GRACE_S 60       /* let the thermostat report the hold first */

static time_t holiday_check_from = 0;   /* no "changed by hand" check before this */

static int centi_now(void) { return (int)(toon_state.setpoint * 100.0f + 0.5f); }

int thermo_boost_active(void) {
    return settings.boost_until > 0 && time(NULL) < (time_t)settings.boost_until;
}

int thermo_boost_start(void) {
    if (thermo_boost_active() || thermo_holiday_active()) return -1;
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

void thermo_quick_tick(void) {
#ifdef WASM_BUILD
    return;                               /* the Toon keeps the clock, not a browser tab */
#endif
    static time_t last = 0;
    time_t now = time(NULL);
    if (now - last < 10) return;          /* every 10 s is plenty */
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
}
