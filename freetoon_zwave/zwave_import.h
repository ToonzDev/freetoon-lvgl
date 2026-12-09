#ifndef ZWAVE_IMPORT_H
#define ZWAVE_IMPORT_H
/*
 * zwave_import: what the Eneco software knew about the Z-Wave network, read
 * once into the driver's own store (backlog #121, ReToon without Eneco).
 * The chip keeps the network itself (HomeID, nodes); names and the role of
 * each node live in Eneco's config files on /mnt/data, which ReToon leaves
 * in place:
 *   config_hdrv_zwave.xml      hdrv_zwave's devices: node, name, type
 *                              (HAE_METER_v2 = the meter adapter)
 *   config_happ_smartplug.xml  the plug names given in the stock UI
 *   toonui_zwave_names.cfg     names given in FreeToon's Z-Wave screen
 * hdrv_zwave's file gives each device a random uuid and the node in
 * <internalAddress>; happ_smartplug's file and FreeToon's names file refer
 * to devices by that uuid (layout checked on .16, 2026-12-09), so it is
 * read first and gives the uuid -> node map. Entries whose uuid is not in
 * the map (stale names) are ignored. --import-show prints what would be
 * taken over without touching the chip or the store.
 */
#include "zwave_proto.h"

#define ZW_IMPORT_MAX 64
#define ZW_IMPORT_DIR "/mnt/data/qmf/config"
#define ZW_IMPORT_NAMES "/mnt/data/toonui_zwave_names.cfg"

typedef struct {
    int  node;
    char name[64];
    char type[48];
    char uuid[48];           /* hdrv_zwave's device uuid (only from its file) */
    const char *source;      /* the file it came from (static string) */
} zw_import_entry_t;

typedef struct {
    zw_import_entry_t e[ZW_IMPORT_MAX];
    int  n;
    int  meter_node;         /* hdrv_zwave's meter adapter (type HAE_METER...), 0 = none */
    int  files;              /* how many of the three files were read */
    /* hdrv_zwave's device uuid -> node, from its config (happ_smartplug
     * and FreeToon's names file refer to devices by it) */
    struct { char uuid[48]; int node; } map[ZW_IMPORT_MAX];
    int  nmap;
} zw_import_t;

/* Read the files (dir: Eneco's config folder; names: FreeToon's names
 * file; NULL = the defaults). home_id: the chip's, to recognise FreeToon's
 * own "zw-<homeid>-NNN" keys (NULL = skip those). Returns the entry count. */
int zw_import_read(const char *dir, const char *names, const uint8_t *home_id, zw_import_t *out);

/* Apply to the controller: a node still on the driver's own uuid
 * (zw-<homeid>-NNN) takes hdrv_zwave's device uuid, so FreeToon's names
 * and plug history stay matched; a name only for a present node that has no name
 * of its own yet (empty or the "Z-Wave Node N" default); FreeToon's names
 * win over the stock UI's, which win over hdrv_zwave's. The meter adapter
 * only when none is known. Returns how many nodes were changed. */
int zw_import_apply(const zw_import_t *imp, zw_controller_t *ctrl);

/* 1 when an Eneco device type names a meter adapter (as ma_is_meter_type in
 * FreeToon: HAE_METER, HOME_ENERGY_METER, ...). */
int zw_import_is_meter_type(const char *type);

/* The node number in a key: "12", "...dev_12" (the end of a stock device
 * uuid) or, with home_id, FreeToon's own "zw-<homeid>-012". 0 = none. */
int zw_import_node_from_key(const char *key, const uint8_t *home_id);

/* hdrv_p1's gas divider (config_hdrv_p1.xml in dir, NULL = the default
 * folder): the usageInfo device named "gas.<adapter>", its <divider>
 * (pulses per m3) and <divider_type> (stock unit id, 10 rev/m3, 11 L/puls).
 * hdrv_p1 applies it on the Toon to analog gas; the driver does the same
 * (zwave_ma.c). 1 = found. */
int zw_import_gas_divider(const char *dir, double *divider, int *type);

#endif
