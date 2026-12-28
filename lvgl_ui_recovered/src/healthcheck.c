/* See healthcheck.h.
 *
 * Each watched service has:
 *   - probe_fn: returns 0 on healthy, -1 on fail. Should complete in <5s.
 *   - subType  : unique key for happ_usermsg dedup
 *   - text     : Dutch label shown when down (visible in Inbox)
 *
 * We don't notify on the first poll if the service was already down —
 * to avoid spamming on boot we require one good poll first before any
 * transition is considered. Recovery (DOWN→UP) always clears.
 *
 * Probes use http_fetch() where the body shape gives us a richer
 * "alive" signal than a TCP open, and a raw TCP connect (no
 * proto-specific traffic) for MQTT/DNS so we don't depend on the
 * libs/credentials those servers expect. */
#include "healthcheck.h"
#include "notify.h"
#include "http.h"
#include "otgw_api.h"
#include "settings.h"
#include "i18n.h"
#include "inbox.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/stat.h>

#define HC_POLL_S 60
/* A service counts as down only after this many failed probes in a row
 * (~3 minutes): one lost request or a short Wi-Fi hiccup is not an outage
 * and should not put a message in the Inbox. */
#define HC_FAILS_DOWN 3

typedef int (*probe_fn)(void);

typedef struct {
    const char * subType;   /* notification dedup key (e.g. "ha_offline") */
    const char * down_text; /* Dutch label, kept short for the Inbox row  */
    const char * down_text_en; /* the same in English                     */
    probe_fn     probe;
    /* Runtime state, mutated by the worker thread only. */
    int          seen_up;   /* don't notify until first healthy poll      */
    int          last_ok;   /* most recent probe result                   */
    int          fails;     /* failed probes in a row                     */
    int          notified;  /* a "down" message is in the Inbox           */
} check_t;

/* ---- low-level TCP open / HTTP-OK helpers ---- */

/* Plain blocking connect, bounded at 3 s: on Linux SO_SNDTIMEO also limits
 * connect(). Used for the MQTT broker (TCP/1883), the OPNsense router and
 * the DNS open-port check. Only the handshake is tested, nothing is sent. */
