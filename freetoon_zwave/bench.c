/*
 * bench.c: self-test of freetoon_zwave against a mock Z-Wave chip on a PTY
 * (host build only: make TARGET=host test). No hardware involved.
 */
#define _GNU_SOURCE
#include "zwave_api.h"
#include "zwave_bxt.h"
#include "zwave_proto.h"
#include "zwave_serial.h"
#include "zwave_store.h"

#include <math.h>
#include <pthread.h>
#include <pty.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <termios.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

/* ---- mock chip ---------------------------------------------------------- */
typedef struct {
    int master_fd;
    volatile int stop;
    volatile int ignore_add;         /* do not answer ADD_NODE (timeout test) */
    volatile int add_stop_cb, add_stop_final, remove_stop_final, heal_reqs;
    volatile int nif_n, enable_suc, get_suc, set_suc;
    uint8_t nif[64], set_suc_pl[8];
    uint8_t sent[8][64];             /* SendData payloads, in order */
    volatile int nsent;
    size_t sent_len[8];
} mock_chip_t;

static void mock_send_frame(int fd, uint8_t type, uint8_t func_id, const uint8_t *payload, size_t len) {
    uint8_t frame[ZW_MAX_FRAME];
    frame[0] = ZW_SOF;
    frame[1] = (uint8_t)(len + 3);
    frame[2] = type;
    frame[3] = func_id;
    if (len > 0 && payload) memcpy(&frame[4], payload, len);
    frame[4 + len] = zw_serial_checksum(&frame[1], len + 3);
    ssize_t wr = write(fd, frame, len + 5);
    (void)wr;
    usleep(20000);   /* let the driver ACK before the next frame */
}

