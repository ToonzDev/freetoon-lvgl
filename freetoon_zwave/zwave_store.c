/*
 * zwave_store.c: freetoon_zwave's small text store (ZWAVE_DEFAULT_STORE,
 * /mnt/data/freetoon_zwave.cfg). Settings lines (meter=, imported=,
 * gas_divider=, ma_sensors=) and one node_id|uuid|name|state line per node.
 */
#include "zwave_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* '|' separates the fields and a line ends at a newline, so neither may
 * appear in a saved name. */
static void sanitize_field(char *s) {
    for (; *s; s++) {
        if (*s == '|' || *s == '\n' || *s == '\r') *s = ' ';
    }
}

int zw_store_load(const char *path, zw_controller_t *ctrl) {
    if (!path || !ctrl) return -1;
    FILE *f = fopen(path, "r");
    if (!f) return -1;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        /* settings: meter=<node of the meter adapter>, imported=1 */
        if (!strncmp(line, "meter=", 6)) {
            int m = atoi(line + 6);
            ctrl->meter_node = (m >= 1 && m <= ZW_MAX_NODES) ? (uint8_t)m : 0;
            continue;
        }
        if (!strncmp(line, "imported=", 9)) { ctrl->imported = 1; continue; }
        /* gas_divider=<pulses per m3>|<unit id>, ma_sensors=p1Elec,analogGas (zwave_ma.c) */
        if (!strncmp(line, "gas_divider=", 12)) {
            char *bar = strchr(line + 12, '|');
            ctrl->gas_divider = atof(line + 12);
            ctrl->gas_divider_type = bar ? atoi(bar + 1) : 0;
            if (!(ctrl->gas_divider > 0)) ctrl->gas_divider = 0;
            continue;
        }
        if (!strncmp(line, "ma_sensors=", 11)) {
            snprintf(ctrl->ma_sensors, sizeof ctrl->ma_sensors, "%.127s", line + 11);
            continue;
        }
        /* Format: node_id|uuid|name|state */
        char *p1 = strchr(line, '|');
        if (!p1) continue;
        *p1++ = '\0';
        char *p2 = strchr(p1, '|');
        if (!p2) continue;
        *p2++ = '\0';
        char *p3 = strchr(p2, '|');
        if (p3) *p3++ = '\0';

        int nid = atoi(line);
        if (nid < 1 || nid > ZW_MAX_NODES) continue;
        zw_node_t *nd = &ctrl->nodes[nid];
        if (p1[0]) snprintf(nd->uuid, sizeof(nd->uuid), "%s", p1);
        if (p2[0]) snprintf(nd->name, sizeof(nd->name), "%s", p2);
        /* the 4th field (the state when saved) is not loaded: an old state
         * shown as current is wrong; the node reports its own */
        (void)p3;
    }
    fclose(f);
    return 0;
}

int zw_store_save(const char *path, const zw_controller_t *ctrl) {
    if (!path || !ctrl) return -1;
    char tmp[280];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;

    fprintf(f, "# freetoon_zwave persistent node store\n");
    if (ctrl->meter_node) fprintf(f, "meter=%u\n", ctrl->meter_node);
    if (ctrl->imported) fprintf(f, "imported=1\n");
    if (ctrl->gas_divider > 0) fprintf(f, "gas_divider=%.6g|%d\n", ctrl->gas_divider, ctrl->gas_divider_type);
    if (ctrl->ma_sensors[0]) fprintf(f, "ma_sensors=%s\n", ctrl->ma_sensors);
    for (int i = 1; i <= ZW_MAX_NODES; i++) {
        const zw_node_t *nd = &ctrl->nodes[i];
        if (!nd->present) continue;
        char name_buf[64];
        snprintf(name_buf, sizeof(name_buf), "%s", nd->name);
        sanitize_field(name_buf);
        fprintf(f, "%d|%s|%s|%d\n", nd->node_id, nd->uuid, name_buf, nd->state);
    }
    /* on flash: the data must be on disk before the rename replaces the
     * old file, or a power cut can leave an empty store */
    if (fflush(f) != 0 || fsync(fileno(f)) != 0) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;
    return rename(tmp, path);
}
