/*
 * zwave_import.c: the one-time import of the Eneco software's Z-Wave names
 * and meter adapter into the driver's store (see zwave_import.h).
 */
#include "zwave_import.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char SRC_HDRV[]  = "config_hdrv_zwave.xml";
static const char SRC_PLUG[]  = "config_happ_smartplug.xml";
static const char SRC_NAMES[] = "toonui_zwave_names.cfg";

/* Which name wins when several sources name a node: the names the user gave in
 * FreeToon, then the smart-plug app's, then hdrv_zwave's own. A source is known by
 * the address of its SRC_* string (entry.source points at one), hence the pointer
 * comparison. */
static int prio(const char *src) {
    return src == SRC_NAMES ? 3 : src == SRC_PLUG ? 2 : 1;
}

int zw_import_is_meter_type(const char *t) {
    static const char *const ok[] = { "HAE_METER", "HOME_ENERGY_METER", "ZMNHTD1", "ZMNHXD1", "ECM_MODULE" };
    if (!t) return 0;
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++)
        if (strstr(t, ok[i])) return 1;
    return 0;
}

int zw_import_node_from_key(const char *key, const uint8_t *home_id) {
    if (!key || !*key) return 0;
    const char *p = key;
    while (isdigit((unsigned char)*p)) p++;
    if (!*p) { int v = atoi(key); return v >= 1 && v <= ZW_MAX_NODES ? v : 0; }
    /* "...dev_12": the stock device uuid ends in the node number; an
     * endpoint ("dev_12_1", "dev_12.1") is not the node itself */
    const char *d = NULL;
    for (const char *s = key; (s = strstr(s, "dev_")) != NULL; s += 4) d = s;
    if (d) {
        const char *q = d + 4;
        if (isdigit((unsigned char)*q)) {
            const char *e = q;
            while (isdigit((unsigned char)*e)) e++;
            if (!*e) { int v = atoi(q); return v >= 1 && v <= ZW_MAX_NODES ? v : 0; }
        }
        return 0;
    }
    if (home_id && !strncmp(key, "zw-", 3)) {
        char want[16];
        snprintf(want, sizeof want, "zw-%02x%02x%02x%02x-", home_id[0], home_id[1], home_id[2], home_id[3]);
        if (!strncmp(key, want, strlen(want))) {
            const char *q = key + strlen(want);
            const char *e = q;
            while (isdigit((unsigned char)*e)) e++;
            if (e > q && !*e) { int v = atoi(q); return v >= 1 && v <= ZW_MAX_NODES ? v : 0; }
        }
    }
    return 0;
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 1024) { fclose(f); return NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = 0;
    fclose(f);
    return buf;
}

