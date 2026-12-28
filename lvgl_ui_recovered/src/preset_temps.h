#ifndef TOON_PRESET_TEMPS_H
#define TOON_PRESET_TEMPS_H
/*
 * preset_temps: the temperatures of Comfort / Thuis / Slapen / Weg for a screen, from memory.
 *
 * boxtalk_get_state_value() asks for each one over HTTP: Eneco's happ_thermstat, or on a client the master. The
 * thermostat screen draws them twice a second; asked that way it stood still for 90 ms each time on a Toon 1, and on
 * a client until the time limit while its master is off. Here they are read in the background, every
 * PRESET_TEMPS_S seconds while a screen asks.
 */
#define PRESET_TEMPS_S       30
#define PRESET_TEMPS_RETRY_S 5

int  preset_temps_get(int state);               /* 0..3; centi-degrees, -1 = not known (yet). Returns at once. */
void preset_temps_note(int state, int centi);   /* a new value was accepted: shown at once, then read back */

#endif
