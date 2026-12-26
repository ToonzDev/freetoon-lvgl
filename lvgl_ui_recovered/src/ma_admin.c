/*
 * Meter-adapter management — see ma_admin.h for the protocol summary.
 * Source of truth: stock qt-gui apps/eMetersSettings (EMetersSettingsApp.qml,
 * AddDeviceScreen.qml, RemoveDeviceScreen.qml, ManualConfigurationScreen.qml)
 * and qb/utils/ZWaveUtils.qml; dataset shapes checked on a real Toon 2.
 */
#include "ma_admin.h"
#include "boxtalk.h"
#include "meteradapter.h"
#include "stats.h"
#include "zwave.h"
#include "zwave_impl.h"   /* zwave_own_health */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;

static ma_info_t     g_info;
static ma_admin_t    g_admin;
static ma_sensconf_t g_sens;
static ma_caps_t     g_caps;
static char          g_caps_want[48];
static int           g_set_seq, g_set_ok;
static int           g_mc_seq, g_mc_ok;  /* SetMeterConfiguration replies */
static char          g_admin_rid[32];   /* requestid of the pending admin call */
static int           g_rid_n;
static void parse_health_reply(const char * xml);   /* meter adapter connection test, below */

/* ---------------------------------------------------------------- helpers */

static void p1_uuid(char * out, size_t sz) {
    snprintf(out, sz, "%s:hdrv_p1", boxtalk_dev_base());
}

int ma_is_p1_uuid(const char * uuid) {
    char u[96]; p1_uuid(u, sizeof u);
    return uuid && strcmp(uuid, u) == 0;
}

/* uuids and sensor names go into XML/requests verbatim: allow only a safe set */
static int safe_token(const char * s) {
    if (!s || !*s) return 0;
    for (; *s; s++)
        if (!(isalnum((unsigned char)*s) || *s == '-' || *s == ':' || *s == '_' || *s == '.')) return 0;
    return 1;
}

/* Text of the first <tag>...</tag> within [p, end) (end NULL = to NUL). */
static int elem(const char * p, const char * end, const char * tag, char * out, size_t sz) {
    char o[48], c[48];
    snprintf(o, sizeof o, "<%s>", tag);
    snprintf(c, sizeof c, "</%s>", tag);
    const char * a = strstr(p, o);
    if (!a || (end && a >= end)) return 0;
    a += strlen(o);
    const char * b = strstr(a, c);
    if (!b || (end && b > end)) return 0;
    size_t n = (size_t)(b - a);
    if (n >= sz) n = sz - 1;
    memcpy(out, a, n);
    out[n] = 0;
    return 1;
}

/* In-place minimal XML unescape. */
static void unescape(char * s) {
    static const struct { const char * e; char c; } m[] = {
        { "&quot;", '"' }, { "&apos;", '\'' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&amp;", '&' } };
    char * w = s;
    for (char * r = s; *r; ) {
        int hit = 0;
        if (*r == '&')
            for (size_t i = 0; i < sizeof m / sizeof m[0]; i++) {
                size_t l = strlen(m[i].e);
                if (!strncmp(r, m[i].e, l)) { *w++ = m[i].c; r += l; hit = 1; break; }
            }
        if (!hit) *w++ = *r++;
    }
    *w = 0;
}

/* "key":"value" from a flat JSON text. */
static int json_str(const char * js, const char * key, char * out, size_t sz) {
    char k[48]; snprintf(k, sizeof k, "\"%s\"", key);
    const char * p = strstr(js, k);
    if (!p) return 0;
    p += strlen(k);
    while (*p == ' ' || *p == ':') p++;
    if (*p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < sz) out[n++] = *p++;
    out[n] = 0;
    return 1;
}

/* Raw JSON value of "key" (object/array/number), for echoing keyGrant keys. */
static int json_raw(const char * js, const char * key, char * out, size_t sz) {
    char k[48]; snprintf(k, sizeof k, "\"%s\"", key);
    const char * p = strstr(js, k);
    if (!p) return 0;
    p += strlen(k);
    while (*p == ' ' || *p == ':') p++;
    const char * s = p;
    if (*p == '[' || *p == '{') {
        int depth = 0;
        for (; *p; p++) {
            if (*p == '[' || *p == '{') depth++;
            else if ((*p == ']' || *p == '}') && --depth == 0) { p++; break; }
        }
    } else {
        while (*p && *p != ',' && *p != '}') p++;
    }
    size_t n = (size_t)(p - s);
    if (n == 0 || n >= sz) return 0;
    memcpy(out, s, n);
    out[n] = 0;
    return 1;
}

/* A specific1 call to hdrv_p1, which owns the meter adapter on the stock software. tag
 * goes into the requestid ("<pid>-<tag>"); replies are matched by their response name. */
static int send_p1(const char * verb, const char * inner, const char * tag) {
    /* with FreeToon's own Z-Wave driver hdrv_p1 has no adapter to talk to
     * (on ReToon it does not run at all) */
    if (zwave_own_driver()) return -1;
    char dst[96]; p1_uuid(dst, sizeof dst);
    static char xml[4096];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"%d-%s\">"
        "<u:%s xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">%s</u:%s></action>",
        boxtalk_our_uuid(), dst, getpid(), tag, verb, inner ? inner : "", verb);
    return boxtalk_send_raw_xml(xml);
}

/* Administration-service call on hdrv_zwave; remembers its requestid so only
 * the reply to the latest call counts. Caller holds g_mtx. */
static int send_admin_locked(const char * verb, const char * inner) {
    snprintf(g_admin_rid, sizeof g_admin_rid, "%d-ma%d", (int)getpid(), ++g_rid_n);
    char xml[2048];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Administration\" requestid=\"%s\">"
        "<u:%s xmlns:u=\"urn:hcb-hae-com:service:Administration:1\">%s</u:%s></action>",
        boxtalk_our_uuid(), boxtalk_zwave_uuid(), g_admin_rid, verb, inner, verb);
    return boxtalk_send_raw_xml(xml);
}

