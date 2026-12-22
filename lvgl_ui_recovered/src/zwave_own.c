/*
 * zwave_own.c: zwave.h on FreeToon's own Z-Wave driver (freetoon_zwave/,
 * started with --api, and --driver for the actions), over its local HTTP
 * API on 127.0.0.1:10082 (freetoon_zwave/zwave_api.c):
 *   /nodes  -> the list and the status ({node, uuid, name, generic, ...})
 *   /switch?node=N&on=0|1, /rename?node=N&name=..., /heal, /remove_failed?node=N
 *   /include|/exclude?start=0|1 and /mgmt (state of a running add / remove)
 * The driver knows device classes, not hdrv_zwave's type names and command
 * class lists, so a node's type is named after its class (SWITCH_BINARY,
 * METER, ...) and a switch gets command class "25" (hex: SWITCH_BINARY, the
 * way hdrv_zwave lists it): FreeToon's switch
 * recognition (zwave_is_switch_device) then works as with hdrv_zwave. The
 * node the driver marks as the Eneco meter adapter gets hdrv_zwave's type
 * name for it, HAE_METER_v2, so the adapter screens and the plug check
 * (ma_is_meter_type, ma_zwave_is_plug) treat it as with hdrv_zwave.
 */
#include "zwave_impl.h"
#include "http.h"
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OWN_API "http://127.0.0.1:10082"

static int g_want_list;

static const char * class_name(int generic) {
    switch (generic) {
        case 0x10: return "SWITCH_BINARY";
        case 0x11: return "SWITCH_MULTILEVEL";
        case 0x21: return "SENSOR_MULTILEVEL";
        case 0x31: return "METER";
        case 0x02: return "STATIC_CONTROLLER";
        default:   return "";
    }
}

/* "key": number|null|"string" within [p, end); 1 if found */
static int jfield(const char * p, const char * end, const char * key, char * out, size_t n) {
    char k[40];
    snprintf(k, sizeof k, "\"%s\":", key);
    if (n) out[0] = 0;
    const char * v = strstr(p, k);
    if (!v || v >= end) return 0;
    v += strlen(k);
    size_t o = 0;
    if (*v == '"') {                          /* a JSON string: undo \" and \\ */
        for (v++; v < end && *v && *v != '"' && o + 1 < n; v++) {
            if (*v == '\\' && v[1]) v++;
            out[o++] = *v;
        }
    } else {
        while (v < end && *v && *v != ',' && *v != '}' && o + 1 < n) out[o++] = *v++;
    }
    out[o] = 0;
    return 1;
}

int zwave_own_parse_nodes(const char * json, zwave_node_t * out, int max) {
    int n = 0;
    const char * p = json ? strstr(json, "\"nodes\":[") : NULL;
    if (!p) return -1;
    while (n < max && (p = strchr(p, '{')) != NULL) {
        const char * end = strchr(p, '}');
        if (!end) break;
        zwave_node_t * d = &out[n];
        memset(d, 0, sizeof *d);
        d->state = -1;
        d->power_w = NAN;
        char v[80];
        if (jfield(p, end, "node", v, sizeof v)) d->node_id = atoi(v);
        jfield(p, end, "uuid", d->uuid, sizeof d->uuid);
        jfield(p, end, "name", d->name, sizeof d->name);
        int generic = jfield(p, end, "generic", v, sizeof v) ? atoi(v) : 0;
        snprintf(d->type, sizeof d->type, "%s", class_name(generic));
        if (jfield(p, end, "meter_adapter", v, sizeof v) && atoi(v) == 1)
            snprintf(d->type, sizeof d->type, "HAE_METER_v2");
        if (generic == 0x10 || generic == 0x11) snprintf(d->cc, sizeof d->cc, "25");
        if (jfield(p, end, "state", v, sizeof v)) d->state = atoi(v) < 0 ? -1 : atoi(v) ? 1 : 0;
        if (jfield(p, end, "power_w", v, sizeof v) && strcmp(v, "null") != 0) d->power_w = (float)atof(v);
        if (jfield(p, end, "has_meter", v, sizeof v)) d->has_meter = atoi(v);
        if (d->uuid[0] && d->node_id > 0) n++;
        p = end + 1;
    }
    return n;
}

