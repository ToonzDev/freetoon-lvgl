/*
 * Minimal BoxTalk client embedded in toonui.
 * Connects to 127.0.0.1:1337, handles handshake, subscribes to sensor services,
 * parses incoming notify messages and updates toon_state.
 *
 * Wire format: NUL-delimited XML messages. We do a simple read-loop that
 * accumulates bytes into a buffer; on each NUL, we have a full message.
 *
 * XML parsing: ad-hoc, no library. The message shapes are predictable; we
 * just hunt for attribute values and child-element text via strstr.
 */
#include "boxtalk.h"
#include "setpoint_hold.h"
#include "i18n.h"
#include "inbox.h"
#include "msgstore.h"
#include "sensors.h"
#include "platform.h"
#include "retoon_bridge.h"
#include "schedule.h"
#include "settings.h"
#include "tile_slots.h"
#include "meteradapter.h"
#include "ma_admin.h"
#include "client_link.h"
#include "http.h"
#include "canonical_state.h"
#include "stats.h"
#include "hist.h"
#include "hist_shadow.h"
#include <math.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>       /* struct timeval (glibc pulls it in, Emscripten does not) */
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <time.h>
#include <ctype.h>

toon_state_t toon_state = { .program_state = -1, .active_state = -1,
                            .boiler_type = 1 }; /* default 1 (On/Off) per CR6 */

static pthread_mutex_t g_bxt_state_mtx = PTHREAD_MUTEX_INITIALIZER;

void boxtalk_lock(void) {
    pthread_mutex_lock(&g_bxt_state_mtx);
}

void boxtalk_unlock(void) {
    pthread_mutex_unlock(&g_bxt_state_mtx);
}

void boxtalk_get_snapshot(toon_state_t * out) {
    if (!out) return;
    pthread_mutex_lock(&g_bxt_state_mtx);
    *out = toon_state;
    pthread_mutex_unlock(&g_bxt_state_mtx);
}

/* Temporary-override bookkeeping. Read by program_label() at the top of
 * the file as well as by the +/- nudge and tick paths further down, so
 * the declarations live up here. See note_temp_override() for semantics. */
static int temp_override_active = 0;
static int temp_override_origin = -1;      /* preset at moment of override */
static int temp_override_sched_entry = -1; /* schedule entry index at moment of override */

static void clear_temp_override(void) {
    temp_override_active = 0;
    temp_override_origin = -1;
    temp_override_sched_entry = -1;
}

/* happ_thermstat device uuid — destination for thermostat/boiler actions. */
#define THERMSTAT_UUID "b822de89-ecbd-4f6f-9fd2-5cac18fc06c4"
/* boilerDev device uuid (profile "BoilerInfo") — destination for boiler
   state-variable queries (flow/return temps). */
#define BOILER_UUID    "9846ac80-1ec4-4530-a3f8-c2e487029461"

const char * air_quality_label(int eco2, int tvoc) {
    int level = 0;
    if (eco2 > 0) {
        if      (eco2 >= 2000) level = 5;
        else if (eco2 >= 1500) level = 4;
        else if (eco2 >= 1000) level = 3;
        else if (eco2 >=  700) level = 2;
        else                   level = 1;
    }
    if (tvoc > 0) {
        int t = 1;
        if      (tvoc >= 1000) t = 5;
        else if (tvoc >=  500) t = 4;
        else if (tvoc >=  300) t = 3;
        else if (tvoc >=  100) t = 2;
        if (t > level) level = t;
    }
    switch (level) {
        case 1: return "Excellent";
        case 2: return "Good";
        case 3: return "Fair";
        case 4: return "Poor";
        case 5: return "Bad";
        default: return "";
    }
}

unsigned int air_quality_color(int eco2, int tvoc) {
    const char * l = air_quality_label(eco2, tvoc);
    if (!*l) return 0x888888;
    switch (l[0]) {
        case 'E': return 0x66cc88;   /* Excellent — green   */
        case 'G': return 0x88dd66;   /* Good      — lime    */
        case 'F': return 0xffcc44;   /* Fair      — yellow  */
        case 'P': return 0xff8844;   /* Poor      — orange  */
        case 'B': return 0xff3344;   /* Bad       — red     */
    }
    return 0x888888;
}

const char* program_label(void) {
    /* Dim/ambient label = the active preset name (stock getStateName(activeState)),
     * which the stock UI surfaces regardless of mode; "Manual" only when there is
     * no active preset (activeState == -1). If a temporary override is active,
     * reflect the active preset until the scheduled switch point rather than
     * displaying "Manual". */
    int st = toon_state.active_state;
    if (st < 0 && temp_override_active && temp_override_origin >= 0) {
        st = temp_override_origin;
    }
    switch (st) {
        case 0: return tr("Comfort", "Comfort");
        case 1: return tr("Thuis", "Home");
        case 2: return tr("Slapen", "Sleep");
        case 3: return tr("Weg", "Away");
        default: return tr("Handmatig", "Manual");
    }
}

static int sock_fd = -1;
static int g_bxt_running;    /* the client thread was started (boxtalk_start) */
static pthread_mutex_t send_lock = PTHREAD_MUTEX_INITIALIZER;

/* Device UUIDs are derived from the local hostname at startup — on a Toon the
 * hostname IS the device serial (e.g. "qb-000000000000-0000000000"), and
 * targeted BoxTalk actions (Z-Wave, netcon, usermsg, rrd) must address the
 * *local* device or hcb_bxtproxy won't route them. Hardcoding one serial broke
 * every other Toon. The literals below are just the fallback if gethostname
 * fails or returns a name without the "qb-" / "eneco-" prefix. */
static char dev_base[64]      = "qb-000000000000-0000000000";
static char OUR_UUID[96]      = "qb-000000000000-0000000000:toonui";
static char ZWAVE_UUID[96]    = "qb-000000000000-0000000000:hdrv_zwave";
static char NETCON_UUID[96]   = "qb-000000000000-0000000000:hcb_netcon";
static char USERMSG_UUID[96]  = "qb-000000000000-0000000000:happ_usermsg";
static char RRD_UUID[96]      = "qb-000000000000-0000000000:hcb_rrd";
static char THERMD_UUID[96]   = "qb-000000000000-0000000000:happ_thermstat";
static char CONFIG_UUID[96]   = "qb-000000000000-0000000000:hcb_config";
static char PWRUSAGE_UUID[96] = "qb-000000000000-0000000000:happ_pwrusage";
static char s_therm_settings_uuid[96] = {0};

static void bt_seed_thermostat_settings_uuid(void) {
    FILE * f = fopen("/qmf/config/config_happ_thermstat.xml", "r");
    if (!f) f = fopen("/mnt/data/qmf/config/config_happ_thermstat.xml", "r");
    if (!f) return;
    char line[512];
    char cur_uuid[96] = {0};
    while (fgets(line, sizeof line, f)) {
        char * u1 = strstr(line, "<uuid>");
        if (u1) {
            char * u2 = strstr(u1 + 6, "</uuid>");
            if (u2 && (size_t)(u2 - (u1 + 6)) < sizeof(cur_uuid)) {
                size_t len = u2 - (u1 + 6);
                memcpy(cur_uuid, u1 + 6, len);
                cur_uuid[len] = '\0';
            }
        }
        if (strstr(line, "thermostatSettings") && cur_uuid[0]) {
            snprintf(s_therm_settings_uuid, sizeof s_therm_settings_uuid, "%s", cur_uuid);
            fprintf(stderr, "[bxt] seeded thermostatSettings uuid from config: %s\n", s_therm_settings_uuid);
            break;
        }
    }
    fclose(f);
}

static void bt_init_dev_uuids(void) {
    char hn[64] = {0};
    /* Accept both "qb-..." (Toon 2 / nxt) and "eneco-..." (Toon 1 / qb2)
     * hostnames as the BoxTalk UUID prefix -- without the eneco- case a
     * Toon 1 keeps the dummy serial and every subscription (incl. the
     * indoor-temperature dataset) silently fails. */
    if (gethostname(hn, sizeof hn - 1) == 0 &&
        (strncmp(hn, "qb-", 3) == 0 || strncmp(hn, "eneco-", 6) == 0))
        snprintf(dev_base, sizeof dev_base, "%s", hn);
    snprintf(OUR_UUID,     sizeof OUR_UUID,     "%s:toonui",      dev_base);
    snprintf(ZWAVE_UUID,   sizeof ZWAVE_UUID,   "%s:hdrv_zwave",  dev_base);
    snprintf(NETCON_UUID,  sizeof NETCON_UUID,  "%s:hcb_netcon",  dev_base);
    snprintf(USERMSG_UUID, sizeof USERMSG_UUID, "%s:happ_usermsg",dev_base);
    snprintf(RRD_UUID,     sizeof RRD_UUID,     "%s:hcb_rrd",     dev_base);
    snprintf(THERMD_UUID,  sizeof THERMD_UUID,  "%s:happ_thermstat", dev_base);
    snprintf(CONFIG_UUID,  sizeof CONFIG_UUID,  "%s:hcb_config",     dev_base);
    snprintf(PWRUSAGE_UUID, sizeof PWRUSAGE_UUID, "%s:happ_pwrusage", dev_base);
}

/* Runtime device UUIDs for other modules (inbox/notify) — avoids hardcoding
 * the device serial anywhere. Valid after bt_init_dev_uuids() (called by
 * boxtalk_start); before that they hold the generic placeholder. */
const char * boxtalk_our_uuid(void)     { return OUR_UUID; }
const char * boxtalk_usermsg_uuid(void) { return USERMSG_UUID; }
const char * boxtalk_zwave_uuid(void)   { return ZWAVE_UUID; }
const char * boxtalk_dev_base(void)     { return dev_base; }

#define BUFCAP (64 * 1024)
static char rxbuf[BUFCAP];
static size_t rxlen = 0;

/* ---- low-level send ---- */
static int sock_send_all(const char* buf, size_t n) {
    while (n > 0) {
        ssize_t k = send(sock_fd, buf, n, 0);
        if (k <= 0) return -1;
        buf += k; n -= k;
    }
    return 0;
}

static int send_msg(const char* xml) {
    pthread_mutex_lock(&send_lock);
    int rc = sock_send_all(xml, strlen(xml));
    if (rc == 0) {
        char nul = 0;
        rc = sock_send_all(&nul, 1);
    }
    pthread_mutex_unlock(&send_lock);
    return rc;
}

/* ---- helpers ---- */
static const char* attr_value(const char* xml, const char* name, char* out, size_t outsz) {
    /* find name="..." */
    char needle[64];
    snprintf(needle, sizeof(needle), "%s=\"", name);
    const char* p = strstr(xml, needle);
    if (!p) { if (out && outsz) out[0] = 0; return NULL; }
    p += strlen(needle);
    const char* e = strchr(p, '"');
    if (!e) { if (out && outsz) out[0] = 0; return NULL; }
    size_t n = (size_t)(e - p);
    if (out && outsz) {
        if (n >= outsz) n = outsz - 1;
        memcpy(out, p, n);
        out[n] = 0;
    }
    return p;
}

static int elem_text_float(const char* xml, const char* elem, float* out) {
    char open[64];
    snprintf(open, sizeof(open), "<%s>", elem);
    const char* p = strstr(xml, open);
    if (!p) return 0;
    p += strlen(open);
    char close[64];
    snprintf(close, sizeof(close), "</%s>", elem);
    const char* e = strstr(p, close);
    if (!e) return 0;
    char buf[64];
    size_t n = (size_t)(e - p);
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    memcpy(buf, p, n);
    buf[n] = 0;
    *out = (float)atof(buf);
    return 1;
}

/* Like elem_text_float, into a double; NaN / empty / missing -> 0. Meter
 * registers in Wh run to tens of millions, beyond float precision. */
static int elem_text_double(const char * xml, const char * elem, double * out) {
    char open[64], close[64];
    snprintf(open, sizeof open, "<%s>", elem);
    snprintf(close, sizeof close, "</%s>", elem);
    const char * p = strstr(xml, open);
    if (!p) return 0;
    p += strlen(open);
    const char * e = strstr(p, close);
    if (!e || e == p) return 0;
    char buf[48];
    size_t n = (size_t)(e - p);
    if (n >= sizeof buf) n = sizeof buf - 1;
    memcpy(buf, p, n);
    buf[n] = 0;
    char * end;
    double v = strtod(buf, &end);
    if (end == buf || v != v) return 0;     /* not a number / NaN */
    *out = v;
    return 1;
}

/* <powerUsage>...<meterReading>Wh</meterReading><meterReadingLow>...</powerUsage>
 * or <gasUsage>...<meterReading>litres</meterReading>...</gasUsage>. A register
 * of 0 means "no meter / not read yet" — keep the previous value then. */
