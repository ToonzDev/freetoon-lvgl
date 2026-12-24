/*
 * zwave_proto.c: the Z-Wave protocol layer of freetoon_zwave (FreeToon's own
 * Serial API driver, the replacement for hdrv_zwave, #121; see README.md).
 * Controller start-up and setup as hdrv_zwave does it, SendData with the
 * transmit-status wait, include / exclude, heal, removing a failed node, the
 * meter adapter's setup, and the parsing of what nodes report (Meter, Meter
 * Table Monitor, CRC-16 and Multi Channel encapsulation).
 * Unsolicited frames arrive through zw_proto_on_req(), the serial layer's
 * callback, which runs from inside zw_serial_poll(): the waits below poll the
 * serial port themselves and watch the fields that callback sets.
 */
#include "zwave_proto.h"
#include "zwave_ma.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define SEND_DATA_TIMEOUT_MS 6000     /* transmit-status callback */
#define HEAL_NODE_TIMEOUT_MS 60000
#define MGMT_DEFAULT_S       60

/* heal callback statuses (ZW_REQUEST_NODE_NEIGHBOR_UPDATE) */
#define HEAL_STARTED 0x21
#define HEAL_DONE    0x22
#define HEAL_FAILED  0x23

static uint8_t next_cb_id(zw_controller_t *ctrl) {
    ctrl->tx_seq++;
    if (ctrl->tx_seq == 0) ctrl->tx_seq = 1;
    return ctrl->tx_seq;
}

static void ensure_node_defaults(zw_controller_t *ctrl, uint8_t nid) {
    zw_node_t *n = &ctrl->nodes[nid];
    n->node_id = nid;
    /* a report can come in while the driver starts, before the HomeID is
     * read (seen on .16): such a "zw-00000000-..." is made again once known */
    int have_home = ctrl->home_id[0] | ctrl->home_id[1] | ctrl->home_id[2] | ctrl->home_id[3];
    if (!n->uuid[0] || (have_home && !strncmp(n->uuid, "zw-00000000-", 12)))
        snprintf(n->uuid, sizeof(n->uuid), "zw-%02x%02x%02x%02x-%03u",
                 ctrl->home_id[0], ctrl->home_id[1], ctrl->home_id[2], ctrl->home_id[3], nid);
    if (!n->name[0]) snprintf(n->name, sizeof(n->name), "Z-Wave Node %u", nid);
}

static void node_reset(zw_node_t *n) {
    memset(n, 0, sizeof *n);
    n->state = -1;
    n->battery_pct = -1;
    n->power_w = -1;
    n->energy_kwh = -1;
    n->mfr_id = n->prod_type = n->prod_id = -1;
}

int zw_refresh_node_info(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id) {
    if (node_id < 1 || node_id > ZW_MAX_NODES) return -1;
    uint8_t req[1] = { node_id };
    uint8_t resp[16];
    int n = zw_serial_request(ser, FUNC_ID_ZW_GET_NODE_PROTOCOL_INFO, req, 1, resp, sizeof(resp), 1500);
    if (n < 6) return -1;
    zw_node_t *nd = &ctrl->nodes[node_id];
    nd->present       = 1;
    nd->listening     = (resp[0] & 0x80) ? 1 : 0;
    nd->basic_type    = resp[3];
    nd->generic_type  = resp[4];
    nd->specific_type = resp[5];
    ensure_node_defaults(ctrl, node_id);
    return 0;
}

int zw_init_controller(zw_serial_t *ser, zw_controller_t *ctrl) {
    if (!ser || !ctrl) return -1;
    zw_reading_cb_t cb = ctrl->on_reading;
    void *cb_user = ctrl->on_reading_user;
    int meter_auto = ctrl->meter_auto;
    memset(ctrl, 0, sizeof(*ctrl));
    ctrl->on_reading = cb;
    ctrl->on_reading_user = cb_user;
    ctrl->meter_auto = meter_auto;
    ctrl->caps = -1;
    for (int i = 1; i <= ZW_MAX_NODES; i++) node_reset(&ctrl->nodes[i]);

    /* Read-only calls only: version, home id, node list, node info. (The
     * stock driver also writes the controller's node information and SUC
     * settings at start; this does not.) */
    uint8_t resp[64];
    int n = zw_serial_request(ser, FUNC_ID_ZW_GET_VERSION, NULL, 0, resp, sizeof(resp), 2000);
    if (n >= 13) {
        size_t vlen = (size_t)(n - 1);
        if (vlen >= sizeof(ctrl->version)) vlen = sizeof(ctrl->version) - 1;
        memcpy(ctrl->version, resp, vlen);
        ctrl->version[vlen] = '\0';
        ctrl->lib_type = resp[n - 1];
    }
    n = zw_serial_request(ser, FUNC_ID_MEMORY_GET_ID, NULL, 0, resp, sizeof(resp), 2000);
    if (n < 5) return -1;
    memcpy(ctrl->home_id, resp, 4);
    ctrl->node_id = resp[4];
    /* what this controller is in its network (read-only): a secondary
     * controller must not make itself SUC (zw_controller_setup) */
    if (zw_serial_request(ser, FUNC_ID_ZW_GET_CONTROLLER_CAPS, NULL, 0, resp, sizeof(resp), 1500) >= 1)
        ctrl->caps = resp[0];

    return zw_sync_node_list(ser, ctrl) < 0 ? -1 : 0;
}

