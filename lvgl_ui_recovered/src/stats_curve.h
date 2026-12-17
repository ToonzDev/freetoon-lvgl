/*
 * stats_curve: a day of power as a filled curve (backlog #136), drawn like
 * the rain graph (rain_graph.c): every pixel column one anti-aliased span,
 * so a full-width curve costs one custom draw, no chart objects.
 *
 *   lv_obj_t * c = sc_create(parent, w, h);
 *   sc_set(c, use_w, prod_w, n, step_s, t0, now);   // values in W, NaN = no data
 *
 * Usage fills upward from the zero line in the metric's colour, production
 * (export) downward in green (sc_set_colours). The y axis gets round W/kW
 * steps, the x axis the hours of the day at an interval that fits the width.
 * A tap shows the time and value under the finger. Used by the Statistics
 * screen's "Nu" view when "Lijn" is on (screen_stats.c); sim mode "daycurve"
 * renders it with made-up data.
 */
#ifndef STATS_CURVE_H
#define STATS_CURVE_H

#include "lvgl/lvgl.h"

#define SC_MAX_POINTS 288          /* a day in 5-minute steps */

lv_obj_t * sc_create(lv_obj_t * parent, int w, int h);
/* n values step_s apart, the first at t0 (unix time; a day starts at local
 * midnight). prod may be NULL. now: points after it are not drawn (today). */
void sc_set(lv_obj_t * obj, const float * use, const float * prod, int n, int step_s, long t0, long now);
/* colours (default: electricity purple 0xaa77ff, production orange 0xeeaa22) */
void sc_set_colours(lv_obj_t * obj, uint32_t use_rgb, uint32_t prod_rgb);

#endif
