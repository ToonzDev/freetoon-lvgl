/*
 * Smart plugs for Statistics (Z-Wave plugs and HomeWizard Energy Sockets):
 * which plug loggers exist, their names and live watts — see plugs.h.
 */
#include "plugs.h"
#include "strutil.h"
#include "stats.h"
#include "settings.h"
#include "i18n.h"
#include "homewizard.h"
#include "screen_zwave.h"
#include "zwave.h"
#include "hist.h"
#include "client_link.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Text of the first <tag>...</tag> in [p, end). */
static int xml_elem(const char * p, const char * end, const char * tag, char * out, size_t sz) {
    char o[40], c[40];
    snprintf(o, sizeof o, "<%s>", tag);
    snprintf(c, sizeof c, "</%s>", tag);
    const char * a = strstr(p, o);
    if (!a || a >= end) return 0;
    a += strlen(o);
    const char * b = strstr(a, c);
    if (!b || b > end) return 0;
    size_t n = (size_t)(b - a);
    if (n >= sz) n = sz - 1;
    memcpy(out, a, n);
    out[n] = 0;
    return 1;
}

static char * read_file(const char * path) {
    FILE * f = fopen(path, "r");
    if (!f) return NULL;
    size_t cap = 64 * 1024, n = 0;
    char * buf = malloc(cap);
    while (buf) {
        size_t r = fread(buf + n, 1, cap - 1 - n, f);
        n += r;
        if (r == 0) break;
        if (n + 1 >= cap) {
            if (cap >= 1024 * 1024) break;           /* sanity cap */
            char * nb = realloc(buf, cap * 2);
            if (!nb) break;
            buf = nb; cap *= 2;
        }
    }
    fclose(f);
    if (buf) buf[n] = 0;
    return buf;
}

/* The driver's node for a plug: by uuid, or by "dev_<node>" (the plug's
 * device uuid can be "<host>:dev_10", hdrv_zwave's key for node 10). */
static const zwave_node_t * find_node(const zwave_node_t * st, int n, const char * dev_uuid) {
    for (int k = 0; k < n; k++)
        if (st[k].uuid[0] && !strcmp(st[k].uuid, dev_uuid)) return &st[k];
    const char * colon = strrchr(dev_uuid, ':');
    const char * key = colon ? colon + 1 : dev_uuid;
    if (!strncmp(key, "dev_", 4)) {
        int node = atoi(key + 4);
        for (int k = 0; k < n; k++)
            if (node > 0 && st[k].node_id == node) return &st[k];
    }
    return NULL;
}

/* name + live watts of one plug from the driver's status (zwave.h) */
static void zwave_info(const zwave_node_t * st, int n, plug_t * p) {
    const zwave_node_t * s = find_node(st, n, p->dev_uuid);
    if (!s) return;
    if (s->name[0]) str_copy(p->name, sizeof p->name, s->name);
    if (!isnan(s->power_w)) {
        p->power_w = s->power_w;
        p->have_power = 1;
    }
}

/* A name given in FreeToon's Z-Wave screen (toonui_zwave_names.cfg) or in the
 * stock Eneco GUI (config_happ_smartplug.xml) wins over generic model names. */
static void custom_name(plug_t * p) {
    int node_id = 0;
    const char * colon = strrchr(p->dev_uuid, ':');
    if (colon && !strncmp(colon + 1, "dev_", 4)) node_id = atoi(colon + 5);
    else if (!strncmp(p->logger, "smartplug_", 10)) node_id = atoi(p->logger + 10);

    char cname[64] = "";
    if (zwave_get_custom_name(p->dev_uuid, node_id, cname, sizeof cname) && cname[0]) {
        snprintf(p->name, sizeof p->name, "%s", cname);
    }
}

void plugs_refresh_power(plug_t * p, int n) {
    if (n <= 0) return;
    if (settings.client_mode && !getenv("TOONUI_PLUG_LOGGERS")) {
        /* a client: name and watts as the master reports them (:10081) */
        plug_t m[PLUG_MAX];
        int nm = client_link_plugs(m, PLUG_MAX);
        for (int i = 0; i < n; i++)
            for (int k = 0; k < nm; k++)
                if (!strcmp(p[i].logger, m[k].logger)) {
                    snprintf(p[i].name, sizeof p[i].name, "%s", m[k].name);
                    p[i].power_w = m[k].power_w;
                    p[i].have_power = m[k].have_power;
                }
        return;
    }
    static zwave_node_t st[ZWAVE_NODE_MAX];
    int any_zw = 0;
    for (int i = 0; i < n; i++) if (p[i].hw_slot == -1) any_zw = 1;
    int ns = any_zw ? zwave_read_status_master(st, ZWAVE_NODE_MAX) : -1;
    if (ns > 0)
        for (int i = 0; i < n; i++) if (p[i].hw_slot == -1) zwave_info(st, ns, &p[i]);
    for (int i = 0; i < n; i++) {
        if (p[i].hw_slot == -1) { custom_name(&p[i]); continue; }
        int s = p[i].hw_slot;                  /* HomeWizard socket */
        if (s < 0 || s >= HW_SOCKET_MAX) continue;
        if (settings.hw_socket_name[s][0]) snprintf(p[i].name, sizeof p[i].name, "%s", settings.hw_socket_name[s]);
        p[i].have_power = hw_sockets[s].connected;
        p[i].power_w = hw_sockets[s].power_w;
    }
}

