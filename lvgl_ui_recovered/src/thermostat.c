/*
 * thermostat.c: picks the implementation of thermostat.h. Today always
 * Eneco's happ_thermstat (boxtalk.c); on ReToon its toon-boilerd
 * (retoon_bridge.c), once that is back.
 */
#include "thermostat.h"
#include "boxtalk.h"

int thermostat_set_setpoint(float temp)          { return boxtalk_set_setpoint(temp); }
int thermostat_setpoint_increase(void)           { return boxtalk_setpoint_increase(); }
int thermostat_setpoint_decrease(void)           { return boxtalk_setpoint_decrease(); }
int thermostat_setpoint_user(float temp)         { return boxtalk_setpoint_user(temp); }
int thermostat_set_program(int preset)           { return boxtalk_set_program(preset); }
int thermostat_set_manual(void)                  { return boxtalk_set_manual(); }
int thermostat_set_manual_preset(int preset)     { return boxtalk_set_manual_preset(preset); }
int thermostat_resume_schedule(void)             { return boxtalk_resume_schedule(); }
int thermostat_hold_preset(int preset)           { return boxtalk_hold_preset(preset); }
int thermostat_set_state_value(int preset, int centi) { return boxtalk_set_state_value(preset, centi); }
int thermostat_set_boiler_type(int type)         { return boxtalk_set_boiler_type(type); }
int thermostat_set_preheating(int enable)        { return boxtalk_set_preheating(enable); }
int thermostat_set_temp_offset(float deg)        { return boxtalk_set_temp_offset(deg); }
int thermostat_get_ch_settings(void)             { return boxtalk_get_ch_settings(); }
int thermostat_set_ch_settings(int type, int max_temp, int max_rate) {
    return boxtalk_set_ch_settings(type, max_temp, max_rate);
}
