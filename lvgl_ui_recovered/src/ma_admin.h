/*
 * Meter-adapter management (add / configure / remove), ported from the stock
 * qt-gui eMetersSettings app + qb/utils/ZWaveUtils.qml.
 *
 *  - Status: hdrv_p1 dataset "usageDevicesInfo" (one entry per adapter:
 *    uuid, name, driver status string, deviceStatus 0/1/2, and the usages
 *    elec/gas/solar/... it measures).
 *  - Add / remove: hdrv_zwave, serviceId "Administration", IncludeDevice /
 *    ExcludeDevice with event + eventTimeout. The reply arrives when the
 *    inclusion/exclusion window ends and carries a JSON string <pb> with
 *    status (added / deleted / canceled / failed / keyGrant / ssaAuth),
 *    devType and uuid. S2 keyGrant is accepted automatically (as stock);
 *    ssaAuth (PIN entry) is declined.
 *  - Force remove: hdrv_zwave specific1 RemoveDevice <uuid>.
 *  - Meter selection: hdrv_p1 specific1 GetMeasureCapabilities,
 *    GetSensorConfiguration, SetSensorConfiguration (all adapters at once).
 *
 * All calls are asynchronous; results land in state read with the ma_get_*
 * copies, each with a sequence number the UI polls for changes.
 */
#ifndef MA_ADMIN_H
#define MA_ADMIN_H

#define MA_MAX_DEV   4
#define MA_MAX_USAGE 6
#define MA_MAX_SENS  8
#define MA_MAX_CAPS  12

typedef struct {
    char type[8];      /* elec / gas / solar / heat / water */
    int  measure;      /* 0 analog, 1 p1, 2 laser */
    int  status;
    /* Analog meters: pulse configuration as the driver reports it (stock
     * eMetersSettings units, see screen_meteradapters.c). -1 = not reported. */
    int    meter_type;     /* elec: 0 pulse, 1 disk; gas: 0 */
    int    divider_type;   /* unit id: 0 imp/kWh, 4 Wh/imp, 5 rev/kWh, 9 a=, 10 rev/m3, 11 L/pulse */
    double divider;        /* pulses per unit after conversion (driver value) */
} ma_usage_t;

typedef struct {
    char uuid[48];
    char ident[48];        /* deviceIdentifier, e.g. "Meetmodule 1" */
    char status_str[64];   /* driver-supplied, already localised */
    int  dev_status;       /* 0 not configured, 1 not connected, 2 OK */
    int  n_usage;
    ma_usage_t usage[MA_MAX_USAGE];
    char model[4];         /* "v2" / "v3" / "v4" when FreeToon's own Z-Wave driver knows it, else "" */
} ma_dev_t;

typedef struct {
    int  seq;              /* bumps on every dataset update; 0 = none yet */
    int  n;
    char status_str[64];
    ma_dev_t dev[MA_MAX_DEV];
} ma_info_t;

enum { MA_OP_NONE = 0, MA_OP_INCLUDE, MA_OP_EXCLUDE };

typedef struct {
    int  op;               /* MA_OP_* of the running / last operation */
    int  busy;             /* waiting for the driver's reply */
    int  seq;              /* bumps when a final result arrives */
    int  ssa_declined;     /* device asked for an S2 PIN; we declined */
    char status[24];       /* added / deleted / canceled / failed / timeout / ... */
    char dev_type[48];
    char uuid[48];
} ma_admin_t;

typedef struct {
    char uuid[48];
    int  n;
    char sensor[MA_MAX_SENS][16];  /* p1Elec, analogGas, analogSolar, ... */
} ma_sens_t;

typedef struct {
    int  seq;              /* bumps when a GetSensorConfiguration reply lands */
    int  n;
    ma_sens_t dev[MA_MAX_DEV];
} ma_sensconf_t;

typedef struct {
    int  seq;              /* bumps when a GetMeasureCapabilities reply lands */
    char uuid[48];
    int  n;
    char cap[MA_MAX_CAPS][16];     /* p1Elec, analogElec, laserElec, p1Gas, ... */
} ma_caps_t;

/* boxtalk.c hooks */
int  ma_is_p1_uuid(const char * uuid);
void ma_subscribe(void);
void ma_handle_action(const char * xml);   /* every <action> message */

/* status */
void ma_get_info(ma_info_t * out);
/* FreeToon's own Z-Wave driver (no hdrv_p1): meteradapter_own.c fills the
 * status from the driver's node list, readings and /ma_config (the sensors
 * set in the adapter). A usage's measure is -1 only while the adapter's
 * model is not known. The seq only moves when something changed. With
 * that driver the meter selection calls below go to its /ma_config. */
void ma_own_set_info(const ma_info_t * in);
/* 1 when any adapter in usageDevicesInfo measures `type` ("solar", ...). */
int  ma_has_usage(const char * type);

/* add / remove */
int  ma_include_start(void);
int  ma_include_stop(void);
int  ma_exclude_start(void);
int  ma_exclude_stop(void);
int  ma_force_remove(const char * dev_uuid);
void ma_admin_timeout(void);               /* UI gave up waiting */
void ma_get_admin(ma_admin_t * out);

/* Connection test of the meter adapter (after placing a repeater), on the
 * stock scale 0..10, good from 3 (stock ConnectionQualityScreen). hdrv_zwave:
 * specific1 testNodeHealth on the adapter's device (can take minutes); own
 * driver: freetoon_zwave's /health (NOPs, up to a minute). Async: start, then
 * read the state; seq goes up when a test ends. */
typedef struct {
    int  busy;         /* a test runs */
    int  seq;          /* bumped when one ends */
    int  ok;           /* the last one gave a result */
    int  health;       /* 0..10 */
    int  sent;         /* own driver: NOPs sent (0 = unknown) */
    long avg_ms;       /* own driver: mean time of the delivered ones (-1 = unknown) */
} ma_health_t;
#define MA_HEALTH_GOOD 3
int  ma_health_start(void);                /* 0 = started; -1 = no meter adapter / busy */
void ma_get_health(ma_health_t * out);
int  ma_is_meter_type(const char * dev_type);

/* Smart plugs (Z-Wave screen). After pairing, a plug must be adopted by
 * happ_smartplug with EnableDevice(ZwUuid) — as the stock "add plug" flow
 * does — or it gets no hcb_rrd loggers (no history in Stekkers).
 * ma_zwave_is_plug: 1 = the device reports an electricity counter
 * (hdrv_zwave getDevices.json), 0 = not (yet), -1 = no answer. */
int  ma_zwave_is_plug(const char * zw_uuid);
int  ma_enable_plug(const char * zw_uuid);

/* meter selection */
int  ma_request_sensor_config(void);
int  ma_request_caps(const char * dev_uuid);
void ma_get_sensor_config(ma_sensconf_t * out);
void ma_get_caps(ma_caps_t * out);
/* Send the full configuration (all adapters). Result via ma_get_set_result. */
int  ma_set_sensor_config(const ma_sensconf_t * all);
void ma_get_set_result(int * seq, int * ok);

/* Pulse configuration of one analog meter (stock SetMeterConfiguration):
 * resource "elec"/"gas"/"solar"; meter_type < 0 = leave out (as stock does
 * for solar). Result via ma_get_meter_result. */
int  ma_set_meter_config(const char * dev_uuid, const char * resource,
                         int meter_type, double divider, int divider_type);
void ma_get_meter_result(int * seq, int * ok);

#endif
