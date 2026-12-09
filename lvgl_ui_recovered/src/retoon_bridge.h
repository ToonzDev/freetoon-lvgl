#ifndef TOON_RETOON_BRIDGE_H
#define TOON_RETOON_BRIDGE_H

/* The thermostat on ReToon OS (docs/RE-FREETOON_STRATEGY.md, section 4.2).
 *
 * ReToon's toon-boilerd owns the boiler and talks MQTT on 127.0.0.1:1883:
 *   retoon/boiler     (retained JSON) target, preset, hold, program, heat,
 *                     hw_active, ot, link, next "HH:MM preset", raw OpenTherm
 *                     values "id<N>": "<type> <hex>" (f8.8: id17 modulation,
 *                     id25 flow, id28 return, id18 water pressure) ...
 *   retoon/climate    (retained JSON) temperature, humidity, temp_offset
 *   retoon/boiler/set commands, one per line: "target 20.5",
 *                     "preset comfort [lock]", "program resume|on|off",
 *                     "hvac heat|off", "mode ot|onoff"
 * The bridge fills toon_state from the first two and turns FreeToon's
 * thermostat actions (boxtalk_set_* on ReToon) into commands. Preset
 * temperatures are not on MQTT: they are read from ReToon's
 * /mnt/data/toon-os/config/thermostat.json, and changed only in ReToon.
 *
 * Only on ReToon (platform_is_retoon()); there the thermostat always comes
 * from ReToon, also when FreeToon's client mode is set. */

int  retoon_bridge_start(void);

/* FreeToon's thermostat actions on ReToon (0 = command queued). */
int  retoon_set_setpoint(float temp);           /* temporary, like +/- on stock */
int  retoon_set_program(int preset);            /* tap on a preset (2nd tap = lock) */
int  retoon_set_manual(void);                   /* weekly program off */
int  retoon_set_manual_preset(int preset);      /* program off, this preset */
int  retoon_resume_schedule(void);              /* program on, follow it again */
int  retoon_set_boiler_type(int type);          /* 0 = OpenTherm, 1 = on/off */

/* Preset temperature from thermostat.json in centi-°C (0..3 = comfort, home,
 * sleep, away), -1 when unknown. */
int  retoon_preset_centi(int preset);
void retoon_presets_reload(void);   /* after FreeToon wrote thermostat.json */

/* 1 while the bridge is connected to ReToon's broker and has a boiler state. */
int  retoon_bridge_connected(void);


/* WiFi on ReToon (retoon_wifi.c): ReToon's toon-wifi, answers in
 * netcon_response_buf as hcb_netcon's XML. 0 = started (one at a time). */
int  retoon_wifi_get_status(void);
int  retoon_wifi_scan(void);
int  retoon_wifi_connect(const char * ssid, const char * key);

#endif
