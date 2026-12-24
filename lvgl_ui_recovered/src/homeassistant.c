/*
 * Home Assistant client. Started as a REST client for the Curtains tile
 * (settings.curtain_entity) and the room-lights screen; it now also feeds the
 * Devices hub list (with HA areas), the Integratie tiles (tile_ext.c), the
 * energy / tracker / doorbell values in ha_state and calendar.c
 * (ha_fetch_calendar). Live updates come over the WebSocket API
 * (state_changed events, ha_thread); without it (https:// HA, HA restarting)
 * everything is polled over REST every HA_POLL_S. REST calls shell out to
 * curl. Host = settings.ha_host; entities all come from settings/config so
 * nothing personal is baked into the binary.
 *
 * Auth: a single-line Long-Lived Access Token at /mnt/data/ha.cfg.
 */

#include "homeassistant.h"
#include "strutil.h"
#include "tile_ext.h"
#include "http.h"
#include "notify.h"
#include "settings.h"
#include "energy_loggers.h"   /* the source of each value */
#include "i18n.h"
#include "shell_util.h"
#include "sound.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>   /* strncasecmp */
#include <unistd.h>
#include <time.h>
#include <sys/time.h>       /* struct timeval (not implied on Emscripten) */
#include <errno.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>  /* WEXITSTATUS of the curl popen */
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

/* Host comes from settings (settings.ha_host) so no personal address ships in
 * the binary. Empty host = HA disabled. The field is documented as "ip:poort",
 * but users routinely paste the full URL they use in a browser
 * ("https://ha.example.com", "http://10.0.0.5:8123/lovelace"), which used to
 * produce "http://https://ha.example.com/api/states" and fail every call. So
 * accept any of those forms: remember the scheme, strip it off the host. */
#define HA_HOST   (settings.ha_host)

static int ha_is_https(void) {
    return strncasecmp(settings.ha_host, "https://", 8) == 0;
}
static const char * ha_scheme(void) { return ha_is_https() ? "https" : "http"; }
/* HA's own cert is usually self-signed or from a CA the Toon's 2018 trust store
 * has never heard of, and there is no way to install one from the UI — so skip
 * verification rather than fail every request. */
static const char * ha_tls_opt(void) { return ha_is_https() ? CURL_NOVERIFY : ""; }

/* A host string minus scheme, trailing slash and any pasted path. */
static const char * hostport_of(const char * h, char * out, size_t outsz) {
    if      (strncasecmp(h, "https://", 8) == 0) h += 8;
    else if (strncasecmp(h, "http://",  7) == 0) h += 7;
    snprintf(out, outsz, "%s", h);
    char * slash = strchr(out, '/');
    if (slash) *slash = 0;
    for (size_t n = strlen(out); n && (out[n-1] == ' ' || out[n-1] == '/'); n--) out[n-1] = 0;
    /* The result is spliced into curl command lines inside '...'. Anything
     * that isn't a host[:port] character (a ', ;, $, ` …) would break out of
     * the quotes and run as root — return an empty host instead, so the call
     * simply fails. */
    if (!sh_is_hostport(out)) out[0] = 0;
    return out;
}
/* settings.ha_host minus scheme, trailing slash and any pasted path. */
static const char * ha_hostport(char * out, size_t outsz) {
    return hostport_of(settings.ha_host, out, outsz);
}

/* A HA long-lived token is a JWT: [A-Za-z0-9._-]. It is pasted into a curl
 * -H argument, so refuse anything else rather than quote around it. */
static int ha_token_safe(const char * t) {
    if (!t || !t[0]) return 0;
    for (const char * p = t; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}
#define HA_POLL_S 10
#define HA_TOKEN_PATH "/mnt/data/ha.cfg"
/* Last good GPS fix per tracker, persisted so a tag drop-out (unknown/
 * unavailable) or a UI restart still shows the last known location instead
 * of blanking to "unknown". */
#define HA_TRACKERS_PATH "/mnt/data/ha_trackers.dat"

/* Curtain entity ids are user-specific too — sourced from settings.
 * Empty curtain entity = curtain tile inactive. */
#define CURTAIN_GROUP   (settings.curtain_entity)
#define CURTAIN_LEFT    (settings.curtain_bat_a)
#define CURTAIN_RIGHT   (settings.curtain_bat_b)

ha_state_t ha_state = {0};


static char g_token[256] = "";
static volatile int g_ha_reconnect = 0;   /* ha_start() on a running client: drop the WS and reconnect */

static void load_token(void) {
#ifdef SIM
    { const char * t = getenv("HA_SIM_TOKEN");   /* sim/tests: no /mnt/data/ha.cfg */
      if (t && *t) { snprintf(g_token, sizeof g_token, "%s", t); return; } }
#endif
    FILE * f = fopen(HA_TOKEN_PATH, "r");
    if (!f) return;
    if (fgets(g_token, sizeof(g_token), f)) {
        char * nl = strchr(g_token, '\n'); if (nl) *nl = 0;
        char * cr = strchr(g_token, '\r'); if (cr) *cr = 0;
        char * sp = strchr(g_token, ' ');  if (sp) *sp = 0;
    }
    fclose(f);
    if (!ha_token_safe(g_token)) {
        if (g_token[0]) fprintf(stderr, "[ha] token in %s has invalid characters — ignored\n", HA_TOKEN_PATH);
        g_token[0] = 0;
    }
}

/* On-device token config (Settings -> Integrations -> Configure HA entities).
 * The Long-Lived Access Token lives one-per-line in /mnt/data/ha.cfg. */
void ha_get_token(char * out, size_t n) {
    if (!out || n == 0) return;
    if (!g_token[0]) load_token();
    snprintf(out, n, "%s", g_token);
}
/* A pasted token without leading / trailing spaces and line ends. */
static void token_clean(const char * tok, char * out, size_t n) {
    while (*tok == ' ' || *tok == '\t') tok++;
    snprintf(out, n, "%s", tok);
    for (size_t k = strlen(out); k && (out[k-1] == ' ' || out[k-1] == '\n' || out[k-1] == '\r' || out[k-1] == '\t'); k--)
        out[k-1] = 0;
}

int ha_set_token(const char * tok) {
    if (!tok) return -1;
    char clean[sizeof g_token];
    token_clean(tok, clean, sizeof clean);
    if (clean[0] && !ha_token_safe(clean)) return -1;   /* would be spliced into a shell command */
    tok = clean;
    /* Token file holds a credential: keep it private to root. */
    mode_t old = umask(077);
    FILE * f = fopen(HA_TOKEN_PATH, "w");
    umask(old);
    if (!f) return -1;
    fprintf(f, "%s\n", tok);
    fclose(f);
    chmod(HA_TOKEN_PATH, 0600);
    snprintf(g_token, sizeof g_token, "%s", tok);   /* live, no restart needed */
    return 0;
}

/* Test an address and token before they are saved (web page /ha): GET /api/
 * must answer "API running". token NULL / "" = the stored one. 0 = ok;
 * otherwise *msg says why (UI language, for the page). */
int ha_check_login(const char * host, const char * token, char * msg, size_t n) {
    char tok[sizeof g_token], hp[192];
    if (token && token[0]) token_clean(token, tok, sizeof tok);
    else { if (!g_token[0]) load_token(); snprintf(tok, sizeof tok, "%s", g_token); }
    if (!host || !hostport_of(host, hp, sizeof hp)[0]) {
        snprintf(msg, n, "%s", tr("Ongeldig adres: gebruik bijvoorbeeld 192.168.1.10:8123 of https://ha.thuis:8123.",
                                   "Invalid address: use for example 192.168.1.10:8123 or https://ha.home:8123."));
        return -1;
    }
    if (!tok[0]) { snprintf(msg, n, "%s", tr("Er is nog geen sleutel (token): plak die in het veld.",
                                           "There is no key (token) yet: paste it in the field.")); return -1; }
    if (!ha_token_safe(tok)) {
        snprintf(msg, n, "%s", tr("Dit is geen geldige sleutel: alleen letters, cijfers en . _ - (plak de hele sleutel).",
                                   "This is not a valid key: only letters, digits and . _ - (paste the whole key)."));
        return -1;
    }
    int https = strncasecmp(host, "https://", 8) == 0;
    char cmd[700];
    snprintf(cmd, sizeof cmd,
        "/usr/bin/curl -s %s--max-time 8 --connect-timeout 4 -w '\\n%%{http_code}' "
        "-H 'Authorization: Bearer %s' '%s://%s/api/' 2>/dev/null",
        https ? CURL_NOVERIFY : "", tok, https ? "https" : "http", hp);
    FILE * p = popen(cmd, "r");
    if (!p) { snprintf(msg, n, "%s", tr("Kon de test niet starten.", "Could not start the test.")); return -1; }
    char body[512] = "";
    size_t got = fread(body, 1, sizeof body - 1, p);
    body[got] = 0;
    pclose(p);
    const char * nl = strrchr(body, '\n');
    int code = nl ? atoi(nl + 1) : 0;
    if (code == 200 && strstr(body, "API running")) { snprintf(msg, n, "%s", tr("Verbonden met Home Assistant.", "Connected to Home Assistant.")); return 0; }
    if (code == 401) snprintf(msg, n, "%s", tr("Home Assistant weigert de sleutel (401): maak een nieuwe aan en plak die hier.",
                                                "Home Assistant refuses the key (401): create a new one and paste it here."));
    else if (code == 0) snprintf(msg, n, tr("Home Assistant is niet bereikbaar op %s%s. Klopt het adres en de poort (meestal 8123)%s?",
                                    "Home Assistant cannot be reached at %s%s. Are the address and port right (usually 8123)%s?"),
                                 https ? "https://" : "", hp, https ? "" : tr(", of gebruikt HA https://", ", or does HA use https://"));
    else snprintf(msg, n, tr("Home Assistant gaf een onverwacht antwoord (HTTP %d).",
                            "Home Assistant gave an unexpected answer (HTTP %d)."), code);
    return -1;
}

/* An entity id / cover group goes straight into a popen'd curl command line,
 * so guard against shell-metachar injection: HA ids are only [A-Za-z0-9._-].
 * Reject anything else (and empty). Defence-in-depth alongside the input
 * sanitizer — values reach here from settings the user types. */
static int ha_id_safe(const char * s) {
    if (!s || !s[0]) return 0;
    for (const char * p = s; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}

/* Lifted from ventilation.c — tiny flat-JSON helpers, no recursion. */
static int extract_int(const char * json, const char * key, int * out) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char * p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    while (*p == ' ') p++;
    if (*p == '"') return 0;  /* string, not int */
    if (*p == 'f' && !strncmp(p, "false", 5)) { *out = 0; return 1; }
    if (*p == 't' && !strncmp(p, "true",  4)) { *out = 1; return 1; }
    *out = (int)strtol(p, NULL, 10);
    return 1;
}

static int extract_double(const char * json, const char * key, double * out) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char * p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    while (*p == ' ') p++;
    if (*p == '"' || *p == 'n') return 0;   /* string / null */
    *out = strtod(p, NULL);
    return 1;
}

static int extract_str(const char * json, const char * key, char * out, size_t outsz) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char * p = strstr(json, needle);
    if (!p) return 0;
    p += strlen(needle);
    while (*p == ' ') p++;
    if (*p != '"') return 0;
    p++;
    const char * e = strchr(p, '"');
    if (!e) return 0;
    size_t n = e - p; if (n > outsz - 1) n = outsz - 1;
    memcpy(out, p, n); out[n] = 0;
    return 1;
}

/* GET /api/states/<entity_id> with Bearer auth. Shells out to curl —
 * http.c's http_fetch doesn't take headers, and adding a header parameter
 * everywhere is more churn than just inlining popen here. */
static int ha_get_state(const char * entity_id, char * out, size_t out_max) {
    if (!g_token[0] || !ha_id_safe(entity_id)) return -1;
    char cmd[1024], hp[192];
    snprintf(cmd, sizeof(cmd),
        "/usr/bin/curl -s %s--max-time 6 --connect-timeout 3 "
        "-H 'Authorization: Bearer %s' "
        "'%s://%s/api/states/%s' 2>/dev/null",
        ha_tls_opt(), g_token, ha_scheme(), ha_hostport(hp, sizeof hp), entity_id);
    FILE * p = popen(cmd, "r");
    if (!p) return -1;
    size_t n = fread(out, 1, out_max - 1, p);
    out[n] = 0;
    int rc = pclose(p);
    return (rc == 0 && n > 0) ? 0 : -1;
}