/* ------------------------------------- FreeToon's own Z-Wave driver */
/* Without hdrv_p1 the meter selection goes to freetoon_zwave's /ma_config
 * (meteradapter_own.c): the adapter's model gives the capabilities, a set
 * is written and read back by the driver. Each call runs in a worker
 * thread (a set with read-back takes seconds) and lands in the same state
 * hdrv_p1's replies fill, so the screen's flow is the stock one. */
enum { OWN_GET_CONF = 1, OWN_GET_CAPS, OWN_SET_SENS, OWN_SET_METER };
typedef struct { int kind; char query[320]; char uuid[48]; } own_job_t;
static pthread_mutex_t g_own_mtx = PTHREAD_MUTEX_INITIALIZER;   /* one request at a time */

static void * own_job(void * arg) {
    own_job_t * j = arg;
    own_ma_t ma;
    memset(&ma, 0, sizeof ma);
    pthread_mutex_lock(&g_own_mtx);
    int rc = meteradapter_own_ma(j->query[0] ? j->query : NULL, &ma, j->kind >= OWN_SET_SENS ? 45 : 15);
    pthread_mutex_unlock(&g_own_mtx);
    int ok = rc == 0 && (j->kind < OWN_SET_SENS || ma.ok == 1);
    pthread_mutex_lock(&g_mtx);
    if (rc == 0 && (j->kind == OWN_GET_CONF || j->kind == OWN_SET_SENS)) {
        ma_sensconf_t n; memset(&n, 0, sizeof n);
        n.n = 1;
        snprintf(n.dev[0].uuid, sizeof n.dev[0].uuid, "%s", j->uuid);
        for (int i = 0; i < ma.nsens && i < MA_MAX_SENS; i++)
            snprintf(n.dev[0].sensor[n.dev[0].n++], sizeof n.dev[0].sensor[0], "%s", ma.sens[i]);
        n.seq = g_sens.seq + 1;
        g_sens = n;
    }
    if (rc == 0 && j->kind == OWN_GET_CAPS) {
        ma_caps_t n; memset(&n, 0, sizeof n);
        snprintf(n.uuid, sizeof n.uuid, "%s", j->uuid);
        for (int i = 0; i < ma.ncaps && i < MA_MAX_CAPS; i++)
            snprintf(n.cap[n.n++], sizeof n.cap[0], "%s", ma.caps[i]);
        n.seq = g_caps.seq + 1;          /* n = 0: model not known, the screen stays read-only */
        g_caps = n;
    }
    if (j->kind == OWN_SET_SENS) { g_set_ok = ok; g_set_seq++; }
    if (j->kind == OWN_SET_METER) { g_mc_ok = ok; g_mc_seq++; }
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] own driver /ma_config%s%s: %s%s%s\n", j->query[0] ? "?" : "", j->query,
            rc ? "no answer" : ok ? "ok" : "FAILED", ma.err[0] && rc == 0 ? " - " : "", rc == 0 ? ma.err : "");
    free(j);
    return NULL;
}

static int own_start(int kind, const char * query, const char * uuid) {
    own_job_t * j = calloc(1, sizeof *j);
    if (!j) return -1;
    j->kind = kind;
    snprintf(j->query, sizeof j->query, "%s", query ? query : "");
    snprintf(j->uuid, sizeof j->uuid, "%s", uuid ? uuid : "");
    pthread_t t;
    if (pthread_create(&t, NULL, own_job, j) != 0) { free(j); return -1; }
    pthread_detach(t);
    return 0;
}

