#ifndef TOON_SENSORS_H
#define TOON_SENSORS_H
/*
 * sensors.h: the Toon 2's room sensors (humidity, eCO2, TVOC), whatever
 * measures them (backlog #121 step A).
 *
 * Screens and history read toon_state.humidity / .eco2 / .tvoc; a source
 * hands its readings in here instead of writing those fields itself. On
 * stock firmware the sources are Eneco's (boxtalk.c: the HumiditySensor and
 * vocSensor services, happ_thermstat's thermostatInfo dataset); under ReToon
 * retoon_bridge.c hands in the humidity of its retoon/climate topic (eCO2 and
 * TVOC, retoon/voc, are not read there yet). A client Toon gets
 * the master's values through client_link.c (state_fields.def), as before.
 *
 * src names the source for the log ("[sensors] humidity from ...", once per
 * change of source).
 */

/* Relative humidity in %; values outside 0 < v <= 100 are ignored. */
void sensors_humidity(float pct, const char * src);
/* eCO2 in ppm and TVOC in ppb; a value < 0 is "not in this reading". */
void sensors_air(int eco2, int tvoc, const char * src);

#endif