/* GET /api/calendars/<entity>?start=&end= with Bearer auth — fills `out` with
 * HA's JSON event array. Public so calendar.c can pull HA events without
 * duplicating the token plumbing. Lazy-loads the token if the HA thread hasn't
 * yet. Returns 0 on success. */
int ha_fetch_calendar(const char * entity, const char * start_iso,
                      const char * end_iso, char * out, size_t out_max) {
    if (!g_token[0]) load_token();
    if (!g_token[0] || !ha_id_safe(entity) || !HA_HOST[0]) return -1;
    /* start/end are ISO timestamps built by calendar.c: [0-9T:+-Z.] only. */
    for (const char * p = start_iso; p && *p; p++) if (!strchr("0123456789T:+-Z.", *p)) return -1;
    for (const char * p = end_iso;   p && *p; p++) if (!strchr("0123456789T:+-Z.", *p)) return -1;
    char cmd[1024], hp[192];
    snprintf(cmd, sizeof(cmd),
        "/usr/bin/curl -s %s--max-time 8 --connect-timeout 4 "
        "-H 'Authorization: Bearer %s' "
        "'%s://%s/api/calendars/%s?start=%s&end=%s' 2>/dev/null",
        ha_tls_opt(), g_token, ha_scheme(), ha_hostport(hp, sizeof hp),
        entity, start_iso, end_iso);
    FILE * p = popen(cmd, "r");
    if (!p) return -1;
    size_t n = fread(out, 1, out_max - 1, p);
    out[n] = 0;
    int rc = pclose(p);
    return (rc == 0 && n > 0) ? 0 : -1;
}

/* POST /api/services/<domain>/<service> with entity_id and optional extra JSON.
 * Returns 0 when HA accepted the call. curl runs with -f: without it a 401
 * (bad token) or 400 (bad data) counted as sent and even cleared the
 * "ha_offline" notice, while nothing happened. extra_json is appended
 * INSIDE the body after the entity_id, e.g. extra_json =
 * ",\"brightness_pct\":50". Pass NULL for
 * plain entity-id-only calls. */
static int ha_call_service(const char * domain, const char * service,
                           const char * entity_id, const char * extra_json) {
    if (!g_token[0] || !ha_id_safe(entity_id) ||
        !ha_id_safe(domain) || !ha_id_safe(service)) return -1;
    /* extra_json is built internally from integers (",\"position\":%d"), but
     * it is spliced inside '...' — refuse a stray quote all the same. */
    if (extra_json && strchr(extra_json, '\'')) return -1;
    char cmd[1024], out[256], hp[192];
    snprintf(cmd, sizeof(cmd),
        "/usr/bin/curl -sf %s--max-time 6 --connect-timeout 3 "
        "-X POST -H 'Authorization: Bearer %s' "
        "-H 'Content-Type: application/json' "
        "--data '{\"entity_id\":\"%s\"%s}' "
        "'%s://%s/api/services/%s/%s' 2>/dev/null",
        ha_tls_opt(), g_token, entity_id,
        extra_json ? extra_json : "",
        ha_scheme(), ha_hostport(hp, sizeof hp), domain, service);
    FILE * p = popen(cmd, "r");
    if (!p) {
        notify_show("system", "ha_offline", tr("HA niet bereikbaar - actie niet uitgevoerd",
                                                "HA not reachable - action not carried out"));
        return -1;
    }
    size_t n = fread(out, 1, sizeof(out) - 1, p);
    out[n] = 0;
    int rc = pclose(p);
    int cc = (rc != -1 && WIFEXITED(rc)) ? WEXITSTATUS(rc) : -1;
    if (cc == 22)          /* -f: HA answered with an HTTP error (401 token, 400 data, 404 service) */
        notify_show("system", "ha_offline", tr("HA weigerde de actie - controleer token en entiteit",
                                                "HA refused the action - check token and entity"));
    else if (rc != 0 || n == 0)
        notify_show("system", "ha_offline", tr("HA niet bereikbaar - actie niet uitgevoerd",
                                                "HA not reachable - action not carried out"));
    else
        notify_clear("system", "ha_offline");
    return (rc == 0) ? 0 : -1;
}

/* Thin wrappers — keep the old signatures so existing callers don't change. */
static int ha_call_cover_service_only(const char * action) {
    if (!ha_id_safe(CURTAIN_GROUP)) return -1;
    return ha_call_service("cover", action, CURTAIN_GROUP, NULL);
}

/* Room lights for the home Lights screen — loaded at runtime from
 * /mnt/data/ha_lights.conf (one "entity_id|Name|Area" per line, '#' or
 * blank lines ignored) so no personal entity ids ship in the binary.
 * Empty array until ha_lights_load() runs; ha_light_count = rows loaded. */
ha_light_t ha_lights[HA_LIGHT_COUNT];
int        ha_light_count = 0;

#define HA_LIGHTS_CONF "/mnt/data/ha_lights.conf"

static void ha_lights_load(void) {
    ha_light_count = 0;
    FILE * f = fopen(HA_LIGHTS_CONF, "r");
    if (!f) return;
    char line[160];
    while (fgets(line, sizeof(line), f) && ha_light_count < HA_LIGHT_COUNT) {
        char * nl = strchr(line, '\n'); if (nl) *nl = 0;
        char * cr = strchr(line, '\r'); if (cr) *cr = 0;
        if (!line[0] || line[0] == '#') continue;
        /* entity_id | name | area */
        char * bar1 = strchr(line, '|');
        if (!bar1) continue;
        *bar1 = 0;
        char * name = bar1 + 1;
        char * bar2 = strchr(name, '|');
        const char * area = "";
        if (bar2) { *bar2 = 0; area = bar2 + 1; }
        ha_light_t * L = &ha_lights[ha_light_count];
        str_copy(L->entity_id, sizeof L->entity_id, line);
        snprintf(L->name,      sizeof(L->name),      "%s", name);
        snprintf(L->area,      sizeof(L->area),      "%s", area);
        L->on = 0; L->available = 0; L->brightness = -1;
        ha_light_count++;
    }
    fclose(f);
    fprintf(stderr, "[ha] loaded %d lights from " HA_LIGHTS_CONF "\n", ha_light_count);
}

/* Refresh every light's on/availability/brightness. Cheap — one
 * /api/states/<id> call per light. ~14 small requests, runs in the same
 * thread as the curtain poll. */
/* Parse a light state object into one ha_light_t. */
static void apply_light(ha_light_t * L, const char * body) {
    char st[24] = {0};
    extract_str(body, "state", st, sizeof(st));
    if (!strcmp(st, "on"))        { L->available = 1; L->on = 1; }
    else if (!strcmp(st, "off"))  { L->available = 1; L->on = 0; }
    else                          { L->available = 0; L->on = 0; }
    int v;
    if (extract_int(body, "brightness", &v)) L->brightness = v;
}

static void poll_lights(void) {
    char body[512];
    for (int i = 0; i < ha_light_count; i++) {
        ha_light_t * L = &ha_lights[i];
        if (ha_get_state(L->entity_id, body, sizeof(body)) != 0) {
            L->available = 0;
            continue;
        }
        apply_light(L, body);
    }
}

/* ======================= Unified dynamic device list =======================
 * One user-managed list (lights, covers, switches, scripts, scenes) loaded
 * from /mnt/data/ha_devices.conf. Replaces the old fixed cover slots; the
 * Devices screen + home pinned-tiles render it. Control routes through the
 * generic ha_call_service(), state through ha_get_state(). */
#define HA_DEVICES_CONF "/mnt/data/ha_devices.conf"

ha_device_t ha_devices[HA_DEVICE_MAX];
int         ha_device_count = 0;

const char * hadev_type_str(int type) {
    switch (type) {
        case HADEV_COVER:  return "cover";
        case HADEV_SWITCH: return "switch";
        case HADEV_SCRIPT: return "script";
        case HADEV_SCENE:  return "scene";
        default:           return "light";
    }
}
int hadev_type_from_str(const char * s) {
    if (!s)                    return HADEV_LIGHT;
    if (!strcmp(s, "cover"))   return HADEV_COVER;
    if (!strcmp(s, "switch"))  return HADEV_SWITCH;
    if (!strcmp(s, "script"))  return HADEV_SCRIPT;
    if (!strcmp(s, "scene"))   return HADEV_SCENE;
    return HADEV_LIGHT;
}

/* g_dev_mtx guards the layout of ha_devices[] (add/remove shift it) and the
 * state[] strings. The HA poller / websocket threads write device state while
 * the device manager on the UI thread edits the list and the UI draws the
 * strings; before, the poller could apply a result into a shifted slot and
 * the UI could read a half-written state string. The plain int fields are
 * volatile word writes and may be read without the lock. */
static pthread_mutex_t g_dev_mtx = PTHREAD_MUTEX_INITIALIZER;

/* Copy a device's state string under the lock (for UI readers). */
void ha_device_get_state(int idx, char * out, size_t outsz) {
    if (!out || !outsz) return;
    out[0] = 0;
    pthread_mutex_lock(&g_dev_mtx);
    if (idx >= 0 && idx < ha_device_count)
        snprintf(out, outsz, "%s", ha_devices[idx].state);
    pthread_mutex_unlock(&g_dev_mtx);
}

void ha_device_get_area(int idx, char * out, size_t outsz) {
    if (!out || !outsz) return;
    out[0] = 0;
    pthread_mutex_lock(&g_dev_mtx);
    if (idx >= 0 && idx < ha_device_count)
        snprintf(out, outsz, "%s", ha_devices[idx].area);
    pthread_mutex_unlock(&g_dev_mtx);
}

static void devices_save_unlocked(void) {
    FILE * f = fopen(HA_DEVICES_CONF, "w");
    if (!f) return;
    fprintf(f, "# type|entity_id|Name|pin   (type = light|cover|switch|script|scene)\n");
    for (int i = 0; i < ha_device_count; i++) {
        ha_device_t * D = &ha_devices[i];
        fprintf(f, "%s|%s|%s|%d\n", hadev_type_str(D->type),
                D->entity_id, D->name, D->pin_home ? 1 : 0);
    }
    fclose(f);
}

static void devices_add(int type, const char * entity, const char * name, int pin) {
    if (ha_device_count >= HA_DEVICE_MAX || !entity || !entity[0]) return;
    if (!ha_id_safe(entity)) return;
    ha_device_t * D = &ha_devices[ha_device_count++];
    memset((void *)D, 0, sizeof *D);
    D->type = type;
    snprintf(D->entity_id, sizeof D->entity_id, "%s", entity);
    snprintf(D->name, sizeof D->name, "%s", (name && name[0]) ? name : entity);
    D->pin_home   = pin ? 1 : 0;
    D->brightness = -1;
    D->position   = -1;
}

static void devices_load_unlocked(void);
void ha_devices_load(void) {
    pthread_mutex_lock(&g_dev_mtx);
    devices_load_unlocked();
    pthread_mutex_unlock(&g_dev_mtx);
}

static void devices_load_unlocked(void) {
    ha_device_count = 0;
    FILE * f = fopen(HA_DEVICES_CONF, "r");
    if (f) {
        char line[200];
        while (fgets(line, sizeof line, f) && ha_device_count < HA_DEVICE_MAX) {
            char * nl = strchr(line, '\n'); if (nl) *nl = 0;
            char * cr = strchr(line, '\r'); if (cr) *cr = 0;
            if (!line[0] || line[0] == '#') continue;
            /* type | entity_id | name | pin */
            char * p_ent = strchr(line, '|'); if (!p_ent) continue; *p_ent++ = 0;
            const char * name = ""; int pin = 0;
            char * p_name = strchr(p_ent, '|');
            if (p_name) {
                *p_name++ = 0;
                char * p_pin = strchr(p_name, '|');
                if (p_pin) { *p_pin++ = 0; pin = atoi(p_pin); }
                name = p_name;
            }
            devices_add(hadev_type_from_str(line), p_ent, name, pin);
        }
        fclose(f);
        fprintf(stderr, "[ha] loaded %d devices from " HA_DEVICES_CONF "\n", ha_device_count);
        return;
    }
    /* No ha_devices.conf yet — migrate from the legacy ha_lights.conf and the
     * old fixed curtain/blinds cover slots, then persist so future edits stick. */
    ha_lights_load();
    for (int i = 0; i < ha_light_count; i++)
        devices_add(HADEV_LIGHT, ha_lights[i].entity_id, ha_lights[i].name, 0);
    /* pin=0: devices are opt-in for the home quick-tiles (toggle "Home" per
     * device in Settings -> Devices). Keeps the default home uncluttered; the
     * full list is always one tap away on the Devices screen. */
    if (settings.curtain_entity[0])
        devices_add(HADEV_COVER, settings.curtain_entity, tr("Gordijnen", "Curtains"), 0);
    if (settings.blinds_entity[0])
        devices_add(HADEV_COVER, settings.blinds_entity,  tr("Jaloezieen", "Blinds"), 0);
    if (ha_device_count > 0) devices_save_unlocked();
    fprintf(stderr, "[ha] migrated %d devices to " HA_DEVICES_CONF "\n", ha_device_count);
}

