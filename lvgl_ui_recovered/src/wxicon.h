/*
 * wxicon: the weather icon. Up to three tinted alpha layers (a sun or moon behind, the cloud,
 * drops / bolt / snow in front), drawn by gen_wx_layers.py as crisp 40 and 80 px shapes.
 * Clouds are white, grey or blue; the sun, moon and bolt keep their own colour.
 */
#ifndef WXICON_H
#define WXICON_H

#include "lvgl/lvgl.h"

#define WXI_LIGHT 0x01      /* for a light (white) background: darker colours */
#define WXI_SOFT  0x02      /* paler colours (the dim screen's forecast strip) */

/* Subtle animation (see wxicon.c): one shared 1 s timer moves the layers a few pixels (1 frame a
 * second, home and dim screen alike). Rain and snow fall through a box cut off at the bottom of the icon,
 * the sun turns on the spot, the mist lines drift in turns, and the lightning flashes quickly now and
 * then. Off with settings.weather_anim_enabled or the master settings.anim_enabled; on the dim screen
 * too (settings.anim_dim_enabled is for the overlay effects only), only the lightning does not flash. */
typedef struct wxicon_s {
    lv_obj_t * l[3];                 /* back, main, front */
    lv_obj_t * clip, * drops;        /* falling rain / snow: a box and its picture, made when needed */
    lv_obj_t * fog[4];               /* the four mist lines, made when needed */
    const lv_img_dsc_t * const * set;/* the layer pictures of the size shown */
    int sz, zoom;                    /* the size it is shown at, and the zoom of that size */
    unsigned char kind[3];           /* animation of each layer (wa_t in wxicon.c) */
    unsigned char moved;             /* 1 while a layer is off its resting place */
    unsigned char flash;             /* step of the lightning flash, 0 = none */
    signed char last[3];             /* the frame each layer shows now (0 = resting), so unchanged frames cost nothing */
    unsigned char steps;             /* frames its animation plays, 0 = it does not move */
    unsigned char act;               /* frame being played now, 0 = resting */
    unsigned char cool;              /* seconds it still rests before it may start again */
    unsigned char has_bolt;          /* 1 = lightning (no flash on the dim screen) */
    struct wxicon_s * prev, * next;  /* all icons that exist, for the timer */
    /* what the last wxicon_set showed: the same call again (a refresh every second) changes nothing,
     * so it does not reset a running animation */
    char c_letter[8];                /* "" = nothing cached */
    int c_sz, c_cx, c_cy, c_pw, c_ph, c_moon;
    unsigned c_flags;
} wxicon_t;

wxicon_t * wxicon_create(lv_obj_t * parent);
/* Show the icon for a Buienradar code ("a", "bb", "f", ...) sz px big with its centre at (cx, cy)
 * in the parent, which is pw x ph px. */
void wxicon_set(wxicon_t * w, const char * letter, int sz, int cx, int cy, int pw, int ph, unsigned flags);
void wxicon_hide(wxicon_t * w);
/* How many animations started and how many one-second ticks passed since the start (a test reads this:
 * on average one animation every 3 seconds on a busy screen). */
void wxicon_stats(unsigned * starts, unsigned * ticks);

/* Single-layer icons (alpha only) for places that tint one colour, such as the settings tiles. */
const lv_img_dsc_t * wxicon_flat_sun(void);
const lv_img_dsc_t * wxicon_flat_cloud(void);

#endif
