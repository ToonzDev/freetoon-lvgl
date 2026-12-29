/*
 * otgw_api.c - OTGW-firmware REST client for FreeToon: v2 first, v1 and v0 as fallback (see otgw_api.h).
 */
#include "otgw_api.h"
#include "http.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

/* ---------------------------------------------------------------- a small JSON reader */
/* Only what otmonitor needs: objects, arrays, strings, numbers, true/false/null. No allocation. */

static const char * ws(const char * p) { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++; return p; }

static size_t utf8(unsigned cp, char * o) {
    if (cp < 0x80)  { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F)); return 3;
}

/* p at the opening quote. Copies the string (escapes resolved, \u00b0 -> UTF-8) into out (cut at n-1).
 * Returns the position after the closing quote, NULL when the string does not end. */
static const char * rd_str(const char * p, char * out, size_t n) {
    size_t o = 0;
    if (*p != '"') return NULL;
    p++;
    while (*p && *p != '"') {
        char tmp[4]; size_t k = 1; tmp[0] = *p;
        if (*p == '\\') {
            p++;
            switch (*p) {
            case 'n': tmp[0] = '\n'; break;
            case 't': tmp[0] = '\t'; break;
            case 'r': tmp[0] = '\r'; break;
            case 'u': {
                unsigned cp = 0; int i;
                for (i = 1; i <= 4; i++) {
                    char c = p[i]; unsigned d;
                    if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
                    else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
                    else return NULL;
                    cp = cp * 16 + d;
                }
                p += 4;
                k = utf8(cp, tmp);
                break;
            }
            case 0: return NULL;
            default: tmp[0] = *p; break;     /* \" \\ \/ */
            }
        }
        if (o + k < n) { memcpy(out + o, tmp, k); o += k; }
        p++;
    }
    if (*p != '"') return NULL;
    if (n) out[o < n ? o : n - 1] = 0;
    return p + 1;
}