/* the own driver's (only) meter adapter, from the status list */
static void own_adapter_uuid(char * out, size_t n) {
    pthread_mutex_lock(&g_mtx);
    snprintf(out, n, "%s", g_info.n > 0 ? g_info.dev[0].uuid : "");
    pthread_mutex_unlock(&g_mtx);
}

/* ------------------------------------------------------------ subscribe */

void ma_subscribe(void) {
    if (zwave_own_driver()) return;        /* the status comes from meteradapter_own.c */
    char dst[96]; p1_uuid(dst, sizeof dst);
    char xml[1024];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\">"
        "<u:UpdateDataSetSubscription xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "<updateAction>add</updateAction><dataSet>usageDevicesInfo</dataSet>"
        "<autoExpire>0</autoExpire><supportsNaN>1</supportsNaN><supportsPartial>0</supportsPartial>"
        "<requestFullSet>1</requestFullSet></u:UpdateDataSetSubscription></action>",
        boxtalk_our_uuid(), dst);
    boxtalk_send_raw_xml(xml);
}

/* ------------------------------------------------------------- parsers */

static void parse_usage_devices(const char * xml) {
    const char * root = strstr(xml, "<usageDevicesInfo>");
    if (!root) return;
    ma_info_t n; memset(&n, 0, sizeof n);
    const char * p = root, * last_end = root;
    while (n.n < MA_MAX_DEV) {
        const char * a = strstr(p, "<usageDeviceInfo>");
        if (!a) break;
        const char * b = strstr(a, "</usageDeviceInfo>");
        if (!b) break;
        ma_dev_t * d = &n.dev[n.n];
        char v[64];
        elem(a, b, "deviceUuid", d->uuid, sizeof d->uuid);
        elem(a, b, "deviceIdentifier", d->ident, sizeof d->ident);
        elem(a, b, "statusString", d->status_str, sizeof d->status_str);
        unescape(d->ident); unescape(d->status_str);
        if (elem(a, b, "deviceStatus", v, sizeof v)) d->dev_status = atoi(v);
        const char * u = a;
        while (d->n_usage < MA_MAX_USAGE) {
            const char * ua = strstr(u, "<usage>");
            if (!ua || ua >= b) break;
            const char * ub = strstr(ua, "</usage>");
            if (!ub || ub > b) break;
            ma_usage_t * us = &d->usage[d->n_usage];
            us->meter_type = us->divider_type = -1;
            us->divider = -1;
            elem(ua, ub, "type", us->type, sizeof us->type);
            if (elem(ua, ub, "measureType", v, sizeof v)) us->measure = atoi(v);
            if (elem(ua, ub, "status", v, sizeof v)) us->status = atoi(v);
            if (elem(ua, ub, "meterType", v, sizeof v) && v[0])   us->meter_type = atoi(v);
            if (elem(ua, ub, "dividerType", v, sizeof v) && v[0]) us->divider_type = atoi(v);
            if (elem(ua, ub, "divider", v, sizeof v) && v[0])     us->divider = atof(v);
            if (us->type[0]) d->n_usage++;
            u = ub + 8;
        }
        if (d->uuid[0]) n.n++;
        p = last_end = b + 18;
    }
    if (elem(last_end, NULL, "statusString", n.status_str, sizeof n.status_str))
        unescape(n.status_str);
    pthread_mutex_lock(&g_mtx);
    n.seq = g_info.seq + 1;
    g_info = n;
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] usageDevicesInfo: %d adapter(s), '%s'\n", n.n, n.status_str);
}

/* Iterate <device>...</device> blocks (not <devices>). */
static const char * next_device(const char * p, const char ** end) {
    for (;;) {
        const char * a = strstr(p, "<device>");
        if (!a) return NULL;
        const char * b = strstr(a, "</device>");
        if (!b) return NULL;
        *end = b;
        return a;
    }
}

static void parse_sensor_config(const char * xml) {
    ma_sensconf_t n; memset(&n, 0, sizeof n);
    const char * p = xml, * a, * b;
    while (n.n < MA_MAX_DEV && (a = next_device(p, &b))) {
        ma_sens_t * d = &n.dev[n.n];
        elem(a, b, "deviceUuid", d->uuid, sizeof d->uuid);
        const char * s = a;
        while (d->n < MA_MAX_SENS) {
            const char * sa = strstr(s, "<sensor>");
            if (!sa || sa >= b) break;
            if (!elem(sa, b, "sensor", d->sensor[d->n], sizeof d->sensor[0])) break;
            d->n++;
            s = sa + 8;
        }
        if (d->uuid[0]) n.n++;
        p = b + 9;
    }
    pthread_mutex_lock(&g_mtx);
    n.seq = g_sens.seq + 1;
    g_sens = n;
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] sensor configuration: %d adapter(s)\n", n.n);
}

