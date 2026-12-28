#ifndef TOON_HOURBARS_H
#define TOON_HOURBARS_H
/* hourbars — today per hour as a small bar chart on the home screen's Energy
 * and Water tiles (as on the dim screen, but per hour).
 *
 * Data: kept here, on the UI thread, from values that already come in live:
 *   - electricity use: the rise of energy_elec_today_kwh() (kWh from the grid);
 *     without it the power (energy_power_w) integrated over time;
 *   - production: energy_solar_w() integrated over time when a solar source is
 *     set up, else the rise of the meter's export registers (energy_readings);
 *   - water: the rise of energy_water_today_m3(), else of water_raw_m3().
 * After a start the hours of today before it are filled once, on a worker
 * thread, from the hourly history (hist_read: elec_quantity_nt/_lt, solar or
 * export, water_quantity); an hour that has no history stays empty.
 *
 * The widget is one object with a custom draw (24 bars, no child objects); it
 * is redrawn only when a bar's height in pixels changes. */
#include "lvgl/lvgl.h"

enum { HB_ELEC = 0, HB_WATER = 1 };

/* A bar chart of `kind` filling the parent's width and `h` px high (place it
 * yourself). Create it before the tile's labels: it is drawn behind them. */
lv_obj_t * hb_create(lv_obj_t * parent, int kind, lv_coord_t h);
/* Place and size the band: from just above `under` (the tile's bottom line, may be
 * NULL) up, at most max_pct of the parent's content, and no higher than the room
 * under labels a / b (either may be NULL). Returns that room in px (the band itself is at least 12).
 * Call after the labels change. */
int hb_fit_below(lv_obj_t * obj, lv_obj_t * a, lv_obj_t * b, lv_obj_t * under, int max_pct);
/* Take the latest values (cheap; call from the tile's refresh). */
void hb_refresh(lv_obj_t * obj);

/* Hour values of today, for tests and the sim: kWh (use, production) or
 * litres (water) per hour 0..23, NaN = no data. Returns the current hour. */
enum { HB_V_USE = 0, HB_V_PROD, HB_V_WATER, HB_V_N };
int  hb_values(int which, float out[24]);
/* Sim: put made-up values in (NaN = no data) instead of live ones. */
void hb_sim_set(int which, const float v[24]);

#endif
