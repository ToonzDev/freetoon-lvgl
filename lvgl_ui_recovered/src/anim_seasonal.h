#ifndef ANIM_SEASONAL_H
#define ANIM_SEASONAL_H

#include <time.h>
#include "anim_overlay.h"

/* Which seasonal effect belongs on this local date and time (ANIM_EFFECT_NONE
 * if none). Pure: no LVGL, no clock, so a host test can walk the whole year.
 *   31 Dec from 18:00 and 1 Jan before 06:00   fireworks
 *   5 Dec                                      Sint
 *   14 Feb                                     hearts
 *   24-26 Dec                                  Christmas (snow + decorations)
 *   Easter Sunday and Monday                   Easter (eggs and a rabbit)
 *   27 Apr (26 Apr if the 27th is a Sunday)    King's Day (orange confetti)
 */
anim_effect_t anim_seasonal_effect(const struct tm * tm);

/* 1 when a Buienradar weather icon code is snow (i, t, u, v, w). Besides the
 * calendar, snow also plays while it snows or is expected to (anim_overlay.c). */
int anim_icon_is_snow(const char * icon);

#endif
