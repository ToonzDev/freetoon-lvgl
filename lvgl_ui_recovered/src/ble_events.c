/* See ble_events.h. */
#include "ble_events.h"
#include <string.h>

static int push(ble_event_t * out, int n, int max, int type, int button, int event) {
    if (n >= max) return n;
    out[n].type = type;
    out[n].button = button;
    out[n].event = event;
    return n + 1;
}

int ble_events(ble_evstate_t * s, const ble_reading_t * r, time_t now, ble_event_t * out, int max) {
    int n = 0;
    int with_pid = (r->have & BV_PID) != 0;
    if (with_pid) {
        if (s->have_pid && s->pid == r->pid) return 0;      /* a repeat of the last packet */
        s->have_pid = 1;
        s->pid = r->pid;
    }
    /* buttons */
    int nb = r->nbtn < BLE_MAX_BUTTONS ? r->nbtn : BLE_MAX_BUTTONS;
    for (int b = 0; b < nb; b++) {
        int e = r->btn[b];
        if (e == BLE_BTN_NONE) { s->btn_last[b] = 0; continue; }   /* released: the next press counts as new */
        int fresh = with_pid || s->btn_last[b] != e || now - s->btn_at[b] > BLE_EV_REPEAT_S;
        s->btn_last[b] = (uint8_t)e;
        s->btn_at[b] = now;
        if (fresh) n = push(out, n, max, BLE_EV_BUTTON, b, e);
    }
    /* window / door / opening: one open state */
    int has_open = 1, open = 0;
    if (r->have & BV_WINDOW)       open = r->window;
    else if (r->have & BV_DOOR)    open = r->door;
    else if (r->have & BV_OPENING) open = r->opening;
    else has_open = 0;
    if (has_open) {
        if (!s->open_known) {
            s->open_known = 1;
            s->open = open;
            if (open) n = push(out, n, max, BLE_EV_OPEN, 0, 0);
        } else if (open != s->open) {
            s->open = open;
            n = push(out, n, max, open ? BLE_EV_OPEN : BLE_EV_CLOSE, 0, 0);
        }
    }
    /* motion */
    if (r->have & BV_MOTION) {
        int m = r->motion;
        int ev = 0;
        if (m) {
            if (with_pid) ev = 1;
            else ev = !s->motion_known || !s->motion || now - s->motion_at >= BLE_EV_MOTION_S;
        }
        s->motion_known = 1;
        s->motion = m;
        if (ev) {
            s->motion_at = now;
            n = push(out, n, max, BLE_EV_MOTION, 0, 0);
        }
    }
    return n;
}

int ble_window_step(ble_winstate_t * w, int ev, time_t now, int minutes) {
    if (ev == BLE_EV_OPEN) {
        if (!w->open_since) w->open_since = now;
    } else if (ev == BLE_EV_CLOSE) {
        w->open_since = 0;
        if (w->paused) { w->paused = 0; return BLE_WIN_RESUME; }
        return BLE_WIN_NOTHING;
    }
    if (minutes > 0 && w->open_since && !w->paused && now - w->open_since >= (time_t)minutes * 60) {
        w->paused = 1;
        return BLE_WIN_PAUSE;
    }
    if (minutes <= 0 && w->paused) {          /* the option was switched off meanwhile */
        w->paused = 0;
        return BLE_WIN_RESUME;
    }
    return BLE_WIN_NOTHING;
}