static void parse_caps(const char * xml) {
    ma_caps_t n; memset(&n, 0, sizeof n);
    pthread_mutex_lock(&g_mtx);
    snprintf(n.uuid, sizeof n.uuid, "%s", g_caps_want);
    pthread_mutex_unlock(&g_mtx);
    const char * p = xml, * a, * b;
    while ((a = next_device(p, &b))) {
        char u[48] = "";
        elem(a, b, "deviceUuid", u, sizeof u);
        if (!n.uuid[0] || !strcmp(u, n.uuid)) {
            const char * s = a;
            while (n.n < MA_MAX_CAPS) {
                const char * ca = strstr(s, "<capability>");
                if (!ca || ca >= b) break;
                if (!elem(ca, b, "capability", n.cap[n.n], sizeof n.cap[0])) break;
                n.n++;
                s = ca + 12;
            }
            break;
        }
        p = b + 9;
    }
    pthread_mutex_lock(&g_mtx);
    n.seq = g_caps.seq + 1;
    g_caps = n;
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] capabilities for %s: %d\n", n.uuid, n.n);
}

/* Include/Exclude reply: <pb> holds JSON {status, devType, uuid, ...}. */
static void parse_admin_reply(const char * xml, int is_include) {
    char rid[48] = "";
    const char * r = strstr(xml, "requestid=\"");
    if (r) { r += 11; size_t n = strcspn(r, "\""); if (n < sizeof rid) { memcpy(rid, r, n); rid[n] = 0; } }

    static char js[4096];
    if (!elem(xml, NULL, "pb", js, sizeof js)) snprintf(js, sizeof js, "%s", xml);
    unescape(js);
    char status[24] = "", typ[48] = "", uuid[48] = "";
    json_str(js, "status", status, sizeof status);
    json_str(js, "devType", typ, sizeof typ);
    json_str(js, "uuid", uuid, sizeof uuid);

    pthread_mutex_lock(&g_mtx);
    if (strcmp(rid, g_admin_rid) != 0) {          /* reply to a superseded call (e.g. stop) */
        pthread_mutex_unlock(&g_mtx);
        fprintf(stderr, "[ma] ignoring stale admin reply %s status=%s\n", rid, status);
        return;
    }
    if (is_include && !strcmp(status, "keyGrant")) {
        /* S2: grant every requested key, as the stock UI does. */
        char keys[512] = "[]", inner[768];
        json_raw(js, "keys", keys, sizeof keys);
        snprintf(inner, sizeof inner,
                 "<event>keyGrant</event><accept>1</accept><keys>%s</keys><csa>0</csa>", keys);
        send_admin_locked("IncludeDevice", inner);
        pthread_mutex_unlock(&g_mtx);
        fprintf(stderr, "[ma] include: keyGrant -> accepted keys %s\n", keys);
        return;
    }
    if (is_include && !strcmp(status, "ssaAuth")) {
        /* S2 PIN entry: not supported, decline so the driver ends the attempt. */
        g_admin.ssa_declined = 1;
        send_admin_locked("IncludeDevice",
            "<event>ssaAuth</event><eventTimeout>60</eventTimeout><accept>0</accept><dskUserInput></dskUserInput>");
        pthread_mutex_unlock(&g_mtx);
        fprintf(stderr, "[ma] include: ssaAuth requested -> declined\n");
        return;
    }
    g_admin.busy = 0;
    snprintf(g_admin.status, sizeof g_admin.status, "%s", status[0] ? status : "failed");
    snprintf(g_admin.dev_type, sizeof g_admin.dev_type, "%s", typ);
    snprintf(g_admin.uuid, sizeof g_admin.uuid, "%s", uuid);
    g_admin.seq++;
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] %s result: status=%s devType=%s uuid=%s\n",
            is_include ? "include" : "exclude", status, typ, uuid);
}

