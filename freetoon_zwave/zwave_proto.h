#ifndef ZWAVE_PROTO_H
#define ZWAVE_PROTO_H

#include "zwave_serial.h"

#include <stdint.h>
#include <stddef.h>

#define ZW_MAX_NODES    232
#define ZW_MAX_CCS      32
#define ZW_MAX_READINGS 12

/* Command Classes */
#define CC_BASIC             0x20
#define CC_SWITCH_BINARY     0x25
#define CC_SWITCH_MULTILEVEL 0x26
#define CC_SENSOR_MULTILEVEL 0x31
#define CC_METER             0x32
#define CC_CRC16_ENCAP       0x56
#define CC_MULTI_CHANNEL     0x60
#define CC_METER_TBL_MONITOR 0x3D
#define CC_CONFIGURATION     0x70
#define CC_MANUFACTURER_SPEC 0x72
#define CC_BATTERY           0x80
#define CC_WAKE_UP           0x84
#define CC_VERSION           0x86

/* Meter types (Meter CC) */
#define METER_ELECTRIC 1
#define METER_GAS      2
#define METER_WATER    3
#define METER_HEAT     4   /* Meter CC "heating"; the meter adapter's heat input (zwave_ma.c) */

/* configuration parameters kept per node (the meter adapter's 0..6) */
#define ZW_NPARAM      8
typedef struct {
    uint8_t  valid;      /* a Configuration Report came in */
    uint8_t  size;       /* 1, 2 or 4 bytes, as the device reported it */
    uint32_t value;
} zw_param_t;

/* One meter value as reported: per endpoint (0 = the node itself), meter
 * type, rate type (1 = import / consumed, 2 = export / produced) and scale
 * (electric: 0 kWh, 1 kVAh, 2 W, 3 pulses, 4 V, 5 A, 6 power factor;
 *  gas / water: 0 m3, 1 ft3, 2 US gallons (water), 3 pulses). */
typedef struct {
    uint8_t ep, meter_type, rate, scale;
    /* the meter adapter only (zw_ma_classify): what the value is, from the
     * model's endpoint layout, the inputs' modes and the report's rate
     * (ZW_ROLE_*, 0 = not known), and the smart-meter tariff (1 normal =
     * OBIS x.8.2, 2 low = x.8.1, 0 none) */
    uint8_t role, tariff;
    double  value;
    long    at;          /* time() of the report */
} zw_reading_t;

typedef struct {
    uint8_t  node_id;
    int      present;
    int      listening;
    uint8_t  basic_type;
    uint8_t  generic_type;
    uint8_t  specific_type;
    uint8_t  cc_list[ZW_MAX_CCS];
    size_t   cc_count;

    char     uuid[40];
    char     name[64];
    int      state;        /* -1 unknown, 0 off, 1..99 / 255 on (as last reported) */
    double   power_w;      /* electric W, import, any endpoint (-1 unknown) */
    double   energy_kwh;   /* electric kWh, import, any endpoint (-1 unknown) */
    int      battery_pct;  /* -1 unknown */
    int      mtm;          /* sent Meter Table Monitor reports: an Eneco meter adapter */
    /* Manufacturer Specific Report (-1 = not known): the meter adapter's
     * model (v2 / v3 / v4) follows from these (zwave_ma.h) */
    int      mfr_id, prod_type, prod_id;
    zw_param_t cfg[ZW_NPARAM]; /* Configuration Reports, parameters 0..7 */
    zw_reading_t rd[ZW_MAX_READINGS];
    int      nrd;
} zw_node_t;

/* network management (include / exclude) */
enum { ZW_MGMT_NONE = 0, ZW_MGMT_ADD, ZW_MGMT_REMOVE };
enum { ZW_RES_NONE = 0, ZW_RES_BUSY, ZW_RES_OK, ZW_RES_FAILED, ZW_RES_TIMEOUT };

/* called for every decoded meter value (logging, a front end) */
typedef void (*zw_reading_cb_t)(const zw_node_t *node, const zw_reading_t *rd, void *user);

