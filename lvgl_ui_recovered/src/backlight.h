#ifndef TOON_BACKLIGHT_H
#define TOON_BACKLIGHT_H

/* Set the panel backlight. level is on a fixed 0..1000 scale (clamped) and
   scaled to the max_brightness of the first device under /sys/class/backlight
   (fallback mp3309-bl). A level above 0 never rounds down to off. */
void backlight_set(int level);
/* Ambient-light sensor (Toon 2 LTR-303). raw: -1 if no sensor. auto_level maps
   ambient light into [dim..active]; -1 when no sensor (use the fixed value). */
int  backlight_als_raw(void);            /* cached, non-blocking */
int  backlight_auto_level(int dim, int active);
void backlight_als_start(void);          /* start the background sensor poller */

#endif
