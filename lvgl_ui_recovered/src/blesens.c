/* See blesens.h and docs/BLE-SENSORS.md. */
#include "blesens.h"
#include "settings.h"
#include "platform.h"
#include "i18n.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "thermo_quick.h"
#include "notify.h"
#include "screens.h"
#include "lvgl/lvgl.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The raw HCI part: only on a Toon 2 build (a Toon 1 has no Bluetooth; the
 * sims and the web build feed captures instead). */
#if !defined(SIM) && !defined(WASM_BUILD) && !defined(__EMSCRIPTEN__) && !defined(TOON1)
#define BLESENS_HCI 1
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#endif

static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static blesens_dev_t   g_dev[BLESENS_SEEN_MAX];
static int             g_ndev;
static blesens_pick_t  g_pick[BLESENS_PICK_MAX];
static int             g_npick;
static int             g_picks_loaded;
static volatile int    g_enabled;
static char            g_status[96];
static unsigned long   g_reports;

/* events found by the scan thread, handled on the UI thread */
typedef struct { int pick; ble_event_t ev; } qev_t;
static qev_t g_evq[16];
static int   g_evq_n;

/* ------------------------------------------------------------ the picks */

/* settings.ble_sensors -> g_pick (the format is in blesens.h); then the seen
 * devices are matched to their pick again */
static void picks_parse_locked(void) {
    g_npick = 0;
    const char * s = settings.ble_sensors;
    while (*s && g_npick < BLESENS_PICK_MAX) {
        char item[96];
        size_t k = 0;
        while (*s && *s != ';' && k + 1 < sizeof item) item[k++] = *s++;
        item[k] = 0;
        while (*s && *s != ';') s++;
        if (*s == ';') s++;
        blesens_pick_t p;
        memset(&p, 0, sizeof p);
        char * f[5] = { item, NULL, NULL, NULL, NULL };
        for (int i = 1; i < 5; i++) {
            f[i] = f[i - 1] ? strchr(f[i - 1], ',') : NULL;
            if (f[i]) *f[i]++ = 0;
        }
        if (ble_addr_parse(f[0], p.addr) != 0) continue;
        snprintf(p.name, sizeof p.name, "%s", f[1] ? f[1] : "");
        const char * acts = f[2] ? f[2] : "";
        for (int b = 0; b < BLE_MAX_BUTTONS * BLESENS_BTN_N && acts[b]; b++) {
            int a = acts[b] - '0';
            p.act[b / BLESENS_BTN_N][b % BLESENS_BTN_N] = (uint8_t)((a > 0 && a < BLESENS_ACT_COUNT) ? a : 0);
        }
        p.wake = f[3] && atoi(f[3]) ? 1 : 0;
        int wm = f[4] ? atoi(f[4]) : 0;
        p.winmin = (uint8_t)(wm < 0 ? 0 : wm > 120 ? 120 : wm);
        g_pick[g_npick++] = p;
    }
    for (int i = 0; i < g_ndev; i++) {
        g_dev[i].pick = -1;
        for (int j = 0; j < g_npick; j++)
            if (!memcmp(g_dev[i].addr, g_pick[j].addr, 6)) g_dev[i].pick = j;
    }
    g_picks_loaded = 1;
}

static void picks_load(void) {
    pthread_mutex_lock(&g_mx);
    if (!g_picks_loaded) picks_parse_locked();
    pthread_mutex_unlock(&g_mx);
}

/* names go into a ','/';' separated cfg line: keep them out */
static void clean_name(char * dst, size_t n, const char * src) {
    size_t k = 0;
    for (; src && *src && k + 1 < n; src++) {
        unsigned char c = (unsigned char)*src;
        if (c < 0x20 || c == ',' || c == ';') continue;
        dst[k++] = (char)c;
    }
    dst[k] = 0;
}

/* g_pick -> settings.ble_sensors, then save (UI thread) */
static void picks_store(void) {
    char buf[sizeof settings.ble_sensors];
    size_t o = 0;
    pthread_mutex_lock(&g_mx);
    buf[0] = 0;
    for (int i = 0; i < g_npick; i++) {
        const blesens_pick_t * p = &g_pick[i];
        char acts[BLE_MAX_BUTTONS * BLESENS_BTN_N + 1];
        for (int b = 0; b < BLE_MAX_BUTTONS * BLESENS_BTN_N; b++)
            acts[b] = (char)('0' + p->act[b / BLESENS_BTN_N][b % BLESENS_BTN_N]);
        acts[BLE_MAX_BUTTONS * BLESENS_BTN_N] = 0;
        int w = snprintf(buf + o, sizeof buf - o, "%s%02X%02X%02X%02X%02X%02X,%s,%s,%d,%d",
                         i ? ";" : "", p->addr[0], p->addr[1], p->addr[2], p->addr[3], p->addr[4],
                         p->addr[5], p->name, acts, p->wake, p->winmin);
        if (w < 0 || (size_t)w >= sizeof buf - o) break;
        o += (size_t)w;
    }
    for (int i = 0; i < g_ndev; i++) {
        g_dev[i].pick = -1;
        for (int j = 0; j < g_npick; j++)
            if (!memcmp(g_dev[i].addr, g_pick[j].addr, 6)) g_dev[i].pick = j;
    }
    pthread_mutex_unlock(&g_mx);
    snprintf(settings.ble_sensors, sizeof settings.ble_sensors, "%s", buf);
    settings_save();
}

int blesens_pick_count(void) { picks_load(); return g_npick; }

int blesens_pick_get(int i, blesens_pick_t * p) {
    picks_load();
    int ok = 0;
    pthread_mutex_lock(&g_mx);
    if (i >= 0 && i < g_npick) { *p = g_pick[i]; ok = 1; }
    pthread_mutex_unlock(&g_mx);
    return ok;
}

int blesens_pick_find(const uint8_t addr[6]) {
    picks_load();
    int r = -1;
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < g_npick; i++) if (!memcmp(g_pick[i].addr, addr, 6)) { r = i; break; }
    pthread_mutex_unlock(&g_mx);
    return r;
}