/* The rest of a plug entry once logger and dev_uuid are set: the query
 * form of the name, the HomeWizard socket it is, a default and custom name.
 * 1 = usable. */
static int finish_plug(plug_t * pl, int is_hw, int idx) {
    /* URL-encode for the getRrdData query string */
    size_t o = 0;
    for (const char * c = pl->logger; *c && o + 4 < sizeof pl->logger_q; c++) {
        unsigned char ch = (unsigned char)*c;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.')
            pl->logger_q[o++] = (char)ch;
        else
            o += (size_t)snprintf(pl->logger_q + o, sizeof pl->logger_q - o, "%%%02X", ch);
    }
    pl->logger_q[o] = 0;
    pl->hw_slot = -1;
    if (is_hw) {                    /* which configured socket is it? */
        pl->hw_slot = -2;           /* socket no longer set up */
        for (int i = 0; i < HW_SOCKET_MAX; i++) {
            char nm[64];
            if (homewizard_socket_logger(i, nm, sizeof nm) && !strcmp(nm, pl->logger)) { pl->hw_slot = i; break; }
        }
    }
    if (!pl->logger[0]) return 0;
    snprintf(pl->name, sizeof pl->name, is_hw ? "HomeWizard %d" : tr("Stekker %d", "Plug %d"), idx + 1);
    custom_name(pl);
    return 1;
}

/* ReToon: the plug counters in FreeToon's own history store (hist.h). */
static int scan_own(plug_t * out, int max) {
    if (settings.client_mode) return -1;
    char nm[PLUG_MAX * 2][64];
    char dv[PLUG_MAX * 2][48];
    int k = hist_own_plugs(nm, dv, PLUG_MAX * 2), n = 0;
    for (int i = 0; i < k && n < max; i++) {
        plug_t * pl = &out[n];
        memset(pl, 0, sizeof *pl);
        str_copy(pl->logger, sizeof pl->logger, nm[i]);
        str_copy(pl->dev_uuid, sizeof pl->dev_uuid, dv[i]);
        if (finish_plug(pl, !strncmp(nm[i], "hw_socket_qtty_", 15), n)) n++;
    }
    return n;
}

/* Does a device uuid name Z-Wave node `node` ("...dev_7", or an endpoint
 * "...dev_7.1" / "...dev_7_1")? Not "dev_70".."dev_79": the digits must end. */
static int uuid_is_node(const char * uuid, int node) {
    char key[16];
    snprintf(key, sizeof key, "dev_%d", node);
    size_t kl = strlen(key);
    for (const char * s = uuid; (s = strstr(s, key)) != NULL; s += kl)
        if (s[kl] < '0' || s[kl] > '9') return 1;
    return 0;
}

