/* See sensors.h. */
#include "sensors.h"
#include "boxtalk.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <math.h>

/* Log each source the first time it delivers (several take turns, e.g.
 * humidity from a notify, a dataset and an HTTP poll). Sources are string
 * literals, so comparing pointers is enough. */
#define SRC_MAX 6
static void note_source(const char ** seen, const char * what, const char * src) {
    if (!src) src = "?";
    for (int i = 0; i < SRC_MAX; i++) {
        if (seen[i] == src) return;
        if (!seen[i]) {
            seen[i] = src;
            fprintf(stderr, "[sensors] %s from %s\n", what, src);
            return;
        }
    }
}

static long mono_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec;
}

void sensors_humidity(float pct, int rank, const char * src) {
    static const char * seen[SRC_MAX];
    static long at[HUM_ROOM + 1];            /* when this rank reported last, 0 = never */
    if (!(pct > 0.0f && pct <= 100.0f) || rank < 0 || rank > HUM_ROOM) return;
    long now = mono_s() + 1;
    char what[32];
    snprintf(what, sizeof what, "humidity %.1f%%", pct);
    note_source(seen, what, src);            /* also one that is not used: the log shows how they differ */
    at[rank] = now;
    for (int i = rank + 1; i <= HUM_ROOM; i++)
        if (at[i] && now - at[i] < HUM_GONE_S) return;
    toon_state.humidity = pct;
    toon_state.msg_count++;
}

int sensors_device_uuid(const char * xml, const char * type, char * out, int n) {
    char want[80];
    snprintf(want, sizeof want, "<type>%s</type>", type);
    const char * t = strstr(xml, want);
    if (!t) return -1;
    const char * dev = NULL, * u;
    for (const char * p = xml; (p = strstr(p, "<device>")) != NULL && p < t; p++) dev = p;
    if (!dev || !(u = strstr(dev, "<uuid>"))) return -1;
    const char * end = strstr(dev, "</device>"), * ue;
    u += 6;
    if (!(ue = strstr(u, "</uuid>")) || (end && ue > end) || ue - u < 8 || ue - u >= n) return -1;
    memcpy(out, u, (size_t)(ue - u));
    out[ue - u] = 0;
    return 0;
}

/* 1 = this uuid is hdrv_sensory's first chip, the one away from the electronics */
static int is_primary(const char * uuid) {
    static char prim[64];
    static int tries;
    if (!prim[0] && tries < 20) {            /* the file is written at Eneco's first start */
        static const char * const paths[] = { "/qmf/config/config_hdrv_sensory.xml",
                                              "/mnt/data/qmf/config/config_hdrv_sensory.xml" };
        tries++;
        for (int i = 0; i < 2 && !prim[0]; i++) {
            static char xml[16384];
            FILE * f = fopen(paths[i], "r");
            if (!f) continue;
            size_t n = fread(xml, 1, sizeof xml - 1, f);
            fclose(f);
            xml[n] = 0;
            sensors_device_uuid(xml, "temperatureHumidityPrimary", prim, sizeof prim);
        }
    }
    return prim[0] && uuid && strcmp(uuid, prim) == 0;
}

/* Saturation vapour pressure in hPa (Magnus). pow, not exp: the Toon builds import it already (abi-baseline) */
static float svp(float t) { return (float)(6.112 * pow(10.0, 7.6523 * t / (243.12 + t))); }

float sensors_restate_humidity(float pct, float t_chip, float t_room) {
    if (!(t_room > 0.0f && t_room < 50.0f) || !(t_chip > 0.0f && t_chip < 70.0f)) return 0.0f;
    if (t_chip - t_room > 15.0f || t_chip - t_room < -5.0f) return 0.0f;
    float h = pct * svp(t_chip) / svp(t_room);
    return h > 100.0f ? 100.0f : h;
}

static float g_chip_t;                       /* the first chip's temperature, 0 = not yet */

void sensors_chip_temp(const char * uuid, float t) {
    if (is_primary(uuid)) g_chip_t = t;
}

void sensors_chip_humidity(const char * uuid, float pct) {
    if (!is_primary(uuid)) { sensors_humidity(pct, HUM_CHIP, "HumiditySensor (other chip)"); return; }
    sensors_humidity(pct, HUM_CHIP, "HumiditySensor (first chip)");
    if (!(pct > 0.0f && pct <= 100.0f)) return;
    float h = sensors_restate_humidity(pct, g_chip_t, toon_state.indoor_temp);
    if (h <= 0.0f) return;
    /* a new reading every 5 to 10 seconds: smoothed, so the whole % does not flicker */
    static float avg;
    static long at;
    long now = mono_s() + 1;
    avg = at && now - at < HUM_GONE_S ? avg + (h - avg) * 0.15f : h;
    at = now;
    sensors_humidity(avg, HUM_ROOM, "first chip, for the room temperature");
}

void sensors_air(int eco2, int tvoc, const char * src) {
    static const char * seen[SRC_MAX];
    if (eco2 < 0 && tvoc < 0) return;
    if (eco2 >= 0) toon_state.eco2 = eco2;
    if (tvoc >= 0) toon_state.tvoc = tvoc;
    toon_state.msg_count++;
    note_source(seen, "air quality", src);
}
