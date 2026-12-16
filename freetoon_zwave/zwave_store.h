#ifndef ZWAVE_STORE_H
#define ZWAVE_STORE_H

/* freetoon_zwave's own small config file: the names and UUIDs it gives the
   nodes plus a few settings (meter adapter node, import done, gas divider,
   meter adapter sensors), so they survive a restart. */

#include "zwave_proto.h"

#define ZWAVE_DEFAULT_STORE "/mnt/data/freetoon_zwave.cfg"

/* Load the saved settings and node names/UUIDs into ctrl. Nodes are filled by
   id whether present yet or not, so the metadata is ready when they appear.
   The saved switch state is not loaded: the node reports its own. */
int zw_store_load(const char *path, zw_controller_t *ctrl);

/* Persist the settings and all present nodes' uuid, name and state to path
   atomically (write, fsync, rename). Called on a rename or settings change
   (store_dirty), not on every switch. */
int zw_store_save(const char *path, const zw_controller_t *ctrl);

#endif /* ZWAVE_STORE_H */
