/* Platform helpers - see platform.h. */
#include "platform.h"
#include <stdio.h>
#include <string.h>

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