/* Stock: the plug loggers in hcb_rrd's config. -1 = a client / no config. */
static int scan_rrd_config(plug_t * out, int max) {
    const char * env = getenv("TOONUI_RRD_XML");     /* sim / tests */
    if (settings.client_mode && !env) return -1;     /* the plugs live on the master */
    char * xml = env ? read_file(env) : read_file("/mnt/data/qmf/config/config_hcb_rrd.xml");
    if (!xml) xml = read_file("/qmf/config/config_hcb_rrd.xml");
    if (!xml) return -1;
    int n = 0;
    const char * p = xml;
    while (n < max) {
        const char * a = strstr(p, "<rrdLogger>");
        if (!a) break;
        const char * b = strstr(a, "</rrdLogger>");
        if (!b) break;
        char svc[48] = "", var[48] = "";
        xml_elem(a, b, "deviceSvc", svc, sizeof svc);
        xml_elem(a, b, "deviceVar", var, sizeof var);
        /* plug loggers: kWh counter with the hcb_rrd plug archives (the meter
         * loggers use 5yrhours/10yrdays instead) — Z-Wave plugs (made by
         * happ_smartplug) or HomeWizard sockets (made by FreeToon, no device) */
        char ia[64] = "";
        xml_elem(a, b, "internalAddress", ia, sizeof ia);
        int is_hw = !strncmp(ia, "hw_socket_qtty_", 15);
        if (is_hw || (!strcmp(svc, "ElectricityQuantityMeter") && !strcmp(var, "CurrentElectricityQuantity"))) {
            const char * r = strstr(a, "<name>1monthhour</name>");
            if (r && r < b) {
                plug_t * pl = &out[n];
                memset(pl, 0, sizeof *pl);
                /* Logger name: hcb_config may write the <rra> children (each
                 * with its own <name>) BEFORE the logger's <name>, so use
                 * <internalAddress> (= the name for these loggers), else the
                 * first <name> that is not inside an <rra>. */
                if (!xml_elem(a, b, "internalAddress", pl->logger, sizeof pl->logger)) {
                    const char * s = a;
                    while ((s = strstr(s, "<name>")) && s < b) {
                        const char * ro = a, * last_open = NULL, * last_close = NULL;
                        while ((ro = strstr(ro, "<rra>")) && ro < s) { last_open = ro; ro += 5; }
                        ro = a;
                        while ((ro = strstr(ro, "</rra>")) && ro < s) { last_close = ro; ro += 6; }
                        if (!last_open || (last_close && last_close > last_open)) {
                            xml_elem(s, b, "name", pl->logger, sizeof pl->logger);
                            break;
                        }
                        s += 6;
                    }
                }
                xml_elem(a, b, "deviceUuid", pl->dev_uuid, sizeof pl->dev_uuid);
                /* the meter adapter's own kWh loggers look the same: not a plug
                 * (node 7 = where the stock Toon includes it) */
                if (!is_hw && (uuid_is_node(pl->dev_uuid, 7) || strstr(pl->dev_uuid, "HAE_METER"))) {
                    p = b + 12;
                    continue;
                }
                if (finish_plug(pl, is_hw, n)) n++;
            }
        }
        p = b + 12;
    }
    free(xml);
    return n;
}

int plugs_scan(plug_t * out, int max) {
    /* Sim / tests: TOONUI_PLUG_LOGGERS="<logger-uuid>=<device-uuid>,..." —
     * plugs addressed by logger uuid (stats "@uuid"), e.g. against a real
     * Toon's hcb_rrd in client mode. */
    const char * sim = getenv("TOONUI_PLUG_LOGGERS");
    if (sim) {
        int n = 0;
        char buf[512];
        snprintf(buf, sizeof buf, "%s", sim);
        for (char * tok = strtok(buf, ","); tok && n < max; tok = strtok(NULL, ",")) {
            char * eq = strchr(tok, '=');
            plug_t * pl = &out[n];
            memset(pl, 0, sizeof *pl);
            if (eq) { *eq = 0; snprintf(pl->dev_uuid, sizeof pl->dev_uuid, "%s", eq + 1); }
            snprintf(pl->logger, sizeof pl->logger, "%s", tok);
            snprintf(pl->logger_q, sizeof pl->logger_q, "@%s", tok);
            pl->hw_slot = -1;
            snprintf(pl->name, sizeof pl->name, tr("Stekker %d", "Plug %d"), n + 1);
            n++;
        }
        plugs_refresh_power(out, n);
        return n;
    }
    if (settings.client_mode && !getenv("TOONUI_RRD_XML")) {   /* the plugs live on the master */
        int n = client_link_plugs(out, max);          /* its /api/plugs (#121 step 9), stock or ReToon */
        fprintf(stderr, "[plugs] %d smart plug(s) of the master\n", n);
        return n;
    }
    int n = hist_own_only() ? scan_own(out, max) : scan_rrd_config(out, max);
    if (n < 0) return 0;                             /* client, or no config */

    if (n == 0) {
        /* Fallback: smart plugs straight from the Z-Wave driver (zwave.h), so
         * live power is there even before hcb_rrd has made their loggers. */
        static zwave_node_t st[ZWAVE_NODE_MAX];
        int ns = zwave_read_status_master(st, ZWAVE_NODE_MAX);
        for (int k = 0; k < ns && n < max; k++) {
            const zwave_node_t * s = &st[k];
            if (!zwave_is_switch_device(s->type, s->name, s->cc, s->node_id)) continue;
            plug_t * pl = &out[n];
            memset(pl, 0, sizeof *pl);
            pl->hw_slot = -1;
            str_copy(pl->dev_uuid, sizeof pl->dev_uuid, s->uuid);
            if (s->node_id > 0) {
                snprintf(pl->logger, sizeof pl->logger, "smartplug_%d", s->node_id);
                snprintf(pl->logger_q, sizeof pl->logger_q, "smartplug_%d", s->node_id);
            }
            snprintf(pl->name, sizeof pl->name, tr("Stekker %d", "Plug %d"), n + 1);
            zwave_info(st, ns, pl);
            custom_name(pl);
            n++;
        }
    }

    plugs_refresh_power(out, n);
    fprintf(stderr, "[plugs] %d smart plug logger(s) found\n", n);
    return n;
}
