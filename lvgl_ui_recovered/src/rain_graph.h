/*
 * rain_graph: one reusable, resizable rain block (a Buienradar forecast).
 *
 * You give it a size and data; it decides what to show and nothing overlaps:
 *   - rain in the graph span: a smooth filled graph, a title "Regen om 19:15" (or
 *     "Regen nu") with "Zwaar, tot 6,5 mm/u" under it, the Licht / Middel / Zwaar levels
 *     (Middel and Zwaar only when the rain reaches them), a grey "Nu" line, a white line at
 *     the first rain, and times along the bottom;
 *   - no rain: "Droog" with "tot 23:30" / "tot morgen 14:30" / "voor 24 uur" and, when rain
 *     is expected within 24 hours, a 24 h strip with a thick blue piece per shower.
 *
 *   rg_t * g = rg_create(parent, w, h, RG_HEADER);
 *   rg_set_snapshot(g, &snap, RG_SPAN_3H);          // the Buienradar snapshot
 *   // or any data (a weather strip, a test):
 *   rg_set_series(g, mm, n, 5, start_min, day, day_start_min, now_min);
 *
 * It only redraws when the data, the clock minute or the settings changed, so it is cheap to
 * call every second.
 */
#ifndef RAIN_GRAPH_H
#define RAIN_GRAPH_H

#include "lvgl/lvgl.h"
#include "buienradar_rain.h"

#define RG_HEADER    0x01   /* title and subtitle (top left), or "Droog" and its text when dry */
#define RG_SPAN_ONLY 0x02   /* when dry: "voor 3 uur" / "voor 24 uur", no 24 h strip (full screen) */
#define RG_DARK      0x04   /* always the colours for a dark background (the dim screen: black, or
                               a theme tile, also when the home tiles are in light mode) */

typedef enum { RG_SPAN_3H = 0, RG_SPAN_24H = 1 } rg_span_t;

/* Levels in mm/u: the line of a level is where that level starts. */
#define RG_MM_LICHT  1.0f
#define RG_MM_MIDDEL 2.5f
#define RG_MM_ZWAAR  7.5f

#define RG_DAY_SLOTS 288    /* the 24 h overview: 5 minute steps */
#define RG_MAX_POINTS 64

typedef struct rg rg_t;

rg_t * rg_create(lv_obj_t * parent, int w, int h, unsigned flags);
lv_obj_t * rg_obj(rg_t * g);
/* Colour behind the block (text outlines use it). Default black. */
void rg_set_bg(rg_t * g, uint32_t rgb);
/* Keep the top right corner (w x h px) free, for buttons floating over the block. */
void rg_reserve_corner(rg_t * g, int w, int h);
/* graph series: n points mm/u, step_min apart, point 0 at start_min (minute of the day).
 * day: 24 h overview (RG_DAY_SLOTS values, 5 min apart, slot 0 at day_start_min), may be NULL.
 * n <= 0: shows "Laden...". */
void rg_set_series(rg_t * g, const float * mm, int n, int step_min, int start_min,
                   const float * day, int day_start_min, int now_min);
void rg_set_snapshot(rg_t * g, const buienradar_rain_snapshot_t * snap, rg_span_t span);

/* Layout check of the last redraw (used by the simulator's rain-test): 0 = fine. */
int rg_check(rg_t * g, char * report, size_t n);
/* How many texts the last redraw drew (a test that checks 0 texts proves nothing). */
int rg_last_text_count(void);

#endif /* RAIN_GRAPH_H */