int zw_sync_node_list(zw_serial_t *ser, zw_controller_t *ctrl) {
    uint8_t resp[64];
    int n = zw_serial_request(ser, FUNC_ID_SERIAL_API_GET_INIT_DATA, NULL, 0, resp, sizeof(resp), 2000);
    if (n < 4) return -1;
    uint8_t mask_len = resp[2];
    if (3u + (size_t)mask_len > (size_t)n) return -1;
    int changed = 0;
    for (int nid = 1; nid <= ZW_MAX_NODES; nid++) {
        int byte_idx = (nid - 1) / 8, bit = (nid - 1) % 8;
        int in = byte_idx < mask_len && (resp[3 + byte_idx] & (1u << bit)) && nid != ctrl->node_id;
        zw_node_t *nd = &ctrl->nodes[nid];
        if (in && !nd->present) {
            /* new (or not read yet): its protocol info; the name and uuid
             * stay when the store gave them already */
            if (zw_refresh_node_info(ser, ctrl, (uint8_t)nid) == 0) changed++;
        } else if (!in && nd->present) {
            fprintf(stderr, "[zw] node %d is no longer in the chip's list\n", nid);
            node_reset(nd);
            if (ctrl->meter_node == nid) { ctrl->meter_node = 0; ctrl->ma_sensors[0] = 0; }
            changed++;
        }
    }
    return changed;
}

/* SendData and wait for the transmit-status callback. 0 = delivered. */
static int zw_send_data(zw_serial_t *ser, zw_controller_t *ctrl,
                        uint8_t node_id, const uint8_t *cmd, size_t cmd_len) {
    if (!ser || !ctrl || cmd_len == 0 || cmd_len > 64) return -1;
    uint8_t buf[72];
    uint8_t cb = next_cb_id(ctrl);
    buf[0] = node_id;
    buf[1] = (uint8_t)cmd_len;
    memcpy(&buf[2], cmd, cmd_len);
    buf[2 + cmd_len] = TRANSMIT_OPTION_ACK | TRANSMIT_OPTION_AUTO_ROUTE | TRANSMIT_OPTION_EXPLORE;
    buf[3 + cmd_len] = cb;

    ctrl->tx_wait_cb = cb;
    ctrl->tx_status  = -1;
    uint8_t resp[8];
    int r = zw_serial_request(ser, FUNC_ID_ZW_SEND_DATA, buf, 4 + cmd_len, resp, sizeof(resp), 2000);
    if (r < 1 || resp[0] == 0) {        /* not accepted: the chip is busy */
        ctrl->tx_wait_cb = 0;
        return -1;
    }
    long until = zw_now_ms() + SEND_DATA_TIMEOUT_MS;
    while (ctrl->tx_status < 0) {
        long left = until - zw_now_ms();
        if (left <= 0) break;
        if (zw_serial_poll(ser, left > 100 ? 100 : (int)left) < 0) break;
    }
    int st = ctrl->tx_status;
    ctrl->tx_wait_cb = 0;
    if (st < 0) {
        /* no callback: abort, so the chip takes the next request */
        zw_serial_send_frame(ser, ZW_REQ, FUNC_ID_ZW_SEND_DATA_ABORT, NULL, 0);
        return -1;
    }
    return st == 0 ? 0 : -1;
}

int zw_send_basic_set(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, int on) {
    if (node_id < 1 || node_id > ZW_MAX_NODES) return -1;
    uint8_t cmd[3] = { CC_BASIC, 0x01 /* SET */, (uint8_t)(on ? 0xFF : 0x00) };
    int rc = zw_send_data(ser, ctrl, node_id, cmd, sizeof(cmd));
    if (rc == 0) ctrl->nodes[node_id].state = on ? 1 : 0;   /* delivered */
    return rc;
}

int zw_send_basic_get(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id) {
    uint8_t cmd[2] = { CC_BASIC, 0x02 /* GET */ };
    return zw_send_data(ser, ctrl, node_id, cmd, sizeof(cmd));
}

/* ---- controller setup, as hdrv_zwave does it --------------------------- */

/* SetApplicationNodeInformation payloads from the captures (2026-12-07):
 * [device options] [generic: static controller] [specific] [CC count] [CCs] */
const uint8_t ZW_NIF_TOON1[] = { 0x03, 0x02, 0x01, 0x06, 0x56, 0x72, 0x98, 0x9F, 0xEF, 0x8B };
const size_t  ZW_NIF_TOON1_LEN = sizeof ZW_NIF_TOON1;
const uint8_t ZW_NIF_TOON2[] = { 0x03, 0x02, 0x01, 0x13, 0x5E, 0x86, 0x59, 0x85, 0x72, 0x98, 0x9F, 0x5A,
                                 0x22, 0x73, 0x56, 0xEF, 0x98, 0x9F, 0x85, 0x8E, 0x56, 0x84, 0x60 };
const size_t  ZW_NIF_TOON2_LEN = sizeof ZW_NIF_TOON2;

int zw_controller_setup(zw_serial_t *ser, zw_controller_t *ctrl, const uint8_t *nif, size_t nif_len) {
    if (!ser || !ctrl || !nif || !nif_len) return -1;
    int rc = 0;
    if (zw_serial_send_frame(ser, ZW_REQ, FUNC_ID_SERIAL_API_APPL_NODE_INFO, nif, nif_len) != 0) rc = -1;
    if (ctrl->caps >= 0 && (ctrl->caps & ZW_CAPS_SECONDARY)) {
        /* included in another controller's network (not the Toon's own, as
         * hdrv_zwave left it): a secondary must not claim the SUC role */
        fprintf(stderr, "[zw] controller setup: node information set; this chip is a secondary "
                        "controller (capabilities 0x%02x), SUC left alone\n", ctrl->caps);
        return rc;
    }
    uint8_t resp[8];
    const uint8_t en[2] = { 0x01, 0x01 };                        /* SUC on, ID server */
    if (zw_serial_request(ser, FUNC_ID_ZW_ENABLE_SUC, en, sizeof en, resp, sizeof resp, 2000) < 1) rc = -1;
    int suc = zw_serial_request(ser, FUNC_ID_ZW_GET_SUC_NODE_ID, NULL, 0, resp, sizeof resp, 2000) >= 1 ? resp[0] : -1;
    /* as captured: SetSUCNodeID(this node, on, tx option, capabilities, no callback),
     * also when it already is the SUC */
    const uint8_t set[5] = { ctrl->node_id, 0x01, 0x01, 0x00, 0x00 };
    if (zw_serial_request(ser, FUNC_ID_ZW_SET_SUC_NODE_ID, set, sizeof set, resp, sizeof resp, 2000) < 1) rc = -1;
    fprintf(stderr, "[zw] controller setup: node information set, SUC was node %d, now %u (%s)\n",
            suc, ctrl->node_id, rc ? "not all accepted" : "ok");
    return rc;
}

