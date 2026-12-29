/*
 * Background poller for the HomeWizard devices on the LAN: the P1 meter, the
 * water meter (or instead oepi-loepi's ToonWater sensor), up to two kWh meters
 * on PV inverters and up to HW_SOCKET_MAX Energy Sockets. Their addresses come
 * from settings (p1_elec_host, p1_water_host, toonwater_host, hw_kwh_host,
 * hw_kwh2_host, hw_socket_host[]) so no personal IP is baked into the binary;
 * a device is skipped when its host is empty. One thread (hw_thread), 2 s tick.
 *
 * The HomeWizard devices expose GET /api/v1/data returning a flat JSON object.
 * We parse the handful of fields we need with strstr/strtod; no JSON
 * library dependency.
 */
#include "homewizard.h"
#include "strutil.h"
#include "meteradapter.h"
#include "rrd_push.h"
#include "hist.h"
#include "settings.h"
#include "canonical_state.h"
#include "http.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <time.h>
#include <math.h>
#include <sys/time.h>   /* struct timeval — not transitively pulled in by sys/socket.h under musl/emscripten */
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "gas_rewrite.h"
#include "hist_late.h"
#include "hist_retry.h"
#include "energy_loggers.h"   /* the source of each value */
#include "gas_flow.h"
#include "flow_avg.h"

hw_state_t hw_state = {0};

static pthread_mutex_t g_hw_state_mtx = PTHREAD_MUTEX_INITIALIZER;

void homewizard_lock(void) {
    pthread_mutex_lock(&g_hw_state_mtx);
}

void homewizard_unlock(void) {
    pthread_mutex_unlock(&g_hw_state_mtx);
}

hw_socket_t hw_sockets[HW_SOCKET_MAX];

/* Plain HTTP/1.0 to a HomeWizard device (local API v1, port 80). `ip` must be
 * an IPv4 address. `body` NULL = GET, otherwise PUT with a JSON body. */
#ifdef SIM
/* Mock meters for the simulator (also the VNC sim): an address 192.168.99.x answers without a network.
 *   .40 - .49  a HomeWizard water meter (142,386 m3, it rises a little)
 *   .60 - .69  a HomeWizard kWh meter at an inverter (.60 about 1240 W, .61 about 880 W, others 500 W; it moves)
 *   others     no answer (to see "Geen antwoord")
 * Settings > Water and Settings > Zon then work as with real meters: add, the probe, the status, the values. */
static int sim_mock(const char * ip, const char * path, char * out, size_t outsz) {
    if (strncmp(ip, "192.168.99.", 11)) return 1;            /* not a mock address: the real network */
    int o = atoi(ip + 11);
    long t = (long)time(NULL);
    const char * hdr = "HTTP/1.0 200 OK\r\nContent-Type: application/json\r\n\r\n";
    if (o >= 40 && o <= 49) {
        if (!strcmp(path, "/api")) snprintf(out, outsz, "%s{\"product_type\":\"HWE-WTR\",\"api_version\":\"v1\"}", hdr);
        else snprintf(out, outsz, "%s{\"total_liter_m3\":%.3f,\"active_liter_lpm\":%.1f}", hdr,
                      142.386 + (double)(t % 86400) / 86400.0 * 0.2, (t / 60) % 10 == 0 ? 6.5 : 0.0);
        return 0;
    }
    if (o >= 60 && o <= 69) {
        double base = o == 60 ? 1240 : o == 61 ? 880 : 500, w = base + (double)((t * 7 + o) % 41) - 20;
        if (!strcmp(path, "/api")) snprintf(out, outsz, "%s{\"product_type\":\"HWE-KWH1\",\"api_version\":\"v1\"}", hdr);
        else snprintf(out, outsz, "%s{\"active_power_w\":%.0f,\"total_power_import_kwh\":0.1,\"total_power_export_kwh\":%.3f}", hdr,
                      -w, 8123.4 + (double)o + (double)(t % 86400) / 3600.0 * base / 1000.0);
        return 0;
    }
    return -1;
}
#endif
static int http_req(const char * ip, const char * path, const char * body,
                    char * out, size_t outsz) {
#ifdef SIM
    { int m = sim_mock(ip, path, out, outsz); if (m <= 0) return m; }
#endif
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(80);
#ifdef SIM
    { const char * p = getenv("HW_SIM_PORT");   /* fake devices need no root */
      if (p && atoi(p) > 0) a.sin_port = htons((uint16_t)atoi(p)); }
#endif
    /* "a.b.c.d" or "a.b.c.d:port" (a device behind a proxy, or a stand-in
     * meter on the Toon itself, where :80 is taken) */
    char addr[48];
    snprintf(addr, sizeof addr, "%s", ip);
    char * colon = strchr(addr, ':');
    if (colon) {
        *colon = 0;
        int port = atoi(colon + 1);
        if (port <= 0 || port > 65535) { close(s); return -1; }
        a.sin_port = htons((uint16_t)port);
    }
    if (inet_pton(AF_INET, addr, &a.sin_addr) != 1) { close(s); return -1; }
    struct timeval tv = {.tv_sec = 3, .tv_usec = 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (connect(s, (struct sockaddr*)&a, sizeof(a)) != 0) { close(s); return -1; }
    char req[384];
    int n = body
        ? snprintf(req, sizeof(req),
            "PUT %s HTTP/1.0\r\nHost: %s\r\nContent-Type: application/json\r\n"
            "Content-Length: %u\r\nConnection: close\r\n\r\n%s",
            path, ip, (unsigned)strlen(body), body)
        : snprintf(req, sizeof(req),
            "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", path, ip);
    if (n <= 0 || n >= (int)sizeof req) { close(s); return -1; }
    if (send(s, req, n, 0) != n) { close(s); return -1; }
    size_t got = 0;
    while (got < outsz - 1) {
        ssize_t k = recv(s, out + got, outsz - 1 - got, 0);
        if (k <= 0) break;
        got += (size_t)k;
    }
    out[got] = 0;
    close(s);
    return 0;
}

static int http_get(const char * ip, const char * path, char * out, size_t outsz) {
    return http_req(ip, path, NULL, out, outsz);
}

/* Find "key": <number> and return parsed double. Returns dflt if missing. */
static double parse_num(const char * json, const char * key, double dflt) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char * p = strstr(json, needle);
    if (!p) return dflt;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 'n') return dflt;   /* null */
    return strtod(p, NULL);
}