/* Parse a state object into one device (by type). */
static void apply_device(ha_device_t * D, const char * body) {
    char st[24] = {0};
    extract_str(body, "state", st, sizeof st);
    if (D->type == HADEV_COVER) {
        D->available = (st[0] && strcmp(st, "unavailable") && strcmp(st, "unknown"));
        snprintf(D->state, sizeof D->state, "%s", st);
        int v;
        if (extract_int(body, "current_position", &v)) D->position = v;
    } else {                          /* light / switch */
        if (!strcmp(st, "on"))        { D->available = 1; D->on = 1; }
        else if (!strcmp(st, "off"))  { D->available = 1; D->on = 0; }
        else                          { D->available = 0; D->on = 0; }
        int v;
        if (extract_int(body, "brightness", &v)) { D->brightness = v; if (D->type == HADEV_LIGHT) D->dimmable = 1; }
        /* "supported_color_modes":["onoff"] is the only mode without a
         * brightness; any other mode (brightness, color_temp, hs, ...) dims. */
        const char * m = D->type == HADEV_LIGHT ? strstr(body, "\"supported_color_modes\"") : NULL;
        if (m) {                         /* the array must follow the key (null = unknown) */
            m += strlen("\"supported_color_modes\"");
            while (*m == ' ' || *m == ':') m++;
            if (*m != '[') m = NULL;
        }
        if (m) {
            const char * e = strchr(m, ']');
            if (e) {
                int other = 0;
                for (const char * q = m; q < e; q++) {
                    if (*q != '"') continue;
                    const char * w = q + 1;
                    const char * we = memchr(w, '"', (size_t)(e - w));
                    if (!we) break;
                    if (!(we - w == 5 && !strncmp(w, "onoff", 5))) other = 1;
                    q = we;
                }
                D->dimmable = other;
            }
        }
    }
}

/* Refresh every stateful device — one /api/states call each. Scripts/scenes
 * are stateless and skipped. */
static void poll_devices(void) {
    /* A colour light's state is ~1.5 KB (effect lists, colour attributes);
     * supported_color_modes must fit for the dimmable flag. */
    char body[2560];
    for (int i = 0; ; i++) {
        /* Snapshot this slot's entity under the lock, fetch without it (it
         * is a network call), then re-find the entity: the device manager may
         * have added/removed devices meanwhile, shifting the array. */
        char ent[64];
        int type;
        pthread_mutex_lock(&g_dev_mtx);
        if (i >= ha_device_count) { pthread_mutex_unlock(&g_dev_mtx); break; }
        snprintf(ent, sizeof ent, "%s", ha_devices[i].entity_id);
        type = ha_devices[i].type;
        pthread_mutex_unlock(&g_dev_mtx);
        if (type == HADEV_SCRIPT || type == HADEV_SCENE) continue;

        int rc = ha_get_state(ent, body, sizeof body);
        pthread_mutex_lock(&g_dev_mtx);
        for (int k = 0; k < ha_device_count; k++) {
            if (strcmp(ha_devices[k].entity_id, ent) != 0) continue;
            if (rc != 0) ha_devices[k].available = 0;
            else         apply_device(&ha_devices[k], body);
            break;
        }
        pthread_mutex_unlock(&g_dev_mtx);
    }
}

/* Generic fire-and-forget service call + a quick re-poll so the screen
 * reflects the result within a second instead of waiting for the next pass. */
struct ha_svc_arg { char domain[24]; char service[24]; char entity[64]; };   /* "input_boolean" */
static void * ha_svc_thread(void * arg) {
    struct ha_svc_arg * a = (struct ha_svc_arg *)arg;
    ha_call_service(a->domain, a->service, a->entity, NULL);
    poll_devices();
    if (tile_ext_wants_ha(a->entity)) {        /* an Integratie tile shows it */
        char body[8192];
        int ok = ha_get_state(a->entity, body, sizeof body) == 0 && strstr(body, "\"state\"");
        tile_ext_apply_ha(a->entity, body, ok);
    }
    free(a);
    return NULL;
}
static void ha_service_async(const char * domain, const char * service, const char * entity) {
    struct ha_svc_arg * a = malloc(sizeof *a);
    if (!a) return;
    snprintf(a->domain,  sizeof a->domain,  "%s", domain);
    snprintf(a->service, sizeof a->service, "%s", service);
    snprintf(a->entity,  sizeof a->entity,  "%s", entity);
    pthread_t t;
    if (pthread_create(&t, NULL, ha_svc_thread, a) != 0) { free(a); return; }
    pthread_detach(t);
}

/* Integratie tile tap: "<domain>.x" -> <domain>.toggle (switch / light / input_boolean). */
void ha_entity_toggle_async(const char * entity_id) {
    char dom[24];
    snprintf(dom, sizeof dom, "%.*s", (int)strcspn(entity_id, "."), entity_id);
    if (strcmp(dom, "switch") && strcmp(dom, "light") && strcmp(dom, "input_boolean")) return;
    ha_service_async(dom, "toggle", entity_id);
}

void ha_device_toggle_async(int type, const char * entity_id) {
    ha_service_async(type == HADEV_SWITCH ? "switch" : "light", "toggle", entity_id);
}
void ha_device_set_on_async(int type, const char * entity_id, int on) {
    ha_service_async(type == HADEV_SWITCH ? "switch" : "light", on ? "turn_on" : "turn_off", entity_id);
}
void ha_device_cover_async(const char * entity_id, const char * cmd) {
    const char * svc = !strcmp(cmd, "open")  ? "open_cover"
                     : !strcmp(cmd, "close") ? "close_cover"
                                             : "stop_cover";
    ha_service_async("cover", svc, entity_id);
}
void ha_device_run_async(int type, const char * entity_id) {
    ha_service_async(type == HADEV_SCENE ? "scene" : "script", "turn_on", entity_id);
}

/* Camera tile: open the doorbell overlay by hand. First start the camera's
 * stream in HA (settings.doorbell_start; a Eufy doorbell only streams when
 * asked, as the ring automation does), then show the overlay as on a ring:
 * its live loop fetches the frames while it is up. UI thread. */
void ha_doorbell_open(void) {
    const char * e = settings.doorbell_start;
    if (e[0]) {
        char dom[24];
        snprintf(dom, sizeof dom, "%.*s", (int)strcspn(e, "."), e);
        const char * svc = !strcmp(dom, "automation") ? "trigger"
                         : !strcmp(dom, "button") || !strcmp(dom, "input_button") ? "press"
                         : "turn_on";                  /* script, scene, input_boolean, switch */
        fprintf(stderr, "[ha] camera tile: %s.%s %s\n", dom, svc, e);
        ha_service_async(dom, svc, e);
    }
    ha_state.doorbell_seq++;                           /* the overlay opens (doorbell.c) */
}

/* ---- list editing (settings device manager) ---- */
int ha_device_add(int type, const char * entity_id, const char * name, int pin) {
    pthread_mutex_lock(&g_dev_mtx);
    int before = ha_device_count;
    devices_add(type, entity_id, name, pin);
    int idx = (ha_device_count == before) ? -1 : ha_device_count - 1;  /* -1: full / unsafe id */
    if (idx >= 0) devices_save_unlocked();
    pthread_mutex_unlock(&g_dev_mtx);
    return idx;
}
void ha_device_remove(int idx) {
    pthread_mutex_lock(&g_dev_mtx);
    if (idx >= 0 && idx < ha_device_count) {
        for (int i = idx; i < ha_device_count - 1; i++) ha_devices[i] = ha_devices[i + 1];
        ha_device_count--;
        devices_save_unlocked();
    }
    pthread_mutex_unlock(&g_dev_mtx);
}
void ha_device_set_pin(int idx, int pin) {
    pthread_mutex_lock(&g_dev_mtx);
    if (idx >= 0 && idx < ha_device_count) {
        ha_devices[idx].pin_home = pin ? 1 : 0;
        devices_save_unlocked();
    }
    pthread_mutex_unlock(&g_dev_mtx);
}

/* Strip leading/trailing whitespace in place. Returns the input pointer
 * (possibly advanced) so callers can chain. */
static char * trim(char * s) {
    while (*s == ' ' || *s == '\t') s++;
    char * e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
    return s;
}

/* Pull the house number out of a "<num> <street>" or "<street> <num>"
 * fragment. Writes the number into *num_out (may be empty if not found)
 * and the street name into *street_out, both NUL-terminated. */
static void split_street(const char * src, char * street_out, size_t street_sz,
                                              char * num_out,    size_t num_sz) {
    street_out[0] = 0;
    num_out[0]    = 0;
    char buf[160];
    snprintf(buf, sizeof(buf), "%s", src);
    char * s = trim(buf);

    /* Case 1: leading digits — "32 Graaf Florislaan". */
    if (s[0] >= '0' && s[0] <= '9') {
        char * sp = s;
        while (*sp && *sp != ' ') sp++;
        size_t nl = (size_t)(sp - s);
        if (nl >= num_sz) nl = num_sz - 1;
        memcpy(num_out, s, nl); num_out[nl] = 0;
        while (*sp == ' ') sp++;
        snprintf(street_out, street_sz, "%s", sp);
        return;
    }
    /* Case 2: trailing digits — "Graafland 32". Scan back from end. */
    size_t L = strlen(s);
    if (L == 0) return;
    char * end = s + L;
    char * p = end;
    while (p > s && p[-1] >= '0' && p[-1] <= '9') p--;
    if (p < end && p > s && p[-1] == ' ') {
        snprintf(num_out, num_sz, "%s", p);
        *--p = 0;
        snprintf(street_out, street_sz, "%s", trim(s));
        return;
    }
    /* No number recognised — treat the whole thing as street. */
    snprintf(street_out, street_sz, "%s", s);
}

/* Strip a leading postcode (e.g. "1693 AT Wervershoof" → "Wervershoof"). */
static const char * strip_postcode(const char * city) {
    while (*city == ' ') city++;
    const char * p = city;
    int saw_digit = 0;
    while ((*p >= '0' && *p <= '9') || *p == ' ') { if (*p >= '0') saw_digit = 1; p++; }
    if (saw_digit) {
        /* skip an optional letter block ("AT") + spaces */
        while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) p++;
        while (*p == ' ') p++;
        if (*p) return p;
    }
    return city;
}

/* Fetch a device_tracker.life360_* and format as "City > Street > Number".
 *   home → "home"
 *   else → "<city/region> > <street> > <number>"
 * Falls back gracefully when fields are missing: drops the empty
 * segments instead of leaving stray "> >" markers. */
/* Life360's address attribute often lacks the city (just "street, province"),
 * so reverse-geocode the GPS via OSM Nominatim to get the real town/city.
 * Cached per person on a ~100m grid so we don't hammer the service. */
static char geo_key[3][40];
static char geo_city[3][64];
/* Reverse-geocode lat/lon for a tracker.
 *   want_street=0 → town/city name (zoom 14) — used to supplement a Life360
 *                   address that only carries the province.
 *   want_street=1 → street name (zoom 18, the road field, NO house number) —
 *                   used for GPS-only trackers (e.g. a Google Find My car) where
 *                   the street is more useful than the town. Falls back to the
 *                   town when no road is returned (e.g. on open road / water). */