void ma_handle_action(const char * xml) {
    if (strstr(xml, "usageDevicesInfo") && strstr(xml, "UpdateDataSet")) {
        /* own driver: hdrv_p1 (if it runs at all) no longer reads the
         * adapter; its stale list must not replace the driver's */
        if (!zwave_own_driver()) parse_usage_devices(xml);
        return;
    }
    if (!strstr(xml, "class=\"response\"")) return;
    if      (strstr(xml, "IncludeDeviceResponse"))          parse_admin_reply(xml, 1);
    else if (strstr(xml, "ExcludeDeviceResponse"))          parse_admin_reply(xml, 0);
    else if (strstr(xml, "testNodeHealthResponse"))         parse_health_reply(xml);
    else if (strstr(xml, "GetSensorConfigurationResponse")) parse_sensor_config(xml);
    else if (strstr(xml, "GetMeasureCapabilitiesResponse")) parse_caps(xml);
    else if (strstr(xml, "EnableDeviceResponse"))
        fprintf(stderr, "[ma] EnableDevice reply: %.300s\n", xml);   /* <Success>1|0 */
    else if (strstr(xml, "SetSensorConfigurationResponse")) {
        int ok = !strstr(xml, "false") && !strstr(xml, "rror");
        pthread_mutex_lock(&g_mtx);
        g_set_ok = ok; g_set_seq++;
        pthread_mutex_unlock(&g_mtx);
        fprintf(stderr, "[ma] SetSensorConfiguration -> %s: %.300s\n", ok ? "ok" : "FAILED", xml);
    }
    else if (strstr(xml, "SetMeterConfigurationResponse")) {
        int ok = !strstr(xml, "false") && !strstr(xml, "rror");
        pthread_mutex_lock(&g_mtx);
        g_mc_ok = ok; g_mc_seq++;
        pthread_mutex_unlock(&g_mtx);
        fprintf(stderr, "[ma] SetMeterConfiguration -> %s: %.300s\n", ok ? "ok" : "FAILED", xml);
    }
}

/* -------------------------------------------------------------- public */

void ma_get_info(ma_info_t * out)           { pthread_mutex_lock(&g_mtx); *out = g_info;  pthread_mutex_unlock(&g_mtx); }
void ma_own_set_info(const ma_info_t * in) {
    pthread_mutex_lock(&g_mtx);
    ma_info_t n = *in;
    n.seq = g_info.seq;
    if (g_info.seq == 0 || memcmp(&n, &g_info, sizeof n) != 0) {
        n.seq = g_info.seq + 1;
        g_info = n;
    }
    pthread_mutex_unlock(&g_mtx);
}
int ma_has_usage(const char * type) {
    int found = 0;
    pthread_mutex_lock(&g_mtx);
    for (int i = 0; i < g_info.n && !found; i++)
        for (int u = 0; u < g_info.dev[i].n_usage; u++)
            if (!strcmp(g_info.dev[i].usage[u].type, type)) { found = 1; break; }
    pthread_mutex_unlock(&g_mtx);
    return found;
}
#ifdef SIM
static time_t g_sim_admin_t0;   /* sim: no hdrv_zwave, the flow "succeeds" after 3 s */
#endif
void ma_get_admin(ma_admin_t * out) {
#ifdef SIM
    pthread_mutex_lock(&g_mtx);
    if (g_admin.busy && time(NULL) - g_sim_admin_t0 >= 3) {
        g_admin.busy = 0;
        snprintf(g_admin.status, sizeof g_admin.status, g_admin.op == MA_OP_INCLUDE ? "added" : "deleted");
        if (g_admin.op == MA_OP_INCLUDE) {
            snprintf(g_admin.dev_type, sizeof g_admin.dev_type, "HAE_METER_v3");
            snprintf(g_admin.uuid, sizeof g_admin.uuid, "sim-meter-adapter");
        }
        g_admin.seq++;
    }
    pthread_mutex_unlock(&g_mtx);
#endif
    /* the own driver has no reply message: ask it for the outcome while busy
     * (a local request; the screens poll this about once a second) */
    pthread_mutex_lock(&g_mtx);
    int ask = g_admin.busy && zwave_own_driver();
    pthread_mutex_unlock(&g_mtx);
    if (ask) {
        char st[24], uuid[48], typ[48];
        if (zwave_mgmt_result(st, sizeof st, uuid, sizeof uuid, typ, sizeof typ) == 1) {
            pthread_mutex_lock(&g_mtx);
            if (g_admin.busy) {
                g_admin.busy = 0;
                snprintf(g_admin.status, sizeof g_admin.status, "%s", st);
                snprintf(g_admin.dev_type, sizeof g_admin.dev_type, "%s", typ);
                snprintf(g_admin.uuid, sizeof g_admin.uuid, "%s", uuid);
                g_admin.seq++;
            }
            pthread_mutex_unlock(&g_mtx);
            fprintf(stderr, "[ma] own driver result: status=%s type=%s uuid=%s\n", st, typ, uuid);
        }
    }
    pthread_mutex_lock(&g_mtx);
    *out = g_admin;
    pthread_mutex_unlock(&g_mtx);
}
void ma_get_sensor_config(ma_sensconf_t * o){ pthread_mutex_lock(&g_mtx); *o = g_sens;    pthread_mutex_unlock(&g_mtx); }
void ma_get_caps(ma_caps_t * out)           { pthread_mutex_lock(&g_mtx); *out = g_caps;  pthread_mutex_unlock(&g_mtx); }
void ma_get_set_result(int * seq, int * ok) { pthread_mutex_lock(&g_mtx); *seq = g_set_seq; *ok = g_set_ok; pthread_mutex_unlock(&g_mtx); }
void ma_get_meter_result(int * seq, int * ok) { pthread_mutex_lock(&g_mtx); *seq = g_mc_seq; *ok = g_mc_ok; pthread_mutex_unlock(&g_mtx); }

