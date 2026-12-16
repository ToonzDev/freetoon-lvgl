#ifndef TOON_ICONS_H
#define TOON_ICONS_H

/* The built-in bitmap icons (generated icon_*.h, pulled in by icons.c) and a
 * few small helpers that pick an icon or its colour: moon phase, day/night,
 * waste type accent, wind direction. */

#include "lvgl/lvgl.h"

extern const lv_img_dsc_t icon_flame;
extern const lv_img_dsc_t icon_flame_1;     /* flicker frames of the round thermostat's flame */
extern const lv_img_dsc_t icon_flame_2;
extern const lv_img_dsc_t icon_flame_3;
extern const lv_img_dsc_t icon_flame_4;
extern const lv_img_dsc_t icon_chart;
extern const lv_img_dsc_t icon_faucet;
extern const lv_img_dsc_t icon_drop;
extern const lv_img_dsc_t icon_fan;
extern const lv_img_dsc_t icon_radiator;
extern const lv_img_dsc_t icon_radiator_1;   /* flicker frames of the flame (same radiator) */
extern const lv_img_dsc_t icon_radiator_2;
extern const lv_img_dsc_t icon_radiator_3;
extern const lv_img_dsc_t icon_radiator_4;
extern const lv_img_dsc_t icon_ha;        /* Home Assistant logo (home Devices button) */
extern const lv_img_dsc_t icon_domoticz;  /* Domoticz logo (home Devices button) */


/* The moon phase as one of 8 slots: 0 new, 2 first quarter, 4 full, 6 last quarter. */
int moon_phase_slot(void);

/* 1 if the sun is currently above the horizon (daytime), else 0. Sunrise/sunset
   computed for the Netherlands; used to hide the night moon during the day. */
int is_daytime_now(void);

extern const lv_img_dsc_t icon_trash_lg;
extern const lv_img_dsc_t icon_trash;

extern const lv_img_dsc_t icon_wind_arrow;

/* Text accent colour of a waste type's label: the colour of its icon
 * (wastekind.c), for the current light/dark home. */
unsigned int         waste_accent_for_label(const char * label);

/* Arrow angle (0.1° units, 0..3599) for the buienradar wind-direction
 * code ("N", "NO", "NNW", …): where the wind blows TO, i.e. the code's
 * bearing + 180°. Returns -1 for unknown / empty. */
int wind_dir_angle(const char * dir);

extern const lv_img_dsc_t icon_trash_lg;

#endif
