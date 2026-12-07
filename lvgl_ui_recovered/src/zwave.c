/*
 * zwave.c: picks the implementation of zwave.h.
 *
 * Eneco's hdrv_zwave (zwave_eneco.c) unless the switch file
 * /mnt/data/freetoon_zwave_use exists when FreeToon starts: then FreeToon's
 * own driver (freetoon_zwave/, zwave_own.c), which must run with --api.
 * Like read_own for the history store: opt-in, for test Toons, and the
 * file removed + a restart goes back.
 */
#include "zwave_impl.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define ZWAVE_OWN_SWITCH "/mnt/data/freetoon_zwave_use"

static int own(void) {
    static int v = -1;
    if (v < 0) {
        v = access(ZWAVE_OWN_SWITCH, F_OK) == 0 || getenv("TOONUI_ZWAVE_OWN") != NULL;
        if (v) fprintf(stderr, "[zwave] FreeToon's own Z-Wave driver (%s)\n", ZWAVE_OWN_SWITCH);
    }
    return v;
}

int zwave_request_list(void) { return own() ? zwave_own_request_list() : zwave_eneco_request_list(); }
int zwave_poll_list(zwave_node_t * out, int max, int * n) {
    return own() ? zwave_own_poll_list(out, max, n) : zwave_eneco_poll_list(out, max, n);
}
int zwave_read_status(zwave_node_t * out, int max) {
    return own() ? zwave_own_read_status(out, max) : zwave_eneco_read_status(out, max);
}
/* the own driver serves this Toon only; on a client Toon the master's
 * network still comes from the master's hdrv_zwave */
int zwave_read_status_master(zwave_node_t * out, int max) {
    return own() ? zwave_own_read_status(out, max) : zwave_eneco_read_status_master(out, max);
}
int zwave_switch(const char * uuid, int node_id, int on) {
    return own() ? zwave_own_switch(uuid, node_id, on) : zwave_eneco_switch(uuid, node_id, on);
}
int zwave_rename(const char * uuid, const char * name) {
    return own() ? zwave_own_rename(uuid, name) : zwave_eneco_rename(uuid, name);
}
int zwave_heal(void) { return own() ? zwave_own_heal() : zwave_eneco_heal(); }
int zwave_remove_device(const char * uuid) {
    return own() ? -1 /* not offered by the own driver */ : zwave_eneco_remove_device(uuid);
}
int zwave_own_driver(void) { return own(); }
/* hdrv_zwave's add / remove stay in ma_admin.c; only the own driver here */
int zwave_mgmt(int include, int start) { return own() ? zwave_own_mgmt(include, start) : -1; }
int zwave_mgmt_result(char * status, size_t sn, char * uuid, size_t un, char * type, size_t tn) {
    return own() ? zwave_own_mgmt_result(status, sn, uuid, un, type, tn) : -1;
}
