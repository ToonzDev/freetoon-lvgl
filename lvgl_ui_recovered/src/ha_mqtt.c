/*
 * freetoon -> Home Assistant push over MQTT auto-discovery.  See ha_mqtt.h.
 *
 * Self-contained MQTT 3.1.1 client (wire code modelled on ventilation.c's
 * proven publisher) so it can't disturb the working Itho path. Broker/creds
 * come from /mnt/data/mqtt.cfg ("host:user:pass") -- the same file the Itho
 * bridge reads -- because settings.mqtt_* is the marketplace *subscriber*
 * config and is empty on stock installs.
 */
#include "notify_ext.h"
#include "ha_mqtt.h"
#include "sensors.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "settings.h"       /* mqtt_port, see load_cfg() */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/time.h>       /* struct timeval (not implied on Emscripten) */
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>

#define HA_KEEPALIVE_S   45
#define HA_PUBLISH_S     20          /* republish state at least this often */
#define MQTT_CFG         "/mnt/data/mqtt.cfg"

#define T_AVAIL     "freetoon/toon/availability"
#define T_STATE     "freetoon/toon/state"
#define T_CMD_SETP  "freetoon/toon/cmd/setpoint"
#define T_CMD_PRES  "freetoon/toon/cmd/preset"
#define T_NOTIFY    "freetoon/toon/notify"      /* notifications from outside (#102) */
#define T_INPUT     "freetoon/toon/input/"      /* sensor values from outside, see below */

/* Shared device block (HA groups all entities under one "Toon" device). */
#define HA_DEV "\"dev\":{\"ids\":[\"freetoon_toon\"],\"name\":\"Toon\"," \
               "\"mf\":\"Quby / freetoon\",\"mdl\":\"Toon\"}"

static char g_host[64] = "";
static char g_user[64] = "";
static char g_pass[64] = "";
static int  g_port     = 1883;

static const char * g_presets[4] = { "Comfort", "Home", "Sleep", "Away" };

/* ---- config ------------------------------------------------------------ */

static int load_cfg(void) {
    FILE * f = fopen(MQTT_CFG, "r");
    if (!f) return -1;
    char line[256];
    int ok = 0;
    if (fgets(line, sizeof(line), f)) {
        size_t L = strlen(line);
        while (L && (line[L - 1] == '\n' || line[L - 1] == '\r')) line[--L] = 0;
        char * c1 = strchr(line, ':');
        if (c1) {
            *c1 = 0;
            char * c2 = strchr(c1 + 1, ':');
            if (c2) {
                *c2 = 0;
                /* host:user:pass, so host is field 1 verbatim. */
                snprintf(g_host, sizeof(g_host), "%s", line);
                snprintf(g_user, sizeof(g_user), "%s", c1 + 1);
                snprintf(g_pass, sizeof(g_pass), "%s", c2 + 1);
                /* The file has no port field (other readers would take an
                 * extra field as part of the password). Settings > MQTT and
                 * the web settings write it from settings.mqtt_*, so use
                 * settings.mqtt_port when the host matches; a hand-written
                 * file for another host keeps the standard 1883. */
                g_port = (settings.mqtt_port > 0 && settings.mqtt_port < 65536 &&
                          !strcmp(settings.mqtt_host, g_host)) ? settings.mqtt_port : 1883;
                ok = 1;
            }
        }
    }
    fclose(f);
    return ok ? 0 : -1;
}

/* ---- MQTT 3.1.1 wire ---------------------------------------------------- */

static int enc_rl(unsigned int len, unsigned char * out) {
    int n = 0;
    do { unsigned char d = len & 0x7f; len >>= 7; if (len) d |= 0x80; out[n++] = d; } while (len);
    return n;
}
static int read_rl(int fd) {
    unsigned int v = 0, mult = 1;
    for (int i = 0; i < 4; i++) {
        unsigned char d;
        if (read(fd, &d, 1) != 1) return -1;
        v += (d & 0x7f) * mult;
        if (!(d & 0x80)) return (int)v;
        mult <<= 7;
    }
    return -1;
}
static int put_str(unsigned char * b, const char * s) {
    int n = (int)strlen(s);
    b[0] = (n >> 8) & 0xff; b[1] = n & 0xff;
    memcpy(b + 2, s, n);
    return 2 + n;
}
static int read_full(int fd, unsigned char * b, int n) {
    int got = 0;
    while (got < n) { int r = read(fd, b + got, n - got); if (r <= 0) return -1; got += r; }
    return 0;
}