/* <key>value</key> within [a, b); XML entities undone; 1 when found (non-empty) */
static int elem(const char *a, const char *b, const char *key, char *out, size_t n) {
    char open[48], close[48];
    snprintf(open, sizeof open, "<%s>", key);
    snprintf(close, sizeof close, "</%s>", key);
    const char *p = strstr(a, open);
    if (!p || p >= b) return 0;
    p += strlen(open);
    const char *q = strstr(p, close);
    if (!q || q > b) return 0;
    size_t o = 0;
    while (p < q && o + 1 < n) {
        if (*p == '&') {
            static const struct { const char *e; char c; } ENT[] = {
                { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
            size_t k;
            for (k = 0; k < sizeof ENT / sizeof ENT[0]; k++)
                if (!strncmp(p, ENT[k].e, strlen(ENT[k].e))) break;
            if (k < sizeof ENT / sizeof ENT[0]) { out[o++] = ENT[k].c; p += strlen(ENT[k].e); continue; }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
    /* trim */
    while (o && isspace((unsigned char)out[o - 1])) out[--o] = 0;
    size_t s = 0;
    while (out[s] && isspace((unsigned char)out[s])) s++;
    if (s) memmove(out, out + s, o - s + 1);
    return out[0] != 0;
}

static int first_elem(const char *a, const char *b, const char *const *keys, char *out, size_t n) {
    for (; *keys; keys++) if (elem(a, b, *keys, out, n)) return 1;
    if (n) out[0] = 0;
    return 0;
}

static void add(zw_import_t *out, int node, const char *name, const char *type, const char *src) {
    if (out->n >= ZW_IMPORT_MAX || node < 1 || node > ZW_MAX_NODES) return;
    zw_import_entry_t *e = &out->e[out->n++];
    memset(e, 0, sizeof *e);
    e->node = node;
    snprintf(e->name, sizeof e->name, "%s", name ? name : "");
    for (char *c = e->name; *c; c++) if (*c == '|' || *c == '\n' || *c == '\r') *c = ' ';
    snprintf(e->type, sizeof e->type, "%s", type ? type : "");
    e->source = src;
}

/* a key to a node: a number / dev_N / zw-<homeid>-NNN, or one of
 * hdrv_zwave's device uuids (the map read from its config) */
static int resolve(const zw_import_t *out, const char *key, const uint8_t *home_id) {
    int node = zw_import_node_from_key(key, home_id);
    for (int i = 0; !node && i < out->nmap; i++)
        if (!strcasecmp(out->map[i].uuid, key)) node = out->map[i].node;
    return node;
}

/* every <device> block of an Eneco config file. Real layout (.16,
 * 2026-12-09):
 *   config_hdrv_zwave.xml      <device><uuid>U</uuid><type>NAS_WR01Z</type>
 *                              <name>NAS_WR01Z-1</name><internalAddress>8</internalAddress>
 *                              ...<hardwareAddress>8</hardwareAddress></device>
 *                              (U random; the node is internalAddress)
 *   config_happ_smartplug.xml  <device><uuid>own</uuid><name>..</name>
 *                              <internalAddress>U</internalAddress><dependency>U</dependency>
 * so hdrv_zwave's file is read first and gives the uuid -> node map */
static void read_xml(const char *path, const char *src, const uint8_t *home_id, zw_import_t *out) {
    static const char *const K_NODE[] = { "nodeId", "nodeID", "NodeId", "NodeID", "node", "nodeid", NULL };
    static const char *const K_NAME[] = { "name", "Name", "deviceName", "DeviceName", "devicename", NULL };
    static const char *const K_TYPE[] = { "type", "Type", "deviceType", "DeviceType", "devType", NULL };
    /* hdrv_zwave: the node number; the others: a reference to hdrv_zwave's
     * device (its own <uuid> last: in happ_smartplug that is its own id) */
    static const char *const K_HDRV[] = { "internalAddress", "hardwareAddress", "uuid", NULL };
    static const char *const K_REF[] = { "internalAddress", "dependency", "DevUUID", "devUuid", "devUUID",
                                         "ZWUuid", "zwUuid", "uuid", "UUID", NULL };
    char *buf = read_file(path);
    if (!buf) return;
    out->files++;
    const char *p = buf;
    for (;;) {
        const char *a = strstr(p, "<device>");
        if (!a) break;
        const char *b = strstr(a + 8, "</device>");
        if (!b) break;
        /* a nested <device> (an endpoint inside its node): the node's own
         * fields are the ones before it */
        const char *nested = strstr(a + 8, "<device>");
        const char *end = nested && nested < b ? nested : b;
        char v[96], name[64], type[48];
        int node = 0;
        if (first_elem(a, end, K_NODE, v, sizeof v)) node = zw_import_node_from_key(v, home_id);
        if (!node) {
            for (const char *const *k = src == SRC_HDRV ? K_HDRV : K_REF; *k && !node; k++)
                if (elem(a, end, *k, v, sizeof v)) node = resolve(out, v, home_id);
        }
        first_elem(a, end, K_NAME, name, sizeof name);
        first_elem(a, end, K_TYPE, type, sizeof type);
        char uuid[48] = "";
        elem(a, end, "uuid", uuid, sizeof uuid);
        if (node && src == SRC_HDRV && uuid[0] && out->nmap < ZW_IMPORT_MAX) {
            snprintf(out->map[out->nmap].uuid, sizeof out->map[0].uuid, "%s", uuid);
            out->map[out->nmap].node = node;
            out->nmap++;
        }
        if (node) {
            add(out, node, name, type, src);
            if (src == SRC_HDRV && uuid[0])     /* FreeToon keys names and plugs by it */
                snprintf(out->e[out->n - 1].uuid, sizeof out->e[0].uuid, "%s", uuid);
            if (src == SRC_HDRV && zw_import_is_meter_type(type) && !out->meter_node) out->meter_node = node;
        }
        p = end == nested ? nested : b + 9;
    }
    free(buf);
}

/* FreeToon's names */
static void read_names(const char *path, const uint8_t *home_id, zw_import_t *out) {
    /* key=value, the key hdrv_zwave's device uuid (as FreeToon saved it
     * with hdrv_zwave), "dev_N", "N" or the own driver's zw-<homeid>-NNN */
    FILE *f = fopen(path, "r");
    if (!f) return;
    out->files++;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *val = eq + 1;
        size_t vl = strlen(val);
        while (vl && (val[vl - 1] == '\n' || val[vl - 1] == '\r')) val[--vl] = 0;
        if (!val[0]) continue;
        int node = resolve(out, line, home_id);     /* stale uuids: no node, ignored */
        if (node) add(out, node, val, "", SRC_NAMES);
    }
    fclose(f);
}

int zw_import_read(const char *dir, const char *names, const uint8_t *home_id, zw_import_t *out) {
    memset(out, 0, sizeof *out);
    if (!dir) dir = ZW_IMPORT_DIR;
    if (!names) names = ZW_IMPORT_NAMES;
    char path[300];
    snprintf(path, sizeof path, "%s/%s", dir, SRC_HDRV);
    read_xml(path, SRC_HDRV, home_id, out);
    snprintf(path, sizeof path, "%s/%s", dir, SRC_PLUG);
    read_xml(path, SRC_PLUG, home_id, out);
    read_names(names, home_id, out);
    return out->n;
}

int zw_import_gas_divider(const char *dir, double *divider, int *type) {
    char path[300];
    snprintf(path, sizeof path, "%s/config_hdrv_p1.xml", dir ? dir : ZW_IMPORT_DIR);
    char *x = read_file(path);
    if (!x) return 0;
    int found = 0;
    /* <device> ... <name>gas.<uuid></name> ... <divider_type>10</divider_type><divider>108.00</divider> ... </device> */
    for (const char *a = x; !found && (a = strstr(a, "<device>")) != NULL; a += 8) {
        const char *b = strstr(a, "</device>");
        if (!b) break;
        char name[96], v[32];
        if (elem(a, b, "name", name, sizeof name) && !strncmp(name, "gas.", 4) &&
            elem(a, b, "divider", v, sizeof v) && atof(v) > 0) {
            *divider = atof(v);
            *type = elem(a, b, "divider_type", v, sizeof v) ? atoi(v) : 0;
            found = 1;
        }
    }
    free(x);
    return found;
}

static int is_default_name(const zw_node_t *nd) {
    char def[32];
    snprintf(def, sizeof def, "Z-Wave Node %u", nd->node_id);
    return !nd->name[0] || !strcmp(nd->name, def);
}

int zw_import_apply(const zw_import_t *imp, zw_controller_t *ctrl) {
    int changed = 0;
    for (int node = 1; node <= ZW_MAX_NODES; node++) {
        zw_node_t *nd = &ctrl->nodes[node];
        if (!nd->present) continue;
        /* hdrv_zwave's device uuid becomes the node's uuid: FreeToon's
         * names file, the plug loggers in config_hcb_rrd.xml and the web
         * app know the device by it, so they keep matching */
        if (!strncmp(nd->uuid, "zw-", 3) || !nd->uuid[0]) {
            for (int i = 0; i < imp->n; i++) {
                if (imp->e[i].node == node && imp->e[i].uuid[0]) {
                    snprintf(nd->uuid, sizeof nd->uuid, "%.39s", imp->e[i].uuid);
                    fprintf(stderr, "[zw] import: node %d keeps hdrv_zwave's uuid %s\n", node, nd->uuid);
                    changed++;
                    break;
                }
            }
        }
        if (!is_default_name(nd)) continue;     /* a name set in the driver itself is kept */
        const zw_import_entry_t *best = NULL;
        for (int i = 0; i < imp->n; i++) {
            const zw_import_entry_t *e = &imp->e[i];
            if (e->node != node || !e->name[0]) continue;
            if (!best || prio(e->source) > prio(best->source)) best = e;
        }
        if (best) {
            snprintf(nd->name, sizeof nd->name, "%s", best->name);
            fprintf(stderr, "[zw] import: node %d named \"%s\" (%s)\n", node, nd->name, best->source);
            changed++;
        }
    }
    int m = imp->meter_node;
    if (m && ctrl->nodes[m].present && (!ctrl->meter_node || !ctrl->nodes[ctrl->meter_node].present)) {
        ctrl->meter_node = (uint8_t)m;
        fprintf(stderr, "[zw] import: node %d is the meter adapter (%s)\n", m, SRC_HDRV);
        changed++;
    }
    return changed;
}
