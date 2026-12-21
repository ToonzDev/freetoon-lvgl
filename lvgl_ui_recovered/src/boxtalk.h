#ifndef TOON_BOXTALK_H
#define TOON_BOXTALK_H
#include <stddef.h>   /* size_t */

#include <stdint.h>

/* Shared state — written by BoxTalk thread, read by LVGL main thread.
   Use volatile + atomic semantics for primitive types; the BoxTalk thread
   only ever assigns to these (no read-modify-write). LVGL widget updates
   happen in the main thread on a periodic timer. */
typedef struct {
    volatile int    connected;       /* 0/1 */
    volatile float  indoor_temp;     /* °C, ambient sensor */
    volatile float  boiler_temp;     /* °C, boiler return temp */
    volatile float  boiler_in_temp;  /* °C, CH return (retour) water temperature */
    volatile float  boiler_out_temp; /* °C, CH flow (aanvoer) water temperature */
    volatile float  water_pressure;  /* bar, central heating water pressure */
    volatile float  modulation_level;/* %, boiler modulation level (DID 17 / otCurrentModulationLevel) */
    volatile int    ot_comm_error;   /* 0/1, OT communication error flag */
    volatile int    boiler_type;     /* 0=OpenTherm, 1=On/Off; -1=unknown */
    volatile float  temp_offset;     /* °C, happ_thermstat's room-temp correction
                                        (the qt-gui "Temperatuurcorrectie"); already
                                        included in indoor_temp */
    volatile int    temp_offset_valid; /* 1 once GetTempOffset has answered */
    volatile float  humidity;        /* %  */
    volatile int    eco2;            /* ppm */
    volatile int    tvoc;            /* ppb */
    volatile int    voc_index;       /* % (ReToon retoon/voc) */
    char            voc_quality[16]; /* good/fair/moderate/poor/warmup (ReToon) */
    volatile float  setpoint;        /* °C — current thermostat (room) setpoint */
    volatile float  ch_setpoint;     /* °C — control setpoint: target CH water
                                        temperature happ_thermstat is commanding
                                        the boiler to reach. Comes from
                                        BoilerInfo.ControlSetpoint notifies
                                        (published by quby_bridge after DID 1
                                        writes). Distinct from the room
                                        setpoint above. */
    volatile int    burner_on;       /* 0/1 boiler firing for CH */
    volatile int    dhw_on;          /* 0/1 boiler firing for hot water */
    volatile int    msg_count;       /* total notify messages received */
    volatile int    program_state;   /* happ "programState" = scheme MODE, NOT the
                                        preset: 0=MANUAL 1=BASE(follow schedule)
                                        2=TEMPOVERRIDE 8=LOCKEDBASE, -1=unknown */
    volatile int    active_state;    /* happ "activeState" = the LIVE comfort preset:
                                        0=Comfort 1=Home 2=Sleep 3=Away, -1=manual */
    volatile int    preheating_enabled; /* 0/1 = happ "maxPreheatTime" > 0. happ_thermstat
                                           owns and persists this; there is no local copy. */
    volatile int    preheating_active;  /* 0/1 = burnerInfo == 3: boiler firing to reach the
                                           NEXT block's setpoint (same test as stock qt-gui) */
    volatile int    max_preheat_time;   /* happ "maxPreheatTime", minutes; 0 = off */
    volatile float  next_setpoint;      /* °C — happ "nextSetpoint" (next block), 0 = unknown */
    volatile int    next_time;          /* happ "nextTime", epoch s of next block, 0 = unknown */
    /* Verwarmingsinstallatie (qt-gui Instellingen > Verwarming), from
     * happ_thermstat GetChSettings: heatingType 3 = Standaard (90°, 3°/h),
     * 0 = Handmatig; the max flow temperature and the max heating rate. */
    volatile int    ch_inst_valid;      /* 1 once GetChSettings has answered */
    volatile int    ch_heating_type;
    volatile float  ch_max_temp;        /* °C, maxHeaterTemp (6..90) */
    volatile float  ch_max_rate;        /* °C per hour, maxHeatingRate (1..8) */
} toon_state_t;

#define PROG_MANUAL        0   /* manual hold, no schedule */
#define PROG_BASE          1   /* follow the weekly program */
#define PROG_TEMPOVERRIDE  2   /* override to a preset until the next switch */
#define PROG_LOCKEDBASE    8   /* override held indefinitely (2nd tap of preset) */

/* Human-readable label for the effective current mode (handles manual override). */
const char* program_label(void);

