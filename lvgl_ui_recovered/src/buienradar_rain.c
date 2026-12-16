/*
 * buienradar_rain.c: Buienradar rain forecast for the weather place. A
 * background thread fetches the 3 h forecast (5-minute bars) every 5 min and
 * the 24 h forecast every 30 min, parses them into a snapshot with a short
 * Dutch summary ("Regen om 14:25") and keeps the last answers in RAM
 * (fetchcache.h), so a toonui restart shows rain at once. The UI copies the snapshot
 * with buienradar_rain_get_snapshot().
 */
#include "buienradar_rain.h"
#include "bgjob.h"
#include "fetchcache.h"
#include "settings.h"
#include "i18n.h"
#include "weather.h"
#include "http.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <ctype.h>

static buienradar_rain_snapshot_t s_rain_data = {0};
static pthread_mutex_t s_rain_mtx = PTHREAD_MUTEX_INITIALIZER;
static volatile int s_rain_wake = 0;

static const char * ci_strstr(const char * hay, const char * needle) {
    if (!hay || !needle) return NULL;
    size_t nl = strlen(needle);
    if (!nl) return hay;
    while (*hay) {
        if (strncasecmp(hay, needle, nl) == 0) return hay;
        hay++;
    }
    return NULL;
}

static int parse_3h(const char * body, buienradar_rain_snapshot_t * snap) {
    if (!body) return -1;
    const char * f_arr = ci_strstr(body, "\"forecasts\":");
    if (!f_arr) return -1;
    f_arr = strchr(f_arr, '[');
    if (!f_arr) return -1;

    /* Extract emptytext if present: "emptytext":"..." */
    const char * et = ci_strstr(body, "\"emptytext\":");
    if (et) {
        const char * col = strchr(et, ':');
        if (col) {
            const char * q1 = strchr(col, '"');
            if (q1) {
                const char * q2 = strchr(q1 + 1, '"');
                if (q2 && (q2 - (q1 + 1)) < (int)sizeof(snap->summary_3h)) {
                    size_t len = q2 - (q1 + 1);
                    memcpy(snap->summary_3h, q1 + 1, len);
                    snap->summary_3h[len] = '\0';
                }
            }
        }
    }

    int count = 0;
    int first_rain_idx = -1;
    int rain_stop_idx = -1;
    float max_mm = 0.0f;
    int max_val = 0;

    const char * p = f_arr;
    while ((p = strchr(p, '{')) != NULL && count < RAIN_MAX_POINTS_3H) {
        const char * end = strchr(p, '}');
        if (!end) break;

        rain_point_t pt = {0};

        /* Extract time */
        const char * dt = ci_strstr(p, "\"datetime\":");
        if (dt && dt < end) {
            const char * colon = strchr(dt, ':');
            if (colon && colon < end) {
                const char * t = strchr(colon, 'T');
                if (t && t < end && strlen(t) >= 6) {
                    snprintf(pt.time_str, sizeof(pt.time_str), "%.5s", t + 1);
                }
            }
        }

        /* Extract value (0..100) */
        const char * val_p = ci_strstr(p, "\"value\":");
        if (val_p && val_p < end) {
            pt.value = atoi(val_p + 8);
        }

        /* Extract precipitation (mm/h) */
        const char * pr_p = ci_strstr(p, "\"precipitation\":");
        if (pr_p && pr_p < end) {
            pt.mm = (float)atof(pr_p + 16);
        }

        if (pt.value > max_val) max_val = pt.value;
        if (pt.mm > max_mm) max_mm = pt.mm;

        if (pt.value > 0 && first_rain_idx < 0) {
            first_rain_idx = count;
        } else if (first_rain_idx >= 0 && rain_stop_idx < 0 && pt.value == 0) {
            rain_stop_idx = count;
        }

        snap->points_3h[count++] = pt;
        p = end + 1;
    }

    snap->count_3h = count;
    snap->max_mm_3h = max_mm;
    snap->has_rain_3h = (max_val > 0);

    if (max_val == 0) {
        if (!snap->summary_3h[0]) {
            snprintf(snap->summary_3h, sizeof(snap->summary_3h), "%s", tr("Geen neerslag verwacht", "No rain expected"));
        }
    } else {
        if (first_rain_idx == 0) {
            if (rain_stop_idx > 0 && rain_stop_idx < count) {
                snprintf(snap->summary_3h, sizeof(snap->summary_3h), tr("Regen tot %s", "Rain until %s"),
                         snap->points_3h[rain_stop_idx].time_str);
            } else {
                snprintf(snap->summary_3h, sizeof(snap->summary_3h), "%s", tr("Regen komende 3 uur", "Rain for the next 3 hours"));
            }
        } else if (first_rain_idx > 0) {
            snprintf(snap->summary_3h, sizeof(snap->summary_3h), tr("Regen om %s", "Rain at %s"),
                     snap->points_3h[first_rain_idx].time_str);
        }
    }

    return (count > 0) ? 0 : -1;
}