typedef struct {
    uint8_t   home_id[4];
    uint8_t   node_id;
    char      version[32];
    uint8_t   lib_type;
    zw_node_t nodes[ZW_MAX_NODES + 1]; /* indexed 1..232 */
    uint8_t   tx_seq;

    /* SendData: the transmit-status callback being waited for */
    uint8_t   tx_wait_cb;
    int       tx_status;               /* -1 pending, else the chip's txStatus (0 = delivered) */

    /* include / exclude: always ended (STOP) on done, failure or timeout */
    int       mgmt_mode;               /* ZW_MGMT_* */
    long      mgmt_until_ms;
    int       mgmt_result;             /* ZW_RES_* of the last one */
    int       mgmt_stop;               /* STOP to send from tick: 1 with a callback id (after
                                          ADD PROTOCOL_DONE), 2 with callback 0 (the end) */
    uint8_t   mgmt_node;               /* node added / removed by it */
    int       include_active;          /* kept for the BoxTalk front */
    int       exclude_active;

    /* heal: one node at a time, waiting for each callback */
    int       heal_next;               /* next node to start, 0 = idle */
    uint8_t   heal_cb;
    long      heal_until_ms;

    /* controller capabilities (GetControllerCapabilities; -1 = not read):
     * 0x01 secondary, 0x02 on another network, 0x04 SIS present,
     * 0x08 real primary, 0x10 SUC */
    int       caps;

    /* the Eneco meter adapter: its node (0 = none known). meter_auto: the
     * driver may pick it itself (the node that sends Meter Table Monitor
     * reports, or a meter added through include); meter_setup_pending: its
     * setup is still to be sent (from the main loop, driver mode only). */
    uint8_t   meter_node;
    int       meter_auto;
    int       meter_setup_pending;
    /* the store must be written (a node added / removed, meter adapter
     * found); the main loop saves it */
    int       store_dirty;
    /* the one-time import of hdrv_zwave's / happ_smartplug's names is done
     * (kept in the store) */
    int       imported;

    /* the meter adapter's settings that live on the Toon (zwave_ma.c):
     * the gas divider hdrv_p1 applies itself (pulses per m3, 0 = not set;
     * its unit id as in config_hdrv_p1.xml) and the sensors last chosen
     * ("p1Elec,analogGas"; "" = never set here). Kept in the store. */
    double    gas_divider;
    int       gas_divider_type;
    char      ma_sensors[128];

    /* remove a failed node: the callback being waited for */
    uint8_t   rf_cb;
    int       rf_status;               /* -1 pending, else the callback status */

    zw_reading_cb_t on_reading;
    void     *on_reading_user;
} zw_controller_t;

#define ZW_CAPS_SECONDARY     0x01
#define ZW_CAPS_OTHER_NETWORK 0x02
#define ZW_CAPS_REAL_PRIMARY  0x08
#define ZW_CAPS_SUC           0x10

/* Read controller metadata and the node list (read-only Serial API calls). */
int zw_init_controller(zw_serial_t *ser, zw_controller_t *ctrl);
int zw_refresh_node_info(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id);
/* Bring the node list in line with the chip's (GetInitData): read nodes
 * that are new, drop nodes that are gone (after an add / remove). Returns
 * how many changed, -1 when the chip does not answer. Read-only. */
int zw_sync_node_list(zw_serial_t *ser, zw_controller_t *ctrl);

/* Switch a node (Basic Set 0x00 / 0xFF). Waits for the transmit-status
 * callback; the state is only updated when the chip reports delivery. */
int zw_send_basic_set(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, int on);
int zw_send_basic_get(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id);

/* Include / exclude for at most timeout_s seconds (0 = 60). */
int zw_start_include(zw_serial_t *ser, zw_controller_t *ctrl, int timeout_s);
int zw_stop_include(zw_serial_t *ser, zw_controller_t *ctrl);
int zw_start_exclude(zw_serial_t *ser, zw_controller_t *ctrl, int timeout_s);
int zw_stop_exclude(zw_serial_t *ser, zw_controller_t *ctrl);
/* Heal: start; the nodes are done one by one from zw_proto_tick(). */
int zw_heal_network(zw_serial_t *ser, zw_controller_t *ctrl);

/* What hdrv_zwave does at start (captured on .24 and .18), for when this
 * driver replaces it: the controller's node information (nif: the bytes of
 * SetApplicationNodeInformation as hdrv_zwave sends them on that Toon type),
 * EnableSUC, GetSUCNodeID, SetSUCNodeID (this controller as SUC). WRITES TO
 * THE CHIP: driver mode only. 0 = all accepted. */
int zw_controller_setup(zw_serial_t *ser, zw_controller_t *ctrl, const uint8_t *nif, size_t nif_len);
/* The node information hdrv_zwave sets on a Toon 1 (Z-Wave 3.67) and on a
 * Toon 2 (SDK 6.1), from the captures. */
extern const uint8_t ZW_NIF_TOON1[];
extern const size_t  ZW_NIF_TOON1_LEN;
extern const uint8_t ZW_NIF_TOON2[];
extern const size_t  ZW_NIF_TOON2_LEN;

/* Send a command to node (endpoint ep, 0 = the node itself), Multi
 * Channel encapsulated for ep > 0 and CRC-16 encapsulated when crc is set
 * (the meter adapter takes everything that way). 0 = delivered. */
int zw_send_cmd(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, uint8_t ep, int crc,
                const uint8_t *cmd, size_t cmd_len);