int blesens_pick_add(const uint8_t addr[6], const char * name) {
    int r = blesens_pick_find(addr);
    if (r >= 0) return r;
    pthread_mutex_lock(&g_mx);
    if (g_npick < BLESENS_PICK_MAX) {
        blesens_pick_t * p = &g_pick[g_npick];
        memset(p, 0, sizeof *p);
        memcpy(p->addr, addr, 6);
        clean_name(p->name, sizeof p->name, name);
        r = g_npick++;
    }
    pthread_mutex_unlock(&g_mx);
    if (r >= 0) picks_store();
    return r;
}

void blesens_pick_remove(int i) {
    picks_load();
    pthread_mutex_lock(&g_mx);
    if (i < 0 || i >= g_npick) { pthread_mutex_unlock(&g_mx); return; }
    memmove(&g_pick[i], &g_pick[i + 1], (size_t)(g_npick - i - 1) * sizeof g_pick[0]);
    g_npick--;
    pthread_mutex_unlock(&g_mx);
    picks_store();
}

void blesens_pick_set_name(int i, const char * name) {
    picks_load();
    pthread_mutex_lock(&g_mx);
    int ok = i >= 0 && i < g_npick;
    if (ok) clean_name(g_pick[i].name, sizeof g_pick[i].name, name);
    pthread_mutex_unlock(&g_mx);
    if (ok) picks_store();
}

void blesens_pick_set_action(int i, int button, int which, int act) {
    picks_load();
    if (button < 0 || button >= BLE_MAX_BUTTONS || which < 0 || which >= BLESENS_BTN_N ||
        act < 0 || act >= BLESENS_ACT_COUNT) return;
    pthread_mutex_lock(&g_mx);
    int ok = i >= 0 && i < g_npick;
    if (ok) g_pick[i].act[button][which] = (uint8_t)act;
    pthread_mutex_unlock(&g_mx);
    if (ok) picks_store();
}

void blesens_pick_set_wake(int i, int on) {
    picks_load();
    pthread_mutex_lock(&g_mx);
    int ok = i >= 0 && i < g_npick;
    if (ok) g_pick[i].wake = on ? 1 : 0;
    pthread_mutex_unlock(&g_mx);
    if (ok) picks_store();
}

void blesens_pick_set_winmin(int i, int minutes) {
    picks_load();
    if (minutes < 0) minutes = 0;
    if (minutes > 120) minutes = 120;
    pthread_mutex_lock(&g_mx);
    int ok = i >= 0 && i < g_npick;
    if (ok) g_pick[i].winmin = (uint8_t)minutes;
    pthread_mutex_unlock(&g_mx);
    if (ok) picks_store();
}

/* ------------------------------------------------------------ reports */

static void merge(blesens_dev_t * d, const ble_reading_t * r) {
    unsigned h = r->have;
    if (h & BV_TEMP)      d->v.temp_c = r->temp_c;
    if (h & BV_HUM)       d->v.hum_pct = r->hum_pct;
    if (h & BV_BATT)      d->v.batt_pct = r->batt_pct;
    if (h & BV_ILLUM)     d->v.illum_lux = r->illum_lux;
    if (h & BV_VOLT)      d->v.volt_v = r->volt_v;
    if (h & BV_PRESS)     d->v.press_hpa = r->press_hpa;
    if (h & BV_CO2)       d->v.co2_ppm = r->co2_ppm;
    if (h & BV_MOTION)    d->v.motion = r->motion;
    if (h & BV_WINDOW)    d->v.window = r->window;
    if (h & BV_DOOR)      d->v.door = r->door;
    if (h & BV_OPENING)   d->v.opening = r->opening;
    if (h & BV_OCCUPANCY) d->v.occupancy = r->occupancy;
    d->v.have |= h & ~(BV_BUTTON | BV_PID | BV_COUNTER);
    d->v.trigger = r->trigger;
}

/* under g_mx */
static void queue_event(int pick, const ble_event_t * e) {
    if (g_evq_n < (int)(sizeof g_evq / sizeof g_evq[0])) {
        g_evq[g_evq_n].pick = pick;
        g_evq[g_evq_n].ev = *e;
        g_evq_n++;
    }
}

/* one advertisement; `now` given so the sim can make devices of any age */
static void ingest_at(const ble_adv_t * a, time_t now) {
    ble_reading_t r;
    int kind = ble_decode(a, &r);
    pthread_mutex_lock(&g_mx);
    g_reports++;
    int i;
    for (i = 0; i < g_ndev; i++) if (!memcmp(g_dev[i].addr, a->addr, 6)) break;
    if (i == g_ndev) {
        if (g_ndev == BLESENS_SEEN_MAX) {
            /* full: replace the longest unseen device that is not picked,
             * preferring an unknown one over a sensor */
            int victim = -1;
            for (int j = 0; j < g_ndev; j++) {
                if (g_dev[j].pick >= 0) continue;
                if (victim < 0) { victim = j; continue; }
                int vj = g_dev[j].kind != BLE_K_NONE, vv = g_dev[victim].kind != BLE_K_NONE;
                if (vj < vv || (vj == vv && g_dev[j].seen < g_dev[victim].seen)) victim = j;
            }
            /* a new unknown device does not push out a sensor */
            if (victim < 0 || (kind == BLE_K_NONE && g_dev[victim].kind != BLE_K_NONE)) {
                pthread_mutex_unlock(&g_mx);
                return;
            }
            i = victim;
        } else {
            i = g_ndev++;
        }
        memset(&g_dev[i], 0, sizeof g_dev[i]);
        memcpy(g_dev[i].addr, a->addr, 6);
        g_dev[i].pick = -1;
        for (int j = 0; j < g_npick; j++) if (!memcmp(g_pick[j].addr, a->addr, 6)) g_dev[i].pick = j;
    }
    blesens_dev_t * d = &g_dev[i];
    d->rssi = a->rssi;
    d->seen = now;
    d->count++;
    if (r.name[0]) snprintf(d->adv_name, sizeof d->adv_name, "%s", r.name);
    if (kind != BLE_K_NONE) {
        d->kind = kind;
        if (r.have & ~(BV_PID | BV_COUNTER | BV_BUTTON)) d->values_at = now;
        merge(d, &r);
        if (r.nbtn > d->nbtn) d->nbtn = r.nbtn > BLE_MAX_BUTTONS ? BLE_MAX_BUTTONS : r.nbtn;
        /* new events only: a device repeats each packet several times */
        ble_event_t ev[8];
        int ne = ble_events(&d->ev, &r, now, ev, 8);
        for (int k = 0; k < ne; k++) {
            char s[18];
            if (ev[k].type == BLE_EV_BUTTON) {
                d->last_button = ev[k].event;
                d->last_button_idx = ev[k].button;
                d->last_button_at = now;
                fprintf(stderr, "[blesens] %s: button %d event %d\n", ble_addr_str(d->addr, s),
                        ev[k].button + 1, ev[k].event);
            } else {
                fprintf(stderr, "[blesens] %s: %s\n", ble_addr_str(d->addr, s),
                        ev[k].type == BLE_EV_OPEN ? "open" : ev[k].type == BLE_EV_CLOSE ? "closed" : "motion");
            }
            /* acted on: picked, and live (the sim feeds old advertisements) */
            if (d->pick >= 0 && time(NULL) - now <= 5) queue_event(d->pick, &ev[k]);
        }
        if (r.have & BV_PID) { d->v.pid = r.pid; d->v.have |= BV_PID; }
    } else if (r.vendor[0]) {
        snprintf(d->vendor, sizeof d->vendor, "%s", r.vendor);
    }
    pthread_mutex_unlock(&g_mx);
}

