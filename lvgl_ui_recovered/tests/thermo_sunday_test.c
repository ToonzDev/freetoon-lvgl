/* Host test for "Als zondag" in thermo_quick.c: Sunday's program held preset
 * by preset on another day, then the weekly program again. A fake clock
 * (time() -> fake_time() via -Dtime=fake_time) and a fake thermostat.
 *   make test-thermo-sunday */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static time_t now_t;
time_t fake_time(time_t * t) { if (t) *t = now_t; return now_t; }

#include "../src/thermo_quick.c"

/* ---- stubs ---- */
toon_state_t toon_state;
settings_t settings;
schedule_entry_t schedule_entries[SCHEDULE_MAX];
int schedule_count = 1;
static int saves, holds, resumes, last_hold = -1;
void settings_save(void) { saves++; }
int schedule_load(void) { return 0; }
int boxtalk_temp_override_origin(void) { return -1; }
int thermostat_set_setpoint(float t) { (void)t; toon_state.program_state = PROG_TEMPOVERRIDE; return 0; }
int thermostat_set_manual_preset(int p) { toon_state.program_state = PROG_MANUAL; toon_state.active_state = p; return 0; }
int thermostat_resume_schedule(void) { resumes++; toon_state.program_state = PROG_BASE; toon_state.active_state = 1; return 0; }
int thermostat_hold_preset(int p) {
    holds++; last_hold = p;
    toon_state.program_state = PROG_LOCKEDBASE; toon_state.active_state = p;
    return 0;
}
/* Sunday: Sleep (2) until 09:00, Comfort (0) until 23:00, then Sleep */
int schedule_program_at(int day, int minute) {
    if (day == 2) return 3;                 /* Wednesday: Away all day */
    if (day != 6) return 1;
    return minute < 9 * 60 ? 2 : minute < 23 * 60 ? 0 : 2;
}

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL %s (line %d)\n", msg, __LINE__); fails++; } } while (0)

static time_t at(int mday, int h, int m) {          /* December 2026: 28 = Monday */
    struct tm tm = {0};
    tm.tm_year = 126; tm.tm_mon = 11; tm.tm_mday = mday; tm.tm_hour = h; tm.tm_min = m; tm.tm_isdst = -1;
    return mktime(&tm);
}
static void run_to(time_t t) {                       /* ticks every 10 s up to t */
    while (now_t < t) { now_t += 10; if (now_t > t) now_t = t; thermo_quick_tick(); }
}
static void reset(void) {
    memset(&settings, 0, sizeof settings);
    memset(&toon_state, 0, sizeof toon_state);
    toon_state.connected = 1; toon_state.program_state = PROG_BASE; toon_state.active_state = 1;
    toon_state.setpoint = 19.5f;
    holds = resumes = 0; last_hold = -1;
    sun_held = -1;
}