static void reverse_city(double lat, double lon, int person, int want_street,
                         char * out, size_t osz) {
    out[0] = 0;
    if (person < 0 || person > 2) return;
    char key[40];
    snprintf(key, sizeof key, "%d:%.3f,%.3f", want_street, lat, lon);   /* ~100m bucket */
    if (strcmp(key, geo_key[person]) == 0) { snprintf(out, osz, "%s", geo_city[person]); return; }
    char cmd[400];
    snprintf(cmd, sizeof cmd,
        "/usr/bin/curl -fsSL " CURL_NOVERIFY "--max-time 8 -A 'freetoon-lvgl/1.0' "
        "'https://nominatim.openstreetmap.org/reverse?lat=%.5f&lon=%.5f"
        "&format=json&zoom=%d&addressdetails=1'", lat, lon, want_street ? 18 : 14);
    FILE * fp = popen(cmd, "r");
    if (!fp) return;
    static char body[4096];
    size_t n = fread(body, 1, sizeof body - 1, fp);
    pclose(fp);
    body[n] = 0;
    /* Street first when asked (road, then pedestrian/footway-style ways). */
    if (want_street) {
        const char * skeys[] = { "road", "pedestrian", "footway", "cycleway", "path", NULL };
        for (int i = 0; skeys[i]; i++)
            if (extract_str(body, skeys[i], out, osz) && out[0]) break;
    }
    /* City/town — the want_street fallback, or the primary result otherwise. */
    if (!out[0]) {
        const char * keys[] = { "city", "town", "village", "municipality", "suburb", NULL };
        for (int i = 0; keys[i]; i++)
            if (extract_str(body, keys[i], out, osz) && out[0]) break;
    }
    snprintf(geo_key[person], sizeof geo_key[person], "%s", key);
    snprintf(geo_city[person], sizeof geo_city[person], "%s", out);
}

/* Persist / restore the last good fix for all three trackers, so a tag
 * drop-out or a UI restart keeps showing the last known location. */
static void ha_trackers_load(void) {
    FILE * f = fopen(HA_TRACKERS_PATH, "r");
    if (!f) return;
    float la, lo, lb, ob, lc, oc;
    if (fscanf(f, "%f %f %f %f %f %f", &la, &lo, &lb, &ob, &lc, &oc) == 6) {
        ha_state.lat_a = la; ha_state.lon_a = lo;
        ha_state.lat_b = lb; ha_state.lon_b = ob;
        ha_state.lat_c = lc; ha_state.lon_c = oc;
    }
    fclose(f);
}
static void ha_trackers_save(void) {
    FILE * f = fopen(HA_TRACKERS_PATH, "w");
    if (!f) return;
    fprintf(f, "%.6f %.6f\n%.6f %.6f\n%.6f %.6f\n",
            ha_state.lat_a, ha_state.lon_a,
            ha_state.lat_b, ha_state.lon_b,
            ha_state.lat_c, ha_state.lon_c);
    fclose(f);
}

/* Parse a life360 state object (REST /api/states body or a WS new_state) into
 * the location string + coords. */
static void apply_life360(const char * body, char * out, size_t outsz,
                          volatile float * lat, volatile float * lon, int person) {
    if (lat && lon) {
        double dlat, dlon;
        if (extract_double(body, "latitude", &dlat) &&
            extract_double(body, "longitude", &dlon)) {
            float nlat = (float)dlat, nlon = (float)dlon;
            /* Only rewrite the persist file on a real change (>~1 m) so periodic
             * polls re-reading the same fix don't churn the eMMC. */
            float ddlat = nlat - *lat, ddlon = nlon - *lon;
            if (ddlat < 0) ddlat = -ddlat;
            if (ddlon < 0) ddlon = -ddlon;
            int changed = (ddlat > 1e-5f || ddlon > 1e-5f);
            *lat = nlat; *lon = nlon;
            if (changed) ha_trackers_save();
        }
    }
    char state[24] = {0};
    extract_str(body, "state", state, sizeof(state));
    char addr[160] = {0};
    extract_str(body, "address", addr, sizeof(addr));

    if (!addr[0]) {
        /* GPS-only tracker (no Life360 address, e.g. a Google Find My car).
         * Its fix is noisy (±tens of metres), so HA's home zone flaps the
         * state between "home" and "not_home" while the device is parked in
         * one spot. Always reverse-geocode the street from the coordinates —
         * even when HA says "home" — so the label is a stable street name
         * instead of a flapping home/away. Falls back to "home"/raw state only
         * when there are no usable coords. */
        if (lat && lon && (*lat != 0.0f || *lon != 0.0f)) {
            char gstreet[64] = {0};
            reverse_city(*lat, *lon, person, 1, gstreet, sizeof gstreet);
            if (gstreet[0]) { snprintf(out, outsz, "%s", gstreet); return; }
        }
        if (strcasecmp(state, "home") == 0) { snprintf(out, outsz, "home"); return; }
        if (state[0]) snprintf(out, outsz, "%s", state);
        return;
    }
    /* Trackers that carry an address (Life360) keep honouring the home zone. */
    if (strcasecmp(state, "home") == 0) {
        snprintf(out, outsz, "home");
        return;
    }
    /* Split address on commas — Life360 emits e.g.
     *   "32 Graaf Florislaan, North Holland"
     *   "Graafland 32, 1693AT Wervershoof, Netherlands"
     * We treat parts[0] as the street, parts[1] (postcode stripped) as
     * the city/region; deeper parts (country) get ignored. */
    char work[160];
    snprintf(work, sizeof(work), "%s", addr);
    char * c1 = strchr(work, ',');
    if (c1) *c1 = 0;
    char * c2 = (c1 ? strchr(c1 + 1, ',') : NULL);
    if (c2) *c2 = 0;

    char street[96] = {0}, num[16] = {0};
    split_street(work, street, sizeof(street), num, sizeof(num));
    /* Prefer the reverse-geocoded city (Life360 only gives the province); fall
     * back to the address's region segment when geocoding has nothing yet. */
    char gcity[64] = {0};
    if (lat && lon && (*lat != 0.0f || *lon != 0.0f))
        reverse_city(*lat, *lon, person, 0, gcity, sizeof gcity);   /* city to supplement the address */
    const char * city = gcity[0] ? gcity : (c1 ? strip_postcode(trim(c1 + 1)) : "");

    /* Compose "city > street > number" with graceful elision. */
    char tmp[160];
    int n = 0;
    if (city && city[0]) n += snprintf(tmp + n, sizeof(tmp) - n, "%s", city);
    if (street[0]) n += snprintf(tmp + n, sizeof(tmp) - n,
                                 "%s%s", (n ? " > " : ""), street);
    if (num[0])    n += snprintf(tmp + n, sizeof(tmp) - n,
                                 "%s%s", (n ? " > " : ""), num);
    str_copy(out, outsz, n ? tmp : addr);
}

static void poll_life360_one(const char * entity_id, char * out, size_t outsz,
                             volatile float * lat, volatile float * lon, int person) {
    char body[1536];
    if (ha_get_state(entity_id, body, sizeof(body)) == 0)
        apply_life360(body, out, outsz, lat, lon, person);
}

/* Read one numeric HA sensor. HA renders every state as a string, and an entity
 * that is merely stale reads "unknown"/"unavailable" — which strtod would
 * happily turn into 0.0, i.e. a plausible-looking 0 W. Reject those explicitly
 * and leave the previous reading (and have_*) alone. */
static int apply_ha_number(const char * json, volatile float * out, volatile int * have) {
    char st[32];
    if (!extract_str(json, "state", st, sizeof st)) return -1;
    if (!strcmp(st, "unknown") || !strcmp(st, "unavailable") || !st[0]) return -1;
    char * end = NULL;
    double v = strtod(st, &end);
    if (end == st) return -1;              /* not a number at all */
    *out = (float)v;
    *have = 1;
    return 0;
}

/* A lifetime energy sensor, in Wh. HA reports kWh mostly, some integrations
 * Wh or MWh; a sensor without a known energy unit is refused (a W sensor
 * picked by mistake would otherwise count as a counter). */
static int apply_ha_energy(const char * json, const char * entity,
                           volatile double * out_wh, volatile int * have) {
    char st[32], unit[16] = "";
    if (!extract_str(json, "state", st, sizeof st)) return -1;
    if (!strcmp(st, "unknown") || !strcmp(st, "unavailable") || !st[0]) return -1;
    char * end = NULL;
    double v = strtod(st, &end);
    if (end == st || v < 0) return -1;
    extract_str(json, "unit_of_measurement", unit, sizeof unit);
    double mul;
    if (!strcmp(unit, "kWh")) mul = 1000.0;
    else if (!strcmp(unit, "Wh")) mul = 1.0;
    else if (!strcmp(unit, "MWh")) mul = 1e6;
    else {
        if (!*have) fprintf(stderr, "[ha] %s: unit '%s' is not kWh / Wh / MWh, ignored\n",
                            entity, unit);
        return -1;
    }
    if (!*have)
        fprintf(stderr, "[ha] energy counter %s: %.3f %s = %.0f Wh\n", entity, v, unit, v * mul);
    *out_wh = v * mul;
    *have = 1;
    return 0;
}

static int poll_ha_number(const char * entity_id, volatile float * out, volatile int * have) {
    char body[1024];
    if (!entity_id[0]) { *have = 0; return -1; }
    if (ha_get_state(entity_id, body, sizeof body) != 0) return -1;
    return apply_ha_number(body, out, have);
}

/* An energy counter entity (kWh / Wh / MWh) into *out_wh; "" clears *have. */
static void poll_ha_energy(const char * entity_id, volatile double * out_wh, volatile int * have) {
    if (!entity_id[0]) { *have = 0; return; }
    char body[2048];
    if (ha_get_state(entity_id, body, sizeof body) == 0)
        apply_ha_energy(body, entity_id, out_wh, have);
}

/* Energy + solar sensors. Solar is polled regardless of energy_source: it is a
 * separate reading (gross production), not an alternative to the meter. */
static void poll_energy(void) {
    if (ENERGY_SOURCE_OF(ENERGY_VAL_POWER) == ENERGY_SRC_HA)
        poll_ha_number(settings.ha_power_entity, &ha_state.energy_power_w, &ha_state.have_power);
    if (ENERGY_SOURCE_OF(ENERGY_VAL_GAS) == ENERGY_SRC_HA)
        poll_ha_number(settings.ha_gas_entity,   &ha_state.energy_gas_m3,  &ha_state.have_gas);
    poll_ha_number(settings.ha_solar_entity, &ha_state.solar_w, &ha_state.have_solar);
    if (settings.ha_solar_total_entity[0]) {
        char body[2048];
        if (ha_get_state(settings.ha_solar_total_entity, body, sizeof body) == 0)
            apply_ha_energy(body, settings.ha_solar_total_entity,
                            &ha_state.solar_total_wh, &ha_state.have_solar_total);
    } else {
        ha_state.have_solar_total = 0;
    }
    poll_ha_energy(ENERGY_SOURCE_OF(ENERGY_VAL_ELEC) == ENERGY_SRC_HA ? settings.ha_elec_t1_entity : "",
                   &ha_state.elec_t1_wh, &ha_state.have_elec_t1);
    poll_ha_energy(ENERGY_SOURCE_OF(ENERGY_VAL_ELEC) == ENERGY_SRC_HA ? settings.ha_elec_t2_entity : "",
                   &ha_state.elec_t2_wh, &ha_state.have_elec_t2);
}

static void poll_life360(void) {
    if (settings.life360_a_entity[0])
        poll_life360_one(settings.life360_a_entity,
                         ha_state.loc_a, sizeof(ha_state.loc_a),
                         &ha_state.lat_a, &ha_state.lon_a, 0);
    if (settings.life360_b_entity[0])
        poll_life360_one(settings.life360_b_entity,
                         ha_state.loc_b,   sizeof(ha_state.loc_b),
                         &ha_state.lat_b, &ha_state.lon_b, 1);
    if (settings.life360_c_entity[0])
        poll_life360_one(settings.life360_c_entity,
                         ha_state.loc_c,   sizeof(ha_state.loc_c),
                         &ha_state.lat_c, &ha_state.lon_c, 2);
}