static void ingest_cb(const ble_adv_t * a, void * ctx) {
    time_t * now = ctx;
    ingest_at(a, now ? *now : time(NULL));
}

/* ------------------------------------------------------------ the list */

static int list_rank(const blesens_dev_t * d) {
    if (d->pick >= 0) return 0;
    if (d->kind != BLE_K_NONE) return 1;
    return 2;
}
static int list_cmp(const void * x, const void * y) {
    const blesens_dev_t * a = x, * b = y;
    int ra = list_rank(a), rb = list_rank(b);
    if (ra != rb) return ra - rb;
    if (ra == 0) return a->pick - b->pick;
    if (a->rssi != b->rssi) return b->rssi - a->rssi;
    return memcmp(a->addr, b->addr, 6);
}

int blesens_list(blesens_dev_t * out, int max) {
    picks_load();
    time_t now = time(NULL);
    int n = 0;
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < g_ndev && n < max; i++) {
        if (g_dev[i].pick < 0 && now - g_dev[i].seen > BLESENS_LIST_AGE) continue;
        out[n++] = g_dev[i];
    }
    /* picked but not heard since the start: listed too (to name or drop it) */
    for (int j = 0; j < g_npick && n < max; j++) {
        int found = 0;
        for (int i = 0; i < g_ndev; i++) if (g_dev[i].pick == j) found = 1;
        if (found) continue;
        memset(&out[n], 0, sizeof out[n]);
        memcpy(out[n].addr, g_pick[j].addr, 6);
        out[n].pick = j;
        out[n].rssi = 0;
        n++;
    }
    pthread_mutex_unlock(&g_mx);
    qsort(out, (size_t)n, sizeof *out, list_cmp);
    return n;
}

int blesens_pick_values(int i, blesens_dev_t * out) {
    picks_load();
    int ok = 0;
    pthread_mutex_lock(&g_mx);
    if (i >= 0 && i < g_npick)
        for (int j = 0; j < g_ndev; j++)
            if (!memcmp(g_dev[j].addr, g_pick[i].addr, 6)) { *out = g_dev[j]; ok = 1; break; }
    pthread_mutex_unlock(&g_mx);
    return ok;
}

static int pause_text(char * buf, size_t n);   /* below */

void blesens_status(char * buf, size_t n) {
    if (g_enabled && pause_text(buf, n)) return;
    pthread_mutex_lock(&g_mx);
    time_t now = time(NULL);
    int nd = 0, ns = 0;
    for (int i = 0; i < g_ndev; i++) {
        if (now - g_dev[i].seen > BLESENS_LIST_AGE) continue;
        nd++;
        if (g_dev[i].kind != BLE_K_NONE) ns++;
    }
    if (!g_enabled)
        snprintf(buf, n, "%s", tr("Uit. Zet aan om te luisteren naar sensoren in de buurt.",
                                  "Off. Switch on to listen for sensors nearby."));
    else if (g_status[0])
        snprintf(buf, n, "%s", g_status);
    else
        snprintf(buf, n, tr("Luistert (alleen ontvangen): %d apparaten, waarvan %d sensoren",
                            "Listening (receive only): %d devices, %d of them sensors"), nd, ns);
    pthread_mutex_unlock(&g_mx);
}

static void set_status(const char * s) {
    pthread_mutex_lock(&g_mx);
    snprintf(g_status, sizeof g_status, "%s", s ? s : "");
    pthread_mutex_unlock(&g_mx);
}

/* ------------------------------------------------------------ texts */

void blesens_age_text(time_t t, char * buf, size_t n) {
    long a = (long)(time(NULL) - t);
    if (t <= 0)          snprintf(buf, n, "-");
    else if (a < 60)     snprintf(buf, n, "%ld s", a < 0 ? 0 : a);
    else if (a < 3600)   snprintf(buf, n, "%ld min", a / 60);
    else if (a < 172800) snprintf(buf, n, tr("%ld u", "%ld h"), a / 3600);
    else                 snprintf(buf, n, tr("%ld d", "%ld d"), a / 86400);
}