static int parse_24h(const char * body, buienradar_rain_snapshot_t * snap) {
    if (!body) return -1;
    const char * f_arr = ci_strstr(body, "\"forecasts\":");
    if (!f_arr) return -1;
    f_arr = strchr(f_arr, '[');
    if (!f_arr) return -1;

    int count = 0;
    float max_mm = 0.0f;
    int max_val = 0;

    const char * p = f_arr;
    while ((p = strchr(p, '{')) != NULL && count < RAIN_MAX_POINTS_24H) {
        const char * end = strchr(p, '}');
        if (!end) break;

        rain_point_t pt = {0};

        /* Extract dateTime */
        const char * dt = ci_strstr(p, "\"dateTime\":");
        if (dt && dt < end) {
            const char * colon = strchr(dt, ':');
            if (colon && colon < end) {
                const char * t = strchr(colon, 'T');
                if (t && t < end && strlen(t) >= 6) {
                    snprintf(pt.time_str, sizeof(pt.time_str), "%.5s", t + 1);
                }
            }
        }

        /* Extract percentageValue (0..100) */
        const char * val_p = ci_strstr(p, "\"percentageValue\":");
        if (val_p && val_p < end) {
            pt.value = (int)atof(val_p + 18);
        }

        /* Extract dataValue (mm/u) */
        const char * pr_p = ci_strstr(p, "\"dataValue\":");
        if (pr_p && pr_p < end) {
            pt.mm = (float)atof(pr_p + 12);
        }

        /* Only calculate statistics over the 24-hour forecast window (first 24 bars) */
        if (count < 24) {
            if (pt.value > max_val) max_val = pt.value;
            if (pt.mm > max_mm) max_mm = pt.mm;
        }

        snap->points_24h[count++] = pt;
        p = end + 1;
    }

    snap->count_24h = (count > 24) ? 24 : count;
    snap->max_mm_24h = max_mm;
    snap->has_rain_24h = (max_val > 0);

    if (max_val == 0) {
        snprintf(snap->summary_24h, sizeof(snap->summary_24h), "%s", tr("Geen neerslag (24u)", "No rain (24h)"));
    } else {
        snprintf(snap->summary_24h, sizeof(snap->summary_24h), tr("Neerslag komende 24u (max %.1f mm/u)", "Rain next 24h (max %.1f mm/h)"), max_mm);
    }

    return (count > 0) ? 0 : -1;
}

