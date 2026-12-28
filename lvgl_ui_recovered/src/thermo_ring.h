/*
 * thermo_ring: the round thermostat of the thermostat screen (STYLEGUIDE section "Thermostaat").
 *
 * A ring over the setpoint range with a knob to drag, the room temperature in the middle (big), the
 * setpoint under it, -/+ buttons in the open bottom of the ring and the boiler state in the same
 * opening. While you change the setpoint (drag, - or +) the big number shows the setpoint (light blue)
 * and the small line shows the room temperature; 3 seconds after the last change it is back.
 *
 * Boiler state, from the top of the ring down:
 *   icons    flame (heating), red tap (hot water), blue tap (cold water runs), each with the boiler's
 *            modulation % (OpenTherm only), a red cross when the boiler does not answer; none at rest
 *   status   "Verwarmen", "Warm water", "Koud water", "Voorverwarmen", "Ketel rust", "Niet bereikbaar"
 *
 * One ring at a time. The setpoint is sent when the knob is released (one request, not one per step),
 * through the PIN gate like the other thermostat controls. The home tile (tile_dial.c) will share this
 * later (BACKLOG 144).
 */
#ifndef THERMO_RING_H
#define THERMO_RING_H

#include "lvgl.h"

/* A ring of d x d px (device pixels) on `parent`. The returned object is a little larger than the ring (a margin
 * all round, so the knob is a whole circle); the caller centres it on the spot where the ring should be. */
lv_obj_t * thermo_ring_create(lv_obj_t * parent, int d);

/* Bring the ring up to date with toon_state; call about twice a second. */
void thermo_ring_update(void);

/* Locked: the knob and the - and + take no tap and are dimmed (a holiday or "vandaag als" runs). */
void thermo_ring_set_locked(int locked);

#endif