void blesens_values_text(const blesens_dev_t * d, char * buf, size_t n) {
    size_t o = 0;
    buf[0] = 0;
    unsigned h = d->v.have;
#define ADD(...) do { if (o < n) { int w_ = snprintf(buf + o, n - o, "%s", o ? "  |  " : ""); \
                       if (w_ > 0) o += (size_t)w_; } \
                       if (o < n) { int w_ = snprintf(buf + o, n - o, __VA_ARGS__); if (w_ > 0) o += (size_t)w_; } } while (0)
    if (h & BV_TEMP)      ADD("%.1f \xC2\xB0" "C", (double)d->v.temp_c);
    if (h & BV_HUM)       ADD("%.0f %%", (double)d->v.hum_pct);
    if (h & BV_CO2)       ADD("%d ppm", d->v.co2_ppm);
    if (h & BV_PRESS)     ADD("%.0f hPa", (double)d->v.press_hpa);
    if (h & BV_ILLUM)     ADD("%.0f lx", (double)d->v.illum_lux);
    if (h & BV_WINDOW)    ADD("%s", d->v.window ? tr("raam open", "window open") : tr("raam dicht", "window closed"));
    if (h & BV_DOOR)      ADD("%s", d->v.door ? tr("deur open", "door open") : tr("deur dicht", "door closed"));
    if (h & BV_OPENING)   ADD("%s", d->v.opening ? tr("open", "open") : tr("dicht", "closed"));
    if (h & BV_MOTION)    ADD("%s", d->v.motion ? tr("beweging", "motion") : tr("geen beweging", "no motion"));
    if (h & BV_OCCUPANCY) ADD("%s", d->v.occupancy ? tr("bezet", "occupied") : tr("vrij", "clear"));
    if (d->last_button) {
        const char * b = d->last_button == BLE_BTN_PRESS ? tr("druk", "press")
                       : d->last_button == BLE_BTN_DOUBLE ? tr("dubbel", "double")
                       : d->last_button == BLE_BTN_LONG ? tr("lang", "long") : tr("knop", "button");
        char age[16];
        blesens_age_text(d->last_button_at, age, sizeof age);
        if (d->nbtn > 1) ADD(tr("knop %d: %s (%s)", "button %d: %s (%s)"), d->last_button_idx + 1, b, age);
        else             ADD(tr("knop: %s (%s)", "button: %s (%s)"), b, age);
    }
    if (h & BV_BATT)      ADD(tr("bat %d %%", "bat %d %%"), d->v.batt_pct);
#undef ADD
}

const char * blesens_action_name(int act) {
    switch (act) {
    case BLESENS_ACT_PROGRAM: return tr("Programma", "Program");
    case BLESENS_ACT_WAKE:    return tr("Scherm aan", "Wake screen");
    case BLESENS_ACT_BOOST:   return "Boost";
    case BLESENS_ACT_COMFORT: return "Comfort";
    case BLESENS_ACT_HOME:    return tr("Thuis", "Home");
    case BLESENS_ACT_SLEEP:   return tr("Slapen", "Sleep");
    case BLESENS_ACT_AWAY:    return tr("Weg", "Away");
    default:                  return tr("Niets", "Nothing");
    }
}

static const char * const TILE_IDS[BLESENS_PICK_MAX] = {
    "local:ble1", "local:ble2", "local:ble3", "local:ble4",
    "local:ble5", "local:ble6", "local:ble7", "local:ble8",
};
const char * blesens_tile_id(int k) { return (k >= 0 && k < BLESENS_PICK_MAX) ? TILE_IDS[k] : ""; }

static char g_tile_label[BLESENS_PICK_MAX][BLESENS_NAME_MAX + 8];
const char * blesens_tile_label(int k) {
    if (k < 0 || k >= BLESENS_PICK_MAX) return "";
    blesens_pick_t p;
    if (!blesens_pick_get(k, &p)) { snprintf(g_tile_label[k], sizeof g_tile_label[k], "BLE %d", k + 1); return g_tile_label[k]; }
    char a[18];
    snprintf(g_tile_label[k], sizeof g_tile_label[k], "%s", p.name[0] ? p.name : ble_addr_str(p.addr, a));
    return g_tile_label[k];
}
int blesens_tile_enabled(int k) { return blesens_available() && k >= 0 && k < blesens_pick_count(); }

int blesens_tile_text(const char * id, char * title, size_t tn, char * main, size_t mn, char * sub, size_t sn) {
    if (!id || strncmp(id, "local:ble", 9) != 0) return 0;
    int k = atoi(id + 9) - 1;
    if (k < 0 || k >= BLESENS_PICK_MAX) return 0;
    if (title) snprintf(title, tn, "%s", blesens_tile_label(k));
    blesens_dev_t d;
    memset(&d, 0, sizeof d);
    int have = blesens_pick_values(k, &d);
    time_t now = time(NULL);
    if (k >= blesens_pick_count()) {
        if (main) snprintf(main, mn, "--");
        if (sub)  snprintf(sub, sn, "%s", tr("sensor niet meer gekozen", "sensor no longer picked"));
        return 1;
    }
    if (!have || !d.values_at || now - d.values_at > BLESENS_STALE) {
        if (main) snprintf(main, mn, "--.- \xC2\xB0" "C");
        if (sub) {
            if (!g_enabled) snprintf(sub, sn, "%s", tr("Bluetooth staat uit", "Bluetooth is off"));
            else if (!have) snprintf(sub, sn, "%s", tr("nog niet ontvangen", "not received yet"));
            else {
                char age[16];
                blesens_age_text(d.values_at ? d.values_at : d.seen, age, sizeof age);
                snprintf(sub, sn, tr("niets ontvangen (%s)", "nothing received (%s)"), age);
            }
        }
        return 1;
    }
    unsigned h = d.v.have;
    if (main) {
        if (h & BV_TEMP)        snprintf(main, mn, "%.1f \xC2\xB0" "C", (double)d.v.temp_c);
        else if (h & BV_WINDOW) snprintf(main, mn, "%s", d.v.window ? tr("Open", "Open") : tr("Dicht", "Closed"));
        else if (h & BV_DOOR)   snprintf(main, mn, "%s", d.v.door ? tr("Open", "Open") : tr("Dicht", "Closed"));
        else if (h & BV_OPENING) snprintf(main, mn, "%s", d.v.opening ? tr("Open", "Open") : tr("Dicht", "Closed"));
        else if (h & BV_MOTION) snprintf(main, mn, "%s", d.v.motion ? tr("Beweging", "Motion") : tr("Rust", "Clear"));
        else if (h & BV_CO2)    snprintf(main, mn, "%d ppm", d.v.co2_ppm);
        else if (h & BV_ILLUM)  snprintf(main, mn, "%.0f lx", (double)d.v.illum_lux);
        else                    snprintf(main, mn, "--");
    }
    if (sub) {
        char age[16];
        blesens_age_text(d.values_at, age, sizeof age);
        if ((h & BV_TEMP) && (h & BV_HUM)) snprintf(sub, sn, "%.0f %%  |  %s", (double)d.v.hum_pct, age);
        else if (h & BV_BATT)              snprintf(sub, sn, tr("bat %d %%  |  %s", "bat %d %%  |  %s"), d.v.batt_pct, age);
        else                               snprintf(sub, sn, "%s", age);
    }
    return 1;
}

