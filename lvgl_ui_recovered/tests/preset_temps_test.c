/* Host test of preset_temps.c: a thermostat that answers slowly, or not at all, does not hold up the screen.
 *   make test-preset-temps */
#include <stdio.h>
#include <time.h>
#include <unistd.h>
static long now_s = 1000;
time_t fake_time(time_t * t) { long v = __atomic_load_n(&now_s, __ATOMIC_RELAXED); if (t) *t = v; return v; }
#include "../src/preset_temps.c"

static int val[4] = { 2050, 1950, 1500, 1700 }, down, asked;
int boxtalk_get_state_value(int s) {
    usleep(30000);                                        /* as a Toon 1 that is busy */
    __atomic_add_fetch(&asked, 1, __ATOMIC_RELAXED);
    return __atomic_load_n(&down, __ATOMIC_RELAXED) ? -1 : __atomic_load_n(&val[s], __ATOMIC_RELAXED);
}
#define ASKED __atomic_load_n(&asked, __ATOMIC_RELAXED)
#define SET(v, x) __atomic_store_n(&(v), (x), __ATOMIC_RELAXED)
static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void idle(void) { int b; do { usleep(2000); pthread_mutex_lock(&g_mtx); b = g_busy; pthread_mutex_unlock(&g_mtx); } while (b); }

int main(void) {
    double t = ms();
    CHECK(preset_temps_get(0) == -1 && preset_temps_get(3) == -1, "not known yet");
    CHECK(ms() - t < 15, "the screen waited %.0f ms", ms() - t);
    idle();
    CHECK(preset_temps_get(0) == 2050 && preset_temps_get(1) == 1950 && preset_temps_get(2) == 1500 && preset_temps_get(3) == 1700, "all four");
    int a = ASKED;
    t = ms();
    for (int i = 0; i < 400; i++) preset_temps_get(i & 3);    /* a screen for 50 s, the clock stands still */
    CHECK(ASKED == a && ms() - t < 50, "drawing asks nothing: %d, %.0f ms", ASKED - a, ms() - t);

    SET(val[1], 2000); SET(now_s, 1031);
    CHECK(preset_temps_get(1) == 1950, "the old value while it reads");
    idle();
    CHECK(preset_temps_get(1) == 2000, "changed elsewhere: seen after 30 s");

    /* the pencil: shown at once, also when a read with the old value is still running */
    SET(now_s, 1062); preset_temps_get(0);
    preset_temps_note(0, 2150);
    CHECK(preset_temps_get(0) == 2150, "a new value at once");
    SET(val[0], 2150);
    idle();
    CHECK(preset_temps_get(0) == 2150, "the read that was running does not put the old one back");
    idle();
    CHECK(preset_temps_get(0) == 2150, "nor the next");

    /* the thermostat (or the master) does not answer */
    SET(down, 1); SET(now_s, 1200); a = ASKED;
    CHECK(preset_temps_get(2) == 1500, "still the last known");
    idle();
    CHECK(preset_temps_get(2) == 1500 && ASKED == a + 1, "asked once, not four times: %d", ASKED - a);
    preset_temps_get(2);
    CHECK(ASKED == a + 1, "and not again at once");
    SET(down, 0); SET(val[2], 1600); SET(now_s, 1206);
    preset_temps_get(2); idle();
    CHECK(preset_temps_get(2) == 1600, "back after 5 s");
    SET(now_s, 500); preset_temps_get(2); idle();          /* the clock was set back */
    CHECK(ASKED > a + 5, "a clock that goes back does not stop it");
    CHECK(preset_temps_get(4) == -1 && preset_temps_get(-1) == -1, "no such stand");
    printf("preset_temps_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
