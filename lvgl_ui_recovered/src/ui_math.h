#ifndef TOON_UI_MATH_H
#define TOON_UI_MATH_H

#include <math.h>

/* Square root for drawing code (bars, gauges, animation paths). Goes through pow(): plain sqrtf would
 * be a new on-device import for the ABI check (abi-baseline-toon1.txt / -toon2.txt have pow, not sqrtf).
 * Returns 0 for x <= 0. Not for hot loops with thousands of calls. */
static inline float ui_sqrtf(float x) { return x > 0.0f ? (float)pow((double)x, 0.5) : 0.0f; }

#endif