static void *mock_chip_thread(void *arg) {
    mock_chip_t *mc = (mock_chip_t *)arg;
    uint8_t b = 0;
    while (!mc->stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(mc->master_fd, &rfds);
        struct timeval tv = { .tv_sec = 0, .tv_usec = 50000 };
        if (select(mc->master_fd + 1, &rfds, NULL, NULL, &tv) <= 0) continue;
        if (read(mc->master_fd, &b, 1) != 1 || b != ZW_SOF) continue;
        uint8_t len = 0;
        if (read(mc->master_fd, &len, 1) != 1 || len < 3) continue;
        uint8_t body[ZW_MAX_FRAME];
        body[0] = len;
        size_t got = 0;
        while (got < (size_t)len) {
            ssize_t r = read(mc->master_fd, &body[1 + got], len - got);
            if (r <= 0) break;
            got += (size_t)r;
        }
        if (got != len) continue;
        uint8_t ack = ZW_ACK;
        ssize_t wr = write(mc->master_fd, &ack, 1);
        (void)wr;

        uint8_t func_id = body[2];
        const uint8_t *pl = &body[3];
        size_t plen = (size_t)len - 3;
        if (func_id == FUNC_ID_ZW_GET_VERSION) {
            const uint8_t resp[13] = { 'Z','-','W','a','v','e',' ','3','.','6','7', 0, 0x01 };
            mock_send_frame(mc->master_fd, ZW_RES, func_id, resp, sizeof(resp));
        } else if (func_id == FUNC_ID_MEMORY_GET_ID) {
            const uint8_t resp[5] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x01 };
            mock_send_frame(mc->master_fd, ZW_RES, func_id, resp, sizeof(resp));
        } else if (func_id == FUNC_ID_SERIAL_API_GET_INIT_DATA) {
            /* nodes 1 (controller), 3 and 6 */
            const uint8_t resp[6] = { 0x08, 0x00, 0x02, 0x25, 0x00, 0x00 };
            mock_send_frame(mc->master_fd, ZW_RES, func_id, resp, sizeof(resp));
        } else if (func_id == FUNC_ID_ZW_GET_NODE_PROTOCOL_INFO) {
            uint8_t resp[6] = { 0xD3, 0x9C, 0x00, 0x04, 0x10, 0x01 };
            if (pl[0] == 6) { resp[4] = 0x31; resp[5] = 0x02; }   /* a meter */
            mock_send_frame(mc->master_fd, ZW_RES, func_id, resp, sizeof(resp));
        } else if (func_id == FUNC_ID_SERIAL_API_APPL_NODE_INFO) {
            mc->nif_n = (int)(plen < sizeof mc->nif ? plen : sizeof mc->nif);
            memcpy(mc->nif, pl, (size_t)mc->nif_n);
        } else if (func_id == FUNC_ID_ZW_ENABLE_SUC || func_id == FUNC_ID_ZW_GET_SUC_NODE_ID ||
                   func_id == FUNC_ID_ZW_SET_SUC_NODE_ID) {
            if (func_id == FUNC_ID_ZW_ENABLE_SUC) mc->enable_suc++;
            if (func_id == FUNC_ID_ZW_GET_SUC_NODE_ID) mc->get_suc++;
            if (func_id == FUNC_ID_ZW_SET_SUC_NODE_ID) { mc->set_suc++; memcpy(mc->set_suc_pl, pl, plen < 8 ? plen : 8); }
            const uint8_t one[1] = { 0x01 };
            mock_send_frame(mc->master_fd, ZW_RES, func_id, one, 1);
        } else if (func_id == FUNC_ID_ZW_SEND_DATA && plen >= 4) {
            uint8_t node = pl[0], cb = pl[plen - 1];
            if (mc->nsent < 8 && plen <= 64) { memcpy(mc->sent[mc->nsent], pl, plen); mc->sent_len[mc->nsent] = plen; mc->nsent++; }
            const uint8_t ok[1] = { 0x01 };
            mock_send_frame(mc->master_fd, ZW_RES, func_id, ok, 1);
            uint8_t st[2] = { cb, (uint8_t)(node == 9 ? 0x01 : 0x00) };   /* node 9: no ACK */
            mock_send_frame(mc->master_fd, ZW_REQ, func_id, st, sizeof st);
        } else if (func_id == FUNC_ID_ZW_ADD_NODE_TO_NETWORK) {
            uint8_t mode = pl[0] & 0x0F, cb = pl[1];
            if (mode == ADD_NODE_ANY && !mc->ignore_add) {
                uint8_t ev1[7] = { cb, ADD_NODE_STATUS_ADDING_SLAVE, 7, 3, 0x04, 0x10, 0x01 };
                mock_send_frame(mc->master_fd, ZW_REQ, func_id, ev1, sizeof(ev1));
                uint8_t ev2[3] = { cb, ADD_NODE_STATUS_PROTOCOL_DONE, 7 };
                mock_send_frame(mc->master_fd, ZW_REQ, func_id, ev2, sizeof(ev2));
            } else if (mode == ADD_NODE_STOP && cb) {
                mc->add_stop_cb++;
                uint8_t ev3[3] = { cb, ADD_NODE_STATUS_DONE, 7 };
                mock_send_frame(mc->master_fd, ZW_REQ, func_id, ev3, sizeof(ev3));
            } else if (mode == ADD_NODE_STOP) {
                mc->add_stop_final++;
            }
        } else if (func_id == FUNC_ID_ZW_REMOVE_NODE_FROM_NETWORK) {
            uint8_t mode = pl[0] & 0x0F, cb = pl[1];
            if (mode == REMOVE_NODE_ANY) {
                uint8_t ev1[3] = { cb, REMOVE_NODE_STATUS_REMOVING_SLAVE, 7 };
                mock_send_frame(mc->master_fd, ZW_REQ, func_id, ev1, sizeof(ev1));
                uint8_t ev2[3] = { cb, REMOVE_NODE_STATUS_DONE, 7 };
                mock_send_frame(mc->master_fd, ZW_REQ, func_id, ev2, sizeof(ev2));
            } else if (mode == REMOVE_NODE_STOP && !cb) {
                mc->remove_stop_final++;
            }
        } else if (func_id == FUNC_ID_ZW_REQUEST_NODE_NEIGHBOR_UPDATE) {
            mc->heal_reqs++;
            uint8_t cb = pl[1];
            uint8_t e1[2] = { cb, 0x21 }, e2[2] = { cb, 0x22 };
            mock_send_frame(mc->master_fd, ZW_REQ, func_id, e1, 2);
            mock_send_frame(mc->master_fd, ZW_REQ, func_id, e2, 2);
        }
    }
    return NULL;
}

static void run_loop(zw_serial_t *ser, zw_controller_t *ctrl, int ms, int until_idle) {
    long until = zw_now_ms() + ms;
    while (zw_now_ms() < until) {
        zw_serial_poll(ser, 20);
        zw_proto_tick(ser, ctrl);
        if (until_idle && ctrl->mgmt_mode == ZW_MGMT_NONE && !ctrl->heal_next) break;
    }
}