/* curl options for the doorbell camera URL. -k: cameras on the LAN with
 * https mostly have a self-signed certificate (as wget --no-check-certificate).
 * --anyauth: user:password@ in the URL works with Basic and Digest login
 * (Dafang Hacks' lighttpd asks for Digest; curl only sends Basic unasked). */
#define CAM_CURL_OPTS CURL_NOVERIFY "--anyauth "

/* Fetch a fresh snapshot of the configured doorbell camera into
 * DOORBELL_SNAP_PATH (JPEG). Returns 0 on success. */
static int fetch_doorbell_snapshot(void) {
    if (settings.doorbell_stream_url[0]) {
        char snap_url[350];
        snprintf(snap_url, sizeof(snap_url), "%s", settings.doorbell_stream_url);
        /* go2rtc: its player page (stream.html) and its MJPEG stream
         * (api/stream.mjpeg, which stays empty when go2rtc cannot transcode
         * the camera's H.264) both have a single-frame form, api/frame.jpeg */
        static const char * const G2R[] = { "/stream.html?src=", "/api/stream.mjpeg?src=" };
        for (size_t k = 0; k < sizeof G2R / sizeof G2R[0]; k++) {
            char * h = strstr(snap_url, G2R[k]);
            if (!h) continue;
            char rest[128];
            snprintf(rest, sizeof(rest), "%s", h + strlen(G2R[k]));
            snprintf(h, sizeof(snap_url) - (h - snap_url), "/api/frame.jpeg?src=%s", rest);
            break;
        }
        if (strstr(snap_url, "frame.jpeg") || strstr(snap_url, ".jpg") || strstr(snap_url, ".jpeg")) {
            char cmd[1024], tmp[160], qurl[720];
            snprintf(tmp, sizeof(tmp), "%s.tmp", DOORBELL_SNAP_PATH);
            if (!sh_is_http_url(snap_url) || !sh_quote(qurl, sizeof qurl, snap_url)) return -1;
            /* 8 s: go2rtc starts a transcoder per frame request (~2 s seen) */
            snprintf(cmd, sizeof(cmd),
                "/usr/bin/curl -s " CAM_CURL_OPTS "--max-time 8 --connect-timeout 2 -o '%s' %s 2>/dev/null",
                tmp, qurl);
            time_t t0 = time(NULL);
            int rc = system(cmd);
            struct stat st;
            long sz = (stat(tmp, &st) == 0) ? (long)st.st_size : -1;
            if (rc != 0 || sz <= 100)   /* e.g. 0 bytes while the camera's stream starts */
                fprintf(stderr, "[doorbell] frame request: no frame (rc=%d, %ld bytes, %ld s)\n",
                        rc, sz, (long)(time(NULL) - t0));
            if (rc == 0 && sz > 100) {
                rename(tmp, DOORBELL_SNAP_PATH);
                return 0;
            }
            unlink(tmp);
            /* No fall-back to HA's camera snapshot here: for a camera that
             * streams on request (Eufy) that is the picture of the last
             * ring, which replaced the live frames after one slow request. */
            return -1;
        }
        /* Any other http URL (not an MJPEG stream): a camera's still image
         * such as .../current.cgi or .../snapshot.cgi, fetched again ~1x/s
         * while the overlay is up. Only a real JPEG (FF D8) is used; an HTML
         * page or a multipart stream falls back to HA's camera snapshot, as
         * before this was added. user:password@ in the URL is passed on. */
        if (!strstr(snap_url, ".mjpeg") && sh_is_http_url(snap_url)) {
            char cmd[1024], tmp[160], qurl[720];
            snprintf(tmp, sizeof(tmp), "%s.tmp", DOORBELL_SNAP_PATH);
            if (sh_quote(qurl, sizeof qurl, snap_url)) {
                snprintf(cmd, sizeof(cmd),
                    "/usr/bin/curl -s " CAM_CURL_OPTS "--max-time 6 --connect-timeout 2 -o '%s' %s 2>/dev/null",
                    tmp, qurl);
                int rc = system(cmd);
                unsigned char magic[2] = { 0, 0 };
                FILE * f = rc == 0 ? fopen(tmp, "rb") : NULL;
                size_t got = f ? fread(magic, 1, 2, f) : 0;
                if (f) fclose(f);
                if (got == 2 && magic[0] == 0xFF && magic[1] == 0xD8) {
                    rename(tmp, DOORBELL_SNAP_PATH);
                    return 0;
                }
                unlink(tmp);
                static int warned;
                if (!warned) {
                    warned = 1;
                    fprintf(stderr, "[doorbell] camera URL gave no JPEG (rc=%d): HA camera instead, if set\n", rc);
                }
            }
        }
    }
    if (!g_token[0] || !ha_id_safe(settings.doorbell_camera)) return -1;
    char cmd[1024], hp[192], tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", DOORBELL_SNAP_PATH);
    snprintf(cmd, sizeof(cmd),
        "/usr/bin/curl -s %s--max-time 4 --connect-timeout 2 "
        "-H 'Authorization: Bearer %s' "
        "-o '%s' '%s://%s/api/camera_proxy/%s' 2>/dev/null",
        ha_tls_opt(), g_token, tmp,
        ha_scheme(), ha_hostport(hp, sizeof hp), settings.doorbell_camera);
    int rc = system(cmd);
    if (rc == 0) {
        struct stat st;
        if (stat(tmp, &st) == 0 && st.st_size > 100) {
            rename(tmp, DOORBELL_SNAP_PATH);
            return 0;
        }
        unlink(tmp);
    }
    return -1;
}

/* Stream an MJPEG (multipart/x-mixed-replace) feed while the overlay is up,
 * writing each JPEG frame to DOORBELL_SNAP_PATH and bumping doorbell_frame so
 * the UI redraws it. Server-transcoded MJPEG (e.g. a Frigate/go2rtc resized
 * stream) keeps the Toon's job to cheap JPEG decode. Runs in the poll thread;
 * returns when doorbell_live clears or the stream drops. */
static int stream_doorbell_mjpeg(void) {   /* frames written */
    char cmd[1024], qurl[720];
    if (!sh_is_http_url(settings.doorbell_stream_url) ||
        !sh_quote(qurl, sizeof qurl, settings.doorbell_stream_url)) return 0;
    snprintf(cmd, sizeof(cmd),
        "/usr/bin/curl -s " CAM_CURL_OPTS "--max-time 120 %s 2>/dev/null", qurl);
    FILE * p = popen(cmd, "r");
    if (!p) return 0;

    /* Accumulate bytes, split on JPEG SOI(FFD8FF)/EOI(FFD9). We don't parse the
     * MIME boundary — scanning for JPEG markers is simpler and boundary-agnostic.
     * read() (not fread, which waits until the whole buffer is full) hands
     * over what has arrived; the buffer grows up to DB_MJPEG_MAX, as a frame
     * of a 2K camera (go2rtc MJPEG of a Eufy doorbell) is well over 256 KB:
     * the old fixed 256 KB buffer dropped every frame and only the first
     * snapshot showed. */
    #define DB_MJPEG_MAX (2 * 1024 * 1024)
    static unsigned char * buf = NULL;
    static size_t cap = 0;
    if (!buf) { cap = 512 * 1024; buf = malloc(cap); if (!buf) { cap = 0; pclose(p); return 0; } }
    size_t len = 0, eoi_from = 2;          /* EOI search resumes here (big frames) */
    int have_soi = 0, logged = 0, frames = 0;
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", DOORBELL_SNAP_PATH);
    int fd = fileno(p);

    while (ha_state.doorbell_live) {
        if (len == cap) {                  /* a frame larger than the buffer: grow */
            unsigned char * nb = cap < DB_MJPEG_MAX ? realloc(buf, cap * 2) : NULL;
            if (nb) { buf = nb; cap *= 2; }
            else {
                fprintf(stderr, "[doorbell] MJPEG frame over %d KB dropped\n", DB_MJPEG_MAX / 1024);
                len = 0; have_soi = 0; eoi_from = 2;
            }
        }
        ssize_t n = read(fd, buf + len, cap - len);
        if (n <= 0) break;                 /* stream ended / timed out */
        len += (size_t)n;

        for (;;) {
            if (!have_soi) {
                size_t i;
                for (i = 0; i + 2 < len; i++)
                    if (buf[i] == 0xFF && buf[i+1] == 0xD8 && buf[i+2] == 0xFF) break;
                if (i + 2 >= len) {         /* no SOI yet — keep last 2 bytes */
                    if (len > 2) { memmove(buf, buf + len - 2, 2); len = 2; }
                    break;
                }
                memmove(buf, buf + i, len - i);   /* drop pre-SOI junk */
                len -= i;
                have_soi = 1;
                eoi_from = 2;
            }
            /* find EOI (FFD9) after the SOI */
            size_t j;
            for (j = eoi_from; j + 1 < len; j++)
                if (buf[j] == 0xFF && buf[j+1] == 0xD9) break;
            if (j + 1 >= len) {             /* incomplete frame: read more (grows above) */
                eoi_from = j > 2 ? j : 2;   /* the last byte may start FFD9 */
                break;
            }
            size_t framelen = j + 2;
            if (!logged) { logged = 1; fprintf(stderr, "[doorbell] MJPEG stream: first frame %zu KB\n", framelen / 1024); }
            FILE * fo = fopen(tmp, "wb");
            if (fo) {
                fwrite(buf, 1, framelen, fo);
                fclose(fo);
                rename(tmp, DOORBELL_SNAP_PATH);
                ha_state.doorbell_frame++;
                frames++;
            }
            memmove(buf, buf + framelen, len - framelen);
            len -= framelen;
            have_soi = 0;
            eoi_from = 2;
        }
    }
    pclose(p);
    return frames;
}

/* Edge-detect the doorbell trigger entity from a state object (REST body or
 * WS new_state). On off->on, bump ha_state.doorbell_seq so the UI shows the
 * overlay fullscreen, ring, and ask doorbell_thread for a first camera
 * snapshot. That fetch (a curl of up to 8 s) used to run right here, on the
 * WebSocket thread, and held up every other HA event meanwhile. */
static int g_bell_started;             /* doorbell_thread runs (doorbell_worker_start) */
static volatile int g_bell_snap_req;   /* a ring: doorbell_thread fetches a first frame */
static void apply_doorbell(const char * body) {
    static int armed = 0;     /* 1 once we've seen the entity "off" — avoids
                                 firing if it's already on at startup */
    char st[24] = {0};
    extract_str(body, "state", st, sizeof(st));
    int on = (!strcmp(st, "on") || !strcmp(st, "true") ||
              !strcmp(st, "pressed") || !strcmp(st, "ringing"));
    if (!on) { armed = 1; return; }
    if (!armed) return;           /* was already on — ignore */
    armed = 0;                    /* re-arm only after it returns to off */
    /* Signal the UI immediately so the doorbell overlay appears right away */
    ha_state.doorbell_seq++;
    {   /* the ring itself (not the Camera tile): ding-dong on ReToon (sound.h) */
        char key[16];
        snprintf(key, sizeof key, "%d", ha_state.doorbell_seq);
        sound_play(SOUND_DOORBELL, key);
    }
    /* Also attempt to fetch initial snapshot if camera is already awake */
    if (g_bell_started)
        g_bell_snap_req = 1;
    else if (fetch_doorbell_snapshot() == 0)   /* no worker thread: as before */
        ha_state.doorbell_frame++;
}

static void poll_doorbell(void) {
    if (!settings.doorbell_entity[0]) return;
    char body[1024];
    if (ha_get_state(settings.doorbell_entity, body, sizeof(body)) == 0)
        apply_doorbell(body);
}

/* Parse a curtain (cover) state object into ha_state. */
static void apply_curtain(const char * body) {
    ha_state.connected = 1;
    extract_str(body, "state",
                ha_state.curtain_state, sizeof(ha_state.curtain_state));
    int v;
    if (extract_int(body, "current_position", &v)) ha_state.curtain_pos = v;
    if (extract_int(body, "is_closed",        &v)) ha_state.curtain_is_closed = v;
}

