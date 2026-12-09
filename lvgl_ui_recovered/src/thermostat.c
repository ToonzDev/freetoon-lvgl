/*
 * thermostat.c: picks the implementation of thermostat.h.
 *   - Eneco's happ_thermstat through boxtalk.c's boxtalk_* (stock software);
 *   - on ReToon (platform_is_retoon) its toon-boilerd over MQTT
 *     (retoon_bridge.c). What toon-boilerd does not offer over MQTT returns
 *     -1: temperature offset, preheating (it does that by itself) and the
 *     CH settings. The preset temperatures are written into its
 *     thermostat.json (schedule_retoon.c), as the weekly program.
 *   - in client mode, on either system, the master's thermostat through
 *     boxtalk_* -> client_link.c.
 */
#include "thermostat.h"
#include "boxtalk.h"
#include "platform.h"
#include "retoon_bridge.h"
#include "settings.h"
#include "schedule.h"           /* schedule_retoon_set_preset */

/* A client Toon (also one on ReToon) controls its master's thermostat:
 * boxtalk.c's boxtalk_* hand that to client_link.c (the master's :10081). */
#define RT (platform_is_retoon() && !settings.client_mode)

int thermostat_set_setpoint(float temp)      { return RT ? retoon_set_setpoint(temp) : boxtalk_set_setpoint(temp); }
int thermostat_setpoint_increase(void) {
    return RT ? retoon_set_setpoint(toon_state.setpoint + 0.5f) : boxtalk_setpoint_increase();
}
int thermostat_setpoint_decrease(void) {
    return RT ? retoon_set_setpoint(toon_state.setpoint - 0.5f) : boxtalk_setpoint_decrease();
}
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
        return rc;
    }
    return boxtalk_set_state_value(preset, centi);
}
int thermostat_set_boiler_type(int type)     { return RT ? retoon_set_boiler_type(type) : boxtalk_set_boiler_type(type); }
int thermostat_set_preheating(int enable)    { if (RT) { (void)enable; return -1; } return boxtalk_set_preheating(enable); }
int thermostat_set_temp_offset(float deg)    { if (RT) { (void)deg; return -1; } return boxtalk_set_temp_offset(deg); }
int thermostat_get_ch_settings(void)         { return RT ? 0 : boxtalk_get_ch_settings(); }
int thermostat_set_ch_settings(int type, int max_temp, int max_rate) {
    if (RT) { (void)type; (void)max_temp; (void)max_rate; return -1; }
    return boxtalk_set_ch_settings(type, max_temp, max_rate);
}