static void pwrusage_parse_dataset(const char * xml) {
    double v;
    const char * pu = strstr(xml, "<powerUsage>");
    if (pu) {
        if (elem_text_double(pu, "meterReading", &v) && v > 0)         meter_state.reading_elec_normal_wh = v;
        if (elem_text_double(pu, "meterReadingLow", &v) && v > 0)      meter_state.reading_elec_low_wh = v;
        if (elem_text_double(pu, "meterReadingProdu", &v) && v > 0)    meter_state.reading_prod_normal_wh = v;
        if (elem_text_double(pu, "meterReadingLowProdu", &v) && v > 0) meter_state.reading_prod_low_wh = v;
        /* Live values as the stock tiles show them (GraphApp powerUsageData):
         * value = house use now, valueSolar = solar now (W). */
        long now = (long)time(NULL);
        if (elem_text_double(pu, "value", &v) && v >= 0) {
            meter_state.house_w  = (float)v;
            meter_state.house_at = now;
        }
        if (elem_text_double(pu, "valueSolar", &v) && v >= 0) {
            static int logged_solar = 0;
            if (!logged_solar || (v > 0 && !meter_state.ds_solar)) {
                logged_solar = 1;
                fprintf(stderr, "[bxt-meter] powerUsage: valueSolar=%.0f W value=%.0f W\n",
                        v, (double)meter_state.house_w);
            }
            meter_state.solar_w     = (float)v;
            meter_state.solar_at    = now;
            meter_state.ds_solar_at = now;
            if (v > 0) meter_state.ds_solar = 1;
        }
    }
    const char * gu = strstr(xml, "<gasUsage>");
    if (gu && elem_text_double(gu, "meterReading", &v) && v > 0)
        meter_state.reading_gas_l = v;
    /* Log the first of each, so a "wrong Meterstanden" report can be checked
     * against the log (the dataset arrives every few seconds: once only). */
    static int logged_pu = 0, logged_gu = 0;
    if (pu && !logged_pu) {
        logged_pu = 1;
        fprintf(stderr, "[bxt-meter] powerUsage: meterReading=%.0f Wh low=%.0f produ=%.0f/%.0f\n",
                meter_state.reading_elec_normal_wh, meter_state.reading_elec_low_wh,
                meter_state.reading_prod_normal_wh, meter_state.reading_prod_low_wh);
    }
    if (gu && !logged_gu) {
        logged_gu = 1;
        fprintf(stderr, "[bxt-meter] gasUsage: meterReading=%.0f L\n", meter_state.reading_gas_l);
    }
    /* <waterUsage>: Eneco's own water reader (stock GraphApp waterUsageData:
     * "installed", value = L/h now (the "Water nu" tile shows value / 60
     * L/min), dayUsage = litres today; meterReading if the set has one).
     * Only the elements inside <waterUsage>...</waterUsage> count. The layout
     * is taken from the stock QML, not yet from a capture: the first set is
     * logged whole so a device test can check it. */
    const char * wu = strstr(xml, "<waterUsage>");
    if (wu) {
        char w[1024];
        const char * we = strstr(wu, "</waterUsage>");
        size_t n = we ? (size_t)(we - wu) : strlen(wu);
        if (n >= sizeof w) n = sizeof w - 1;
        memcpy(w, wu, n);
        w[n] = 0;
        int have_val = elem_text_double(w, "value", &v) && v >= 0;
        float lph = have_val ? (float)v : 0.0f;
        double rd = -1, day = -1;
        if (elem_text_double(w, "meterReading", &v) && v > 0) rd = v;
        if (elem_text_double(w, "dayUsage", &v) && v >= 0)    day = v;
        int inst;
        if (elem_text_double(w, "installed", &v)) inst = v != 0;
        else                                       inst = have_val || rd > 0;   /* no flag: any reading */
        meter_state.ds_water_installed = inst;
        meter_state.ds_water_lph = lph;
        meter_state.ds_water_day_l = day;
        if (rd > 0) meter_state.ds_water_reading_l = rd;
        meter_state.ds_water_at = (long)time(NULL);
        static int logged_wu = 0;
        if (!logged_wu || (inst && logged_wu == 1)) {
            logged_wu = inst ? 2 : 1;
            fprintf(stderr, "[bxt-meter] waterUsage: installed=%d %.1f L/min today=%.0f L meter=%.0f L: %.600s\n",
                    inst, (double)lph / 60.0, day, rd, w);
        }
    }
}

static time_t s_burner_last_active_ts = 0;

static void update_burner_state(int bi) {
    time_t now = time(NULL);
    /* 0 off, 1 heating, 2 hot water, 3 preheat, 4 error (stock
     * ThermostatSidePanelButton.qml shows the flame for 1 and 3). */
    if (bi == 1 || bi == 3) {
        s_burner_last_active_ts = now;
        toon_state.burner_on = 1;
        toon_state.dhw_on    = 0;
        toon_state.preheating_active = (bi == 3);
    } else if (bi == 2) {
        toon_state.burner_on = 0;
        toon_state.dhw_on    = 1;
        toon_state.preheating_active = 0;
    } else {
        toon_state.dhw_on = 0;
        toon_state.preheating_active = 0;
        /* Debounce burner off-state: hold active for 20s if still heating towards setpoint */
        if (s_burner_last_active_ts > 0 && (now - s_burner_last_active_ts < 20) &&
            (toon_state.setpoint > toon_state.indoor_temp)) {
            toon_state.burner_on = 1;
        } else {
            toon_state.burner_on = 0;
        }
    }
}

/* CH water pressure age-out. A boiler that doesn't report pressure (e.g.
 * after a boiler swap) left the old boiler's last value on screen forever —
 * with a "pressure low" banner. So a reading is only trusted while live
 * sources keep confirming it: BoxTalk notifies / query answers from
 * happ_thermstat and the OTGW. The hcb_rrd log (only a 30days RRA of
 * ~week-long bins, no way to tell its age) supplies the value until a live
 * reading arrives, then stops. Nothing live for PRESS_MAX_AGE -> unknown
 * (0): tile "-- bar", no banner. The hcb_rrd value itself ages out only when
 * happ_thermstat answers our BoilerChPressure query without a value (the
 * boiler doesn't report pressure); Toons whose happ never answers keep it.
 * (A pressure-reporting boiler answers with the value every 10 min — seen on
 * a Toon 2 with an OpenTherm boiler.) */
#define PRESS_MAX_AGE   (6 * 3600)
#define PRESS_QUERY_S   600            /* re-ask happ_thermstat every 10 min */
static volatile time_t g_press_live_at = 0;   /* last live reading */
static volatile time_t g_press_seed_at = 0;   /* hcb_rrd seed (no live yet) */
static volatile int    g_press_expired = 0;   /* aged out: no more rrd seeding */
static volatile int    g_thermstat_answers = 0; /* BoilerChPressure answers WITHOUT a value */

/* A reading in bar, or 0 when it is no plausible CH pressure. The unit is
 * only guessed where the result is a real CH pressure (0.2 - 4 bar):
 * 0.2-4 = bar (happ_thermstat, OTGW), 10-40 = decibar, 100-400 = centibar.
 * Anything else is ignored. Before, everything from 5 up was taken as
 * decibar: a boiler (or happ) that answers "6.00" became 0.60 bar and a
 * "CH water pressure CRITICAL" banner on a boiler that was fine (user
 * report #63, diag: "BoilerChPressure = 6.00 (stored 0.60)"); the stock UI
 * never shows this raw value, it uses Eneco's boiler monitor. */
static float pressure_bar(float v) {
    if (v >= 0.2f && v <= 4.0f)    return v;
    if (v >= 10.0f && v <= 40.0f)  return v / 10.0f;
    if (v >= 100.0f && v <= 400.0f) return v / 100.0f;
    return 0.0f;
}
static inline int set_water_pressure_raw(float v) {
    float b = pressure_bar(v);
    if (b <= 0.0f) return 0;
    toon_state.water_pressure = b;
    return 1;
}
/* A live reading (BoxTalk / OTGW). src: 0 notify, 1 query answer,
 * 2 thermostatInfo dataset, 3 OTGW — the first reading per source is
 * logged, so the log shows which path keeps a Toon's pressure fresh. */
static void set_water_pressure(float v, int src) {
    static const char * const names[] = { "notify", "query answer", "thermostatInfo dataset", "OTGW" };
    static unsigned seen = 0, odd = 0;
    if (v <= 0.05f) return;
    if (!set_water_pressure_raw(v)) {
        /* not a CH pressure: like an answer without a value (the leftover
         * hcb_rrd value then ages out too) */
        if (src >= 0 && src < 4 && !(odd & (1u << src))) {
            odd |= 1u << src;
            fprintf(stderr, "[bxt] CH pressure %.2f via %s is no plausible pressure (0.2-4 bar) - ignored\n",
                    v, names[src]);
        }
        if (src != 3) g_thermstat_answers++;
        return;
    }
    if (src >= 0 && src < 4 && !(seen & (1u << src))) {
        seen |= 1u << src;
        fprintf(stderr, "[bxt] live CH pressure %.2f bar via %s%s\n", toon_state.water_pressure,
                names[src], g_press_live_at ? "" : " - age-out armed");
    }
    g_press_live_at = time(NULL);
    g_press_expired = 0;
}
void boxtalk_set_water_pressure_live(float bar) { set_water_pressure(bar, 3);   /* OTGW */ }

/* ---- BoxTalk message handlers ---- */
/* Sensor uuids on this Toon. UUID_AMBIENT is the hardware sensor block on
 * the display (humidity + VOC + a *raw* temperature ~3°C above the actual
 * room temp). UUID_THERMSTAT is happ_thermstat itself, which publishes
 * the *calibrated* indoor temperature qt-gui shows — that's the one
 * users intuit as "the" room temperature, so it gets indoor_temp. */
#define UUID_AMBIENT    "87efe05a-14dc-40df-9769-1f2cf3ade4b7"
#define UUID_THERMSTAT  "b822de89-ecbd-4f6f-9fd2-5cac18fc06c4"
#define UUID_BOILER     "6ecc08b0-1e18-42d5-9725-46db009d1a00"

/* The happ_thermstat ThermostatInfo *publisher* uuid is DYNAMIC (regenerated each
 * happ start, e.g. 4eb79be8-…) — NOT the hardcoded THERMSTAT_UUID we
 * use as a query destination. BoilerChPressure only arrives via a rare change-notify,
 * and the startup query to the stale hardcoded uuid never answers, so the pressure
 * tile sits at "-- bar" until a notify happens to fire. Learn the live uuid here and
 * re-query the pressure against it until it's seeded. */
static char g_therm_pub[64] = {0};
static int send_query(const char* destuuid, const char* service, const char* state_var);

static void handle_notify(const char* xml) {
    if (settings.client_mode) return;
    char sid[128];
    if (!attr_value(xml, "serviceid", sid, sizeof(sid))) return;
    char src_uuid[64] = {0};
    attr_value(xml, "uuid", src_uuid, sizeof(src_uuid));
    hist_shadow_on_notify(src_uuid, xml);   /* the history store samples what hcb_rrd samples */
    /* sid is full urn: extract the trailing part */
    const char* tail = strrchr(sid, ':');
    if (tail) tail++; else tail = sid;

    if (strstr(sid, "Flow") || strstr(sid, "Meter") || strstr(sid, "Usage") || strstr(sid, "usage") || strstr(sid, "Power") || strstr(sid, "power")) {
        static int n_raw = 0;   /* first few only: meters notify every few seconds */
        if (n_raw < 3 && ++n_raw) fprintf(stderr, "[bxt-meter] notify sid='%s' tail='%s' uuid='%s': %.250s\n",
                sid, tail, src_uuid, xml);
    }

    if (strcmp(tail, "TemperatureSensor") == 0) {
        float v;
        if (elem_text_float(xml, "CurrentTemperature", &v) || elem_text_float(xml, "currentTemp", &v)) {
            /* Note: TemperatureSensor carries raw uncalibrated hardware sensor readings
             * (e.g. ambient display sensor running warm from internal SoC/screen heat).
             * Calibrated room temperature is published exclusively by happ_thermstat
             * via ThermostatInfo and the thermostatInfo dataset. Do NOT assign indoor_temp here. */
            if (strcmp(src_uuid, UUID_BOILER) == 0 || strstr(src_uuid, "boiler")) {
                toon_state.boiler_temp = v;
                toon_state.msg_count++;
            }
        }
    } else if (strcmp(tail, "HumiditySensor") == 0) {
        float v;
        if (elem_text_float(xml, "CurrentHumidity", &v))
            sensors_humidity(v, "HumiditySensor");
    } else if (strcmp(tail, "vocSensor") == 0) {
        float v;
        int eco2 = -1, tvoc = -1;
        if (elem_text_float(xml, "eco2", &v)) eco2 = (int)v;
        if (elem_text_float(xml, "tvoc", &v)) tvoc = (int)v;
        sensors_air(eco2, tvoc, "vocSensor");
    } else if (strcmp(tail, "ThermostatInfo") == 0) {
        float v;
        /* Learn the live (dynamic) thermostat publisher uuid, but do not let
         * a boiler device (e.g. otgw / HappBoiler) stomp on the thermostat.
         * "e7b8a710-0042-…" are quby_bridge's own fixed virtual devices (its
         * OTGW ThermostatInfo/BoilerInfo publishes), not happ_thermstat. */
        if (src_uuid[0] && !strstr(src_uuid, "otgw") && strcmp(src_uuid, UUID_BOILER) != 0 && strncmp(src_uuid, "e7b8a710", 8) != 0) {
            snprintf(g_therm_pub, sizeof g_therm_pub, "%s", src_uuid);
            static int seed_tries = 0;
            if (toon_state.water_pressure <= 0.05f && seed_tries < 10) {
                seed_tries++;
                send_query(g_therm_pub, "ThermostatInfo", "BoilerChPressure");
            }
        }
        /* Indoor room temperature — happ_thermstat (UUID_THERMSTAT) pushes
         * this on every measurable change. Was being silently dropped on
         * this notify path; without it the dim/home screens fell back to
         * whatever indoor_temp got seeded with at boot and drifted out of
         * date. Accept both centi-°C (happ's internal: "1889") and °C
         * already-decimalised, since some firmwares use the larger value. */
        /* Accept currentTemp from any ThermostatInfo publisher — that service
         * is happ_thermstat's own calibrated room temp. (The uncalibrated
         * hardware sensor publishes TemperatureSensor, a different service, so
         * there's no risk of picking it up here.) The previous hardcoded
         * src_uuid filter matched only one Toon, leaving indoor_temp at 0 (and
         * the PWA/home tile showing "--") on every other device. */
        if (elem_text_float(xml, "currentTemp", &v) ||
            elem_text_float(xml, "CurrentTemperature", &v) ||
            elem_text_float(xml, "currentDisplayTemp", &v)) {
            toon_state.indoor_temp = (v > 80.0f) ? v / 100.0f : v;
            toon_state.msg_count++;
        }
        if (elem_text_float(xml, "currentSetpoint", &v)) {
            setpoint_report(v / 100.0f);  /* centidegrees */
            toon_state.msg_count++;
        }
        /* burnerInfo is NOT taken from ThermostatInfo notifies: other
         * publishers (quby_bridge's raw OpenTherm flame bit) send it too, and
         * at low modulation that bit drops for a moment while happ_thermstat
         * still says "heating" — the icon flickered. Like the stock GUI, the
         * burner state comes only from happ_thermstat's thermostatInfo
         * (dataset + HTTP poll). */
        if (elem_text_float(xml, "BoilerChPressure", &v)) {
            /* Auto-detect bar, decibar, or centibar by magnitude. */
            if (v > 0.05f)
                set_water_pressure(v, 0);   /* notify */
            toon_state.msg_count++;
        }
    } else if (strcasecmp(tail, "ElectricityFlowMeter") == 0 ||
               strcasecmp(tail, "PowerUsage") == 0) {
        /* Official energy source: happ_pwrusage publishes the live smart-meter
         * power here (W). Drives the Energy tile when energy_source=meteradapter
         * and the Adapters tile's online/offline state. */
        float v = 0.0f;
        int got = 0;
        if (elem_text_float(xml, "CurrentElectricityFlow", &v) ||
            elem_text_float(xml, "currentElectricityFlow", &v) ||
            elem_text_float(xml, "value", &v) ||
            elem_text_float(xml, "power", &v)) {
            got = 1;
        }
        if (got) {
            static int n_flow = 0;
            if (n_flow < 3 && ++n_flow) fprintf(stderr, "[bxt-meter] flow accepted: %.1f W (svc='%s' uuid='%s')\n", (double)v, tail, src_uuid);
            meteradapter_on_flow(v);
            toon_state.msg_count++;
        } else {
            static int n_warn = 0;
            if (n_warn < 3 && ++n_warn) fprintf(stderr, "[bxt-meter] warning: matched service '%s' but no flow tag found in xml: %.350s\n", tail, xml);
        }
    } else if (strcasecmp(tail, "ElectricityQuantityMeter") == 0) {
        /* Analog electricity meter (pulse counter / optical sensor) */
        float q = 0.0f;
        int got = 0;
        if (elem_text_float(xml, "CurrentElectricityQuantity", &q) ||
            elem_text_float(xml, "currentElectricityQuantity", &q) ||
            elem_text_float(xml, "value", &q)) {
            got = 1;
        }
        if (got) {
            static int n_pulse = 0;
            if (n_pulse < 3 && ++n_pulse) fprintf(stderr, "[bxt-meter] analog pulse notify: quantity=%.3f kWh (svc='%s')\n", (double)q, tail);
            toon_state.msg_count++;
            extern void probe_happ_pwrusage(void);
            probe_happ_pwrusage();
        }
    } else if (tile_slots_integration_by_service(tail) != NULL) {
        /* Marketplace integration — dispatched via the manifest's value_field
         * / subtitle_field. tile_slots_on_notify updates the latest-value
         * cache the home-tile renderer reads on the next refresh.
         * Match on the stripped `tail` (bare serviceId), not the full URN
         * `sid`, like every other branch — the manifest's service_id is bare,
         * so using `sid` here never matched and the crypto tile stayed empty. */
        tile_slots_on_notify(tail, xml);
    } else if (strcmp(tail, "BoilerInfo") == 0) {
        /* Dump the *full* XML the first 3 times so we can confirm the exact
         * element names this Toon's happ_thermstat publishes. The previous
         * truncated %.400s log let us miss the body — the values sit past
         * a long enum prefix. */
        static int boiler_log_n = 0;
        if (boiler_log_n < 3) {
            boiler_log_n++;
            fprintf(stderr, "[bxt] BoilerInfo notify (full): %s\n", xml);
        }
        float v;
        int got = 0;
        if (elem_text_float(xml, "CurrentBoilerTemperature", &v) ||
            elem_text_float(xml, "currentBoilerTemperature", &v) ||
            elem_text_float(xml, "boilerTemp", &v)) {
            toon_state.boiler_out_temp = v;
            toon_state.msg_count++;
            got |= 1;
        }
        if (elem_text_float(xml, "CurrentBoilerReturnTemperature", &v) ||
            elem_text_float(xml, "currentBoilerReturnTemperature", &v) ||
            elem_text_float(xml, "boilerReturnTemp", &v)) {
            toon_state.boiler_in_temp = v;
            toon_state.msg_count++;
            got |= 2;
        }
        if (elem_text_float(xml, "ControlSetpoint", &v)) {
            toon_state.ch_setpoint = v;
            toon_state.msg_count++;
            got |= 4;
        }
        if (boiler_log_n <= 3) {
            fprintf(stderr, "[bxt] BoilerInfo parsed: got_mask=0x%x  out=%.2f in=%.2f chsp=%.2f\n",
                    got, (double)toon_state.boiler_out_temp,
                    (double)toon_state.boiler_in_temp,
                    (double)toon_state.ch_setpoint);
        }
    }
}

