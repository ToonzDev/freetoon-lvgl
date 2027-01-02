/* Today's solar production and the house's own use: see day_totals.h. */
#include "day_totals.h"
#include "day_balance.h"
#include "energy.h"
#include "solar_rrd.h"
#include "meteradapter.h"
#include "settings.h"
#include "tile_ext.h"
#include "hist.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TICK_S        30
#define MIDNIGHT_S    900      /* the counters may be taken as "at 00:00" this long after it (a source that was away) */
#define HIST_RETRY_S  600

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int        g_day = -1;          /* the day g_at0 belongs to (year * 1000 + day of the year) */
static day_regs_t g_at0;               /* the counters at 00:00 */
static char       g_src[40];           /* the meter they were read from (energy_readings) */
static int        g_have;              /* g_at0 is valid for g_day */
static day_hold_t g_hold = { NAN, NAN };
static double     g_adapter_sun = NAN; /* only the meter adapter's solar meter: its counter from the history */
static double     g_hist_sun = -1;     /* made today according to the history, Wh; -1 = not known */
static int        g_hist_day = -1;
static day_totals_t g_m = { -1, -1, -1, -1 };     /* the master's (client Toon) */
static time_t     g_m_at;
static int        g_m_batt;

static int day_of(time_t t, long * midnight) {
    struct tm tm;
    localtime_r(&t, &tm);
    int day = (tm.tm_year + 1900) * 1000 + tm.tm_yday;
    if (midnight) {
        tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
        tm.tm_isdst = -1;
        *midnight = (long)mktime(&tm);
    }
    return day;
}

/* ---- the counters now ------------------------------------------------------ */
static void regs_now(day_regs_t * r, const char ** src) {
    energy_readings_t e;
    r->in_nt = r->in_lt = r->out_nt = r->out_lt = r->sun = NAN;
    *src = "";
    if (energy_readings(&e)) {
        r->in_nt = e.elec_normal_wh;  r->in_lt = e.elec_low_wh;
        r->out_nt = e.prod_normal_wh; r->out_lt = e.prod_low_wh;
        if (e.source) *src = e.source;
    }
    double t;
    if (solar_rrd_total_wh(&t)) r->sun = t;
    else {
        pthread_mutex_lock(&g_mu);
        r->sun = g_adapter_sun;
        pthread_mutex_unlock(&g_mu);
    }
}

/* ---- the file --------------------------------------------------------------- */
static const char * file_path(void) {
    static char buf[256];
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) { snprintf(buf, sizeof buf, "%s/freetoon_daytotals.txt", d); return buf; }
    return "/mnt/data/freetoon_daytotals.txt";
}
/* "<day> <import nt> <lt> <export nt> <lt> <sun> <meter>", -1 = not known */
static double from_file(double v) { return v < 0 ? NAN : v; }
static double to_file(double v)   { return isnan(v) ? -1.0 : v; }
static int file_load(int day, day_regs_t * r, char * src, size_t n) {
    FILE * f = fopen(file_path(), "r");
    if (!f) return 0;
    char line[256];
    int d = 0, off = 0, ok = 0;
    if (fgets(line, sizeof line, f) &&
        sscanf(line, "%d %lf %lf %lf %lf %lf %n", &d, &r->in_nt, &r->in_lt, &r->out_nt, &r->out_lt, &r->sun, &off) == 6 &&
        off > 0 && d == day) {
        line[strcspn(line, "\r\n")] = 0;
        snprintf(src, n, "%s", line + off);
        r->in_nt = from_file(r->in_nt);   r->in_lt = from_file(r->in_lt);
        r->out_nt = from_file(r->out_nt); r->out_lt = from_file(r->out_lt);
        r->sun = from_file(r->sun);
        ok = 1;
    }
    fclose(f);
    return ok;
}
static void file_save(int day, const day_regs_t * r, const char * src) {
    char tmp[280];
    snprintf(tmp, sizeof tmp, "%s.tmp", file_path());
    FILE * f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%d %.1f %.1f %.1f %.1f %.1f %s\n", day, to_file(r->in_nt), to_file(r->in_lt),
            to_file(r->out_nt), to_file(r->out_lt), to_file(r->sun), src);
    if (fclose(f) == 0) rename(tmp, file_path());
    else remove(tmp);
}

/* ---- the thread --------------------------------------------------------------- */
static double hist_at(const char * series, long ts) {
    double v;
    return hist_value_at(series, "5yrhours", ts, &v, HIST_LOCAL) == 1 && v > 0 ? v : NAN;
}

static void use(int day, const day_regs_t * r, const char * src) {
    pthread_mutex_lock(&g_mu);
    g_day = day; g_at0 = *r; g_have = 1;
    g_hold = (day_hold_t){ NAN, NAN };
    snprintf(g_src, sizeof g_src, "%s", src);
    pthread_mutex_unlock(&g_mu);
}

/* The history's own answer for the panels: until the counter at 00:00 is known, and for a solar meter on the meter
 * adapter alone, whose counter only the history has. On the original software an HTTP call to hcb_rrd. */
static void sun_from_hist(int day, long midnight, long now) {
    double d = 0, latest = 0;
    int rc = hist_delta("elec_solar_quantity", "5yrhours", midnight, now, &d, &latest, HIST_LOCAL);
    pthread_mutex_lock(&g_mu);
    g_hist_day = day;
    g_hist_sun = rc > 0 ? d : -1;
    g_adapter_sun = rc > 0 && latest > 0 ? latest : NAN;
    pthread_mutex_unlock(&g_mu);
}

