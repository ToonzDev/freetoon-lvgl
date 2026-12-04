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

typedef struct { lv_obj_t * l[3]; } wxicon_t;     /* back, main, front */

wxicon_t * wxicon_create(lv_obj_t * parent);
/* Show the icon for a Buienradar code ("a", "bb", "f", ...) sz px big with its centre at (cx, cy)
 * in the parent, which is pw x ph px. */
void wxicon_set(wxicon_t * w, const char * letter, int sz, int cx, int cy, int pw, int ph, unsigned flags);
void wxicon_hide(wxicon_t * w);

/* Single-layer icons (alpha only) for places that tint one colour, such as the settings tiles. */
const lv_img_dsc_t * wxicon_flat_sun(void);
const lv_img_dsc_t * wxicon_flat_cloud(void);

#endif