/* Stock eMetersSettings setMeterConfiguration(): the device uuid is an
 * attribute here (unlike SetSensorConfiguration's <deviceUuid> element):
 *   <devices><device uuid="…"><solar><divider>10000</divider>
 *   <dividerType>0</dividerType></solar></device></devices> */
int ma_set_meter_config(const char * dev_uuid, const char * resource,
                        int meter_type, double divider, int divider_type) {
    if (!safe_token(dev_uuid) || !safe_token(resource) || !(divider > 0)) return -1;
#ifdef SIM
    if (sim_ma_set_meter(dev_uuid, resource, meter_type, divider, divider_type)) return 0;
#endif
    if (zwave_own_driver()) {
        /* elec / solar: input 1's divider in the adapter; gas: kept on the
         * Toon by the driver (as hdrv_p1); meter_type is not needed there */
        char q[128];
        snprintf(q, sizeof q, "res=%s&divider=%.10g&type=%d", resource, divider, divider_type);
        fprintf(stderr, "[ma] own driver: meter configuration %s\n", q);
        return own_start(OWN_SET_METER, q, dev_uuid);
    }
    char mt[48] = "";
    if (meter_type >= 0) snprintf(mt, sizeof mt, "<meterType>%d</meterType>", meter_type);
    char inner[512];
    snprintf(inner, sizeof inner,
             "<devices><device uuid=\"%s\"><%s>%s<divider>%.10g</divider>"
             "<dividerType>%d</dividerType></%s></device></devices>",
             dev_uuid, resource, mt, divider, divider_type, resource);
    fprintf(stderr, "[ma] SetMeterConfiguration %s\n", inner);
    return send_p1("SetMeterConfiguration", inner, "masmc");
}

static int admin_start(int op, const char * verb, const char * inner) {
    pthread_mutex_lock(&g_mtx);
    g_admin.op = op;
    g_admin.busy = 1;
    g_admin.ssa_declined = 0;
    g_admin.status[0] = g_admin.dev_type[0] = g_admin.uuid[0] = 0;
#ifdef SIM
    g_sim_admin_t0 = time(NULL);
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] sim: %s started\n", verb);
    return 0;
#endif
    /* FreeToon's own driver: its API instead of hdrv_zwave's Administration
     * service; the outcome is fetched in ma_get_admin() */
    int rc = zwave_own_driver() ? zwave_mgmt(op == MA_OP_INCLUDE, 1) : send_admin_locked(verb, inner);
    if (rc != 0) g_admin.busy = 0;
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] %s %s rc=%d\n", verb, inner, rc);
    return rc;
}

static int admin_stop(const char * verb, const char * inner) {
    pthread_mutex_lock(&g_mtx);
    int rc = zwave_own_driver() ? zwave_mgmt(g_admin.op == MA_OP_INCLUDE, 0)
                                : send_admin_locked(verb, inner);  /* supersedes the running call */
    g_admin.busy = 0;
    snprintf(g_admin.status, sizeof g_admin.status, "canceled");
    g_admin.seq++;
    pthread_mutex_unlock(&g_mtx);
    return rc;
}

int ma_include_start(void) { return admin_start(MA_OP_INCLUDE, "IncludeDevice", "<event>add</event><eventTimeout>120</eventTimeout>"); }
int ma_include_stop(void)  { return admin_stop("IncludeDevice", "<event>stop</event><eventTimeout>120</eventTimeout>"); }
int ma_exclude_start(void) { return admin_start(MA_OP_EXCLUDE, "ExcludeDevice", "<event>delete</event><eventTimeout>30</eventTimeout>"); }
int ma_exclude_stop(void)  { return admin_stop("ExcludeDevice", "<event>stop</event><eventTimeout>30</eventTimeout>"); }

void ma_admin_timeout(void) {
    pthread_mutex_lock(&g_mtx);
    if (g_admin.busy) {
        g_admin.busy = 0;
        snprintf(g_admin.status, sizeof g_admin.status, "timeout");
        g_admin_rid[0] = 0;
        g_admin.seq++;
    }
    pthread_mutex_unlock(&g_mtx);
}

int ma_force_remove(const char * dev_uuid) {
    if (!safe_token(dev_uuid)) return -1;
    fprintf(stderr, "[ma] force RemoveDevice %s\n", dev_uuid);
    return zwave_remove_device(dev_uuid);   /* zwave.h */
}