static int get(const char * path, char * out, size_t n) {
    char url[256];
    snprintf(url, sizeof url, OWN_API "%s", path);
    return http_fetch_to(url, out, n, 3);
}

/* Called from the UI thread (device screens, the device list), from zwave_poll's worker thread and
 * from this file's own threads: the body buffer is static (too big for a worker's stack), so one
 * call at a time, as zwave_eneco.c's read_status. */
int zwave_own_read_status(zwave_node_t * out, int max) {
    static char body[32768];
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mtx);
    int n = get("/nodes", body, sizeof body) != 0 ? -1 : zwave_own_parse_nodes(body, out, max);
    pthread_mutex_unlock(&mtx);
    return n;
}

int zwave_own_request_list(void) { g_want_list = 1; return 0; }

int zwave_own_poll_list(zwave_node_t * out, int max, int * n) {
    if (n) *n = 0;
    if (!g_want_list) return 0;
    g_want_list = 0;
    int k = zwave_own_read_status(out, max);
    if (k < 0) return 0;
    if (n) *n = k;
    return 1;
}

static int ok_answer(const char * path) {
    char body[256];
    return get(path, body, sizeof body) == 0 && strstr(body, "\"ok\":1") ? 0 : -1;
}

int zwave_own_switch(const char * uuid, int node_id, int on) {
    (void)uuid;
    char path[64];
    snprintf(path, sizeof path, "/switch?node=%d&on=%d", node_id, on ? 1 : 0);
    return ok_answer(path);
}

/* A node's number from its uuid, through the driver's node list. The uuid
 * is the driver's own "zw-<homeid>-NNN", or, for a device taken over from
 * hdrv_zwave (freetoon_zwave --import), hdrv_zwave's random device uuid,
 * which FreeToon's names file and the plug loggers know it by; so the
 * number cannot be read from the uuid itself. 0 = not found. */
static int node_of(const char * uuid) {
    if (!uuid || !uuid[0]) return 0;
    static zwave_node_t st[ZWAVE_NODE_MAX];
    int n = zwave_own_read_status(st, ZWAVE_NODE_MAX);
    for (int i = 0; i < n; i++)
        if (!strcmp(st[i].uuid, uuid)) return st[i].node_id;
    return 0;
}

int zwave_own_rename(const char * uuid, const char * name) {
    int node = node_of(uuid);
    if (node <= 0 || !name) return -1;
    char path[256], enc[200];
    size_t o = 0;
    for (const unsigned char * s = (const unsigned char *)name; *s && o + 4 < sizeof enc; s++) {
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') ||
            *s == '-' || *s == '_' || *s == '.')
            enc[o++] = (char)*s;
        else
            o += (size_t)snprintf(enc + o, sizeof enc - o, "%%%02X", *s);
    }
    enc[o] = 0;
    snprintf(path, sizeof path, "/rename?node=%d&name=%s", node, enc);
    return ok_answer(path);
}

int zwave_own_heal(void) { return ok_answer("/heal"); }

/* The driver's connection test of a node (node 0: the meter adapter): up to ten NOPs, which
 * blocks the driver's answer up to about a minute, so the timeout is long and this runs on a
 * worker thread. 0 = a result in *health (0..10), -1 = no answer or not possible now. */
int zwave_own_health(int node, int * health, int * sent, long * avg_ms) {
    char url[256], body[256], v[32];
    if (node > 0) snprintf(url, sizeof url, OWN_API "/health?node=%d", node);
    else snprintf(url, sizeof url, OWN_API "/health");
    if (http_fetch_to(url, body, sizeof body, 90) != 0 || !strstr(body, "\"ok\":1")) return -1;
    const char * end = body + strlen(body);
    if (!jfield(body, end, "health", v, sizeof v)) return -1;
    *health = atoi(v);
    if (sent)   *sent   = jfield(body, end, "sent", v, sizeof v) ? atoi(v) : 0;
    if (avg_ms) *avg_ms = jfield(body, end, "avg_ms", v, sizeof v) ? atol(v) : -1;
    return 0;
}