/* Classify air quality from CO2 (ppm) + TVOC (ppb). Returns an empty
 * string if neither input is valid. Buckets:
 *   eCO2 (ppm):  <700 Excellent, <1000 Good, <1500 Fair, <2000 Poor, else Bad
 *   TVOC (ppb):  <100 Excellent, <300 Good, <500 Fair, <1000 Poor, else Bad
 *   final = worse of the two */
const char *  air_quality_label(int eco2, int tvoc);
unsigned int  air_quality_color(int eco2, int tvoc);

extern toon_state_t toon_state;

/* Thread safety primitives */
void boxtalk_lock(void);
void boxtalk_unlock(void);
void boxtalk_get_snapshot(toon_state_t * out);

/* Start BoxTalk client in a background thread. Returns 0 on success.
   On ReToon (no Eneco hub) it is not started unless /mnt/data/freetoon_boxtalk
   exists; boxtalk_running() says whether it was. */
int boxtalk_start(void);
int boxtalk_running(void);

/* Send a setpoint change via SetThermostatSetpoint action.
   Called from main thread; thread-safe via internal lock. */
int boxtalk_set_setpoint(float temp);

/* Manual increase / decrease — these call ManualSetpointIncrease/Decrease
   actions on happ_thermstat (the same verbs qt-gui uses for +/- buttons). */
int boxtalk_setpoint_increase(void);
int boxtalk_setpoint_decrease(void);
/* Absolute setpoint from a user control (dial); like +/- a temporary override. */
int boxtalk_setpoint_user(float temp);

void boxtalk_request_setpoint_refresh(void);
/* A live CH water pressure reading (bar) from another source (OTGW): sets the
 * value and keeps it from aging out (6 h without live readings -> unknown). */
void boxtalk_set_water_pressure_live(float bar);

/* Force a fresh CurrentTemperature pull from happ_thermstat so the dim
   screen doesn't show a stale value when the TemperatureSensor notify
   subscription throttles. Called on screen wake. */
void boxtalk_request_indoor_refresh(void);

/* Query boiler flow/return temps (BoilerInfo is query-only, no notifies). */
void boxtalk_request_boiler_refresh(void);

/* Program/scheme switching. state in 0..3 (Comfort/Home/Sleep/Away).
   Pass -1 (or call boxtalk_set_manual) to force manual override. */
int boxtalk_set_program(int state);
int boxtalk_set_manual(void);
int boxtalk_set_manual_preset(int preset);
/* Resume schedule = pick the preset the schedule says is active right
 * now and call set_program(N). Used by the on-screen "Scheduled" toggle. */
int boxtalk_resume_schedule(void);
/* Hold preset 0..3 until changed (LOCKEDBASE), in one command. */
int boxtalk_hold_preset(int preset);
/* Drive the temporary-override expiry. Call from a 1 s UI tick. When a
 * +/- nudge is outstanding and the schedule's "current preset" rolls
 * over (next switch point passed), this auto-calls resume_schedule. */
void boxtalk_tick(void);
/* Returns the preset (0..3) the schedule was on when the override armed,
 * or -1 when no override is in flight. Used by the UI to keep the right
 * preset button highlighted while active_state is parked at -1. */
int  boxtalk_temp_override_origin(void);

/* Per-preset room-setpoint stored inside happ_thermstat. state in 0..3
 * (Comfort/Home/Sleep/Away). Get returns centi-°C (1850 = 18.5 °C) or -1
 * on error. Set takes centi-°C, clamps to [500, 3000]; returns 0 on
 * success. These are the temperatures the schedule daemon snaps to when
 * it transitions between presets. */
int boxtalk_get_state_value(int state);
int boxtalk_set_state_value(int state, int centi);


/* Low-level send wrapper for callers that need to issue ad-hoc BoxTalk
   action XML (e.g. inbox.c's DeleteNotification). */
int boxtalk_send_raw_xml(const char * xml);

/* Boiler control type (OpenTherm vs On/Off). GetBoilerType is read-only;
   the response updates toon_state.boiler_type asynchronously.
   SetBoilerType WRITES to the live boiler: it persists config and pokes
   the OpenTherm gateway. type: 0=OpenTherm, 1=On/Off. */
int boxtalk_get_boiler_type(void);
int boxtalk_set_boiler_type(int type);

/* Pre-heating (aanwarmvervroeging): same call as qt-gui's
   ThermostatApp.togglePreheating(). enable=1 lets happ_thermstat start heating
   ahead of a scheduled block so the room is warm when it starts; enable=0
   turns it off. happ_thermstat persists the setting (maxPreheatTime) itself.
   Not available in client mode (returns -1): the slave's own happ_thermstat
   is not the one controlling the boiler. */
int boxtalk_set_preheating(int enable);

/* True when the UI should show the "pre-heating" status: burnerInfo 3 and a
   program running (stock qt-gui shows "Program Off" in manual mode). */
