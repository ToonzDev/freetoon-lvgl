#include "zwave_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
