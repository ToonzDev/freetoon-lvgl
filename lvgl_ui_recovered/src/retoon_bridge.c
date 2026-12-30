/* The thermostat on ReToon OS over MQTT - see retoon_bridge.h. */
#include "retoon_bridge.h"
#include "strutil.h"
#include "sensors.h"
#include "boxtalk.h"
#include "setpoint_hold.h"
#include "canonical_state.h"
#include "minijson.h"
#include "platform.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define RT_TOPIC_BOILER  "retoon/boiler"
#define RT_TOPIC_CLIMATE "retoon/climate"
#define RT_TOPIC_VOC     "retoon/voc"
#define RT_TOPIC_SET     "retoon/boiler/set"
#define RT_THERMO_JSON   "/mnt/data/toon-os/config/thermostat.json"
#define RT_KEEPALIVE     60
#define RT_TMIN          6.0f      /* ReToon's TH_MIN / TH_MAX (docs/thermostat.md) */
#define RT_TMAX          30.0f
/* The thermostat on / off (ReToon-images docs/mqtt.md, retoon/boiler/set;
 * toon-boilerd thermostat.c command() accepts exactly these two lines) */
#define RT_CMD_HVAC_ON   "hvac heat"
#define RT_CMD_HVAC_OFF  "hvac off"

static const char * const PRESETS[4] = { "comfort", "home", "sleep", "away" };

static volatile int g_conn;       /* broker connected and a boiler state seen */
static volatile int g_hvac = -1;  /* retoon_hvac(): 1 heat, 0 off, -1 not known */
static char g_hvac_raw[16];       /* as received; under boxtalk_lock */
static char g_season_raw[16];

/* ---------------------------------------------------------- MQTT 3.1.1 */
static int send_all(int fd, const unsigned char * b, size_t n) {
    while (n) {
        ssize_t k = send(fd, b, n, MSG_NOSIGNAL);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; return -1; }
        b += k; n -= (size_t)k;
    }
    return 0;
}
static int recv_all(int fd, unsigned char * b, size_t n) {
    while (n) {
        ssize_t k = recv(fd, b, n, 0);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; return -1; }
        b += k; n -= (size_t)k;
    }
    return 0;
}
static size_t enc_len(size_t v, unsigned char * out) {
    size_t i = 0;
    do { unsigned char d = v % 128; v /= 128; if (v) d |= 0x80; out[i++] = d; } while (v && i < 4);
    return i;
}
static size_t put_str(unsigned char * b, const char * s) {
    size_t l = strlen(s);
    b[0] = (unsigned char)(l >> 8); b[1] = (unsigned char)l;
    memcpy(b + 2, s, l);
    return l + 2;
}
static int send_packet(int fd, unsigned char type, const unsigned char * body, size_t n) {
    unsigned char hdr[5];
    hdr[0] = type;
    size_t h = 1 + enc_len(n, hdr + 1);
    return (send_all(fd, hdr, h) || (n && send_all(fd, body, n))) ? -1 : 0;
}