static void poll_once(void) {
    static int miss = 0;
    char body[1024];
    if (!CURTAIN_GROUP[0]) return;   /* no curtain entity configured */
    if (ha_get_state(CURTAIN_GROUP, body, sizeof(body)) != 0) {
        /* Single failed fetch isn't enough to drop the offline flag — HA
         * can be slow during its own service-call processing. Tolerate up
         * to 2 consecutive misses before the UI shows "(HA offline)". */
        if (++miss >= 2) ha_state.connected = 0;
        return;
    }
    miss = 0;
    apply_curtain(body);

    /* Battery — take the min of the two child curtain sensors so the UI
     * shows the one that needs charging first. */
    int bat_min = 100;
    for (const char * id = CURTAIN_LEFT; ; id = CURTAIN_RIGHT) {
        char b[512];
        if (ha_get_state(id, b, sizeof(b)) == 0) {
            char st[16];
            if (extract_str(b, "state", st, sizeof(st))) {
                int p = atoi(st);
                if (p > 0 && p < bat_min) bat_min = p;
            }
        }
        if (strcmp(id, CURTAIN_RIGHT) == 0) break;
    }
    ha_state.curtain_battery = bat_min;
}

/* ======================= Home Assistant WebSocket ======================= */
/* Push instead of polling: connect ws://host/api/websocket, authenticate with
 * the long-lived token, then subscribe_events(state_changed) and update state
 * as events arrive. Current state is seeded once over REST on each (re)connect,
 * since the event stream only carries future changes. */

static const char WS_B64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void ws_b64(const unsigned char * in, int n, char * out) {
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        int v = in[i] << 16;
        if (i + 1 < n) v |= in[i + 1] << 8;
        if (i + 2 < n) v |= in[i + 2];
        out[o++] = WS_B64[(v >> 18) & 63];
        out[o++] = WS_B64[(v >> 12) & 63];
        out[o++] = (i + 1 < n) ? WS_B64[(v >> 6) & 63] : '=';
        out[o++] = (i + 2 < n) ? WS_B64[v & 63] : '=';
    }
    out[o] = 0;
}
static int ws_write_n(int fd, const void * b, size_t n) {
    const char * p = b; size_t left = n;
    while (left) { ssize_t w = send(fd, p, left, MSG_NOSIGNAL);
        if (w <= 0) { if (errno == EINTR) continue; return -1; } p += w; left -= (size_t)w; }
    return 0;
}
static int ws_read_n(int fd, void * b, size_t n) {
    char * p = b; size_t left = n;
    while (left) { ssize_t r = recv(fd, p, left, 0);
        if (r == 0) return -1;
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        p += r; left -= (size_t)r; }
    return 0;
}
/* Send one masked client frame (opcode 1=text, 9=ping). */
static int ws_send(int fd, int opcode, const unsigned char * data, size_t len) {
    unsigned char h[8]; int n = 0;
    h[n++] = (unsigned char)(0x80 | opcode);
    if (len < 126) h[n++] = (unsigned char)(0x80 | len);
    else if (len < 65536) { h[n++] = 0x80 | 126; h[n++] = (len >> 8) & 0xff; h[n++] = len & 0xff; }
    else return -1;
    unsigned char mask[4];
    for (int i = 0; i < 4; i++) mask[i] = (unsigned char)(rand() & 0xff);
    if (ws_write_n(fd, h, n) < 0 || ws_write_n(fd, mask, 4) < 0) return -1;
    unsigned char tmp[1024];
    for (size_t i = 0; i < len; ) {
        size_t c = len - i; if (c > sizeof tmp) c = sizeof tmp;
        for (size_t j = 0; j < c; j++) tmp[j] = data[i + j] ^ mask[(i + j) & 3];
        if (ws_write_n(fd, tmp, c) < 0) return -1;
        i += c;
    }
    return 0;
}
/* Receive one (possibly fragmented) message; replies to pings. */
static int ws_recv_msg(int fd, char * buf, size_t bufsz) {
    size_t total = 0;
    for (;;) {
        unsigned char h2[2];
        if (ws_read_n(fd, h2, 2) < 0) return -1;
        int fin = h2[0] & 0x80, opcode = h2[0] & 0x0f;
        unsigned long len = h2[1] & 0x7f;
        if (len == 126) { unsigned char e[2]; if (ws_read_n(fd, e, 2) < 0) return -1; len = (e[0] << 8) | e[1]; }
        else if (len == 127) { unsigned char e[8]; if (ws_read_n(fd, e, 8) < 0) return -1;
            len = 0; for (int i = 4; i < 8; i++) len = (len << 8) | e[i]; }
        size_t room = (total < bufsz - 1) ? bufsz - 1 - total : 0;
        size_t take = (len < room) ? (size_t)len : room;
        if (take && ws_read_n(fd, buf + total, take) < 0) return -1;
        size_t drop = (size_t)len - take;
        while (drop) { char j[512]; size_t d = drop > sizeof j ? sizeof j : drop;
            if (ws_read_n(fd, j, d) < 0) return -1;
            drop -= d; }
        if (opcode == 0x8) return -1;                         /* close */
        if (opcode == 0x9) { ws_send(fd, 0xA, NULL, 0); continue; }  /* ping→pong */
        if (opcode == 0xA) continue;                          /* pong */
        total += take;
        if (fin) { buf[total] = 0; return (int)total; }
    }
}
static int ws_connect(void) {
    char host[80], port[8];
    /* This is a plaintext WebSocket. An https:// HA has no wss here, so the live
     * push loop stays down while REST (which does speak TLS) keeps the UI fed —
     * state just refreshes on the poll interval instead of instantly. */
    if (ha_is_https()) {
        static int warned = 0;
        if (!warned) { warned = 1;
            fprintf(stderr, "[ha] host is https:// — live WebSocket push unavailable "
                            "(no TLS in the WS client); falling back to REST polling\n"); }
        return -1;
    }
    ha_hostport(host, sizeof host);
    char * colon = strrchr(host, ':');
    if (colon) { *colon = 0; snprintf(port, sizeof port, "%s", colon + 1); }
    else snprintf(port, sizeof port, "8123");
    struct addrinfo hints = {0}, * res = NULL;
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return -1;
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); return -1; }
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc < 0) { close(fd); return -1; }
    int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    unsigned char rnd[16];
    FILE * u = fopen("/dev/urandom", "rb");
    if (u) { if (fread(rnd, 1, 16, u) != 16) {} fclose(u); }
    for (int i = 0; i < 16; i++) rnd[i] ^= (unsigned char)(rand() & 0xff);
    char key[28]; ws_b64(rnd, 16, key);
    char req[400];
    int rl = snprintf(req, sizeof req,
        "GET /api/websocket HTTP/1.1\r\nHost: %s:%s\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
        host, port, key);
    if (ws_write_n(fd, req, (size_t)rl) < 0) { close(fd); return -1; }
    char resp[1024]; size_t got = 0;
    while (got < sizeof resp - 1) {
        ssize_t r = recv(fd, resp + got, 1, 0);
        if (r <= 0) { close(fd); return -1; }
        got += (size_t)r; resp[got] = 0;
        if (got >= 4 && !strcmp(resp + got - 4, "\r\n\r\n")) break;
    }
    if (!strstr(resp, " 101")) { close(fd); return -1; }
    return fd;
}

/* Curtain battery (one of the two child sensors) — track both, show the min. */
static int s_bat_a = 100, s_bat_b = 100;
static void apply_curtain_bat(const char * ns, int side) {
    char st[16] = {0};
    if (!extract_str(ns, "state", st, sizeof st)) return;
    int p = atoi(st);
    if (p <= 0) return;
    if (side == 0) s_bat_a = p; else s_bat_b = p;
    ha_state.curtain_battery = s_bat_a < s_bat_b ? s_bat_a : s_bat_b;
}

/* Blinds cover state — mirrors apply_curtain but writes ha_state.blinds_*. */
static void apply_blinds(const char * body) {
    ha_state.connected = 1;
    extract_str(body, "state", ha_state.blinds_state, sizeof(ha_state.blinds_state));
    int v;
    if (extract_int(body, "current_position", &v)) ha_state.blinds_pos = v;
    if (extract_int(body, "is_closed", &v))        ha_state.blinds_is_closed = v;
}

/* Blinds battery (one of the two child sensors). */
static int s_blinds_bat_a = 100, s_blinds_bat_b = 100;
static void apply_blinds_bat(const char * ns, int side) {
    char st[16] = {0};
    if (!extract_str(ns, "state", st, sizeof st)) return;
    int p = atoi(st);
    if (p <= 0) return;
    if (side == 0) s_blinds_bat_a = p; else s_blinds_bat_b = p;
    ha_state.blinds_battery = s_blinds_bat_a < s_blinds_bat_b ? s_blinds_bat_a : s_blinds_bat_b;
}

/* Poll blinds cover state + battery — mirrors poll_once(). */
static void poll_blinds(void) {
    if (!settings.blinds_entity[0]) return;
    char body[1024];
    if (ha_get_state(settings.blinds_entity, body, sizeof(body)) == 0)
        apply_blinds(body);
    int bat_min = 100;
    for (const char * id = settings.blinds_bat_a; ; id = settings.blinds_bat_b) {
        char b[512];
        if (ha_get_state(id, b, sizeof(b)) == 0) {
            char st[16];
            if (extract_str(b, "state", st, sizeof(st))) {
                int p = atoi(st);
                if (p > 0 && p < bat_min) bat_min = p;
            }
        }
        if (strcmp(id, settings.blinds_bat_b) == 0) break;
    }
    ha_state.blinds_battery = bat_min;
}

/* GET /api/ — HA answers {"message":"API running."}. Used by the REST-polling
 * fallback to own the connected flag, which otherwise is only ever set as a
 * side effect of the curtain/device pollers (and so stays 0 for a user who has
 * configured neither). */
static int ha_rest_ping(void) {
    if (!g_token[0] || !HA_HOST[0]) return -1;
    char cmd[512], hp[192], body[256] = {0};
    snprintf(cmd, sizeof cmd,
        "/usr/bin/curl -s %s--max-time 6 --connect-timeout 3 "
        "-H 'Authorization: Bearer %s' '%s://%s/api/' 2>/dev/null",
        ha_tls_opt(), g_token, ha_scheme(), ha_hostport(hp, sizeof hp));
    FILE * p = popen(cmd, "r");
    if (!p) return -1;
    size_t n = fread(body, 1, sizeof body - 1, p);
    body[n] = 0;
    pclose(p);
    return strstr(body, "API running") ? 0 : -1;
}

/* Integratie tiles bound to an HA entity (tile_ext.c): REST read of each, or
 * only of those bound since the last read. */
static pthread_mutex_t g_tile_poll_mtx = PTHREAD_MUTEX_INITIALIZER;   /* body[] is static */
static void poll_tile_entities(int only_dirty) {
    pthread_mutex_lock(&g_tile_poll_mtx);
    int it = 0;
    char ent[96];
    while (tile_ext_next(TEXT_HA, &it, ent, sizeof ent, only_dirty) >= 0) {
        static char body[8192];
        int ok = ha_get_state(ent, body, sizeof body) == 0 && strstr(body, "\"state\"");
        tile_ext_apply_ha(ent, body, ok);
    }
    pthread_mutex_unlock(&g_tile_poll_mtx);
}
static void * ha_tiles_thread(void * arg) {
    (void)arg;
    if (!g_token[0]) load_token();
    poll_tile_entities(1);
    return NULL;
}
void ha_tiles_refresh_async(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, ha_tiles_thread, NULL) == 0) pthread_detach(t);
}

/* Seed all watched state once over REST (events carry only future changes);
 * also the whole poll of the REST fallback in ha_thread. */
static void seed_all(void) {
    poll_once();        /* curtain group + battery */
    poll_blinds();      /* blinds cover + battery */
    poll_lights();
    poll_devices();     /* unified device list */
    poll_life360();
    poll_energy();      /* power/gas/counters (each when HA is its source) + solar */
    poll_doorbell();    /* arms the trigger edge-detector */
    poll_tile_entities(0);   /* Integratie tiles showing an HA entity */
}

/* Route a state_changed event to the right apply_*. Scopes parsing to the
 * event's new_state object. */
