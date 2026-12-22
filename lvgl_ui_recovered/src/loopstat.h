/* loopstat.h -- where the UI thread's CPU goes, measured on a running Toon.
 *
 *     kill -USR2 $(pidof toonui)      (Toon 2; Toon 1: the toonui-toon1 pid)
 *
 * starts a 40 s measurement of the main loop; the result goes to toonui.log
 * as "[loopstat]" lines: wake-ups/s, the main thread's CPU (its own clock and
 * /proc utime+stime), context switches, redraws (count, pixels, render ms),
 * the fbdev flush, the time spent in lv_timer_handler and outside it, and per
 * LVGL timer callback how often it ran, its CPU and its wall-clock time
 * (which shows a callback that blocks on a socket or a lock without using the
 * CPU), and the wall-clock time of lv_timer_handler and ui_idle_tick. A callback shows as its
 * address: `addr2line -f -e build/toonui <addr>` on the unstripped build
 * (the Toon 2 binary is not stripped; the sim prints names).
 *
 * The sim runs the same loop off-screen: `toonui-sim loopstat [s] [home|dim]`.
 * Costs nothing while not measuring (one flag test per loop pass). */
#ifndef LOOPSTAT_H
#define LOOPSTAT_H

#include "lvgl/lvgl.h"

#define LOOPSTAT_DEFAULT_SECS 40

/* The main loop's longest sleep between two lv_timer_handler() calls (main.c;
 * the sim's loopstat uses the same rule). */
#define MAIN_LOOP_MAX_SLEEP_MS 1000

void loopstat_install_signal(void);        /* SIGUSR2 -> loopstat_request(40) */
void loopstat_request(int secs);           /* async-signal-safe */
int  loopstat_active(void);
/* Main loop hooks: _pass_start() before lv_timer_handler(), _after_handler()
 * right after it. drv: the display driver (its flush/monitor are wrapped
 * while measuring). Returns 1 from _pass_start when a measurement just ended. */
int  loopstat_pass_start(lv_disp_drv_t * drv);
void loopstat_after_handler(void);
/* Runs fn (the main loop's ui_idle_tick) and, while measuring, adds its
 * wall-clock time to the report. */
void loopstat_idle_tick(void (*fn)(void));

#endif