int zw_send_cmd(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, uint8_t ep, int crc,
                const uint8_t *cmd, size_t cmd_len) {
    uint8_t buf[64];
    size_t n = 0;
    if (cmd_len > 40) return -1;
    /* outermost CRC-16 Encap, then Multi Channel Cmd Encap (source ep 0, dest
     * ep); the CRC covers everything from the 0x56 on */
    if (crc) { buf[n++] = CC_CRC16_ENCAP; buf[n++] = 0x01; }
    if (ep) { buf[n++] = CC_MULTI_CHANNEL; buf[n++] = 0x0D; buf[n++] = 0x00; buf[n++] = ep; }
    memcpy(buf + n, cmd, cmd_len);
    n += cmd_len;
    if (crc) {
        uint16_t c = zw_crc16(buf, n);
        buf[n++] = (uint8_t)(c >> 8);
        buf[n++] = (uint8_t)c;
    }
    return zw_send_data(ser, ctrl, node_id, buf, n);
}

int zw_meter_adapter_setup(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id) {
    /* its model and settings first (Gets only) */
    int model = zw_ma_identify(ser, ctrl, node_id);
    zw_node_t *nd = &ctrl->nodes[node_id];
    int rc = 0;
    /* No parameter is written at start: the adapter keeps its settings. hdrv_zwave sets parameter 5 (the
     * digital port: 0 off, 1 P1, 2 laser) from its own configuration: 1 with a smart meter (.18), 0 with
     * only a pulse meter (a user's capture, 24 Dec: P3 = 1, P4 = 40000, P1 = 1, P2 = 400, P5 = 0). This
     * setup used to write 1 always, which on ReToon switched such a pulse meter's power off ("geen live
     * data", gas fine). Changing a setting is the Meters screen's job (zw_ma_set_sensors). */
    /* Current Data Get, dataset as hdrv_zwave asks it per endpoint: the smart meter's import endpoints
     * (v2: 3 / 5; v3, v4: 4 / 6), gas, and the analog input 1 (endpoint 2) when it is set to electricity
     * or solar (P2 on a v2, P3 on a v3 / v4 = 1 or 2; the capture asks endpoint 2 for counter + power) */
    const uint8_t e1 = model == ZW_MA_V2 ? 3 : 4, e2 = model == ZW_MA_V2 ? 5 : 6;
    const int in1 = model == ZW_MA_V2 ? 2 : 3;
    const int analog = model && nd->cfg[in1].valid && (nd->cfg[in1].value == 1 || nd->cfg[in1].value == 2);
    struct { uint8_t ep, ds; } GET[4] = { { e1, 0x11 }, { e2, 0x11 }, { 1, 0x03 }, { 2, 0x11 } };
    size_t ng = analog ? 4 : 3;
    for (size_t i = 0; i < ng; i++) {
        const uint8_t get[5] = { CC_METER_TBL_MONITOR, 0x0C, GET[i].ds, 0x00, 0x00 };
        if (zw_send_cmd(ser, ctrl, node_id, GET[i].ep, 1, get, sizeof get) != 0) rc = -1;
    }
    long port = model != ZW_MA_V2 && nd->cfg[5].valid ? (long)nd->cfg[5].value : -1;
    fprintf(stderr, "[zw] meter adapter node %u (%s, digital port %ld%s): settings kept, data asked (%s)\n", node_id,
            model ? zw_ma_model_name(model) : "model unknown", port, analog ? ", analog input 1 on" : "",
            rc ? "not all delivered" : "ok");
    return rc;
}

int zw_config_get(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, int param, int timeout_ms) {
    if (node_id < 1 || node_id > ZW_MAX_NODES || param < 0 || param >= ZW_NPARAM) return -1;
    zw_node_t *nd = &ctrl->nodes[node_id];
    zw_param_t keep = nd->cfg[param];
    nd->cfg[param].valid = 0;
    const uint8_t get[3] = { CC_CONFIGURATION, 0x05, (uint8_t)param };
    if (zw_send_cmd(ser, ctrl, node_id, 0, 1, get, sizeof get) == 0) {
        long until = zw_now_ms() + timeout_ms;
        while (!nd->cfg[param].valid && zw_now_ms() < until)
            if (zw_serial_poll(ser, 50) < 0) break;
    }
    if (nd->cfg[param].valid) return 0;
    nd->cfg[param] = keep;            /* no answer: what was known stays */
    return -1;
}