/* Every TICK_S: find the counters at 00:00 (once a day), and the panels' figure from the history while it is needed. */
static struct {
    int  seen;                                  /* the day of the previous tick, -1 = none yet */
    int  have;                                  /* today's counters at 00:00 are known */
    long hist_next, sun_next;
} g_tick = { -1, 0, 0, 0 };

static void day_tick(void) {
    time_t now = time(NULL);
    if (now < 1600000000L || settings.client_mode) return;             /* clock not set yet */
    long midnight;
    int day = day_of(now, &midnight);
    if (day != g_tick.seen) {
        g_tick.have = 0; g_tick.hist_next = 0; g_tick.sun_next = 0;
        if (g_tick.seen < 0) {                  /* the start: today's from the file */
            day_regs_t r; char src[40];
            if (file_load(day, &r, src, sizeof src)) { use(day, &r, src); g_tick.have = 1; }
        }
        g_tick.seen = day;
    }
    double t;
    int own = solar_rrd_total_wh(&t);
    if (!own && !meteradapter_have_solar() && !g_tick.have) return;    /* no panels: nothing to add up */

    if ((!own || !g_tick.have) && (long)now >= g_tick.sun_next) {
        sun_from_hist(day, midnight, (long)now);
        g_tick.sun_next = (long)now + (own ? 300 : 60);
    }
    if (g_tick.have) return;

    day_regs_t r;
    const char * src;
    regs_now(&r, &src);
    if (isnan(r.sun) || (isnan(r.in_nt) && isnan(r.in_lt))) return;    /* not everything is up yet */
    if ((long)now - midnight < MIDNIGHT_S) {
        use(day, &r, src);
        file_save(day, &r, src);
        g_tick.have = 1;
        fprintf(stderr, "[daytotals] counters at 00:00 from %s, panels %.0f Wh\n", src, r.sun);
    } else if ((long)now >= g_tick.hist_next) { /* started later today without a file */
        g_tick.hist_next = (long)now + HIST_RETRY_S;
        day_regs_t h = { hist_at("elec_quantity_nt", midnight), hist_at("elec_quantity_lt", midnight),
                         hist_at("elec_quantity_nt_produ", midnight), hist_at("elec_quantity_lt_produ", midnight),
                         hist_at("elec_solar_quantity", midnight) };
        if (!isnan(day_house_wh(&r, &h))) {
            use(day, &h, src);
            file_save(day, &h, src);
            g_tick.have = 1;
            fprintf(stderr, "[daytotals] counters at 00:00 from the history\n");
        }
    }
}

static void * day_thread(void * arg) {
    (void)arg;
    for (;; sleep(TICK_S)) day_tick();
    return NULL;
}

int day_totals_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, day_thread, NULL) != 0) return -1;
    pthread_detach(t);
    return 0;
}

/* ---- the answer ----------------------------------------------------------------- */
void day_totals_master(const day_totals_t * t, int battery) {
    pthread_mutex_lock(&g_mu);
    g_m = *t;
    g_m_batt = battery;
    g_m_at = time(NULL);
    pthread_mutex_unlock(&g_mu);
}

int day_totals_battery(void) {
    if (tile_ext_kind(TILE_EXT_EBAT) != TEXT_NONE) return 1;
    pthread_mutex_lock(&g_mu);
    int b = settings.client_mode && g_m_batt;
    pthread_mutex_unlock(&g_mu);
    return b;
}

void day_totals_get(day_totals_t * out) {
    out->sun_kwh = out->house_kwh = out->in_kwh = out->out_kwh = -1;
    time_t now = time(NULL);
#ifdef SIM
    /* SIM_DAYTOT="<house>,<sun>[,<bought>,<delivered>]" in kWh, -1 = not known */
    const char * sim = getenv("SIM_DAYTOT");
    if (sim) { sscanf(sim, "%f,%f,%f,%f", &out->house_kwh, &out->sun_kwh, &out->in_kwh, &out->out_kwh); return; }
#endif
    if (settings.client_mode) {
        pthread_mutex_lock(&g_mu);
        if (g_m_at && now - g_m_at < 300) *out = g_m;
        pthread_mutex_unlock(&g_mu);
        return;
    }
    int day = day_of(now, NULL);
    day_regs_t r;
    const char * src;
    regs_now(&r, &src);
    pthread_mutex_lock(&g_mu);
    double sun = NAN, house = NAN, in = NAN, back = NAN;
    if (g_have && g_day == day) {
        if (!isnan(g_at0.sun)) sun = day_rise(r.sun, g_at0.sun);
        if (!strcmp(src, g_src)) {                          /* another meter since 00:00: not known */
            house = day_house_hold(&g_hold, &r, &g_at0);
            in = day_rise2(r.in_nt, r.in_lt, g_at0.in_nt, g_at0.in_lt);
            back = day_rise2(r.out_nt, r.out_lt, g_at0.out_nt, g_at0.out_lt);
        }
    }
    if (isnan(sun) && g_hist_day == day && g_hist_sun >= 0) sun = g_hist_sun;
    pthread_mutex_unlock(&g_mu);
    if (!isnan(sun)) out->sun_kwh = (float)(sun / 1000.0);
    if (!isnan(in)) out->in_kwh = (float)(in / 1000.0);
    if (!isnan(back)) out->out_kwh = (float)(back / 1000.0);
    if (!isnan(house) && !day_totals_battery()) out->house_kwh = (float)(house / 1000.0);
}