/* --- trailing-60-min gas usage, derived from the cumulative total_gas_m3 ---
 * The P1 only exposes a cumulative counter, so keep ~1-minute snapshots in a
 * ring and report the consumption over the trailing hour. While the ring hasn't
 * yet spanned a full hour we report the delta over whatever window we have (an
 * under-estimate that self-corrects as the ring fills) — deliberately NOT
 * extrapolated, so an early short window can't spike a consumer's auto-scale. */
#define GAS_RING_N 64
static struct { long t; float m3; } gas_ring[GAS_RING_N];
static int  gas_ring_head = 0, gas_ring_count = 0;
static long gas_ring_last_t = 0;

static void gas_hour_update(float gas_now) {
    if (gas_now <= 0) { hw_state.gas_hour_m3 = 0; return; }  /* no gas meter read */
    long now = time(NULL);
    /* Reading went down: a new meter (counter restarted near 0). The old
     * snapshots belong to the other meter, so start the window over instead
     * of reporting 0 for the next hour. */
    if (gas_ring_count > 0) {
        int last = (gas_ring_head - 1 + GAS_RING_N) % GAS_RING_N;
        if (gas_now < gas_ring[last].m3 - 0.001f) {
            fprintf(stderr, "[hw] gas reading dropped %.3f -> %.3f m3 (new meter?): hourly window reset\n",
                    gas_ring[last].m3, gas_now);
            gas_ring_head = gas_ring_count = 0;
            gas_ring_last_t = 0;
        }
    }
    if (gas_ring_last_t == 0 || now - gas_ring_last_t >= 55) {  /* ~1/min */
        gas_ring[gas_ring_head].t  = now;
        gas_ring[gas_ring_head].m3 = gas_now;
        gas_ring_head = (gas_ring_head + 1) % GAS_RING_N;
        if (gas_ring_count < GAS_RING_N) gas_ring_count++;
        gas_ring_last_t = now;
    }
    if (gas_ring_count < 2) { hw_state.gas_hour_m3 = 0; return; }
    long cutoff = now - 3600;
    int oldest = (gas_ring_head - gas_ring_count + GAS_RING_N) % GAS_RING_N;
    /* newest sample that is still at/older than 1h ago; else the oldest we have */
    int ref = oldest;
    for (int k = 0; k < gas_ring_count; k++) {
        int i = (oldest + k) % GAS_RING_N;
        if (gas_ring[i].t <= cutoff) ref = i; else break;
    }
    float delta = gas_now - gas_ring[ref].m3;
    if (delta < 0) delta = 0;          /* counter reset / rollover guard */
    hw_state.gas_hour_m3 = delta;
}

/* Gas from the P1's "external" device list:
 *   "external":[{"unique_id":"..","type":"gas_meter","timestamp":251113101500,
 *                "value":2569.646,"unit":"m3"}, {...water_meter...}]
 * HomeWizard calls the flat total_gas_m3 deprecated in favour of this list,
 * and it can be null while the list has the reading. Returns the gas meter
 * with the newest timestamp (a replaced meter can leave an old entry), or
 * -1 when there is none; *ts_out gets its timestamp (YYMMDDhhmmss). */
static double parse_external_gas(const char * json, double * ts_out) {
    double best = -1, best_ts = -1;
    const char * p = json;
    while ((p = strstr(p, "\"gas_meter\"")) != NULL) {
        /* the enclosing {...} of this entry (entries are flat objects) */
        const char * obj = p;
        while (obj > json && *obj != '{') obj--;
        const char * end = strchr(p, '}');
        p += 11;
        if (*obj != '{' || !end) continue;
        char entry[320];
        size_t n = (size_t)(end - obj);
        if (n >= sizeof entry) continue;
        memcpy(entry, obj, n);
        entry[n] = 0;
        /* must be the type field, not e.g. a unique_id that happens to match */
        if (!strstr(entry, "\"type\":\"gas_meter\"") && !strstr(entry, "\"type\": \"gas_meter\"")) continue;
        double v  = parse_num(entry, "value", -1);
        double ts = parse_num(entry, "timestamp", 0);
        if (v > 0 && ts >= best_ts) { best = v; best_ts = ts; }
    }
    if (ts_out) *ts_out = best_ts;
    return best;
}

/* 5-minute gas flow from the meter's own reading stamps (gas_flow.h) */
static gas_flow_t s_gas_flow;

static void poll_p1(void) {
    if (!settings.enable_p1_elec || !settings.p1_elec_host[0]) { hw_state.connected_p1 = 0; return; }
    hw_state.polled_p1 = 1;             /* a poll is being attempted */
    static char body[4096];
    if (http_get(settings.p1_elec_host, "/api/v1/data", body, sizeof(body)) != 0) {
        hw_state.connected_p1 = 0;
        return;
    }
    const char * j = strstr(body, "\r\n\r\n");
    j = j ? j + 4 : body;
    if (!strstr(j, "active_power_w")) {
        hw_state.connected_p1 = 0;
        return;
    }
    homewizard_lock();
    hw_state.power_w          = (float)parse_num(j, "active_power_w",         0);
    hw_state.kwh_import_t1    = (float)parse_num(j, "total_power_import_t1_kwh", 0);
    hw_state.kwh_import_t2    = (float)parse_num(j, "total_power_import_t2_kwh", 0);
    hw_state.kwh_import_total = (float)parse_num(j, "total_power_import_kwh", 0);
    hw_state.kwh_export_total = (float)parse_num(j, "total_power_export_kwh", 0);
    hw_state.kwh_export_t1    = (float)parse_num(j, "total_power_export_t1_kwh", 0);
    hw_state.kwh_export_t2    = (float)parse_num(j, "total_power_export_t2_kwh", 0);
    hw_state.tariff           = (int)  parse_num(j, "active_tariff",          1);
    double gas_m3 = parse_num(j, "total_gas_m3", 0);
    double gas_stamp = parse_num(j, "gas_timestamp", 0);
    if (gas_m3 <= 0) {                       /* missing / null: use the external list */
        double ext_ts = 0;
        double ext = parse_external_gas(j, &ext_ts);
        if (ext > 0) { gas_m3 = ext; gas_stamp = ext_ts; }
    }
    hw_state.gas_m3           = (float)gas_m3;
    gas_flow_feed(&s_gas_flow, gas_m3, gas_flow_meter_ts(gas_stamp));
    gas_hour_update(hw_state.gas_m3);
    hw_state.voltage_l1_v     = (float)parse_num(j, "active_voltage_l1_v",    0);
    hw_state.current_l1_a     = (float)parse_num(j, "active_current_a",       0);
    hw_state.connected_p1     = 1;
    homewizard_unlock();
    canonical_state_notify(CSTATE_EVT_ENERGY);
}

