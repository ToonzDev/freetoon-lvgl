#ifndef TOON_HA_MQTT_H
#define TOON_HA_MQTT_H

/*
 * freetoon -> Home Assistant push over MQTT auto-discovery.
 *
 * Publishes the live thermostat + boiler state (from boxtalk's toon_state)
 * to the same broker the Itho bridge already uses (/mnt/data/mqtt.cfg,
 * "host:user:pass"). On connect it emits retained HA discovery configs so
 * HA auto-creates a climate entity + boiler/air sensors under one "Toon"
 * device, then republishes a JSON state blob every HA_PUBLISH_S (20 s,
 * ha_mqtt.c).
 *
 * Availability is a retained LWT (freetoon/toon/availability): when the
 * Toon powers off the broker flips it to "offline" and every entity goes
 * unavailable in HA cleanly -- no polling-integration connection-refused
 * error spam.
 *
 * Control: subscribes to the climate command topics and drives
 * thermostat_set_setpoint() / thermostat_set_program() (thermostat.h, so
 * stock and ReToon alike), so the thermostat is adjustable from HA. The
 * setters are self-locking.
 *
 * Sensor input: freetoon/toon/input/{co2,tvoc,humidity,flow,return} take a plain
 * number from outside (e.g. HA with external probes) and fill the matching
 * toon_state value while the Toon has none of its own; dropped after 10 min
 * without an update.
 *
 * Without /mnt/data/mqtt.cfg the thread just waits: it re-reads the file
 * every 5 s, so a broker set up later is picked up without a restart.
 * Started from main.c after boxtalk.
 */
int ha_mqtt_start(void);
void ha_mqtt_reload(void);   /* mqtt.cfg changed: reconnect with it */

#endif /* TOON_HA_MQTT_H */
