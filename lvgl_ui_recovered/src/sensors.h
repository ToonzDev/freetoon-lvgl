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

/* Humidity comes from several places at once on stock firmware, and they do not
 * agree. hdrv_sensory reports its two chips, both inside the warm Toon, so both
 * too low (.16: 45 % and 36 %, 56 % in the room); happ_thermstat passes on the
 * first one. The best source that still reports is used; taking them all made
 * the number jump up and down (user report, 2026-12-30). */
enum { HUM_OUTSIDE,      /* MQTT input: only for a Toon without a value */
       HUM_CHIP,         /* a chip as it is */
       HUM_THERMOSTAT,   /* happ_thermstat's thermostatInfo */
       HUM_ROOM };       /* for the room's temperature: from the first chip, or ReToon's */
#define HUM_GONE_S 600   /* a better source counts until it has been silent this long */
/* Relative humidity in %; values outside 0 < v <= 100 are ignored. */
void sensors_humidity(float pct, int rank, const char * src);
/* A TemperatureSensor / HumiditySensor notify of the device with this uuid. The
 * humidity of hdrv_sensory's first chip (temperatureHumidityPrimary) is restated
 * for the room temperature on the screen, as ReToon does. */
void sensors_chip_temp(const char * uuid, float t);
void sensors_chip_humidity(const char * uuid, float pct);
/* The same amount of water in air of t_room instead of t_chip: its relative
 * humidity in %, or 0 when the temperatures cannot be right. */
float sensors_restate_humidity(float pct, float t_chip, float t_room);
/* The uuid of the first <device> with this <type> in a config_*.xml. 0 = found. */
int  sensors_device_uuid(const char * xml, const char * type, char * out, int n);
/* eCO2 in ppm and TVOC in ppb; a value < 0 is "not in this reading". */
void sensors_air(int eco2, int tvoc, const char * src);

#endif