/* A value of any kind, skipped. Returns the position after it, NULL on a broken value. */
static const char * skip_val(const char * p) {
    p = ws(p);
    if (*p == '"') { char t[4]; return rd_str(p, t, sizeof t); }                        /* the content is dropped */
    if (*p == '{' || *p == '[') {
        char open = *p, close = open == '{' ? '}' : ']';
        int depth = 0;
        for (; *p; p++) {
            if (*p == '"') { char t[2]; p = rd_str(p, t, sizeof t); if (!p) return NULL; p--; continue; }
            if (*p == open) depth++;
            else if (*p == close && --depth == 0) return p + 1;
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

/* A value as text: a string without its quotes, a number / true / false / null as written. */
static const char * rd_scalar(const char * p, char * out, size_t n) {
    p = ws(p);
    if (*p == '"') return rd_str(p, out, n);
    if (*p == '{' || *p == '[') { if (n) out[0] = 0; return skip_val(p); }
    size_t o = 0;
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') {
        if (o + 1 < n) out[o++] = *p;
        p++;
    }
    if (n) out[o] = 0;
    return p;
}

static void add_field(otgw_snap_t * s, const char * name, const char * value, const char * unit) {
    if (!name[0] || s->n >= OTGW_MAX_FIELDS) return;
    otgw_field_t * f = &s->f[s->n++];
    snprintf(f->name, sizeof f->name, "%s", name);
    snprintf(f->value, sizeof f->value, "%s", value);
    snprintf(f->unit, sizeof f->unit, "%s", unit);
}

/* The members of one object {"name":..,"value":..,"unit":..,"epoch"/"lastupdated":..}: returns the position after '}'.
 * name is only read when the member is there (v0 / v1). */
static const char * rd_entry(const char * p, char * name, size_t nn, char * value, size_t vn, char * unit, size_t un) {
    p = ws(p);
    if (*p != '{') return NULL;
    p = ws(p + 1);
    while (*p && *p != '}') {
        char key[24];
        p = rd_str(p, key, sizeof key);
        if (!p) return NULL;
        p = ws(p);
        if (*p != ':') return NULL;
        p++;
        if      (!strcmp(key, "name"))  p = rd_scalar(p, name, nn);
        else if (!strcmp(key, "value")) p = rd_scalar(p, value, vn);
        else if (!strcmp(key, "unit"))  p = rd_scalar(p, unit, un);
        else                            p = skip_val(p);
        if (!p) return NULL;
        p = ws(p);
        if (*p == ',') p = ws(p + 1);
    }
    return *p == '}' ? p + 1 : NULL;
}

int otgw_parse(const char * body, otgw_snap_t * out) {
    memset(out, 0, sizeof *out);
    if (!body) return 0;
    const char * p = strstr(body, "\"otmonitor\"");
    if (!p) return 0;
    p = ws(p + 11);
    if (*p != ':') return 0;
    p = ws(p + 1);
    char name[40], value[48], unit[12];
    if (*p == '[') {                                  /* v0, v1: a list of {"name":..} */
        p = ws(p + 1);
        while (*p == '{') {
            name[0] = value[0] = unit[0] = 0;
            p = rd_entry(p, name, sizeof name, value, sizeof value, unit, sizeof unit);
            if (!p) break;
            add_field(out, name, value, unit);
            p = ws(p);
            if (*p == ',') p = ws(p + 1);
        }
        return out->n;
    }
    if (*p == '{') {                                  /* v2: {"flamestatus": {"value":..}} */
        p = ws(p + 1);
        while (*p == '"') {
            p = rd_str(p, name, sizeof name);
            if (!p) break;
            p = ws(p);
            if (*p != ':') break;
            p = ws(p + 1);
            value[0] = unit[0] = 0;
            if (*p == '{') {
                char dummy[2] = "";
                p = rd_entry(p, dummy, sizeof dummy, value, sizeof value, unit, sizeof unit);
            } else {
                p = rd_scalar(p, value, sizeof value);
            }
            if (!p) break;
            add_field(out, name, value, unit);
            p = ws(p);
            if (*p == ',') p = ws(p + 1);
        }
        return out->n;
    }
    return 0;
}

/* ---------------------------------------------------------------- reading a snapshot */

static const char * k_alias[][2] = {
    { "relmodlvl", "relmodlevel" },       /* the modulation level: spelled both ways over the firmware generations */
    { "relmodlevel", "relmodlvl" },
};

const otgw_field_t * otgw_find(const otgw_snap_t * s, const char * name) {
    if (!s || !name) return NULL;
    for (int i = 0; i < s->n; i++) if (!strcasecmp(s->f[i].name, name)) return &s->f[i];
    for (size_t a = 0; a < sizeof k_alias / sizeof k_alias[0]; a++)
        if (!strcasecmp(name, k_alias[a][0]))
            for (int i = 0; i < s->n; i++) if (!strcasecmp(s->f[i].name, k_alias[a][1])) return &s->f[i];
    return NULL;
}

int otgw_num(const otgw_snap_t * s, const char * name, float * out) {
    const otgw_field_t * f = otgw_find(s, name);
    if (!f || !f->value[0]) return 0;
    char * end;
    float v = strtof(f->value, &end);
    if (end == f->value) return 0;
    *out = v;
    return 1;
}

int otgw_on(const otgw_snap_t * s, const char * name) {
    const otgw_field_t * f = otgw_find(s, name);
    if (!f) return -1;
    return (!strcasecmp(f->value, "on") || !strcasecmp(f->value, "true") || !strcmp(f->value, "1")) ? 1 : 0;
}

/* ---------------------------------------------------------------- fetching */

static unsigned long default_clock(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long)ts.tv_sec * 1000UL + (unsigned long)ts.tv_nsec / 1000000UL;
}
static unsigned long (*g_clock)(void) = default_clock;
void otgw_api_set_clock(unsigned long (*now_ms)(void)) { g_clock = now_ms ? now_ms : default_clock; }

#define MIN_GAP_MS   1500UL        /* the gateway's budget for otmonitor */
#define LIMITED_MS   3000UL        /* after a 429: wait this long */
#define STALE_MS    30000UL        /* a cached snapshot older than this is no answer */

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static char          g_host[80];
static int           g_ver = 2;
static otgw_snap_t   g_last;
static int           g_have;
static unsigned long g_next_ms;    /* no new request before this */
static int           g_last_rc = OTGW_OFFLINE;
static char          g_buf[16384];

void otgw_api_reset(void) {
    pthread_mutex_lock(&g_mtx);
    g_host[0] = 0; g_ver = 2; g_have = 0; g_next_ms = 0; g_last_rc = OTGW_OFFLINE;
    pthread_mutex_unlock(&g_mtx);
}
int otgw_api_version(void) { return g_ver; }

static int host_ok(const char * h) {
    if (!h || !h[0] || strlen(h) >= sizeof g_host) return 0;
    for (; *h; h++) {
        char c = *h;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ':' || c == '_')) return 0;
    }
    return 1;
}

