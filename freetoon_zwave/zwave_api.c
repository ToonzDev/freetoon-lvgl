/*
 * zwave_api.c: the driver's local HTTP API for FreeToon (zwave_own.c), on
 * 127.0.0.1 only. One request per connection, answered from the main loop
 * (no threads): the controller state is only touched there.
 *
 *   GET /nodes                      {"nodes":[{node, uuid, name, generic, specific, listening,
 *                                   state, power_w (null = no reading), has_meter,
 *                                   meter_adapter (1 = the Eneco meter adapter), mfr_id,
 *                                   prod_type, prod_id, model ("v2".."v4" or "")}]}
 *   GET /meters                     {"readings":[{node, ep, type, rate, unit, value, age_s
 *                                   [, role, tariff, raw]}], meter_node, model}
 *   GET /mgmt                       {"mode":..., "result":..., "node":...}  (include / exclude)
 *   GET /switch?node=N&on=0|1       driver mode only
 *   GET /rename?node=N&name=X       driver mode only (name URL-encoded)
 *   GET /heal                       driver mode only
 *   GET /include?start=1|0          driver mode only
 *   GET /exclude?start=1|0          driver mode only
 *   GET /remove_failed?node=N       driver mode only: a node that no longer
 *                                   answers; {"ok":0,"err":"alive"} when it does
 *   GET /ma_config                  the meter adapter: model, configuration parameters
 *                                   read back, sensors, capabilities, dividers (zwave_ma.h)
 *   GET /ma_config?sensors=a,b      driver mode only: set the sensors (FreeToon names)
 *   GET /ma_config?res=R&divider=D&type=T   (R: elec, solar or gas)
 *                                   driver mode only: an analog meter's pulses (elec,
 *                                   solar in the adapter; gas on the Toon)
 *   GET /ma_config?param=P&size=S&value=V
 *                                   driver mode only: one configuration parameter, raw
 *                                   (device tests); all three answer the state read back
 *                                   with "ok" and "err"
 *   GET /ma_config?refresh=1        driver mode only: read the model and parameters again
 * Read-only mode (the probe) answers the others with 403.
 */
#define _GNU_SOURCE
#include "zwave_api.h"
#include "zwave_ma.h"
#include "zwave_store.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int zw_api_open(zw_api_t *api, int port, zw_serial_t *ser, zw_controller_t *ctrl,
                const char *store_path, int writable) {
    memset(api, 0, sizeof *api);
    api->listen_fd = -1;
    api->ser = ser;
    api->ctrl = ctrl;
    api->store_path = store_path;
    api->writable = writable;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);          /* never on the LAN */
    if (bind(s, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(s, 4) != 0) {
        fprintf(stderr, "[zw] API on 127.0.0.1:%d: %s\n", port, strerror(errno));
        close(s);
        return -1;
    }
    api->listen_fd = s;
    return 0;
}

void zw_api_close(zw_api_t *api) {
    if (api && api->listen_fd >= 0) { close(api->listen_fd); api->listen_fd = -1; }
}

/* ---- small helpers ------------------------------------------------------- */

static void json_str(char *out, size_t n, const char *s) {
    size_t o = 0;
    if (n < 3) { if (n) out[0] = 0; return; }
    out[o++] = '"';
    for (; *s && o + 7 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c < 0x20) o += (size_t)snprintf(out + o, n - o, "\\u%04x", c);
        else out[o++] = (char)c;
    }
    out[o++] = '"';
    out[o] = 0;
}

/* value of ?key= / &key= in the query, URL-decoded; 0 if absent */
static int query_arg(const char *q, const char *key, char *out, size_t n) {
    size_t kl = strlen(key);
    for (const char *p = q; p && *p; ) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            p += kl + 1;
            size_t o = 0;
            while (*p && *p != '&' && o + 1 < n) {
                if (*p == '%' && p[1] && p[2]) {
                    char h[3] = { p[1], p[2], 0 };
                    out[o++] = (char)strtol(h, NULL, 16);
                    p += 3;
                } else {
                    out[o++] = *p == '+' ? ' ' : *p;
                    p++;
                }
            }
            out[o] = 0;
            return 1;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return 0;
}

