/*
 * thermo_ring: the round thermostat, on the thermostat screen and on the home tile (tile_dial.c, BACKLOG 144).
 *
 * A ring over the setpoint range with a knob to drag, two temperatures in the middle, -/+ buttons in the open
 * bottom of the ring and the state in the same opening. The setpoint is sent when the knob is released (one request,
 * not one per step), through the PIN gate like the other thermostat controls.
 *
 *   thermostat screen (flags 0)        the room temperature big, the setpoint under it. While you change the setpoint
 *                                      (drag, - or +) they swap: the setpoint big and light blue; 3 seconds after the
 *                                      last change it is back.
 *   home tile (THERMO_RING_TILE)       the setpoint is the big one, always (light blue while you change it), the room
 *                                      temperature under it. The parts follow the size of the ring: a small one has no
 *                                      words, only the two numbers.
 *
 * Boiler state, from the top of the ring down:
 *   icons    flame (heating), red tap (hot water), blue tap (cold water runs), each with the boiler's
 *            modulation % (OpenTherm only), a red cross when the boiler does not answer; none at rest
 *   status   "Verwarmen", "Warm water", "Koud water", "Voorverwarmen", "Ketel rust", "Niet bereikbaar"; on a tile
 *            also what the program does (thermo_ring_program_text)
 */
#ifndef THERMO_RING_H
#define THERMO_RING_H

#include "lvgl.h"

#define THERMO_RING_TILE    1      /* the look of the home tile */
#define THERMO_RING_PROGRAM 2      /* a tile without the four stands: the stand that runs between the - and + */
#define THERMO_RING_BESIDE  4      /* the tile itself says what the program does, beside or under the ring */

/* A ring of d x d px (device pixels) on `parent`. The returned object is a little larger than the ring (a margin
 * all round, so the knob is a whole circle); the caller centres it on the spot where the ring should be.
 * on_open (or NULL): a tap in the middle. NULL when there is no memory. */
lv_obj_t * thermo_ring_create(lv_obj_t * parent, int d, int flags, lv_event_cb_t on_open);

/* Bring a ring up to date with toon_state; call once or twice a second. */
void thermo_ring_update(lv_obj_t * ring);

/* Locked: the knob and the - and + take no tap and are dimmed (a holiday or "vandaag als" runs). */
void thermo_ring_set_locked(lv_obj_t * ring, int locked);

/* A stand was chosen: the setpoint of the last - or + (kept a few seconds, until the thermostat follows) no longer holds. */
void thermo_ring_drop_hold(void);

/* For the tile, beside the ring: what the boiler does (and its modulation, 0 = not known), and the program: the stand
 * that runs (with_stand) or "Programma", "Handmatig", "Vakantie", "Als zondag". */
const char * thermo_ring_boiler_text(uint32_t * col, int * pct);
const char * thermo_ring_program_text(int with_stand, uint32_t * col);

/* The buttons of the stands, on the screen and on the tile: at rest, and the one that runs. */
#define THERMO_STAND_BG (settings.home_light_mode ? 0xd0d8e2u : (theme_index() == UI_THEME_BLUE ? 0x243242u : THEME_BTN_BG))
#define THERMO_STAND_ON (theme_is_colorful() ? THEME_BTN_ACCENT : 0x3377ccu)

/* Boost: its own colour (not the amber of a holiday), on a stand, its button and the words on the ring. */
#define THERMO_BOOST    (settings.home_light_mode ? 0xd9480f : 0xff7030)
#define THERMO_BOOST_BG (settings.home_light_mode ? 0xffd9c4 : 0x54301e)

/* The program runs, also while a change by hand lasts until its next switch. */
int thermo_schedule_on(void);

#endif
