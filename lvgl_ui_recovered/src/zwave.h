#ifndef TOON_ZWAVE_H
#define TOON_ZWAVE_H
/*
 * zwave.h: the Toon's Z-Wave network, whatever drives it (backlog #121
 * step A). The first implementation is zwave_eneco.c on Eneco's hdrv_zwave
 * (BoxTalk for the device list and the actions, its getDevices.json for
 * switch states and watts). FreeToon's own driver (freetoon_zwave/) is
 * meant to be the second one.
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
 * is gone). Add / remove with the device itself are in ma_admin.c for now. */
int zwave_remove_device(const char * uuid);

#endif