static void reply(int fd, int code, const char *body) {
    char head[160];
    const char *txt = code == 200 ? "OK" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : "Bad Request";
    int hl = snprintf(head, sizeof head,
        "HTTP/1.0 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        code, txt, strlen(body));
    ssize_t w = write(fd, head, (size_t)hl);
    w = write(fd, body, strlen(body));
    (void)w;
}

/* ---- the answers ---------------------------------------------------------- */

static void answer_nodes(zw_api_t *api, char *out, size_t n) {
    size_t o = (size_t)snprintf(out, n, "{\"nodes\":[");
    int first = 1;
    for (int i = 1; i <= ZW_MAX_NODES && o + 400 < n; i++) {
        const zw_node_t *nd = &api->ctrl->nodes[i];
        if (!nd->present) continue;
        char uuid[96], name[160], pw[32];
        json_str(uuid, sizeof uuid, nd->uuid);
        json_str(name, sizeof name, nd->name);
        if (nd->power_w >= 0) snprintf(pw, sizeof pw, "%.1f", nd->power_w);
        else snprintf(pw, sizeof pw, "null");
        o += (size_t)snprintf(out + o, n - o,
            "%s{\"node\":%d,\"uuid\":%s,\"name\":%s,\"generic\":%u,\"specific\":%u,"
            "\"listening\":%d,\"state\":%d,\"power_w\":%s,\"has_meter\":%d,\"meter_adapter\":%d,"
            "\"mfr_id\":%d,\"prod_type\":%d,\"prod_id\":%d,\"model\":\"%s\"}",
            first ? "" : ",", i, uuid, name, nd->generic_type, nd->specific_type,
            nd->listening, nd->state, pw, nd->nrd > 0,
            i == api->ctrl->meter_node || nd->mtm,
            nd->mfr_id, nd->prod_type, nd->prod_id, zw_ma_model_name(zw_ma_model(nd)));
        first = 0;
    }
    snprintf(out + o, n - o, "]}");
}

static void answer_meters(zw_api_t *api, char *out, size_t n) {
    static const char *const TYPE[] = { "?", "electric", "gas", "water", "heat" };
    /* Z-Wave rate type: 0 (not given) counts as import */
    static const char *const RATE[] = { "import", "import", "export", "?" };
    /* zw_reading_t.tariff: 1 = normal (OBIS x.8.2), 2 = low (x.8.1) */
    static const char *const TARIFF[] = { "", "normal", "low" };
    size_t o = (size_t)snprintf(out, n, "{\"readings\":[");
    int first = 1;
    long now = (long)time(NULL);
    for (int i = 1; i <= ZW_MAX_NODES; i++) {
        const zw_node_t *nd = &api->ctrl->nodes[i];
        for (int k = 0; k < nd->nrd && o + 260 < n; k++) {
            const zw_reading_t *r = &nd->rd[k];
            /* analog gas: hdrv_p1's divider, applied on the Toon (zwave_ma.c) */
            double f = r->role == ZW_ROLE_GAS ? zw_ma_gas_factor(api->ctrl, nd) : 1.0;
            o += (size_t)snprintf(out + o, n - o,
                "%s{\"node\":%d,\"ep\":%u,\"type\":\"%s\",\"rate\":\"%s\",\"unit\":\"%s\",\"value\":%.3f,\"age_s\":%ld",
                first ? "" : ",", i, r->ep, r->meter_type <= 4 ? TYPE[r->meter_type] : "?",
                RATE[r->rate & 3], zw_reading_unit(r), r->value * f, now - r->at);
            /* the meter adapter's readings by its model's layout */
            if (r->role)
                o += (size_t)snprintf(out + o, n - o, ",\"role\":\"%s\",\"tariff\":\"%s\",\"raw\":%.3f",
                                      zw_ma_role_name(r->role), TARIFF[r->tariff % 3], r->value);
            o += (size_t)snprintf(out + o, n - o, "}");
            first = 0;
        }
    }
    const zw_node_t *ma = api->ctrl->meter_node ? &api->ctrl->nodes[api->ctrl->meter_node] : NULL;
    snprintf(out + o, n - o, "],\"meter_node\":%u,\"model\":\"%s\"}", api->ctrl->meter_node,
             ma ? zw_ma_model_name(zw_ma_model(ma)) : "");
}

/* GET /ma_config: the meter adapter's model, parameters and sensors; after
 * a change also "ok" (1 = set and read back equal) and "err" */
static void answer_ma_config(zw_api_t *api, char *out, size_t n, int ok, const char *err) {
    const zw_controller_t *c = api->ctrl;
    const zw_node_t *nd = c->meter_node && c->nodes[c->meter_node].present ? &c->nodes[c->meter_node] : NULL;
    size_t o = 0;
    o += (size_t)snprintf(out + o, n - o, "{");
    if (ok >= 0) {
        char e[200];
        json_str(e, sizeof e, err ? err : "");
        o += (size_t)snprintf(out + o, n - o, "\"ok\":%d,\"err\":%s,", ok, e);
    }
    if (!nd) { snprintf(out + o, n - o, "\"node\":0,\"model\":\"\"}"); return; }
    int model = zw_ma_model(nd);
    o += (size_t)snprintf(out + o, n - o, "\"node\":%u,\"model\":\"%s\",\"mfr_id\":%d,\"prod_type\":%d,\"prod_id\":%d,\"params\":[",
                          c->meter_node, zw_ma_model_name(model), nd->mfr_id, nd->prod_type, nd->prod_id);
    int first = 1;
    for (int p = 0; p < ZW_NPARAM; p++) {
        if (!nd->cfg[p].valid) continue;
        o += (size_t)snprintf(out + o, n - o, "%s{\"param\":%d,\"size\":%u,\"value\":%lu}", first ? "" : ",",
                              p, nd->cfg[p].size, (unsigned long)nd->cfg[p].value);
        first = 0;
    }
    char sens[128];
    zw_ma_sensors(c, nd, sens, sizeof sens);
    o += (size_t)snprintf(out + o, n - o, "],\"sensors\":[");
    first = 1;
    for (char *s = sens; *s; ) {
        char *e = strchr(s, ',');
        size_t l = e ? (size_t)(e - s) : strlen(s);
        o += (size_t)snprintf(out + o, n - o, "%s\"%.*s\"", first ? "" : ",", (int)l, s);
        first = 0;
        s += l;
        if (*s == ',') s++;
    }
    const char *caps[12];
    int nc = zw_ma_caps(nd, caps, 12);
    o += (size_t)snprintf(out + o, n - o, "],\"caps\":[");
    for (int k = 0; k < nc; k++) o += (size_t)snprintf(out + o, n - o, "%s\"%s\"", k ? "," : "", caps[k]);
    /* input 1's divider as pulses per kWh (it holds 4 x imp/kWh) */
    const zw_ma_params_t *pm = zw_ma_params(model);
    char d1[32] = "null";
    if (pm && nd->cfg[pm->in1_div].valid && nd->cfg[pm->in1_div].value > 0)
        snprintf(d1, sizeof d1, "%.6g", nd->cfg[pm->in1_div].value / 4.0);
    snprintf(out + o, n - o, "],\"in1_divider\":%s,\"gas_divider\":%.6g,\"gas_divider_type\":%d,\"gas_factor\":%.6g}",
             d1, c->gas_divider > 0 ? c->gas_divider : 100.0, c->gas_divider > 0 ? c->gas_divider_type : 10,
             zw_ma_gas_factor(c, nd));
}

static void handle(zw_api_t *api, int fd, const char *path) {
    static char out[32768];
    const char *q = strchr(path, '?');
    char p[64];
    size_t pl = q ? (size_t)(q - path) : strlen(path);
    if (pl >= sizeof p) { reply(fd, 404, "{\"err\":\"not found\"}"); return; }
    memcpy(p, path, pl);
    p[pl] = 0;
    q = q ? q + 1 : "";
    char a[80], b[80];

    if (!strcmp(p, "/nodes"))  { answer_nodes(api, out, sizeof out);  reply(fd, 200, out); return; }
    if (!strcmp(p, "/meters")) { answer_meters(api, out, sizeof out); reply(fd, 200, out); return; }
    if (!strcmp(p, "/mgmt")) {
        static const char *const MODE[] = { "none", "include", "exclude" };
        static const char *const RES[] = { "none", "busy", "ok", "failed", "timeout" };
        snprintf(out, sizeof out, "{\"mode\":\"%s\",\"result\":\"%s\",\"node\":%u}",
                 MODE[api->ctrl->mgmt_mode % 3], RES[api->ctrl->mgmt_result % 5], api->ctrl->mgmt_node);
        reply(fd, 200, out);
        return;
    }
    if (!strcmp(p, "/ma_config") && !*q) {
        /* the model and settings; in driver mode read from the adapter
         * while the model is not known (Gets only) */
        /* (FreeToon asks every 10 s: an adapter that does not answer is
         * asked again only every 5 minutes, the Gets block the loop) */
        static long last_try;
        uint8_t m = api->ctrl->meter_node;
        if (api->writable && m && api->ctrl->nodes[m].present && !zw_ma_model(&api->ctrl->nodes[m]) &&
            (!last_try || zw_now_ms() - last_try > 300000)) {
            last_try = zw_now_ms();
            zw_ma_identify(api->ser, api->ctrl, m);
        }
        answer_ma_config(api, out, sizeof out, -1, NULL);
        reply(fd, 200, out);
        return;
    }
    int write_op = !strcmp(p, "/switch") || !strcmp(p, "/rename") || !strcmp(p, "/heal") ||
                   !strcmp(p, "/include") || !strcmp(p, "/exclude") || !strcmp(p, "/remove_failed") ||
                   !strcmp(p, "/ma_config") || !strcmp(p, "/health");
    if (!write_op) { reply(fd, 404, "{\"err\":\"not found\"}"); return; }
    if (!api->writable) { reply(fd, 403, "{\"err\":\"read-only probe (start with --driver)\"}"); return; }

    int rc = -1;
    if (!strcmp(p, "/switch") && query_arg(q, "node", a, sizeof a) && query_arg(q, "on", b, sizeof b)) {
        int node = atoi(a);
        if (node >= 1 && node <= ZW_MAX_NODES && api->ctrl->nodes[node].present)
            rc = zw_send_basic_set(api->ser, api->ctrl, (uint8_t)node, atoi(b) ? 1 : 0);
    } else if (!strcmp(p, "/rename") && query_arg(q, "node", a, sizeof a) && query_arg(q, "name", b, sizeof b)) {
        int node = atoi(a);
        if (node >= 1 && node <= ZW_MAX_NODES && api->ctrl->nodes[node].present) {
            snprintf(api->ctrl->nodes[node].name, sizeof api->ctrl->nodes[node].name, "%.63s", b);
            rc = api->store_path ? zw_store_save(api->store_path, api->ctrl) : 0;
        }
    } else if (!strcmp(p, "/heal")) {
        rc = zw_heal_network(api->ser, api->ctrl);
    } else if (!strcmp(p, "/include") && query_arg(q, "start", a, sizeof a)) {
        rc = atoi(a) ? zw_start_include(api->ser, api->ctrl, 0) : zw_stop_include(api->ser, api->ctrl);
    } else if (!strcmp(p, "/exclude") && query_arg(q, "start", a, sizeof a)) {
        rc = atoi(a) ? zw_start_exclude(api->ser, api->ctrl, 0) : zw_stop_exclude(api->ser, api->ctrl);
    } else if (!strcmp(p, "/ma_config")) {
        /* sensors=a,b | res=elec&divider=D&type=T | param=P&size=S&value=V |
         * refresh=1; always answered with the state read back */
        char err[160] = "", c3[160];
        uint8_t m = api->ctrl->meter_node;
        if (query_arg(q, "sensors", c3, sizeof c3)) {
            rc = zw_ma_set_sensors(api->ser, api->ctrl, c3, err, sizeof err);
        } else if (query_arg(q, "res", a, sizeof a) && query_arg(q, "divider", b, sizeof b)) {
            int type = query_arg(q, "type", c3, sizeof c3) ? atoi(c3) : 0;
            rc = zw_ma_set_divider(api->ser, api->ctrl, a, atof(b), type, err, sizeof err);
        } else if (query_arg(q, "param", a, sizeof a) && query_arg(q, "size", b, sizeof b) &&
                   query_arg(q, "value", c3, sizeof c3)) {
            rc = zw_meter_adapter_config(api->ser, api->ctrl, m, atoi(a), atoi(b), atol(c3));
            if (rc != 0) snprintf(err, sizeof err, "not sent or not delivered");
            else if (zw_config_get(api->ser, api->ctrl, m, atoi(a), 2000) != 0) { rc = -3; snprintf(err, sizeof err, "no read-back"); }
            else if ((long)api->ctrl->nodes[m].cfg[atoi(a)].value != atol(c3)) { rc = -3; snprintf(err, sizeof err, "reads back different"); }
        } else if (query_arg(q, "refresh", a, sizeof a)) {
            if (m && api->ctrl->nodes[m].present) {
                api->ctrl->nodes[m].mfr_id = -1;
                rc = zw_ma_identify(api->ser, api->ctrl, m) ? 0 : -1;
            }
            if (rc) snprintf(err, sizeof err, "model not known");
        } else {
            reply(fd, 400, "{\"err\":\"bad arguments\"}");
            return;
        }
        if (api->ctrl->store_dirty && api->store_path) {
            api->ctrl->store_dirty = 0;
            zw_store_save(api->store_path, api->ctrl);
        }
        answer_ma_config(api, out, sizeof out, rc == 0, err);
        reply(fd, 200, out);
        return;
    } else if (!strcmp(p, "/health")) {
        /* node=N, or no node: the meter adapter. Blocks while the NOPs go out (up to a minute). */
        int node = query_arg(q, "node", a, sizeof a) ? atoi(a) : api->ctrl->meter_node;
        if (node < 1 || node > ZW_MAX_NODES) { reply(fd, 400, "{\"err\":\"bad arguments\"}"); return; }
        int sent = 0; long avg = -1;
        int h = zw_node_health(api->ser, api->ctrl, (uint8_t)node, &sent, &avg);
        char hb[160];
        if (h < 0) snprintf(hb, sizeof hb, "{\"ok\":0,\"node\":%d,\"err\":\"not possible now\"}", node);
        else snprintf(hb, sizeof hb, "{\"ok\":1,\"node\":%d,\"health\":%d,\"sent\":%d,\"avg_ms\":%ld}", node, h, sent, avg);
        reply(fd, 200, hb);
        return;
    } else if (!strcmp(p, "/remove_failed") && query_arg(q, "node", a, sizeof a)) {
        int node = atoi(a);
        if (node < 1 || node > ZW_MAX_NODES) { reply(fd, 400, "{\"err\":\"bad arguments\"}"); return; }
        rc = zw_remove_failed(api->ser, api->ctrl, (uint8_t)node);
        if (rc == -2) { reply(fd, 200, "{\"ok\":0,\"err\":\"alive\"}"); return; }
    } else {
        reply(fd, 400, "{\"err\":\"bad arguments\"}");
        return;
    }
    reply(fd, 200, rc == 0 ? "{\"ok\":1}" : "{\"ok\":0}");
}

int zw_api_poll(zw_api_t *api, int timeout_ms) {
    if (!api || api->listen_fd < 0) return -1;
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(api->listen_fd, &rfds);
    struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    if (select(api->listen_fd + 1, &rfds, NULL, NULL, &tv) <= 0) return 0;
    int fd = accept(api->listen_fd, NULL, NULL);
    if (fd < 0) return 0;
    /* the request line, with a short wait: a local client sends it at once */
    char req[1024];
    size_t got = 0;
    long until = zw_now_ms() + 1000;
    while (got + 1 < sizeof req && !memchr(req, '\n', got) && zw_now_ms() < until) {
        fd_set r2;
        FD_ZERO(&r2);
        FD_SET(fd, &r2);
        struct timeval t2 = { 0, 100000 };
        if (select(fd + 1, &r2, NULL, NULL, &t2) <= 0) continue;
        ssize_t n = read(fd, req + got, sizeof req - 1 - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    req[got] = 0;
    char method[8], path[512];
    if (sscanf(req, "%7s %511s", method, path) == 2 && !strcmp(method, "GET")) handle(api, fd, path);
    else reply(fd, 400, "{\"err\":\"GET only\"}");
    close(fd);
    return 1;
}
