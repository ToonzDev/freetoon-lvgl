#ifndef TOON_PLATFORM_H
#define TOON_PLATFORM_H
#include <stddef.h>

/* (FreeToon on ReToon OS was tried and removed again: docs/RETOON.md,
 * git tag retoon-experiment.) */

/* The touchscreen's evdev node: the first /sys/class/input/eventN whose
 * device name contains "ouchscreen" (Toon 2: event1 "Solomon SSD254x
 * Touchscreen"). Falls back to `dflt` when none is found. */
const char * platform_touch_device(char * buf, size_t n, const char * dflt);

#endif