/* CONNECT with LWT = availability/offline (retained). */
static int mq_connect(int fd, const char * cid) {
    unsigned char vh[16], pl[512];
    int vhn = 0;
    vhn += put_str(vh + vhn, "MQTT");
    vh[vhn++] = 0x04;                                   /* level 3.1.1 */
    unsigned char flags = 0x02 | 0x04 | 0x20;           /* clean, will, will-retain */
    if (g_user[0]) flags |= 0x80;
    if (g_pass[0]) flags |= 0x40;
    vh[vhn++] = flags;
    vh[vhn++] = (HA_KEEPALIVE_S >> 8) & 0xff;
    vh[vhn++] = HA_KEEPALIVE_S & 0xff;

    int pln = 0;
    pln += put_str(pl + pln, cid);
    pln += put_str(pl + pln, T_AVAIL);
    pln += put_str(pl + pln, "offline");
    if (g_user[0]) pln += put_str(pl + pln, g_user);
    if (g_pass[0]) pln += put_str(pl + pln, g_pass);

    unsigned char fh[8];
    fh[0] = 0x10;
    int rln = enc_rl(vhn + pln, fh + 1);
    if (write(fd, fh, 1 + rln) != 1 + rln) return -1;
    if (write(fd, vh, vhn)     != vhn)     return -1;
    if (write(fd, pl, pln)     != pln)     return -1;

    unsigned char ca[4];
    if (read(fd, ca, 4) != 4) return -1;
    if (ca[0] != 0x20 || ca[3] != 0) {
        fprintf(stderr, "[ha_mqtt] CONNACK rejected type=0x%02x rc=%d\n", ca[0], ca[3]);
        return -1;
    }
    return 0;
}

/* PUBLISH (QoS 0), written in pieces so payload size is unbounded. */
static int mq_pub(int fd, const char * topic, const char * payload, int retain) {
    int tlen = (int)strlen(topic), plen = (int)strlen(payload);
    unsigned char fh[8], tb[2];
    fh[0] = 0x30 | (retain ? 0x01 : 0x00);
    int rln = enc_rl(2 + tlen + plen, fh + 1);
    tb[0] = (tlen >> 8) & 0xff; tb[1] = tlen & 0xff;
    if (write(fd, fh, 1 + rln) != 1 + rln) return -1;
    if (write(fd, tb, 2)       != 2)       return -1;
    if (write(fd, topic, tlen) != tlen)    return -1;
    if (plen && write(fd, payload, plen) != plen) return -1;
    return 0;
}

static int mq_sub(int fd, unsigned short pid, const char * topic) {
    unsigned char b[160]; int n = 0;
    b[n++] = (pid >> 8) & 0xff; b[n++] = pid & 0xff;
    n += put_str(b + n, topic);
    b[n++] = 0x00;                                      /* QoS 0 */
    unsigned char fh[8];
    fh[0] = 0x82;
    int rln = enc_rl(n, fh + 1);
    if (write(fd, fh, 1 + rln) != 1 + rln) return -1;
    if (write(fd, b, n)        != n)       return -1;
    return 0;
}
static int mq_ping(int fd) { unsigned char p[2] = { 0xc0, 0x00 }; return write(fd, p, 2) == 2 ? 0 : -1; }

/* ---- discovery ---------------------------------------------------------- */

static void pub_disc(int fd, const char * comp, const char * obj, const char * cfg) {
    char topic[96];
    snprintf(topic, sizeof(topic), "homeassistant/%s/%s/config", comp, obj);
    mq_pub(fd, topic, cfg, 1);
}