static int give(otgw_snap_t * out, int rc) {
    if (out && g_have) *out = g_last;
    return rc;
}


/* ---------------------------------------------------------------- simulator values */
#ifdef SIM
/* In the simulator there is no OTGW. SIM_OTGW_DATA=<scenario> (or the first line of the file SIM_OTGW_FILE, default
 * /tmp/sim_otgw_data, which is read at every fetch: `echo meldingen > /tmp/sim_otgw_data` changes the screen of a
 * running VNC simulator) makes otgw_fetch() answer with made-up values, in the shape the scenario says:
 *   normaal        firmware 1.2 (API v2), a boiler that heats, with counters, three unknown fields
 *   meldingen      the same with a fault and a low water pressure, flame off
 *   zonder_tellers the boiler gives no counters
 *   veel           thirty unknown fields (the Overig popup scrolls)
 *   geen_overig    no unknown fields (no Overig button)
 *   oud            older firmware: API v1 ("On", relmodlevel)
 *   offline        two good answers, then no answer (the screen greys out)
 *   geen_otmonitor the host answers, but it is no OTGW
 *   wachten        every other answer is a 429
 * SIM_OTGW_DATA=scenario,... is not needed: one scenario at a time. */
static void sim_add(otgw_snap_t * s, const char * name, const char * value, const char * unit) { add_field(s, name, value, unit); }

