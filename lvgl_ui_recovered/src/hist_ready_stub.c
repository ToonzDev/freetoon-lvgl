/*
 * hist_ready_stub.c: PLACEHOLDER, replaced by the history stream (#121).
 *
 * hist_ready_for_retoon() (platform.h) belongs to the history code: it
 * tells the UI-modus "Naar ReToon" button whether FreeToon's own history
 * store is ready to leave hcb_rrd behind. Until that implementation is
 * merged, this weak default says "ready". The real (strong) definition
 * overrides it without any change here; this file can then be deleted
 * (and taken out of APP_SRC in the Makefile).
 */
#include "platform.h"
#include <stddef.h>
#include <stdlib.h>

__attribute__((weak)) const char * hist_ready_for_retoon(void) {
#ifdef SIM
    {   /* sim: SIM_HIST_NOT_READY="reason" shows the refusal */
        const char * s = getenv("SIM_HIST_NOT_READY");
        if (s && *s) return s;
    }
#endif
    return NULL;
}