/* ------------------------------------------------------------ actions (UI thread) */

/* The weekly program is on: program_state PROG_BASE (1), PROG_TEMPOVERRIDE (2),
 * 3 or PROG_LOCKEDBASE (8) (boxtalk.h), or a temporary setpoint over the program. */
static int program_on(void) {
    int ps = toon_state.program_state;
    return (ps == 1 || ps == 2 || ps == 3 || ps == 8) || boxtalk_temp_override_origin() >= 0;
}

static void run_action(int act, const char * who) {
    if (act <= BLESENS_ACT_NONE || act >= BLESENS_ACT_COUNT) return;
    if (act == BLESENS_ACT_WAKE) {
        ui_wake_now();
    } else if (settings.client_mode) {
        /* a client Toon: the master decides about the thermostat */
        fprintf(stderr, "[blesens] %s: %s not done (client mode)\n", who, blesens_action_name(act));
        return;
    } else if (act == BLESENS_ACT_BOOST) {
        if (thermo_boost_active()) thermo_boost_stop(); else thermo_boost_start();   /* as the Boost button */
    } else if (act == BLESENS_ACT_PROGRAM) {
        if (program_on()) thermostat_set_manual(); else thermostat_resume_schedule();
    } else if (act >= BLESENS_ACT_COMFORT && act <= BLESENS_ACT_AWAY) {
        /* a preset button, as on the home tile: on the program until the
         * next program point, in manual mode the preset's temperature */
        int s = act - BLESENS_ACT_COMFORT;     /* 0 comfort, 1 home, 2 sleep, 3 away */
        int ps = toon_state.program_state;
        if (!program_on() || ps == 0) thermostat_set_manual_preset(s);
        else                          thermostat_set_program(s);
    }
    fprintf(stderr, "[blesens] %s: %s\n", who, blesens_action_name(act));
}

/* ---- window pause: preset Weg held while a window is open too long */
static struct {
    int    active;
    int    restored;      /* active from the file at start: the paused windows are not known */
    int    prev_prog;     /* the program ran before */
    float  prev_setpoint;
    time_t since;
    char   who[BLESENS_NAME_MAX];
} g_pause;
static time_t g_started;

static void pause_path(char * buf, size_t n) {
    const char * d = getenv("TOONUI_DATA_DIR");
    snprintf(buf, n, "%s/freetoon_ble_pause", d && d[0] ? d : "/mnt/data");
}
static void pause_save(void) {
    char p[256];
    pause_path(p, sizeof p);
    if (!g_pause.active) { unlink(p); return; }
    FILE * f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%d %.2f %ld %s\n", g_pause.prev_prog, (double)g_pause.prev_setpoint, (long)g_pause.since, g_pause.who);
    fclose(f);
}
static void pause_load(void) {
    char p[256], who[64] = "";
    pause_path(p, sizeof p);
    FILE * f = fopen(p, "r");
    if (!f) return;
    int prog = 0; double sp = 0; long since = 0;
    if (fscanf(f, "%d %lf %ld %63[^\n]", &prog, &sp, &since, who) >= 3) {
        g_pause.active = 1;
        g_pause.restored = 1;
        g_pause.prev_prog = prog;
        g_pause.prev_setpoint = (float)sp;
        g_pause.since = (time_t)since;
        snprintf(g_pause.who, sizeof g_pause.who, "%s", who);
        fprintf(stderr, "[blesens] heating still paused for an open window (%s)\n", who);
    }
    fclose(f);
}

static int pause_text(char * buf, size_t n) {
    if (!g_pause.active) return 0;
    char age[16];
    blesens_age_text(g_pause.since, age, sizeof age);
    snprintf(buf, n, tr("Verwarming gepauzeerd (Weg): raam open in %s, sinds %s",
                        "Heating paused (Away): window open in %s, for %s"), g_pause.who, age);
    return 1;
}

int blesens_window_paused(time_t * since) {
    if (since) *since = g_pause.since;
    return g_pause.active;
}

static void pause_start(const char * who) {
    if (g_pause.active || settings.client_mode) return;
    g_pause.active = 1;
    g_pause.restored = 0;
    g_pause.prev_prog = program_on();
    g_pause.prev_setpoint = toon_state.setpoint;
    g_pause.since = time(NULL);
    snprintf(g_pause.who, sizeof g_pause.who, "%s", who);
    pause_save();
    thermostat_hold_preset(3);                              /* Weg, held */
    char t[160];
    snprintf(t, sizeof t, tr("Raam open (%s): de verwarming staat op Weg tot het raam weer dicht is.",
                             "Window open (%s): the heating is on Away until the window is closed again."), who);
    notify_show("system", "ble_window", t);
    fprintf(stderr, "[blesens] window open (%s): heating paused (Weg)\n", who);
}

static void pause_end(const char * who) {
    if (!g_pause.active) return;
    char t[192];
    if (!settings.client_mode) {
        if (g_pause.prev_prog) {
            thermostat_resume_schedule();
            snprintf(t, sizeof t, tr("Raam weer dicht (%s): het programma loopt weer.",
                                     "Window closed again (%s): the program runs again."), who);
        } else {
            thermostat_setpoint_user(g_pause.prev_setpoint);
            snprintf(t, sizeof t, tr("Raam weer dicht (%s): de temperatuur staat weer op %.1f graden.",
                                     "Window closed again (%s): the temperature is back at %.1f degrees."),
                     who, (double)g_pause.prev_setpoint);
        }
        notify_show("system", "ble_window", t);
    }
    g_pause.active = 0;
    g_pause.restored = 0;
    pause_save();
    fprintf(stderr, "[blesens] window closed (%s): heating resumed\n", who);
}

