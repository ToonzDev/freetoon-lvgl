#ifndef SCREEN_WEATHER_HOURLY_H
#define SCREEN_WEATHER_HOURLY_H

#include "lvgl/lvgl.h"

/* The hourly forecast of one day (screen_weather_hourly.c). day_idx indexes
 * weather_state.days[] (0 = today, which scrolls to the current hour). Opened
 * from a day card on the forecast screen and from the 14-day list. */
void screen_weather_hourly_show(int day_idx);

#endif

