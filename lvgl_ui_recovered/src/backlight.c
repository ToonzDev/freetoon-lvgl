/* backlight.c: the display backlight (sysfs /sys/class/backlight) on a 0..1000 scale,
 * and the Toon 2's LTR-303 ambient light sensor for auto-brightness. A level of 0
 * turns the backlight off (that is how the Toon 2 screen goes "off"). */
#include "backlight.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <dirent.h>

static char g_bl_path[320] = "";
static int g_bl_max = 1000;
static int g_bl_inited = 0;

static void bl_init_paths(void) {
    if (g_bl_inited) return;
    g_bl_inited = 1;

    DIR * d = opendir("/sys/class/backlight");
    if (d) {
        struct dirent * de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            char path[320];
            snprintf(path, sizeof(path), "/sys/class/backlight/%s/brightness", de->d_name);
            if (access(path, F_OK) == 0) {
                snprintf(g_bl_path, sizeof(g_bl_path), "%s", path);
                char max_path[320];
                snprintf(max_path, sizeof(max_path), "/sys/class/backlight/%s/max_brightness", de->d_name);
                FILE * mf = fopen(max_path, "r");
                if (mf) {
                    int m = 0;
                    if (fscanf(mf, "%d", &m) == 1 && m > 0) {
                        g_bl_max = m;
                    }
                    fclose(mf);
                }
                break;
            }
        }
        closedir(d);
    }
    if (!g_bl_path[0]) {
        /* No backlight found in sysfs: fall back to the MP3309 driver's path. */
        snprintf(g_bl_path, sizeof(g_bl_path), "/sys/class/backlight/mp3309-bl/brightness");
    }
}

/* The LTR-303 read takes ~0.5 s (sensor integration time), so it must NEVER run
   on the UI thread — a background poller caches it and the UI reads the cache. */
static volatile int g_als_cache = -1;

/* The actual (slow, blocking) sensor read. Background thread only. */
static int als_read_slow(void) {
    for (int i = 0; i < 8; i++) {
        char pn[96]; snprintf(pn, sizeof pn, "/sys/bus/iio/devices/iio:device%d/name", i);
        FILE * f = fopen(pn, "r"); if (!f) continue;
        char nm[32] = ""; if (fscanf(f, "%31s", nm) != 1) nm[0] = 0; fclose(f);
        if (strcmp(nm, "ltr303") != 0) continue;
        char rp[120]; snprintf(rp, sizeof rp, "/sys/bus/iio/devices/iio:device%d/in_intensity_both_raw", i);
        FILE * g = fopen(rp, "r"); if (!g) return -1;
        int v = -1; if (fscanf(g, "%d", &v) != 1) v = -1; fclose(g);
        return v;
    }
    return -1;
}

/* Background poller: does the slow read off the UI thread, caches the result. */
static void * als_thread(void * arg) {
    (void)arg;
    for (;;) { g_als_cache = als_read_slow(); sleep(3); }
    return NULL;
}
void backlight_als_start(void) {
#ifdef TOON1
    /* The Toon 1 has no LTR-303 ambient light sensor, so the poller would
       only wake the CPU every 3 s to scan /sys/bus/iio for nothing. Skip it:
       backlight_als_raw() stays -1 and auto-brightness keeps its fixed-level
       fallback. */
    return;
#endif
    pthread_t t;
    if (pthread_create(&t, NULL, als_thread, NULL) == 0) pthread_detach(t);
}

/* Non-blocking: returns the cached value (-1 until the poller's first read). */
int backlight_als_raw(void) { return g_als_cache; }

/* Map ambient light to a backlight level between the user's dim/active bounds.
   Returns -1 when there's no sensor yet (caller falls back to the fixed value). */
int backlight_auto_level(int dim, int active) {
    int raw = backlight_als_raw();
    if (raw < 0) return -1;
    /* Gentler curve: a normally-lit room (raw ~120+) already reaches full
       brightness; only a genuinely dark room drops toward the dim level. */
    const int RAW_FULL = 130;          /* raw at/above which we go full-bright */
    if (raw > RAW_FULL) raw = RAW_FULL;
    if (active < dim) { int t = active; active = dim; dim = t; }
    return dim + (active - dim) * raw / RAW_FULL;
}

void backlight_set(int level) {
    bl_init_paths();
    if (level < 0)    level = 0;
    if (level > 1000) level = 1000;
    int hw_val = (int)(((long long)level * g_bl_max) / 1000);
    /* A small non-zero level must not round down to 0, which would switch the
     * backlight off on a driver with a small max_brightness. */
    if (level > 0 && hw_val == 0) hw_val = 1;

    FILE * f = fopen(g_bl_path, "w");
    if (!f) return;
    fprintf(f, "%d\n", hw_val);
    fclose(f);
}
