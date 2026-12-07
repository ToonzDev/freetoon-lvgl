/*
 * freetoon_zwave: FreeToon's own Z-Wave Serial API driver (backlog #121).
 *
 * Modes:
 *   (default)  read-only probe: reads the controller and node list, then
 *              logs every report the network sends (meter values decoded).
 *              Sends nothing that changes the chip or the network.
 *   --list     the probe's node list, then exit.
 *   --driver   the real driver: writes allowed. At start the controller
 *              setup hdrv_zwave does (node information, SUC role); with
 *              --meter-adapter N also the Eneco meter adapter's setup
 *              (configuration parameter 5 = 1, a first data request).
 *   --no-setup with --driver: skip the controller setup (a test that only
 *              switches, without writing the node information / SUC).
 *   --api [p]  FreeToon's HTTP API on 127.0.0.1:p (default 10082, see
 *              zwave_api.c); read-only unless --driver.
 *   --bxt      also the BoxTalk front (zwave_bxt.c: switch, rename,
 *              include / exclude, heal). Experimental: it uses the stock
 *              UUID <host>:hdrv_zwave and its protocol differs from
 *              hdrv_zwave's, so it is not a drop-in replacement.
 *   --bench    self-test against a mock chip (host build only).
 * Options:
 *   -d <dev>   serial port (Toon 1: /dev/ttymxc2, the default there; on a
 *              Toon 2 it must be given: the port is not known yet).
 *   -c <file>  node name store (default /mnt/data/freetoon_zwave.cfg).
 *   --force    start even though hdrv_zwave runs. Never needed in normal
 *              use: two programs on one port garble each other's frames.
 *
 * Stop hdrv_zwave first (and keep inittab from respawning it); the port is
 * opened with TIOCEXCL, so a respawned hdrv_zwave cannot share it.
 */
#define _GNU_SOURCE
#include "zwave_api.h"
#include "zwave_bxt.h"
#include "zwave_proto.h"
#include "zwave_serial.h"
#include "zwave_store.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef ZW_BENCH
int zw_run_bench(void);   /* bench.c */
#endif

static volatile int g_running = 1;
static void on_sig(int s) { (void)s; g_running = 0; }

static void log_reading(const zw_node_t *nd, const zw_reading_t *rd, void *user) {
    (void)user;
    static const char *const TYPE[] = { "?", "electric", "gas", "water" };
    static const char *const RATE[] = { "", " import", " export", " ?" };
    char ts[16];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(ts, sizeof ts, "%H:%M:%S", &tm);
    printf("%s [zw] node %u ep %u: %s%s %.3f %s\n", ts, nd->node_id, rd->ep,
           rd->meter_type <= 3 ? TYPE[rd->meter_type] : "?", RATE[rd->rate & 3],
           rd->value, zw_reading_unit(rd));
    fflush(stdout);
}

static void print_nodes(const zw_controller_t *ctrl, const char *dev) {
    printf("freetoon_zwave: %s, HomeID %02X%02X%02X%02X, controller node %u, %s\n", dev,
           ctrl->home_id[0], ctrl->home_id[1], ctrl->home_id[2], ctrl->home_id[3],
           ctrl->node_id, ctrl->version[0] ? ctrl->version : "version ?");
    for (int i = 1; i <= ZW_MAX_NODES; i++) {
        const zw_node_t *nd = &ctrl->nodes[i];
        if (!nd->present) continue;
        printf("  node %3d: basic 0x%02x generic 0x%02x specific 0x%02x %s  \"%s\"\n", i,
               nd->basic_type, nd->generic_type, nd->specific_type,
               nd->listening ? "listening" : "sleeping ", nd->name);
    }
    fflush(stdout);
}