/* Track per-pour session totals. session_start_m3 is captured the moment
 * flow rises above zero; session_l keeps the running delta. When flow stays
 * zero for the full grace window the session is finalised but kept visible
 * for an additional fade window so the UI can display "+X.X L" briefly. */
static float session_start_m3 = 0;
static int   session_zero_seconds = 0;
#define WATER_SESSION_GRACE_S 20   /* zero-flow seconds before we close   */
#define WATER_SESSION_FADE_S  60   /* keep "+X L" visible this long after */
#define WATER_POLL_INTERVAL_S 2    /* HomeWizard HWE-WTR */
/* oepi-loepi's ToonWater sensor is an ESP8266: like the HWE-P1 (see hw_thread)
 * it has a tiny lwIP socket table, so a fresh connection every 2 s risks
 * hanging it. ToonWater itself polls every 10 s; 6 s keeps the tap readout
 * responsive. Must be a multiple of the 2 s loop. */
#define TOONWATER_POLL_INTERVAL_S 6

/* Previous-poll total. Used to detect flow by diffing the cumulative
 * counter (which ticks per litre and is reliable down to 1 L pours) —
 * the device's "active_liter_lpm" field needs the flow to stay above
 * ~0.5 L/min for ~10 s before it registers, so trickle pours and a
 * just-opened tap stay invisible if we trust it alone. */
static float prev_total_m3 = -1.0f;

static void water_disconnected(void) {
    hw_state.connected_water = 0;
    /* Zero the live flow too — otherwise the home tile keeps the stale L/min
     * reading (and its spinner) up indefinitely until the meter comes back. */
    hw_state.water_lpm = 0;
}

/* A new water reading (cumulative m³ + the device's own L/min), polled every
 * interval_s seconds: derive the flow, update the tap session. Shared by the
 * HomeWizard HWE-WTR and the ToonWater sensor. */
static void water_update(float new_total_m3, float device_lpm, int interval_s);