static void publish_discovery(int fd) {
    char b[1024];

    /* climate */
    snprintf(b, sizeof(b),
        "{\"name\":null,\"uniq_id\":\"freetoon_thermostat\","
        "\"avty_t\":\"" T_AVAIL "\",\"temp_unit\":\"C\","
        "\"min_temp\":6,\"max_temp\":30,\"temp_step\":0.5,\"modes\":[\"heat\"],"
        "\"mode_stat_t\":\"" T_STATE "\",\"mode_stat_tpl\":\"heat\","
        "\"curr_temp_t\":\"" T_STATE "\",\"curr_temp_tpl\":\"{{ value_json.indoor_temp }}\","
        "\"temp_stat_t\":\"" T_STATE "\",\"temp_stat_tpl\":\"{{ value_json.setpoint }}\","
        "\"temp_cmd_t\":\"" T_CMD_SETP "\","
        "\"act_t\":\"" T_STATE "\",\"act_tpl\":\"{{ value_json.action }}\","
        "\"pr_mode_stat_t\":\"" T_STATE "\",\"pr_mode_val_tpl\":\"{{ value_json.preset }}\","
        "\"pr_mode_cmd_t\":\"" T_CMD_PRES "\","
        "\"pr_modes\":[\"Comfort\",\"Home\",\"Sleep\",\"Away\"]," HA_DEV "}");
    pub_disc(fd, "climate", "freetoon_thermostat", b);

    /* analog sensors: obj, name, json-field, unit, device_class ("" = none) */
    static const char * S[][5] = {
        { "freetoon_boiler_flow",   "Ketel aanvoer",     "boiler_flow",   "°C",  "temperature" },
        { "freetoon_boiler_return", "Ketel retour",      "boiler_return", "°C",  "temperature" },
        { "freetoon_ch_pressure",   "CV waterdruk",      "pressure",      "bar", "pressure" },
        { "freetoon_ch_setpoint",   "CV doeltemperatuur","ch_setpoint",   "°C",  "temperature" },
        { "freetoon_modulation",    "Brander modulatie", "modulation",    "%",   "" },
        { "freetoon_humidity",      "Luchtvochtigheid",  "humidity",      "%",   "humidity" },
        { "freetoon_co2",           "CO2",               "co2",           "ppm", "carbon_dioxide" },
        { "freetoon_tvoc",          "TVOC",              "tvoc",          "ppb", "volatile_organic_compounds_parts" },
    };
    for (unsigned i = 0; i < sizeof(S) / sizeof(S[0]); i++) {
        char dc[64] = "";
        if (S[i][4][0]) snprintf(dc, sizeof(dc), "\"dev_cla\":\"%s\",", S[i][4]);
        snprintf(b, sizeof(b),
            "{\"name\":\"%s\",\"uniq_id\":\"%s\",\"stat_t\":\"" T_STATE "\","
            "\"val_tpl\":\"{{ value_json.%s }}\",\"unit_of_meas\":\"%s\",%s"
            "\"stat_cla\":\"measurement\",\"avty_t\":\"" T_AVAIL "\"," HA_DEV "}",
            S[i][1], S[i][0], S[i][2], S[i][3], dc);
        pub_disc(fd, "sensor", S[i][0], b);
    }

    /* binary sensors: obj, name, json-field, device_class */
    static const char * B[][4] = {
        { "freetoon_burner",   "Brander (CV)",   "burner",   "heat" },
        { "freetoon_dhw",      "Warm water",     "dhw",      "running" },
        { "freetoon_ot_error", "OpenTherm fout", "ot_error", "problem" },
    };
    for (unsigned i = 0; i < sizeof(B) / sizeof(B[0]); i++) {
        snprintf(b, sizeof(b),
            "{\"name\":\"%s\",\"uniq_id\":\"%s\",\"stat_t\":\"" T_STATE "\","
            "\"val_tpl\":\"{{ value_json.%s }}\",\"pl_on\":\"ON\",\"pl_off\":\"OFF\","
            "\"dev_cla\":\"%s\",\"avty_t\":\"" T_AVAIL "\"," HA_DEV "}",
            B[i][1], B[i][0], B[i][2], B[i][3]);
        pub_disc(fd, "binary_sensor", B[i][0], b);
    }
}

/* ---- state -------------------------------------------------------------- */