static char last_query_var[64] = {0};

static void handle_query_response(const char* xml) {
    if (settings.client_mode) return;
    if (hist_shadow_on_response(xml)) return;   /* an answer to the history store's sampling */
    /* QueryStateVariableResponse wraps the value as <VarName>VAL</VarName>.
       Identify the variable by element name in the response itself — much
       more robust than tracking last_query_var, since multiple queries can
       be in flight concurrently. */
    char sid[128];
    if (!attr_value(xml, "serviceid", sid, sizeof(sid))) return;
    const char* tail = strrchr(sid, ':');
    if (tail) tail++; else tail = sid;

    float v;
    if (strcmp(tail, "ThermostatInfo") == 0) {
        if (elem_text_float(xml, "CurrentSetpoint", &v)) {
            setpoint_report((v > 100.0f) ? v / 100.0f : v);
            toon_state.msg_count++;
            fprintf(stderr, "[bxt] query response CurrentSetpoint = %.2f\n", v);
            return;
        }
        /* happ_thermstat publishes the calibrated room temperature here.
         * Seeds indoor_temp until the ThermostatInfo notifies, the
         * thermostatInfo dataset and the HTTP poll take over. */
        if (elem_text_float(xml, "CurrentTemperature", &v) ||
            elem_text_float(xml, "currentTemp", &v) ||
            elem_text_float(xml, "currentDisplayTemp", &v)) {
            if (v > 0.0f) toon_state.indoor_temp = (v > 80.0f) ? v / 100.0f : v;
            toon_state.msg_count++;
            fprintf(stderr, "[bxt] query response CurrentTemperature = %.2f\n", toon_state.indoor_temp);
            return;
        }
        if (elem_text_float(xml, "BoilerChPressure", &v)) {
            if (v > 0.05f)
                set_water_pressure(v, 1);   /* query answer */
            toon_state.msg_count++;
            fprintf(stderr, "[bxt] query response BoilerChPressure = %.2f (stored %.2f)\n", v, toon_state.water_pressure);
            return;
        }
        /* Answered, but without a pressure value: the boiler doesn't report
         * one. Counted for the age-out of a leftover hcb_rrd value. */
        if (strstr(xml, "BoilerChPressure")) {
            if (g_thermstat_answers++ == 0)
                fprintf(stderr, "[bxt] query response BoilerChPressure without value: %.600s\n", xml);
            return;
        }
    }
    /* vocSensor responses to our startup seed-query — same element names
     * as the notify path. Keeps the home tile from showing "TVOC --" /
     * "-- ppm" during the multi-minute window before happ emits its
     * first change-notify. */
    if (strcmp(tail, "vocSensor") == 0) {
        if (elem_text_float(xml, "tvoc", &v)) {
            /* This sensor's seed-query returns tvoc=0 even when the live value
             * (via change-notify) is non-zero — don't let the 0 clobber it,
             * or the home tile and the Stats TVOC graph stay flat at zero. */
            if (v > 0) sensors_air(-1, (int)v, "vocSensor");
            fprintf(stderr, "[bxt] query response tvoc = %d%s\n",
                    (int)v, v > 0 ? "" : " (ignored, keeping live value)");
            return;
        }
        if (elem_text_float(xml, "eco2", &v)) {
            sensors_air((int)v, -1, "vocSensor");
            fprintf(stderr, "[bxt] query response eco2 = %d\n", toon_state.eco2);
            return;
        }
    }
    /* Boiler flow/return temps. Element name carries the variable, so match
       on it regardless of serviceid tail. Try the names seen in the binary. */
    if (elem_text_float(xml, "boilerTemps", &v) ||
        elem_text_float(xml, "CurrentBoilerTemperature", &v) ||
        elem_text_float(xml, "boilerTemp", &v)) {
        toon_state.boiler_out_temp = v;
        toon_state.msg_count++;
        fprintf(stderr, "[bxt] query response boiler flow temp = %.2f\n", v);
        return;
    }
    if (elem_text_float(xml, "boilerRetTemps", &v) ||
        elem_text_float(xml, "CurrentBoilerReturnTemperature", &v) ||
        elem_text_float(xml, "boilerRetTemp", &v)) {
        toon_state.boiler_in_temp = v;
        toon_state.msg_count++;
        fprintf(stderr, "[bxt] query response boiler return temp = %.2f\n", v);
        return;
    }
    fprintf(stderr, "[bxt] query response (unhandled): %.300s\n", xml);
}

/* happ_pwrusage's powerUsage + gasUsage datasets: the meter's own registers
 * (meterReading/meterReadingLow/...Produ, gas meterReading), which is what the
 * stock graph app's "Meterstanden" pop-up shows (GraphApp.qml
 * BxtDatasetHandler "powerUsage"/"gasUsage") — backlog #38.
 *
 * Subscribed whenever happ_pwrusage announces itself (ssdp:alive), as the
 * stock BxtDatasetHandler does via its discoHandler. 1.0.8 subscribed once at
 * connect: after a Toon reboot toonui can be up before happ_pwrusage, the
 * subscription went nowhere, and the pop-up fell back to the hcb_rrd totals.
 * Verified on a Toon with a meter adapter: the datasets arrive at
 * "<hostname>:happ_pwrusage" and carry exactly the stock pop-up's values. */
static void bt_subscribe_pwrusage(void) {
    /* waterUsage: Eneco's water reader, subscribed as the stock GraphApp
     * does (BxtDatasetHandler "waterUsage"); without one it says installed 0 */
    static const char * const pwr_ds[] = { "powerUsage", "gasUsage", "waterUsage" };
    char buf[1024];
    for (int i = 0; i < 3; i++) {
        snprintf(buf, sizeof(buf),
            "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
            "serviceid=\"urn:hcb-hae-com:serviceId:specific1\">"
            "<u:UpdateDataSetSubscription xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
            "<updateAction>add</updateAction><dataSet>%s</dataSet>"
            "<autoExpire>0</autoExpire><supportsNaN>1</supportsNaN><supportsPartial>0</supportsPartial>"
            "<requestFullSet>1</requestFullSet></u:UpdateDataSetSubscription></action>",
            OUR_UUID, PWRUSAGE_UUID, pwr_ds[i]);
        send_msg(buf);
    }
    fprintf(stderr, "[bxt-meter] happ_pwrusage alive -> subscribed powerUsage/gasUsage/waterUsage\n");
}

static volatile time_t g_probe_until;   /* diagnostic probe, see bxt_probe_tick */
static void handle_msg(const char* xml) {
    const char* p = xml;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '<') return;
    p++;
    if (g_probe_until && time(NULL) < g_probe_until && strstr(xml, "probe"))
        fprintf(stderr, "[probe] %.1500s\n", xml);
    boxtalk_lock();
    if (strstr(xml, "thermostatSettings")) {
        const char * ts = strstr(xml, "thermostatSettings");
        const char * dev = ts;
        while (dev > xml && strncmp(dev, "<device", 7) != 0) dev--;
        if (strncmp(dev, "<device", 7) == 0) {
            char u[96];
            if (attr_value(dev, "uuid", u, sizeof u)) {
                snprintf(s_therm_settings_uuid, sizeof s_therm_settings_uuid, "%s", u);
                fprintf(stderr, "[bxt] learned thermostatSettings uuid = %s\n", s_therm_settings_uuid);
            }
        }
    }
    if (strncmp(p, "discovery", 9) == 0) {
        /* <discovery nts="ssdp:alive" uuid="<host>:happ_pwrusage" ...> — match
         * the top-level uuid attribute only (the body lists sub-devices). */
        char u[96];
        if (!settings.client_mode && strstr(xml, "ssdp:alive") &&
            attr_value(xml, "uuid", u, sizeof u)) {
            if (strcmp(u, PWRUSAGE_UUID) == 0) bt_subscribe_pwrusage();
            else if (ma_is_p1_uuid(u))         ma_subscribe();   /* hdrv_p1 (re)started */
        }
    } else if (strncmp(p, "notify", 6) == 0) {
        handle_notify(xml);
    } else if (strncmp(p, "query", 5) == 0) {
        if (strstr(xml, "class=\"response\"")) {
            handle_query_response(xml);
        }
    } else if (strncmp(p, "action", 6) == 0) {
        /* happ_usermsg notifications dataset: the Inbox list (msg_eneco.c
           parses it and hands it to the inbox). */
        if (strstr(xml, "happ_usermsg") && strstr(xml, "UpdateDataSet")
            && strstr(xml, "notifications")) {
            msg_eneco_dataset(xml);   /* msgstore.h */
        }
        /* happ_pwrusage powerUsage / gasUsage / waterUsage datasets — meter readings */
        if (!settings.client_mode && strstr(xml, "happ_pwrusage") && strstr(xml, "UpdateDataSet"))
            pwrusage_parse_dataset(xml);
        /* Meter-adapter management: hdrv_p1 usageDevicesInfo + config
           responses, Z-Wave Include/Exclude results (ma_admin.c). */
        if (!settings.client_mode) ma_handle_action(xml);
        /* happ_thermstat thermostatInfo dataset — the native source for the
         * calibrated room temp + humidity (the same push qt-gui consumes).
         * currentTemp/currentSetpoint are centi-°C; currentHumidity is %. */
        if (!settings.client_mode && strstr(xml, "happ_thermstat") && strstr(xml, "UpdateDataSet")
            && strstr(xml, "thermostatInfo")) {
            float v;
            if ((elem_text_float(xml, "currentTemp", &v) ||
                 elem_text_float(xml, "currentDisplayTemp", &v) ||
                 elem_text_float(xml, "CurrentTemperature", &v)) && v > 0) {
                toon_state.indoor_temp = (v > 80.0f) ? v / 100.0f : v;
                toon_state.msg_count++;
            }
            if (elem_text_float(xml, "currentHumidity", &v))
                sensors_humidity(v, "happ_thermstat");
            /* Burner state + modulation: the stock flame icon's source. */
            if (elem_text_float(xml, "burnerInfo", &v))
                update_burner_state((int)v);
            if (elem_text_float(xml, "currentModulationLevel", &v) && v >= 0 && v <= 100)
                toon_state.modulation_level = v;
            if (elem_text_float(xml, "currentSetpoint", &v) && v > 0)
                setpoint_report(v / 100.0f);
            /* Pre-heating setting: ONLY published here. The HTTP
             * getThermostatInfo has no maxPreheatTime (checked on a Toon 2),
             * so without this the switch fell back to "off" after a restart.
             * qt-gui reads the same field: enabled = maxPreheatTime > 0. The
             * subscription asks for the full set, so it arrives at start-up
             * and again after every SetPreheating. */
            if (elem_text_float(xml, "maxPreheatTime", &v) && v >= 0) {
                toon_state.max_preheat_time   = (int)v;
                toon_state.preheating_enabled = v > 0 ? 1 : 0;
            }
            if (elem_text_float(xml, "nextSetpoint", &v) && v > 0)
                toon_state.next_setpoint = v / 100.0f;
            /* CH pressure, if this firmware publishes it in the dataset (a
             * live source for the age-out). Not seen yet: queries are not
             * answered with a value and no notifies arrive on a Toon 2. */
            if ((elem_text_float(xml, "boilerChPressure", &v) ||
                 elem_text_float(xml, "BoilerChPressure", &v) ||
                 elem_text_float(xml, "chPressure", &v)) && v > 0.05f)
                set_water_pressure(v, 2);   /* dataset */
            /* Once per run: what the dataset holds, to find a live pressure
             * source on real boilers (#pressure age-out). */
            static int ds_logged = 0;
            if (!ds_logged) {
                ds_logged = 1;
                fprintf(stderr, "[bxt] thermostatInfo dataset: %.1500s\n", xml);
            }
            /* nextTime not here: an epoch in a float loses ~2 min; the
             * HTTP poll reads it exactly. */
        }
        /* Could be a response to our SetSetpoint — extract setpoint from response */
        if (!settings.client_mode && (strstr(xml, "ManualSetpoint") || strstr(xml, "SetSetpoint") || strstr(xml, "Setpoint"))) {
            float v;
            if (elem_text_float(xml, "currentSetpoint", &v) || elem_text_float(xml, "CurrentSetpoint", &v)) {
                setpoint_report(v / 100.0f);
                toon_state.msg_count++;
                fprintf(stderr, "[bxt] action response setpoint=%.2f\n", v / 100.0f);
            }
        }
        /* GetTempOffset response: happ_thermstat's room-temp correction in °C
           (shared with qt-gui). measuredTemp (raw, centi-°C) is not needed:
           indoor_temp already has the offset applied. */
        if (!settings.client_mode && strstr(xml, "GetTempOffsetResponse")) {
            float v;
            if (elem_text_float(xml, "offset", &v) && v >= -20.0f && v <= 20.0f) {
                toon_state.temp_offset = v;
                toon_state.temp_offset_valid = 1;
                fprintf(stderr, "[bxt] temp offset = %+.1f\n", v);
            }
        }
        /* GetChSettings response: the Verwarmingsinstallatie (qt-gui's
           heatingType / maxHeaterTemp / maxHeatingRate). */
        if (!settings.client_mode && strstr(xml, "GetChSettingsResponse")) {
            float t, mt, mr;
            if (elem_text_float(xml, "heatingType", &t) &&
                elem_text_float(xml, "maxHeaterTemp", &mt) &&
                elem_text_float(xml, "maxHeatingRate", &mr)) {
                toon_state.ch_heating_type = (int)t;
                toon_state.ch_max_temp = mt;
                toon_state.ch_max_rate = mr;
                toon_state.ch_inst_valid = 1;
                fprintf(stderr, "[bxt] CH settings: type %d, max %.0f C, %.0f C/h\n", (int)t, mt, mr);
            } else {
                static int chs_log_n = 0;
                if (chs_log_n++ < 2) fprintf(stderr, "[bxt] GetChSettings answer not understood: %.300s\n", xml);
            }
        }
        /* GetBoilerType / SetBoilerType response — both echo the boiler type
           back in an <ot> element (0=OpenTherm, 1=On/Off). Log raw the first
           few times so the verb/serviceid can be confirmed on-device. */
        if (!settings.client_mode && strstr(xml, "BoilerType")) {
            static int bt_log_n = 0;
            if (bt_log_n < 4) { bt_log_n++; fprintf(stderr, "[bxt] BoilerType msg: %.400s\n", xml); }
            float v;
            if (elem_text_float(xml, "ot", &v) || elem_text_float(xml, "boilerType", &v)) {
                toon_state.boiler_type = (int)v;
                fprintf(stderr, "[bxt] boiler_type = %d (%s)\n",
                        toon_state.boiler_type,
                        toon_state.boiler_type == 1 ? "On/Off" : "OpenTherm");
            }
        }
        /* hdrv_zwave GetDevices response — capture the device set for the
         * Z-Wave screen. Match on the device-list markers so we catch it
         * regardless of the exact response verb wrapper. */
        if ((strstr(xml, "GetDevices") || strstr(xml, "supportedCC") ||
             strstr(xml, "nodeIdInfo")) && strstr(xml, "class=\"response\"")) {
            size_t n = strlen(xml);
            if (n >= sizeof(zwave_response_buf)) n = sizeof(zwave_response_buf) - 1;
            memcpy(zwave_response_buf, xml, n);
            zwave_response_buf[n] = 0;
            zwave_response_ready = 1;
            fprintf(stderr, "[bxt] ZWAVE response %zu bytes\n", n);
        }
        /* hcb_netcon wireless responses (wifi_eneco.c). A scan answer has
         * its own slot: the WiFi screen's status request is answered right
         * after a scan and used to overwrite it before it was read, so the
         * screen stayed at "Scannen...". */
        if ((strstr(xml, "WirelessNetwork") || strstr(xml, "GetWireless")) &&
            strstr(xml, "class=\"response\"")) {
            int scan = strstr(xml, "GetWirelessNetworksResponse") != NULL;
            char * dst = scan ? netcon_scan_buf : netcon_response_buf;
            size_t cap = scan ? sizeof netcon_scan_buf : sizeof netcon_response_buf;
            size_t n = strlen(xml);
            if (n >= cap) n = cap - 1;
            memcpy(dst, xml, n);
            dst[n] = 0;
            if (scan) { netcon_scan_ready = 1; fprintf(stderr, "[wifi] scan answer, %zu bytes\n", n); }
            else netcon_response_ready = 1;
        }
        /* ConfigProvider response — capture for schedule / config parser */
        if ((strstr(xml, "GetObjectConfig") || strstr(xml, "GetPackageConfig") ||
             strstr(xml, "SetObjectConfig") || strstr(xml, "ConfigProvider")) &&
            strstr(xml, "class=\"response\"")) {
            size_t n = strlen(xml);
            if (n >= sizeof(config_response_buf)) n = sizeof(config_response_buf) - 1;
            memcpy(config_response_buf, xml, n);
            config_response_buf[n] = 0;
            config_response_ready = 1;
            fprintf(stderr, "[bxt] ConfigProvider response %zu bytes\n", n);
        }
    }
    boxtalk_unlock();
}