static void pick_name(int pick, char * buf, size_t n) {
    blesens_pick_t p;
    char a[18];
    if (blesens_pick_get(pick, &p)) snprintf(buf, n, "%s", p.name[0] ? p.name : ble_addr_str(p.addr, a));
    else snprintf(buf, n, "?");
}

/* once a second: the windows' timers, the pause on / off */
static void window_tick(const qev_t * evs, int nev) {
    time_t now = time(NULL);
    int paused_n = 0, open_unknown = 0, open_n = 0;
    char who[BLESENS_NAME_MAX] = "";
    pthread_mutex_lock(&g_mx);
    for (int i = 0; i < g_ndev; i++) {
        blesens_dev_t * d = &g_dev[i];
        int minutes = (d->pick >= 0 && d->pick < g_npick) ? g_pick[d->pick].winmin : 0;
        if (!g_enabled) minutes = 0;                 /* listening switched off: no pause */
        int ev = 0;
        for (int k = 0; k < nev; k++)
            if (evs[k].pick == d->pick && d->pick >= 0 &&
                (evs[k].ev.type == BLE_EV_OPEN || evs[k].ev.type == BLE_EV_CLOSE)) ev = evs[k].ev.type;
        /* a sensor silent for an hour (battery?) does not keep the heating off */
        if (!ev && d->win.paused && now - d->seen > 3600) ev = BLE_EV_CLOSE;
        int was = d->win.paused;
        int r = ble_window_step(&d->win, ev, now, minutes);
        if (r == BLE_WIN_PAUSE && !who[0] && d->pick >= 0)
            snprintf(who, sizeof who, "%s", g_pick[d->pick].name[0] ? g_pick[d->pick].name : tr("raam", "window"));
        if (r == BLE_WIN_RESUME && was && !who[0] && d->pick >= 0)
            snprintf(who, sizeof who, "%s", g_pick[d->pick].name[0] ? g_pick[d->pick].name : tr("raam", "window"));
        if (d->win.paused) paused_n++;
        if (minutes > 0) {
            if (!d->ev.open_known) open_unknown++;
            else if (d->ev.open) open_n++;
        }
    }
    /* a window pick never heard of: not a device yet */
    for (int j = 0; j < g_npick; j++) {
        if (!g_pick[j].winmin) continue;
        int found = 0;
        for (int i = 0; i < g_ndev; i++) if (g_dev[i].pick == j) found = 1;
        if (!found) open_unknown++;
    }
    pthread_mutex_unlock(&g_mx);
    if (paused_n > 0 && !g_pause.active) pause_start(who[0] ? who : tr("raam", "window"));
    else if (paused_n > 0 && g_pause.restored) g_pause.restored = 0;   /* known again */
    else if (paused_n == 0 && g_pause.active) {
        /* after a restart the pause came from the file: end it once every
         * window is known closed, or none was heard for 10 minutes */
        if (!g_pause.restored || !g_enabled ||
            (open_n == 0 && (open_unknown == 0 || now - g_started > 600)))
            pause_end(who[0] ? who : g_pause.who);
    }
}

static void ui_timer_cb(lv_timer_t * t) {
    (void)t;
    static time_t last_tick;
    qev_t q[16];
    int n;
    pthread_mutex_lock(&g_mx);
    n = g_evq_n;
    memcpy(q, g_evq, sizeof q);
    g_evq_n = 0;
    pthread_mutex_unlock(&g_mx);
    for (int i = 0; i < n; i++) {
        blesens_pick_t p;
        if (!blesens_pick_get(q[i].pick, &p)) continue;
        char who[BLESENS_NAME_MAX + 16];
        pick_name(q[i].pick, who, sizeof who);
        if (q[i].ev.type == BLE_EV_BUTTON) {
            int e = q[i].ev.event, b = q[i].ev.button;
            int which = e == BLE_BTN_PRESS ? BLESENS_BTN_PRESS : e == BLE_BTN_DOUBLE ? BLESENS_BTN_DOUBLE
                      : e == BLE_BTN_LONG ? BLESENS_BTN_LONG : -1;
            if (which >= 0 && b >= 0 && b < BLE_MAX_BUTTONS) run_action(p.act[b][which], who);
        } else if (q[i].ev.type == BLE_EV_MOTION && p.wake) {
            ui_wake_now();
        }
    }
    time_t now = time(NULL);
    if (n > 0 || now != last_tick) {
        last_tick = now;
        window_tick(q, n);
    }
}

/* ------------------------------------------------------------ raw HCI */

#ifdef BLESENS_HCI
/* the few BlueZ definitions needed (no bluetooth headers in the toolchains) */
#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif
#define BTPROTO_HCI      1
#define SOL_HCI          0
#define HCI_FILTER       2
#define HCI_CHANNEL_RAW  0
#define HCI_COMMAND_PKT  0x01
#define HCI_EVENT_PKT    0x04
#define EVT_CMD_COMPLETE 0x0E
#define EVT_CMD_STATUS   0x0F
#define EVT_LE_META      0x3E
#define OP_LE_SET_SCAN_PARAMS 0x200B
#define OP_LE_SET_SCAN_ENABLE 0x200C
#define HCIDEVUP _IOW('H', 201, int)
struct ft_sockaddr_hci { sa_family_t hci_family; unsigned short hci_dev; unsigned short hci_channel; };
struct ft_hci_filter   { uint32_t type_mask; uint32_t event_mask[2]; uint16_t opcode; };

#define HCI_DEV 0
/* passive scan, 60 ms interval, 30 ms window: half the radio time, so the
 * WiFi of the combo chip keeps the other half; a sensor advertising every
 * few seconds is still caught within a few of its adverts */