static int mq_open(const char * host, int port) {
    struct addrinfo hints, * res = NULL;
    char ps[8];
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0 || !res) return -1;
    int fd = socket(res->ai_family, res->ai_socktype, 0);
    if (fd < 0) { freeaddrinfo(res); return -1; }
    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) { close(fd); freeaddrinfo(res); return -1; }
    freeaddrinfo(res);

    unsigned char b[128];
    size_t o = put_str(b, "MQTT");
    b[o++] = 4;                       /* 3.1.1 */
    b[o++] = 0x02;                    /* clean session, no login (ReToon: local broker) */
    b[o++] = 0; b[o++] = RT_KEEPALIVE;
    char cid[40];
    snprintf(cid, sizeof cid, "freetoon-%d", (int)getpid());
    o += put_str(b + o, cid);
    unsigned char ack[4];
    if (send_packet(fd, 0x10, b, o) || recv_all(fd, ack, 4) || ack[0] != 0x20 || ack[3] != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int mq_subscribe(int fd, unsigned short pid, const char * topic) {
    unsigned char b[128];
    size_t o = 0;
    b[o++] = (unsigned char)(pid >> 8); b[o++] = (unsigned char)pid;
    o += put_str(b + o, topic);
    b[o++] = 0;                       /* QoS 0 */
    return send_packet(fd, 0x82, b, o);
}

static int mq_publish(int fd, const char * topic, const char * payload) {
    size_t tl = strlen(topic), pl = strlen(payload);
    unsigned char * b = malloc(tl + pl + 2);
    if (!b) return -1;
    size_t o = put_str(b, topic);
    memcpy(b + o, payload, pl);
    int rc = send_packet(fd, 0x30, b, o + pl);      /* QoS 0, not retained */
    free(b);
    return rc;
}

/* ---------------------------------------------------- outgoing commands */
#define RT_QLEN 8
static char g_q[RT_QLEN][200];
static int  g_qn;
static pthread_mutex_t g_qmu = PTHREAD_MUTEX_INITIALIZER;

/* Queue one payload: lines separated by '\n', each gets "@freetoon " in front
 * (the source label in ReToon's thermostat change log). */
static int rt_cmd(const char * fmt, ...) {
    char raw[160], out[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(raw, sizeof raw, fmt, ap);
    va_end(ap);
    size_t o = 0;
    out[0] = 0;
    /* strtok_r: commands come from the UI, the web server and boiler_remote
     * threads, and plain strtok's hidden state is shared by all threads. */
    char * save = NULL;
    for (char * line = strtok_r(raw, "\n", &save); line && o < sizeof out; line = strtok_r(NULL, "\n", &save))
        o += (size_t)snprintf(out + o, sizeof out - o, "%s@freetoon %s", o ? "\n" : "", line);
    pthread_mutex_lock(&g_qmu);
    int ok = g_qn < RT_QLEN;
    if (ok) snprintf(g_q[g_qn++], sizeof g_q[0], "%s", out);
    pthread_mutex_unlock(&g_qmu);
    fprintf(stderr, "[retoon] command %s%s\n", out, ok ? "" : " - queue full, dropped");
    return ok ? 0 : -1;
}

/* -------------------------------------------------- preset temperatures */
static int    g_pc[4] = { -1, -1, -1, -1 };
static int    g_preheat_on = 1;     /* "preheat" in thermostat.json; missing = on (ReToon's default) */
static int    g_heat_demand = 0;    /* toon-boilerd's "heat": its heat request, also during hot water */
static time_t g_pc_mtime;
static int    g_curve[4] = { -10, 45, 15, 30 };   /* max_flow_curve: cold, cold_flow, warm, warm_flow */

static void presets_load(void) {
    const char * path = getenv("RETOON_THERMOSTAT_JSON");     /* tests */
    if (!path || !*path) path = RT_THERMO_JSON;
    struct stat st;
    if (stat(path, &st) != 0 || st.st_mtime == g_pc_mtime) return;
    FILE * f = fopen(path, "r");
    if (!f) return;
    static char buf[16384];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    g_pc_mtime = st.st_mtime;
    for (int i = 0; i < 4; i++) {
        char path[32];
        double v;
        snprintf(path, sizeof path, "presets.%s", PRESETS[i]);
        g_pc[i] = mj_num(buf, path, &v) ? (int)(v * 100.0 + 0.5) : -1;
    }
    g_preheat_on = mj_find(buf, "preheat", NULL) ? mj_bool(buf, "preheat") : 1;

    /* Verwarmingsinstallatie: toon-boilerd's maximum flow temperature,
     * "max_flow_mode" boiler (the boiler's own limit) / fixed ("max_flow",
     * 20..80) / curve ("max_flow_curve" by outside temperature), and
     * "max_rate" (°C per hour, 0.5..10). Missing = ReToon's defaults, as its
     * web page fills them in: boiler, 45, 3. */
    char mode[16] = "boiler";
    mj_str(buf, "max_flow_mode", mode, sizeof mode);
    double mf = 45, mr = 3;
    mj_num(buf, "max_flow", &mf);
    mj_num(buf, "max_rate", &mr);
    toon_state.ch_heating_type = !strcmp(mode, "fixed") ? CH_INST_MANUAL
                               : !strcmp(mode, "curve") ? CH_INST_CURVE : CH_INST_STANDARD;
    toon_state.ch_max_temp = (float)mf;
    toon_state.ch_max_rate = (float)mr;
    toon_state.ch_inst_valid = 1;
    double c;
    g_curve[0] = mj_num(buf, "max_flow_curve.cold", &c) ? (int)c : -10;
    g_curve[1] = mj_num(buf, "max_flow_curve.cold_flow", &c) ? (int)c : 45;
    g_curve[2] = mj_num(buf, "max_flow_curve.warm", &c) ? (int)c : 15;
    g_curve[3] = mj_num(buf, "max_flow_curve.warm_flow", &c) ? (int)c : 30;
}

void retoon_ch_curve_text(char * out, size_t sz) {
    presets_load();
    snprintf(out, sz, "%d\xC2\xB0 > %d\xC2\xB0, %d\xC2\xB0 > %d\xC2\xB0", g_curve[0], g_curve[1], g_curve[2], g_curve[3]);
}

/* thermostat.json was written by FreeToon: read it again on the next call
 * (its mtime may not have changed within the same second) */
void retoon_presets_reload(void) { g_pc_mtime = 0; }

int retoon_heat_demand(void) { return g_heat_demand; }

int retoon_preset_centi(int preset) {
    if (preset < 0 || preset > 3) return -1;
    presets_load();
    return g_pc[preset];
}

static int preset_index(const char * s) {
    for (int i = 0; i < 4; i++) if (!strcmp(s, PRESETS[i])) return i;
    return -1;
}

/* -------------------------------------------------------- incoming state */
/* A raw OpenTherm value "id<N>": "<message type> <hex>" as f8.8; 1 = ok
 * (a READ-ACK, type 4). */
static int ot_f88(const char * json, const char * key, float * out) {
    char s[24];
    int type;
    unsigned int v;
    if (!mj_str(json, key, s, sizeof s) || sscanf(s, "%d %x", &type, &v) != 2 || type != 4) return 0;
    *out = (float)(int16_t)(uint16_t)v / 256.0f;
    return 1;
}

/* "HH:MM" today, or tomorrow when that has passed. */
static int next_epoch(int hh, int mm) {
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    t.tm_hour = hh; t.tm_min = mm; t.tm_sec = 0;
    time_t e = mktime(&t);
    if (e <= now) e += 24 * 3600;
    return (int)e;
}

static void on_boiler(const char * js) {
    double v;
    char s[32];
    float f, pressure = -1;
    presets_load();
    boxtalk_lock();
    if (mj_num(js, "target", &v)) setpoint_report((float)v);
    if (mj_num(js, "heat", &v))   g_heat_demand = v != 0;
    toon_state.dhw_on = mj_num(js, "hw_active", &v) && v != 0;
    /* One flame at a time, as happ_thermstat's burnerInfo (1 heating, 2 hot
     * water): the boiler serves hot water first, the heating waits. ReToon
     * reports its heat request on through a tap ("heat":1 and "hw_active":1),
     * which showed both icons (user, 2026-12-18). */
    toon_state.burner_on = g_heat_demand && !toon_state.dhw_on;
    if (mj_num(js, "flow", &v))   toon_state.ch_setpoint = (float)v;
    if (mj_str(js, "mode", s, sizeof s))
        toon_state.boiler_type = !strcmp(s, "opentherm") ? 0 : !strcmp(s, "onoff") ? 1 : -1;
    if (mj_str(js, "link", s, sizeof s)) toon_state.ot_comm_error = strcmp(s, "ok") != 0;

    /* the thermostat switch: off after a fresh ReToon install (ReToon
     * README), and then the boiler never gets a heat request. toon-boilerd
     * writes only "heat" or "off"; anything else is kept as text and not
     * warned about. */
    if (!mj_str(js, "hvac", g_hvac_raw, sizeof g_hvac_raw)) g_hvac_raw[0] = 0;
    if (!mj_str(js, "season", g_season_raw, sizeof g_season_raw)) g_season_raw[0] = 0;
    int hv = !strcmp(g_hvac_raw, "heat") ? 1 : !strcmp(g_hvac_raw, "off") ? 0 : -1;
    if (hv != g_hvac)
        fprintf(stderr, "[retoon] thermostat switch: hvac \"%s\"%s\n", g_hvac_raw,
                hv == 0 ? " - the heating is OFF in ReToon" : "");
    g_hvac = hv;

    /* preset and program: FreeToon's happ_thermstat model */
    if (mj_str(js, "preset", s, sizeof s)) toon_state.active_state = preset_index(s);
    double hold = 0, prog = 0, en = 0;
    mj_num(js, "hold", &hold);
    mj_num(js, "program", &prog);
    mj_num(js, "program_enabled", &en);
    if (!en || !prog)   toon_state.program_state = PROG_MANUAL;
    else if (hold >= 2) toon_state.program_state = PROG_LOCKEDBASE;
    else if (hold >= 1) toon_state.program_state = PROG_TEMPOVERRIDE;
    else                toon_state.program_state = PROG_BASE;

    /* "preheat" here is pre-heating now (ReToon learns when to start); the
     * switch itself is "preheat" in thermostat.json (presets_load) */
    toon_state.preheating_active  = mj_num(js, "preheat", &v) && v != 0;
    toon_state.preheating_enabled = g_preheat_on;

    /* next program step "HH:MM preset" */
    int hh, mm;
    char np[16];
    if (mj_str(js, "next", s, sizeof s) && sscanf(s, "%d:%d %15s", &hh, &mm, np) == 3) {
        toon_state.next_time = next_epoch(hh, mm);
        int pi = preset_index(np);
        toon_state.next_setpoint = (pi >= 0 && g_pc[pi] > 0) ? g_pc[pi] / 100.0f : 0;
    } else {
        toon_state.next_time = 0;
        toon_state.next_setpoint = 0;
    }

    /* OpenTherm values (only an OpenTherm boiler answers them) */
    if (ot_f88(js, "id17", &f)) toon_state.modulation_level = f;
    if (ot_f88(js, "id25", &f)) toon_state.boiler_out_temp = f;
    if (ot_f88(js, "id28", &f)) { toon_state.boiler_in_temp = f; toon_state.boiler_temp = f; }
    if (ot_f88(js, "id18", &f) && f > 0 && f < 5) pressure = f;

    toon_state.connected = 1;
    toon_state.msg_count++;
    boxtalk_unlock();
    if (pressure > 0) boxtalk_set_water_pressure_live(pressure);
    if (!g_conn) fprintf(stderr, "[retoon] thermostat state received\n");
    g_conn = 1;
    canonical_state_notify(CSTATE_EVT_THERMOSTAT | CSTATE_EVT_BOILER);
}

static void on_climate(const char * js) {
    double v;
    boxtalk_lock();
    if (mj_num(js, "temperature", &v)) toon_state.indoor_temp = (float)v;
    if (mj_num(js, "humidity", &v))    sensors_humidity((float)v, HUM_ROOM, "retoon/climate");   /* sensors.h */
    if (mj_num(js, "temp_offset", &v)) { toon_state.temp_offset = (float)v; toon_state.temp_offset_valid = 1; }
    toon_state.msg_count++;
    boxtalk_unlock();
    canonical_state_notify(CSTATE_EVT_THERMOSTAT | CSTATE_EVT_SENSORS);
}

static void on_voc(const char * js) {
    char state[16] = "", qual[16] = "", qlast[16] = "";
    double idx = 0;
    int has_idx = mj_num(js, "index", &idx);
    mj_str(js, "state", state, sizeof state);
    mj_str(js, "quality", qual, sizeof qual);
    mj_str(js, "quality_last", qlast, sizeof qlast);
    boxtalk_lock();
    if (!strcmp(state, "warmup")) {
        str_copy((char *)toon_state.voc_quality, sizeof toon_state.voc_quality,
                 qlast[0] ? qlast : "warmup");
        if (has_idx) toon_state.voc_index = (int)idx;
    } else if (qual[0] || !strcmp(state, "ok")) {
        if (qual[0])
            str_copy((char *)toon_state.voc_quality, sizeof toon_state.voc_quality, qual);
        if (has_idx) toon_state.voc_index = (int)idx;
    }
    toon_state.msg_count++;
    boxtalk_unlock();
    canonical_state_notify(CSTATE_EVT_SENSORS);
}

void retoon_bridge_feed(const char * topic, const char * payload) {
    if (!topic || !payload) return;
    if (!strcmp(topic, RT_TOPIC_BOILER))       on_boiler(payload);
    else if (!strcmp(topic, RT_TOPIC_CLIMATE)) on_climate(payload);
    else if (!strcmp(topic, RT_TOPIC_VOC))     on_voc(payload);
}

/* Read one packet; 0 = ok, -1 = connection lost. Only PUBLISH is used:
 * CONNACK was read in mq_open, SUBACK and PINGRESP are read and dropped. */
static int read_packet(int fd) {
    unsigned char h;
    if (recv_all(fd, &h, 1)) return -1;
    size_t len = 0, mul = 1;
    for (int i = 0; i < 4; i++) {
        unsigned char d;
        if (recv_all(fd, &d, 1)) return -1;
        len += (d & 0x7f) * mul;
        mul *= 128;
        if (!(d & 0x80)) break;
    }
    if (len > 65536) return -1;
    unsigned char * b = malloc(len + 1);
    if (!b) return -1;
    if (len && recv_all(fd, b, len)) { free(b); return -1; }
    b[len] = 0;
    if ((h & 0xf0) == 0x30 && len >= 2) {             /* PUBLISH */
        size_t tl = ((size_t)b[0] << 8) | b[1];
        size_t off = 2 + tl + (((h >> 1) & 3) ? 2 : 0);  /* packet id with QoS > 0 */
        if (off <= len) {
            char topic[64];
            snprintf(topic, sizeof topic, "%.*s", (int)(tl < 63 ? tl : 63), (const char *)b + 2);
            if (len > off) retoon_bridge_feed(topic, (const char *)b + off);
        }
    }
    free(b);
    return 0;
}

static void * bridge_thread(void * arg) {
    (void)arg;
    char host[64] = "127.0.0.1";
    int port = 1883;
    const char * e = getenv("RETOON_MQTT");          /* tests: host:port */
    if (e && *e) {
        char h[64];
        int p;
        if (sscanf(e, "%63[^:]:%d", h, &p) == 2) { snprintf(host, sizeof host, "%s", h); port = p; }
    }
    int fails = 0;
    for (;;) {
        int fd = mq_open(host, port);
        if (fd < 0) {
            if (fails++ % 20 == 0) fprintf(stderr, "[retoon] no MQTT broker at %s:%d, retrying\n", host, port);
            sleep(fails < 30 ? 2 : 15);
            continue;
        }
        fails = 0;
        if (mq_subscribe(fd, 1, RT_TOPIC_BOILER) ||
            mq_subscribe(fd, 2, RT_TOPIC_CLIMATE) ||
            mq_subscribe(fd, 3, RT_TOPIC_VOC)) {
            close(fd);
            sleep(5);
            continue;
        }
        fprintf(stderr, "[retoon] connected to %s:%d\n", host, port);
        time_t last_tx = time(NULL);
        for (;;) {
            /* queued commands first */
            char out[RT_QLEN][200];
            int n = 0;
            pthread_mutex_lock(&g_qmu);
            for (int i = 0; i < g_qn; i++) str_copy(out[n++], sizeof out[0], g_q[i]);
            g_qn = 0;
            pthread_mutex_unlock(&g_qmu);
            int bad = 0;
            for (int i = 0; i < n && !bad; i++) bad = mq_publish(fd, RT_TOPIC_SET, out[i]);
            if (bad) break;
            if (n) last_tx = time(NULL);
            if (time(NULL) - last_tx >= RT_KEEPALIVE / 2) {
                unsigned char ping[2] = { 0xc0, 0x00 };
                if (send_all(fd, ping, 2)) break;
                last_tx = time(NULL);
            }
            fd_set rs;
            FD_ZERO(&rs);
            FD_SET(fd, &rs);
            struct timeval tv = { 0, 200 * 1000 };       /* commands go out within 0.2 s */
            int s = select(fd + 1, &rs, NULL, NULL, &tv);
            if (s < 0) { if (errno == EINTR) continue; break; }
            if (s > 0 && read_packet(fd) < 0) break;
        }
        close(fd);
        g_conn = 0;
        boxtalk_lock();
        toon_state.connected = 0;
        boxtalk_unlock();
        fprintf(stderr, "[retoon] connection lost, reconnecting\n");
        sleep(3);
    }
    return NULL;
}

int retoon_bridge_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, bridge_thread, NULL) != 0) return -1;
    pthread_detach(t);
    return 0;
}