int main(void) {
    setenv("TZ", "Europe/Amsterdam", 1); tzset();

    /* 1. Vandaag: Monday 10:00 -> Comfort held, Sleep at 23:00, the program at midnight */
    reset(); now_t = at(28, 10, 0);
    CHECK(thermo_sunday_start(now_t, thermo_day_start(1)) == 0, "start today");
    CHECK(thermo_sunday_set() && thermo_sunday_running(), "set and running");
    run_to(now_t + 20);
    CHECK(holds == 1 && last_hold == 0, "Comfort held at 10:00");
    run_to(at(28, 22, 59));
    CHECK(holds == 1, "no extra holds during the day");
    run_to(at(28, 23, 1));
    CHECK(holds == 2 && last_hold == 2, "Sleep held at 23:00");
    run_to(at(29, 0, 1));
    CHECK(resumes == 1 && !thermo_sunday_set(), "program again after midnight");
    CHECK(toon_state.program_state == PROG_BASE, "thermostat on the program");

    /* 2. changed by hand during it: off, and not put back */
    reset(); now_t = at(28, 10, 0);
    thermo_sunday_start(now_t, thermo_day_start(1));
    run_to(now_t + 120);
    toon_state.program_state = PROG_TEMPOVERRIDE; toon_state.active_state = 1;   /* Thuis tapped */
    run_to(now_t + 30);
    CHECK(!thermo_sunday_set() && resumes == 0, "hand change ends it without resume");
    run_to(at(28, 23, 30));
    CHECK(holds == 1, "no holds after the hand change");

    /* 3. Morgen: nothing before midnight, Sleep at Tuesday 00:00, Comfort at 09:00, program Wednesday */
    reset(); now_t = at(28, 20, 0);
    thermo_quick_tick();
    CHECK(thermo_sunday_start(thermo_day_start(1), thermo_day_start(2)) == 0, "start tomorrow");
    CHECK(thermo_sunday_set() && !thermo_sunday_running(), "set, not running yet");
    run_to(at(28, 23, 59));
    CHECK(holds == 0, "nothing on Monday evening");
    run_to(at(29, 0, 1));
    CHECK(holds == 1 && last_hold == 2, "Sleep held from Tuesday 00:00");
    run_to(at(29, 9, 1));
    CHECK(holds == 2 && last_hold == 0, "Comfort at Tuesday 09:00");
    run_to(at(30, 0, 1));
    CHECK(resumes == 1 && !thermo_sunday_set(), "program on Wednesday");

    /* 4. Vandaag en morgen: one run over two days */
    reset(); now_t = at(28, 10, 0);
    thermo_sunday_start(now_t, thermo_day_start(2));
    run_to(at(29, 12, 0));
    CHECK(thermo_sunday_running() && resumes == 0, "still running on day two");
    CHECK(holds == 3 && last_hold == 0, "Comfort, Sleep at 23:00, Comfort on day two at 09:00");
    run_to(at(30, 0, 1));
    CHECK(resumes == 1 && !thermo_sunday_set(), "program after day two");

    /* 5. Handmatig: not possible; Morgen chosen and Handmatig before midnight: never starts */
    reset(); now_t = at(28, 10, 0);
    toon_state.program_state = PROG_MANUAL;
    CHECK(thermo_sunday_start(now_t, thermo_day_start(1)) != 0, "refused on manual");
    reset(); now_t = at(28, 20, 0);
    thermo_sunday_start(thermo_day_start(1), thermo_day_start(2));
    toon_state.program_state = PROG_MANUAL;
    run_to(at(29, 0, 5));
    CHECK(!thermo_sunday_set() && holds == 0 && resumes == 0, "manual before it starts: dropped");

    /* 6. Stoppen while running: the program again; before it starts: just gone */
    reset(); now_t = at(28, 10, 0);
    thermo_sunday_start(now_t, thermo_day_start(1));
    run_to(now_t + 20);
    thermo_sunday_stop();
    CHECK(resumes == 1 && !thermo_sunday_set(), "stop while running resumes");
    reset(); now_t = at(28, 10, 0);
    thermo_sunday_start(thermo_day_start(1), thermo_day_start(2));
    thermo_sunday_stop();
    CHECK(resumes == 0 && !thermo_sunday_set(), "stop before it starts: nothing to resume");

    /* 7. a UI restart during it (sun_held forgotten): it holds again and still resumes at the end */
    reset(); now_t = at(28, 10, 0);
    thermo_sunday_start(now_t, thermo_day_start(1));
    run_to(now_t + 20);
    sun_held = -1;                                         /* as after a restart */
    run_to(now_t + 20);
    CHECK(holds == 2 && last_hold == 0, "held again after a restart");
    run_to(at(29, 0, 1));
    CHECK(resumes == 1, "resumes after a restart");

    /* 8. boost not during it; the holiday replaces it */
    reset(); now_t = at(28, 10, 0);
    thermo_sunday_start(now_t, thermo_day_start(1));
    run_to(now_t + 20);
    CHECK(thermo_boost_start() != 0, "no boost while running");
    CHECK(thermo_sunday_usable(), "usable while running");
    CHECK(thermo_holiday_start(at(31, 17, 0)) == 0, "holiday starts");
    CHECK(!thermo_sunday_set(), "holiday cleared the Sunday program");
    CHECK(!thermo_sunday_usable(), "not usable during the holiday");

    /* 9. Any day: Monday 10:00, "vandaag als woensdag" holds Away; the chosen day is kept */
    reset(); now_t = at(28, 10, 0);
    CHECK(thermo_sunday_start_day(2, now_t, thermo_day_start(1)) == 0, "start as Wednesday");
    CHECK(thermo_sunday_day() == 2 && settings.sunday_day == 3, "day kept");
    run_to(at(28, 10, 1));
    CHECK(last_hold == 3, "holds Wednesday's preset");
    CHECK(thermo_sunday_start_day(7, now_t, thermo_day_start(1)) != 0, "no day 7");
    reset(); CHECK(thermo_sunday_day() == 6, "default day is Sunday (older files)");

    printf("%s (%d failed)\n", fails ? "FAILED" : "thermo_sunday_test: all passed", fails);
    return fails ? 1 : 0;
}
