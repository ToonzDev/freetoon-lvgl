/*
 * zwave_eneco.c: zwave.h on Eneco's hdrv_zwave.
 *   device list  BoxTalk GetDevices (boxtalk.c), answer in zwave_response_buf
 *   status       HTTP hdrv_zwave?action=getDevices.json (this Toon's own)
 *   actions      boxtalk_zwave_basic_set / _set_name / _heal (boxtalk.c)
 */
#include "zwave_impl.h"
#include "boxtalk.h"
#include "stats.h"
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int zwave_eneco_request_list(void) { return boxtalk_zwave_get_devices(); }
int zwave_eneco_switch(const char * uuid, int node_id, int on) { return boxtalk_zwave_basic_set(uuid, node_id, on ? 1 : 0); }
int zwave_eneco_rename(const char * uuid, const char * name) { return boxtalk_zwave_set_name(uuid, name); }
int zwave_eneco_heal(void) { return boxtalk_zwave_heal(); }

int zwave_eneco_remove_device(const char * uuid) {
    if (!uuid || !*uuid) return -1;
    for (const char * s = uuid; *s; s++)          /* goes into XML as is */
        if (!(isalnum((unsigned char)*s) || *s == '-' || *s == ':' || *s == '_' || *s == '.')) return -1;
    char xml[1024];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"%d-marm\">"
        "<u:RemoveDevice xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "<uuid>%s</uuid></u:RemoveDevice></action>",
        boxtalk_our_uuid(), boxtalk_zwave_uuid(), getpid(), uuid);
    return boxtalk_send_raw_xml(xml);
}

static void node_init(zwave_node_t * d) {
    memset(d, 0, sizeof *d);
    d->state = -1;
    d->power_w = NAN;
}

/* ---- GetDevices (XML) --------------------------------------------------- */

static int xml_elem(const char * src, const char * end, const char * key, char * out, size_t outsz) {
    char open[48], close[48];
    snprintf(open, sizeof open, "<%s>", key);
    snprintf(close, sizeof close, "</%s>", key);
    if (outsz) out[0] = 0;
    const char * p = strstr(src, open);
    if (!p || p >= end) return 0;
    p += strlen(open);
    const char * q = strstr(p, close);
    if (!q || q > end) return 0;
    size_t n = (size_t)(q - p);
    if (n >= outsz) n = outsz - 1;
    memcpy(out, p, n);
    out[n] = 0;
    return 1;
}

static int parse_list_xml(const char * buf, zwave_node_t * out, int max) {
    const char * ds = strstr(buf, "<devices>");
    const char * de = strstr(buf, "</devices>");
    if (!ds || !de) return -1;
    ds += strlen("<devices>");
    int n = 0;
    for (const char * scan = ds; n < max; ) {
        const char * d0 = strstr(scan, "<device>");
        if (!d0 || d0 >= de) break;
        const char * d1 = strstr(d0, "</device>");
        if (!d1 || d1 > de) break;
        d0 += strlen("<device>");
        scan = d1 + strlen("</device>");

        zwave_node_t * d = &out[n];
        node_init(d);
        xml_elem(d0, d1, "uuid", d->uuid, sizeof d->uuid);
        if (!xml_elem(d0, d1, "name", d->name, sizeof d->name) || !d->name[0])
            if (!xml_elem(d0, d1, "deviceName", d->name, sizeof d->name) || !d->name[0])
                xml_elem(d0, d1, "devicename", d->name, sizeof d->name);
        xml_elem(d0, d1, "type", d->type, sizeof d->type);
        char tmp[64];
        if (xml_elem(d0, d1, "nodeId", tmp, sizeof tmp) && tmp[0]) d->node_id = atoi(tmp);
        else if (xml_elem(d0, d1, "internalAddress", tmp, sizeof tmp)) d->node_id = atoi(tmp);
        if (!xml_elem(d0, d1, "ccList", d->cc, sizeof d->cc) &&
            !xml_elem(d0, d1, "cclist", d->cc, sizeof d->cc) &&
            !xml_elem(d0, d1, "supportedCC", d->cc, sizeof d->cc) &&
            !xml_elem(d0, d1, "supportedCommandClasses", d->cc, sizeof d->cc))
            xml_elem(d0, d1, "classes", d->cc, sizeof d->cc);
        /* NOTE: not <state>: in hdrv_zwave's GetDevices that is the node's
         * reachability, not the switch */
        if ((xml_elem(d0, d1, "TargetStatus", tmp, sizeof tmp) && tmp[0]) ||
            (xml_elem(d0, d1, "targetStatus", tmp, sizeof tmp) && tmp[0]) ||
            (xml_elem(d0, d1, "CurrentState", tmp, sizeof tmp) && tmp[0]) ||
            (xml_elem(d0, d1, "currentState", tmp, sizeof tmp) && tmp[0]))
            d->state = atoi(tmp);
        if (d->uuid[0]) n++;
    }
    return n;
}

