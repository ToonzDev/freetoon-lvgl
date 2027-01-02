/*
 * thermostat.c: picks the implementation of thermostat.h.
 *   - Eneco's happ_thermstat through boxtalk.c's boxtalk_* (stock software);
 *   - on ReToon (platform_is_retoon) its toon-boilerd over MQTT
 *     (retoon_bridge.c). The preset temperatures, the temperature offset
 *     and the pre-heating switch are written into its thermostat.json
 *     (schedule_retoon.c), as the weekly program; ReToon reads that file
 *     again by itself. The CH settings return -1 (ReToon's own).
 *   - in client mode, on either system, the master's thermostat through
 *     boxtalk_* -> client_link.c.
 */
#include "thermostat.h"
#include "preset_temps.h"
#include "boxtalk.h"
#include "platform.h"
#include "retoon_bridge.h"
#include "settings.h"
#include "schedule.h"           /* schedule_retoon_set_preset / _set_key */
#include <stdio.h>
#include <stdlib.h>

/* A client Toon (also one on ReToon) controls its master's thermostat:
 * boxtalk.c's boxtalk_* hand that to client_link.c (the master's :10081). */
#define RT (platform_is_retoon() && !settings.client_mode)

int thermostat_set_setpoint(float temp)      { return RT ? retoon_set_setpoint(temp) : boxtalk_set_setpoint(temp); }
int thermostat_step(void) {
    return settings.setpoint_step == 1 || settings.setpoint_step == 10 ? settings.setpoint_step : 5;
}
int thermostat_setpoint_next(int tenths, int up) {
    int s = thermostat_step();
    return up ? (tenths / s + 1) * s : (tenths + s - 1) / s * s - s;
}
static int one_step(int up) {
    float cur = toon_state.setpoint < 5.0f ? 17.0f : toon_state.setpoint;     /* not known yet: from 17 */
    return thermostat_setpoint_user((float)thermostat_setpoint_next((int)(cur * 10.0f + 0.5f), up) / 10.0f);
}
int thermostat_setpoint_increase(void)       { return one_step(1); }
int thermostat_setpoint_decrease(void)       { return one_step(0); }
int thermostat_setpoint_user(float temp)     { return RT ? retoon_set_setpoint(temp) : boxtalk_setpoint_user(temp); }
int thermostat_set_program(int preset)       { return RT ? retoon_set_program(preset) : boxtalk_set_program(preset); }
int thermostat_set_manual(void)              { return RT ? retoon_set_manual() : boxtalk_set_manual(); }
int thermostat_set_manual_preset(int preset) { return RT ? retoon_set_manual_preset(preset) : boxtalk_set_manual_preset(preset); }
int thermostat_resume_schedule(void)         { return RT ? retoon_resume_schedule() : boxtalk_resume_schedule(); }
/* ReToon: "preset <name> lock" is the second tap on a preset */
int thermostat_hold_preset(int preset)       { return RT ? retoon_set_program(preset) : boxtalk_hold_preset(preset); }
int thermostat_set_state_value(int preset, int centi) {
    if (RT) {               /* in ReToon's thermostat.json, as the weekly program */
        if (centi < 500)  centi = 500;
        if (centi > 3000) centi = 3000;
        int rc = schedule_retoon_set_preset(preset, centi);
        retoon_presets_reload();
        if (rc == 0) preset_temps_note(preset, centi);
        return rc;
    }
    int rc = boxtalk_set_state_value(preset, centi);
    if (rc == 0) preset_temps_note(preset, centi);
    return rc;
}
int thermostat_set_boiler_type(int type)     { return RT ? retoon_set_boiler_type(type) : boxtalk_set_boiler_type(type); }
/* ReToon: "preheat" in thermostat.json (true/false; ReToon's default when it
 * is missing is on), read again by toon-boilerd. */
int thermostat_set_preheating(int enable) {
    if (RT) {
        int rc = schedule_retoon_set_key("preheat", enable ? "true" : "false");
        retoon_presets_reload();                   /* the bridge reads the switch back from the file */
        if (rc == 0) toon_state.preheating_enabled = enable ? 1 : 0;
        return rc;
    }
    return boxtalk_set_preheating(enable);
}
/* ReToon: "temp_offset" in thermostat.json, -5.0 .. 5.0 in tenths, missing =
 * 0 (as ReToon's own web page writes it). toon-sensord applies it within
 * ~10 s and reports it back in retoon/climate (seen on .16, 2026-12-17). */
int thermostat_set_temp_offset(float deg) {
    if (RT) {
        int t = (int)(deg * 10.0f + (deg < 0 ? -0.5f : 0.5f));
        if (t < -50) t = -50;
        if (t >  50) t =  50;
        char v[16];
        snprintf(v, sizeof v, "%s%d.%d", t < 0 ? "-" : "", abs(t) / 10, abs(t) % 10);
        int rc = schedule_retoon_set_key("temp_offset", t ? v : NULL);
        if (rc == 0) toon_state.temp_offset = (float)t / 10.0f;   /* until retoon/climate confirms it */
        return rc;
    }
    return boxtalk_set_temp_offset(deg);
}
/* ReToon: toon-boilerd's max_flow_mode / max_flow / max_rate in
 * thermostat.json (as ReToon's own web page writes them; toon-boilerd reads
 * the file again). The bridge fills toon_state.ch_* from it. */
int thermostat_get_ch_settings(void) {
    if (RT) { retoon_presets_reload(); retoon_preset_centi(0); return 0; }   /* loads the file */
    return boxtalk_get_ch_settings();
}
int thermostat_set_ch_settings(int type, int max_temp, int max_rate) {
    if (RT) {
        int rc;
        if (type == CH_INST_MANUAL) {
            /* ReToon takes 20..80 °C and 0.5..10 °C an hour */
            if (max_temp < 20) max_temp = 20;
            if (max_temp > 80) max_temp = 80;
            if (max_rate < 1)  max_rate = 1;
            if (max_rate > 10) max_rate = 10;
            char t[12], r[12];
            snprintf(t, sizeof t, "%d", max_temp);
            snprintf(r, sizeof r, "%d", max_rate);
            rc = schedule_retoon_set_key("max_flow", t);
            if (rc == 0) rc = schedule_retoon_set_key("max_rate", r);
            if (rc == 0) rc = schedule_retoon_set_key("max_flow_mode", "\"fixed\"");
        } else {
            /* Standaard: the boiler's own limit, 3 °C an hour (qt-gui's default) */
            rc = schedule_retoon_set_key("max_rate", "3");
            if (rc == 0) rc = schedule_retoon_set_key("max_flow_mode", "\"boiler\"");
        }
        retoon_presets_reload();
        retoon_preset_centi(0);                    /* read back into toon_state.ch_* */
        return rc;
    }
    return boxtalk_set_ch_settings(type, max_temp, max_rate);
}