/* ------------------------------------------------ meter adapter connection test */
static ma_health_t g_health;
static time_t      g_health_t0;
static char        g_health_rid[32];
#define HEALTH_GIVE_UP_S 330             /* stock waits 300 s for testNodeHealth */

static void health_end(int ok, int health, int sent, long avg_ms) {
    pthread_mutex_lock(&g_mtx);
    g_health.busy = 0;
    g_health.ok = ok;
    g_health.health = ok ? health : 0;
    g_health.sent = sent;
    g_health.avg_ms = avg_ms;
    g_health.seq++;
    g_health_rid[0] = 0;
    pthread_mutex_unlock(&g_mtx);
    if (ok) fprintf(stderr, "[ma] meter adapter connection: %d/10\n", health);
    else    fprintf(stderr, "[ma] meter adapter connection test: no result\n");
}

static void * health_own_thread(void * arg) {
    (void)arg;
    int h = 0, sent = 0; long avg = -1;
    int rc = zwave_own_health(0, &h, &sent, &avg);     /* 0: the driver's meter adapter */
    health_end(rc == 0, h, sent, avg);
    return NULL;
}

int ma_health_start(void) {
    pthread_mutex_lock(&g_mtx);
    int busy = g_health.busy && time(NULL) - g_health_t0 < HEALTH_GIVE_UP_S;
    if (!busy) { g_health.busy = 1; g_health_t0 = time(NULL); }
    pthread_mutex_unlock(&g_mtx);
    if (busy) return -1;
    ma_info_t inf;
    ma_get_info(&inf);
    if (inf.n < 1) { health_end(0, 0, 0, -1); return -1; }    /* no meter adapter to test */
    if (zwave_own_driver()) {
        pthread_t t;
        if (pthread_create(&t, NULL, health_own_thread, NULL) == 0) { pthread_detach(t); return 0; }
        health_end(0, 0, 0, -1);
        return -1;
    }
    /* hdrv_zwave: testNodeHealth on the meter adapter's own device, as the stock screen does */
    if (!safe_token(inf.dev[0].uuid)) { health_end(0, 0, 0, -1); return -1; }
    pthread_mutex_lock(&g_mtx);
    snprintf(g_health_rid, sizeof g_health_rid, "%d-mh%d", (int)getpid(), ++g_rid_n);
    char xml[768];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"%s\">"
        "<u:testNodeHealth xmlns:u=\"urn:hcb-hae-com:service:specific1:1\"></u:testNodeHealth></action>",
        boxtalk_our_uuid(), inf.dev[0].uuid, g_health_rid);
    pthread_mutex_unlock(&g_mtx);
    fprintf(stderr, "[ma] testNodeHealth %s\n", inf.dev[0].uuid);
    if (boxtalk_send_raw_xml(xml) != 0) { health_end(0, 0, 0, -1); return -1; }
    return 0;
}

void ma_get_health(ma_health_t * out) {
    pthread_mutex_lock(&g_mtx);
    int stale = g_health.busy && time(NULL) - g_health_t0 >= HEALTH_GIVE_UP_S;
    pthread_mutex_unlock(&g_mtx);
    if (stale) health_end(0, 0, 0, -1);                /* hdrv_zwave never answered */
    pthread_mutex_lock(&g_mtx);
    *out = g_health;
    pthread_mutex_unlock(&g_mtx);
}

/* <device><success>1</success><health>8</health></device> (stock ZWaveUtils.doNodeHealthTest) */
static void parse_health_reply(const char * xml) {
    const char * s = strstr(xml, "<success>");
    const char * h = strstr(xml, "<health>");
    int ok = s && s[9] == '1' && h;
    int health = h ? atoi(h + 8) : 0;
    fprintf(stderr, "[ma] testNodeHealth reply: %.200s\n", xml);
    health_end(ok, health < 0 ? 0 : health > 10 ? 10 : health, 0, -1);
}

/* Same list the stock AddDeviceScreen accepts as a metering device. */
int ma_is_meter_type(const char * t) {
    static const char * const ok[] = { "HAE_METER", "HOME_ENERGY_METER", "ZMNHTD1", "ZMNHXD1", "ECM_MODULE" };
    if (!t) return 0;
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++)
        if (strstr(t, ok[i])) return 1;
    return 0;
}

