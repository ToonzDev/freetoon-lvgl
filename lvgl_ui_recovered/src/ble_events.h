#ifndef TOON_BLE_EVENTS_H
#define TOON_BLE_EVENTS_H
/*
 * ble_events: decoded advertisements -> events, once each (pure C,
 * host-tested in tests/ble_decode_test.c).
 *
 * A BTHome device repeats every packet in several advertisements (and the
 * scan has no duplicate filter), so the same button press arrives 3..10
 * times. Rules:
 *   - packet id (object 0x00) present: a packet whose id equals the last
 *     one is a repeat and gives no events at all;
 *   - no packet id: a button event counts again only when it differs from
 *     that button's last one or after BLE_EV_REPEAT_S seconds;
 *   - window / door / opening: an event on each change of state, and on
 *     the first state seen when it is "open" (so an open window is timed
 *     from when FreeToon first hears it);
 *   - motion: an event on each new packet that says "motion" (with packet
 *     id), else on a change to motion or every BLE_EV_MOTION_S while it
 *     stays on.
 */
#include "ble_decode.h"
#include <time.h>

#define BLE_EV_REPEAT_S 2
#define BLE_EV_MOTION_S 30

typedef struct {
    int     have_pid, pid;
    int     open_known, open;          /* window/door/opening */
    int     motion_known, motion;
    time_t  motion_at;
    uint8_t btn_last[BLE_MAX_BUTTONS];
    time_t  btn_at[BLE_MAX_BUTTONS];
} ble_evstate_t;

enum { BLE_EV_BUTTON = 1, BLE_EV_OPEN, BLE_EV_CLOSE, BLE_EV_MOTION };

typedef struct {
    int type;      /* BLE_EV_* */
    int button;    /* BLE_EV_BUTTON: 0-based button */
    int event;     /* BLE_EV_BUTTON: BLE_BTN_* */
} ble_event_t;

/* The new events in reading r (state s updated). Returns their count
 * (at most max). s starts zeroed. */
int ble_events(ble_evstate_t * s, const ble_reading_t * r, time_t now, ble_event_t * out, int max);

/* Window pause (an opt-in per window sensor): a pure state machine so the
 * timing is tested on the host. tick() says what to do. */
typedef struct {
    time_t open_since;    /* 0 = closed / unknown */
    int    paused;        /* this sensor caused the pause */
} ble_winstate_t;
enum { BLE_WIN_NOTHING = 0, BLE_WIN_PAUSE, BLE_WIN_RESUME };
/* After an OPEN/CLOSE event (ev) or on a periodic tick (ev = 0): returns
 * BLE_WIN_PAUSE when this window has now been open `minutes`, BLE_WIN_RESUME
 * when it closed after having caused a pause. */
int ble_window_step(ble_winstate_t * w, int ev, time_t now, int minutes);

#endif