int zw_meter_adapter_config(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id,
                            int param, int size, long value) {
    if (node_id != ctrl->meter_node || !ctrl->nodes[node_id].present) return -1;
    int model = zw_ma_model(&ctrl->nodes[node_id]);
    int lo = (model == ZW_MA_V3 || model == ZW_MA_V4) ? 1 : 0, hi = model == ZW_MA_V2 ? 3 : 6;
    if (param < lo || param > hi || (size != 1 && size != 2 && size != 4)) return -1;
    if (value < 0 || value > (size == 1 ? 0xFFL : size == 2 ? 0xFFFFL : 0x7FFFFFFFL)) return -1;
    uint8_t cfg[8] = { 0x70, 0x04, (uint8_t)param, (uint8_t)size, 0, 0, 0, 0 };
    for (int i = 0; i < size; i++) cfg[4 + i] = (uint8_t)((unsigned long)value >> (8 * (size - 1 - i)));
    int rc = zw_send_cmd(ser, ctrl, node_id, 0, 1, cfg, (size_t)(4 + size));
    fprintf(stderr, "[zw] meter adapter node %u: parameter %d = %ld (%s)\n", node_id, param, value,
            rc ? "not delivered" : "ok");
    return rc;
}

/* ---- include / exclude ------------------------------------------------ */

static int mgmt_start(zw_serial_t *ser, zw_controller_t *ctrl, int mode, int timeout_s) {
    if (ctrl->mgmt_mode != ZW_MGMT_NONE) return -1;     /* one at a time */
    uint8_t func = mode == ZW_MGMT_ADD ? FUNC_ID_ZW_ADD_NODE_TO_NETWORK : FUNC_ID_ZW_REMOVE_NODE_FROM_NETWORK;
    uint8_t req[2] = { (uint8_t)((mode == ZW_MGMT_ADD ? ADD_NODE_ANY : REMOVE_NODE_ANY) | 0x80), next_cb_id(ctrl) };
    if (zw_serial_send_frame(ser, ZW_REQ, func, req, sizeof(req)) != 0) return -1;
    ctrl->mgmt_mode     = mode;
    ctrl->mgmt_until_ms = zw_now_ms() + 1000L * (timeout_s > 0 ? timeout_s : MGMT_DEFAULT_S);
    ctrl->mgmt_result   = ZW_RES_BUSY;
    ctrl->mgmt_node     = 0;
    ctrl->mgmt_stop     = 0;
    ctrl->include_active = mode == ZW_MGMT_ADD;
    ctrl->exclude_active = mode == ZW_MGMT_REMOVE;
    return 0;
}

/* STOP; cb_id 0 = the final one (no callback expected) */
static int mgmt_send_stop(zw_serial_t *ser, int mode, uint8_t cb_id) {
    uint8_t func = mode == ZW_MGMT_ADD ? FUNC_ID_ZW_ADD_NODE_TO_NETWORK : FUNC_ID_ZW_REMOVE_NODE_FROM_NETWORK;
    uint8_t req[2] = { mode == ZW_MGMT_ADD ? ADD_NODE_STOP : REMOVE_NODE_STOP, cb_id };
    return zw_serial_send_frame(ser, ZW_REQ, func, req, sizeof(req));
}

static void mgmt_end(zw_serial_t *ser, zw_controller_t *ctrl, int result) {
    if (ctrl->mgmt_mode != ZW_MGMT_NONE) mgmt_send_stop(ser, ctrl->mgmt_mode, 0);
    ctrl->mgmt_mode = ZW_MGMT_NONE;
    ctrl->mgmt_stop = 0;
    ctrl->include_active = ctrl->exclude_active = 0;
    if (result != ZW_RES_NONE) ctrl->mgmt_result = result;
}

int zw_start_include(zw_serial_t *ser, zw_controller_t *ctrl, int timeout_s) {
    return mgmt_start(ser, ctrl, ZW_MGMT_ADD, timeout_s);
}
int zw_start_exclude(zw_serial_t *ser, zw_controller_t *ctrl, int timeout_s) {
    return mgmt_start(ser, ctrl, ZW_MGMT_REMOVE, timeout_s);
}
int zw_stop_include(zw_serial_t *ser, zw_controller_t *ctrl) {
    if (ctrl->mgmt_mode == ZW_MGMT_ADD) mgmt_end(ser, ctrl, ZW_RES_FAILED);
    return 0;
}
int zw_stop_exclude(zw_serial_t *ser, zw_controller_t *ctrl) {
    if (ctrl->mgmt_mode == ZW_MGMT_REMOVE) mgmt_end(ser, ctrl, ZW_RES_FAILED);
    return 0;
}

/* ---- heal --------------------------------------------------------------- */

int zw_heal_network(zw_serial_t *ser, zw_controller_t *ctrl) {
    (void)ser;
    if (ctrl->heal_next) return -1;          /* already running */
    ctrl->heal_next = 1;
    ctrl->heal_cb = 0;
    return 0;
}

static void heal_step(zw_serial_t *ser, zw_controller_t *ctrl) {
    if (!ctrl->heal_next) return;
    if (ctrl->heal_cb) {                     /* waiting for that node */
        if (zw_now_ms() < ctrl->heal_until_ms) return;
        fprintf(stderr, "[zw] heal: no answer for node %d\n", ctrl->heal_next);
        ctrl->heal_cb = 0;
        ctrl->heal_next++;
    }
    while (ctrl->heal_next <= ZW_MAX_NODES &&
           (!ctrl->nodes[ctrl->heal_next].present || ctrl->heal_next == ctrl->node_id ||
            !ctrl->nodes[ctrl->heal_next].listening))   /* sleeping nodes cannot answer */
        ctrl->heal_next++;
    if (ctrl->heal_next > ZW_MAX_NODES) { ctrl->heal_next = 0; return; }
    uint8_t cb = next_cb_id(ctrl);
    uint8_t req[2] = { (uint8_t)ctrl->heal_next, cb };
    if (zw_serial_send_frame(ser, ZW_REQ, FUNC_ID_ZW_REQUEST_NODE_NEIGHBOR_UPDATE, req, sizeof(req)) == 0) {
        ctrl->heal_cb = cb;
        ctrl->heal_until_ms = zw_now_ms() + HEAL_NODE_TIMEOUT_MS;
    } else {
        ctrl->heal_next++;
    }
}