static void poll_water(void) {
    if (!settings.enable_p1_water || !settings.p1_water_host[0]) {
        water_disconnected();
        return;
    }
    hw_state.polled_water = 1;          /* a poll is being attempted */
    /* Problems are logged once per kind (user report: water stayed 0 and
     * the log said nothing): no answer, or an answer without the reading. */
    static int wlog = -1;               /* -1 nothing yet, 0 reading, 1 no answer, 2 bad reply */
    static char body[2048];
    if (http_get(settings.p1_water_host, "/api/v1/data", body, sizeof(body)) != 0) {
        if (wlog != 1) {
            wlog = 1;
            fprintf(stderr, "[hw] water meter http://%s/api/v1/data: no answer "
                    "(address? Local API on in the HomeWizard app? a water meter on batteries "
                    "may only answer while on USB power)\n", settings.p1_water_host);
        }
        water_disconnected();
        return;
    }
    const char * j = strstr(body, "\r\n\r\n");
    j = j ? j + 4 : body;
    if (!strstr(j, "total_liter_m3")) {
        if (wlog != 2) {
            wlog = 2;
            char head[100];
            str_copy(head, sizeof head, j);
            for (char * c = head; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
            fprintf(stderr, "[hw] water meter %s: reply without total_liter_m3 (not a water meter?): %s\n",
                    settings.p1_water_host, head);
        }
        hw_state.connected_water = 0;
        return;
    }
    float tot = (float)parse_num(j, "total_liter_m3", 0), lpm = (float)parse_num(j, "active_liter_lpm", 0);
    if (wlog != 0) {
        wlog = 0;
        fprintf(stderr, "[hw] water meter %s: reading, total %.3f m3, now %.1f l/min%s\n",
                settings.p1_water_host, (double)tot, (double)lpm,
                tot <= 0.0f ? " (total 0: is the starting meter reading set in the HomeWizard app?)" : "");
    }
    water_update(tot, lpm, WATER_POLL_INTERVAL_S);
}

/* kWh meter (HWE-KWH1/3, SDM230/630) on the PV inverter. Its active_power_w
 * sign depends on how it is wired (production is usually negative), so the
 * Solar tile gets the magnitude. */
/* One meter: 1 = read, *w = |active_power_w|. */
static int read_kwh_meter(const char * host, float * w, double * total_wh) {
    static char body[2048];
    if (http_get(host, "/api/v1/data", body, sizeof(body)) != 0) return 0;
    const char * j = strstr(body, "\r\n\r\n");
    j = j ? j + 4 : body;
    if (!strstr(j, "active_power_w")) return 0;
    double v = parse_num(j, "active_power_w", 0);
    *w = (float)(v < 0 ? -v : v);
    double imp = strstr(j, "total_power_import_kwh") ? parse_num(j, "total_power_import_kwh", -1) : -1;
    double exp = strstr(j, "total_power_export_kwh") ? parse_num(j, "total_power_export_kwh", -1) : -1;
    double t = imp > exp ? imp : exp;
    *total_wh = t >= 0 ? t * 1000.0 : -1;
    return 1;
}

/* Up to two kWh meters (two PV systems): the Solar tile gets the sum. A
 * meter that doesn't answer counts as 0 W as long as the other one does. */
static void poll_kwh(void) {
    const char * h1 = settings.hw_kwh_host, * h2 = settings.hw_kwh2_host;
    if (!h1[0] && !h2[0]) { hw_state.connected_kwh = 0; hw_state.polled_kwh = 0; return; }
    hw_state.polled_kwh = 1;
    float w1 = 0, w2 = 0;
    double t1 = -1, t2 = -1;
    int ok1 = h1[0] && read_kwh_meter(h1, &w1, &t1);
    int ok2 = h2[0] && read_kwh_meter(h2, &w2, &t2);
    hw_state.kwh1_total_wh = ok1 ? t1 : -1;
    hw_state.kwh2_total_wh = ok2 ? t2 : -1;
    hw_state.kwh1_power_w  = ok1 ? w1 : 0;
    hw_state.kwh2_power_w  = ok2 ? w2 : 0;
    if (!ok1 && !ok2) { hw_state.connected_kwh = 0; return; }
    hw_state.kwh_power_w   = (ok1 ? w1 : 0) + (ok2 ? w2 : 0);
    hw_state.connected_kwh = 1;
    canonical_state_notify(CSTATE_EVT_ENERGY);
}

/* Energy Socket: GET /api/v1/data (active_power_w) + GET /api/v1/state
 * ({"power_on":true,"switch_lock":false,"brightness":255}). */
static volatile int s_socket_pending[HW_SOCKET_MAX];   /* a PUT is in flight */

static void poll_socket(int i) {
    hw_socket_t * S = &hw_sockets[i];
    const char * ip = settings.hw_socket_host[i];
    if (!ip[0]) { S->polled = 0; S->connected = 0; return; }
    S->polled = 1;
    char body[1536];
    if (http_get(ip, "/api/v1/data", body, sizeof body) != 0 || !strstr(body, "active_power_w")) {
        S->connected = 0;
        return;
    }
    const char * j = strstr(body, "\r\n\r\n");
    j = j ? j + 4 : body;
    S->power_w = (float)parse_num(j, "active_power_w", 0);
    /* Lifetime kWh counter, for the socket's hcb_rrd history. */
    if (strstr(j, "\"total_power_import_kwh\""))
        { S->total_kwh = parse_num(j, "total_power_import_kwh", 0); S->have_total = 1; }
    else if (strstr(j, "\"total_power_import_t1_kwh\""))
        { S->total_kwh = parse_num(j, "total_power_import_t1_kwh", 0); S->have_total = 1; }
    /* Serial (GET /api), once per host: it names the logger, so the history
     * survives a new IP address. */
    if (strcmp(S->host_seen, ip) != 0) {
        snprintf(S->host_seen, sizeof S->host_seen, "%s", ip);
        S->serial[0] = 0; S->serial_tries = 0;
    }
    if (!S->serial[0] && S->serial_tries < 5) {
        S->serial_tries++;
        if (http_get(ip, "/api", body, sizeof body) == 0) {
            const char * s = strstr(body, "\"serial\"");
            if (s && (s = strchr(s + 8, '"'))) {
                s++;
                size_t n = strcspn(s, "\"");
                if (n > 0 && n < sizeof S->serial) {
                    memcpy(S->serial, s, n); S->serial[n] = 0;
                    for (char * c = S->serial; *c; c++)   /* logger-name safe */
                        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z'))) *c = '_';
                }
            }
        }
    }
    if (s_socket_pending[i]) { S->connected = 1; return; }   /* don't undo a switch */
    if (http_get(ip, "/api/v1/state", body, sizeof body) != 0) { S->connected = 0; return; }
    const char * p = strstr(body, "\"power_on\":");
    if (p) {
        p += 11;
        while (*p == ' ') p++;
        S->on = (*p == 't');
    }
    S->connected = 1;
}

typedef struct { int i; int on; } sock_cmd_t;

static void * socket_set_thread(void * arg) {
    sock_cmd_t c = *(sock_cmd_t *)arg;
    free(arg);
    char ip[sizeof settings.hw_socket_host[0]];
    snprintf(ip, sizeof ip, "%s", settings.hw_socket_host[c.i]);
    char out[512];
    int rc = http_req(ip, "/api/v1/state", c.on ? "{\"power_on\":true}" : "{\"power_on\":false}",
                      out, sizeof out);
    if (rc != 0 || !strstr(out, "power_on")) {
        fprintf(stderr, "[hw] socket %d switch failed\n", c.i);
        hw_sockets[c.i].on = !c.on;          /* show the real state again */
    }
    s_socket_pending[c.i] = 0;
    return NULL;
}

void homewizard_socket_set_async(int i, int on) {
    if (i < 0 || i >= HW_SOCKET_MAX) return;
    if (settings.client_mode) {
        /* A client switches through its master (POST /api/hw/socket). */
        extern int client_link_socket_set(int i, int on);
        if (!hw_sockets[i].remote_present) return;
        hw_sockets[i].on = on ? 1 : 0;           /* optimistic; next state frame confirms */
        client_link_socket_set(i, on);
        return;
    }
    if (!settings.hw_socket_host[i][0]) return;
    if (s_socket_pending[i]) return;
    sock_cmd_t * c = malloc(sizeof *c);
    if (!c) return;
    c->i = i; c->on = on ? 1 : 0;
    s_socket_pending[i] = 1;
    hw_sockets[i].on = c->on;                /* optimistic */
    pthread_t t;
    if (pthread_create(&t, NULL, socket_set_thread, c) != 0) {
        free(c);
        s_socket_pending[i] = 0;
        return;
    }
    pthread_detach(t);
}

int homewizard_socket_present(int i) {
    if (i < 0 || i >= HW_SOCKET_MAX) return 0;
    return settings.client_mode ? hw_sockets[i].remote_present : settings.hw_socket_host[i][0] != 0;
}

const char * homewizard_socket_name(int i) {
    if (i < 0 || i >= HW_SOCKET_MAX) return "";
    if (settings.client_mode) return hw_sockets[i].remote_name;
    return settings.hw_socket_name[i][0] ? settings.hw_socket_name[i] : settings.hw_socket_host[i];
}

int homewizard_socket_count(void) {
    int n = 0;
    for (int i = 0; i < HW_SOCKET_MAX; i++) if (homewizard_socket_present(i)) n++;
    return n;
}

/* "key":"123" or "key":123 → number; dflt if missing. The ToonWater sensor
 * quotes its numbers, and one firmware drops the opening quote of a value
 * ("pulselength":13693") — skipping an optional quote copes with both. */
static double parse_num_q(const char * json, const char * key, double dflt) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char * p = strstr(json, needle);
    if (!p) return dflt;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '"') p++;
    char * e;
    double v = strtod(p, &e);
    return (e == p) ? dflt : v;
}

/* oepi-loepi's ToonWater sensor: GET http://<host>/water.html →
 *   {"waterflow":"0","waterquantity":"1294748","today":"48",...,"leakdetect":"0"}
 * waterflow in L/min, waterquantity = meter reading in litres. */
int water_choice(void) {
    if (settings.water_src >= 0 && settings.water_src <= 2) return settings.water_src;
    if (settings.toonwater_host[0]) return 2;                 /* not chosen in the window: as it always worked */
    if (settings.enable_p1_water && settings.p1_water_host[0]) return 1;
    return 0;
}
int water_enabled(void) {
    switch (water_choice()) {
        case 1:  return settings.enable_p1_water;
        case 2:  return settings.toonwater_host[0] != 0;
        default: return 0;
    }
}

/* Does a HomeWizard device answer at ip? GET /api gives {"product_type":...,"api_version":...}. Blocking (a few
 * seconds at most): for the Integraties window's "Toevoegen", on a thread. */