/* ---- hdrv_zwave (built-in Z-Wave controller) plumbing ---- */
volatile int zwave_response_ready = 0;
char         zwave_response_buf[16384];

/* Build + send a hdrv_zwave action on serviceId specific1. `verb` is the
 * U-element name; `inner` is the (already-escaped) child-element payload. */
static int zwave_action(const char * verb, const char * inner, const char * tag) {
    char xml[1024];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"%d-%s\">"
        "<u:%s xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">%s</u:%s></action>",
        OUR_UUID, ZWAVE_UUID, getpid(), tag, verb, inner ? inner : "", verb);
    return send_msg(xml);
}

/* Request the full Z-Wave device set. Response captured in zwave_response_buf
 * (poll zwave_response_ready, clear by writing 0). */
int boxtalk_zwave_get_devices(void) {
    zwave_response_ready = 0;
    return zwave_action("GetDevices", NULL, "zwd");
}

/* Network heal — routing/neighbour update for all nodes. */
int boxtalk_zwave_heal(void) {
    return zwave_action("NodeNeighborUpdate", "<timeout>300</timeout>", "zwh");
}

/* ---- hcb_netcon (WiFi / network manager) plumbing ---- */
volatile int netcon_response_ready = 0;
char         netcon_response_buf[16384];
volatile int netcon_scan_ready = 0;
char         netcon_scan_buf[16384];

static int netcon_action(const char * verb, const char * inner, const char * tag) {
    char xml[1024];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:NetworkInformation\" requestid=\"%d-%s\">"
        "<u:%s xmlns:u=\"urn:hcb-hae-com:service:NetworkInformation:1\">%s</u:%s></action>",
        OUR_UUID, NETCON_UUID, getpid(), tag, verb, inner ? inner : "", verb);
    return send_msg(xml);
}

/* Current wireless connection info (read-only — no scan). */
int boxtalk_wifi_get_status(void) {
    netcon_response_ready = 0;
    return netcon_action("GetWirelessNetworkInformation", NULL, "wfi");
}

/* Trigger a scan + return the visible networks. NOTE: briefly disrupts the
 * wireless interface (hcb_netcon re-inits to scan). */
int boxtalk_wifi_scan(void) {
    netcon_scan_ready = 0;
    return netcon_action("GetWirelessNetworks", NULL, "wfs");
}

/* SetWirelessNetworkInformation with the caller's arguments (already XML,
 * built and escaped by wifi_eneco.c). */
int boxtalk_wifi_set(const char * args) {
    return netcon_action("SetWirelessNetworkInformation", args, "wfc");
}

/* Disconnect / clear the current wireless config (hcb_netcon ResetWirelessNetwork).
 * NOTE: on a WiFi-only Toon this drops it off the network until reconnected. */
int boxtalk_wifi_disconnect(void) {
    return netcon_action("ResetWirelessNetwork", NULL, "wfx");
}

/* Switch a binary device on (1) / off (0).
 * Source of truth: stock firmware QML (ControlPanelItem.qml, PlugScheduleApp.qml):
 *   bxtFactory.newBxtMessage(ACTION_INVOKE, DevUUID, "SwitchPower", "SetTarget")
 *   with argument <NewTargetValue>1</NewTargetValue> (or 0).
 * Sent twice as recommended by stock plugSchedule for Z-Wave mesh reliability.
 * Also invokes basicCommand on the controller via BoxTalk and local HTTP fallback. */
int boxtalk_zwave_basic_set(const char * uuid, int node_id, int state) {
    if (!uuid || !uuid[0]) return -1;
    char xml[1024];

    /* 1. Primary native path: BoxTalk SwitchPower:SetTarget to device UUID */
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:SwitchPower1\" requestid=\"%d-sp1\">"
        "<u:SetTarget xmlns:u=\"urn:hcb-hae-com:service:SwitchPower:1\">"
        "<NewTargetValue>%d</NewTargetValue></u:SetTarget></action>",
        OUR_UUID, uuid, getpid(), state ? 1 : 0);
    send_msg(xml);
    send_msg(xml); /* repeat once as stock plug schedule does */

    /* 2. Alternate serviceid form without trailing 1 */
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:SwitchPower\" requestid=\"%d-sp2\">"
        "<u:SetTarget xmlns:u=\"urn:hcb-hae-com:service:SwitchPower:1\">"
        "<NewTargetValue>%d</NewTargetValue></u:SetTarget></action>",
        OUR_UUID, uuid, getpid(), state ? 1 : 0);
    send_msg(xml);

    /* 3. Controller basicCommand via BoxTalk to hdrv_zwave */
    char inner[256];
    snprintf(inner, sizeof inner,
        "<nodeID>%d</nodeID><uuid>%s</uuid><state>%d</state><value>%d</value>",
        node_id, uuid, state ? 1 : 0, state ? 255 : 0);
    zwave_action("basicCommand", inner, "zwb");

    /* 4. Local HTTP driver endpoint fallback */
    if (node_id > 0) {
        char url[128];
        char resp[256];
        snprintf(url, sizeof url, "hdrv_zwave?action=basicCommand&nodeID=%d&state=%d",
                 node_id, state ? 1 : 0);
        stats_http_get(url, resp, sizeof resp);
    }

    return 0;
}

/* Rename a device. name must be pre-sanitised (no XML metacharacters). */
int boxtalk_zwave_set_name(const char * uuid, const char * name) {
    char inner[320];
    snprintf(inner, sizeof inner, "<uuid>%s</uuid><deviceName>%s</deviceName><name>%s</name>", uuid, name, name);
    int rc = zwave_action("SetDeviceName", inner, "zwn");
    /* The stock UI (ControlPanelApp.qml) renames by sending SetDeviceName
     * with <Name> to the device's OWN uuid; send that form too so the name
     * lands in the Toon (getDevices.json / stock UI), not only in FreeToon. */
    char xml[768];
    snprintf(xml, sizeof xml,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\" requestid=\"%d-zwn2\">"
        "<u:SetDeviceName xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "<Name>%s</Name></u:SetDeviceName></action>",
        OUR_UUID, uuid, getpid(), name);
    send_msg(xml);
    return rc;
}

int boxtalk_send_raw_xml(const char * xml) {
    if (!xml || sock_fd < 0) return -1;
    return send_msg(xml);
}

/* Subscribe to an arbitrary BoxTalk service. Used by tile_slots_init() so
 * each marketplace integration's serviceId reaches handle_notify(). Safe to
 * call before connect — early calls just no-op (sock_fd<0); tile_slots_init
 * is called again after connect to flush. */
int boxtalk_subscribe_service(const char * service_id) {
    if (!service_id || !service_id[0]) return -1;
    if (sock_fd < 0) return -1;
    char buf[512];
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" "
        "serviceid=\"%s\"></target></subscribe>",
        OUR_UUID, service_id);
    fprintf(stderr, "[bxt] subscribing to %s\n", service_id);
    return send_msg(buf);
}

/* ---- hcb_config (ConfigProvider) plumbing ---- */
volatile int config_response_ready = 0;
char         config_response_buf[65536];

int boxtalk_set_object_config(const char * config_xml) {
    if (!config_xml || !config_xml[0] || sock_fd < 0) return -1;
    config_response_ready = 0;
    config_response_buf[0] = 0;
    size_t len = strlen(config_xml) + 512;
    char * req = malloc(len);
    if (!req) return -1;
    snprintf(req, len,
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:ConfigProvider\" requestid=\"%d-soc\">"
        "<u:SetObjectConfig xmlns:u=\"urn:hcb-hae-com:service:ConfigProvider:1\">"
        "<Config>%s</Config>"
        "</u:SetObjectConfig></action>",
        OUR_UUID, CONFIG_UUID, getpid(), config_xml);
    int rc = send_msg(req);
    free(req);
    return rc;
}

/* ---- Boiler control type (OpenTherm vs On/Off) ----
 * Reverse-engineered from /qmf/sbin/happ_thermstat (not stripped):
 *   - dispatch table verbs "GetBoilerType" / "SetBoilerType"
 *   - bxt_action_SetBoilerType reads an int action-arg "ot", stores it,
 *     and tail-calls updateBoilerType()
 *   - updateBoilerType: ot==1 takes the On/Off path (clears boiler error,
 *     seeds water pressure), ot==0 stays OpenTherm. It persists the package
 *     config and pokes the OpenTherm gateway — so SetBoilerType is a real
 *     write to the live boiler.
 * serviceid: the dispatch table groups GetBoilerType/SetBoilerType under the
 * "Thermostat" service (svc_index 7, action block at 0x14647c whose service
 * descriptor name string is "Thermostat") — NOT "ThermostatInfo" (queries)
 * and NOT "specific1" (that route returns "Not implemented"). */
int boxtalk_get_boiler_type(void) {
    if (platform_is_retoon()) return 0;          /* ReToon publishes it with the boiler state */
    if (!s_therm_settings_uuid[0]) bt_seed_thermostat_settings_uuid();
    const char * dest = s_therm_settings_uuid[0] ? s_therm_settings_uuid : (g_therm_pub[0] ? g_therm_pub : THERMD_UUID);
    char buf[512];
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Thermostat\" requestid=\"%d-gbt\">"
        "<u:GetBoilerType xmlns:u=\"urn:hcb-hae-com:service:Thermostat:1\">"
        "</u:GetBoilerType></action>",
        OUR_UUID, dest, getpid());
    return send_msg(buf);
}