int retoon_bridge_connected(void) { return g_conn; }

int retoon_hvac(void) { return g_hvac; }
int retoon_heating_off(void) { return g_conn && g_hvac == 0; }

static void copy_locked(char * buf, int n, const char * src) {
    if (!buf || n <= 0) return;
    boxtalk_lock();
    snprintf(buf, (size_t)n, "%s", src);
    boxtalk_unlock();
}
void retoon_hvac_raw(char * buf, int n)   { copy_locked(buf, n, g_hvac_raw); }
void retoon_season_raw(char * buf, int n) { copy_locked(buf, n, g_season_raw); }

int retoon_set_hvac(int on) {
    if (rt_cmd(on ? RT_CMD_HVAC_ON : RT_CMD_HVAC_OFF)) return -1;
    /* shown at once; toon-boilerd's next retoon/boiler confirms it */
    boxtalk_lock();
    g_hvac = on ? 1 : 0;
    snprintf(g_hvac_raw, sizeof g_hvac_raw, "%s", on ? "heat" : "off");
    boxtalk_unlock();
    canonical_state_notify(CSTATE_EVT_THERMOSTAT);
    return 0;
}

/* ------------------------------------------------------------- actions */
/* Show a command's result at once, before toon-boilerd's next retoon/boiler
 * confirms it. program_state < 0 and setpoint <= 0 keep the current value;
 * preset -2 keeps it, -1 = no preset (manual). */