int homewizard_probe(const char * ip) {
    if (!ip || !ip[0]) return 0;
    static char body[1024];   /* one probe at a time (the window waits for it) */
    if (http_get(ip, "/api", body, sizeof body) != 0) return 0;
    return strstr(body, "api_version") != NULL || strstr(body, "product_type") != NULL;
}

/* Log a ToonWater problem once per kind (not every poll). */
static void toonwater_log(int kind, const char * url, const char * why) {
    static int last = 0;                        /* 0 = reading: a first success is not news */
    if (kind == last) return;
    last = kind;
    if (kind) fprintf(stderr, "[hw] ToonWater %s: %s\n", url, why);
    else      fprintf(stderr, "[hw] ToonWater %s: reading again\n", url);
}

static void poll_toonwater(void) {
    hw_state.polled_water = 1;
    char url[96];
    snprintf(url, sizeof url, "http://%s/water.html", settings.toonwater_host);
    static char body[1024];
    if (http_fetch_to(url, body, sizeof body, 4) != 0) {
        toonwater_log(1, url, "no answer (address? sensor on the network?)");
        water_disconnected();
        return;
    }
    if (!strstr(body, "\"waterquantity\"")) {
        char head[60];
        str_copy(head, sizeof head, body);
        for (char * c = head; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
        char why[120];
        snprintf(why, sizeof why, "answer without \"waterquantity\": %s", head);
        toonwater_log(2, url, why);
        water_disconnected();
        return;
    }
    double litres = parse_num_q(body, "waterquantity", -1);
    if (litres < 0) { toonwater_log(3, url, "waterquantity is not a number"); water_disconnected(); return; }
    toonwater_log(0, url, "");
    water_update((float)(litres / 1000.0), (float)parse_num_q(body, "waterflow", 0),
                 TOONWATER_POLL_INTERVAL_S);
}

static void water_update(float new_total_m3, float device_lpm, int interval_s) {
    /* Delta-derived flow: litres since last poll → L/min. Picks up tiny
     * pours the device's smoothed lpm misses entirely. The device's own
     * lpm wins when it's larger (heavy flow ramping up faster than the
     * poll tick resolves). */
    float derived_lpm = 0;
    if (prev_total_m3 >= 0 && new_total_m3 >= prev_total_m3) {
        float dl = (new_total_m3 - prev_total_m3) * 1000.0f;   /* litres */
        derived_lpm = dl * (60.0f / (float)interval_s);
    }
    prev_total_m3 = new_total_m3;

    float shown_lpm = (device_lpm > derived_lpm) ? device_lpm : derived_lpm;

    /* Demo override: if /tmp/demo_water exists with a number, treat it as the
     * live L/min (on a Toon without /tmp the file is simply never there).
     * Used only to record marketing GIFs without needing a tap
     * physically open. Delete the file to return to real readings. */
    {
        FILE * df = fopen("/tmp/demo_water", "r");
        if (df) {
            float v;
            if (fscanf(df, "%f", &v) == 1) shown_lpm = v;
            fclose(df);
        }
    }

    homewizard_lock();
    hw_state.water_total_m3  = new_total_m3;
    hw_state.connected_water = 1;
    hw_state.water_lpm = shown_lpm;

    /* Session bookkeeping. The "flowing now?" test is shown_lpm > 0.05
     * rather than device_lpm, so a single litre poured between two polls
     * starts a session and the per-pour litre count starts ticking
     * immediately instead of after the device's lpm field catches up. */
    if (shown_lpm > 0.05f) {
        if (!hw_state.water_session_active) {
            session_start_m3 = hw_state.water_total_m3;
            hw_state.water_session_active = 1;
            hw_state.water_session_age_s = 0;
        }
        hw_state.water_session_l =
            (hw_state.water_total_m3 - session_start_m3) * 1000.0f;
        if (hw_state.water_session_l < 0) hw_state.water_session_l = 0;
        session_zero_seconds = 0;
    } else if (hw_state.water_session_active) {
        /* Flow stopped — wait the grace window before closing the session. */
        session_zero_seconds += interval_s;
        if (session_zero_seconds >= WATER_SESSION_GRACE_S) {
            hw_state.water_session_active = 0;
            hw_state.water_session_age_s = 0;
        }
    } else if (hw_state.water_session_l > 0) {
        /* Session closed; fade out the "+X L" display. */
        hw_state.water_session_age_s += interval_s;
        if (hw_state.water_session_age_s >=
            WATER_SESSION_GRACE_S + WATER_SESSION_FADE_S) {
            hw_state.water_session_l = 0;
            hw_state.water_session_age_s = 0;
        }
    }
    homewizard_unlock();
}

/* Bin start helpers — round a timestamp down to the start of the current
   5-min / hour / day window. hcb_rrd expects the sample timestamp to land
   on a bin boundary. */
static long bin_5min(long ts) { return ts - (ts % 300); }
static long bin_hour(long ts) { return ts - (ts % 3600); }
static long bin_day(long ts)  { return ts - (ts % 86400); }

/* ---- the tariff swap of 1.0.37 and older: repair the history once ----
 * Up to 1.0.37 push_to_rrd wrote tariff 1 (low, 1.8.1) to elec_quantity_nt (normal) and
 * tariff 2 to _lt; energy.c, the meter adapter and hcb_rrd itself use nt = normal. Totals
 * were right, the normal/low split was swapped. Before the first write with the right
 * mapping, the history is swapped back: in each archive the newest stretch FreeToon wrote,
 * walking back from the newest point until the two counters cross (where an earlier
 * source, e.g. a meter adapter, wrote them the right way round). Only when the newest
 * point really is swapped (nt is nearer tariff 1 now than tariff 2). Done once per
 * archive: the marker file lists the archives that are done. */
#define HW_TARIFF_MARK "/mnt/data/toonui_hw_tariff_fixed"
static int tariff_mark_has(const char * arch) {
    FILE * f = fopen(HW_TARIFF_MARK, "r");
    if (!f) return 0;
    char line[32];
    int has = 0;
    while (!has && fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; has = !strcmp(line, arch); }
    fclose(f);
    return has;
}
static void tariff_mark_add(const char * arch) {
    FILE * f = fopen(HW_TARIFF_MARK, "a");
    if (f) { fprintf(f, "%s\n", arch); fclose(f); }
}
/* 0 = done (or nothing to do), -1 = history not reachable now (try again later) */
static int tariff_fix_archive(const char * arch, long span_s, long step_s) {
    if (tariff_mark_has(arch)) return 0;
    long now = (long)time(NULL);
    int max = (int)(span_s / step_s) + 16;
    hist_pt_t * nt = malloc(sizeof *nt * (size_t)max);
    hist_pt_t * lt = malloc(sizeof *lt * (size_t)max);
    hist_pt_t * a = malloc(sizeof *a * (size_t)max);     /* pairs: nt in a[], lt in b[] */
    hist_pt_t * b = malloc(sizeof *b * (size_t)max);
    int rc = -1;
    if (!nt || !lt || !a || !b) goto out;
    int n1 = hist_read("elec_quantity_nt", arch, now - span_s, now + 2 * step_s, max, nt, HIST_LOCAL | HIST_SLOW);
    int n2 = hist_read("elec_quantity_lt", arch, now - span_s, now + 2 * step_s, max, lt, HIST_LOCAL | HIST_SLOW);
    if (n1 == HIST_EUNREACH || n2 == HIST_EUNREACH) goto out;
    rc = 0;
    int m = 0;
    for (int i = 0, j = 0; i < n1 && j < n2; ) {        /* both archives, same time grid */
        if (nt[i].ts < lt[j].ts) { i++; continue; }
        if (lt[j].ts < nt[i].ts) { j++; continue; }
        if (!isnan(nt[i].v) && !isnan(lt[j].v)) { a[m] = nt[i]; b[m] = lt[j]; m++; }
        i++; j++;
    }
    double t1 = hw_state.kwh_import_t1 * 1000.0, t2 = hw_state.kwh_import_t2 * 1000.0;
    if (m == 0 || !(fabs(a[m - 1].v - t1) < fabs(a[m - 1].v - t2))) {
        fprintf(stderr, "[hw] tariff fix %s: history not swapped (%d points), nothing to do\n", arch, m);
        tariff_mark_add(arch);
        goto out;
    }
    int s0 = 0;
    for (int i = m - 1; i > 0; i--) {
        double straight = fabs(a[i].v - a[i - 1].v) + fabs(b[i].v - b[i - 1].v);
        double cross    = fabs(a[i].v - b[i - 1].v) + fabs(b[i].v - a[i - 1].v);
        if (cross < straight) { s0 = i; break; }          /* before this: written the right way */
    }
    int cnt = m - s0;
    for (int i = 0; i < cnt; i++) {                       /* swapped copies, in nt[] / lt[] */
        nt[i].ts = a[s0 + i].ts; nt[i].v = b[s0 + i].v;
        lt[i].ts = a[s0 + i].ts; lt[i].v = a[s0 + i].v;
    }
    if (hist_write("elec_quantity_nt", arch, nt, cnt) != cnt ||
        hist_write("elec_quantity_lt", arch, lt, cnt) != cnt) {
        fprintf(stderr, "[hw] tariff fix %s: write failed, trying again later\n", arch);
        rc = -1;
        goto out;
    }
    fprintf(stderr, "[hw] tariff fix %s: swapped normal/low back for %d of %d points (from %ld)\n",
            arch, cnt, m, a[s0].ts);
    tariff_mark_add(arch);
out:
    free(nt); free(lt); free(a); free(b);
    return rc;
}
/* 1 when elec_quantity_nt/_lt may be written: repaired, or given up after ~10 tries a
 * minute apart. Until then push_to_rrd leaves those two alone (one write with the right
 * mapping would make the newest point look unswapped, and the repair would skip). */
static int s_tariff_ok = 0;
static int tariff_fix_history(void) {
    static int tries = 0;
    static time_t last_try = 0;
    if (s_tariff_ok) return 1;
    if (settings.client_mode || !hw_state.connected_p1) return 0;
    if (hw_state.kwh_import_t1 <= 0 || hw_state.kwh_import_t2 <= 0) return 0;   /* no reading yet */
    time_t now = time(NULL);
    if (last_try && now - last_try < 60) return 0;
    last_try = now;
    int r = tariff_fix_archive("10yrdays", 3653L * 86400, 86400);
    if (r == 0) r = tariff_fix_archive("5yrhours", 43830L * 3600, 3600);
    if (r == 0 || ++tries >= 10) s_tariff_ok = 1;
    return s_tariff_ok;
}

static gas_rewrite_t s_gas_rewrite;

/* A meter reading for the hour or day that ended at ts; a late one (after a
 * start) leaves a stored reading alone (hist_late.h). */
static void put_reading(hist_retry_t * q, long now, const char * series, const char * res, int day, long ts, double v) {
    if (!hist_late_keep(now, series, res, day, ts, v)) hist_put_retry(q, now, series, res, ts, v);
}

static void push_to_rrd(void) {
    long now = (long)time(NULL);
    static long last_5min = 0, last_hour = 0, last_day = 0;
    static hist_retry_t again;           /* refused writes, tried again (hist_retry.h) */
    hist_retry_run(&again, now);

    long b5 = bin_5min(now);
    long bh = bin_hour(now);
    long bd = bin_day(now);

    if (b5 != last_5min) {
        last_5min = b5;
        /* Flow archives — 5-minute live values from HomeWizard. */
        if (hw_state.connected_water)
            hist_put_retry(&again, now, "water_flow", "5min", b5, hw_state.water_lpm);
    }
    {   /* the power: the average of the five minutes (flow_avg.h) */
        static flow_avg_t power;
        long fts; double favg;
        int ours = ENERGY_HW_WRITES(ENERGY_VAL_POWER);
        if (!ours) memset(&power, 0, sizeof power);
        else if (flow_avg_feed(&power, now, hw_state.connected_p1, hw_state.power_w, &fts, &favg))
            hist_put_retry(&again, now, "elec_flow", "5min", fts, favg);
    }
    {   /* gas flow in L/h, one bin per meter reading (gas_flow.h); only with
         * the HomeWizard P1 as energy source, else the meter adapter (0),
         * ESPHome P1 (2) or Home Assistant (3) keeps gas_flow as it was */
        long gbin; double lph;
        if (gas_flow_take(&s_gas_flow, now, &gbin, &lph) && hw_state.connected_p1 &&
            ENERGY_SOURCE_OF(ENERGY_VAL_GAS) == ENERGY_SRC_HOMEWIZARD)
            hist_put_retry(&again, now, "gas_flow", "5min", gbin, lph);
    }
    if (bh != last_hour) {
        last_hour = bh;
        /* Cumulative meters in their hourly archive. Toon stores the
           cumulative reading as integer in milli-units (litres for water,
           Wh for electricity, m³x1000 for gas). Only with the HomeWizard
           P1 as energy source: with another source it would fight that
           source (or hcb_rrd's meter adapter sampling) for the same bins. */
        if (hw_state.connected_p1 && ENERGY_SOURCE_OF(ENERGY_VAL_ELEC) == ENERGY_SRC_HOMEWIZARD) {
            if (s_tariff_ok) {                   /* after the one-time repair above */
                put_reading(&again, now, "elec_quantity_nt", "5yrhours", 0, bh,
                         hw_state.kwh_import_t2 * 1000.0);   /* tariff 2 = normal */
                put_reading(&again, now, "elec_quantity_lt", "5yrhours", 0, bh,
                         hw_state.kwh_import_t1 * 1000.0);   /* tariff 1 = low (dal) */
            }
        }
        if (hw_state.connected_p1 && ENERGY_SOURCE_OF(ENERGY_VAL_GAS) == ENERGY_SRC_HOMEWIZARD) {
            /* refused until hcb_rrd's own sample at +60 s: again at +90 s (gas_rewrite.h) */
            double gas = hw_state.gas_m3 * 1000.0;
            if (gas > 0 && !hist_late_keep(now, "gas_quantity", "5yrhours", 0, bh, gas)) {
                hist_put("gas_quantity", "5yrhours", bh, gas);
                gas_rewrite_arm(&s_gas_rewrite, bh, gas);
            }
        }
        if (hw_state.connected_water)
            put_reading(&again, now, "water_quantity", "10yrhours", 0, bh,
                     hw_state.water_total_m3 * 1000.0);
    }
    if (gas_rewrite_due(&s_gas_rewrite, now)) {
        double v = gas_rewrite_value(&s_gas_rewrite, now, hw_state.connected_p1 ? hw_state.gas_m3 * 1000.0 : 0);
        hist_put_retry(&again, now, "gas_quantity", "5yrhours", s_gas_rewrite.bin, v);
        if (gas_rewrite_day(&s_gas_rewrite)) hist_put_retry(&again, now, "gas_quantity", "10yrdays", s_gas_rewrite.bin, v);
        gas_rewrite_done(&s_gas_rewrite);
    }
    if (bd != last_day) {
        last_day = bd;
        /* Daily cumulative — same value rolled into the daily archive
           for the long-term graphs. */
        if (hw_state.connected_p1 && ENERGY_HW_WRITES(ENERGY_VAL_ELEC)) {
            if (s_tariff_ok) {                   /* after the one-time repair above */
                put_reading(&again, now, "elec_quantity_nt", "10yrdays", 1, bd,
                         hw_state.kwh_import_t2 * 1000.0);   /* tariff 2 = normal */
                put_reading(&again, now, "elec_quantity_lt", "10yrdays", 1, bd,
                         hw_state.kwh_import_t1 * 1000.0);   /* tariff 1 = low (dal) */
            }
        }
        if (hw_state.connected_p1 && ENERGY_HW_WRITES(ENERGY_VAL_GAS)) {
            /* no retry: at midnight gas_rewrite.h writes it, with the newer reading */
            double gas = hw_state.gas_m3 * 1000.0;
            if (!hist_late_keep(now, "gas_quantity", "10yrdays", 1, bd, gas))
                hist_put("gas_quantity", "10yrdays", bd, gas);
        }
    }
}

/* ---- Energy Socket history in hcb_rrd (Statistics > Stekkers, #48) ----
 * Per socket a counter logger like the ones happ_smartplug makes for Z-Wave
 * plugs (1monthhour + 1yearday), created through hcb_config, filled with the
 * socket's lifetime counter. History starts when the logger is made.
 *
 * Timestamps (verified on a Toon 1 with a fake socket, 2026-11-15): hcb_rrd
 * labels a bin with its END, so the hour that closed at bh is written with
 * ts = bh (as push_to_rrd does for the P1 meters), the day with ts = bd.
 * Only closed bins can be written: for a logger without a device the open
 * bin is refused ("after RRA range"); only hcb_rrd's own sampling fills it.
 * So the running hour/day is not in these archives (Statistics derives the
 * running day from the hourly archive). */
int homewizard_socket_logger(int i, char * out, size_t outsz) {
    if (i < 0 || i >= HW_SOCKET_MAX || !settings.hw_socket_host[i][0]) return 0;
    hw_socket_t * S = &hw_sockets[i];
    if (S->serial[0]) { snprintf(out, outsz, "hw_socket_qtty_%s", S->serial); return 1; }
    if (S->serial_tries < 5) return 0;                 /* still asking for it */
    char ip[24]; snprintf(ip, sizeof ip, "%s", settings.hw_socket_host[i]);
    for (char * c = ip; *c; c++) if (*c == '.') *c = '_';
    snprintf(out, outsz, "hw_socket_qtty_ip%s", ip);   /* no serial: by IP */
    return 1;
}

static void socket_rrd_tick(void) {
    if (settings.client_mode) return;
    static char   made[HW_SOCKET_MAX][64];
    static long   made_t[HW_SOCKET_MAX], last_h[HW_SOCKET_MAX], last_d[HW_SOCKET_MAX], fix_t[HW_SOCKET_MAX];
    static long   fix_h[HW_SOCKET_MAX], fix_d[HW_SOCKET_MAX];
    static double wh_h[HW_SOCKET_MAX], wh_d[HW_SOCKET_MAX];
    long now = (long)time(NULL), bh = bin_hour(now), bd = bin_day(now);
    for (int i = 0; i < HW_SOCKET_MAX; i++) {
        hw_socket_t * S = &hw_sockets[i];
        char name[64];
        if (!S->connected || !S->have_total || !homewizard_socket_logger(i, name, sizeof name)) continue;
        if (strcmp(made[i], name) != 0) {                      /* new / other socket here */
            if (!rrd_logger_exists(name)) {
                int rc = rrd_create_counter_logger(name);
                fprintf(stderr, "[hw] socket %d: created hcb_rrd logger %s (rc=%d)\n", i, name, rc);
            }
            snprintf(made[i], sizeof made[i], "%s", name);
            made_t[i] = now; last_h[i] = last_d[i] = 0; fix_t[i] = 0;
        }
        if (now - made_t[i] < 20) continue;                    /* let hcb_rrd load it */
        double wh = S->total_kwh * 1000.0;
        if (last_h[i] != bh) {                                 /* the hour that just closed (label = its end) */
            hist_put(name, "1monthhour", bh, wh);
            last_h[i] = bh; wh_h[i] = wh; fix_h[i] = bh; fix_d[i] = 0; fix_t[i] = now + 600;
            if (last_d[i] != bd) {                             /* and the (UTC) day that just closed */
                hist_put(name, "1yearday", bd, wh);
                last_d[i] = bd; wh_d[i] = wh; fix_d[i] = bd;
            }
        } else if (fix_t[i] && now >= fix_t[i]) {              /* once more, in case hcb_rrd closed the slot late */
            hist_put(name, "1monthhour", fix_h[i], wh_h[i]);
            if (fix_d[i]) hist_put(name, "1yearday", fix_d[i], wh_d[i]);
            fix_t[i] = 0;
        }
    }
}

static void * hw_thread(void * arg) {
    (void)arg;
    /* 2 s loop for WATER: pours produce a 1-second update on the HWE-WTR side;
     * at 5 s the live L/min lagged so much that the user couldn't see they had
     * even turned the tap on.
     *
     * But the P1 meter (HWE-P1) is an ESP32 with a tiny TCP socket table. Each
     * poll is a fresh HTTP/1.0 "Connection: close" request, so the P1 actively
     * closes and holds the socket in TIME_WAIT for ~1-2 min. At one new
     * connection every 2 s (plus HA + the HomeWizard app polling the same
     * meter) the TIME_WAIT sockets exhaust its lwIP PCBs and the meter hangs /
     * reboots — i.e. the "P1 keeps crashing" since this UI started polling it.
     * So poll the P1 only every 5th tick (~10 s); water stays at 2 s. Push-to-
     * RRD is rate-limited by its own 5-min bucket, so the extra ticks are free. */
    unsigned tick = 0;
    time_t last_nilm_s = 0;
    while (1) {
        if (tick % 5 == 0) poll_p1();
        /* kWh meter and sockets are ESPs too: ~10 s each, spread over the
         * ticks (socket 1 shares tick 2 with the kWh meters). */
        if (tick % 5 == 2) poll_kwh();
        for (int i = 0; i < HW_SOCKET_MAX; i++)
            if (tick % 5 == (unsigned)(i + 1) % 5) poll_socket(i);
        switch (water_choice()) {                  /* one water meter at a time (Integraties > Water) */
            case 2:  if (tick % (TOONWATER_POLL_INTERVAL_S / 2) == 0) poll_toonwater(); break;
            case 1:  poll_water(); break;
            default: water_disconnected(); break;
        }
        tariff_fix_history();                      /* first the old, swapped history (once) */
        push_to_rrd();
        socket_rrd_tick();
        tick++;
        /* Feed NILM at most every 5 s (so every 6 s with the 2 s tick) from the
         * cached P1 reading (P1 HTTP poll stays at 10 s to avoid exhausting its
         * lwIP TIME_WAIT PCBs). */
        if (ENERGY_SOURCE_OF(ENERGY_VAL_POWER) == ENERGY_SRC_HOMEWIZARD && hw_state.connected_p1) {
            time_t now = time(NULL);
            if (now - last_nilm_s >= 5) {
                meteradapter_on_flow(hw_state.power_w);
                last_nilm_s = now;
            }
        }
        sleep(2);
    }
    return NULL;
}

/* A Toon that ran the ToonWater QML app has its sensor in
 * /mnt/data/tsc/water_userSettings.json ({"urlString":"192.168.1.50",
 * "domMode":"ESP",...}). Adopt it once when FreeToon has no water source yet,
 * so the water meter keeps working after switching to FreeToon. The Domoticz
 * mode of ToonWater is not adopted (FreeToon reads the sensor directly). Only reads
 * a file in /mnt/data, so it works the same on ReToon (same data partition). */
static void toonwater_adopt_config(void) {
    if (settings.toonwater_host[0] || settings.p1_water_host[0]) return;
    FILE * f = fopen("/mnt/data/tsc/water_userSettings.json", "r");
    if (!f) return;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    if (strstr(buf, "\"Domoticz\"")) return;
    const char * p = strstr(buf, "\"urlString\"");
    if (!p || !(p = strchr(p + 11, '"'))) return;
    p++;
    char host[64]; size_t o = 0;
    for (; *p && *p != '"' && o + 1 < sizeof host; p++) {
        char c = *p;
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == ':')) return;   /* not a host */
        host[o++] = c;
    }
    host[o] = 0;
    if (!host[0]) return;
    snprintf(settings.toonwater_host, sizeof settings.toonwater_host, "%s", host);
    settings.enable_p1_water = 1;
    settings_save();
    fprintf(stderr, "[hw] adopted the ToonWater sensor %s from the ToonWater app\n", host);
}