int boxtalk_set_boiler_type(int type) {
    if (type != 0 && type != 1) return -1;
#ifdef SIM
    toon_state.boiler_type = type;       /* no happ_thermstat in the simulator: the setting is kept here */
    fprintf(stderr, "[bxt] SetBoilerType ot=%d (sim)\n", type);
    return 0;
#endif
    if (!s_therm_settings_uuid[0]) bt_seed_thermostat_settings_uuid();
    const char * dest = s_therm_settings_uuid[0] ? s_therm_settings_uuid : (g_therm_pub[0] ? g_therm_pub : THERMD_UUID);
    char buf[512];
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Thermostat\" requestid=\"%d-sbt\">"
        "<u:SetBoilerType xmlns:u=\"urn:hcb-hae-com:service:Thermostat:1\">"
        "<ot>%d</ot></u:SetBoilerType></action>",
        OUR_UUID, dest, getpid(), type);
    int rc = send_msg(buf);
    fprintf(stderr, "[bxt] SetBoilerType ot=%d rc=%d (dest=%s)\n", type, rc, dest);
    /* Optimistic local update; GetBoilerType refresh confirms. */
    if (rc == 0) toon_state.boiler_type = type;
    boxtalk_get_boiler_type();
    return rc;
}

/* Pre-heating: qt-gui's ThermostatApp.togglePreheating() sends SetPreheating
 * (service "Thermostat") to the discovered happ_thermstat device — the same
 * destination as Get/AdjustTempOffset, i.e. THERMD_UUID. happ_thermstat
 * persists it as maxPreheatTime, which comes back in the thermostatInfo
 * dataset (handle_msg; the getThermostatInfo poll does not carry it), so
 * the switch always shows happ's value and a change made elsewhere (qt-gui,
 * app, web) is never overridden from here. */
/* A client changes the heating settings through a FreeToon master that
 * mirrors them (its state frames carry the *_valid flags only since
 * /api/heating exists); with a stock or older master they are read-only. */
int boxtalk_heating_remote(void) {
    extern int client_link_master_is_freetoon(void);
    return settings.client_mode && client_link_master_is_freetoon() &&
           (toon_state.temp_offset_valid || toon_state.ch_inst_valid);
}
static int heating_via_master(const char * json) {
    extern int client_link_heating_set(const char *);
    if (!boxtalk_heating_remote()) {
        fprintf(stderr, "[bxt] heating setting ignored: the master does not take it (%s)\n", json);
        return -1;
    }
    return client_link_heating_set(json);
}

int boxtalk_set_preheating(int enable) {
    enable = enable ? 1 : 0;
    if (settings.client_mode) {
        char j[24];
        snprintf(j, sizeof j, "{\"preheat\":%d}", enable);
        int rc = heating_via_master(j);
        if (rc == 0) toon_state.preheating_enabled = enable;
        return rc;
    }
#ifdef SIM
    toon_state.preheating_enabled = enable;
    fprintf(stderr, "[bxt] SetPreheating enable=%d (sim)\n", enable);
    return 0;
#endif
    char buf[512];
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Thermostat\" requestid=\"%d-sph\">"
        "<u:SetPreheating xmlns:u=\"urn:hcb-hae-com:service:Thermostat:1\">"
        "<enable>%d</enable></u:SetPreheating></action>",
        OUR_UUID, THERMD_UUID, getpid(), enable);
    int rc = send_msg(buf);
    fprintf(stderr, "[bxt] SetPreheating enable=%d rc=%d\n", enable, rc);
    /* Optimistic until the thermostatInfo dataset confirms (or corrects) maxPreheatTime. */
    if (rc == 0) toon_state.preheating_enabled = enable;
    return rc;
}

int boxtalk_preheat_shown(void) {
    return toon_state.preheating_active && toon_state.program_state != PROG_MANUAL;
}

float boxtalk_preheat_target(void) {
    return toon_state.next_setpoint > 0 ? toon_state.next_setpoint : toon_state.setpoint;
}

int boxtalk_preheat_minutes(void) {
    if (toon_state.next_time <= 0) return -1;
    long diff = ((long)toon_state.next_time - (long)time(NULL)) / 60;
    int m = (int)(((diff + 2) / 5) * 5);          /* nearest 5-minute block */
    return m < 5 ? 5 : m;
}

void boxtalk_preheat_eta(char * buf, int len) {
    int m = boxtalk_preheat_minutes();
    if (m < 0)            snprintf(buf, len, "%s", "");
    else if (m < 60)      snprintf(buf, len, " %s %d min", tr("over", "in"), m);
    else if (m % 60 == 0) snprintf(buf, len, " %s %d %s", tr("over", "in"), m / 60, tr("uur", "h"));
    else                  snprintf(buf, len, " %s %d%s%02d", tr("over", "in"), m / 60, tr("u", "h"), m % 60);
}

/* ---- Room-temperature correction (shared with qt-gui) ----
 * Same calls as qt-gui's ThermostatSettingsApp.qml: service "Thermostat" on
 * happ_thermstat, GetTempOffset -> <offset>-1.0</offset><measuredTemp>2265
 * </measuredTemp>, AdjustTempOffset(<offset>) sets the absolute offset. */
int boxtalk_get_temp_offset(void) {
    if (platform_is_retoon()) return 0;          /* ReToon publishes it in retoon/climate */
#ifdef SIM
    toon_state.temp_offset_valid = 1;            /* the simulator keeps the value itself */
    return 0;
#endif
    char buf[512];
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Thermostat\" requestid=\"%d-gto\">"
        "<u:GetTempOffset xmlns:u=\"urn:hcb-hae-com:service:Thermostat:1\">"
        "</u:GetTempOffset></action>",
        OUR_UUID, THERMD_UUID, getpid());
    return send_msg(buf);
}

int boxtalk_set_temp_offset(float deg) {
    if (deg < -6.0f) deg = -6.0f;
    if (deg >  6.0f) deg =  6.0f;
    /* Snap to 0.1 so "-0.0" can't happen and the value matches what
     * happ_thermstat persists (%0.1f). */
    int tenths = (int)(deg * 10.0f + (deg < 0 ? -0.5f : 0.5f));
    char val[16];
    snprintf(val, sizeof val, "%s%d.%d", tenths < 0 ? "-" : "", abs(tenths) / 10, abs(tenths) % 10);
    if (settings.client_mode) {
        char j[32];
        snprintf(j, sizeof j, "{\"offset\":%s}", val);
        int rc = heating_via_master(j);
        if (rc == 0) toon_state.temp_offset = tenths / 10.0f;
        return rc;
    }
#ifdef SIM
    toon_state.indoor_temp += tenths / 10.0f - toon_state.temp_offset;   /* the sensor value carries the correction, as on a Toon */
    toon_state.temp_offset = tenths / 10.0f;
    toon_state.temp_offset_valid = 1;
    fprintf(stderr, "[bxt] AdjustTempOffset offset=%s (sim)\n", val);
    return 0;
#endif
    char buf[512];
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Thermostat\" requestid=\"%d-ato\">"
        "<u:AdjustTempOffset xmlns:u=\"urn:hcb-hae-com:service:Thermostat:1\">"
        "<offset>%s</offset></u:AdjustTempOffset></action>",
        OUR_UUID, THERMD_UUID, getpid(), val);
    int rc = send_msg(buf);
    fprintf(stderr, "[bxt] AdjustTempOffset offset=%s rc=%d\n", val, rc);
    if (rc == 0) { toon_state.temp_offset = tenths / 10.0f; toon_state.temp_offset_valid = 1; }
    boxtalk_get_temp_offset();   /* no response to Adjust: read it back */
    return rc;
}

/* ---- Verwarmingsinstallatie (shared with qt-gui) ----
 * qt-gui ThermostatSettingsApp.qml: GetChSettings -> GetChSettingsResponse
 * with heatingType / maxHeaterTemp / maxHeatingRate / heaterFuelType;
 * SetChSettings(heatingType, maxHeaterTemp, maxHeatingRate). Its screen
 * offers Standaard (type 3, 90°, 3°/h) and Handmatig (type 0, 6..90°,
 * 1..8°/h). happ_thermstat persists them in config_happ_thermstat.xml. */
int boxtalk_get_ch_settings(void) {
    if (settings.client_mode) return -1;   /* a client gets the master's in the state frames */
#ifdef SIM
    if (!toon_state.ch_inst_valid) {
        toon_state.ch_heating_type = CH_INST_STANDARD;
        toon_state.ch_max_temp = 90.0f;
        toon_state.ch_max_rate = 3.0f;
        toon_state.ch_inst_valid = 1;
    }
    return 0;
#endif
    if (settings.client_mode) return -1;
    char buf[512];
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Thermostat\" requestid=\"%d-gch\">"
        "<u:GetChSettings xmlns:u=\"urn:hcb-hae-com:service:Thermostat:1\">"
        "</u:GetChSettings></action>",
        OUR_UUID, THERMD_UUID, getpid());
    return send_msg(buf);
}

int boxtalk_set_ch_settings(int type, int max_temp, int max_rate) {
    if (type != CH_INST_STANDARD && type != CH_INST_MANUAL) return -1;
    if (type == CH_INST_STANDARD) { max_temp = 90; max_rate = 3; }   /* as qt-gui's "Standaard" */
    if (max_temp < 6)  max_temp = 6;
    if (max_temp > 90) max_temp = 90;
    if (max_rate < 1)  max_rate = 1;
    if (max_rate > 8)  max_rate = 8;
    if (settings.client_mode) {      /* first, so a client sim sends it too */
        char j[64];
        snprintf(j, sizeof j, "{\"ch_type\":%d,\"ch_max\":%d,\"ch_rate\":%d}", type, max_temp, max_rate);
        int rc = heating_via_master(j);
        if (rc == 0) {
            toon_state.ch_heating_type = type;
            toon_state.ch_max_temp = (float)max_temp;
            toon_state.ch_max_rate = (float)max_rate;
        }
        return rc;
    }
#ifdef SIM
    toon_state.ch_heating_type = type;
    toon_state.ch_max_temp = (float)max_temp;
    toon_state.ch_max_rate = (float)max_rate;
    toon_state.ch_inst_valid = 1;
    fprintf(stderr, "[bxt] SetChSettings type=%d max=%d rate=%d (sim)\n", type, max_temp, max_rate);
    return 0;
#endif
    char buf[640];
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:Thermostat\" requestid=\"%d-sch\">"
        "<u:SetChSettings xmlns:u=\"urn:hcb-hae-com:service:Thermostat:1\">"
        "<heatingType>%d</heatingType><maxHeaterTemp>%d</maxHeaterTemp>"
        "<maxHeatingRate>%d</maxHeatingRate></u:SetChSettings></action>",
        OUR_UUID, THERMD_UUID, getpid(), type, max_temp, max_rate);
    int rc = send_msg(buf);
    fprintf(stderr, "[bxt] SetChSettings type=%d max=%d rate=%d rc=%d\n", type, max_temp, max_rate, rc);
    boxtalk_get_ch_settings();   /* read back what happ_thermstat kept */
    return rc;
}

static int next_req = 1;

static int send_query(const char* destuuid, const char* service, const char* state_var) {
    snprintf(last_query_var, sizeof(last_query_var), "%s", state_var);
    char buf[1024];
    int req = __sync_fetch_and_add(&next_req, 1);
    snprintf(buf, sizeof(buf),
        "<query class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:%s\" requestid=\"%d-%d\">"
        "<u:QueryStateVariable xmlns:u=\"urn:hcb-hae-com:service:%s:1\">"
        "<varName>%s</varName>"
        "<requestId>%d-%d</requestId>"
        "<timeout>30</timeout>"
        "</u:QueryStateVariable></query>",
        OUR_UUID, destuuid, service, getpid(), req, service, state_var, getpid(), req);
    return send_msg(buf);
}

/* A state variable of any device on the bus, e.g. the meter devices
 * hcb_rrd samples. The caller picks the request id the answer will carry and
 * registers it BEFORE this call (a device can answer before send returns);
 * the history store matches it (hist_shadow_on_response). 0 = sent. */
int boxtalk_query_var(const char * dest, const char * service, const char * var,
                      const char * reqid) {
    if (settings.client_mode || !dest || !service || !var || !reqid || !reqid[0]) return -1;
    char buf[1024];
    snprintf(buf, sizeof(buf),
        "<query class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:%s\" requestid=\"%s\">"
        "<u:QueryStateVariable xmlns:u=\"urn:hcb-hae-com:service:%s:1\">"
        "<varName>%s</varName>"
        "<requestId>%s</requestId>"
        "<timeout>30</timeout>"
        "</u:QueryStateVariable></query>",
        OUR_UUID, dest, service, reqid, service, var, reqid);
    return send_msg(buf);
}

/* ---- protocol startup ---- */
static int connect_loop(void) {
    /* Every 2 s for the first minute (stock: hcb_comm comes up at boot),
     * then every 30 s, logging only the first failure and every 20th: when
     * nothing listens on :1337 the log (in RAM) would otherwise grow by a
     * line every 2 s. */
    int fails = 0;
    while (1) {
        sock_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (sock_fd < 0) { sleep(2); continue; }
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET;
        a.sin_port = htons(1337);
        a.sin_addr.s_addr = htonl(0x7f000001);
        if (connect(sock_fd, (struct sockaddr*)&a, sizeof(a)) == 0) {
            fprintf(stderr, "[bxt] connected to 127.0.0.1:1337\n");
            return 0;
        }
        int err = errno;
        close(sock_fd); sock_fd = -1;
        fails++;
        if (fails == 1 || fails % 20 == 0)
            fprintf(stderr, "[bxt] connect failed (errno=%d, attempt %d), retrying...\n", err, fails);
        sleep(fails < 30 ? 2 : 30);
    }
}

