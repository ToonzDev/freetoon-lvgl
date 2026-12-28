#ifndef ZWAVE_MA_H
#define ZWAVE_MA_H
/*
 * zwave_ma: the Eneco meter adapter's model, configuration and readings
 * (what hdrv_p1 did on the original software). The map is from the ReToon
 * developer (2026-12-09); the v2 frames match hdrv_p1's on .24 byte for byte.
 *
 * Models (Manufacturer Specific: manufacturer / product type / product id):
 *   v2  0x0122 or 0x0128 / 0x0000 / 0x0000
 *   v3  0x0130 / 0x0002 / 0x0000
 *   v4  0x0130 / 0x0002 / 0x0001
 *
 * Configuration parameters (v2 numbers one lower than v3 / v4):
 *                         v2   v3/v4
 *   input 2 mode           0     1    0 off, 1 gas, 2 heat, 3 water (water: v4 only)
 *   input 2 divider        1     2    gas: always 400 (the gas divider is applied on the Toon)
 *   input 1 mode           2     3    0 off, 1 electricity (import), 2 solar (export)
 *   input 1 divider        3     4    4 x imp/kWh (4000 = 1000 imp/kWh)
 *   digital port           -     5    1 P1 (smart meter), 2 laser
 *   laser divider          -     6    newer firmware only
 * Mode and port parameters are 1 byte; dividers 2 bytes on a v2 (as hdrv_p1
 * sends them), 2 or 4 bytes on a v3 / v4: the size the adapter reports in
 * its Configuration Report is used.
 *
 * Endpoints (Meter Table Monitor): v2 1 gas / heat / water (input 2),
 * 2 analog input 1, 3 = 1.8.2, 4 = 2.8.2, 5 = 1.8.1, 6 = 2.8.1;
 * v3 1 gas, 2 analog import, 3 analog export (solar), 4 = 1.8.2, 5 = 2.8.2,
 * 6 = 1.8.1, 7 = 2.8.1, 8 heat; v4 as v3 + 9 water. Import / export comes
 * from the report's rate type, not from the endpoint number. OBIS x.8.1 is
 * the low tariff, x.8.2 the normal one.
 */
#include "zwave_proto.h"

enum { ZW_MA_UNKNOWN = 0, ZW_MA_V2 = 2, ZW_MA_V3 = 3, ZW_MA_V4 = 4 };

/* what a meter adapter reading is (zw_reading_t.role) */
enum { ZW_ROLE_NONE = 0, ZW_ROLE_ELEC, ZW_ROLE_ELEC_ANALOG, ZW_ROLE_SOLAR,
       ZW_ROLE_GAS, ZW_ROLE_WATER, ZW_ROLE_HEAT };

/* the parameter numbers of a model; -1 = none */
typedef struct { int in2_mode, in2_div, in1_mode, in1_div, digital, laser_div; } zw_ma_params_t;

int  zw_ma_model_of(int mfr_id, int prod_type, int prod_id);
int  zw_ma_model(const zw_node_t *nd);
const char *zw_ma_model_name(int model);            /* "v2" / "v3" / "v4" / "" */
const zw_ma_params_t *zw_ma_params(int model);      /* NULL when unknown */
const char *zw_ma_role_name(int role);              /* "elec", "gas", ... / "" */

/* Read the model (Manufacturer Specific Get, when not known yet) and the
 * configuration parameters of that model (Configuration Get each). Gets
 * only; blocks up to a few seconds. Returns the model (0 = not known). */
int  zw_ma_identify(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id);

/* FreeToon's sensor names the model can read (p1Elec, analogElec,
 * laserElec, p1Gas, analogGas, analogHeat, analogSolar, analogWater);
 * none while the model is not known. Returns the count. */
int  zw_ma_caps(const zw_node_t *nd, const char **out, int max);
/* The sensors the adapter reads now: the ones last set here, else what the
 * modes and readings show. Comma separated. */
extern int zw_ma_retry_ms;   /* zw_ma_set_*: the wait before a parameter is read back again (bench) */
void zw_ma_sensors(const zw_controller_t *ctrl, const zw_node_t *nd, char *out, size_t n);

/* Set the sensors (comma separated FreeToon names) on the meter adapter:
 * the mode and divider parameters of its model, an input not chosen is
 * switched off (mode 0); anything the model cannot do is refused. Every
 * written parameter is read back. WRITES. 0 = done and read back equal;
 * -1 not delivered, -2 refused (err says why), -3 read back different. */
int  zw_ma_set_sensors(zw_serial_t *ser, zw_controller_t *ctrl, const char *csv, char *err, size_t en);
/* The pulse setting of an analog meter, as stock SetMeterConfiguration
 * (divider = pulses per kWh / m3, type = stock unit id): elec / solar go
 * into input 1's divider (4 x imp/kWh, truncated, as hdrv_p1); gas stays
 * on the Toon (hdrv_p1 never sends it). Same return codes. */
int  zw_ma_set_divider(zw_serial_t *ser, zw_controller_t *ctrl, const char *res, double divider,
                       int type, char *err, size_t en);

/* Classify a Meter Table Monitor reading of the meter adapter (role,
 * tariff, meter type) from its model's layout; leaves it as parsed when
 * the model is not known. */
void zw_ma_classify(const zw_controller_t *ctrl, const zw_node_t *nd, zw_reading_t *rd);
/* The factor for analog gas readings: the adapter counts with its own
 * divider (input 2, 400 = 4 x 100 pulses per m3); hdrv_p1 applies the
 * meter's real pulses per m3 on the Toon. Only after an explicit save with
 * analogGas from FreeToon (ctrl->ma_sensors), never from P0 = 1 read back
 * alone (hdrv_p1 never turns it off); otherwise 1 (the meter's own m3). */
double zw_ma_gas_factor(const zw_controller_t *ctrl, const zw_node_t *nd);

#endif
