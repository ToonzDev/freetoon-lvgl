#ifndef TOON_RRD_PUSH_H
#define TOON_RRD_PUSH_H


/* 1 if hcb_rrd's config has a logger with this internalAddress (= name). */
int rrd_logger_exists(const char * name);

/* Create a counter logger (Wh, integer; archives 1monthhour + 1yearday, as
 * hcb_rrd keeps for Z-Wave plugs) through hcb_config SetObjectConfig. It has
 * no device behind it: fed through hist_put only. 0 = sent. */
int rrd_create_counter_logger(const char * name);

/* With a HomeWizard/ESPHome P1 as energy source, stop the stock meter
 * loggers (gas_quantity, gas_flow, elec_quantity_nt/_lt, elec_flow) from
 * sampling the meter adapter (deviceUuid -> placeholder, original saved);
 * back on the meter adapter, restore the saved device. Master only. */
void rrd_meter_loggers_sync(void);
/* hcb_rrd's uuid of logger `name` (= its data file names). 0 = found. */
#include <stddef.h>
int  rrd_logger_uuid(const char * name, char * out, size_t outsz);
int  rrd_meter_loggers_start(void);   /* background: after 90 s, then every 10 min and soon after a settings change */

/* Device a logger samples: "" (none), "placeholder" or a device uuid.
 * 0 = logger found, -1 = no such logger, -2 = config not readable. */
int  rrd_logger_device(const char * name, char * dev, size_t devsz);
/* Device, service and variable hcb_rrd samples for a logger (deviceUuid,
 * deviceSvc, deviceVar). 0 = found, -1 = no such logger, -2 = no config. */
int  rrd_logger_source(const char * name, char * dev, size_t devsz, char * svc, size_t svcsz,
                       char * var, size_t varsz);
/* Point logger `name` at device `dev` (uuid characters or "placeholder"),
 * keeping its uuid and history (SetObjectConfig, verified 2026-11-18). */
int  rrd_logger_set_device(const char * name, const char * dev);

/* Loggers whose config has an archive named `rra` ("1monthhour" = plug
 * counters): internalAddress into names[], returns the count. */
int  rrd_loggers_with_rra(const char * rra, char names[][64], int max);

#endif
