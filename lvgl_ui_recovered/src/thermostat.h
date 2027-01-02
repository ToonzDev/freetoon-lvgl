#ifndef TOON_THERMOSTAT_H
#define TOON_THERMOSTAT_H
/*
 * thermostat.h: the thermostat's actions, whatever runs the thermostat
 * (backlog #121 step A). The state (room temperature, setpoint, program,
 * burner, ...) stays in toon_state (boxtalk.h), filled by the source.
 *
 * Implementations (thermostat.c picks one):
 *   - Eneco's happ_thermstat, through boxtalk.c's boxtalk_* functions (they
 *     also forward to the master on a client Toon);
 *   - ReToon's toon-boilerd over MQTT (retoon_bridge.c), on ReToon.
 * Return 0 when the action was sent.
 */

/* setpoint */
int thermostat_set_setpoint(float temp);       /* temporary, as +/- on the stock UI */
int thermostat_setpoint_increase(void);        /* - and +: one step (settings.setpoint_step) */
int thermostat_setpoint_decrease(void);
int thermostat_step(void);                      /* that step, in tenths of a degree: 1, 5 or 10 */
int thermostat_setpoint_next(int tenths, int up);   /* the next whole step above or below it: 20.5 in steps of 1 is 21 or 20 */
int thermostat_setpoint_user(float temp);       /* a setpoint the user typed / dragged */

/* program and presets (0 comfort, 1 home, 2 sleep, 3 away, -1 manual) */
int thermostat_set_program(int preset);
int thermostat_set_manual(void);
int thermostat_set_manual_preset(int preset);
int thermostat_resume_schedule(void);
int thermostat_hold_preset(int preset);
int thermostat_set_state_value(int preset, int centi);   /* a preset's temperature */

/* installation */
int thermostat_set_boiler_type(int type);       /* 0 OpenTherm, 1 on/off */
int thermostat_set_preheating(int enable);
int thermostat_set_temp_offset(float deg);
int thermostat_get_ch_settings(void);
int thermostat_set_ch_settings(int type, int max_temp, int max_rate);

#endif