static void dispatch_event(const char * msg) {
    char ent[96] = {0};
    extract_str(msg, "entity_id", ent, sizeof ent);   /* data.entity_id (first) */
    if (!ent[0]) return;
    const char * ns = strstr(msg, "\"new_state\"");
    if (!ns) return;
    /* Legacy fixed slots (curtain/blinds state+battery, life360, doorbell).
     * else-if: these are mutually exclusive by entity. No early return — the
     * device loops below still run so a curtain that's also a pinned cover
     * device updates both its tile and its Devices-screen row. */
    if      (CURTAIN_GROUP[0] && !strcmp(ent, CURTAIN_GROUP)) apply_curtain(ns);
    else if (CURTAIN_LEFT[0]  && !strcmp(ent, CURTAIN_LEFT))  apply_curtain_bat(ns, 0);
    else if (CURTAIN_RIGHT[0] && !strcmp(ent, CURTAIN_RIGHT)) apply_curtain_bat(ns, 1);
    else if (settings.blinds_entity[0] && !strcmp(ent, settings.blinds_entity)) apply_blinds(ns);
    else if (settings.blinds_bat_a[0]  && !strcmp(ent, settings.blinds_bat_a))  apply_blinds_bat(ns, 0);
    else if (settings.blinds_bat_b[0]  && !strcmp(ent, settings.blinds_bat_b))  apply_blinds_bat(ns, 1);
    else if (settings.life360_a_entity[0] && !strcmp(ent, settings.life360_a_entity))
        apply_life360(ns, ha_state.loc_a, sizeof ha_state.loc_a, &ha_state.lat_a, &ha_state.lon_a, 0);
    else if (settings.life360_b_entity[0] && !strcmp(ent, settings.life360_b_entity))
        apply_life360(ns, ha_state.loc_b, sizeof ha_state.loc_b, &ha_state.lat_b, &ha_state.lon_b, 1);
    else if (settings.life360_c_entity[0] && !strcmp(ent, settings.life360_c_entity))
        apply_life360(ns, ha_state.loc_c, sizeof ha_state.loc_c, &ha_state.lat_c, &ha_state.lon_c, 2);
    else if (settings.doorbell_entity[0] && !strcmp(ent, settings.doorbell_entity))
        apply_doorbell(ns);
    /* Energy/solar sensors — without this they would only ever hold the value
     * seed_all() read at connect, since the WS path never re-polls. */
    else if (settings.ha_solar_entity[0] && !strcmp(ent, settings.ha_solar_entity))
        apply_ha_number(ns, &ha_state.solar_w, &ha_state.have_solar);
    else if (settings.ha_solar_total_entity[0] && !strcmp(ent, settings.ha_solar_total_entity))
        apply_ha_energy(ns, ent, &ha_state.solar_total_wh, &ha_state.have_solar_total);
    else if (ENERGY_SOURCE_OF(ENERGY_VAL_ELEC) == ENERGY_SRC_HA && settings.ha_elec_t1_entity[0] &&
             !strcmp(ent, settings.ha_elec_t1_entity))
        apply_ha_energy(ns, ent, &ha_state.elec_t1_wh, &ha_state.have_elec_t1);
    else if (ENERGY_SOURCE_OF(ENERGY_VAL_ELEC) == ENERGY_SRC_HA && settings.ha_elec_t2_entity[0] &&
             !strcmp(ent, settings.ha_elec_t2_entity))
        apply_ha_energy(ns, ent, &ha_state.elec_t2_wh, &ha_state.have_elec_t2);
    else if (ENERGY_SOURCE_OF(ENERGY_VAL_POWER) == ENERGY_SRC_HA && settings.ha_power_entity[0] &&
             !strcmp(ent, settings.ha_power_entity))
        apply_ha_number(ns, &ha_state.energy_power_w, &ha_state.have_power);
    else if (ENERGY_SOURCE_OF(ENERGY_VAL_GAS) == ENERGY_SRC_HA && settings.ha_gas_entity[0] &&
             !strcmp(ent, settings.ha_gas_entity))
        apply_ha_number(ns, &ha_state.energy_gas_m3, &ha_state.have_gas);
    /* Integratie tiles showing this entity (any number of them) */
    if (tile_ext_wants_ha(ent)) tile_ext_apply_ha(ent, ns, 1);
    /* Unified device list (light/cover/switch). */
    pthread_mutex_lock(&g_dev_mtx);
    for (int i = 0; i < ha_device_count; i++)
        if (!strcmp(ent, ha_devices[i].entity_id)) { apply_device(&ha_devices[i], ns); break; }
    pthread_mutex_unlock(&g_dev_mtx);
    /* Legacy ha_lights array (old Lights screen — kept until migrated). */
    for (int i = 0; i < ha_light_count; i++)
        if (!strcmp(ent, ha_lights[i].entity_id)) { apply_light(&ha_lights[i], ns); break; }
}

/* Doorbell live footage runs on its own thread so it never blocks the event
 * stream: when the overlay is up, stream MJPEG or re-fetch the still ~1x/s. */
static void * doorbell_thread(void * arg) {
    (void)arg;
    int was_live = 0, mjpeg_dead = 0;
    while (1) {
        if (ha_state.doorbell_live) {
            g_bell_snap_req = 0;                                /* the loop below fetches frames */
            if (!was_live) { was_live = 1; mjpeg_dead = 0; }   /* the overlay just opened */
            int streamed = 0;
            if (!mjpeg_dead && settings.doorbell_stream_url[0] &&
                (strstr(settings.doorbell_stream_url, "stream.mjpeg") ||
                 strstr(settings.doorbell_stream_url, ".mjpeg"))) {
                if (stream_doorbell_mjpeg() > 0) {
                    streamed = 1;
                } else {
                    /* no frame at all (go2rtc gives an empty MJPEG stream when
                     * it cannot transcode the camera's H.264): frames one by
                     * one for the rest of this overlay (fetch_doorbell_snapshot
                     * turns go2rtc's stream.mjpeg into frame.jpeg) */
                    mjpeg_dead = 1;
                    fprintf(stderr, "[doorbell] MJPEG stream gave no frame - single frames instead\n");
                }
            }
            if (!streamed) {
                if (fetch_doorbell_snapshot() == 0) {
                    ha_state.doorbell_frame++;
                    usleep(200 * 1000);        /* a frame request itself takes ~2 s (go2rtc) */
                } else {
                    usleep(800 * 1000);
                }
            }
        } else if (g_bell_snap_req) {
            g_bell_snap_req = 0;               /* a ring (apply_doorbell): the first frame */
            was_live = 0;
            if (fetch_doorbell_snapshot() == 0) ha_state.doorbell_frame++;
        } else {
            was_live = 0;
            usleep(100 * 1000);
        }
    }
    return NULL;
}

/* ---- HA areas for the Devices hub ----------------------------------------
 * One POST /api/template renders "entity|area" for every configured device
 * (area_name() falls back to the device's area). Runs whenever the device
 * list changes, else every 30 min; a failed fetch is retried after 2 min. */
volatile int ha_device_area_gen = 0;
/* The request body file. The /tmp symlink is broken on some Toons (fopen
 * failed there, so areas never loaded); /var/volatile/tmp is RAM. The
 * simulator may not have it: fall back to /tmp there. */
static const char * ha_area_req_path(void) {
    return access("/var/volatile/tmp", W_OK) == 0 ? "/var/volatile/tmp/toonui_ha_area.json"
                                                  : "/tmp/toonui_ha_area.json";
}

static unsigned long devices_sig_unlocked(void) {
    unsigned long h = 5381u + (unsigned long)ha_device_count;
    for (int i = 0; i < ha_device_count; i++)
        for (const char * c = ha_devices[i].entity_id; *c; c++) h = h * 33u + (unsigned char)*c;
    return h;
}