static void publish_state(int fd) {
    const toon_state_t * t = &toon_state;
    int as = t->active_state;
    const char * preset = (as >= 0 && as <= 3) ? g_presets[as] : "None";
    const char * action = !t->connected ? "off" : (t->burner_on ? "heating" : "idle");
    char b[512];
    snprintf(b, sizeof(b),
        "{\"indoor_temp\":%.1f,\"setpoint\":%.1f,\"ch_setpoint\":%.1f,"
        "\"boiler_flow\":%.1f,\"boiler_return\":%.1f,\"pressure\":%.2f,"
        "\"modulation\":%.0f,\"humidity\":%.0f,\"co2\":%d,\"tvoc\":%d,"
        "\"burner\":\"%s\",\"dhw\":\"%s\",\"ot_error\":\"%s\","
        "\"preset\":\"%s\",\"action\":\"%s\"}",
        t->indoor_temp, t->setpoint, t->ch_setpoint,
        t->boiler_out_temp, t->boiler_in_temp, t->water_pressure,   /* flow, return */
        t->modulation_level, t->humidity, t->eco2, t->tvoc,
        t->burner_on ? "ON" : "OFF", t->dhw_on ? "ON" : "OFF",
        t->ot_comm_error ? "ON" : "OFF", preset, action);
    mq_pub(fd, T_STATE, b, 1);
}

/* ---- external sensor values ------------------------------------------ */

/* Values the Toon has no sensor for (a Toon 1 has no air sensor; many boilers
 * report no flow/return temperature) can be fed from outside, e.g. from Home
 * Assistant with external probes:
 *   freetoon/toon/input/co2       ppm   300..5000
 *   freetoon/toon/input/tvoc      ppb   0..60000
 *   freetoon/toon/input/humidity  %     0..100
 *   freetoon/toon/input/flow      C     0..100   (aanvoer)
 *   freetoon/toon/input/return    C     0..100   (retour)
 * Payload: a plain number. An outside value only fills a gap: it is used while
 * the Toon's own value is 0 (or still the outside value we wrote), so a real
 * sensor always wins. Not refreshed within EXT_TTL_S, it is dropped again. */
#define EXT_TTL_S 600

typedef struct {
    const char *    name;      /* topic suffix */
    float           lo, hi;    /* accepted range */
    float           val;       /* last value received */
    time_t          at;        /* when (0 = never / expired) */
    float           applied;   /* what we last wrote into toon_state (0 = none) */
} ext_in_t;

enum { EXT_CO2, EXT_TVOC, EXT_HUM, EXT_FLOW, EXT_RET, EXT_N };
static ext_in_t g_ext[EXT_N] = {
    [EXT_CO2]  = { "co2",      300.0f, 5000.0f, 0.0f, 0, 0.0f },
    [EXT_TVOC] = { "tvoc",       0.0f, 60000.0f, 0.0f, 0, 0.0f },
    [EXT_HUM]  = { "humidity",   0.0f,  100.0f, 0.0f, 0, 0.0f },
    [EXT_FLOW] = { "flow",       0.0f,  100.0f, 0.0f, 0, 0.0f },
    [EXT_RET]  = { "return",     0.0f,  100.0f, 0.0f, 0, 0.0f },
};
static pthread_mutex_t g_ext_mx = PTHREAD_MUTEX_INITIALIZER;

static float ext_get(int i) {
    switch (i) {
    case EXT_CO2:  return (float)toon_state.eco2;
    case EXT_TVOC: return (float)toon_state.tvoc;
    case EXT_HUM:  return toon_state.humidity;
    case EXT_FLOW: return toon_state.boiler_out_temp;
    default:       return toon_state.boiler_in_temp;
    }
}
/* Room sensor values go through sensors.h (one way in for every source);
 * clearing an expired value (v = 0) is written directly, as sensors.h
 * ignores a humidity of 0. */
static void ext_set(int i, float v) {
    switch (i) {
    case EXT_CO2:  if (v > 0) sensors_air((int)(v + 0.5f), -1, "MQTT input"); else toon_state.eco2 = 0; break;
    case EXT_TVOC: if (v > 0) sensors_air(-1, (int)(v + 0.5f), "MQTT input"); else toon_state.tvoc = 0; break;
    case EXT_HUM:  if (v > 0) sensors_humidity(v, "MQTT input"); else toon_state.humidity = 0; break;
    case EXT_FLOW: toon_state.boiler_out_temp = v; break;
    default:       toon_state.boiler_in_temp = v; break;
    }
}
/* the value as it reads back from toon_state (eco2 and tvoc are ints) */
static float ext_stored(int i, float v) { return (i == EXT_CO2 || i == EXT_TVOC) ? (float)(int)(v + 0.5f) : v; }