static void send_initial_handshake(void) {
    char buf[2048];
    long now = (long)time(NULL);
    int pid = (int)getpid();

    /* discovery ssdp:connect */
    snprintf(buf, sizeof(buf),
        "<discovery nts=\"ssdp:connect\" uuid=\"%s\" type=\"urn:schemas-hcb-hae-com:device:toonui\" version=\"v\" "
        "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" sessionKey=\"%d-%ld\"></discovery>",
        OUR_UUID, pid, now);
    send_msg(buf);

    /* discovery ssdp:alive */
    snprintf(buf, sizeof(buf),
        "<discovery nts=\"ssdp:alive\" uuid=\"%s\" type=\"urn:schemas-hcb-hae-com:device:toonui\" version=\"v\" "
        "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" sessionKey=\"%d-%ld\"></discovery>",
        OUR_UUID, pid, now);
    send_msg(buf);

    /* subscribe to TemperatureSensor */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:TemperatureSensor\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* subscribe to HumiditySensor */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:HumiditySensor\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* subscribe to vocSensor */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:vocSensor\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* subscribe to ThermostatInfo */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:ThermostatInfo\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* subscribe to BoilerInfo so quby_bridge's ControlSetpoint notify (DID 1
     * → "what happ_thermstat is asking the boiler to heat to") reaches us.
     * Without this the burner badge can only show "Heating" with no target. */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:BoilerInfo\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* subscribe to ElectricityFlowMeter — happ_pwrusage publishes the live
     * smart-meter power (the official "meteradapter" energy source). */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:ElectricityFlowMeter\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* Also subscribe to PowerUsage in case happ_pwrusage publishes under PowerUsage */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:PowerUsage\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* Also subscribe to ElectricityQuantityMeter for analog optical pulse meters */
    snprintf(buf, sizeof(buf),
        "<subscribe uuid=\"%s\" destuuid=\"\"><target uuid=\"\" serviceid=\"urn:hcb-hae-com:serviceId:ElectricityQuantityMeter\"></target></subscribe>",
        OUR_UUID);
    send_msg(buf);

    /* Subscribe to happ_thermstat's thermostatInfo dataset. This is how the
     * stock qt-gui gets the calibrated room temperature + humidity (verified
     * by sniffing qt-gui's BoxTalk traffic): happ_thermstat pushes an
     * UpdateDataSet <thermostatInfo><currentTemp>NNNN</currentTemp>
     * <currentHumidity>NN</currentHumidity>... on this subscription. The
     * TemperatureSensor service only carries the uncalibrated ambient sensor
     * (~3°C high), and there's no notify/queryable CurrentTemperature on the
     * thermostat service — so this dataset is the real native source. */
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\">"
        "<u:UpdateDataSetSubscription xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "<updateAction>add</updateAction><dataSet>thermostatInfo</dataSet>"
        "<autoExpire>0</autoExpire><supportsNaN>1</supportsNaN><supportsPartial>0</supportsPartial>"
        "<requestFullSet>1</requestFullSet></u:UpdateDataSetSubscription></action>",
        OUR_UUID, THERMD_UUID);
    send_msg(buf);

    /* happ_pwrusage's powerUsage/gasUsage datasets are NOT subscribed here
     * but on its ssdp:alive (bt_subscribe_pwrusage, from handle_msg) — see
     * there. The hub sends every daemon's ssdp:alive right after our
     * ssdp:connect, so a running happ_pwrusage is covered too. */

    /* Subscribe to happ_usermsg notifications dataset (Inbox). */
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"%s\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\">"
        "<u:UpdateDataSetSubscription xmlns:u=\"urn:hcb-hae-com:service:specific1:1\">"
        "<updateAction>add</updateAction><dataSet>notifications</dataSet>"
        "<autoExpire>0</autoExpire><supportsNaN>1</supportsNaN><supportsPartial>0</supportsPartial>"
        "<requestFullSet>1</requestFullSet></u:UpdateDataSetSubscription></action>",
        OUR_UUID, USERMSG_UUID);
    send_msg(buf);

    /* Active queries to force immediate values (instead of waiting for sensor change) */
    /* reSendAllNotifies — qt-gui sends this at startup to force all daemons to republish */
    snprintf(buf, sizeof(buf),
        "<action class=\"invoke\" uuid=\"%s\" destuuid=\"\" "
        "serviceid=\"urn:hcb-hae-com:serviceId:specific1\">"
        "<u:reSendAllNotifies xmlns:u=\"urn:hcb-hae-com:service:specific1:1\"></u:reSendAllNotifies></action>",
        OUR_UUID);
    send_msg(buf);

    /* Query current setpoint (not emitted as notify) */
    send_query("b822de89-ecbd-4f6f-9fd2-5cac18fc06c4", "ThermostatInfo", "CurrentSetpoint");
    /* Seed tvoc + eco2 from the vocSensor. happ_thermstat only emits
     * vocSensor notifies on CHANGE — and TVOC is typically stable enough
     * that the first notify can take 5+ minutes to arrive. Without a
     * startup query the home tile shows "TVOC --" for that whole window.
     * The query response goes through the same parser path as the notify
     * (handle_query_response → vocSensor branch). */
    send_query("efbb5c4f-7b5e-4aa8-8ab5-6b5ab204ceaa", "vocSensor", "tvoc");
    send_query("efbb5c4f-7b5e-4aa8-8ab5-6b5ab204ceaa", "vocSensor", "eco2");
    /* Query calibrated room temperature — happ_thermstat owns this value;
     * the raw hardware-sensor reading is ~3°C high so we don't use it. */
    send_query(THERMD_UUID, "ThermostatInfo", "CurrentTemperature");
    send_query("b822de89-ecbd-4f6f-9fd2-5cac18fc06c4", "ThermostatInfo", "CurrentTemperature");
    /* Query boiler CH water pressure (notifies are rare; this seeds the value
       and the poll thread re-asks every PRESS_QUERY_S). */
    send_query("b822de89-ecbd-4f6f-9fd2-5cac18fc06c4", "ThermostatInfo", "BoilerChPressure");
    /* (asked a second time) */
    send_query("b822de89-ecbd-4f6f-9fd2-5cac18fc06c4", "ThermostatInfo", "BoilerChPressure");

    /* hdrv_p1 meter-adapter status (also re-done on its ssdp:alive). */
    if (!settings.client_mode) ma_subscribe();
    /* Seed the boiler control type (OpenTherm vs On/Off) for the Settings UI. */
    boxtalk_get_boiler_type();
    /* Seed the room-temp correction (shared with qt-gui) for the Settings UI. */
    boxtalk_get_temp_offset();
    /* ... and the Verwarmingsinstallatie (also mirrored to client Toons). */
    boxtalk_get_ch_settings();
    /* Boiler flow/return temps: asked once now; the poll thread falls back to
     * the hcb_rrd loggers when these queries go unanswered. */
    boxtalk_request_boiler_refresh();

    /* Marketplace integrations — broker drops subscribes across reconnect,
     * so this runs every handshake. tile_slots_init() must already have
     * populated the registry from main.c. */
    tile_slots_subscribe_all();

    /* Pro-actively query WiFi status so hcb_netcon is stimulated on boot */
    boxtalk_wifi_get_status();

    fprintf(stderr, "[bxt] handshake + subscriptions sent\n");
}

void boxtalk_request_setpoint_refresh(void) {
    if (platform_is_retoon()) return;            /* ReToon pushes its state */
    send_query("b822de89-ecbd-4f6f-9fd2-5cac18fc06c4", "ThermostatInfo", "CurrentSetpoint");
}

/* Pull a fresh indoor temperature read directly from happ_thermstat.
   The ThermostatInfo notifies only fire on a state CHANGE
   (and happ_thermstat throttles internally), so the dim screen could
   show a value many minutes old when room temp drifts slowly. The
   periodic poll loop + wake-screen handler call this to force a fresh
   value into toon_state.indoor_temp. */
void boxtalk_request_indoor_refresh(void) {
    if (platform_is_retoon()) return;
    if (g_therm_pub[0])
        send_query(g_therm_pub, "ThermostatInfo", "CurrentTemperature");
    send_query(THERMD_UUID, "ThermostatInfo", "CurrentTemperature");
    send_query(THERMSTAT_UUID, "ThermostatInfo", "CurrentTemperature");
}

void boxtalk_request_boiler_refresh(void) {
    if (platform_is_retoon()) return;
    /* The boilerDev/BoilerInfo path rejects CurrentBoiler* names. The boiler
       flow/return temps are exposed on happ_thermstat's ThermostatInfo
       service under the plural names seen in the binary. */
    send_query(THERMSTAT_UUID, "ThermostatInfo", "boilerTemps");
    send_query(THERMSTAT_UUID, "ThermostatInfo", "boilerRetTemps");
}

/* happ_thermstat's BoxTalk Set... and Manual... setpoint verbs return
   "Not implemented". The live setpoint path is the HTTP API on
   localhost:10080. We open a raw TCP socket and write a minimal
   HTTP/1.0 GET. No libcurl dependency.
   If out_body != NULL, writes up to out_max-1 bytes of the HTTP body
   (after the blank line) and NUL-terminates. */
static int http_get_local(const char* path, char* out_body, size_t out_max) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(10080);
    a.sin_addr.s_addr = htonl(0x7f000001);
    /* This runs on the 3 s poll thread that also drives the flame icon and
     * setpoint, so a hung hcb_web must not stall it: 2 s per send/recv. */
    struct timeval tv = { 2, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(s, (struct sockaddr*)&a, sizeof(a)) != 0) { close(s); return -1; }
    char req[512];
    int n = snprintf(req, sizeof(req),
        "GET %s HTTP/1.0\r\nHost: localhost\r\nConnection: close\r\n\r\n",
        path);
    if (n < 0 || n >= (int)sizeof(req)) { close(s); return -1; }
    if (send(s, req, n, 0) != n) { close(s); return -1; }

    /* Drain full response. If out_body requested, accumulate up to out_max-1 bytes
       and then locate the body (after \r\n\r\n). A timeout or socket error is a
       failure, not a (truncated) success. */
    char accum[4096];
    size_t acclen = 0;
    int failed = 0;
    while (1) {
        if (acclen >= sizeof(accum) - 1) break;
        ssize_t k = recv(s, accum + acclen, sizeof(accum) - 1 - acclen, 0);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) { failed = 1; break; }
        if (k == 0) break;
        acclen += (size_t)k;
    }
    accum[acclen] = 0;
    close(s);
    if (failed) return -1;

    if (out_body && out_max > 0) {
        const char* body = strstr(accum, "\r\n\r\n");
        if (body) body += 4; else body = accum;
        size_t blen = strlen(body);
        if (blen >= out_max) blen = out_max - 1;
        memcpy(out_body, body, blen);
        out_body[blen] = 0;
    }
    return 0;
}

static int http_get_thermstat_full(const char* path_with_query, char* out_body, size_t out_max) {
    char path[512];
    snprintf(path, sizeof(path), "/happ_thermstat?%s", path_with_query);
    return http_get_local(path, out_body, out_max);
}

/* Most recent sample of an hcb_rrd logger, e.g. thermstat_boilerTemp.
   Response shape: { "1794149040": 23.15}. Same source the stock
   boilerstatus app reads. Returns 0 and fills *out on success, -1 on a
   transient failure, RRD_NO_LOGGER if this Toon has no such logger (Toon 1
   firmware doesn't define the boiler temp loggers).
   The key is the sample's bucket time. On a Toon with a live boiler it is
   the current (still running) minute, so it can be slightly in the future;
   when the boiler link is down the logger stops and the last sample ages.
   Samples older than RRD_MAX_AGE are refused so a dead link isn't shown as
   a live temperature. A wall clock that isn't set yet (before NTP, years
   behind) makes every sample look "future" and is not treated as stale. */
#define RRD_NO_LOGGER (-2)
#define RRD_MAX_AGE   (15 * 60)
static int rrd_last_value(const char* logger, float* out) {
    double v;
    long ts;
    int rc = hist_last(logger, "30days", &v, &ts, HIST_LOCAL | HIST_QUICK);   /* hist.h */
    if (rc == HIST_ENOSERIES) return RRD_NO_LOGGER;
    if (rc != 0 || isnan(v)) return -1;
    if (ts > 0 && (long)time(NULL) - ts > RRD_MAX_AGE) return -1;
    *out = (float)v;
    return 0;
}

static int http_get_thermstat(const char* path_with_query) {
    return http_get_thermstat_full(path_with_query, NULL, 0);
}

/* Tiny JSON value parser: finds "key": NNN or "key":"NNN" and returns atoi. */
static int parse_json_int(const char* json, const char* key, int dflt) {
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\":", key);
    const char* p = strstr(json, needle);
    if (!p) return dflt;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '\"') p++;
    return atoi(p);
}


/* ---- Diagnostic probe (Toon 1 RE) ----
 * The Toon 1 BoxTalk hub (hcb_comm) answers only known clients, so outside
 * probes over nc/ssh get nothing. For investigation: if /tmp/toonui_bxt_probe
 * exists, each line is sent as one BoxTalk message ("@ME@" -> our uuid,
 * "@HOST@" -> the device base, e.g. "eneco-001-125338"), the file is removed,
 * and for 60 s every response whose requestid contains "probe" is logged in
 * full ("[probe] ..."). No file, no effect. */
static volatile time_t g_probe_until = 0;

static void bxt_probe_tick(void) {
    const char * path = "/tmp/toonui_bxt_probe";
    FILE * f = fopen(path, "r");
    if (!f) return;
    static char line[2048], out[2304];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] != '<') continue;
        size_t o = 0;
        for (const char * s = line; *s && o + 100 < sizeof out; ) {
            if (!strncmp(s, "@ME@", 4))   { o += (size_t)snprintf(out + o, sizeof out - o, "%s", OUR_UUID); s += 4; }
            else if (!strncmp(s, "@HOST@", 6)) { o += (size_t)snprintf(out + o, sizeof out - o, "%s", dev_base); s += 6; }
            else out[o++] = *s++;
        }
        out[o] = 0;
        send_msg(out);
        n++;
    }
    fclose(f);
    unlink(path);
    g_probe_until = time(NULL) + 60;
    fprintf(stderr, "[probe] sent %d message(s)\n", n);
}