#define SCAN_INTERVAL 0x0060
#define SCAN_WINDOW   0x0030
#define SILENCE_RESTART 60   /* s without any report: set the scan up again */

static int hci_open(void) {
    int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
    if (fd < 0) return -1;
    /* kernel-side filter: only command results and LE meta events wake us */
    struct ft_hci_filter f;
    memset(&f, 0, sizeof f);
    f.type_mask = 1u << HCI_EVENT_PKT;
    f.event_mask[0] = (1u << EVT_CMD_COMPLETE) | (1u << EVT_CMD_STATUS);
    f.event_mask[1] = 1u << (EVT_LE_META - 32);
    if (setsockopt(fd, SOL_HCI, HCI_FILTER, &f, sizeof f) < 0) { close(fd); return -1; }
    struct ft_sockaddr_hci a;
    memset(&a, 0, sizeof a);
    a.hci_family = AF_BLUETOOTH;
    a.hci_dev = HCI_DEV;
    a.hci_channel = HCI_CHANNEL_RAW;
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) { int e = errno; close(fd); errno = e; return -1; }
    return fd;
}

/* send one command and wait (2 s) for its result; reports that arrive
 * meanwhile are handled. The status byte, or -1 (errno set) */
static int hci_cmd(int fd, unsigned op, const uint8_t * par, int plen) {
    uint8_t pkt[4 + 16];
    pkt[0] = HCI_COMMAND_PKT;
    pkt[1] = (uint8_t)(op & 0xFF);
    pkt[2] = (uint8_t)(op >> 8);
    pkt[3] = (uint8_t)plen;
    memcpy(pkt + 4, par, (size_t)plen);
    if (write(fd, pkt, (size_t)(4 + plen)) != 4 + plen) return -1;
    for (int waited = 0; waited < 2000; ) {
        struct pollfd p = { fd, POLLIN, 0 };
        int r = poll(&p, 1, 200);
        waited += 200;
        if (r <= 0) continue;
        uint8_t b[260];
        ssize_t n = read(fd, b, sizeof b);
        if (n <= 0) { if (errno == EINTR || errno == EAGAIN) continue; return -1; }
        if (n >= 7 && b[0] == HCI_EVENT_PKT && b[1] == EVT_CMD_COMPLETE && (unsigned)(b[4] | b[5] << 8) == op)
            return b[6];
        if (n >= 7 && b[0] == HCI_EVENT_PKT && b[1] == EVT_CMD_STATUS && (unsigned)(b[5] | b[6] << 8) == op)
            return b[3];
        time_t now = time(NULL);
        ble_hci_parse(b, (size_t)n, ingest_cb, &now);
    }
    errno = ETIMEDOUT;
    return -1;
}

static int scan_enable(int fd, int on) {
    uint8_t p[2] = { (uint8_t)(on ? 1 : 0), 0 /* no duplicate filter */ };
    return hci_cmd(fd, OP_LE_SET_SCAN_ENABLE, p, 2);
}

/* 0 = listening (our scan, or someone else's), -1 = failed (errno) */
static int scan_setup(int fd) {
    scan_enable(fd, 0);                       /* ours from a previous run; result ignored */
    uint8_t p[7] = { 0x00 /* passive */, SCAN_INTERVAL & 0xFF, SCAN_INTERVAL >> 8,
                     SCAN_WINDOW & 0xFF, SCAN_WINDOW >> 8, 0x00 /* public own address */,
                     0x00 /* accept all */ };
    int st = hci_cmd(fd, OP_LE_SET_SCAN_PARAMS, p, sizeof p);
    if (st < 0) return -1;
    if (st != 0) fprintf(stderr, "[blesens] scan parameters: status 0x%02X (scan in use by another?)\n", st);
    st = scan_enable(fd, 1);
    if (st < 0) return -1;
    if (st == 0x0C)        /* Command Disallowed: another scan runs; its reports reach us too */
        fprintf(stderr, "[blesens] scan already running elsewhere: listening along\n");
    else if (st != 0) {
        fprintf(stderr, "[blesens] scan enable: status 0x%02X\n", st);
        errno = EIO;
        return -1;
    }
    return 0;
}

static void * hci_thread(void * arg) {
    (void)arg;
    int fd = -1, backoff = 5, restarts = 0;
    time_t next_try = 0, last_adv = 0, last_up = 0;
    char msg[96];
    for (;;) {
        time_t now = time(NULL);
        if (!g_enabled) {
            if (fd >= 0) {
                scan_enable(fd, 0);
                close(fd);
                fd = -1;
                fprintf(stderr, "[blesens] scan stopped\n");
            }
            set_status("");
            sleep(1);
            continue;
        }
        if (fd < 0) {
            if (now < next_try) { sleep(1); continue; }
            fd = hci_open();
            if (fd < 0) {
                snprintf(msg, sizeof msg, tr("Geen Bluetooth (hci0): %s", "No Bluetooth (hci0): %s"), strerror(errno));
                set_status(msg);
                fprintf(stderr, "[blesens] %s\n", msg);
                next_try = now + 60;
                continue;
            }
            int rc = scan_setup(fd);
            if (rc < 0 && errno == ENETDOWN && now - last_up > 60) {
                /* the controller is down (powered off): bring it up once a
                 * minute at most, as `hciconfig hci0 up` does, and retry */
                last_up = now;
                if (ioctl(fd, HCIDEVUP, HCI_DEV) == 0 || errno == EALREADY) {
                    fprintf(stderr, "[blesens] hci0 was down: brought up\n");
                    rc = scan_setup(fd);
                }
            }
            if (rc < 0) {
                snprintf(msg, sizeof msg, tr("Scannen lukt niet: %s (opnieuw over %d s)",
                                             "Cannot scan: %s (retry in %d s)"), strerror(errno), backoff);
                set_status(msg);
                fprintf(stderr, "[blesens] %s\n", msg);
                close(fd);
                fd = -1;
                next_try = now + backoff;
                if (backoff < 300) backoff *= 2;
                continue;
            }
            fprintf(stderr, "[blesens] passive scan on hci0 (interval %d ms, window %d ms)\n",
                    SCAN_INTERVAL * 5 / 8, SCAN_WINDOW * 5 / 8);
            set_status("");
            backoff = 5;
            last_adv = now;
        }
        struct pollfd p = { fd, POLLIN, 0 };
        int r = poll(&p, 1, 1000);
        if (r > 0) {
            uint8_t b[260];
            ssize_t n = read(fd, b, sizeof b);
            if (n <= 0) {
                if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
                /* the adapter went away (reset, rfkill): open it again */
                fprintf(stderr, "[blesens] read: %s, reopening\n", n < 0 ? strerror(errno) : "eof");
                close(fd);
                fd = -1;
                next_try = time(NULL) + 5;
                continue;
            }
            now = time(NULL);
            if (ble_hci_parse(b, (size_t)n, ingest_cb, &now) > 0) last_adv = now;
        }
        now = time(NULL);
        if (now - last_adv > SILENCE_RESTART) {
            /* no report for a minute: someone (bluetoothd, a reset) may
             * have stopped the scan; set it up again */
            restarts++;
            fprintf(stderr, "[blesens] no reports for %d s: scan set up again (%d)\n", SILENCE_RESTART, restarts);
            if (scan_setup(fd) < 0) { close(fd); fd = -1; next_try = now + 5; }
            last_adv = now;
        }
    }
    return NULL;
}
#endif /* BLESENS_HCI */