static void optimistic(int program_state, int preset, float setpoint) {
    boxtalk_lock();
    if (program_state >= 0) toon_state.program_state = program_state;
    if (preset >= -1)       toon_state.active_state = preset;
    if (setpoint > 0)       setpoint_own(setpoint);
    boxtalk_unlock();
    canonical_state_notify(CSTATE_EVT_THERMOSTAT);
}

int retoon_set_setpoint(float temp) {
    if (temp < RT_TMIN) temp = RT_TMIN;
    if (temp > RT_TMAX) temp = RT_TMAX;
    temp = (float)((int)(temp * 10.0f + 0.5f)) / 10.0f;
    /* ReToon: a temporary choice until the next program step (preset manual).
     * A locked hold ignores "target" there; on stock +/- works while locked
     * and stays locked, so release, set and lock again. */
    if (toon_state.program_state == PROG_LOCKEDBASE) {
        if (rt_cmd("program resume\ntarget %.1f\nhold lock", temp)) return -1;
        optimistic(PROG_LOCKEDBASE, -2, temp);
        return 0;
    }
    if (rt_cmd("target %.1f", temp)) return -1;
    optimistic(toon_state.program_state == PROG_MANUAL ? PROG_MANUAL : PROG_TEMPOVERRIDE, -2, temp);
    return 0;
}

