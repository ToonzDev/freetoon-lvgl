#ifndef DEVOVERLAY_H
#define DEVOVERLAY_H
/* devoverlay: the developer numbers on every screen (Settings > Info > Ontwikkelaar).
 *
 * A black strip at the top right of the system layer, left of a window's X, with RAM/FPS on the first line and CPU/load on the second when all
 * are enabled (text from sysinfo_strip()), and a dot where the screen is touched. The strip and the dot are not clickable:
 * a tap goes through to the screen below. They follow settings.dev_cpu / dev_mem / dev_fps / dev_touch; call
 * devoverlay_apply() once at start and after one of them changed. */
#include "lvgl/lvgl.h"

void devoverlay_apply(void);

#ifdef SIM
lv_obj_t * devoverlay_sim_strip(void);   /* the strip, or NULL when none was made */
lv_obj_t * devoverlay_sim_dot(void);
void devoverlay_sim_tick(void);          /* the one-second tick, now */
#endif
#endif