/* Called about once a second (and on every input): write fresh outside values
 * into toon_state where the Toon has none, drop expired ones. */
static void ext_apply(void) {
    time_t now = time(NULL);
    pthread_mutex_lock(&g_ext_mx);
    for (int i = 0; i < EXT_N; i++) {
        ext_in_t * e = &g_ext[i];
        float cur = ext_get(i);
        int ours = (cur == 0.0f) || (e->applied != 0.0f && cur == e->applied);
        if (e->at && now - e->at > EXT_TTL_S) {
            e->at = 0;
            fprintf(stderr, "[ha_mqtt] input %s expired\n", e->name);
            if (e->applied != 0.0f && cur == e->applied) ext_set(i, 0.0f);
            e->applied = 0.0f;
            continue;
        }
        if (!e->at) continue;
        if (!ours) { e->applied = 0.0f; continue; }      /* the Toon has its own value */
        if (cur != ext_stored(i, e->val)) ext_set(i, e->val);
        e->applied = ext_stored(i, e->val);
    }
    pthread_mutex_unlock(&g_ext_mx);
}

static void handle_input(const char * name, const char * v) {
    char * end;
    float f = strtof(v, &end);
    if (end == v) return;
    for (int i = 0; i < EXT_N; i++) {
        ext_in_t * e = &g_ext[i];
        if (strcmp(name, e->name) != 0) continue;
        if (!(f >= e->lo && f <= e->hi)) {
            fprintf(stderr, "[ha_mqtt] input %s=%s out of range, ignored\n", name, v);
            return;
        }
        pthread_mutex_lock(&g_ext_mx);
        if (!e->at) fprintf(stderr, "[ha_mqtt] input %s from MQTT\n", name);
        e->val = f;
        e->at  = time(NULL);
        pthread_mutex_unlock(&g_ext_mx);
        ext_apply();
        return;
    }
}

/* ---- inbound commands --------------------------------------------------- */

static void handle_cmd(const char * topic, const char * payload, int plen) {
    if (strcmp(topic, T_NOTIFY) == 0) {              /* JSON, see notify_ext.h */
        if (plen > 0) notify_ext_post_json(payload, (size_t)plen, "MQTT");
        return;
    }
    char v[32];
    int n = plen < (int)sizeof(v) - 1 ? plen : (int)sizeof(v) - 1;
    memcpy(v, payload, n); v[n] = 0;
    if (strncmp(topic, T_INPUT, sizeof(T_INPUT) - 1) == 0) {
        handle_input(topic + sizeof(T_INPUT) - 1, v);
        return;
    }
    if (strcmp(topic, T_CMD_SETP) == 0) {
        float tt = (float)atof(v);
        if (tt >= 4.0f && tt <= 35.0f) {
            thermostat_set_setpoint(tt);
            fprintf(stderr, "[ha_mqtt] HA -> setpoint %.1f\n", tt);
        }
    } else if (strcmp(topic, T_CMD_PRES) == 0) {
        for (int i = 0; i < 4; i++) {
            if (strcasecmp(v, g_presets[i]) == 0) {
                thermostat_set_program(i);
                fprintf(stderr, "[ha_mqtt] HA -> preset %s\n", g_presets[i]);
                return;
            }
        }
        if (strcasecmp(v, "none") == 0 || strcasecmp(v, "manual") == 0)
            thermostat_set_manual();
    }
}

/* ---- connection loop ---------------------------------------------------- */

static volatile int g_reload = 0;