/* Hand a parsed forecast to the UI side (s_rain_data). `when`: when it was fetched. */
static void rain_publish(const buienradar_rain_snapshot_t * temp_snap, time_t when) {
    pthread_mutex_lock(&s_rain_mtx);
    if (temp_snap->count_3h > 0) {
        s_rain_data.count_3h = temp_snap->count_3h;
        memcpy(s_rain_data.points_3h, temp_snap->points_3h, sizeof(temp_snap->points_3h));
        snprintf(s_rain_data.summary_3h, sizeof(s_rain_data.summary_3h), "%s", temp_snap->summary_3h);
        s_rain_data.has_rain_3h = temp_snap->has_rain_3h;
        s_rain_data.max_mm_3h = temp_snap->max_mm_3h;
        s_rain_data.last_updated = when;
        s_rain_data.is_valid = 1;
    }
    if (temp_snap->count_24h > 0) {
        s_rain_data.count_24h = temp_snap->count_24h;
        memcpy(s_rain_data.points_24h, temp_snap->points_24h, sizeof(temp_snap->points_24h));
        snprintf(s_rain_data.summary_24h, sizeof(s_rain_data.summary_24h), "%s", temp_snap->summary_24h);
        s_rain_data.has_rain_24h = temp_snap->has_rain_24h;
        s_rain_data.max_mm_24h = temp_snap->max_mm_24h;
    }
    pthread_mutex_unlock(&s_rain_mtx);
}

/* Saved answers (fetchcache.h): the 3 h forecast is only good for 20 minutes,
 * the 24 h one for 3 hours. */
#define RAIN_CACHE_3H_S   (20 * 60)
#define RAIN_CACHE_24H_S  (3 * 3600)

/* The place is still the one the key was made for (not changed while a fetch ran). */
static int same_place(const char * key) {
    char now[96];
    weather_cache_key(now, sizeof now);
    return strcmp(now, key) == 0;
}