int main(int argc, char **argv) {
    const char *dev = NULL;
    const char *store_path = ZWAVE_DEFAULT_STORE;
    int use_bxt = 0, list_only = 0, force = 0, driver = 0, api_port = 0, meter_node = 0, no_setup = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--bench") == 0) {
#ifdef ZW_BENCH
            return zw_run_bench();
#else
            fprintf(stderr, "--bench: host build only (make TARGET=host)\n");
            return 2;
#endif
        }
        else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) dev = argv[++i];
        else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) store_path = argv[++i];
        else if (strcmp(argv[i], "--bxt") == 0)   use_bxt = 1;
        else if (strcmp(argv[i], "--list") == 0)  list_only = 1;
        else if (strcmp(argv[i], "--force") == 0) force = 1;
        else if (strcmp(argv[i], "--driver") == 0) driver = 1;
        else if (strcmp(argv[i], "--no-setup") == 0) no_setup = 1;
        else if (strcmp(argv[i], "--api") == 0) {
            api_port = ZW_API_PORT;
            if (i + 1 < argc && argv[i + 1][0] != '-') api_port = atoi(argv[++i]);
        }
        else if (strcmp(argv[i], "--meter-adapter") == 0 && i + 1 < argc) meter_node = atoi(argv[++i]);
        else { fprintf(stderr, "unknown option %s (see main.c)\n", argv[i]); return 2; }
    }

    if (!dev) {
#ifdef TOON1
        dev = "/dev/ttymxc2";   /* where hdrv_zwave talks to the chip on a Toon 1 */
#else
        fprintf(stderr, "freetoon_zwave: give the serial port with -d (no default on this build)\n");
        return 2;
#endif
    }
    if (!force && zw_process_running("hdrv_zwave")) {
        fprintf(stderr, "freetoon_zwave: hdrv_zwave is running; stop it first "
                        "(two programs on one port garble each other's frames)\n");
        return 3;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);   /* a closed BoxTalk socket must not kill us */

    zw_serial_t ser;
    zw_controller_t ctrl;
    memset(&ctrl, 0, sizeof ctrl);
    if (zw_serial_open(&ser, dev, 115200) < 0) return 1;
    zw_serial_set_callback(&ser, zw_proto_on_req, &ctrl);
    ctrl.on_reading = log_reading;
    if (zw_init_controller(&ser, &ctrl) < 0) {
        fprintf(stderr, "freetoon_zwave: controller init failed on %s\n", dev);
        zw_serial_close(&ser);
        return 1;
    }
    zw_store_load(store_path, &ctrl);
    print_nodes(&ctrl, dev);
    if (list_only) { zw_serial_close(&ser); return 0; }

    if (driver && no_setup) {
        printf("freetoon_zwave: driver mode without the controller setup (--no-setup)\n");
    } else if (driver) {
#ifdef TOON1
        zw_controller_setup(&ser, &ctrl, ZW_NIF_TOON1, ZW_NIF_TOON1_LEN);
#else
        zw_controller_setup(&ser, &ctrl, ZW_NIF_TOON2, ZW_NIF_TOON2_LEN);
#endif
        if (meter_node >= 1 && meter_node <= ZW_MAX_NODES && ctrl.nodes[meter_node].present)
            zw_meter_adapter_setup(&ser, &ctrl, (uint8_t)meter_node);
    } else if (meter_node) {
        fprintf(stderr, "freetoon_zwave: --meter-adapter needs --driver (it writes); ignored\n");
    }
    if (use_bxt && !driver) {
        fprintf(stderr, "freetoon_zwave: --bxt needs --driver (it switches and includes); ignored\n");
        use_bxt = 0;
    }

    zw_api_t api;
    memset(&api, 0, sizeof api);
    api.listen_fd = -1;
    if (api_port && zw_api_open(&api, api_port, &ser, &ctrl, store_path, driver) == 0)
        printf("freetoon_zwave: API on 127.0.0.1:%d (%s)\n", api_port, driver ? "read and write" : "read-only");

    zw_bxt_t bxt;
    time_t last_announce = 0;
    if (use_bxt) {
        zw_bxt_init(&bxt, &ser, &ctrl, store_path);
        printf("freetoon_zwave: BoxTalk front on, uuid %s\n", bxt.our_uuid);
    } else if (!driver) {
        printf("freetoon_zwave: read-only probe; logging reports (Ctrl-C / SIGTERM to stop)\n");
    }
    fflush(stdout);

    while (g_running) {
        if (use_bxt) {
            if (bxt.sock_fd < 0) {
                if (zw_bxt_connect(&bxt, BXT_DEFAULT_HOST, BXT_DEFAULT_PORT) == 0)
                    last_announce = time(NULL);
            } else {
                time_t now = time(NULL);
                if (now - last_announce >= 120) {
                    if (zw_bxt_announce(&bxt) < 0) zw_bxt_close(&bxt);
                    else last_announce = now;
                }
                if (zw_bxt_poll(&bxt, 50) < 0) zw_bxt_close(&bxt);
            }
        }
        zw_serial_poll(&ser, api.listen_fd >= 0 ? 25 : 50);
        if (api.listen_fd >= 0) zw_api_poll(&api, 25);
        zw_proto_tick(&ser, &ctrl);
    }
    zw_api_close(&api);

    /* never leave the chip in include / exclude mode */
    if (ctrl.mgmt_mode == ZW_MGMT_ADD) zw_stop_include(&ser, &ctrl);
    if (ctrl.mgmt_mode == ZW_MGMT_REMOVE) zw_stop_exclude(&ser, &ctrl);
    if (use_bxt) zw_bxt_close(&bxt);
    zw_serial_close(&ser);
    return 0;
}
