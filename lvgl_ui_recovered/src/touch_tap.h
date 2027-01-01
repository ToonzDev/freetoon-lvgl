/* touch_tap: read the Toon 2 touchscreen without losing a short tap.
 * No LVGL in here, so a host test can run it (tests/touch_tap_test.c).
 *
 * LVGL's own reader (lv_drivers/indev/evdev.c) reads everything that is waiting and keeps only the last state. A press
 * and a release that arrive between two reads (30 ms apart, more when a screen is being drawn) then look as if nothing
 * happened. A finger is slower than that, a click over VNC is not: x11vnc handles the mouse events that came in while it
 * was reading the screen all at once. So this stops at each press and each release; the rest waits for the next read. */
#ifndef TOUCH_TAP_H
#define TOUCH_TAP_H

typedef struct {
    int x, y, down;             /* what to report */
    int nx, ny, ndown;          /* being received, until its SYN_REPORT */
    int started;
    int seen;                   /* touch_tap_activity: this press was counted */
} touch_tap_t;

/* Reads the waiting events of `fd` (non-blocking) into `t`, up to and including the first press or release.
 * The first time it asks where the last touch was: the kernel only sends a position that changed, so a tap at the place
 * of the last one before a restart comes without it.
 * Returns 1 when it stopped at one: there can be more, so read again soon. 0: nothing is waiting any more. */
int touch_tap_read(int fd, touch_tap_t * t);

/* After every read: does this count as somebody touching the screen? Awake: as long as the finger is down. Dimmed: only
 * the press itself. A long press on the gear dims while the finger is still on it, and that finger must not wake the
 * Toon again when it stays a little longer (#184). */
int touch_tap_activity(touch_tap_t * t, int dimmed);

#endif
