#ifndef TOON_RETOON_BRIDGE_H
#define TOON_RETOON_BRIDGE_H
#include <stddef.h>   /* size_t */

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
 * Only on ReToon (platform_is_retoon()), and not on a ReToon Toon that stays
 * a client of its master (PLATFORM_RETOON_CLIENT_FLAG, platform.h): main.c
 * starts the bridge only when client mode is off. Without that flag,
 * platform_retoon_startup() switches client mode off for the run, so the
 * thermostat comes from ReToon. */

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

/* ReToon's heating curve as text ("-10° > 45°, 15° > 30°"), from thermostat.json
 * max_flow_curve; for the Verwarmingsinstallatie row when its mode is the curve. */
void retoon_ch_curve_text(char * out, size_t sz);

/* 1 while the bridge is connected to ReToon's broker and has a boiler state. */
int  retoon_bridge_connected(void);
/* toon-boilerd's heat request ("heat"), also while the boiler makes hot water:
 * toon_state.burner_on is that request only while no hot water runs (the
 * flame shown). For "Ketel via andere Toon", which passes the request on. */
int  retoon_heat_demand(void);

/* ReToon's thermostat switch: "hvac" in retoon/boiler. toon-boilerd knows
 * only "heat" (the thermostat is on) and "off" (no heat asked for, only its
 * frost protection), and starts "off" on a fresh install (ReToon README).
 * Source: ReToon-images docs/mqtt.md and source/retoon/toon-boiler
 * (thermostat.c command(): "hvac heat" / "hvac off"; write_state()).
 *   retoon_hvac()          1 = heat, 0 = off, -1 = not known (no state yet,
 *                          no "hvac" key, or a value ReToon may add later)
 *   retoon_hvac_raw()      the value as received ("" = none), into buf
 *   retoon_season_raw()    "season" as received ("heat" / "cool", "" = none)
 *   retoon_heating_off()   1 = warn: the bridge has a state and hvac is "off"
 *   retoon_set_hvac(on)    send "hvac heat" / "hvac off" (0 = queued).
 * Only for the thermostat on this Toon (not in client mode: the master
 * decides); the callers check that. */
int  retoon_hvac(void);
void retoon_hvac_raw(char * buf, int n);
void retoon_season_raw(char * buf, int n);
int  retoon_heating_off(void);
int  retoon_set_hvac(int on);

/* Feed one retained message as if it came from the broker (sim and tests:
 * SIM_RT_BOILER / SIM_RT_CLIMATE in sim.c). */
void retoon_bridge_feed(const char * topic, const char * payload);


/* WiFi on ReToon (retoon_wifi.c): ReToon's toon-wifi, answers in
 * netcon_response_buf as hcb_netcon's XML. 0 = started (one at a time). */
int  retoon_wifi_get_status(void);
int  retoon_wifi_scan(void);
int  retoon_wifi_connect(const char * ssid, const char * key);

#endif
