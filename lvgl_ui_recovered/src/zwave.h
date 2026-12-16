#ifndef TOON_ZWAVE_H
#define TOON_ZWAVE_H
/*
 * zwave.h: the Toon's Z-Wave network, whatever drives it (backlog #121
 * step A). Two implementations, picked in zwave.c: zwave_eneco.c on
 * Eneco's hdrv_zwave (BoxTalk for the device list and the actions, its
 * getDevices.json for switch states and watts), and zwave_own.c on
 * FreeToon's own driver (freetoon_zwave/, its HTTP API) - always on ReToon,
 * opt-in on the original software.
 *
 * The device list is asynchronous (zwave_request_list, then zwave_poll_list
 * from the UI timer); the status read is synchronous (an HTTP request, so
 * not on the UI thread when it can be avoided).
 */
#include <stddef.h>

#define ZWAVE_NODE_MAX 24

typedef struct {
    char  uuid[40];
    char  name[64];      /* the driver's name ("" = none) */
    char  type[48];      /* e.g. "HAE_METER_v2", "NAS_WR01Z" */
    int   node_id;
    char  cc[256];       /* command classes as the driver lists them ("" = unknown) */
    int   state;         /* switch: 0 off, 1 on, -1 not in this answer */
    float power_w;       /* live watts; NAN = not in this answer */
    int   has_meter;     /* lists electricity values (counter / flow), even NaN */
} zwave_node_t;

/* Ask for the device list (nodes only, no endpoints). */
int zwave_request_list(void);
/* 1 when a list arrived since the last call (out[0..*n-1] filled), else 0. */
int zwave_poll_list(zwave_node_t * out, int max, int * n);

/* Every node with its switch state and live watts, read now (blocking).
 * Returns the count, or -1 when the driver does not answer. This Toon's own
 * network; _master: the Toon whose history is shown (the master on a client
 * Toon, whose plugs the Stats screen lists). */
int zwave_read_status(zwave_node_t * out, int max);
int zwave_read_status_master(zwave_node_t * out, int max);

/* Switch a node on (1) or off (0). */
int zwave_switch(const char * uuid, int node_id, int on);
/* Rename a node in the driver (FreeToon keeps its own names as well). */
int zwave_rename(const char * uuid, const char * name);
/* Heal the network (neighbour update of every node). */
int zwave_heal(void);
/* Remove a node from the driver's list without excluding it (a device that
 * is gone). The own driver does this in the background (it takes up to ~40 s)
 * and only for a node the chip marks as failed; 0 = asked, check the list. */
int zwave_remove_device(const char * uuid);

/* 1 when FreeToon's own driver (freetoon_zwave) is in use, 0 for hdrv_zwave. */
int zwave_own_driver(void);
/* Add (include = 1) or remove (include = 0) a device with the device itself:
 * start = 1 starts, 0 stops. With hdrv_zwave this goes through ma_admin.c
 * (its Administration service and replies); these two are the own driver's
 * route, which ma_admin.c takes when zwave_own_driver() is 1. */
int zwave_mgmt(int include, int start);
/* The outcome of the last add / remove: 0 while it runs, 1 when done
 * (status "added" / "deleted" / "failed" / "timeout", the node's uuid and
 * type when known), -1 when the driver does not answer. */
int zwave_mgmt_result(char * status, size_t sn, char * uuid, size_t un, char * type, size_t tn);

#endif