static void* http_poll_thread(void* arg) {
    (void)arg;
    char body[2048];
    while (1) {
        if (http_get_thermstat_full("action=getThermostatInfo", body, sizeof(body)) == 0) {
            toon_state.program_state = parse_json_int(body, "programState", toon_state.program_state);
            toon_state.active_state  = parse_json_int(body, "activeState",  toon_state.active_state);
            /* Also refresh indoor temp from canonical HTTP view — prevents initial
             * "--.-°C" or "..." delay after boot when waiting for BoxTalk change-notifies. */
            int ct = parse_json_int(body, "currentTemp", 0);
            if (ct <= 0) ct = parse_json_int(body, "currentDisplayTemp", 0);
            if (ct > 0) {
                toon_state.indoor_temp = (ct > 80) ? ct / 100.0f : (float)ct;
                toon_state.msg_count++;
            }
            int hum = parse_json_int(body, "currentHumidity", 0);
            if (hum > 0) sensors_humidity((float)hum, "happ_thermstat (HTTP)");
            /* Also refresh setpoint from the canonical HTTP view in case a
               concurrent client changed it (cloud, web). Value is centi-°C. */
            int sp = parse_json_int(body, "currentSetpoint", 0);
            if (sp > 0) setpoint_report(sp / 100.0f);
            /* OpenTherm health for the Heating settings modal. */
            toon_state.modulation_level = parse_json_int(body, "currentModulationLevel", toon_state.modulation_level);
            toon_state.ot_comm_error    = parse_json_int(body, "otCommError", toon_state.ot_comm_error);
            /* Burner state: needed for home/dim flame + faucet icons. The
             * BoxTalk notifies don't deliver this reliably — quby_bridge
             * publishes burnerInfo on ThermostatInfo from a HappBoiler-
             * registered UUID and HCB silently drops cross-service
             * notifies; happ_thermstat doesn't publish it as a notify
             * either. This HTTP poll and the thermostatInfo dataset
             * (handle_msg) are its sources. */
            int bi = parse_json_int(body, "burnerInfo", -2);
            if (bi >= 0) {
                update_burner_state(bi);
            }
            /* The next block, which the pre-heat status text targets.
             * maxPreheatTime is NOT in this JSON on current firmware (it comes
             * from the thermostatInfo dataset, see handle_msg); parsed here
             * only in case a firmware does add it. */
            int mpt = parse_json_int(body, "maxPreheatTime", -1);
            if (mpt >= 0) {
                toon_state.max_preheat_time = mpt;
                toon_state.preheating_enabled = (mpt > 0) ? 1 : 0;
            }
            int nsp = parse_json_int(body, "nextSetpoint", -1);
            if (nsp >= 0) toon_state.next_setpoint = nsp / 100.0f;
            int nt = parse_json_int(body, "nextTime", -1);
            if (nt >= 0) toon_state.next_time = nt;
            /* Stooklijn target — same reasoning as burnerInfo. */
            int chsp = parse_json_int(body, "currentInternalBoilerSetpoint", -1);
            if (chsp >= 0) toon_state.ch_setpoint = (float)chsp;
        }
        /* CH water pressure: re-query happ_thermstat (the live source), and
         * age the value out when nothing live has confirmed it for
         * PRESS_MAX_AGE (see set_water_pressure). */
        {
            time_t now = time(NULL);
            static time_t last_q = 0;
            if (now - last_q >= PRESS_QUERY_S) {
                last_q = now;
                send_query(g_therm_pub[0] ? g_therm_pub : THERMSTAT_UUID, "ThermostatInfo", "BoilerChPressure");
            }
            /* Age out when the live source stopped, or — for the hcb_rrd seed —
             * when happ_thermstat demonstrably answers our queries (on a Toon 2
             * with a pressure-reporting OpenTherm boiler the BoilerChPressure
             * answer carries the value every 10 min) yet never gave a pressure
             * in PRESS_MAX_AGE: then the boiler doesn't report it and the log
             * value is a leftover (e.g. from a previous boiler). Toons whose
             * happ never answers keep the hcb_rrd value. */
            int seed_stale = !g_press_live_at && g_press_seed_at &&
                             g_thermstat_answers >= 3 && now - g_press_seed_at > PRESS_MAX_AGE;
            int live_stale = g_press_live_at && now - g_press_live_at > PRESS_MAX_AGE;
            if (toon_state.water_pressure > 0.05f && (seed_stale || live_stale)) {
                time_t ref = live_stale ? g_press_live_at : g_press_seed_at;
                fprintf(stderr, "[bxt] CH pressure %.2f bar not confirmed for %ld h (%s) - now unknown\n",
                        toon_state.water_pressure, (long)((now - ref) / 3600),
                        live_stale ? "live source stopped" : "boiler gives no pressure, only the hcb_rrd log had it");
                toon_state.water_pressure = 0.0f;
                g_press_live_at = g_press_seed_at = 0;
                g_press_expired = 1;
            }
        }
        /* Seed from hcb_rrd (logger thermstat_boilerChPressure) until a live
         * reading arrives; never after one (its week-long bins would overwrite
         * the live value) or after an age-out (it would bring the stale value
         * back). */
        static int press_poll_cnt = 0;
        if (!g_press_live_at && !g_press_expired &&
            (++press_poll_cnt >= 5 || toon_state.water_pressure <= 0.05f)) {
            press_poll_cnt = 0;
            double bpd;
            if (hist_last("thermstat_boilerChPressure", "30days", &bpd, NULL, HIST_LOCAL | HIST_QUICK) == 0 && !isnan(bpd)) {
                float bp = (float)bpd;
                if (bp > 0.05f && set_water_pressure_raw(bp)) {   /* a seed, not live */
                    if (!g_press_seed_at) g_press_seed_at = time(NULL);
                }
            }
        }

        /* Boiler flow/return temps. The BoxTalk boilerTemps/boilerRetTemps
         * queries are only sent at handshake and from the adapters test
         * button, and on some Toons are never answered -> 0.0 forever.
         * hcb_rrd logs both (current minute while the boiler link is up),
         * so read them from there like the stock boilerstatus app does:
         * every ~60 s, or every ~15 s while a value is still missing.
         * Toons whose firmware has no such logger (Toon 1) stop asking. */
        static int boiler_poll_cnt = 0;
        static int boiler_rrd_absent = 0;
        int boiler_missing = toon_state.boiler_out_temp <= 0.0f ||
                             toon_state.boiler_in_temp  <= 0.0f;
        if (!boiler_rrd_absent && ++boiler_poll_cnt >= (boiler_missing ? 5 : 20)) {
            boiler_poll_cnt = 0;
            float f;
            int rf = rrd_last_value("thermstat_boilerTemp", &f);
            if (rf == 0 && f > 0.0f && f < 110.0f)
                toon_state.boiler_out_temp = f;     /* flow / aanvoer */
            int rr = rrd_last_value("thermstat_boilerRetTemp", &f);
            if (rr == 0 && f > 0.0f && f < 110.0f)
                toon_state.boiler_in_temp = f;      /* return / retour */
            if (rf == RRD_NO_LOGGER && rr == RRD_NO_LOGGER) {
                boiler_rrd_absent = 1;
                fprintf(stderr, "[bxt] no hcb_rrd boiler temp loggers on this Toon; rrd fallback off\n");
            }
        }

        /* 3 s — used to be 15 s, but that was the source of "the flame icon
         * lights up half a minute after the boiler kicks in" complaints.
         * burner_on / dhw_on / active_state / setpoint all ride this poll;
         * happ_thermstat is the local loopback so the cost is negligible. */
        canonical_state_notify(CSTATE_EVT_THERMOSTAT | CSTATE_EVT_BOILER);
        bxt_probe_tick();
        sleep(3);
    }
    return NULL;
}

#ifdef SIM
static int sim_preset_temps[4] = { 2050, 1950, 1500, 1700 };
#endif

int boxtalk_set_setpoint(float temp) {
    int centi = (int)(temp * 100.0f + 0.5f);
    if (centi < 500)  centi = 500;   /* 5°C floor */
    if (centi > 3000) centi = 3000;  /* 30°C cap  */
#ifdef SIM
    /* the sim fakes the thermostat, except as a client (SIM_CLIENT_LINK /
     * clientlink): then the master's, as on a Toon */
    if (!settings.client_mode) {
        toon_state.setpoint = centi / 100.0f;
        if (toon_state.program_state == PROG_MANUAL) {
            int match = -1;
            for (int p = 0; p < 4; p++) {
                if (sim_preset_temps[p] == centi) { match = p; break; }
            }
            toon_state.active_state = match;
        }
        toon_state.msg_count++;
        extern void canonical_state_notify(uint32_t);
        canonical_state_notify(CSTATE_EVT_THERMOSTAT);
        return 0;
    }
#endif
#ifdef WASM_BUILD
    /* WASM client: same /api/setpoint endpoint the slave bridge already
     * has, just routed through the JS fetch shim (wasm_push_event) instead
     * of popen("curl"). Optimistically update local toon_state so the UI
     * reacts instantly; the next SSE frame will overwrite with the truth. */
    extern void wasm_push_event(const char *, const char *);
    char body[48];
    snprintf(body, sizeof body, "{\"value\":\"%.2f\"}", (double)(centi/100.0f));
    wasm_push_event("/api/setpoint", body);
    setpoint_own(centi / 100.0f);
    return 0;
#endif
    if (settings.client_mode) {      /* slave: hand the write to the master */
        int rc = client_link_setpoint(centi / 100.0f);
        if (rc == 0) setpoint_own(centi / 100.0f);
        return rc;
    }
    char q[64];
    snprintf(q, sizeof(q), "action=roomSetpoint&Setpoint=%d", centi);
    int rc = http_get_thermstat(q);
    fprintf(stderr, "[bxt] HTTP roomSetpoint=%d rc=%d\n", centi, rc);
    /* optimistic local update so UI feels instant; BoxTalk query will confirm */
    if (rc == 0) setpoint_own(centi / 100.0f);
    boxtalk_request_setpoint_refresh();
    return rc;
}

/* Per-preset temperatures. Each scheme state (0=Comfort, 1=Home, 2=Sleep,
 * 3=Away) has a stored room-setpoint in happ_thermstat — that's what the
 * schedule daemon snaps to when it transitions. Returns centi-°C
 * (1850 = 18.50 °C) or -1 on error / unknown response. */
/* A client reads its master's four values through the master's :10081 API
 * (#121 step 9: also a master on ReToon); one request serves the four calls
 * a settings screen makes in a row. */
static volatile time_t g_mp_at;              /* 0 = read again */
static int master_presets(int state) {
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;     /* preset_temps' worker and the web server */
    static int cache[4];
    time_t now = time(NULL);
    pthread_mutex_lock(&mtx);
    int v = -2;
    if (g_mp_at && now - g_mp_at <= 2) v = cache[state];
    else if (client_link_presets_get(cache) == 0) { g_mp_at = now; v = cache[state]; }
    else g_mp_at = 0;
    pthread_mutex_unlock(&mtx);
    return v;
}

int boxtalk_get_state_value(int state) {
    if (state < 0 || state > 3) return -1;
    if (settings.client_mode) {               /* the master's, whatever this Toon runs */
        int v = master_presets(state);
        if (v != -2) return v;
        /* not a FreeToon master with /api/presets: its happ_thermstat below */
    } else if (platform_is_retoon()) {
        return retoon_preset_centi(state);    /* from ReToon's thermostat.json */
    }
#ifdef SIM
    if (!settings.client_mode) return sim_preset_temps[state];
#endif
    char body[256];
    char q[64];
    snprintf(q, sizeof(q), "action=getStateValue&stateId=%d", state);
    if (settings.client_mode) {
        char url[256];
        snprintf(url, sizeof url, "http://%s:10080/happ_thermstat?%s", settings.master_host, q);
        extern int http_fetch_to(const char *, char *, size_t, int);
        if (http_fetch_to(url, body, sizeof body, 3) != 0) return -1;
    } else {
        if (http_get_thermstat_full(q, body, sizeof(body)) != 0) return -1;
    }
    const char * p = strstr(body, "stateValue");
    if (!p) return -1;
    /* skip "stateValue": then optional space + : (handles both ":1850" and ": 1850") */
    p += strlen("stateValue");
    while (*p && (*p == '"' || *p == ':' || *p == ' ')) p++;
    return atoi(p);
}

int boxtalk_set_state_value(int state, int centi) {
    if (state < 0 || state > 3) return -1;
    if (centi < 500)  centi = 500;
    if (centi > 3000) centi = 3000;
#ifdef WASM_BUILD
    {   /* the browser: through the Toon that serves the page */
        extern void wasm_push_event(const char *, const char *);
        char j[64];
        snprintf(j, sizeof j, "{\"state\":%d,\"centi\":%d}", state, centi);
        wasm_push_event("/api/presets", j);
        return 0;
    }
#endif
    if (settings.client_mode) {
        g_mp_at = 0;
        if (client_link_preset_set(state, centi) == 0)
            return 0;                         /* a FreeToon master took it (:10081) */
    }
#ifdef SIM
    if (!settings.client_mode) { sim_preset_temps[state] = centi; return 0; }
#endif
    char q[80];
    snprintf(q, sizeof(q),
             "action=updateStateValue&stateId=%d&newValue=%d", state, centi);
    int rc;
    if (settings.client_mode) {
        char url[256], body[256];
        snprintf(url, sizeof url, "http://%s:10080/happ_thermstat?%s", settings.master_host, q);
        extern int http_fetch_to(const char *, char *, size_t, int);
        rc = http_fetch_to(url, body, sizeof body, 3);
    } else {
        rc = http_get_thermstat(q);
    }
    fprintf(stderr, "[bxt] updateStateValue state=%d val=%d rc=%d\n",
            state, centi, rc);
    return rc;
}

/* happ_thermstat scheme MODES — the `state=` parameter of changeSchemeState.
 * Reverse-engineered from Eneco's own stock UI (/qmf/www/mobile/javascript/
 * mobile.js, setProgramState/changeSchemeState). This is the scheme MODE, NOT
 * the comfort preset: changeSchemeState takes BOTH `state=<mode>` AND
 * `temperatureState=<preset 0..3>`. Verified live on a Toon 2: only with both
 * params does the preset's setpoint actually apply (Comfort 1950 / Home 1850 /
 * Sleep 1750 / Away 1600). The old code sent only `state=<presetIndex>`, which
 * jammed the preset into the mode field — so presets 2/3 silently no-op'd and
 * the setpoint never followed. PROG_* are defined in boxtalk.h. */

int boxtalk_set_program(int preset) {
    if (preset < 0 || preset > 3) return -1;   /* preset = comfort level 0..3 */
    setpoint_follow();
    int mode;
#ifdef SIM
    /* the sim fakes the thermostat, except as a client (SIM_CLIENT_LINK /
     * clientlink): then the master's, as on a Toon */
    if (!settings.client_mode) {
        if      (toon_state.program_state == PROG_LOCKEDBASE) mode = PROG_TEMPOVERRIDE;
        else if (toon_state.program_state == PROG_MANUAL)     mode = PROG_TEMPOVERRIDE;
        else if (toon_state.active_state  == preset)          mode = PROG_LOCKEDBASE;
        else                                                  mode = PROG_TEMPOVERRIDE;
        toon_state.active_state  = preset;
        toon_state.program_state = mode;
        toon_state.setpoint      = sim_preset_temps[preset] / 100.0f;
        toon_state.msg_count++;
        extern void canonical_state_notify(uint32_t);
        canonical_state_notify(CSTATE_EVT_THERMOSTAT | CSTATE_EVT_BOILER);
        return 0;
    }
#endif
#ifdef WASM_BUILD
    /* WASM client: POST the preset to the master, which runs the mode logic. */
    extern void wasm_push_event(const char *, const char *);
    char body[24];
    snprintf(body, sizeof body, "{\"state\":%d}", preset);
    wasm_push_event("/api/program", body);
    toon_state.active_state = preset;   /* activeState = the live comfort preset */
    return 0;
#endif
    if (settings.client_mode) {      /* slave: hand the preset to the master */
        int rc = client_link_program(preset);
        if (rc == 0) toon_state.active_state = preset;
        return rc;
    }
    /* Tapping a preset from MANUAL resumes Program mode (TEMPOVERRIDE):
     *   if  programState == LOCKEDBASE -> TEMPOVERRIDE   (a new choice unlocks)
     *   elif programState == MANUAL    -> TEMPOVERRIDE   (activate schedule override)
     *   elif activeState  == preset    -> LOCKEDBASE     (2nd tap of same = lock)
     *   else                           -> TEMPOVERRIDE   (override until next switch) */
    if      (toon_state.program_state == PROG_LOCKEDBASE) mode = PROG_TEMPOVERRIDE;
    else if (toon_state.program_state == PROG_MANUAL)     mode = PROG_TEMPOVERRIDE;
    else if (toon_state.active_state  == preset)          mode = PROG_LOCKEDBASE;
    else                                                  mode = PROG_TEMPOVERRIDE;

    char q[80];
    snprintf(q, sizeof(q),
             "action=changeSchemeState&state=%d&temperatureState=%d", mode, preset);
    int rc = http_get_thermstat(q);
    fprintf(stderr, "[bxt] changeSchemeState mode=%d temperatureState=%d rc=%d\n",
            mode, preset, rc);
    /* Optimistic: reflect both the preset AND the new mode at once so the
     * highlight/program-toggle update immediately, before the next poll. */
    if (rc == 0) {
        toon_state.active_state  = preset;
        toon_state.program_state = mode;
    }
    clear_temp_override();
    return rc;
}

