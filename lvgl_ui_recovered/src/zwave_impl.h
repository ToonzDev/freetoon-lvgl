#ifndef TOON_ZWAVE_IMPL_H
#define TOON_ZWAVE_IMPL_H
/* The implementations behind zwave.h; zwave.c picks one. Not for the rest
 * of FreeToon, which uses zwave.h. */
#include "zwave.h"

/* zwave_eneco.c: Eneco's hdrv_zwave */
int zwave_eneco_request_list(void);
int zwave_eneco_poll_list(zwave_node_t * out, int max, int * n);
int zwave_eneco_read_status(zwave_node_t * out, int max);
int zwave_eneco_read_status_master(zwave_node_t * out, int max);
int zwave_eneco_switch(const char * uuid, int node_id, int on);
int zwave_eneco_rename(const char * uuid, const char * name);
int zwave_eneco_heal(void);
int zwave_eneco_remove_device(const char * uuid);

/* zwave_own.c: FreeToon's own driver (freetoon_zwave/) over its local
 * HTTP API on 127.0.0.1:10082 */
int zwave_own_request_list(void);
int zwave_own_poll_list(zwave_node_t * out, int max, int * n);
int zwave_own_read_status(zwave_node_t * out, int max);
int zwave_own_switch(const char * uuid, int node_id, int on);
int zwave_own_rename(const char * uuid, const char * name);
int zwave_own_heal(void);
int zwave_own_health(int node, int * health, int * sent, long * avg_ms);   /* node 0: the meter adapter; blocks up to ~90 s */
/* remove a node that no longer answers (the driver's /remove_failed), in a
 * thread of its own; 0 = started */
int zwave_own_remove_device(const char * uuid);
int zwave_own_mgmt(int include, int start);
int zwave_own_mgmt_result(char * status, size_t sn, char * uuid, size_t un, char * type, size_t tn);
/* parse the driver's /mgmt answer (exposed for tests): mode, result, node */
int zwave_own_parse_mgmt(const char * json, char * mode, size_t mn, char * result, size_t rn, int * node);
/* parse the driver's /nodes answer (exposed for tests) */
int zwave_own_parse_nodes(const char * json, zwave_node_t * out, int max);

#endif
