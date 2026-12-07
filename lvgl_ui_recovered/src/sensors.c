/* See sensors.h. */
#include "sensors.h"
#include "boxtalk.h"
#include <stdio.h>
#include <string.h>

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

void sensors_humidity(float pct, const char * src) {
    static const char * seen[SRC_MAX];
    if (!(pct > 0.0f && pct <= 100.0f)) return;
    toon_state.humidity = pct;
    toon_state.msg_count++;
    note_source(seen, "humidity", src);
}

void sensors_air(int eco2, int tvoc, const char * src) {
    static const char * seen[SRC_MAX];
    if (eco2 < 0 && tvoc < 0) return;
    if (eco2 >= 0) toon_state.eco2 = eco2;
    if (tvoc >= 0) toon_state.tvoc = tvoc;
    toon_state.msg_count++;
    note_source(seen, "air quality", src);
}
