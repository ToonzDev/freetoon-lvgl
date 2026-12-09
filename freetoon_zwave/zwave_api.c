/*
 * zwave_api.c: the driver's local HTTP API for FreeToon (zwave_own.c), on
 * 127.0.0.1 only. One request per connection, answered from the main loop
 * (no threads): the controller state is only touched there.
 *
 *   GET /nodes                      {"nodes":[{node, uuid, name, generic, state, power_w, has_meter,
 *                                   meter_adapter (1 = the Eneco meter adapter)}]}
 *   GET /meters                     {"readings":[{node, ep, type, rate, unit, value, age_s}]}
 *   GET /mgmt                       {"mode":..., "result":..., "node":...}  (include / exclude)
 *   GET /switch?node=N&on=0|1       driver mode only
 *   GET /rename?node=N&name=X       driver mode only (name URL-encoded)
 *   GET /heal                       driver mode only
 *   GET /include?start=1|0          driver mode only
 *   GET /exclude?start=1|0          driver mode only
 *   GET /remove_failed?node=N       driver mode only: a node that no longer
 *                                   answers; {"ok":0,"err":"alive"} when it does
 *   GET /ma_config?param=P&size=S&value=V
 *                                   driver mode only: one configuration parameter
 *                                   (0..3) of the meter adapter, as hdrv_p1 sets it
 *                                   (zw_meter_adapter_config); for device tests
 * Read-only mode (the probe) answers the others with 403.
 */
#define _GNU_SOURCE
#include "zwave_api.h"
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
            "\"listening\":%d,\"state\":%d,\"power_w\":%s,\"has_meter\":%d,\"meter_adapter\":%d}",
            first ? "" : ",", i, uuid, name, nd->generic_type, nd->specific_type,
            nd->listening, nd->state, pw, nd->nrd > 0,
            i == api->ctrl->meter_node || nd->mtm);
        first = 0;
    }
    snprintf(out + o, n - o, "]}");
}

static void answer_meters(zw_api_t *api, char *out, size_t n) {
    static const char *const TYPE[] = { "?", "electric", "gas", "water" };
    static const char *const RATE[] = { "import", "import", "export", "?" };
    size_t o = (size_t)snprintf(out, n, "{\"readings\":[");
    int first = 1;
    long now = (long)time(NULL);
    for (int i = 1; i <= ZW_MAX_NODES; i++) {
        const zw_node_t *nd = &api->ctrl->nodes[i];
        for (int k = 0; k < nd->nrd && o + 200 < n; k++) {
            const zw_reading_t *r = &nd->rd[k];
            o += (size_t)snprintf(out + o, n - o,
                "%s{\"node\":%d,\"ep\":%u,\"type\":\"%s\",\"rate\":\"%s\",\"unit\":\"%s\",\"value\":%.3f,\"age_s\":%ld}",
                first ? "" : ",", i, r->ep, r->meter_type <= 3 ? TYPE[r->meter_type] : "?",
                RATE[r->rate & 3], zw_reading_unit(r), r->value, now - r->at);
            first = 0;
        }
    }
    snprintf(out + o, n - o, "]}");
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
    int write_op = !strcmp(p, "/switch") || !strcmp(p, "/rename") || !strcmp(p, "/heal") ||
                   !strcmp(p, "/include") || !strcmp(p, "/exclude") || !strcmp(p, "/remove_failed") ||
                   !strcmp(p, "/ma_config");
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
    } else if (!strcmp(p, "/ma_config") && query_arg(q, "param", a, sizeof a) && query_arg(q, "size", b, sizeof b)) {
        char c3[24];
        if (!query_arg(q, "value", c3, sizeof c3)) { reply(fd, 400, "{\"err\":\"bad arguments\"}"); return; }
        rc = zw_meter_adapter_config(api->ser, api->ctrl, api->ctrl->meter_node, atoi(a), atoi(b), atol(c3));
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
