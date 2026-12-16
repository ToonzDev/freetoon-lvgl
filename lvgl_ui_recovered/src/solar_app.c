/* Solar production from a marketplace app - see solar_app.h. */
#include "solar_app.h"
#include "minijson.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static solar_app_state_t g_st[SOLAR_APP_SLOTS];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

#define SOLAR_APP_POST_STALE_S  600          /* no post for 10 min: the app is gone */
#define SOLAR_APP_OK_KEEP_S     (24 * 3600)  /* inverters sleep at night: keep the source a day */
#define SOLAR_APP_POWER_FRESH_S 300          /* older reading: power counts as 0 */

static int slot_ok(int slot) { return slot >= 1 && slot <= SOLAR_APP_SLOTS; }

int solar_app_post(const char * json) {
    solar_app_state_t n;
    memset(&n, 0, sizeof n);
    double v;
    if (!mj_str(json, "app", n.app, sizeof n.app) || !n.app[0]) return -1;
    int slot = 1;
    if (mj_num(json, "slot", &v)) {
        if (v < 1 || v > SOLAR_APP_SLOTS || v != (int)v) return -1;
        slot = (int)v;
    }
    mj_str(json, "brand", n.brand, sizeof n.brand);
    n.ok = mj_bool(json, "ok");
    n.power_w  = mj_num(json, "power_w", &v)  && v >= 0 && v < 1e6  ? v : 0;
    n.today_wh = mj_num(json, "today_wh", &v) && v >= 0 && v < 1e7  ? v : -1;
    n.total_wh = mj_num(json, "total_wh", &v) && v >= 0 && v < 1e12 ? v : -1;
    mj_str(json, "msg", n.msg, sizeof n.msg);
    for (char * c = n.msg; *c; c++) if ((unsigned char)*c < 0x20) *c = ' ';
    time_t now = time(NULL);

    pthread_mutex_lock(&g_mu);
    solar_app_state_t * s = &g_st[slot - 1];
    int first = !s->last_ok && n.ok;
    int changed = strcmp(s->app, n.app) || strcmp(s->brand, n.brand) ||
                  s->ok != n.ok || (!n.ok && strcmp(s->msg, n.msg));
    n.last_post = now;
    /* another inverter type (brand) starts without the old one's last reading */
    n.last_ok = n.ok ? now : (strcmp(s->brand, n.brand) ? 0 : s->last_ok);
    if (!n.ok) {          /* keep the last reading's totals (same inverter) for the page */
        n.today_wh = n.last_ok ? s->today_wh : -1;
        n.total_wh = n.last_ok ? s->total_wh : -1;
        n.power_w = 0;
    }
    *s = n;
    pthread_mutex_unlock(&g_mu);

    if (first || changed) {
        char tag[48];
        snprintf(tag, sizeof tag, slot > 1 ? "%s#%d" : "%s", n.app, slot);
        if (n.ok) fprintf(stderr, "[solar] %s/%s: %.0f W, today %.0f Wh, total %.0f Wh\n",
                          tag, n.brand[0] ? n.brand : "-", n.power_w, n.today_wh, n.total_wh);
        else fprintf(stderr, "[solar] %s/%s: no reading: %s\n", tag, n.brand[0] ? n.brand : "-", n.msg);
    }
    return 0;
}

void solar_app_get(int slot, solar_app_state_t * out) {
    if (!slot_ok(slot)) { memset(out, 0, sizeof *out); return; }
    pthread_mutex_lock(&g_mu);
    *out = g_st[slot - 1];
    pthread_mutex_unlock(&g_mu);
}

/* callers hold g_mu */
static int active_locked(const solar_app_state_t * s, time_t now) {
    return s->brand[0] && s->last_post && now - s->last_post < SOLAR_APP_POST_STALE_S &&
           s->last_ok && now - s->last_ok < SOLAR_APP_OK_KEEP_S;
}
static float power_locked(const solar_app_state_t * s, time_t now) {
    return (s->ok && now - s->last_ok < SOLAR_APP_POWER_FRESH_S) ? (float)s->power_w : 0.0f;
}

int solar_app_slot_active(int slot) {
    if (!slot_ok(slot)) return 0;
    time_t now = time(NULL);
    pthread_mutex_lock(&g_mu);
    int a = active_locked(&g_st[slot - 1], now);
    pthread_mutex_unlock(&g_mu);
    return a;
}

int solar_app_active(void) {
    for (int i = 1; i <= SOLAR_APP_SLOTS; i++)
        if (solar_app_slot_active(i)) return 1;
    return 0;
}

int solar_app_slot_posting(int slot) {
    if (!slot_ok(slot)) return 0;
    time_t now = time(NULL);
    pthread_mutex_lock(&g_mu);
    int p = g_st[slot - 1].last_post && now - g_st[slot - 1].last_post < SOLAR_APP_POST_STALE_S;
    pthread_mutex_unlock(&g_mu);
    return p;
}

float solar_app_slot_power_w(int slot) {
    if (!slot_ok(slot)) return 0.0f;
    time_t now = time(NULL);
    pthread_mutex_lock(&g_mu);
    float w = active_locked(&g_st[slot - 1], now) ? power_locked(&g_st[slot - 1], now) : 0.0f;
    pthread_mutex_unlock(&g_mu);
    return w;
}

float solar_app_power_w(void) {
    float w = 0.0f;
    for (int i = 1; i <= SOLAR_APP_SLOTS; i++) w += solar_app_slot_power_w(i);
    return w;
}