static void maybe_fetch_device_areas(void) {
    static unsigned long last_sig = 0;
    static time_t next_at = 0;
    static char ents[HA_DEVICE_MAX][64];
    static char body[8 * 1024];

    pthread_mutex_lock(&g_dev_mtx);
    unsigned long sig = devices_sig_unlocked();
    int n = ha_device_count;
    for (int i = 0; i < n; i++) snprintf(ents[i], sizeof ents[i], "%s", ha_devices[i].entity_id);
    pthread_mutex_unlock(&g_dev_mtx);

    time_t now = time(NULL);
    if (sig == last_sig && now < next_at) return;
    last_sig = sig;
    next_at  = now + 120;                         /* until proven otherwise */
    if (!g_token[0] || n == 0) return;

    const char * req = ha_area_req_path();
    FILE * f = fopen(req, "w");
    if (!f) return;
    fprintf(f, "{\"template\":\"{%% for e in [");
    int k = 0;
    for (int i = 0; i < n; i++)
        if (ha_id_safe(ents[i])) fprintf(f, "%s\\\"%s\\\"", k++ ? "," : "", ents[i]);
    fprintf(f, "] %%}{{ e }}|{{ area_name(e) or '' }}\\n{%% endfor %%}\"}");
    fclose(f);

    char cmd[768], hp[192];
    snprintf(cmd, sizeof cmd,
        "/usr/bin/curl -s %s--max-time 8 --connect-timeout 3 "
        "-X POST -H 'Authorization: Bearer %s' "
        "-H 'Content-Type: application/json' "
        "--data-binary @%s "
        "'%s://%s/api/template' 2>/dev/null",
        ha_tls_opt(), g_token, req, ha_scheme(), ha_hostport(hp, sizeof hp));
    FILE * p = popen(cmd, "r");
    if (!p) { unlink(req); return; }
    size_t len = fread(body, 1, sizeof body - 1, p);
    body[len] = 0;
    pclose(p);
    unlink(req);

    int matched = 0;
    pthread_mutex_lock(&g_dev_mtx);
    for (char * line = body; line && *line; ) {
        char * nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char * bar = strchr(line, '|');
        if (bar) {
            *bar = 0;
            for (int i = 0; i < ha_device_count; i++) {
                if (strcmp(ha_devices[i].entity_id, line) != 0) continue;
                snprintf(ha_devices[i].area, sizeof ha_devices[i].area, "%s", bar + 1);
                matched++;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    pthread_mutex_unlock(&g_dev_mtx);
    if (matched) {
        next_at = now + 1800;
        ha_device_area_gen++;
        fprintf(stderr, "[ha] areas fetched for %d devices\n", matched);
    }
}

static void * ha_thread(void * arg) {
    (void)arg;
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    static char msg[64 * 1024];
    while (1) {
        int fd = ws_connect();
        if (fd < 0) {
            /* No live push — but everything the UI shows is REST underneath, so
             * poll instead of going dark. This is the only path an https:// HA
             * ever takes (the WS client has no TLS), and it also keeps entities
             * updating while a plain-http HA is restarting. */
            /* Log only on transitions — this branch re-runs every HA_POLL_S, and
             * a permanently misconfigured HA would otherwise bury the log. */
            static int rest_up = -1;   /* -1 unknown, 0 down, 1 up */
            int up = (ha_rest_ping() == 0);
            if (up != rest_up) {
                if (up) fprintf(stderr, "[ha] REST reachable — polling every %ds "
                                        "(no live push)\n", HA_POLL_S);
                else    fprintf(stderr, "[ha] unreachable at %s://%s (token %s)\n",
                                ha_scheme(), settings.ha_host, g_token[0] ? "set" : "MISSING");
                rest_up = up;
            }
            ha_state.connected = up;
            if (up) { seed_all(); maybe_fetch_device_areas(); }
            sleep(HA_POLL_S);
            continue;
        }
        /* auth_required → auth → auth_ok */
        if (ws_recv_msg(fd, msg, sizeof msg) < 0) { close(fd); sleep(5); continue; }
        char auth[320];
        snprintf(auth, sizeof auth, "{\"type\":\"auth\",\"access_token\":\"%s\"}", g_token);
        if (ws_send(fd, 0x1, (unsigned char *)auth, strlen(auth)) < 0) { close(fd); sleep(5); continue; }
        if (ws_recv_msg(fd, msg, sizeof msg) < 0 || !strstr(msg, "auth_ok")) {
            fprintf(stderr, "[ha] WS auth failed\n"); close(fd); sleep(15); continue;
        }
        seed_all();
        maybe_fetch_device_areas();
        const char * sub = "{\"id\":1,\"type\":\"subscribe_events\",\"event_type\":\"state_changed\"}";
        if (ws_send(fd, 0x1, (unsigned char *)sub, strlen(sub)) < 0) { close(fd); continue; }
        fprintf(stderr, "[ha] WebSocket connected + subscribed to state_changed\n");
        ha_state.connected = 1;            /* (was only set by the curtain / REST pollers) */
        time_t last_ping = time(NULL);
        g_ha_reconnect = 0;
        while (!g_ha_reconnect) {
            fd_set rs; FD_ZERO(&rs); FD_SET(fd, &rs);
            /* 2 s wake-ups so a Settings save (g_ha_reconnect) is picked up
             * quickly; the keep-alive ping below still goes every ~20 s. */
            struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
            int s = select(fd + 1, &rs, NULL, NULL, &tv);
            if (s < 0) { if (errno == EINTR) continue; break; }
            if (s == 0) {
                if (time(NULL) - last_ping >= 20) {
                    if (ws_send(fd, 0x9, NULL, 0) < 0) break;
                    last_ping = time(NULL);
                }
                maybe_fetch_device_areas();   /* list edited in Settings / 30-min refresh */
                poll_tile_entities(1);        /* a tile bound just now: its first value */
                continue;
            }
            int n = ws_recv_msg(fd, msg, sizeof msg);
            if (n < 0) break;
            if (strstr(msg, "state_changed")) dispatch_event(msg);
            if (time(NULL) - last_ping > 40) { if (ws_send(fd, 0x9, NULL, 0) < 0) break; last_ping = time(NULL); }
        }
        close(fd);
        ha_state.connected = 0;
        sleep(3);
    }
    return NULL;
}

static void * cover_action_thread(void * arg) {
    char * action = (char *)arg;
    ha_call_cover_service_only(action);
    /* Speed up the next poll so the tile reflects the new state quickly
     * instead of waiting up to HA_POLL_S seconds. */
    poll_once();
    free(action);
    return NULL;
}

static void fire_cover_action(const char * action) {
    pthread_t t;
    char * dup = strdup(action);
    if (!dup) return;
    if (pthread_create(&t, NULL, cover_action_thread, dup) != 0) {
        free(dup);
        return;
    }
    pthread_detach(t);
}

void ha_curtain_open_async(void)  { fire_cover_action("open_cover");  }
void ha_curtain_close_async(void) { fire_cover_action("close_cover"); }
void ha_curtain_stop_async(void)  { fire_cover_action("stop_cover");  }

/* --- brightness setter --------------------------------------------------- */
struct brightness_arg { char entity_id[64]; int pct; };
static void * brightness_action_thread(void * arg) {
    struct brightness_arg * a = (struct brightness_arg *)arg;
    if (a->pct <= 0)
        ha_call_service("light", "turn_off", a->entity_id, NULL);
    else {
        char extra[32];
        snprintf(extra, sizeof(extra), ",\"brightness_pct\":%d", a->pct);
        ha_call_service("light", "turn_on", a->entity_id, extra);
    }
    poll_lights();
    free(a);
    return NULL;
}

void ha_light_set_brightness_async(const char * entity_id, int brightness_pct) {
    struct brightness_arg * a = malloc(sizeof *a);
    if (!a) return;
    snprintf(a->entity_id, sizeof a->entity_id, "%s", entity_id);
    a->pct = brightness_pct;
    pthread_t t;
    if (pthread_create(&t, NULL, brightness_action_thread, a) != 0) { free(a); return; }
    pthread_detach(t);
}

/* --- cover position setter ----------------------------------------------- */
struct cover_pos_arg { char entity_id[64]; int pos; };
static void * cover_position_thread(void * arg) {
    struct cover_pos_arg * a = (struct cover_pos_arg *)arg;
    char extra[32];
    snprintf(extra, sizeof(extra), ",\"position\":%d", a->pos);
    ha_call_service("cover", "set_cover_position", a->entity_id, extra);
    poll_once();
    free(a);
    return NULL;
}

void ha_cover_set_position_async(const char * entity_id, int position_pct) {
    struct cover_pos_arg * a = malloc(sizeof *a);
    if (!a) return;
    snprintf(a->entity_id, sizeof a->entity_id, "%s", entity_id);
    a->pos = position_pct;
    pthread_t t;
    if (pthread_create(&t, NULL, cover_position_thread, a) != 0) { free(a); return; }
    pthread_detach(t);
}

/* Generic cover stop — same fire-and-forget pattern as the curtain stop
 * but takes an entity_id so blinds can use it too. */
struct cover_stop_arg { char entity_id[64]; };

/* --- entity discovery --------------------------------------------------- */
int ha_discover_entities(const char * domain_prefix,
                          ha_discovered_t * out, int * count, int max) {
    *count = 0;
    if (!g_token[0]) load_token();   /* may run before the HA thread has started */
    if (!domain_prefix || !domain_prefix[0]) return -1;
    if (!g_token[0]) {
        fprintf(stderr, "[ha] discover: no token in %s\n", HA_TOKEN_PATH);
        return -1;
    }
    if (!HA_HOST[0]) {
        fprintf(stderr, "[ha] discover: ha_host is empty\n");
        return -1;
    }

    char cmd[512], hp[192];
    snprintf(cmd, sizeof(cmd),
        "/usr/bin/curl -s %s--max-time 25 --connect-timeout 4 "
        "-H 'Authorization: Bearer %s' "
        "'%s://%s/api/states' 2>/dev/null",
        ha_tls_opt(), g_token, ha_scheme(), ha_hostport(hp, sizeof hp));
    FILE * p = popen(cmd, "r");
    if (!p) return -1;

    /* Read the full JSON array into a growing heap buffer. /api/states of a
     * big install (many entities, long attribute lists) runs to megabytes;
     * the old fixed 128 KB buffer silently cut it off, so entities after the
     * cut (e.g. all scripts) never showed in the picker. Capped at 8 MB. */
    #define HA_DISCOVER_MAX_BYTES (8u * 1024u * 1024u)
    size_t cap = 256 * 1024, n = 0;
    char * body = malloc(cap);
    if (!body) { pclose(p); return -1; }
    for (;;) {
        if (n + 1 >= cap) {
            if (cap >= HA_DISCOVER_MAX_BYTES) {
                fprintf(stderr, "[ha] discover: /api/states larger than %u bytes, "
                                "list truncated\n", HA_DISCOVER_MAX_BYTES);
                break;
            }
            char * nb = realloc(body, cap * 2);
            if (!nb) break;              /* keep what we have */
            body = nb; cap *= 2;
        }
        size_t r = fread(body + n, 1, cap - 1 - n, p);
        if (r == 0) break;
        n += r;
    }
    int prc = pclose(p);
    if (n == 0) {
        /* Zero bytes = no HTTP reply at all (a bad token still gets a 401
         * body). curl's exit code says why; spell out the common ones. */
        int cc = (prc != -1 && WIFEXITED(prc)) ? WEXITSTATUS(prc) : -1;
        const char * why =
            cc == 6  ? "host not found" :
            cc == 7  ? "connection refused - wrong IP or port?" :
            cc == 28 ? "timed out - HA unreachable or too slow" :
            cc == 35 || cc == 60 ? "TLS handshake failed - try http://" :
            cc == 52 ? "empty reply - HA may expect https://" :
            cc == 56 ? "connection reset - http vs https mismatch?" : "see curl exit code";
        fprintf(stderr, "[ha] discover: no response from %s://%s/api/states "
                        "(curl exit %d: %s)\n", ha_scheme(), hp, cc, why);
        if (!strchr(hp, ':'))
            fprintf(stderr, "[ha] discover: ha_host has no port - Home Assistant "
                            "normally listens on :8123 (e.g. 192.168.1.10:8123)\n");
        free(body);
        return -1;
    }
    body[n] = 0;
    fprintf(stderr, "[ha] discover %s: /api/states is %zu bytes\n", domain_prefix, n);
    /* HA answers 401 with a JSON body, so an empty entity list after this point
     * is indistinguishable from a bad token unless we say so here. */
    if (strstr(body, "401: Unauthorized") || strstr(body, "Invalid access token")) {
        fprintf(stderr, "[ha] discover: token rejected (401) — regenerate the "
                        "Long-Lived Access Token\n");
        free(body);
        return -1;
    }

    /* domain_prefix may list several domains, comma-separated (the tracker
     * pickers ask for "device_tracker,person"). Per domain, the match needle
     * is "entity_id":"<domain>." — the dot guarantees we match e.g.
     * "cover.living" but NOT "cover_long_entity". */
    int found = 0;
    const char * dom = domain_prefix;
    while (*dom && found < max) {
        char domain[40];
        size_t dl = strcspn(dom, ",");
        snprintf(domain, sizeof domain, "%.*s", (int)(dl < sizeof domain - 1 ? dl : sizeof domain - 1), dom);
        dom += dl;
        if (*dom == ',') dom++;
        if (!domain[0]) continue;

        char needle[80];
        snprintf(needle, sizeof(needle), "\"entity_id\":\"%s.", domain);
        size_t ndlen = strlen(needle);

        const char * pos = body;
        while (found < max) {
            const char * hit = strstr(pos, needle);
            if (!hit) break;
            hit += ndlen;   /* skip to start of entity_id value (after the dot) */
            pos = hit;

            /* Extract entity_id — it's the full "domain.entity_name" */
            char ent[64];
            snprintf(ent, sizeof(ent), "%s.", domain);
            size_t elen = strlen(ent);
            const char * ep = hit;
            while (*ep && *ep != '"' && elen < sizeof(ent) - 1)
                ent[elen++] = *ep++;
            ent[elen] = 0;

            /* Walk forward to find "friendly_name":" */
            char fn[64] = "";
            const char * fnp = strstr(pos, "\"friendly_name\":\"");
            if (fnp) {
                fnp += 17;   /* skip "friendly_name":" */
                size_t fni = 0;
                while (*fnp && *fnp != '"' && fni < sizeof(fn) - 1)
                    fn[fni++] = *fnp++;
                fn[fni] = 0;
            }

            if (ent[0] && ha_id_safe(ent)) {
                snprintf(out[found].entity_id, sizeof(out[found].entity_id), "%s", ent);
                if (fn[0])
                    snprintf(out[found].friendly_name, sizeof(out[found].friendly_name),
                             "%s", fn);
                else
                    snprintf(out[found].friendly_name, sizeof(out[found].friendly_name),
                             "%s", ent);
                found++;
            }
        }
    }
    free(body);
    *count = found;
    /* 0 = HA answered (count may be 0: no such entities there); -1 = no
     * answer / bad token. The picker words its message on the difference. */
    return 0;
}

/* The doorbell frame worker (doorbell_thread): with Home Assistant, or with
 * only a camera URL (no HA: the overlay is opened through /api/doorbell).
 * Started once. */
void doorbell_worker_start(void) {
    if (g_bell_started) return;
    if (!settings.doorbell_entity[0] && !settings.doorbell_camera[0] && !settings.doorbell_stream_url[0]) return;
    pthread_t d;
    if (pthread_create(&d, NULL, doorbell_thread, NULL) == 0) { pthread_detach(d); g_bell_started = 1; }
}

int ha_start(void) {
    doorbell_worker_start();               /* also when HA itself stays off */
    if (!settings.enable_ha) {
        fprintf(stderr, "[ha] integration disabled — not starting poller\n");
        return 0;
    }
    if (!settings.ha_host[0]) {
        fprintf(stderr, "[ha] no host configured — not starting poller\n");
        return 0;
    }
    load_token();
    ha_lights_load();
    ha_devices_load();
    ha_trackers_load();   /* seed last-known fixes before the first poll/WS update */
    if (!g_token[0]) {
        fprintf(stderr, "[ha] no token at " HA_TOKEN_PATH " — HA tile will stay disconnected\n");
    }
    /* Called at start-up and again on every Settings save: start each worker
     * once; a running client is told to reconnect (it re-reads host + token). */
    static int ws_started = 0;
    if (!ws_started) {
        pthread_t t;
        if (pthread_create(&t, NULL, ha_thread, NULL) == 0) { pthread_detach(t); ws_started = 1; }
        fprintf(stderr, "[ha] WebSocket client started (host=%s)\n", HA_HOST);
    } else {
        g_ha_reconnect = 1;
        fprintf(stderr, "[ha] settings changed — reconnecting (host=%s)\n", HA_HOST);
    }
    /* Doorbell live-footage runs separately so it never blocks the WS stream. */
    doorbell_worker_start();
    return 0;
}
