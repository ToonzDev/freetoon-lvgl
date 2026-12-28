/* preset_temps: see preset_temps.h. Host test: make test-preset-temps. */
#include "preset_temps.h"
#include "boxtalk.h"
#ifdef WASM_BUILD
#include "stats.h"          /* stats_web_get() */
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static int  g_v[4] = { -1, -1, -1, -1 };
static long g_at;                                /* the next read is due from here on; 0 = now */
static int  g_busy, g_gen;                       /* gen: a preset_temps_note() during a read makes that read old */

static void read_all(void) {
    int v[4] = { -1, -1, -1, -1 }, ok = 0;
    pthread_mutex_lock(&g_mtx);
    int gen = g_gen;
    pthread_mutex_unlock(&g_mtx);
#ifdef WASM_BUILD
    char b[128];                                 /* {"presets":[2050,1950,1500,1700]} */
    const char * p = stats_web_get("/api/presets", b, sizeof b) == 0 ? strchr(b, '[') : NULL;
    if (p) sscanf(p, "[%d,%d,%d,%d]", &v[0], &v[1], &v[2], &v[3]);
#else
    for (int i = 0; i < 4; i++) {
        v[i] = boxtalk_get_state_value(i);
        if (i == 0 && v[0] < 0) break;           /* not reachable: do not wait three more times */
    }
#endif
    pthread_mutex_lock(&g_mtx);
    if (gen == g_gen)
        for (int i = 0; i < 4; i++) if (v[i] >= 500) { g_v[i] = v[i]; ok = 1; }   /* what cannot be read stays */
    g_at = (long)time(NULL) + (gen != g_gen ? 0 : ok ? PRESET_TEMPS_S : PRESET_TEMPS_RETRY_S);
    g_busy = 0;
    pthread_mutex_unlock(&g_mtx);
}

#if !defined(WASM_BUILD) && !defined(SIM)
static void * worker(void * arg) { (void)arg; read_all(); return NULL; }
#endif

int preset_temps_get(int state) {
    if (state < 0 || state > 3) return -1;
    long now = (long)time(NULL);
    pthread_mutex_lock(&g_mtx);
    int go = !g_busy && (now >= g_at || g_at - now > PRESET_TEMPS_S);     /* or the clock was set back */
    if (go) g_busy = 1;
    pthread_mutex_unlock(&g_mtx);
    if (go) {
#if defined(WASM_BUILD) || defined(SIM)
        read_all();                              /* no threads in the browser; the simulator has them at hand */
#else
        pthread_t th;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&at, 128 * 1024);
        if (pthread_create(&th, &at, worker, NULL) != 0) {
            pthread_mutex_lock(&g_mtx);
            g_busy = 0;
            g_at = now + PRESET_TEMPS_RETRY_S;
            pthread_mutex_unlock(&g_mtx);
        }
        pthread_attr_destroy(&at);
#endif
    }
    pthread_mutex_lock(&g_mtx);
    int v = g_v[state];
    pthread_mutex_unlock(&g_mtx);
    return v;
}

void preset_temps_note(int state, int centi) {
    if (state < 0 || state > 3) return;
    pthread_mutex_lock(&g_mtx);
    g_v[state] = centi < 500 ? 500 : centi > 3000 ? 3000 : centi;
    g_gen++;
    g_at = (long)time(NULL) + PRESET_TEMPS_RETRY_S;      /* the Toon has taken it by then: see what it made of it */
    pthread_mutex_unlock(&g_mtx);
}