/* remove a node that is gone: the driver checks with the chip and may need
 * ~40 s (a NOP that is not answered, then the chip's removal), so not on
 * the UI thread; the screens check the device list afterwards */
static void * remove_thread(void * arg) {
    int node = (int)(intptr_t)arg;
    char url[96], body[256];
    snprintf(url, sizeof url, OWN_API "/remove_failed?node=%d", node);
    int rc = http_fetch_to(url, body, sizeof body, 60);
    fprintf(stderr, "[zwave] remove node %d (own driver): %s\n", node,
            rc != 0 ? "no answer" : strstr(body, "\"ok\":1") ? "removed" :
            strstr(body, "alive") ? "it still answers, not removed" : "not removed");
    return NULL;
}

int zwave_own_remove_device(const char * uuid) {
    int node = node_of(uuid);
    if (node <= 0) return -1;
    pthread_t t;
    if (pthread_create(&t, NULL, remove_thread, (void *)(intptr_t)node) != 0) return -1;
    pthread_detach(t);
    return 0;
}

/* ---- add / remove ---------------------------------------------------------- */

static int g_mgmt_include = -1;     /* the running / last operation: 1 add, 0 remove */

int zwave_own_mgmt(int include, int start) {
    char path[48];
    snprintf(path, sizeof path, "/%s?start=%d", include ? "include" : "exclude", start ? 1 : 0);
    if (start) g_mgmt_include = include ? 1 : 0;
    return ok_answer(path);
}

int zwave_own_parse_mgmt(const char * json, char * mode, size_t mn, char * result, size_t rn, int * node) {
    if (!json || !strstr(json, "\"mode\":")) return -1;
    const char * end = json + strlen(json);
    char v[16];
    jfield(json, end, "mode", mode, mn);
    jfield(json, end, "result", result, rn);
    *node = jfield(json, end, "node", v, sizeof v) ? atoi(v) : 0;
    return 0;
}

int zwave_own_mgmt_result(char * status, size_t sn, char * uuid, size_t un, char * type, size_t tn) {
    char body[256], mode[16], result[16];
    int node = 0;
    if (sn) status[0] = 0;
    if (un) uuid[0] = 0;
    if (tn) type[0] = 0;
    if (get("/mgmt", body, sizeof body) != 0 ||
        zwave_own_parse_mgmt(body, mode, sizeof mode, result, sizeof result, &node) != 0) return -1;
    if (strcmp(mode, "none") != 0 || !strcmp(result, "busy")) return 0;     /* still running */
    if (!strcmp(result, "ok"))
        snprintf(status, sn, "%s", g_mgmt_include ? "added" : "deleted");
    else
        snprintf(status, sn, "%s", !strcmp(result, "timeout") ? "timeout" : "failed");
    if (node > 0) {
        /* the node's uuid and type from the node list; a removed node is no
         * longer there: its uuid is the driver's scheme, zw-<homeid>-NNN */
        static zwave_node_t st[ZWAVE_NODE_MAX];
        int n = zwave_own_read_status(st, ZWAVE_NODE_MAX);
        for (int i = 0; i < n; i++) {
            if (st[i].node_id == node) {
                snprintf(uuid, un, "%s", st[i].uuid);
                snprintf(type, tn, "%s", st[i].type);
            }
        }
        if (!uuid[0]) {
            /* a zw-<homeid>-NNN to copy the HomeID from; 11 = "zw-" + 8 hex digits, so an
             * imported hdrv_zwave uuid (other dash positions) is skipped */
            for (int i = 0; i < n && !uuid[0]; i++) {
                const char * dash = strrchr(st[i].uuid, '-');
                if (!strncmp(st[i].uuid, "zw-", 3) && dash && dash - st[i].uuid == 11)
                    snprintf(uuid, un, "%.*s-%03d", (int)(dash - st[i].uuid), st[i].uuid, node);
            }
        }
    }
    return 1;
}
