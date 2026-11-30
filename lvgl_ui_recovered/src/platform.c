/* Stock Toon software vs. ReToon OS - see platform.h. */
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int platform_is_retoon(void) {
    static int cached = -1;
    if (cached < 0) {
        const char * sim = getenv("SIM_RETOON");
        if (sim && *sim) cached = atoi(sim) != 0;
        else cached = access("/etc/retoon-version", F_OK) == 0;
    }
    return cached;
}

const char * platform_touch_device(char * buf, size_t n, const char * dflt) {
    for (int i = 0; i < 16; i++) {
        char path[64], name[128] = "";
        snprintf(path, sizeof path, "/sys/class/input/event%d/device/name", i);
        FILE * f = fopen(path, "r");
        if (!f) continue;
        int got = fgets(name, sizeof name, f) != NULL;
        fclose(f);
        if (got && strstr(name, "ouchscreen")) {
            snprintf(buf, n, "/dev/input/event%d", i);
            return buf;
        }
    }
    snprintf(buf, n, "%s", dflt);
    return buf;
}

void platform_exit_to_retoon(void) {
    FILE * f = fopen(PLATFORM_TO_RETOON_MARKER, "w");
    if (f) fclose(f);
    fprintf(stderr, "[platform] back to ReToon's own UI - exiting\n");
    fflush(NULL);
    _exit(0);
}