static int hw_anything_configured(void) {
    return settings.enable_p1_elec || water_enabled() ||
           settings.hw_kwh_host[0] || settings.hw_kwh2_host[0] || homewizard_socket_count() > 0;
}

static pthread_mutex_t s_start_mtx = PTHREAD_MUTEX_INITIALIZER;
static int s_started = 0;

/* Skip the polling thread while nothing is configured — keeps "basic"
 * installs from spawning a thread that does nothing every 2 s and from
 * contaminating connected_* flags on the home tile. Started later from
 * Settings the moment something is switched on (no restart needed). */
static int start_locked(void) {
    if (s_started || !hw_anything_configured()) return 0;
    pthread_t th;
    if (pthread_create(&th, NULL, hw_thread, NULL) != 0) return -1;
    pthread_detach(th);
    s_started = 1;
    fprintf(stderr, "[hw] poller started (elec=%d water=%d kwh=%d sockets=%d)\n",
            settings.enable_p1_elec, settings.enable_p1_water,
            (settings.hw_kwh_host[0] != 0) + (settings.hw_kwh2_host[0] != 0), homewizard_socket_count());
    return 0;
}

void homewizard_ensure_started(void) {
    if (settings.client_mode) return;   /* a client reads the master, not devices */
    pthread_mutex_lock(&s_start_mtx);
    start_locked();
    pthread_mutex_unlock(&s_start_mtx);
}

int homewizard_start(void) {
    toonwater_adopt_config();
    pthread_mutex_lock(&s_start_mtx);
    if (!hw_anything_configured())
        fprintf(stderr, "[hw] no HomeWizard device configured — poller not started yet\n");
    int rc = start_locked();
    pthread_mutex_unlock(&s_start_mtx);
    return rc;
}