int ma_zwave_is_plug(const char * zw_uuid) {
    if (!safe_token(zw_uuid)) return -1;
    static zwave_node_t st[ZWAVE_NODE_MAX];
    int n = zwave_read_status_master(st, ZWAVE_NODE_MAX);   /* zwave.h */
    if (n < 0) return -1;
    const zwave_node_t * d = NULL;
    for (int i = 0; i < n && !d; i++) if (!strcmp(st[i].uuid, zw_uuid)) d = &st[i];
    if (!d) return 0;                                /* not listed (yet) */
    if (strstr(d->type, "HAE_METER")) return 0;      /* meter adapter */
    /* a known plug / switch model, a switch or meter CC (0x25 Switch Binary, 0x32 Meter;
     * 37 is 0x25 written in decimal), or electricity values */
    if (strstr(d->cc, "25") || strstr(d->cc, "32") || strstr(d->cc, "37")) return 1;
    if (strstr(d->type, "NAS_") || strstr(d->type, "PLUG") || strstr(d->type, "SWITCH") || strstr(d->type, "FGWP"))
        return 1;
    return d->has_meter ? 1 : 0;
}

int ma_enable_plug(const char * zw_uuid) {
    if (!safe_token(zw_uuid)) return -1;
    /* EnableDevice gives a plug its hcb_rrd loggers through Eneco's
     * happ_smartplug; with the own driver there is no Eneco side to tell */
    if (zwave_own_driver()) return 0;
    char xml[768];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s:happ_smartplug\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"%d-maen\">"
        "<u:EnableDevice xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "<ZwUuid>%s</ZwUuid></u:EnableDevice></action>",
        boxtalk_our_uuid(), boxtalk_dev_base(), getpid(), zw_uuid);
    fprintf(stderr, "[ma] EnableDevice %s (happ_smartplug)\n", zw_uuid);
    return boxtalk_send_raw_xml(xml);
}

int ma_request_sensor_config(void) {
    if (zwave_own_driver()) {
        char u[48];
        own_adapter_uuid(u, sizeof u);
        return u[0] ? own_start(OWN_GET_CONF, NULL, u) : -1;
    }
    return send_p1("GetSensorConfiguration", NULL, "magsc");
}

int ma_request_caps(const char * dev_uuid) {
    if (!safe_token(dev_uuid)) return -1;
    if (zwave_own_driver()) return own_start(OWN_GET_CAPS, NULL, dev_uuid);
    pthread_mutex_lock(&g_mtx);
    snprintf(g_caps_want, sizeof g_caps_want, "%s", dev_uuid);
    pthread_mutex_unlock(&g_mtx);
    char inner[128];
    snprintf(inner, sizeof inner, "<deviceUuid>%s</deviceUuid>", dev_uuid);
    return send_p1("GetMeasureCapabilities", inner, "magmc");
}

#ifdef SIM
int sim_ma_set_sensors(const ma_sensconf_t * all);          /* sim.c: the mock adapter remembers it */
int sim_ma_set_meter(const char * uuid, const char * res, int meter_type, double divider, int divider_type);
#endif
int ma_set_sensor_config(const ma_sensconf_t * all) {
#ifdef SIM
    if (sim_ma_set_sensors(all)) return 0;
#endif
    if (zwave_own_driver()) {
        /* one adapter: its sensors as "sensors=a,b" (names are [A-Za-z0-9]) */
        char u[48], q[200];
        own_adapter_uuid(u, sizeof u);
        int o = snprintf(q, sizeof q, "sensors=");
        int found = 0;
        for (int i = 0; i < all->n; i++) {
            if (strcmp(all->dev[i].uuid, u) != 0) continue;
            found = 1;
            for (int s = 0, k = 0; s < all->dev[i].n && o < (int)sizeof q - 20; s++)
                if (safe_token(all->dev[i].sensor[s]))
                    o += snprintf(q + o, sizeof q - (size_t)o, "%s%s", k++ ? "," : "", all->dev[i].sensor[s]);
        }
        if (!found) return -1;
        fprintf(stderr, "[ma] own driver: %s\n", q);
        return own_start(OWN_SET_SENS, q, u);
    }
    static char inner[3072];
    size_t o = 0;
    o += snprintf(inner + o, sizeof inner - o, "<devices>");
    for (int i = 0; i < all->n && o < sizeof inner; i++) {
        const ma_sens_t * d = &all->dev[i];
        if (!safe_token(d->uuid)) continue;
        o += snprintf(inner + o, sizeof inner - o,
                      "<device><deviceUuid>%s</deviceUuid><sensors>", d->uuid);
        for (int s = 0; s < d->n && o < sizeof inner; s++)
            if (safe_token(d->sensor[s]))
                o += snprintf(inner + o, sizeof inner - o, "<sensor>%s</sensor>", d->sensor[s]);
        if (o < sizeof inner) o += snprintf(inner + o, sizeof inner - o, "</sensors></device>");
    }
    if (o >= sizeof inner - 16) return -1;
    snprintf(inner + o, sizeof inner - o, "</devices>");
    fprintf(stderr, "[ma] SetSensorConfiguration %s\n", inner);
    return send_p1("SetSensorConfiguration", inner, "massc");
}