int   boxtalk_preheat_shown(void);
/* Pre-heat target: the next block's setpoint (°C), falling back to the
   current setpoint when nextSetpoint is unknown. */
float boxtalk_preheat_target(void);
/* Minutes until the next block starts, rounded to 5 and at least 5, as
   ThermostatSidePanel.qml nextBlockPreheating(); -1 when nextTime unknown. */
int   boxtalk_preheat_minutes(void);
/* " in 1u30" / " in 45 min" (leading space, localised) for the time until the
   next block, or "" when unknown. buf >= 24. */
void  boxtalk_preheat_eta(char * buf, int len);

/* Room-temperature correction, owned by happ_thermstat (persisted there as
   i2cTempError) and shared with the stock qt-gui. happ_thermstat adds it to
   every sensor reading, so indoor_temp already includes it and the
   thermostat regulates on the corrected value.
   GetTempOffset is read-only; the response updates toon_state.temp_offset.
   AdjustTempOffset SETS the absolute offset in °C (not a delta), exactly as
   qt-gui's TemperatureCorrectionScreen does; it sends no response, so the
   setter re-reads with GetTempOffset. Clamped to qt-gui's ±6.0, 0.1 steps. */
int boxtalk_get_temp_offset(void);
int boxtalk_set_temp_offset(float deg);
/* Verwarmingsinstallatie, shared with qt-gui (service "Thermostat"):
   GetChSettings fills toon_state.ch_*; SetChSettings writes heatingType
   (CH_INST_STANDARD / CH_INST_MANUAL), max flow temperature 6..90 °C and
   max heating rate 1..8 °C per hour, then reads them back. Not on a client. */
#define CH_INST_STANDARD 3
#define CH_INST_MANUAL   0
#define CH_INST_CURVE    101   /* ReToon only: its heating curve (max flow by outside temperature) */
int boxtalk_get_ch_settings(void);
int boxtalk_set_ch_settings(int type, int max_temp, int max_rate);
/* 1 on a client Toon whose FreeToon master takes the heating settings
   (temperature correction, pre-heating, Verwarmingsinstallatie) through
   /api/heating; the setters above then go there. */
int boxtalk_heating_remote(void);

/* ---- hcb_config (ConfigProvider) plumbing ---- */
extern volatile int config_response_ready;
extern char         config_response_buf[65536];
int boxtalk_set_object_config(const char * config_xml);

/* Repeat of the program/scheme declarations above (harmless). */
int boxtalk_set_program(int state);
int boxtalk_set_manual(void);

/* Subscribe to an arbitrary serviceid. Used by tile_slots_init() so
 * marketplace integrations can deliver notifies through the same parser
 * path. Returns 0 on send success, <0 if the broker socket is down. */
int boxtalk_subscribe_service(const char * service_id);

/* hdrv_zwave (built-in Z-Wave controller) — native BoxTalk path.
 * Response to GetDevices lands in zwave_response_buf (poll zwave_response_ready,
 * clear by writing 0). */
extern volatile int zwave_response_ready;
extern char         zwave_response_buf[16384];
int boxtalk_zwave_get_devices(void);
int boxtalk_zwave_heal(void);
int boxtalk_zwave_basic_set(const char * uuid, int node_id, int state);
int boxtalk_zwave_set_name(const char * uuid, const char * name);

/* Runtime device UUIDs (derived from the Toon's hostname/serial) for inbox +
 * notify, so the serial isn't hardcoded in the binary. */
const char * boxtalk_our_uuid(void);
const char * boxtalk_zwave_uuid(void);   /* <host>:hdrv_zwave */
const char * boxtalk_dev_base(void);     /* <host> part of every daemon uuid */
const char * boxtalk_usermsg_uuid(void);

/* hcb_netcon (WiFi) — native BoxTalk path. Scan/status responses land in
 * netcon_response_buf (poll netcon_response_ready, clear by writing 0). */
extern volatile int netcon_response_ready;
extern char         netcon_response_buf[16384];
/* scan answers (GetWirelessNetworksResponse) have their own slot */
extern volatile int netcon_scan_ready;
extern char         netcon_scan_buf[16384];
int boxtalk_wifi_get_status(void);
int boxtalk_wifi_scan(void);
int boxtalk_wifi_set(const char * args);   /* SetWirelessNetworkInformation (wifi_eneco.c) */
int boxtalk_wifi_disconnect(void);

/* QueryStateVariable to any device; the answer carries `reqid` (chosen and
 * registered by the caller before the call). 0 = sent. */
int boxtalk_query_var(const char * dest, const char * service, const char * var,
                      const char * reqid);

#endif
