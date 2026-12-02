#ifndef FLAME_ANIM_H
#define FLAME_ANIM_H

#include "lvgl/lvgl.h"

/* Flicker the flame of a heating glyph (an lv_img showing icon_radiator or
 * icon_flame; call it after setting that picture) at 5 frames per second
 * while it is not hidden. Call once after creating it; the timer goes away
 * with the object. Safe to call again for the same object. */
void flame_anim_attach(lv_obj_t * img);

/* 0 = still flame (set by the simulator from SIM_ANIM=0). */
extern int flame_anim_enabled;

#endif