/* ---- BoxTalk peer helpers ------------------------------------------------ */
static void bxt_peer_send(int fd, const char *xml) {
    ssize_t wr = write(fd, xml, strlen(xml) + 1);
    (void)wr;
}
static int bxt_peer_recv(int fd, char *buf, size_t cap) {
    size_t pos = 0;
    while (pos + 1 < cap) {
        char c = 0;
        if (read(fd, &c, 1) <= 0) return -1;
        buf[pos++] = c;
        if (c == '\0') return (int)pos;
    }
    buf[cap - 1] = '\0';
    return (int)pos;
}

/* one GET against the driver's API, answered by zw_api_poll in this thread;
 * returns the HTTP status, the body in out */
static int api_get(zw_api_t *api, const char *path, char *out, size_t n) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(10182);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&sa, sizeof sa) != 0) { close(s); return -1; }
    char req[256];
    int rl = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\n\r\n", path);
    if (write(s, req, (size_t)rl) != rl) { close(s); return -1; }
    zw_api_poll(api, 500);
    size_t got = 0;
    ssize_t r;
    while (got + 1 < n && (r = read(s, out + got, n - 1 - got)) > 0) got += (size_t)r;
    out[got] = 0;
    close(s);
    int code = 0;
    sscanf(out, "HTTP/1.0 %d", &code);
    char *body = strstr(out, "\r\n\r\n");
    if (body) memmove(out, body + 4, strlen(body + 4) + 1);
    return code;
}

static int n_readings = 0;
static void count_reading(const zw_node_t *nd, const zw_reading_t *rd, void *u) {
    (void)nd; (void)rd; (void)u;
    n_readings++;
}