void zw_proto_tick(zw_serial_t *ser, zw_controller_t *ctrl) {
    if (!ser || !ctrl) return;
    if (ctrl->mgmt_mode != ZW_MGMT_NONE) {
        int ended = 0, was_add = ctrl->mgmt_mode == ZW_MGMT_ADD;
        if (ctrl->mgmt_stop == 1) {           /* ADD: PROTOCOL_DONE -> STOP, then DONE follows */
            ctrl->mgmt_stop = 0;
            mgmt_send_stop(ser, ctrl->mgmt_mode, next_cb_id(ctrl));
        } else if (ctrl->mgmt_stop == 2) {    /* DONE / FAILED: the final STOP */
            mgmt_end(ser, ctrl, ZW_RES_NONE);
            ended = 1;
        } else if (zw_now_ms() >= ctrl->mgmt_until_ms) {
            fprintf(stderr, "[zw] %s: time is up, stopped\n",
                    ctrl->mgmt_mode == ZW_MGMT_ADD ? "include" : "exclude");
            mgmt_end(ser, ctrl, ZW_RES_TIMEOUT);
            ended = 1;
        }
        /* the chip's list is the truth: a node excluded from another
         * network reports a node id that is not ours, and an add that ran
         * out of time can still have added one */
        if (ended && zw_sync_node_list(ser, ctrl) != 0) ctrl->store_dirty = 1;
        /* the added node's listening flag is not in the add callback */
        if (ended && was_add && ctrl->mgmt_result == ZW_RES_OK && ctrl->mgmt_node)
            zw_refresh_node_info(ser, ctrl, ctrl->mgmt_node);
    }
    heal_step(ser, ctrl);
}

/* ---- reports ------------------------------------------------------------- */

const char *zw_reading_unit(const zw_reading_t *rd) {
    static const char *const EL[] = { "kWh", "kVAh", "W", "pulses", "V", "A", "PF", "?" };
    static const char *const GW[] = { "m3", "ft3", "US gal", "pulses", "?", "?", "?", "?" };
    if (rd->scale == 8) return "m3/h";   /* gas / water flow (Meter Table Monitor) */
    /* heat: the adapter's heat input sends an energy counter + power (unit not
     * seen on a real heat meter yet) */
    if (rd->meter_type == METER_ELECTRIC || rd->meter_type == METER_HEAT) return EL[rd->scale & 7];
    if (rd->meter_type == METER_GAS || rd->meter_type == METER_WATER) return GW[rd->scale & 7];
    return "?";
}

/* Meter Report: [scale2|rate|type] [precision|scale|size] value[size] ... */
int zw_parse_meter_report(const uint8_t *p, size_t len, zw_reading_t *rd) {
    if (len < 3) return -1;
    uint8_t size = p[1] & 0x07;
    if (size != 1 && size != 2 && size != 4) return -1;
    if ((size_t)(2 + size) > len) return -1;
    uint8_t prec = (uint8_t)((p[1] >> 5) & 0x07);
    uint32_t u = 0;
    for (uint8_t i = 0; i < size; i++) u = (u << 8) | p[2 + i];
    int32_t raw;
    if (size == 1)      raw = (int8_t)u;
    else if (size == 2) raw = (int16_t)u;
    else                raw = (int32_t)u;
    double v = raw;
    for (uint8_t i = 0; i < prec; i++) v /= 10.0;
    memset(rd, 0, sizeof *rd);
    rd->meter_type = p[0] & 0x1F;
    rd->rate       = (uint8_t)((p[0] >> 5) & 0x03);   /* 0 in Meter v1/v2: import */
    rd->scale      = (uint8_t)(((p[0] >> 7) & 1) << 2 | ((p[1] >> 3) & 0x03));
    rd->value      = v;
    rd->at         = (long)time(NULL);
    return 0;
}

/* Meter Table Monitor Current Data Report (after cc + op): [reports to follow]
 * [rate type] [dataset, 3 bytes, lowest byte first as the meter adapter
 * sends and zw_meter_adapter_setup asks it] [year 2] [month] [day]
 * [hour] [minute] [second], then 5 bytes (precision|scale, 4-byte value) per
 * dataset bit set, lowest bit first. */
int zw_parse_mtm_current(const uint8_t *p, size_t len, uint8_t ep, zw_reading_t *out, int max) {
    if (len < 12 || max <= 0) return 0;
    uint8_t rate = p[1] & 0x03;
    uint32_t ds = (uint32_t)p[2] | (uint32_t)p[3] << 8 | (uint32_t)p[4] << 16;
    int gas = (ds & 0x02) != 0;
    size_t off = 12;                      /* after the time stamp */
    int n = 0;
    for (int bit = 0; bit < 24 && n < max; bit++) {
        if (!(ds & (1u << bit))) continue;
        if (off + 5 > len) break;
        uint8_t prec = (uint8_t)(p[off] >> 5);
        uint32_t u = (uint32_t)p[off + 1] << 24 | (uint32_t)p[off + 2] << 16 |
                     (uint32_t)p[off + 3] << 8 | p[off + 4];
        off += 5;
        double v = (double)(int32_t)u;
        for (uint8_t i = 0; i < prec; i++) v /= 10.0;
        zw_reading_t *rd = &out[n];
        memset(rd, 0, sizeof *rd);
        rd->ep = ep;
        rd->rate = rate;
        rd->at = (long)time(NULL);
        rd->meter_type = gas ? METER_GAS : METER_ELECTRIC;
        if (bit == 0)                 { rd->scale = 0; rd->value = v; }          /* kWh / m3 */
        else if (bit == 4 && !gas)    { rd->scale = 2; rd->value = v * 1000.0; } /* kW -> W */
        else if (bit == 1 && gas)     { rd->scale = 8; rd->value = v; }          /* m3/h */
        else continue;                /* a dataset we do not know yet */
        n++;
    }
    return n;
}