static void run_once(void) {
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(g_port);
    if (inet_pton(AF_INET, g_host, &addr.sin_addr) != 1) {
        struct hostent * he = gethostbyname(g_host);
        if (!he) { fprintf(stderr, "[ha_mqtt] resolve %s failed\n", g_host); return; }
        memcpy(&addr.sin_addr, he->h_addr_list[0], sizeof(addr.sin_addr));
    }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };   /* short: drives timers */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "[ha_mqtt] connect %s:%d: %s\n", g_host, g_port, strerror(errno));
        close(fd); return;
    }
    char cid[40];
    snprintf(cid, sizeof(cid), "freetoon-ha-%d", (int)getpid());
    if (mq_connect(fd, cid) != 0) { close(fd); return; }

    fprintf(stderr, "[ha_mqtt] connected %s as %s -> publishing discovery\n", g_host,
            g_user[0] ? g_user : "(no login)");
    mq_pub(fd, T_AVAIL, "online", 1);
    publish_discovery(fd);
    mq_sub(fd, 1, T_CMD_SETP);
    mq_sub(fd, 2, T_CMD_PRES);
    mq_sub(fd, 3, T_NOTIFY);
    mq_sub(fd, 4, T_INPUT "+");
    publish_state(fd);

    time_t next_pub  = time(NULL) + HA_PUBLISH_S;
    time_t next_ping = time(NULL) + (HA_KEEPALIVE_S - 5);

    g_reload = 0;
    while (!g_reload && settings.mqtt_enabled) {   /* ha_mqtt_reload(): reconnect with the new mqtt.cfg */
        time_t now = time(NULL);
        ext_apply();
        if (now >= next_pub)  { publish_state(fd); next_pub  = now + HA_PUBLISH_S; }
        if (now >= next_ping) { if (mq_ping(fd) != 0) break; next_ping = now + (HA_KEEPALIVE_S - 5); }

        unsigned char fhdr;
        int r = read(fd, &fhdr, 1);
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;   /* timeout -> loop */
        if (r <= 0) { fprintf(stderr, "[ha_mqtt] read hdr failed\n"); break; }
        int rlen = read_rl(fd);
        if (rlen < 0) break;
        unsigned char * pkt = malloc(rlen + 1);
        if (!pkt) break;
        if (rlen > 0 && read_full(fd, pkt, rlen) < 0) { free(pkt); break; }
        pkt[rlen] = 0;

        if ((fhdr & 0xf0) == 0x30) {                        /* PUBLISH */
            int qos = (fhdr & 0x06) >> 1;
            int tlen = (pkt[0] << 8) | pkt[1];
            if (tlen + 2 <= rlen) {
                char topic[96];
                int tn = tlen < (int)sizeof(topic) - 1 ? tlen : (int)sizeof(topic) - 1;
                memcpy(topic, pkt + 2, tn); topic[tn] = 0;
                int off = 2 + tlen + (qos > 0 ? 2 : 0);
                if (off <= rlen) handle_cmd(topic, (const char *)pkt + off, rlen - off);
            }
        }
        free(pkt);
    }
    /* clean-ish exit: mark offline (the retained LWT also covers hard drops) */
    mq_pub(fd, T_AVAIL, "offline", 1);
    close(fd);
}

static void * ha_mqtt_thread(void * arg) {
    (void)arg;
    for (;;) {
        /* Settings > MQTT "Inschakelen" switches HA discovery too (off: no connection) */
        if (settings.mqtt_enabled && load_cfg() == 0 && g_host[0]) run_once();
        ext_apply();                                       /* expire inputs while offline */
        sleep(5);                                          /* reconnect / retry */
    }
    return NULL;
}

/* Started once even without mqtt.cfg: the thread re-reads the file every 5 s,
 * so a broker set up later in Settings > MQTT is picked up without a restart. */
int ha_mqtt_start(void) {
    static volatile int started = 0;
    if (!__sync_bool_compare_and_swap(&started, 0, 1)) return 0;   /* before load_cfg: the thread owns g_host once running */
    if (load_cfg() != 0 || !g_host[0])
        fprintf(stderr, "[ha_mqtt] no %s yet -> HA push waits for it\n", MQTT_CFG);
    pthread_t t;
    if (pthread_create(&t, NULL, ha_mqtt_thread, NULL) != 0) { started = 0; return -1; }
    pthread_detach(t);
    return 0;
}

/* mqtt.cfg changed: drop the current connection; the thread reconnects with
 * the new broker/credentials within a second or so. */
void ha_mqtt_reload(void) { g_reload = 1; }