static int tcp_open(const char * host, int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port   = htons(port);
    if (inet_pton(AF_INET, host, &a.sin_addr) != 1) { close(s); return -1; }
    struct timeval tv = { .tv_sec = 3, .tv_usec = 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    /* Block but bounded — non-blocking + select is overkill for a 3s ceiling. */
    int rc = connect(s, (struct sockaddr *)&a, sizeof(a));
    close(s);
    return rc == 0 ? 0 : -1;
}

/* http_fetch() returns 0 on success + body in `out`. We don't care about
 * the body shape — for these probes any 2xx with non-empty body means
 * the service is responding. */
static int http_alive(const char * url) {
    char buf[4096];
    return http_fetch(url, buf, sizeof(buf)) == 0 ? 0 : -1;
}

/* ---- per-service probes ----
 * Hosts come from settings so no personal network topology is baked into
 * the binary. A probe returns -1 ("skip") when its host isn't configured;
 * the seen_up gate then keeps it silent. Buienradar + the 1.1.1.1 DNS
 * reachability check are public/global so they stay hardcoded. */

/* Split a "host" or "host:port" setting; returns the bare host in `out`
 * and the port in *port (default `defport`). */
static int split_host_port(const char * src, char * out, size_t outsz, int defport) {
    if (!src[0]) { out[0] = 0; return defport; }
    snprintf(out, outsz, "%s", src);
    char * c = strchr(out, ':');
    if (c) { *c = 0; int p = atoi(c + 1); return p > 0 ? p : defport; }
    return defport;
}

static int probe_ha(void) {
    if (!settings.ha_host[0]) return -1;
    char url[160];
    snprintf(url, sizeof(url), "http://%s/auth/providers", settings.ha_host);
    return http_alive(url);
}
static int probe_otgw(void) {
    if (!settings.otgw_host[0]) return -1;
    /* Any generation of the otmonitor answers (v2, v1, v0: otgw_api.c); a gateway that answers but gives no
     * otmonitor is still there. A 429 means it is busy, so it is there too. */
    int rc = otgw_fetch(settings.otgw_host, NULL);
    return rc == OTGW_OFFLINE ? -1 : 0;
}
static int probe_buienradar(void) { return http_alive("https://data.buienradar.nl/2.0/feed/json"); }
static int probe_mqtt(void) {
    if (!settings.mqtt_host[0]) return -1;
    char host[64];
    int port = split_host_port(settings.mqtt_host, host, sizeof(host),
                               settings.mqtt_port > 0 ? settings.mqtt_port : 1883);
    return tcp_open(host, port);
}
static int probe_p1_elec(void) {
    if (!settings.p1_elec_host[0]) return -1;
    char url[160];
    snprintf(url, sizeof(url), "http://%s/api/v1/data", settings.p1_elec_host);
    return http_alive(url);
}
static int probe_p1_water(void) {
    char url[160];
    if (settings.toonwater_host[0])          /* oepi-loepi ToonWater sensor */
        snprintf(url, sizeof(url), "http://%s/water.html", settings.toonwater_host);
    else if (settings.p1_water_host[0])
        snprintf(url, sizeof(url), "http://%s/api/v1/data", settings.p1_water_host);
    else
        return -1;
    return http_alive(url);
}
static int probe_itho(void) {
    if (!settings.vent_host[0]) return -1;
    char url[160];
    snprintf(url, sizeof(url), "http://%s/", settings.vent_host);
    return http_alive(url);
}
static int probe_opnsense(void) {
    if (!settings.opnsense_host[0]) return -1;
    char host[64];
    int port = split_host_port(settings.opnsense_host, host, sizeof(host), 443);
    return tcp_open(host, port);
}
static int probe_internet(void)   { return tcp_open("1.1.1.1", 53); }

static check_t g_checks[] = {
    { "ha_offline",         "Home Assistant niet bereikbaar",         "Home Assistant not reachable",         probe_ha, 0, 1, 0, 0 },
    { "otgw_offline",       "OpenTherm Gateway niet bereikbaar",      "OpenTherm Gateway not reachable",      probe_otgw, 0, 1, 0, 0 },
    { "buienradar_offline", "Buienradar (weer) niet bereikbaar",      "Buienradar (weather) not reachable",   probe_buienradar, 0, 1, 0, 0 },
    { "mqtt_offline",       "MQTT broker niet bereikbaar",            "MQTT broker not reachable",            probe_mqtt, 0, 1, 0, 0 },
    { "p1_elec_offline",    "P1 elektriciteitsmeter niet bereikbaar", "P1 electricity meter not reachable",   probe_p1_elec, 0, 1, 0, 0 },
    { "p1_water_offline",   "P1 watermeter niet bereikbaar",          "P1 water meter not reachable",         probe_p1_water, 0, 1, 0, 0 },
    { "itho_offline",       "Itho ventilatie niet bereikbaar",        "Itho ventilation not reachable",       probe_itho, 0, 1, 0, 0 },
    { "opnsense_offline",   "Router (OPNsense) niet bereikbaar",      "Router (OPNsense) not reachable",      probe_opnsense, 0, 1, 0, 0 },
    { "internet_offline",   "Geen internet (DNS niet bereikbaar)",    "No internet (DNS not reachable)",      probe_internet, 0, 1, 0, 0 },
};
#define N_CHECKS (sizeof(g_checks) / sizeof(g_checks[0]))

/* Ensure log files in tmpfs do not grow beyond 256 KB: copy to <log>.1 and
 * truncate in place. That is safe because ui_launcher.sh writes the log with
 * >> (O_APPEND), so the writer continues at the new end. One file per round. */
static void check_log_rotation(void) {
    const char * paths[] = {
        "/var/volatile/tmp/toonui.log",
        "/tmp/toonui.log"
    };
    for (size_t i = 0; i < sizeof(paths)/sizeof(paths[0]); i++) {
        struct stat st;
        if (stat(paths[i], &st) == 0 && st.st_size > 262144) {
            char bak[64];
            snprintf(bak, sizeof(bak), "%s.1", paths[i]);
            FILE * src = fopen(paths[i], "rb");
            if (src) {
                FILE * dst = fopen(bak, "wb");
                if (dst) {
                    char buf[4096];
                    size_t n;
                    while ((n = fread(buf, 1, sizeof(buf), src)) > 0) {
                        fwrite(buf, 1, n, dst);
                    }
                    fclose(dst);
                }
                fclose(src);
            }
            FILE * tf = fopen(paths[i], "w");
            if (tf) fclose(tf);
            break;
        }
    }
}

static void * hc_thread(void * arg) {
    (void)arg;
    /* Stagger the first round by 15s so boxtalk + ha pollers settle. */
    sleep(15);
    while (1) {
        check_log_rotation();
        for (size_t i = 0; i < N_CHECKS; i++) {
            check_t * c = &g_checks[i];
            int ok = (c->probe() == 0);
            if (ok) {
                if (!c->seen_up) c->seen_up = 1;        /* first ever pass */
                if (c->notified) notify_clear("system", c->subType);
                c->notified = 0;
                c->fails = 0;
                c->last_ok = 1;
            } else {
                /* Only signal a failure once we've seen the service work
                 * at least once — avoids "X offline" toasts at every boot
                 * if a host is permanently absent in this install — and
                 * only after HC_FAILS_DOWN failures in a row. */
                if (c->fails < 1000) c->fails++;
                if (c->seen_up && !c->notified && c->fails >= HC_FAILS_DOWN) {
                    notify_show("system", c->subType, tr(c->down_text, c->down_text_en));
                    c->notified = 1;
                }
                c->last_ok = 0;
            }
        }
        /* Network messages of the stock software wait in the Inbox until
         * the outage has lasted a while and the check above agrees. */
        inbox_reapply();
        sleep(HC_POLL_S);
    }
    return NULL;
}

int healthcheck_internet_down(void) {
    for (size_t i = 0; i < N_CHECKS; i++)
        if (g_checks[i].probe == probe_internet)
            return g_checks[i].fails >= HC_FAILS_DOWN;
    return 0;
}

int healthcheck_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, hc_thread, NULL) != 0) return -1;
    pthread_detach(t);
    fprintf(stderr, "[hc] healthcheck thread started (%zu services, every %ds)\n",
            N_CHECKS, HC_POLL_S);
    return 0;
}
