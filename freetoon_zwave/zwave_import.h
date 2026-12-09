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
 * The layout of the Eneco files is read loosely (any <device> block with a
 * node number, in an element or as the "dev_N" end of a uuid), as no copy
 * of them was at hand when this was written; --import-show prints what
 * would be taken over without touching the chip or the store.
 */
#include "zwave_proto.h"

#define ZW_IMPORT_MAX 64
#define ZW_IMPORT_DIR "/mnt/data/qmf/config"
#define ZW_IMPORT_NAMES "/mnt/data/toonui_zwave_names.cfg"

typedef struct {
    int  node;
    char name[64];
    char type[48];
    const char *source;      /* the file it came from (static string) */
} zw_import_entry_t;

typedef struct {
    zw_import_entry_t e[ZW_IMPORT_MAX];
    int  n;
    int  meter_node;         /* hdrv_zwave's meter adapter (type HAE_METER...), 0 = none */
    int  files;              /* how many of the three files were read */
} zw_import_t;

/* Read the files (dir: Eneco's config folder; names: FreeToon's names
 * file; NULL = the defaults). home_id: the chip's, to recognise FreeToon's
 * own "zw-<homeid>-NNN" keys (NULL = skip those). Returns the entry count. */
int zw_import_read(const char *dir, const char *names, const uint8_t *home_id, zw_import_t *out);

/* Apply to the controller: a name only for a present node that has no name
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

#endif
