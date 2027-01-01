/* touch_tap.c: see touch_tap.h. */
#include "touch_tap.h"
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/input.h>

int touch_tap_activity(touch_tap_t * t, int dimmed) {
    int first = t->down && !t->seen;
    t->seen = t->down;
    return dimmed ? first : t->down;
}

int touch_tap_read(int fd, touch_tap_t * t) {
    struct input_event e;
    if (fd < 0) return 0;
    if (!t->started) {
        struct input_absinfo a;
        t->started = 1;
        if (ioctl(fd, EVIOCGABS(ABS_X), &a) == 0) t->x = t->nx = a.value;
        if (ioctl(fd, EVIOCGABS(ABS_Y), &a) == 0) t->y = t->ny = a.value;
    }
    while (read(fd, &e, sizeof e) == (ssize_t)sizeof e) {
        if (e.type == EV_ABS) {
            if (e.code == ABS_X || e.code == ABS_MT_POSITION_X) t->nx = e.value;
            else if (e.code == ABS_Y || e.code == ABS_MT_POSITION_Y) t->ny = e.value;
            else if (e.code == ABS_MT_TRACKING_ID) {       /* a new finger also sends BTN_TOUCH */
                if (e.value == -1) t->ndown = 0;
                else if (e.value == 0) t->ndown = 1;
            }
        } else if (e.type == EV_KEY && e.code == BTN_TOUCH) {
            if (e.value == 0) t->ndown = 0;
            else if (e.value == 1) t->ndown = 1;
        } else if (e.type == EV_SYN && e.code == SYN_REPORT) {
            int change = t->ndown != t->down;
            t->x = t->nx; t->y = t->ny; t->down = t->ndown;
            if (change) return 1;
        }
    }
    return 0;
}
