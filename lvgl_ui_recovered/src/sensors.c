/* See sensors.h. */
#include "sensors.h"
#include "boxtalk.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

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

int sensors_humidity_rank(const char * uuid) {
    static char room[64];
    static int tries;
    if (!room[0] && tries < 20) {            /* the file is written at Eneco's first start */
        static const char * const paths[] = { "/qmf/config/config_hdrv_sensory.xml",
                                              "/mnt/data/qmf/config/config_hdrv_sensory.xml" };
        tries++;
        for (int i = 0; i < 2 && !room[0]; i++) {
            static char xml[16384];
            FILE * f = fopen(paths[i], "r");
            if (!f) continue;
            size_t n = fread(xml, 1, sizeof xml - 1, f);
            fclose(f);
            xml[n] = 0;
            sensors_device_uuid(xml, "temperatureHumidityAmbient", room, sizeof room);
        }
    }
    return room[0] && uuid && strcmp(uuid, room) == 0 ? HUM_ROOM : HUM_CHIP;
}

void sensors_air(int eco2, int tvoc, const char * src) {
    static const char * seen[SRC_MAX];
    if (eco2 < 0 && tvoc < 0) return;
    if (eco2 >= 0) toon_state.eco2 = eco2;
    if (tvoc >= 0) toon_state.tvoc = tvoc;
    toon_state.msg_count++;
    note_source(seen, "air quality", src);
}