static int sim_build(const char * sc, otgw_snap_t * s) {
    unsigned long t = g_clock() / 1000;
    int v1 = !strcmp(sc, "oud");
    const char * on = v1 ? "On" : "ON", * off = v1 ? "Off" : "OFF";
    int fault = !strcmp(sc, "meldingen");
    char b[32];
    memset(s, 0, sizeof *s);
    s->api = v1 ? 1 : 2; s->fetched_ms = g_clock();
    sim_add(s, "flamestatus", fault ? off : on, "");
    sim_add(s, "chmodus", fault ? off : on, "");
    sim_add(s, "chenable", on, "");
    sim_add(s, "ch2modus", off, ""); sim_add(s, "ch2enable", off, "");
    sim_add(s, "dhwmode", off, ""); sim_add(s, "dhwenable", on, "");
    sim_add(s, "diagnosticindicator", off, "");
    sim_add(s, "faultindicator", fault ? on : off, "");
    sim_add(s, "coolingmodus", off, ""); sim_add(s, "coolingactive", off, ""); sim_add(s, "otcactive", off, "");
    sim_add(s, "servicerequest", off, ""); sim_add(s, "lockoutreset", off, "");
    sim_add(s, "lowwaterpressure", fault ? on : off, "");
    sim_add(s, "gasflamefault", off, ""); sim_add(s, "airtemp", off, ""); sim_add(s, "waterovertemperature", off, "");
    sim_add(s, "outsidetemperature", "6.5", "\xC2\xB0""C");
    sim_add(s, "roomtemperature", "20.1", "\xC2\xB0""C");
    sim_add(s, "roomsetpoint", "21.0", "\xC2\xB0""C");
    sim_add(s, "controlsetpoint", fault ? "0.0" : "55.0", "\xC2\xB0""C");
    sim_add(s, v1 ? "relmodlevel" : "relmodlvl", fault ? "0.0" : "38.0", "%");
    sim_add(s, "maxrelmodlvl", "100.0", "%");
    snprintf(b, sizeof b, "%.1f", fault ? 31.0 : 48.5 + (double)(t % 10) * 0.1); sim_add(s, "boilertemperature", b, "\xC2\xB0""C");
    sim_add(s, "returnwatertemperature", fault ? "30.5" : "39.0", "\xC2\xB0""C");
    sim_add(s, "dhwtemperature", "52.0", "\xC2\xB0""C");
    sim_add(s, "dhwsetpoint", "60.0", "\xC2\xB0""C");
    sim_add(s, "maxchwatersetpoint", "80.0", "\xC2\xB0""C");
    sim_add(s, "chwaterpressure", fault ? "0.4" : "1.6", "bar");
    if (strcmp(sc, "zonder_tellers")) {
        sim_add(s, "burnerstarts", "18432", ""); sim_add(s, "chpumpstarts", "17980", ""); sim_add(s, "dhwpumpvalvestarts", "5320", ""); sim_add(s, "dhwburnerstarts", "4980", "");
        sim_add(s, "burneroperationhours", "6120", "hrs"); sim_add(s, "chpumpoperationhours", "8841", "hrs");
        sim_add(s, "dhwpumpvalveoperationhours", "1420", "hrs"); sim_add(s, "dhwburneroperationhours", "1205", "hrs");
    }
    sim_add(s, "oemdiagnosticcode", "0", ""); sim_add(s, "oemfaultcode", fault ? "6" : "0", "");
    if (strcmp(sc, "geen_overig")) {
        sim_add(s, "numberofsensors", "0", "");
        int extra = !strcmp(sc, "veel") ? 30 : 2;
        for (int i = 0; i < extra; i++) { char n[24], v[16]; snprintf(n, sizeof n, "unknown%02d", i); snprintf(v, sizeof v, "%d", i * 3); sim_add(s, n, v, ""); }
    }
    return s->n;
}

/* 1 = handled (rc in *rc), 0 = not in the simulator scenario */
static int sim_fetch(otgw_snap_t * out, int * rc) {
    char sc[32] = "";
    const char * file = getenv("SIM_OTGW_FILE"); if (!file) file = "/tmp/sim_otgw_data";
    FILE * f = fopen(file, "r");
    if (f) { if (fgets(sc, sizeof sc, f)) sc[strcspn(sc, "\r\n ")] = 0; fclose(f); }
    if (!sc[0] && getenv("SIM_OTGW_DATA")) snprintf(sc, sizeof sc, "%s", getenv("SIM_OTGW_DATA"));
    if (!sc[0]) return 0;
    static int n_calls; n_calls++;
    if (!strcmp(sc, "geen_otmonitor")) { *rc = OTGW_NO_API; return 1; }
    if (!strcmp(sc, "offline") && n_calls > 2) { *rc = OTGW_OFFLINE; return 1; }
    if (!strcmp(sc, "wachten") && n_calls % 2 == 0) { *rc = OTGW_LIMITED; if (out && g_have) *out = g_last; return 1; }
    static otgw_snap_t snap;
    sim_build(sc, &snap);
    g_last = snap; g_have = 1; g_ver = snap.api;
    if (out) *out = snap;
    *rc = OTGW_OK;
    return 1;
}
#endif

