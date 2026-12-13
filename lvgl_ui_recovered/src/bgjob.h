#ifndef TOON_BGJOB_H
#define TOON_BGJOB_H

/* Background fetches that must not fight the UI (and each other).
 *
 * A thread that calls bg_thread_begin() once becomes a "background fetch
 * thread". From then on, every command it starts through http.c, bg_popen()
 * or bg_system():
 *   - waits its turn: one background fetch runs at a time, so three TLS
 *     handshakes no longer fight for the one slow core of a Toon 1 at boot;
 *   - runs at nice 5 (the command `nice`, when the Toon has it; the C call
 *     nice() is not in the Toon 1 firmware's symbol baseline), so touch and
 *     drawing win over curl.
 * Threads that did not call bg_thread_begin() (the UI, boxtalk, LAN pollers
 * such as the meter, Domoticz, healthchecks) are not changed at all.
 *
 * Waiting for the turn gives up after BG_LOCK_WAIT_S and runs anyway, so a
 * stuck fetch can never block the others for long. */

#include <stdio.h>

/* Who goes first when several threads wait for their turn (lower number first).
 * A thread waiting with a lower number always goes before one with a higher
 * number; the job that is running is never interrupted. */
enum { BG_PRIO_USER = 0,            /* something the user just asked for (a refresh, a chart) */
       BG_PRIO_RAIN, BG_PRIO_WEATHER, BG_PRIO_CALENDAR, BG_PRIO_WASTE,
       BG_PRIO_NEWS, BG_PRIO_PRICES, BG_PRIO_UPDATE, BG_PRIOS };

/* Mark the calling thread; call it at the top of the thread function. */
void bg_thread_begin(int prio);

/* Change the priority of the calling (marked) thread for its next jobs, e.g.
 * BG_PRIO_USER while it works for something the user just opened, and back
 * to its own priority after. Call it between jobs, not in the middle of one. */
void bg_set_prio(int prio);

/* popen()/system()/pclose() for a marked thread (plain calls for any other
 * thread). Close a bg_popen() stream with bg_pclose(), not pclose(). */
FILE * bg_popen(const char * cmd, const char * mode);
int    bg_pclose(FILE * f);
int    bg_system(const char * cmd);

/* Block until the box has settled: this process is at least min_age_s old and
 * no background fetch has run or waited for quiet_s seconds. Gives up after
 * max_s. Used by the update check, which is the last job of a start. */
void bg_wait_idle(int min_age_s, int quiet_s, int max_s);

#endif