int boxtalk_set_manual(void) {
    setpoint_follow();
#ifdef SIM
    /* the sim fakes the thermostat, except as a client (SIM_CLIENT_LINK /
     * clientlink): then the master's, as on a Toon */
    if (!settings.client_mode) {
        clear_temp_override();
        toon_state.program_state = PROG_MANUAL;
        toon_state.active_state  = -1;
        toon_state.msg_count++;
        extern void canonical_state_notify(uint32_t);
        canonical_state_notify(CSTATE_EVT_THERMOSTAT);
        return 0;
    }
#endif
    if (settings.client_mode) {
        int rc = client_link_program(-1);
        if (rc == 0) {
            clear_temp_override();
            toon_state.program_state = PROG_MANUAL;
            toon_state.active_state  = -1;
        }
        return rc;
    }
    /* "Manual": leave the schedule and hold indefinitely (programState=0).
     * Verified on a Toon 2: a bare roomSetpoint write makes a TEMP override
     * (programState=2, reverts at the next schedule switch), NOT a manual hold.
     * The canonical manual is changeSchemeState&state=0. temperatureState holds
     * the preset whose stored temp the user is already on (≈ current setpoint);
     * happ jumps the setpoint to it. */
    clear_temp_override();
    int ts = (toon_state.active_state >= 0 && toon_state.active_state <= 3)
                 ? toon_state.active_state : 1;
    char q[80];
    snprintf(q, sizeof(q),
             "action=changeSchemeState&state=%d&temperatureState=%d", PROG_MANUAL, ts);
    int rc = http_get_thermstat(q);
    fprintf(stderr, "[bxt] set_manual changeSchemeState state=0 ts=%d rc=%d\n", ts, rc);
    if (rc == 0) {
        toon_state.program_state = PROG_MANUAL;   /* 0, optimistic */
        toon_state.active_state  = ts;            /* keep current preset active */
    }
    return rc;
}

int boxtalk_set_manual_preset(int preset) {
    if (preset < 0 || preset > 3) return -1;
    setpoint_follow();
#ifdef SIM
    /* the sim fakes the thermostat, except as a client (SIM_CLIENT_LINK /
     * clientlink): then the master's, as on a Toon */
    if (!settings.client_mode) {
        clear_temp_override();
        toon_state.program_state = PROG_MANUAL;
        toon_state.active_state  = preset;
        toon_state.setpoint      = sim_preset_temps[preset] / 100.0f;
        toon_state.msg_count++;
        extern void canonical_state_notify(uint32_t);
        canonical_state_notify(CSTATE_EVT_THERMOSTAT);
        return 0;
    }
#endif
#ifdef WASM_BUILD
    extern void wasm_push_event(const char *, const char *);
    char body[48];
    snprintf(body, sizeof body, "{\"mode\":0,\"state\":%d}", preset);
    wasm_push_event("/api/program", body);
    toon_state.program_state = PROG_MANUAL;
    toon_state.active_state  = preset;
    return 0;
#endif
    if (settings.client_mode) {
        int rc = client_link_manual_preset(preset);
        if (rc == 0) {
            clear_temp_override();
            toon_state.program_state = PROG_MANUAL;
            toon_state.active_state  = preset;
        }
        return rc;
    }
    clear_temp_override();
    char q[80];
    snprintf(q, sizeof(q),
             "action=changeSchemeState&state=%d&temperatureState=%d", PROG_MANUAL, preset);
    int rc = http_get_thermstat(q);
    fprintf(stderr, "[bxt] set_manual_preset changeSchemeState state=0 ts=%d rc=%d\n", preset, rc);
    if (rc == 0) {
        toon_state.program_state = PROG_MANUAL;
        toon_state.active_state  = preset;
        int centi = boxtalk_get_state_value(preset);
        if (centi > 0) setpoint_own(centi / 100.0f);
    }
    return rc;
}

int boxtalk_resume_schedule(void) {
    setpoint_follow();
    clear_temp_override();
    int now_state = schedule_program_now();
#ifdef SIM
    /* the sim fakes the thermostat, except as a client (SIM_CLIENT_LINK /
     * clientlink): then the master's, as on a Toon */
    if (!settings.client_mode) {
        toon_state.program_state = PROG_BASE;
        if (now_state < 0 || now_state > 3) now_state = 1;
        toon_state.active_state  = now_state;
        toon_state.setpoint      = sim_preset_temps[now_state] / 100.0f;
        toon_state.msg_count++;
        extern void canonical_state_notify(uint32_t);
        canonical_state_notify(CSTATE_EVT_THERMOSTAT | CSTATE_EVT_BOILER);
        return 0;
    }
#endif
    if (settings.client_mode) {
        extern int client_link_resume_schedule(void);
        return client_link_resume_schedule();
    }
    /* "Program/Auto": resume the weekly schedule (programState=1, PROG_BASE).
     * Verified on a Toon 2: state=1 repopulates nextProgram/nextState/nextTime
     * and activeState from the schedule. set_program would instead pick an
     * override mode (2/8), so send PROG_BASE directly. */
    if (now_state < 0) now_state = 1;     /* fall back to Home if the schedule is unknown */
    char q[80];
    snprintf(q, sizeof(q),
             "action=changeSchemeState&state=%d&temperatureState=%d", PROG_BASE, now_state);
    int rc = http_get_thermstat(q);
    fprintf(stderr, "[bxt] resume_schedule changeSchemeState state=1 ts=%d rc=%d\n", now_state, rc);
    if (rc == 0) toon_state.program_state = PROG_BASE;   /* 1, optimistic */
    return rc;
}

/* Hold a preset until changed (LOCKEDBASE), in one command: the same end
 * state as tapping the preset twice, without depending on what the first
 * tap does (the toggle logic in boxtalk_set_program). Holiday uses it. */
int boxtalk_hold_preset(int preset) {
    if (preset < 0 || preset > 3) return -1;
    setpoint_follow();
    clear_temp_override();
#ifdef SIM
    /* the sim fakes the thermostat, except as a client (SIM_CLIENT_LINK /
     * clientlink): then the master's, as on a Toon */
    if (!settings.client_mode) {
        toon_state.program_state = PROG_LOCKEDBASE;
        toon_state.active_state  = preset;
        toon_state.setpoint      = sim_preset_temps[preset] / 100.0f;
        toon_state.msg_count++;
        extern void canonical_state_notify(uint32_t);
        canonical_state_notify(CSTATE_EVT_THERMOSTAT | CSTATE_EVT_BOILER);
        return 0;
    }
#endif
#ifdef WASM_BUILD
    extern void wasm_push_event(const char *, const char *);
    char body[24];
    snprintf(body, sizeof body, "{\"hold\":%d}", preset);
    wasm_push_event("/api/program", body);
    toon_state.active_state = preset;
    return 0;
#endif
    if (settings.client_mode) {
        extern int client_link_hold_preset(int);
        int rc = client_link_hold_preset(preset);
        if (rc == 0) {
            toon_state.program_state = PROG_LOCKEDBASE;
            toon_state.active_state  = preset;
        }
        return rc;
    }
    char q[80];
    snprintf(q, sizeof(q),
             "action=changeSchemeState&state=%d&temperatureState=%d", PROG_LOCKEDBASE, preset);
    int rc = http_get_thermstat(q);
    fprintf(stderr, "[bxt] hold preset %d (changeSchemeState state=8) rc=%d\n", preset, rc);
    if (rc == 0) {
        toon_state.program_state = PROG_LOCKEDBASE;
        toon_state.active_state  = preset;
    }
    return rc;
}

/* +/- on the home tile = temporary override that auto-reverts to the
 * schedule at the next switch point.
 *
 * If in manual mode (program_state == PROG_MANUAL), setpoint adjustments remain
 * manual. When in program mode (scheduled or preset override), adjusting the
 * setpoint keeps the active comfort preset highlighted and retains program
 * mode with the new setpoint until the weekly schedule reaches the next switch point. */
static void note_temp_override(void) {
    if (toon_state.program_state == PROG_MANUAL) return;

    if (!temp_override_active) {
        /* Capture the preset that was active (0=Comfort, 1=Home, 2=Sleep, 3=Away).
         * If active_state is already parked (-1), fall back to whatever the schedule says is current now. */
        int origin = (toon_state.active_state >= 0 && toon_state.active_state <= 3)
                         ? toon_state.active_state
                         : schedule_program_now();
        if (origin < 0) origin = 1;   /* fallback to Home if no schedule loaded */
        temp_override_origin = origin;
        temp_override_sched_entry = schedule_current_entry_index();
        temp_override_active = 1;
        fprintf(stderr, "[bxt] note_temp_override: origin=%d sched_entry=%d\n",
                temp_override_origin, temp_override_sched_entry);
    }
}

int boxtalk_setpoint_increase(void) {
    note_temp_override();
    float cur = toon_state.setpoint;
    if (cur < 5.0f) cur = 17.0f;  /* fallback if not yet known */
    return boxtalk_set_setpoint(cur + 0.5f);
}

int boxtalk_setpoint_decrease(void) {
    note_temp_override();
    float cur = toon_state.setpoint;
    if (cur < 5.0f) cur = 17.0f;
    return boxtalk_set_setpoint(cur - 0.5f);
}

/* An absolute setpoint chosen by the user on the home screen (the round
 * thermostat tile's dial): same override bookkeeping as +/-. */
int boxtalk_setpoint_user(float temp) {
    note_temp_override();
    return boxtalk_set_setpoint(temp);
}

void boxtalk_tick(void) {
    static int wifi_poll_ticks = 0;
    if (g_bxt_running && ++wifi_poll_ticks >= 30) {     /* hcb_netcon's status */
        wifi_poll_ticks = 0;
        boxtalk_wifi_get_status();
    }
    if (!temp_override_active) return;

    /* If manual mode, clear temporary override */
    if (toon_state.program_state == PROG_MANUAL) {
        clear_temp_override();
        return;
    }

    /* If server naturally returned to scheduled base state with valid preset,
     * the override has finished on the server side */
    if (toon_state.program_state == PROG_BASE && toon_state.active_state >= 0) {
        clear_temp_override();
        return;
    }

    /* When the weekly schedule advances past the switch point that was active
     * at the moment of override, expire the override and resume the schedule. */
    int cur_entry = schedule_current_entry_index();
    if (temp_override_sched_entry >= 0 && cur_entry >= 0 && cur_entry != temp_override_sched_entry) {
        fprintf(stderr, "[bxt] temp override expired at switch point (entry %d -> %d), resuming schedule\n",
                temp_override_sched_entry, cur_entry);
        clear_temp_override();
        boxtalk_resume_schedule();
    }
}

int boxtalk_temp_override_origin(void) {
    return temp_override_active ? temp_override_origin : -1;
}

/* ---- background thread ---- */
static void* bxt_thread(void* arg) {
    (void)arg;
    while (1) {
        if (connect_loop() != 0) { sleep(2); continue; }
        if (!settings.client_mode && !platform_is_retoon()) toon_state.connected = 1;   /* ReToon: the bridge */
        rxlen = 0;
        send_initial_handshake();

        while (1) {
            if (rxlen >= sizeof(rxbuf) - 1) {
                fprintf(stderr, "[bxt] rxbuf full — flushing\n");
                rxlen = 0;
            }
            ssize_t n = recv(sock_fd, rxbuf + rxlen, sizeof(rxbuf) - rxlen - 1, 0);
            if (n <= 0) {
                fprintf(stderr, "[bxt] recv ret=%zd errno=%d — reconnecting\n", n, errno);
                break;
            }
            rxlen += (size_t)n;
            rxbuf[rxlen] = 0;

            /* process NUL-delimited messages */
            size_t scan = 0;
            while (scan < rxlen) {
                char* nul = (char*)memchr(rxbuf + scan, 0, rxlen - scan);
                if (!nul) break;  /* no full message yet */
                *nul = 0;
                if (rxbuf + scan != nul) {  /* non-empty */
                    handle_msg(rxbuf + scan);
                }
                scan = (size_t)(nul - rxbuf) + 1;
            }
            /* shift remainder */
            if (scan > 0) {
                memmove(rxbuf, rxbuf + scan, rxlen - scan);
                rxlen -= scan;
            }
        }
        close(sock_fd); sock_fd = -1;
        if (!settings.client_mode && !platform_is_retoon()) toon_state.connected = 0;
        sleep(1);
    }
    return NULL;
}

/* ReToon has no Eneco BoxTalk hub (hcb_comm on :1337): nothing to connect
 * to, so the client is not started and every boxtalk_* request fails at
 * once (sock_fd -1). Only a setup that runs Eneco's daemons next to ReToon
 * (docs/RETOON.md, the chroot option) creates this file to keep it. */
#define BXT_ON_RETOON_FLAG "/mnt/data/freetoon_boxtalk"

int boxtalk_running(void) { return g_bxt_running; }

int boxtalk_start(void) {
    bt_init_dev_uuids();
    if (platform_is_retoon() && access(BXT_ON_RETOON_FLAG, F_OK) != 0) {
        fprintf(stderr, "[bxt] ReToon: no Eneco BoxTalk hub, BoxTalk client not started "
                        "(%s keeps it)\n", BXT_ON_RETOON_FLAG);
        return 0;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, bxt_thread, NULL) != 0) return -1;
    pthread_detach(th);
    g_bxt_running = 1;
    if (!settings.client_mode && !platform_is_retoon()) {    /* ReToon: no happ_thermstat to poll */
        pthread_t poll;
        if (pthread_create(&poll, NULL, http_poll_thread, NULL) == 0)
            pthread_detach(poll);
    }
    return 0;
}

#ifdef SIM
/* Sim/tests: run a raw BoxTalk message through the real dispatcher. */
void boxtalk_sim_feed(const char * xml) { handle_msg(xml); }
#endif