int otgw_fetch(const char * host, otgw_snap_t * out) {
    if (!host_ok(host)) return OTGW_OFFLINE;
    pthread_mutex_lock(&g_mtx);
#ifdef SIM
    { int rc; if (sim_fetch(out, &rc)) { pthread_mutex_unlock(&g_mtx); return rc; } }
#endif
    if (strcmp(host, g_host) != 0) {                   /* another gateway: start over */
        snprintf(g_host, sizeof g_host, "%s", host);
        g_ver = 2; g_have = 0; g_next_ms = 0; g_last_rc = OTGW_OFFLINE;
    }
    unsigned long now = g_clock();
    if (g_next_ms && (long)(now - g_next_ms) < 0) {    /* inside the gateway's budget: what we have */
        int rc = (g_have && now - g_last.fetched_ms < STALE_MS) ? (g_last_rc == OTGW_LIMITED ? OTGW_LIMITED : OTGW_OK) : g_last_rc;
        int r = give(out, rc);
        pthread_mutex_unlock(&g_mtx);
        return r;
    }
    g_next_ms = now + MIN_GAP_MS;

    int order[3] = { g_ver, -1, -1 }, n = 1;
    for (int v = 2; v >= 0; v--) if (v != g_ver) order[n++] = v;
    int result = OTGW_NO_API, answered = 0;
    for (int i = 0; i < 3; i++) {
        int v = order[i];
        char url[160];
        snprintf(url, sizeof url, "http://%s/api/v%d/otgw/otmonitor", host, v);
        g_buf[0] = 0;
        int rc = http_fetch(url, g_buf, sizeof g_buf);
        int st = http_last_status();
        if (rc == 0) {
            answered = 1;
            otgw_snap_t * s = &g_last;
            otgw_snap_t tmp;
            if (otgw_parse(g_buf, &tmp) > 0) {
                *s = tmp; s->api = v; s->fetched_ms = now;
                g_have = 1; g_ver = v; g_last_rc = OTGW_OK;
                int r = give(out, OTGW_OK);
                pthread_mutex_unlock(&g_mtx);
                return r;
            }
            continue;                                  /* 200 but no otmonitor in it: try the next generation */
        }
        if (st == 429) { g_next_ms = now + LIMITED_MS; g_last_rc = OTGW_LIMITED; result = OTGW_LIMITED; answered = 1; break; }
        if (st == 404 || st == 410) { answered = 1; continue; }   /* this generation is not there (any more): the next one */
        result = OTGW_OFFLINE;                         /* no answer, or the gateway is short of memory (500, 503): not a version problem */
        g_last_rc = OTGW_OFFLINE;
        break;
    }
    if (result == OTGW_NO_API && !answered) result = OTGW_OFFLINE;
    if (result == OTGW_NO_API) g_last_rc = OTGW_NO_API;
    int r = give(out, result);
    pthread_mutex_unlock(&g_mtx);
    return r;
}

/* ---------------------------------------------------------------- the connection test */

int otgw_probe_request(int i, const char ** method, const char ** path, const char ** body) {
    static const char * const req[3][3] = {
        { "POST", "/api/v2/otgw/commands", "{\"command\":\"PR=A\"}" },
        { "POST", "/api/v1/otgw/command/PR=A", "" },
        { "GET",  "/api/v0/otgw/0", "" },
    };
    if (i < 0 || i > 2) return 0;
    *method = req[i][0]; *path = req[i][1]; *body = req[i][2];
    return 1;
}

int otgw_probe_result(int status) {
    if (status >= 200 && status < 300) return OTGW_PROBE_OK;                        /* 202 in v2, 200 before */
    if (status == 404 || status == 405 || status == 410) return OTGW_PROBE_NEXT;    /* not in this firmware (any more) */
    if (status == 401 || status == 403) return OTGW_PROBE_LOGIN;
    return OTGW_PROBE_FAIL;                                                          /* no answer, no PIC (503), ... */
}

int otgw_serial_open(const char * host_in) {
    if (!host_ok(host_in)) return 0;
    char host[80], port[8];
    snprintf(host, sizeof host, "%s", host_in);
    char * c = strchr(host, ':');                      /* "host:port": that port is the web server's */
    if (c) *c = 0;
    snprintf(port, sizeof port, "%d", OTGW_SERIAL_PORT);
    struct addrinfo hints, * res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) return 0;
    int ok = 0, s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s >= 0) {
        struct timeval tv = { .tv_sec = 3, .tv_usec = 0 };
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);      /* on Linux this limits connect() too */
        ok = connect(s, res->ai_addr, res->ai_addrlen) == 0;
        close(s);
    }
    freeaddrinfo(res);
    return ok;
}