static void * rain_thread(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_RAIN);                   /* fetches one at a time, niced (bgjob.h) */

    static char body_3h[32 * 1024];
    static char body_24h[32 * 1024];
    int tick_24h = 0;
    char ckey[96];
    weather_cache_key(ckey, sizeof ckey);   /* saved answers belong to this place (recomputed per pass) */

    /* A start of toonui (update, crash): show the last answer at once. */
    {
        static buienradar_rain_snapshot_t cached;
        memset(&cached, 0, sizeof cached);
        time_t t3 = 0, t24 = 0;
        if (fc_load("rain3h", ckey, body_3h, sizeof body_3h, RAIN_CACHE_3H_S, &t3) > 0 &&
            parse_3h(body_3h, &cached) == 0)
            fprintf(stderr, "[rain] 3h forecast from the saved answer (%d points)\n", cached.count_3h);
        else cached.count_3h = 0;
        if (fc_load("rain24h", ckey, body_24h, sizeof body_24h, RAIN_CACHE_24H_S, &t24) > 0 &&
            parse_24h(body_24h, &cached) == 0)
            fprintf(stderr, "[rain] 24h forecast from the saved answer (%d points)\n", cached.count_24h);
        else cached.count_24h = 0;
        if (cached.count_3h > 0 || cached.count_24h > 0) rain_publish(&cached, t3 ? t3 : t24);
    }
    sleep(6); /* settle WiFi on boot */
    int ever_fresh = 0;                  /* a 3 h forecast was fetched since this start (not only the saved one) */

    while (1) {
        /* Manual Lat/Lon (decimal comma accepted), else the configured place's
           coordinates, else De Bilt — the same fallback as the weather. */
        /* The place this pass is for: the key now (the user may have changed the place since
         * the start), and no saving for the De Bilt fallback while the place is still being
         * looked up, so another place's rain is never kept under this place's key. */
        weather_cache_key(ckey, sizeof ckey);
        double lat = 0.0, lon = 0.0;
        weather_get_lat_lon(&lat, &lon);
        int save_ok = 1;
        if (lat == 0.0 && lon == 0.0) {
            lat = 52.1009;
            lon = 5.1783;
            /* a place is set but not found yet: this is not its rain. No place set: De Bilt is it. */
            if (settings.weather_location[0] || settings.weather_lat[0]) save_ok = 0;
        }

        char url_3h[256];
        snprintf(url_3h, sizeof(url_3h),
                 "https://graphdata.buienradar.nl/2.0/forecast/geo/RainHistoryForecast?lat=%.4f&lon=%.4f",
                 lat, lon);

        buienradar_rain_snapshot_t temp_snap = {0};

        /* Fetch 3-hour forecast */
        fprintf(stderr, "[rain] fetching 3h forecast (%.4f, %.4f)\n", lat, lon);
        if (http_fetch_to(url_3h, body_3h, sizeof(body_3h), 15) == 0) {
            if (parse_3h(body_3h, &temp_snap) == 0) {
                ever_fresh = 1;
                if (save_ok && same_place(ckey)) fc_save("rain3h", ckey, body_3h, strlen(body_3h));
                fprintf(stderr, "[rain] 3h forecast OK (%d points, '%s')\n",
                        temp_snap.count_3h, temp_snap.summary_3h);
            } else {
                fprintf(stderr, "[rain] 3h forecast parse failed\n");
            }
        } else {
            fprintf(stderr, "[rain] 3h forecast fetch failed\n");
        }

        /* Fetch 24-hour forecast every 30 mins or on first run */
        if (tick_24h == 0 || s_rain_data.count_24h == 0) {
            char url_24h[256];
            snprintf(url_24h, sizeof(url_24h),
                     "https://graphdata.buienradar.nl/3.0/forecast/geo/Rain24Hour?lat=%.4f&lon=%.4f",
                     lat, lon);
            fprintf(stderr, "[rain] fetching 24h forecast (%.4f, %.4f)\n", lat, lon);
            if (http_fetch_to(url_24h, body_24h, sizeof(body_24h), 15) == 0) {
                if (parse_24h(body_24h, &temp_snap) == 0) {
                    if (save_ok && same_place(ckey)) fc_save("rain24h", ckey, body_24h, strlen(body_24h));
                    fprintf(stderr, "[rain] 24h forecast OK (%d points, '%s')\n",
                            temp_snap.count_24h, temp_snap.summary_24h);
                } else {
                    fprintf(stderr, "[rain] 24h forecast parse failed\n");
                }
            } else {
                fprintf(stderr, "[rain] 24h forecast fetch failed\n");
            }
        }

        rain_publish(&temp_snap, time(NULL));

        /* If initial fetch failed, retry quickly (every 10s) until we have data,
         * rather than making the user stare at 'Laden...' for 5 minutes! */
        if (!ever_fresh) {
            fprintf(stderr, "[rain] no new rain forecast yet — retrying in 10s\n");
            for (int i = 0; i < 10 && !s_rain_wake; i++) {
                sleep(1);
            }
            s_rain_wake = 0;
            continue;
        }

        tick_24h = (tick_24h + 1) % 6; /* 6 * 5 min = 30 min */

        /* Sleep 5 minutes (300 s) unless woken up */
        for (int i = 0; i < 300 && !s_rain_wake; i++) {
            sleep(1);
        }
        s_rain_wake = 0;
    }
    return NULL;
}

int buienradar_rain_start(void) {
    pthread_t th;
    if (pthread_create(&th, NULL, rain_thread, NULL) != 0) return -1;
    pthread_detach(th);
    return 0;
}

void buienradar_rain_refresh_async(void) {
    s_rain_wake = 1;
}

void buienradar_rain_get_snapshot(buienradar_rain_snapshot_t * out) {
    if (!out) return;
    pthread_mutex_lock(&s_rain_mtx);
    *out = s_rain_data;
    pthread_mutex_unlock(&s_rain_mtx);
}


#ifdef SIM
/* Headless sim: install a rain snapshot (SIM_RAIN in sim.c). */
void buienradar_rain_sim_set(const buienradar_rain_snapshot_t * in) {
    pthread_mutex_lock(&s_rain_mtx);
    s_rain_data = *in;
    pthread_mutex_unlock(&s_rain_mtx);
}
#endif