int retoon_set_program(int preset) {
    if (preset < 0 || preset > 3) return -1;
    int c = retoon_preset_centi(preset);
    int rc, mode;
    /* the same choice as on stock (boxtalk_set_program): a 2nd tap on the
     * preset in force locks it, any other tap is a choice until the next
     * step; from manual it switches the program on again */
    if (toon_state.program_state == PROG_MANUAL) {
        mode = PROG_TEMPOVERRIDE;
        rc = rt_cmd("program on\npreset %s", PRESETS[preset]);
    } else if (toon_state.program_state != PROG_LOCKEDBASE && toon_state.active_state == preset) {
        mode = PROG_LOCKEDBASE;
        rc = rt_cmd("preset %s lock", PRESETS[preset]);
    } else {
        mode = PROG_TEMPOVERRIDE;
        rc = rt_cmd("preset %s", PRESETS[preset]);
    }
    if (rc == 0) {
        if (c <= 0) setpoint_follow();
        optimistic(mode, preset, c > 0 ? c / 100.0f : 0);
    }
    return rc;
}

int retoon_set_manual(void) {
    if (rt_cmd("program off")) return -1;
    optimistic(PROG_MANUAL, -2, 0);
    return 0;
}

int retoon_set_manual_preset(int preset) {
    if (preset < 0 || preset > 3) return -1;
    int c = retoon_preset_centi(preset);
    if (rt_cmd("program off\npreset %s", PRESETS[preset])) return -1;
    if (c <= 0) setpoint_follow();
    optimistic(PROG_MANUAL, preset, c > 0 ? c / 100.0f : 0);
    return 0;
}

int retoon_resume_schedule(void) {
    if (rt_cmd("program on\nprogram resume")) return -1;
    setpoint_follow();
    optimistic(PROG_BASE, -2, 0);
    return 0;
}

int retoon_set_boiler_type(int type) {
    return rt_cmd(type == 1 ? "mode onoff" : "mode ot");
}