int zw_run_bench(void) {
    /* 1. Meter Report parsing */
    zw_reading_t rd;
    /* electric, import (rate 1), kWh, precision 3, size 4: 1234567 -> 1234.567 */
    const uint8_t m1[] = { 0x21, 0x64, 0x00, 0x12, 0xD6, 0x87 };
    CHECK(zw_parse_meter_report(m1, sizeof m1, &rd) == 0);
    CHECK(rd.meter_type == METER_ELECTRIC && rd.rate == 1 && rd.scale == 0 && fabs(rd.value - 1234.567) < 1e-9);
    /* electric, export (rate 2), W (scale 2), precision 1, size 2, negative: -123.4 */
    const uint8_t m2[] = { 0x41, 0x32, 0xFB, 0x2E };
    CHECK(zw_parse_meter_report(m2, sizeof m2, &rd) == 0);
    CHECK(rd.rate == 2 && rd.scale == 2 && fabs(rd.value + 123.4) < 1e-9);
    /* gas, import, m3, precision 3, size 4 */
    const uint8_t m3[] = { 0x22, 0x64, 0x00, 0x00, 0x30, 0x39 };
    CHECK(zw_parse_meter_report(m3, sizeof m3, &rd) == 0);
    CHECK(rd.meter_type == METER_GAS && rd.scale == 0 && fabs(rd.value - 12.345) < 1e-9);
    /* electric, scale bit 2 set + scale 1 -> scale 5 (A), not kWh */
    const uint8_t m4[] = { 0xA1, 0x29, 0x0C };
    CHECK(zw_parse_meter_report(m4, sizeof m4, &rd) == 0);
    CHECK(rd.scale == 5 && fabs(rd.value - 1.2) < 1e-9 && !strcmp(zw_reading_unit(&rd), "A"));
    const uint8_t bad[] = { 0x21, 0x63, 0x00 };   /* size 3 is not valid */
    CHECK(zw_parse_meter_report(bad, sizeof bad, &rd) != 0);
    printf("[bench] meter report parsing OK\n");

    /* 2. the driver against the mock chip */
    int master = -1, slave = -1;
    char slave_name[128] = {0};
    if (openpty(&master, &slave, slave_name, NULL, NULL) < 0) { perror("openpty"); return 1; }
    struct termios tio;
    if (tcgetattr(slave, &tio) == 0) { cfmakeraw(&tio); tcsetattr(slave, TCSANOW, &tio); }
    close(slave);
    mock_chip_t mc;
    memset(&mc, 0, sizeof mc);
    mc.master_fd = master;
    pthread_t th;
    pthread_create(&th, NULL, mock_chip_thread, &mc);

    zw_serial_t ser;
    static zw_controller_t ctrl;
    memset(&ctrl, 0, sizeof ctrl);
    ctrl.on_reading = count_reading;
    CHECK(zw_serial_open(&ser, slave_name, 0) == 0);
    zw_serial_set_callback(&ser, zw_proto_on_req, &ctrl);
    CHECK(zw_init_controller(&ser, &ctrl) == 0);
    CHECK(ctrl.home_id[0] == 0xDE && ctrl.node_id == 1);
    CHECK(ctrl.nodes[3].present && ctrl.nodes[6].present && !ctrl.nodes[1].present);
    CHECK(ctrl.nodes[6].generic_type == 0x31);
    CHECK(!strcmp(ctrl.nodes[3].uuid, "zw-deadbeef-003"));
    /* a report during start-up, before the HomeID was read, left a
     * "zw-00000000-..." uuid (seen on .16); the next contact repairs it */
    snprintf(ctrl.nodes[3].uuid, sizeof ctrl.nodes[3].uuid, "zw-00000000-003");
    const uint8_t sw_rep[] = { 0x00, 3, 3, CC_SWITCH_BINARY, 0x03, 0xFF };
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, sw_rep, sizeof sw_rep, &ctrl);
    CHECK(!strcmp(ctrl.nodes[3].uuid, "zw-deadbeef-003") && ctrl.nodes[3].state == 1);

    /* Multi Channel encapsulated meter report from node 6, endpoint 2 */
    const uint8_t mc_rep[] = { 0x00, 6, 10, CC_MULTI_CHANNEL, 0x0D, 0x02, 0x00,
                               CC_METER, 0x02, 0x21, 0x64, 0x00, 0x12 /* short: invalid */ };
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, mc_rep, sizeof mc_rep, &ctrl);
    CHECK(n_readings == 0);   /* a truncated value is dropped */
    const uint8_t mc_rep2[] = { 0x00, 6, 12, CC_MULTI_CHANNEL, 0x0D, 0x02, 0x00,
                                CC_METER, 0x02, 0x21, 0x64, 0x00, 0x12, 0xD6, 0x87 };
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, mc_rep2, sizeof mc_rep2, &ctrl);
    CHECK(n_readings == 1 && ctrl.nodes[6].nrd == 1 && ctrl.nodes[6].rd[0].ep == 2);
    CHECK(fabs(ctrl.nodes[6].energy_kwh - 1234.567) < 1e-9);
    /* the same key again replaces, an export reading is kept apart */
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, mc_rep2, sizeof mc_rep2, &ctrl);
    const uint8_t exp_rep[] = { 0x00, 6, 8, CC_METER, 0x02, 0x41, 0x64, 0x00, 0x00, 0x01, 0x00 };
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, exp_rep, sizeof exp_rep, &ctrl);
    CHECK(ctrl.nodes[6].nrd == 2 && fabs(ctrl.nodes[6].energy_kwh - 1234.567) < 1e-9);
    printf("[bench] Multi Channel + meter store OK\n");

    /* CRC-16 encapsulation, as the meter adapter sends it (frames captured
     * from hdrv_zwave on .24, 2026-12-07) */
    const uint8_t cap1[] = { 0x56, 0x01, 0x60, 0x0D, 0x00, 0x01, 0x3D, 0x05 };
    const uint8_t cap2[] = { 0x56, 0x01, 0x72, 0x07, 0x00, 0x0C, '6','5','0','0','1','1','0','2','0','4','0','1' };
    CHECK(zw_crc16(cap1, sizeof cap1) == 0x78C9 && zw_crc16(cap2, sizeof cap2) == 0xDC96);
    /* CRC16[ MultiChannel ep3 [ Meter Report electric import 1234.567 kWh ] ] */
    uint8_t w[32] = { 0x00, 6, 0, 0x56, 0x01, CC_MULTI_CHANNEL, 0x0D, 0x03, 0x00,
                      CC_METER, 0x02, 0x21, 0x64, 0x00, 0x12, 0xD6, 0x87 };
    size_t wl = 17;
    uint16_t c = zw_crc16(&w[3], wl - 3);
    w[wl++] = (uint8_t)(c >> 8);
    w[wl++] = (uint8_t)c;
    w[2] = (uint8_t)(wl - 3);
    int before = n_readings;
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, w, wl, &ctrl);
    CHECK(n_readings == before + 1);
    int found = 0;
    for (int i = 0; i < ctrl.nodes[6].nrd; i++)
        if (ctrl.nodes[6].rd[i].ep == 3 && fabs(ctrl.nodes[6].rd[i].value - 1234.567) < 1e-9) found = 1;
    CHECK(found);
    w[wl - 1] ^= 0xFF;   /* a corrupted CRC is dropped */
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, w, wl, &ctrl);
    CHECK(n_readings == before + 1);
    printf("[bench] CRC-16 encapsulation OK\n");

    /* Meter Table Monitor Current Data Reports from the meter adapter on .18
     * (captured 2026-12-07; after CC 0x3D and command 0x0D) */
    const uint8_t ep4[] = { 0x00, 0x01, 0x11, 0x00, 0x00, 0x07, 0xEB, 0x0B, 0x11, 0x0E, 0x36, 0x02,
                            0x60, 0x00, 0x73, 0xC4, 0xE6, 0x67, 0x00, 0x00, 0x01, 0x8F };
    const uint8_t ep1[] = { 0x00, 0x01, 0x03, 0x00, 0x00, 0x07, 0xEB, 0x0B, 0x11, 0x0E, 0x36, 0x1C,
                            0x60, 0x00, 0x90, 0xB1, 0x5F, 0x68, 0x00, 0x00, 0x00, 0x38 };
    zw_reading_t mr[8];
    int nm = zw_parse_mtm_current(ep4, sizeof ep4, 4, mr, 8);
    CHECK(nm == 2);
    CHECK(mr[0].meter_type == METER_ELECTRIC && mr[0].rate == 1 && mr[0].scale == 0 && fabs(mr[0].value - 7587.046) < 1e-9);
    CHECK(mr[1].scale == 2 && fabs(mr[1].value - 399.0) < 1e-6 && !strcmp(zw_reading_unit(&mr[1]), "W"));
    nm = zw_parse_mtm_current(ep1, sizeof ep1, 1, mr, 8);
    CHECK(nm == 2);
    CHECK(mr[0].meter_type == METER_GAS && mr[0].scale == 0 && fabs(mr[0].value - 9482.591) < 1e-9);
    CHECK(mr[1].scale == 8 && fabs(mr[1].value - 0.056) < 1e-9 && !strcmp(zw_reading_unit(&mr[1]), "m3/h"));
    CHECK(zw_parse_mtm_current(ep4, 15, 4, mr, 8) == 0);   /* truncated: nothing */
    /* the whole frame: CRC16 [ MultiChannel ep4 [ MTM Current Data Report ] ] from node 4 */
    uint8_t f[64] = { 0x00, 4, 0, 0x56, 0x01, CC_MULTI_CHANNEL, 0x0D, 0x04, 0x00, CC_METER_TBL_MONITOR, 0x0D };
    size_t fl = 11;
    memcpy(&f[fl], ep4, sizeof ep4);
    fl += sizeof ep4;
    c = zw_crc16(&f[3], fl - 3);
    f[fl++] = (uint8_t)(c >> 8);
    f[fl++] = (uint8_t)c;
    f[2] = (uint8_t)(fl - 3);
    ctrl.nodes[4].present = 1;
    zw_proto_on_req(FUNC_ID_APPLICATION_COMMAND_HANDLER, f, fl, &ctrl);
    CHECK(fabs(ctrl.nodes[4].energy_kwh - 7587.046) < 1e-9 && fabs(ctrl.nodes[4].power_w - 399.0) < 1e-6);
    printf("[bench] Meter Table Monitor (meter adapter, .18 frames) OK\n");

    /* switching: state only after a delivered transmit status */
    CHECK(zw_send_basic_set(&ser, &ctrl, 3, 1) == 0 && ctrl.nodes[3].state == 1);
    ctrl.nodes[9].present = 1;
    ctrl.nodes[9].state = 0;
    CHECK(zw_send_basic_set(&ser, &ctrl, 9, 1) != 0 && ctrl.nodes[9].state == 0);
    printf("[bench] switch with transmit status OK\n");

    /* include: ADDING_SLAVE, PROTOCOL_DONE -> STOP(cb) -> DONE -> STOP(0) */
    CHECK(zw_start_include(&ser, &ctrl, 10) == 0);
    run_loop(&ser, &ctrl, 3000, 1);
    CHECK(ctrl.mgmt_mode == ZW_MGMT_NONE && ctrl.mgmt_result == ZW_RES_OK && ctrl.mgmt_node == 7);
    CHECK(mc.add_stop_cb == 1 && mc.add_stop_final == 1 && ctrl.nodes[7].present);
    /* include that never answers: stopped after its time */
    mc.ignore_add = 1;
    CHECK(zw_start_include(&ser, &ctrl, 1) == 0);
    run_loop(&ser, &ctrl, 2500, 1);
    CHECK(ctrl.mgmt_mode == ZW_MGMT_NONE && ctrl.mgmt_result == ZW_RES_TIMEOUT && mc.add_stop_final == 2);
    mc.ignore_add = 0;
    /* exclude */
    CHECK(zw_start_exclude(&ser, &ctrl, 10) == 0);
    run_loop(&ser, &ctrl, 3000, 1);
    CHECK(ctrl.mgmt_result == ZW_RES_OK && ctrl.mgmt_node == 7 && !ctrl.nodes[7].present && mc.remove_stop_final == 1);
    printf("[bench] include / exclude / timeout OK\n");

    /* heal: listening nodes 3 and 6 (and 9, marked present above), one at a time */
    ctrl.nodes[9].present = 0;
    CHECK(zw_heal_network(&ser, &ctrl) == 0);
    run_loop(&ser, &ctrl, 3000, 1);
    CHECK(ctrl.heal_next == 0 && mc.heal_reqs == 2);
    printf("[bench] heal one by one OK\n");

    /* controller setup and the meter adapter, as hdrv_zwave does it: the
     * frames must equal the ones captured from hdrv_zwave on .18 */
    CHECK(zw_controller_setup(&ser, &ctrl, ZW_NIF_TOON2, ZW_NIF_TOON2_LEN) == 0);
    CHECK(mc.nif_n == (int)ZW_NIF_TOON2_LEN && !memcmp(mc.nif, ZW_NIF_TOON2, ZW_NIF_TOON2_LEN));
    CHECK(mc.enable_suc == 1 && mc.get_suc == 1 && mc.set_suc == 1);
    const uint8_t set_suc_cap[5] = { 0x01, 0x01, 0x01, 0x00, 0x00 };          /* .18: 54 01 01 01 00 00 */
    CHECK(!memcmp(mc.set_suc_pl, set_suc_cap, 5));
    mc.nsent = 0;
    ctrl.nodes[4].present = 1;
    CHECK(zw_meter_adapter_setup(&ser, &ctrl, 4) == 0);
    /* .18: 13 04 09 56 01 70 04 05 01 01 09 f7 25 <cb> */
    const uint8_t cfg_cap[12] = { 0x04, 0x09, 0x56, 0x01, 0x70, 0x04, 0x05, 0x01, 0x01, 0x09, 0xF7, 0x25 };
    CHECK(mc.nsent == 4 && mc.sent_len[0] == 13 && !memcmp(mc.sent[0], cfg_cap, 12));
    /* .18: 13 04 0d 56 01 60 0d 00 04 3d 0c 11 00 00 19 40 25 <cb> */
    const uint8_t get_cap[16] = { 0x04, 0x0D, 0x56, 0x01, 0x60, 0x0D, 0x00, 0x04, 0x3D, 0x0C, 0x11, 0x00, 0x00, 0x19, 0x40, 0x25 };
    CHECK(mc.sent_len[1] == 17 && !memcmp(mc.sent[1], get_cap, 16));
    printf("[bench] controller + meter adapter setup equal to hdrv_zwave's frames OK\n");

    /* FreeToon's HTTP API: read always, write only in driver mode */
    {
        zw_api_t api;
        const char *store_api = "/tmp/freetoon_zwave_bench_api.cfg";   /* host only */
        unlink(store_api);
        CHECK(zw_api_open(&api, 10182, &ser, &ctrl, store_api, 0) == 0);
        char resp[16384];
        CHECK(api_get(&api, "/nodes", resp, sizeof resp) == 200);
        CHECK(strstr(resp, "\"node\":3,") && strstr(resp, "\"node\":6,") && strstr(resp, "\"generic\":49"));
        CHECK(api_get(&api, "/meters", resp, sizeof resp) == 200);
        CHECK(strstr(resp, "\"type\":\"electric\",\"rate\":\"import\",\"unit\":\"kWh\",\"value\":1234.567") != NULL);
        CHECK(api_get(&api, "/switch?node=3&on=0", resp, sizeof resp) == 403);   /* probe */
        CHECK(api_get(&api, "/nosuch", resp, sizeof resp) == 404);
        zw_api_close(&api);
        CHECK(zw_api_open(&api, 10182, &ser, &ctrl, store_api, 1) == 0);
        CHECK(api_get(&api, "/switch?node=3&on=0", resp, sizeof resp) == 200 && strstr(resp, "\"ok\":1"));
        CHECK(ctrl.nodes[3].state == 0);
        CHECK(api_get(&api, "/rename?node=3&name=Lamp%20%26%20zo", resp, sizeof resp) == 200);
        CHECK(!strcmp(ctrl.nodes[3].name, "Lamp & zo"));
        CHECK(api_get(&api, "/nodes", resp, sizeof resp) == 200 && strstr(resp, "\"name\":\"Lamp & zo\""));
        CHECK(api_get(&api, "/mgmt", resp, sizeof resp) == 200 && strstr(resp, "\"mode\":\"none\""));
        zw_api_close(&api);
        unlink(store_api);
        printf("[bench] HTTP API (read, 403 in the probe, switch / rename in driver mode) OK\n");
    }

    /* 3. BoxTalk front + store */
    const char *store_path = "/tmp/freetoon_zwave_bench.cfg";   /* host only */
    unlink(store_path);
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    zw_bxt_t bxt;
    zw_bxt_init(&bxt, &ser, &ctrl, store_path);
    CHECK(zw_bxt_attach_fd(&bxt, sv[0]) == 0);
    char rx[16384];
    CHECK(bxt_peer_recv(sv[1], rx, sizeof(rx)) > 0 && strstr(rx, "ssdp:connect"));
    CHECK(bxt_peer_recv(sv[1], rx, sizeof(rx)) > 0 && strstr(rx, "ssdp:alive"));

    char invoke[1024];
    snprintf(invoke, sizeof(invoke),
        "<action class=\"invoke\" uuid=\"test:toonui\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"1-zwn\">"
        "<u:SetDeviceName xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "<uuid>zw-deadbeef-003</uuid><deviceName>Ketel &amp; Plug</deviceName>"
        "</u:SetDeviceName></action>", bxt.our_uuid);
    bxt_peer_send(sv[1], invoke);
    CHECK(zw_bxt_poll(&bxt, 200) > 0);
    CHECK(bxt_peer_recv(sv[1], rx, sizeof(rx)) > 0 && strstr(rx, "SetDeviceNameResponse"));
    CHECK(strstr(rx, "destuuid=\"test:toonui\"") != NULL);
    CHECK(strcmp(ctrl.nodes[3].name, "Ketel & Plug") == 0);

    snprintf(invoke, sizeof(invoke),
        "<action class=\"invoke\" uuid=\"test:toonui\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"3-zwd\">"
        "<u:GetDevices xmlns:u=\"urn:hcb-hae-com:service:specific1:1\"></u:GetDevices></action>",
        bxt.our_uuid);
    bxt_peer_send(sv[1], invoke);
    CHECK(zw_bxt_poll(&bxt, 200) > 0);
    CHECK(bxt_peer_recv(sv[1], rx, sizeof(rx)) > 0 && strstr(rx, "GetDevicesResponse"));
    CHECK(strstr(rx, "<name>Ketel &amp; Plug</name>") != NULL);   /* escaped once */

    zw_controller_t *ctrl2 = calloc(1, sizeof *ctrl2);
    CHECK(zw_store_load(store_path, ctrl2) == 0);
    CHECK(strcmp(ctrl2->nodes[3].name, "Ketel & Plug") == 0);
    free(ctrl2);
    unlink(store_path);
    printf("[bench] BoxTalk front + store OK\n");

    zw_bxt_close(&bxt);
    close(sv[1]);
    mc.stop = 1;
    pthread_join(th, NULL);
    zw_serial_close(&ser);
    close(master);
    printf("[bench] %s (%d failures)\n", fails ? "FAILED" : "ALL TESTS PASSED", fails);
    return fails != 0;
}