/* ------------------------------------------------------------ start */

int blesens_available(void) {
#ifdef TOON1
    return 0;                    /* the Toon 1 has no Bluetooth */
#else
    return platform_is_retoon();
#endif
}

void blesens_set_enabled(int on) {
    on = on ? 1 : 0;
    settings.ble_enabled = on;
    settings_save();
    g_enabled = on && blesens_available();
}

#ifdef SIM
/* Sim: SIM_BLE=<hcidump --raw capture> and/or SIM_BLE_SYNTH=1 (sensors of
 * every kind, of different ages). Fed once at start; switches the feature on. */
static void sim_adv(const char * addr, const char * hex, int rssi, long age) {
    uint8_t d[40];
    size_t n = 0;
    for (const char * p = hex; p[0] && p[1] && n < sizeof d; ) {
        if (*p == ' ') { p++; continue; }
        unsigned v;
        if (sscanf(p, "%2x", &v) != 1) break;
        d[n++] = (uint8_t)v;
        p += 2;
    }
    ble_adv_t a;
    memset(&a, 0, sizeof a);
    ble_addr_parse(addr, a.addr);
    a.addr_type = 1;
    a.rssi = (int8_t)rssi;
    a.len = (uint8_t)n;
    a.data = d;
    ingest_at(&a, time(NULL) - age);
}
static void sim_feed(void) {
    const char * path = getenv("SIM_BLE");
    if (path) {
        FILE * f = fopen(path, "r");
        if (f) {
            uint8_t b[300];
            size_t n;
            int k = 0;
            time_t now = time(NULL);
            while ((n = ble_hcidump_next(f, b, sizeof b)) > 0) {
                ble_hci_parse(b, n, ingest_cb, &now);
                k++;
            }
            fclose(f);
            fprintf(stderr, "[blesens] sim: %d packets from %s\n", k, path);
        } else perror(path);
    }
    if (getenv("SIM_BLE_SYNTH")) {
        sim_adv("7C:C6:B6:61:2A:10", "020106 0D16D2FC4400050159 2E37 45D300 0A09534255485432303030", -58, 12);  /* Shelly BLU H&T 21.1 */
        sim_adv("A4:C1:38:5E:21:07", "020106 10161A18A4C1385E2107 00C3 3C 4E 0B86 21", -71, 40);              /* ATC 19.5 */
        sim_adv("A4:C1:38:9B:04:C2", "020106 12161A18C2049B38C1A4 5A08 0A16 7A0B 50 07 04", -77, 150);       /* PVVX 21.38 */
        sim_adv("A4:C1:38:AA:31:F0", "020106 0D09475648353037355F31463030 09FF88EC00 02FF62 5900", -84, 300);  /* Govee 19.6 */
        sim_adv("D7:22:9C:41:0A:5E", "020106 09163DFD5400D80592 31", -88, 75);                                 /* SwitchBot 18.5 */
        sim_adv("38:39:8F:70:11:2C", "020106 0A16D2FC44001F01643A01", -63, 95);                               /* BLU Button press */
        sim_adv("38:39:8F:70:5A:91", "020106 1116D2FC4400220164 05803801 2D01 3F0000", -69, 20);              /* BLU Door/Window open */
        sim_adv("38:39:8F:70:5A:92", "020106 0E16D2FC41A1B2C3D4E5F60011223344", -90, 5);                     /* encrypted */
        sim_adv("38:39:8F:70:6C:03", "020106 0E16D2FC4400420164 05102700 2101", -74, 30);                    /* BLU Motion */
        sim_adv("38:39:8F:70:7D:44", "020106 1016D2FC4400 0A 0164 3A00 3A00 3A02 3A00", -66, 400);          /* RC Button 4 */
        sim_adv("A4:C1:38:00:77:01", "020106 10161A18A4C138007701 00D2 30 41 0B54 02", -92, 7200);            /* old: 2 h */
    }
}
#endif

void blesens_start(void) {
    static int started = 0;
    if (started) return;
    started = 1;
    picks_load();
#ifdef SIM
    if (getenv("SIM_BLE") || getenv("SIM_BLE_SYNTH")) settings.ble_enabled = 1;
#endif
    g_enabled = settings.ble_enabled && blesens_available();
    if (!blesens_available()) return;
    g_started = time(NULL);
    pause_load();
    lv_timer_create(ui_timer_cb, 300, NULL);
#ifdef SIM
    sim_feed();
#endif
#ifdef BLESENS_HCI
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 64 * 1024);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&th, &at, hci_thread, NULL) != 0)
        fprintf(stderr, "[blesens] thread: %s\n", strerror(errno));
    pthread_attr_destroy(&at);
#endif
    fprintf(stderr, "[blesens] %s\n", g_enabled ? "on" : "off (Instellingen -> Bluetooth-sensoren)");
}
