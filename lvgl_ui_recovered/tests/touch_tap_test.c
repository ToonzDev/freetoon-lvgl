/* Host test for touch_tap.c: taps that arrive all at once, as x11vnc sends them, must all be seen. */
#include "../src/touch_tap.h"
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fails, checks, w;
#define CHECK(c, what) do { checks++; if (!(c)) { printf("FAIL: %s\n", what); fails++; } } while (0)

static void ev(int type, int code, int value) {
    struct input_event e; memset(&e, 0, sizeof e);
    e.type = type; e.code = code; e.value = value;
    if (write(w, &e, sizeof e) != sizeof e) fails++;
}
/* the order of ptr_abs_mt() in our x11vnc */
static void press(int x, int y) {
    ev(EV_ABS, ABS_MT_SLOT, 0); ev(EV_ABS, ABS_MT_TRACKING_ID, 1); ev(EV_ABS, ABS_MT_POSITION_X, x); ev(EV_ABS, ABS_MT_POSITION_Y, y);
    ev(EV_KEY, BTN_TOUCH, 1); ev(EV_ABS, ABS_X, x); ev(EV_ABS, ABS_Y, y); ev(EV_SYN, SYN_REPORT, 0);
}
static void move(int x, int y) { ev(EV_ABS, ABS_MT_POSITION_X, x); ev(EV_ABS, ABS_MT_POSITION_Y, y); ev(EV_SYN, SYN_REPORT, 0); }
static void release(void) { ev(EV_ABS, ABS_MT_TRACKING_ID, -1); ev(EV_KEY, BTN_TOUCH, 0); ev(EV_SYN, SYN_REPORT, 0); }

int main(void) {
    int p[2];
    if (pipe(p)) return 1;
    w = p[1]; int r = p[0];
    fcntl(r, F_SETFL, O_NONBLOCK);
    touch_tap_t t; memset(&t, 0, sizeof t);

    CHECK(touch_tap_read(r, &t) == 0 && !t.down, "nothing waiting");
    press(100, 50); release();                                     /* a click over VNC */
    CHECK(touch_tap_read(r, &t) == 1 && t.down && t.x == 100 && t.y == 50, "press and release at once: first the press");
    CHECK(touch_tap_read(r, &t) == 1 && !t.down && t.x == 100, "then the release, at the same place");
    CHECK(touch_tap_read(r, &t) == 0 && !t.down, "then nothing");

    press(10, 20); release(); press(300, 400); release();          /* two clicks at once */
    CHECK(touch_tap_read(r, &t) && t.down && t.x == 10, "two clicks: press 1");
    CHECK(touch_tap_read(r, &t) && !t.down && t.x == 10, "two clicks: release 1, not yet at the place of click 2");
    CHECK(touch_tap_read(r, &t) && t.down && t.x == 300 && t.y == 400, "two clicks: press 2");
    CHECK(touch_tap_read(r, &t) && !t.down, "two clicks: release 2");

    press(0, 0); move(5, 5); move(80, 90);                         /* a drag: only the last place matters */
    CHECK(touch_tap_read(r, &t) && t.down && t.x == 0, "drag: the press where it began");
    CHECK(touch_tap_read(r, &t) == 0 && t.down && t.x == 80 && t.y == 90, "drag: the last place, in one read");
    move(120, 130); release();
    CHECK(touch_tap_read(r, &t) == 1 && !t.down && t.x == 120, "drag: released at its end");

    ev(EV_ABS, ABS_MT_POSITION_X, 700); ev(EV_KEY, BTN_TOUCH, 1);  /* half a report: wait for the rest */
    CHECK(touch_tap_read(r, &t) == 0 && !t.down && t.x == 120, "half a report changes nothing yet");
    ev(EV_SYN, SYN_REPORT, 0);
    CHECK(touch_tap_read(r, &t) == 1 && t.down && t.x == 700, "the rest arrives");
    release();
    CHECK(touch_tap_read(r, &t) == 1 && !t.down, "released");
    CHECK(touch_tap_read(-1, &t) == 0, "no touchscreen");

    printf(fails ? "touch_tap: %d failed\n" : "touch_tap: %d checks ok\n", fails ? fails : checks);
    return fails != 0;
}
