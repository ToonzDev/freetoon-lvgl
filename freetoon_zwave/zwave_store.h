#ifndef ZWAVE_STORE_H
#define ZWAVE_STORE_H

#include "zwave_proto.h"

#define ZWAVE_DEFAULT_STORE "/mnt/data/freetoon_zwave.cfg"

/* Load saved node names/UUIDs into ctrl->nodes[] (only applies to present nodes,
   or pre-populates metadata for when they appear). */
int zw_store_load(const char *path, zw_controller_t *ctrl);

/* Persist all present nodes' uuid and name to path atomically (write, fsync,
   rename). Called when a name changes, not on every switch. */
int zw_store_save(const char *path, const zw_controller_t *ctrl);

#endif /* ZWAVE_STORE_H */