/* The meter adapter as hdrv_zwave sets it up, after reading its model and
 * configuration (zw_ma_identify): on a v3 / v4 (or an unknown model)
 * configuration parameter 5 = 1 (the digital port reads P1; 2 = laser is
 * kept), none on a v2 (hdrv_zwave sends none there, capture .24); then a
 * Current Data Get on its smart-meter and gas endpoints so values arrive
 * at once. WRITES (a configuration parameter): driver mode only. */
int zw_meter_adapter_setup(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id);
/* One configuration parameter of the meter adapter (CRC-16 encapsulated
 * Configuration Set, as hdrv_p1 sends them, capture .24 2026-12-09):
 * parameters 0..3 on a v2, 1..6 on a v3 / v4 (0..6 while the model is not
 * known), sizes 1 / 2 / 4, only to the meter adapter. The meanings are in
 * zwave_ma.h. WRITES. 0 = delivered. For device tests; FreeToon's screens
 * use zw_ma_set_sensors / zw_ma_set_divider. */
int zw_meter_adapter_config(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id,
                            int param, int size, long value);
/* Configuration Get of one parameter; waits up to timeout_ms for the
 * report (stored in node->cfg[param]). 0 = report in. */
int zw_config_get(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, int param, int timeout_ms);

/* End an include / exclude a previous run may have left on the chip (a
 * driver killed with SIGKILL, or Z-Wave JS through toon-zwaved): the final
 * STOP of both, which the chip ignores when idle. Driver mode, at start. */
void zw_mgmt_reset(zw_serial_t *ser);

/* The meter adapter to set up at start: ctrl->meter_node when that node is
 * present, else the only present node of the meter class (generic 0x31),
 * else 0 (then it is found later from its first Meter Table Monitor report
 * when ctrl->meter_auto is set). */
uint8_t zw_pick_meter_adapter(const zw_controller_t *ctrl);

/* Remove a node that no longer answers (a broken or lost plug / adapter)
 * from the chip's list without the device itself: only when the chip
 * reports it as failed; a node that is not marked yet gets one NOP first.
 * 0 = removed, -2 = the node answers (use exclude), -1 = error. WRITES. */
int zw_remove_failed(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id);

/* Network health of a node on Eneco's testNodeHealth scale, 0..10: ZW_HEALTH_TRIES NOPs with
 * ACK, auto route and explore, health = how many arrived (x 10 / tries). Three misses in a row
 * end it early (a dead node costs ~18 s, not a minute). Blocks while it runs (up to ~10 x 6 s).
 * sent_out: NOPs sent; avg_ms_out: mean time of the delivered ones (-1 = none). -1 = not
 * possible (unknown, sleeping or own node, or an include / exclude / heal is running). WRITES
 * (sends frames; changes nothing on the node). */
#define ZW_HEALTH_TRIES 10
int zw_node_health(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, int *sent_out, long *avg_ms_out);

/* Timeouts and the next heal step; call from the main loop (~every 50 ms). */
void zw_proto_tick(zw_serial_t *ser, zw_controller_t *ctrl);

/* Unsolicited Serial API REQ dispatcher (pass as zw_serial_set_callback). */
void zw_proto_on_req(uint8_t func_id, const uint8_t *payload, size_t len, void *user_data);

/* Decode a Meter Report (the command after CC and command byte) into rd;
 * 0 on success. Exposed for the self-test. */
int zw_parse_meter_report(const uint8_t *p, size_t len, zw_reading_t *rd);
/* CRC-16 of the CRC-16 Encapsulation CC (CCITT, start 0x1D0F, over the
 * command from the 0x56 byte up to the CRC). */
uint16_t zw_crc16(const uint8_t *p, size_t len);
/* Decode a Meter Table Monitor Current Data Report (CC 0x3D, command 0x0D;
 * p = after those two bytes), as the Eneco meter adapter sends it, into at
 * most max readings; returns how many. Captured on .18 (2026-12-07):
 *   [reports to follow] [rate: bits 1-0, 1 import / 2 export]
 *   [dataset: 3-byte bitmask, LSB first] [year 2] [mon] [day] [h] [min] [s]
 *   per dataset bit: [precision bits 7-5 | scale bits 4-0] [value, 4 bytes]
 * Dataset bit 0 is the counter (kWh, or m3 for gas); bit 4 the electric
 * power (kW, stored as W, scale 2); bit 1 the gas flow (m3/h, scale 8). A
 * dataset with bit 1 is gas, otherwise electricity. (The meter's own time
 * stamp is not used: on .18 it is off by a year and runs fast.) */
int zw_parse_mtm_current(const uint8_t *p, size_t len, uint8_t ep, zw_reading_t *out, int max);

/* Human-readable unit of a reading ("kWh", "W", "m3", ...). */
const char *zw_reading_unit(const zw_reading_t *rd);

#endif /* ZWAVE_PROTO_H */