int zwave_eneco_poll_list(zwave_node_t * out, int max, int * n) {
    if (n) *n = 0;
    if (!zwave_response_ready) return 0;
    int k = parse_list_xml(zwave_response_buf, out, max);
    zwave_response_ready = 0;
    if (k < 0) return 0;        /* no <devices> block: not a list */
    if (n) *n = k;
    return 1;
}

/* ---- getDevices.json ---------------------------------------------------- */

/* "key": "value" or "key": value, within [p, end) */
static int json_val(const char * p, const char * end, const char * key, char * out, size_t outsz) {
    char k[48];
    snprintf(k, sizeof k, "\"%s\":", key);
    if (outsz) out[0] = 0;
    const char * v = strstr(p, k);
    if (!v || v >= end) return 0;
    v += strlen(k);
    while (*v == ' ' || *v == '"') v++;
    size_t len = strcspn(v, "\",\r\n}");
    if (len >= outsz) len = outsz - 1;
    memcpy(out, v, len);
    out[len] = 0;
    return 1;
}

static int parse_status_json(const char * body, zwave_node_t * out, int max) {
    int n = 0;
    const char * p = body;
    while (n < max && (p = strstr(p, "\"dev_"))) {
        const char * next = strstr(p + 5, "\"dev_");
        const char * dend = next ? next : p + strlen(p);
        /* real nodes only ("dev_4"), not endpoints ("dev_4.1": a meter
         * adapter has one per meter) or "dev_settings_device" */
        const char * k = p + 5;
        int numeric = (*k >= '0' && *k <= '9');
        while (numeric && *k && *k != '"') { if (*k < '0' || *k > '9') numeric = 0; k++; }
        if (!numeric) { p = next ? next : dend; continue; }

        zwave_node_t * d = &out[n];
        node_init(d);
        char tmp[64];
        json_val(p, dend, "uuid", d->uuid, sizeof d->uuid);
        if (!json_val(p, dend, "DeviceName", d->name, sizeof d->name))
            json_val(p, dend, "name", d->name, sizeof d->name);
        json_val(p, dend, "type", d->type, sizeof d->type);
        if (json_val(p, dend, "internalAddress", tmp, sizeof tmp)) d->node_id = atoi(tmp);
        if (!json_val(p, dend, "ccList", d->cc, sizeof d->cc))
            json_val(p, dend, "supportedCC", d->cc, sizeof d->cc);
        if ((json_val(p, dend, "TargetStatus", tmp, sizeof tmp) || json_val(p, dend, "CurrentState", tmp, sizeof tmp)) &&
            (tmp[0] == '0' || tmp[0] == '1'))
            d->state = tmp[0] == '1';
        d->has_meter = (strstr(p, "\"CurrentElectricityQuantity\"") && strstr(p, "\"CurrentElectricityQuantity\"") < dend) ||
                       (strstr(p, "\"CurrentElectricityFlow\"") && strstr(p, "\"CurrentElectricityFlow\"") < dend);
        if (json_val(p, dend, "CurrentElectricityFlow", tmp, sizeof tmp) &&
            strncmp(tmp, "NaN", 3) != 0 && strncmp(tmp, "null", 4) != 0 && tmp[0])
            d->power_w = (float)atof(tmp);
        if (d->uuid[0]) n++;
        p = next ? next : dend;
    }
    return n;
}

static int read_status(int master, zwave_node_t * out, int max) {
    static char body[64 * 1024];
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mtx);
    int n = -1;
    int rc = master ? stats_http_get("hdrv_zwave?action=getDevices.json", body, sizeof body)
                    : stats_http_get_local("hdrv_zwave?action=getDevices.json", body, sizeof body);
    if (rc == 0) n = parse_status_json(body, out, max);
    pthread_mutex_unlock(&mtx);
    return n;
}
int zwave_eneco_read_status(zwave_node_t * out, int max)        { return read_status(0, out, max); }
int zwave_eneco_read_status_master(zwave_node_t * out, int max) { return read_status(1, out, max); }