static void store_reading(zw_controller_t *ctrl, zw_node_t *nd, const zw_reading_t *rd) {
    int slot = -1, oldest = 0;
    for (int i = 0; i < nd->nrd; i++) {
        const zw_reading_t *o = &nd->rd[i];
        if (o->ep == rd->ep && o->meter_type == rd->meter_type && o->rate == rd->rate && o->scale == rd->scale) { slot = i; break; }
        if (o->at < nd->rd[oldest].at) oldest = i;
    }
    if (slot < 0) slot = nd->nrd < ZW_MAX_READINGS ? nd->nrd++ : oldest;
    nd->rd[slot] = *rd;
    /* rate 2 = export: only import readings set the node's own kWh / W */
    if (rd->meter_type == METER_ELECTRIC && rd->rate != 2 && rd->role != ZW_ROLE_SOLAR) {   /* import */
        if (rd->scale == 0) nd->energy_kwh = rd->value;
        else if (rd->scale == 2) nd->power_w = rd->value;
    }
    if (ctrl->on_reading) ctrl->on_reading(nd, &nd->rd[slot], ctrl->on_reading_user);
}

/* CRC-16 Encap's checksum: CRC-CCITT, polynomial 0x1021, start value 0x1D0F. */
uint16_t zw_crc16(const uint8_t *p, size_t len) {
    uint16_t c = 0x1D0F;
    for (size_t i = 0; i < len; i++) {
        c ^= (uint16_t)(p[i] << 8);
        for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

static void handle_command(zw_controller_t *ctrl, zw_node_t *nd, uint8_t ep,
                           const uint8_t *cmd, size_t cmd_len, int depth) {
    if (cmd_len < 2 || depth > 3) return;
    uint8_t cc = cmd[0], op = cmd[1];
    if (cc == CC_CRC16_ENCAP && op == 0x01 && cmd_len >= 6) {
        /* the meter adapter wraps everything in this (seen on .24):
         * [0x56 0x01] command [CRC hi][CRC lo] */
        uint16_t want = (uint16_t)(cmd[cmd_len - 2] << 8 | cmd[cmd_len - 1]);
        if (zw_crc16(cmd, cmd_len - 2) != want) {
            fprintf(stderr, "[zw] node %u: CRC-16 mismatch, dropped\n", nd->node_id);
            return;
        }
        handle_command(ctrl, nd, ep, cmd + 2, cmd_len - 4, depth + 1);
    } else if (cc == CC_MULTI_CHANNEL && op == 0x0D && cmd_len >= 6) {
        /* encapsulation: [src ep] [dst ep] then the command of that endpoint */
        handle_command(ctrl, nd, cmd[2] & 0x7F, cmd + 4, cmd_len - 4, depth + 1);
    } else if ((cc == CC_BASIC || cc == CC_SWITCH_BINARY) && op == 0x03 && cmd_len >= 3) {
        if (ep == 0 || nd->state < 0) nd->state = cmd[2] ? 1 : 0;
    } else if (cc == CC_SWITCH_MULTILEVEL && op == 0x03 && cmd_len >= 3) {
        if (ep == 0 || nd->state < 0) nd->state = cmd[2];
    } else if (cc == CC_BATTERY && op == 0x03 && cmd_len >= 3) {
        nd->battery_pct = (cmd[2] == 0xFF) ? 0 : cmd[2];
    } else if (cc == CC_METER_TBL_MONITOR && op == 0x0D) {
        /* only the Eneco meter adapter sends these (captures of .18) */
        nd->mtm = 1;
        if (ctrl->meter_auto && (!ctrl->meter_node || !ctrl->nodes[ctrl->meter_node].present) &&
            ctrl->meter_node != nd->node_id) {
            fprintf(stderr, "[zw] node %u sends meter-adapter readings: taken as the meter adapter\n", nd->node_id);
            ctrl->meter_node = nd->node_id;
            ctrl->meter_setup_pending = 1;
            ctrl->store_dirty = 1;
        }
        zw_reading_t rds[8];
        int n = zw_parse_mtm_current(cmd + 2, cmd_len - 2, ep, rds, 8);
        for (int i = 0; i < n; i++) {
            zw_ma_classify(ctrl, nd, &rds[i]);     /* by the model's layout, when known */
            store_reading(ctrl, nd, &rds[i]);
        }
    } else if (cc == CC_CONFIGURATION && op == 0x06 && cmd_len >= 5) {
        /* Configuration Report: [param] [size] [value, big-endian] */
        uint8_t param = cmd[2], size = cmd[3] & 0x07;
        if (param < ZW_NPARAM && (size == 1 || size == 2 || size == 4) && cmd_len >= (size_t)(4 + size)) {
            uint32_t v = 0;
            for (uint8_t i = 0; i < size; i++) v = v << 8 | cmd[4 + i];
            nd->cfg[param].value = v;
            nd->cfg[param].size = size;
            nd->cfg[param].valid = 1;
        }
    } else if (cc == CC_MANUFACTURER_SPEC && op == 0x05 && cmd_len >= 8) {
        nd->mfr_id    = cmd[2] << 8 | cmd[3];
        nd->prod_type = cmd[4] << 8 | cmd[5];
        nd->prod_id   = cmd[6] << 8 | cmd[7];
    } else if (cc == CC_METER && op == 0x02) {
        zw_reading_t rd;
        if (zw_parse_meter_report(cmd + 2, cmd_len - 2, &rd) == 0) {
            rd.ep = ep;
            store_reading(ctrl, nd, &rd);
        }
    }
}

static void handle_app_cmd(zw_controller_t *ctrl, const uint8_t *p, size_t len) {
    /* [rxStatus, srcNode, cmdLen, cc, cmd, ...] */
    if (len < 5) return;
    uint8_t nid = p[1], cmd_len = p[2];
    if (nid < 1 || nid > ZW_MAX_NODES || cmd_len < 2 || (size_t)(3 + cmd_len) > len) return;
    zw_node_t *nd = &ctrl->nodes[nid];
    nd->present = 1;
    ensure_node_defaults(ctrl, nid);
    handle_command(ctrl, nd, 0, &p[3], cmd_len, 0);
}

void zw_proto_on_req(uint8_t func_id, const uint8_t *payload, size_t len, void *user_data) {
    zw_controller_t *ctrl = (zw_controller_t *)user_data;
    if (!ctrl) return;

    if (func_id == FUNC_ID_APPLICATION_COMMAND_HANDLER) {
        handle_app_cmd(ctrl, payload, len);
    } else if (func_id == FUNC_ID_ZW_SEND_DATA && len >= 2) {
        /* transmit-status callback: [cb, txStatus, ...] */
        if (ctrl->tx_wait_cb && payload[0] == ctrl->tx_wait_cb) ctrl->tx_status = payload[1];
    } else if (func_id == FUNC_ID_ZW_REQUEST_NODE_NEIGHBOR_UPDATE && len >= 2) {
        if (ctrl->heal_cb && payload[0] == ctrl->heal_cb &&
            (payload[1] == HEAL_DONE || payload[1] == HEAL_FAILED)) {
            if (payload[1] == HEAL_FAILED)
                fprintf(stderr, "[zw] heal: node %d failed\n", ctrl->heal_next);
            ctrl->heal_cb = 0;
            ctrl->heal_next++;
        }
    } else if (func_id == FUNC_ID_ZW_ADD_NODE_TO_NETWORK && len >= 2 && ctrl->mgmt_mode == ZW_MGMT_ADD) {
        uint8_t status = payload[1];
        uint8_t nid    = len >= 3 ? payload[2] : 0;
        if ((status == ADD_NODE_STATUS_ADDING_SLAVE || status == ADD_NODE_STATUS_ADDING_CONTROLLER) &&
            nid >= 1 && nid <= ZW_MAX_NODES) {
            zw_node_t *nd = &ctrl->nodes[nid];
            node_reset(nd);
            nd->present = 1;
            ensure_node_defaults(ctrl, nid);
            /* [cb] [status] [node] [len] [basic] [generic] [specific] [CCs ...] */
            int has_mtm = 0;
            if (len >= 7) {
                nd->basic_type    = payload[4];
                nd->generic_type  = payload[5];
                nd->specific_type = payload[6];
                size_t ncc = payload[3] > 3 ? (size_t)payload[3] - 3 : 0;
                if (7 + ncc > len) ncc = len - 7;
                if (ncc > ZW_MAX_CCS) ncc = ZW_MAX_CCS;
                memcpy(nd->cc_list, payload + 7, ncc);
                nd->cc_count = ncc;
                for (size_t i = 0; i < ncc; i++) if (payload[7 + i] == CC_METER_TBL_MONITOR) has_mtm = 1;
            }
            nd->mtm = has_mtm;
            /* a meter adapter added while none is known: it becomes the one
             * (Meter Table Monitor in its node information, or the meter class) */
            if (ctrl->meter_auto && (has_mtm || nd->generic_type == 0x31) &&
                (!ctrl->meter_node || !ctrl->nodes[ctrl->meter_node].present || ctrl->meter_node == nid)) {
                fprintf(stderr, "[zw] include: node %u is a meter adapter\n", nid);
                ctrl->meter_node = nid;
                ctrl->meter_setup_pending = 1;
            }
            ctrl->mgmt_node = nid;
        } else if (status == ADD_NODE_STATUS_PROTOCOL_DONE) {
            ctrl->mgmt_stop = 1;
        } else if (status == ADD_NODE_STATUS_DONE) {
            ctrl->mgmt_result = ZW_RES_OK;
            ctrl->mgmt_stop = 2;
            ctrl->store_dirty = 1;
        } else if (status == ADD_NODE_STATUS_FAILED) {
            ctrl->mgmt_result = ZW_RES_FAILED;
            ctrl->mgmt_stop = 2;
        }
    } else if (func_id == FUNC_ID_ZW_REMOVE_NODE_FROM_NETWORK && len >= 2 && ctrl->mgmt_mode == ZW_MGMT_REMOVE) {
        uint8_t status = payload[1];
        uint8_t nid    = len >= 3 ? payload[2] : 0;
        if ((status == REMOVE_NODE_STATUS_REMOVING_SLAVE || status == 0x04 /* removing controller */) &&
            nid >= 1 && nid <= ZW_MAX_NODES) {
            /* not reset here: a device excluded from another network (a
             * meter adapter reset from an old Toon) reports its node id
             * there; zw_sync_node_list drops the node once the chip no
             * longer lists it */
            ctrl->mgmt_node = nid;
        } else if (status == REMOVE_NODE_STATUS_DONE) {
            ctrl->mgmt_result = ZW_RES_OK;
            ctrl->mgmt_stop = 2;
        } else if (status == REMOVE_NODE_STATUS_FAILED) {
            ctrl->mgmt_result = ZW_RES_FAILED;
            ctrl->mgmt_stop = 2;
        }
    } else if (func_id == FUNC_ID_ZW_REMOVE_FAILED_NODE_ID && len >= 2) {
        /* [cb] [status]: 0 node answers (kept), 1 removed, 2 not removed */
        if (ctrl->rf_cb && payload[0] == ctrl->rf_cb) ctrl->rf_status = payload[1];
    }
}

/* ---- start-up and repair ------------------------------------------------ */

void zw_mgmt_reset(zw_serial_t *ser) {
    mgmt_send_stop(ser, ZW_MGMT_ADD, 0);
    mgmt_send_stop(ser, ZW_MGMT_REMOVE, 0);
}

uint8_t zw_pick_meter_adapter(const zw_controller_t *ctrl) {
    if (ctrl->meter_node && ctrl->nodes[ctrl->meter_node].present) return ctrl->meter_node;
    int found = 0, count = 0;
    for (int i = 1; i <= ZW_MAX_NODES; i++) {
        const zw_node_t *nd = &ctrl->nodes[i];
        if (!nd->present || i == ctrl->node_id) continue;
        if (nd->mtm) return (uint8_t)i;                    /* it already sent its readings */
        if (nd->generic_type == 0x31) { found = i; count++; }   /* generic class: meter */
    }
    return count == 1 ? (uint8_t)found : 0;               /* two meters: wait for the readings */
}

static int is_failed(zw_serial_t *ser, uint8_t node_id) {
    uint8_t req[1] = { node_id }, resp[4];
    int n = zw_serial_request(ser, FUNC_ID_ZW_IS_FAILED_NODE_ID, req, 1, resp, sizeof resp, 2000);
    return n >= 1 ? resp[0] != 0 : -1;
}

int zw_remove_failed(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id) {
    if (node_id < 1 || node_id > ZW_MAX_NODES || node_id == ctrl->node_id) return -1;
    if (ctrl->mgmt_mode != ZW_MGMT_NONE || ctrl->heal_next) return -1;   /* one thing at a time */
    int f = is_failed(ser, node_id);
    if (f < 0) return -1;
    if (!f) {
        /* the chip marks a node failed only after a send to it failed: try
         * once. A sleeping node cannot answer at all, so it is only removed
         * when the chip already marked it. */
        if (!ctrl->nodes[node_id].listening) return -2;
        const uint8_t nop[1] = { 0x00 };
        if (zw_send_data(ser, ctrl, node_id, nop, sizeof nop) == 0) return -2;   /* it answers */
        f = is_failed(ser, node_id);
        if (f <= 0) return f < 0 ? -1 : -2;
    }
    uint8_t cb = next_cb_id(ctrl);
    uint8_t req[2] = { node_id, cb }, resp[4];
    ctrl->rf_cb = cb;
    ctrl->rf_status = -1;
    int n = zw_serial_request(ser, FUNC_ID_ZW_REMOVE_FAILED_NODE_ID, req, sizeof req, resp, sizeof resp, 2000);
    if (n < 1 || resp[0] != 0) {             /* not started (return code bits) */
        ctrl->rf_cb = 0;
        fprintf(stderr, "[zw] remove failed node %u: not started (0x%02x)\n", node_id, n >= 1 ? resp[0] : 0xFF);
        return -1;
    }
    long until = zw_now_ms() + 30000;
    while (ctrl->rf_status < 0 && zw_now_ms() < until)
        if (zw_serial_poll(ser, 100) < 0) break;
    int st = ctrl->rf_status;
    ctrl->rf_cb = 0;
    fprintf(stderr, "[zw] remove failed node %u: %s\n", node_id,
            st == 1 ? "removed" : st == 0 ? "it answers, kept" : st == 2 ? "not removed" : "no answer");
    if (zw_sync_node_list(ser, ctrl) != 0) ctrl->store_dirty = 1;
    return st == 1 ? 0 : st == 0 ? -2 : -1;
}

int zw_node_health(zw_serial_t *ser, zw_controller_t *ctrl, uint8_t node_id, int *sent_out, long *avg_ms_out) {
    if (sent_out) *sent_out = 0;
    if (avg_ms_out) *avg_ms_out = -1;
    if (node_id < 1 || node_id > ZW_MAX_NODES || node_id == ctrl->node_id || !ctrl->nodes[node_id].present) return -1;
    if (!ctrl->nodes[node_id].listening) return -1;                    /* a sleeping node cannot answer */
    if (ctrl->mgmt_mode != ZW_MGMT_NONE || ctrl->heal_next) return -1;   /* one thing at a time */
    const uint8_t nop[1] = { 0x00 };
    int ok = 0, sent = 0, miss_run = 0;
    long total_ms = 0;
    for (int i = 0; i < ZW_HEALTH_TRIES; i++) {
        long t0 = zw_now_ms();
        int r = zw_send_data(ser, ctrl, node_id, nop, sizeof nop);
        long dt = zw_now_ms() - t0;
        sent++;
        if (r == 0) { ok++; total_ms += dt; miss_run = 0; }
        else if (++miss_run >= 3) break;                                 /* gone: not a minute of 6 s timeouts */
        long until = zw_now_ms() + 150;                                  /* a short pause, and let reports in */
        while (zw_now_ms() < until)
            if (zw_serial_poll(ser, 50) < 0) break;
    }
    /* every try that was not made after an early stop counts as missed */
    int health = ok * 10 / ZW_HEALTH_TRIES;
    if (sent_out) *sent_out = sent;
    if (avg_ms_out) *avg_ms_out = ok ? total_ms / ok : -1;
    fprintf(stderr, "[zw] health of node %u: %d/10 (%d of %d NOPs delivered, %ld ms on average)\n",
            node_id, health, ok, sent, ok ? total_ms / ok : -1L);
    return health;
}
