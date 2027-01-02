/*
 * client_link — slave-mode bridge to a master Toon.
 *
 * Reads: a background thread holds open `curl -N` against the master's
 * Server-Sent-Events endpoint (GET /api/state/stream, PWA port 10081) and
 * copies each pushed JSON frame into the shared toon_state / ha_state / ...
 * structs that the LVGL screens already read (client_link_apply_state). A
 * stock Toon master (no FreeToon) is polled over its port-80 HTTP instead
 * (happ_thermstat, happ_pwrusage, hcb_rrd: poll_stock_master). The local
 * meter / boiler integrations do not run on a client (main.c).
 *
 * Writes: the control helpers POST JSON to the master's /api/... endpoints
 * (setpoint, program, heating, presets, schedule, hw/socket, zwave/switch,
 * inbox/delete) — the same ones the PWA uses — or, with a stock master, call
 * its happ_thermstat directly.
 *
 * The master host is taken from settings.master_host and validated to a safe
 * character set before being interpolated into the curl command line.
 */
#include "client_link.h"
#include "hist.h"
#include <math.h>
#include "i18n.h"
#include "shell_util.h"
#include "settings.h"
#include "boxtalk.h"
#include "setpoint_hold.h"
#include "http.h"
#include "homeassistant.h"
#include "homewizard.h"
#include "meteradapter.h"
#include "energy.h"
#include "day_totals.h"
#include "ventilation.h"
#include "weather.h"
#include "wastecollection.h"
#include "schedule.h"
#include "inbox.h"
#include "sound.h"
#include "calendar.h"
#include "domoticz.h"
#include "news.h"
#include "tile_slots.h"
#include "packages.h"
#include "screen_zwave.h"
#include "plugs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include <stdarg.h>

#define MASTER_PORT 10081
#define SSE_LINE_MAX (256 * 1024)   /* largest state frame taken from the master */

/* Host must be a bare IP/hostname (optionally :port) — reject anything that
 * could break out of the single-quoted curl argument. */
static int host_ok(const char * h) {
    if (!h || !*h) return 0;
    for (const char * p = h; *p; p++) {
        char c = *p;
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == ':'))
            return 0;
    }
    return 1;
}

/* ---- the master's web login ----
 * A master with a web password (Settings > Webtoegang) redirects every API
 * request to /login. The client then signs in with the master's credentials
 * (Settings > Clientmodus) and keeps the session cookie in a jar on tmpfs; all
 * requests to a FreeToon master carry it. A redirect later on (session
 * expired, password changed) triggers a new sign-in. */
static const char * cl_tmpdir(void) {
    return access("/var/volatile/tmp", W_OK) == 0 ? "/var/volatile/tmp" : "/tmp";
}

/* The jar sits in /var/volatile/tmp like our other temp files: /tmp is a
 * broken link on some Toons, and then the session cookie was never kept. */
static const char * master_jar(void) {
    static char jar[64];
    if (!jar[0]) snprintf(jar, sizeof jar, "%s/ft_master_cookies", cl_tmpdir());
    return jar;
}
static pthread_mutex_t g_login_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_login_warned = 0;

static void form_enc(char * out, size_t outsz, const char * s) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; s && *s && o + 4 < outsz; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else { out[o++] = '%'; out[o++] = hex[c >> 4]; out[o++] = hex[c & 15]; }
    }
    out[o] = 0;
}

/* The response is the master's login or set-password form. */
static int is_login_page(const char * body) {
    return strstr(body, "action=/login") || strstr(body, "action=/set-password");
}

/* Signs in on the master. Returns 0 when a session cookie was obtained. The
 * credentials go to curl on stdin, so they never show up in a process list. */
static int master_login(void) {
    if (!host_ok(settings.master_host)) return -1;
    if (!settings.master_web_pass[0]) {
        if (!g_login_warned++)
            fprintf(stderr, "[client_link] master %s requires its web login — enter its "
                            "password in Settings > Client mode\n", settings.master_host);
        return -1;
    }
    pthread_mutex_lock(&g_login_mu);
    char cmd[256];
    snprintf(cmd, sizeof cmd,
        "curl -s -m 8 -o /dev/null -c %s --data-binary @- "
        "'http://%s:%d/login' 2>/dev/null", master_jar(), settings.master_host, MASTER_PORT);
    int ok = 0;
    FILE * f = popen(cmd, "w");
    if (f) {
        char u[100], p[100];
        form_enc(u, sizeof u, settings.master_web_user[0] ? settings.master_web_user : "admin");
        form_enc(p, sizeof p, settings.master_web_pass);
        fprintf(f, "user=%s&pass=%s", u, p);
        pclose(f);
        /* A wrong password returns the form again, without a cookie. */
        FILE * j = fopen(master_jar(), "r");
        if (j) {
            char line[256];
            while (!ok && fgets(line, sizeof line, j)) ok = strstr(line, "ft_sess") != NULL;
            fclose(j);
        }
    }
    pthread_mutex_unlock(&g_login_mu);
    if (ok) { g_login_warned = 0; fprintf(stderr, "[client_link] signed in on master %s\n", settings.master_host); }
    else if (!g_login_warned++)
        fprintf(stderr, "[client_link] sign-in on master %s failed — check the username "
                        "and password in Settings > Client mode\n", settings.master_host);
    return ok ? 0 : -1;
}

/* Check a master before Client mode is saved (Settings > Clientmodus,
 * "Toepassen"): FreeToon's web port answering, then its login with these
 * credentials (own cookie file, the running link is left alone), else a
 * stock Toon's happ_thermstat on port 80. Blocks up to ~15 s: call it off
 * the UI thread. Returns CL_CHECK_*; `msg` gets one line for the screen. */
int client_link_check_master(const char * host, const char * user, const char * pass,
                             char * msg, size_t n) {
    if (!host || !host_ok(host)) {
        snprintf(msg, n, "%s", tr("Ongeldig master-adres.", "Invalid master address."));
        return CL_CHECK_UNREACHABLE;
    }
    char cmd[320], code[8] = "";
    snprintf(cmd, sizeof cmd,
        "curl -s -m 5 -o /dev/null -w '%%{http_code}' 'http://%s:%d/api/state' 2>/dev/null",
        host, MASTER_PORT);
    FILE * f = popen(cmd, "r");
    if (f) { if (!fgets(code, sizeof code, f)) code[0] = 0; pclose(f); }
    int http = atoi(code);
    if (http == 200) {
        snprintf(msg, n, tr("FreeToon-master %s gevonden (zonder login).", "FreeToon master %s found (no login)."), host);
        return CL_CHECK_OK;
    }
    if (http > 0) {                                   /* FreeToon, behind its login */
        if (!pass || !pass[0]) {
            snprintf(msg, n, "%s", tr("De master vraagt een login: vul gebruiker en wachtwoord in.",
                                      "The master asks for a login: fill in user and password."));
            return CL_CHECK_BAD_LOGIN;
        }
        const char * jar = "/var/volatile/tmp/ft_master_check";
        unlink(jar);
        snprintf(cmd, sizeof cmd,
            "curl -s -m 8 -o /dev/null -c %s --data-binary @- 'http://%s:%d/login' 2>/dev/null",
            jar, host, MASTER_PORT);
        int ok = 0;
        FILE * w = popen(cmd, "w");
        if (w) {
            char u[100], p[100];
            form_enc(u, sizeof u, (user && user[0]) ? user : "admin");
            form_enc(p, sizeof p, pass);
            fprintf(w, "user=%s&pass=%s", u, p);
            pclose(w);
            FILE * j = fopen(jar, "r");
            if (j) {
                char line[256];
                while (!ok && fgets(line, sizeof line, j)) ok = strstr(line, "ft_sess") != NULL;
                fclose(j);
            }
        }
        unlink(jar);
        if (ok) {
            snprintf(msg, n, tr("Ingelogd op FreeToon-master %s.", "Signed in on FreeToon master %s."), host);
            return CL_CHECK_OK;
        }
        snprintf(msg, n, "%s", tr("Inloggen op de master mislukt: controleer gebruiker en wachtwoord "
                                  "(Webtoegang op de master; hoofdletters tellen mee).",
                                  "Signing in on the master failed: check user and password "
                                  "(Web access on the master; case matters)."));
        return CL_CHECK_BAD_LOGIN;
    }
    char url[256], buf[512];
    snprintf(url, sizeof url, "http://%s:80/happ_thermstat?action=getThermostatInfo", host);
    if (http_fetch_to(url, buf, sizeof buf, 4) == 0 && strstr(buf, "currentTemp")) {
        snprintf(msg, n, tr("Standaard Toon %s gevonden (geen FreeToon): geen login nodig.",
                            "Stock Toon %s found (no FreeToon): no login needed."), host);
        return CL_CHECK_STOCK;
    }
    snprintf(msg, n, tr("Master %s niet bereikbaar.", "Master %s not reachable."), host);
    return CL_CHECK_UNREACHABLE;
}

/* GET from a FreeToon master with the session cookie; signs in and retries
 * once when the master answers with its login form. */
static int master_get(const char * url, char * buf, size_t sz) {
    if (http_fetch_cookies(url, master_jar(), buf, sz) != 0) return -1;
    if (!is_login_page(buf)) return 0;
    if (master_login() != 0) return -1;
    return http_fetch_cookies(url, master_jar(), buf, sz) == 0 && !is_login_page(buf) ? 0 : -1;
}

/* History from a FreeToon master that has its web login on: GET /api/rrd?qs
 * with the session cookie (signs in when needed). stats.c tries without a
 * login first. qs is a getRrdData query string (no quotes: it goes into the
 * curl command line, and http_fetch_cookies refuses quotes anyway). */
int client_link_master_rrd(const char * qs, char * out, size_t sz) {
    if (!qs || !out || sz < 16 || !host_ok(settings.master_host)) return -1;
    char url[640];
    int w = snprintf(url, sizeof url, "http://%s:%d/api/rrd?%s", settings.master_host, MASTER_PORT, qs);
    if (w <= 0 || (size_t)w >= sizeof url) return -1;
    return master_get(url, out, sz);
}

/* ---- tiny JSON field extractors (flat object, known keys) ---- */
static int jnum(const char * j, const char * key, double * out) {
    char pat[48];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char * p = strstr(j, pat);
    if (!p) return 0;
    *out = strtod(p + strlen(pat), NULL);
    return 1;
}
static int jint(const char * j, const char * key, int * out) {
    double d; if (!jnum(j, key, &d)) return 0; *out = (int)d; return 1;
}
static int jstr(const char * j, const char * key, char * out, size_t n) {
    char pat[48];
    snprintf(pat, sizeof pat, "\"%s\":\"", key);
    const char * p = strstr(j, pat);
    if (!p) return 0;
    p += strlen(pat);
    size_t i = 0;
    while (*p && *p != '"' && i < n - 1) out[i++] = *p++;
    out[i] = 0;
    return 1;
}

/* Find the array body for `"key":[ ... ]`. Returns a pointer one past the `[`
 * on success (so the caller can walk through `{` ... `}` objects), or NULL. */
static const char * find_array(const char * j, const char * key) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":[", key);
    const char * p = strstr(j, pat);
    return p ? p + strlen(pat) : NULL;
}

/* Walk one `{...}` object starting at `*pp`; on return *pp points to the
 * char after the closing `}`. Copies the object body (without braces) into
 * `out` so the caller can use jnum/jint/jstr on a self-contained substring.
 * Returns 0 if there's no object at `*pp`. */
static int walk_object(const char ** pp, char * out, size_t outsz) {
    const char * p = *pp;
    while (*p && (*p == ',' || *p == ' ')) p++;
    if (*p != '{') return 0;
    const char * obj = p++;
    int depth = 1;
    while (*p && depth > 0) {
        if (*p == '{') depth++;
        else if (*p == '}') depth--;
        p++;
    }
    size_t n = (size_t)(p - obj);
    if (n >= outsz) n = outsz - 1;
    memcpy(out, obj, n);
    out[n] = 0;
    *pp = p;
    return 1;
}

/* A client with a source of its own for a list (its own Domoticz login,
 * news, calendar, marketplace apps, MQTT banners) keeps its own list: the
 * master's frames would overwrite it every few seconds and the two would
 * alternate (seen with Domoticz once the frames came in whole). The
 * master's list fills what the client does not have. The settings and lists
 * asked before each block below (own calendar, news, ...) tell which it is. */

/* The master sends its weather texts in ITS language: wind codes ("ZW" / "SW")
 * and day labels ("ma 13-5" / "Mon 13-5"). Put them in this Toon's language
 * (same mapping as weather.c; the UI restarts on a language change). */
static void wx_wind_localise(char * dir) {
    int en = settings.language == LANG_EN;
    for (; dir && *dir; dir++) {
        if (en)  { if (*dir == 'O') *dir = 'E'; else if (*dir == 'Z') *dir = 'S'; }
        else     { if (*dir == 'E') *dir = 'O'; else if (*dir == 'S') *dir = 'Z'; }
    }
}
static void wx_day_localise(char * day, size_t n) {
    static const char * const nl[7] = { "zo","ma","di","wo","do","vr","za" };
    static const char * const en[7] = { "Sun","Mon","Tue","Wed","Thu","Fri","Sat" };
    size_t w = 0;
    while (day[w] && day[w] != ' ') w++;
    for (int i = 0; i < 7; i++) {
        if ((strlen(nl[i]) == w && strncmp(day, nl[i], w) == 0) ||
            (strlen(en[i]) == w && strncmp(day, en[i], w) == 0)) {
            char rest[16];
            snprintf(rest, sizeof rest, "%s", day + w);
            snprintf(day, n, "%s%s", i18n_day_short(i), rest);
            return;
        }
    }
}

void client_link_apply_state(const char * j) {
    if (!j || *j != '{') return;

    /* The doorbell fields are this Toon's own UI state: doorbell_live says
     * "my overlay is open, keep fetching frames" and doorbell_seq opens the
     * overlay. Taking the master's values over would stop the live frames
     * within seconds (the master's overlay is closed), and the overlay would
     * open whenever the master's counter differs from ours. A client rings
     * through its own Home Assistant settings, like any Toon.
     * They are never written here, not even briefly: the UI thread polls
     * doorbell_seq every 200 ms, and a moment with the master's value in it
     * was enough to open the overlay. */
    #define STATE_OWN(p) ((const void *)(p) == (const void *)&ha_state.doorbell_seq || \
                          (const void *)(p) == (const void *)&ha_state.doorbell_live)

    /* ---- scalars: expand state_fields.def with macros that parse JSON ---- */
    #define STATE_NUM(g, f, jname, fmt)  do { double _d; (void)fmt; \
        if (jnum(j, #jname, &_d)) { \
            if ((const void *)&g.f == (const void *)&toon_state.setpoint) setpoint_report((float)_d); \
            else g.f = (float)_d; } } while (0);
    #define STATE_INT(g, f, jname)       do { int _v; \
        if (!STATE_OWN(&g.f) && jint(j, #jname, &_v)) g.f = _v; } while (0);
    /* Weather texts are in the language of the Toon that made them: once this Toon has its
     * own (its weather thread runs in client mode too), the master's copy would put e.g. the
     * Dutch report over this Toon's English translation on every frame. */
    #define STATE_SKIP_STR(p) ( \
        (((const void *)(p) == (const void *)weather_state.weatherreport_title || \
          (const void *)(p) == (const void *)weather_state.weatherreport_text) && weather_own_report()) || \
        ((const void *)(p) == (const void *)weather_state.current_desc && weather_own_desc()))
    #define STATE_STR(g, f, jname)       do { if (!STATE_SKIP_STR(g.f)) jstr(j, #jname, (char *)g.f, sizeof g.f); } while (0);
    #include "state_fields.def"
    #undef STATE_NUM
    #undef STATE_INT
    #undef STATE_STR
    #undef STATE_OWN
    #undef STATE_SKIP_STR

    /* One flame at a time: hot water wins (as burnerInfo). A ReToon master
     * before f4d1ca9 sends burner_on and dhw_on both set during a tap. */
    if (toon_state.dhw_on) toon_state.burner_on = 0;

    /* ---- today's electricity / gas as the master shows them (day_kwh,
     * day_gas; a master from before 1.0.29 does not send them). On a client,
     * energy_elec_today_kwh() / energy_gas_today_m3() take these first. */
    {
        double d;
        double dk = -1, dg = -1;
        if (jnum(j, "day_kwh", &d) && d >= 0) dk = d;
        if (jnum(j, "day_gas", &d) && d >= 0) dg = d;
        energy_master_today(dk, dg);
        day_totals_t t = { -1, -1, -1, -1 };    /* made by the panels / used by the house (1.0.50 and later) */
        if (jnum(j, "day_solar", &d) && d >= 0) t.sun_kwh = (float)d;
        if (jnum(j, "day_house", &d) && d >= 0) t.house_kwh = (float)d;
        if (jnum(j, "day_in", &d) && d >= 0)    t.in_kwh = (float)d;      /* bought / delivered (1.0.55 and later) */
        if (jnum(j, "day_out", &d) && d >= 0)   t.out_kwh = (float)d;
        day_totals_master(&t, jnum(j, "home_batt", &d) && d > 0);
    }

    /* ---- the master's water (pwa_server.c: energy.h's one source there;
     * a master from before that sends its HomeWizard values under the same
     * names, without day_water). Into energy.c, not hw_state: this Toon's
     * own water poller does not run in client mode. */
    {
        int c, sa = 0, sg = 0;
        double d, tot = 0, lpm = 0, sl = 0, day = -1;
        if (jint(j, "water_connected", &c)) {
            if (jnum(j, "water_total_m3", &d))       tot = d;
            if (jnum(j, "water_lpm", &d))            lpm = d;
            if (jnum(j, "water_session_l", &d))      sl = d;
            if (jnum(j, "day_water", &d) && d >= 0)  day = d;
            jint(j, "water_session_active", &sa);
            jint(j, "water_session_age_s", &sg);
            energy_master_water(c, tot, (float)lpm, (float)sl, sa, sg, day);
        }
    }

    /* ---- weather hourly forecast array ---- */
    {
        const char * p = find_array(j, "wx_hours");
        int idx = 0;
        char obj[160];
        while (p && idx < WEATHER_FORECAST_HOURS && walk_object(&p, obj, sizeof obj)) {
            weather_hour_t * h = &weather_state.hours[idx];
            double d; int v;
            jstr(obj, "label", h->label, sizeof h->label);
            if (jnum(obj, "temp", &d)) h->temperature = (float)d;
            if (jint(obj, "bft", &v))  h->wind_bft    = v;
            jstr(obj, "dir",  h->wind_dir, sizeof h->wind_dir);
            wx_wind_localise(h->wind_dir);
            jstr(obj, "icon", h->icon,     sizeof h->icon);
            idx++;
        }
        if (p) weather_state.hour_count = idx;
    }

    /* ---- weather daily forecast array ---- */
    {
        const char * p = find_array(j, "wx_days");
        int idx = 0;
        char obj[160];
        while (p && idx < WEATHER_FORECAST_DAYS && walk_object(&p, obj, sizeof obj)) {
            weather_day_t * dd = &weather_state.days[idx];
            double d; int v;
            jstr(obj, "day", dd->day, sizeof dd->day);
            wx_day_localise(dd->day, sizeof dd->day);
            if (jnum(obj, "min", &d))  dd->min_temp    = (float)d;
            if (jnum(obj, "max", &d))  dd->max_temp    = (float)d;
            if (jint(obj, "bft", &v))  dd->wind_bft    = v;
            if (jint(obj, "rain", &v)) dd->rain_chance = v;
            jstr(obj, "dir",  dd->wind_dir, sizeof dd->wind_dir);
            wx_wind_localise(dd->wind_dir);
            jstr(obj, "icon", dd->icon,     sizeof dd->icon);
            idx++;
        }
        if (p) weather_state.day_count = idx;
    }

    /* ---- next waste pickups array → waste_state.items[] ----
     * Not when this Toon has its own waste dates (an address of its own): the master's
     * list replaced them on every frame, and older masters send only the next 7 days, so
     * the waste tile dropped from four rows to one a few seconds after a start (.16, 20 Dec). */
    if (!waste_own_dates()) {
        const char * p = find_array(j, "wt_next");
        int idx = 0;
        char obj[120];
        while (p && idx < WASTE_TYPES && walk_object(&p, obj, sizeof obj)) {
            jstr(obj, "labels", waste_state.items[idx].label, sizeof waste_state.items[idx].label);
            jstr(obj, "date",   waste_state.items[idx].date,  sizeof waste_state.items[idx].date);
            idx++;
        }
        if (p) {
            /* Clear remaining slots so a shrinking list doesn't leave stale entries. */
            for (int i = idx; i < WASTE_TYPES; i++) {
                waste_state.items[i].label[0] = 0;
                waste_state.items[i].date[0]  = 0;
            }
            waste_state.connected = 1;
        }
    }
    if (!waste_own_dates()) {
        int v;
        if (jint(j, "waste_connected", &v)) waste_state.connected = v;
    }

    /* ---- HA lights array ---- */
    {
        const char * p = find_array(j, "ha_lights");
        int idx = 0;
        char obj[300];
        while (p && idx < HA_LIGHT_COUNT && walk_object(&p, obj, sizeof obj)) {
            ha_light_t * L = &ha_lights[idx];
            int v;
            jstr(obj, "id",   L->entity_id, sizeof L->entity_id);
            jstr(obj, "name", L->name,      sizeof L->name);
            jstr(obj, "area", L->area,      sizeof L->area);
            if (jint(obj, "on", &v)) L->on         = v;
            if (jint(obj, "av", &v)) L->available  = v;
            if (jint(obj, "br", &v)) L->brightness = v;
            idx++;
        }
        if (p) ha_light_count = idx;
    }

    /* ---- schedule entries ---- */
    /* Parsed aside and taken over in one go, only when it differs: an open
     * schedule screen redraws when schedule_entries change (#125). An empty
     * list is not taken (a master always has a program; one that has not
     * loaded it yet sends none), as client_link_schedule_load. */
    {
        const char * p = find_array(j, "schedule");
        int idx = 0;
        char obj[160];
        static schedule_entry_t tmp[SCHEDULE_MAX];   /* reader thread only */
        while (p && idx < SCHEDULE_MAX && walk_object(&p, obj, sizeof obj)) {
            schedule_entry_t * e = &tmp[idx];
            if (idx < schedule_count) *e = schedule_entries[idx];   /* a field left out keeps its value */
            else memset(e, 0, sizeof *e);
            int v;
            if (jint(obj, "s",  &v)) e->target_state = v;
            if (jint(obj, "sd", &v)) e->start_day    = v;
            if (jint(obj, "sh", &v)) e->start_hour   = v;
            if (jint(obj, "sm", &v)) e->start_min    = v;
            if (jint(obj, "ed", &v)) e->end_day      = v;
            if (jint(obj, "eh", &v)) e->end_hour     = v;
            if (jint(obj, "em", &v)) e->end_min      = v;
            idx++;
        }
        if (p) schedule_set_all(tmp, idx);
    }

    /* ---- inbox messages ---- */
    {
        const char * p = find_array(j, "inbox");
        /* the master's list goes to inbox.c, which shows it together with this Toon's own
         * messages (a notification sent to the client itself); static: one sync at a time */
        static inbox_msg_t mlist[INBOX_MAX];
        memset(mlist, 0, sizeof mlist);
        int idx = 0, v;
        char obj[700];
        while (p && idx < INBOX_MAX && walk_object(&p, obj, sizeof obj)) {
            inbox_msg_t * m = &mlist[idx];
            jstr(obj, "uuid", m->uuid,     sizeof m->uuid);
            jstr(obj, "type", m->type,     sizeof m->type);
            jstr(obj, "sub",  m->sub_type, sizeof m->sub_type);
            jstr(obj, "text", m->text,     sizeof m->text);

            if (strstr(m->text, "Service Center") || strstr(m->text, "Service center") ||
                strstr(m->text, "service center") || strstr(m->text, "ServiceCenter") ||
                strstr(m->type, "ServiceCenter") || strstr(m->sub_type, "ServiceCenter") ||
                (strstr(m->text, "vertrouwde") && strstr(m->text, "certificaten")) ||
                strstr(m->text, "webserver certificaten") ||
                strstr(m->text, "webcertificaten") ||
                (strcmp(m->type, "tsc") == 0 && strstr(m->text, "certificaten"))) {
                memset(m, 0, sizeof(*m));
                continue;
            }

            double d; if (jnum(obj, "ts",  &d)) m->creation_date = (long)d;
            if (jint(obj, "read", &v)) m->read = v;
            idx++;
        }
        if (p) sound_inbox_list(1, mlist, idx);   /* a new message of the master: a sound (ReToon) */
        if (p) inbox_set_master(mlist, idx);       /* read flags as the master has them; inbox.c counts unread */
    }

    /* ---- calendar events ---- */
    if (!(settings.calendar_enabled && (settings.calendar_ics_url[0] || settings.calendar_ha_entity[0])))
    {
        /* Parsed into a private buffer and handed to the UI thread with
         * calendar_publish(): this runs on the reader thread, and writing
         * calendar_state here raced the UI drawing the same strings.
         * The master always sends "cal" and "cal_connected" together. */
        static calendar_event_t cal_tmp[CAL_MAX];
        const char * p = find_array(j, "cal");
        int idx = 0, v;
        char obj[200];
        while (p && idx < CAL_MAX && walk_object(&p, obj, sizeof obj)) {
            calendar_event_t * e = &cal_tmp[idx];
            memset(e, 0, sizeof *e);
            jstr(obj, "date", e->date,    sizeof e->date);
            jstr(obj, "time", e->time,    sizeof e->time);
            jstr(obj, "sum",  e->summary, sizeof e->summary);
            int fd;
            e->feed = (jint(obj, "feed", &fd) && fd >= 0 && fd < CAL_FEEDS) ? (unsigned char)fd : 0;
            idx++;
        }
        if (p) calendar_publish(cal_tmp, idx, jint(j, "cal_connected", &v) ? v : 1);
        /* the master's colour and name per calendar (FreeToon 1.0.31+) */
        const char * q = find_array(j, "cal_feeds");
        if (q) {
            int nf = 0, ff[CAL_FEEDS], fv;
            unsigned int fc[CAL_FEEDS];
            static char fn[CAL_FEEDS][32];
            char fo[160], hex[8];
            while (nf < CAL_FEEDS && walk_object(&q, fo, sizeof fo)) {
                if (!jint(fo, "f", &fv)) continue;
                ff[nf] = fv;
                hex[0] = 0; jstr(fo, "c", hex, sizeof hex);
                fc[nf] = (unsigned int)strtoul(hex, NULL, 16);
                fn[nf][0] = 0; jstr(fo, "n", fn[nf], sizeof fn[nf]);
                nf++;
            }
            calendar_set_remote_feeds(nf, ff, fc, (const char (*)[32])fn);
        }
    }

    /* ---- news ticker (title + link + body + feed) ---- */
    if (!settings.news_enabled)
    {
        const char * p = find_array(j, "news");
        int idx = 0;
        char obj[NEWS_BODY_MAX + 400];   /* room for body + the other fields */
        char title[NEWS_TITLE_MAX], link[NEWS_LINK_MAX], body[NEWS_BODY_MAX];
        while (p && idx < NEWS_MAX_ITEMS && walk_object(&p, obj, sizeof obj)) {
            int feed = -1;
            jstr(obj, "t", title, sizeof title);
            jstr(obj, "u", link,  sizeof link);
            jstr(obj, "b", body,  sizeof body);
            jint(obj, "f", &feed);
            news_set_item_data(idx, title, link, body, feed);
            idx++;
        }
        if (p) news_set_count(idx);
    }

    /* ---- marketplace integrations (manifest + latest_value/subtitle) ----
     * Mirrors the master's whole g_integ[]. Plug-and-play: install on the
     * master => next SSE frame carries the new entry => tile_slots picks it
     * up => existing renderer paints the new tile without any rebuild. */
    if (tile_slots_own_app_count() <= 0)
    {
        const char * p = find_array(j, "integrations");
        static integration_meta_t tmp[MAX_INSTALLED_INTEGRATIONS];   /* ~50 KB: not on the stack */
        memset(tmp, 0, sizeof tmp);
        int idx = 0;
        char obj[800];
        while (p && idx < MAX_INSTALLED_INTEGRATIONS && walk_object(&p, obj, sizeof obj)) {
            integration_meta_t * M = &tmp[idx];
            double d;
            jstr(obj, "id",     M->id,             sizeof M->id);
            jstr(obj, "name",   M->name,           sizeof M->name);
            jstr(obj, "svc",    M->service_id,     sizeof M->service_id);
            jstr(obj, "ttitle", M->tile_title,     sizeof M->tile_title);
            jstr(obj, "tcolor", M->tile_color,     sizeof M->tile_color);
            jstr(obj, "ticon",  M->tile_icon,      sizeof M->tile_icon);
            jstr(obj, "vfield", M->value_field,    sizeof M->value_field);
            jstr(obj, "vunit",  M->value_unit,     sizeof M->value_unit);
            jstr(obj, "sfield", M->subtitle_field, sizeof M->subtitle_field);
            jstr(obj, "sunit",  M->subtitle_unit,  sizeof M->subtitle_unit);
            jstr(obj, "afield", M->alert_field,    sizeof M->alert_field);
            jstr(obj, "lval",   (char *)M->latest_value,    sizeof M->latest_value);
            jstr(obj, "lsub",   (char *)M->latest_subtitle, sizeof M->latest_subtitle);
            jstr(obj, "lalrt",  (char *)M->latest_alert,    sizeof M->latest_alert);
            if (jnum(obj, "lts", &d)) M->latest_epoch = (long)d;
            idx++;
        }
        if (p) tile_slots_set_from_remote(idx, tmp);
    }

    /* ---- packages: delivery banner queue ---- */
    if (!(settings.mqtt_enabled && settings.mqtt_host[0]))
    {
        const char * p = find_array(j, "pkg_banners");
        packages_banner_t tmp[PACKAGES_BANNER_MAX];
        memset(tmp, 0, sizeof tmp);
        int idx = 0;
        char obj[700];
        while (p && idx < PACKAGES_BANNER_MAX && walk_object(&p, obj, sizeof obj)) {
            jstr(obj, "key",   tmp[idx].key,   sizeof tmp[idx].key);
            jstr(obj, "title", tmp[idx].title, sizeof tmp[idx].title);
            jstr(obj, "msg",   tmp[idx].msg,   sizeof tmp[idx].msg);
            jstr(obj, "url",   tmp[idx].url,   sizeof tmp[idx].url);
            idx++;
        }
        if (p) packages_set_banners_from_remote(idx, tmp);
    }

    /* ---- Z-Wave controller device list ---- */
    {
        const char * p = find_array(j, "zwave");
        zwave_dev_t tmp[ZWAVE_DEV_MAX];
        memset(tmp, 0, sizeof tmp);
        int idx = 0;
        char obj[280];
        while (p && idx < ZWAVE_DEV_MAX && walk_object(&p, obj, sizeof obj)) {
            int vv;
            jstr(obj, "uuid", tmp[idx].uuid, sizeof tmp[idx].uuid);
            jstr(obj, "name", tmp[idx].name, sizeof tmp[idx].name);
            jstr(obj, "type", tmp[idx].type, sizeof tmp[idx].type);
            if (jint(obj, "node", &vv)) tmp[idx].node_id  = vv;
            if (jint(obj, "sw",   &vv)) tmp[idx].is_switch = vv;
            if (jint(obj, "st",   &vv)) tmp[idx].state    = vv;
            idx++;
        }
        if (p) zwave_set_devices_from_remote(idx, tmp);
    }

    /* ---- Domoticz devices ----
     * Only for a client without Domoticz of its own. A client that polls
     * Domoticz itself (and switches it directly, with its own login, which
     * may see fewer devices) keeps its own list: both writing it made the
     * list flip between the two every few seconds. */
    if (!(settings.enable_domoticz && settings.domoticz_host[0]))
    {
        const char * p = find_array(j, "dz");
        int idx = 0, v;
        char obj[160];
        while (p && idx < DOMOTICZ_MAX_DEV && walk_object(&p, obj, sizeof obj)) {
            domoticz_dev_t * d = &domoticz_state.dev[idx];
            d->hidden = 0;                       /* the master does not say */
            int vv;
            if (jint(obj, "idx",   &vv)) d->idx   = vv;
            if (jint(obj, "kind",  &vv)) d->kind  = vv;
            jstr(obj, "name", d->name, sizeof d->name);
            if (jint(obj, "on",    &vv)) d->on    = vv;
            if (jint(obj, "level", &vv)) d->level = vv;
            idx++;
        }
        if (p) domoticz_state.count = idx;
        if (jint(j, "dz_connected", &v)) domoticz_state.connected = v;
    }

    /* ---- HomeWizard Energy Sockets on the master (#37) ---- */
    {
        const char * p = find_array(j, "hws");
        if (p) {
            int seen[HW_SOCKET_MAX] = {0};
            char obj[160];
            while (walk_object(&p, obj, sizeof obj)) {
                int i, vv;
                if (!jint(obj, "i", &i) || i < 0 || i >= HW_SOCKET_MAX) continue;
                hw_socket_t * S = &hw_sockets[i];
                jstr(obj, "n", S->remote_name, sizeof S->remote_name);
                if (jint(obj, "c",  &vv)) S->connected = vv;
                if (jint(obj, "on", &vv)) S->on = vv;
                if (jint(obj, "w",  &vv)) S->power_w = (float)vv;
                S->polled = 1;
                S->remote_present = 1;
                seen[i] = 1;
            }
            for (int i = 0; i < HW_SOCKET_MAX; i++) if (!seen[i]) hw_sockets[i].remote_present = 0;
        }
    }

    toon_state.connected = 1;
}

static int g_is_stock_master = 0;
static int g_master_freetoon = 0;     /* answered as FreeToon at least once */

static int parse_json_val(const char * j, const char * key, int def) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char * p = strstr(j, pat);
    if (!p) return def;
    p += strlen(pat);
    while (*p == ' ' || *p == '\"') p++;
    return atoi(p);
}

static int parse_json_float(const char * j, const char * key, float * out) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char * p = strstr(j, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\"') p++;
    if (strncmp(p, "null", 4) == 0 || strncmp(p, "NaN", 3) == 0 || strncmp(p, "nan", 3) == 0) return 0;
    *out = (float)atof(p);
    return 1;
}


static time_t s_client_burner_last_on = 0;
static void client_update_burner(int bi) {
    time_t now = time(NULL);
    /* 0 off, 1 heating, 2 hot water, 3 pre-heating, 4 error — mirrors
     * update_burner_state() in boxtalk.c. */
    if (bi == 1 || bi == 3) {
        s_client_burner_last_on = now;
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
        if (s_client_burner_last_on > 0 && (now - s_client_burner_last_on < 20) &&
            (toon_state.setpoint > toon_state.indoor_temp)) {
            toon_state.burner_on = 1;
        } else {
            toon_state.burner_on = 0;
        }
    }
}

/* A stock master's fields and loggers may give the CH pressure scaled (x10
 * or x100) rather than in bar: a value implausible for bar is scaled back
 * into 0..5. */
static inline void client_set_water_pressure(float v) {
    if (v <= 0.05f) return;
    if (v >= 50.0f) toon_state.water_pressure = v / 100.0f;
    else if (v >= 5.0f) toon_state.water_pressure = v / 10.0f;
    else toon_state.water_pressure = v;
}

static void get_stock_url(char * out, size_t outsz, const char * fmt, ...) {
    char path_buf[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(path_buf, sizeof(path_buf), fmt, args);
    va_end(args);

    char host_buf[64];
    snprintf(host_buf, sizeof(host_buf), "%s", settings.master_host);
    char * colon = strchr(host_buf, ':');
    const char * slash = (path_buf[0] == '/') ? "" : "/";
    if (colon) {
        snprintf(out, outsz, "http://%s%s%s", host_buf, slash, path_buf);
    } else {
        snprintf(out, outsz, "http://%s:80%s%s", host_buf, slash, path_buf);
    }
}

static void poll_stock_master(void) {
    char url[512];
    char buf[4096];
    int fails = 0;
    int power_counter = 4; /* fetch immediately on first tick */
    int rrd_counter = 20;  /* fetch immediately on first tick */

    fprintf(stderr, "[client_link] running in Stock Toon master mode for %s\n", settings.master_host);

    while (settings.client_mode) {
        if (!host_ok(settings.master_host)) {
            toon_state.connected = 0;
            sleep(3);
            continue;
        }

        /* 1. Thermostat Info from happ_thermstat on port 80 */
        get_stock_url(url, sizeof url, "happ_thermstat?action=getThermostatInfo");
        if (http_fetch_to(url, buf, sizeof buf, 2) == 0 && strstr(buf, "\"currentTemp\"")) {
            fails = 0;
            int ct = parse_json_val(buf, "currentTemp", 0);
            if (ct > 0) toon_state.indoor_temp = ct / 100.0f;

            int sp = parse_json_val(buf, "currentSetpoint", 0);
            if (sp > 0) setpoint_report(sp / 100.0f);

            toon_state.program_state = parse_json_val(buf, "programState", toon_state.program_state);
            toon_state.active_state  = parse_json_val(buf, "activeState",  toon_state.active_state);

            int bi = parse_json_val(buf, "burnerInfo", -1);
            if (bi >= 0) {
                client_update_burner(bi);
            }
            int mpt = parse_json_val(buf, "maxPreheatTime", -1);
            if (mpt >= 0) {
                toon_state.max_preheat_time   = mpt;
                toon_state.preheating_enabled = (mpt > 0) ? 1 : 0;
            }
            int nsp = parse_json_val(buf, "nextSetpoint", -1);
            if (nsp >= 0) toon_state.next_setpoint = nsp / 100.0f;
            int nt = parse_json_val(buf, "nextTime", -1);
            if (nt >= 0) toon_state.next_time = nt;
            toon_state.modulation_level = parse_json_val(buf, "currentModulationLevel", toon_state.modulation_level);
            toon_state.ot_comm_error    = parse_json_val(buf, "otCommError", toon_state.ot_comm_error);

            int chsp = parse_json_val(buf, "currentInternalBoilerSetpoint", -1);
            if (chsp >= 0) toon_state.ch_setpoint = (float)chsp;

            float fval = 0.0f;
            if (parse_json_float(buf, "boilerPressure", &fval) || parse_json_float(buf, "chPressure", &fval)) {
                if (fval > 0.05f) client_set_water_pressure(fval);
            }
            if (parse_json_float(buf, "boilerOutTemp", &fval) || parse_json_float(buf, "currentBoilerTemperature", &fval) || parse_json_float(buf, "boilerTemp", &fval)) {
                if (fval > 0.0f) toon_state.boiler_out_temp = (fval > 150.0f) ? fval / 100.0f : fval;
            }
            if (parse_json_float(buf, "boilerInTemp", &fval) || parse_json_float(buf, "currentBoilerReturnTemperature", &fval) || parse_json_float(buf, "boilerRetTemp", &fval)) {
                if (fval > 0.0f) toon_state.boiler_in_temp = (fval > 150.0f) ? fval / 100.0f : fval;
            }

            toon_state.connected = 1;
        } else {
            fails++;
            if (fails >= 3) toon_state.connected = 0;
            if (fails >= 5) {
                fprintf(stderr, "[client_link] stock master %s unreachable (%d fails) — returning to probe\n",
                        settings.master_host, fails);
                break;
            }
        }

        /* If thermostat communication failed, master is down or network is not ready — wait and retry gently */
        if (!toon_state.connected) {
            sleep(10);
            continue;
        }

        /* 2. Electricity consumption from happ_pwrusage every ~12 seconds */
        power_counter++;
        if (power_counter >= 4) {
            power_counter = 0;
            /* Live real-time power from happ_pwrusage GetCurrentUsage on stock master */
            get_stock_url(url, sizeof url, "happ_pwrusage?action=GetCurrentUsage");
            if (http_fetch_to(url, buf, sizeof buf, 2) == 0 && strstr(buf, "\"powerUsage\"")) {
                double pu = 0.0, pp = 0.0;
                const char * p_pu = strstr(buf, "\"powerUsage\"");
                if (p_pu && jnum(p_pu, "value", &pu)) {
                    const char * p_pp = strstr(buf, "\"powerProduction\"");
                    if (p_pp) jnum(p_pp, "value", &pp);
                    energy_master_power((float)(pu - pp));
                }
            } else {
                /* Fallback to hcb_rrd elec_flow */
                double pwd;
                if (hist_last("elec_flow", "5min", &pwd, NULL, HIST_QUICK) == 0 && !isnan(pwd)) {
                    energy_master_power((float)pwd);
                }
            }
        }

        /* 3. Gas, Pressure & Boiler Temps from hcb_rrd every ~60 seconds (or ~15s while missing) */
        rrd_counter++;
        int boiler_missing = (toon_state.boiler_out_temp <= 0.0f || toon_state.boiler_in_temp <= 0.0f);
        if (rrd_counter >= (boiler_missing ? 5 : 20)) {
            rrd_counter = 0;
            time_t now_ts = time(NULL);
            struct tm ltm;
            localtime_r(&now_ts, &ltm);
            ltm.tm_hour = 0; ltm.tm_min = 0; ltm.tm_sec = 0;
            time_t midnight = mktime(&ltm);
            /* the master's hourly counters (hist.h): dm3 -> m3, Wh -> kWh */
            double d, tot;
            if (hist_delta("gas_quantity", "5yrhours", (long)midnight, (long)now_ts, &d, &tot, HIST_QUICK) > 0) {
                energy_master_gas(tot / 1000.0, d / 1000.0);
            }

            /* Electricity day total */
            float e_tot = 0.0f;
            int have_e = 0;
            if (hist_delta("elec_quantity_nt", "5yrhours", (long)midnight, (long)now_ts, &d, NULL, HIST_QUICK) > 0)
                { e_tot += (float)(d / 1000.0); have_e = 1; }
            if (hist_delta("elec_quantity_lt", "5yrhours", (long)midnight, (long)now_ts, &d, NULL, HIST_QUICK) > 0)
                { e_tot += (float)(d / 1000.0); have_e = 1; }
            if (have_e) energy_master_today(e_tot, -1);

            /* Water pressure from hcb_rrd */
            static const struct {
                const char * name;
                const char * rra;
            } press_sources[] = {
                { "thermstat_boilerChPressure", "30days" },
                { "ch_pressure",                "5min" },
                { "boiler_pressure",            "5min" },
                { "water_pressure",             "5min" },
                { "pressure",                   "5min" }
            };
            static int press_idx = 0;
            int n_press = (int)(sizeof(press_sources) / sizeof(press_sources[0]));
            double bpd;
            int prc = hist_last(press_sources[press_idx].name, press_sources[press_idx].rra, &bpd, NULL, HIST_QUICK);
            if (prc == 0 || prc == HIST_ENOSERIES) {
                float bp = (float)bpd;
                if (prc == 0 && !isnan(bpd) && bp > 0.05f) {
                    client_set_water_pressure(bp);
                } else {
                    press_idx = (press_idx + 1) % n_press;
                }
            }

            /* Boiler outgoing (flow) temperature from hcb_rrd */
            static const struct { const char * name; const char * rra; } flow_sources[] = {
                { "thermstat_boilerTemp", "30days" },
                { "thermstat_boilerTemp", "5min" },
                { "ch_temp",              "5min" },
                { "boiler_temp",          "5min" },
                { "ch_flow_temp",         "5min" },
                { "boiler_out_temp",      "5min" }
            };
            static int flow_idx = 0;
            int n_flow = (int)(sizeof(flow_sources) / sizeof(flow_sources[0]));
            double tfd;
            int frc = hist_last(flow_sources[flow_idx].name, flow_sources[flow_idx].rra, &tfd, NULL, HIST_QUICK);
            if (frc == 0 || frc == HIST_ENOSERIES) {
                float tf = (float)tfd;
                if (frc == 0 && !isnan(tfd) && tf > 0.0f) {
                    toon_state.boiler_out_temp = (tf > 150.0f) ? tf / 100.0f : tf;
                } else {
                    flow_idx = (flow_idx + 1) % n_flow;
                }
            }

            /* Boiler incoming (return) temperature from hcb_rrd */
            static const struct { const char * name; const char * rra; } ret_sources[] = {
                { "thermstat_boilerRetTemp", "30days" },
                { "thermstat_boilerRetTemp", "5min" },
                { "ch_return_temp",          "5min" },
                { "boiler_return_temp",      "5min" },
                { "boiler_in_temp",          "5min" }
            };
            static int ret_idx = 0;
            int n_ret = (int)(sizeof(ret_sources) / sizeof(ret_sources[0]));
            double trd;
            int rrc2 = hist_last(ret_sources[ret_idx].name, ret_sources[ret_idx].rra, &trd, NULL, HIST_QUICK);
            if (rrc2 == 0 || rrc2 == HIST_ENOSERIES) {
                float tr = (float)trd;
                if (rrc2 == 0 && !isnan(trd) && tr > 0.0f) {
                    toon_state.boiler_in_temp = (tr > 150.0f) ? tr / 100.0f : tr;
                } else {
                    ret_idx = (ret_idx + 1) % n_ret;
                }
            }
        }

        sleep(3);
    }
}

static void * reader_thread(void * arg) {
    (void)arg;
    char url[160], cmd[320], line[8192], probe_buf[2048];
    sleep(8);                            /* initial settling delay for WiFi at boot */
    for (;;) {
        if (!host_ok(settings.master_host)) {
            toon_state.connected = 0;
            sleep(10);
            continue;
        }

        /* Probe master: check if FreeToon PWA port 10081 is open */
        snprintf(url, sizeof url, "http://%s:%d/api/state", settings.master_host, MASTER_PORT);
        if (master_get(url, probe_buf, sizeof probe_buf) == 0 && strstr(probe_buf, "indoor_temp")) {
            g_is_stock_master = 0;
            g_master_freetoon = 1;
            fprintf(stderr, "[client_link] connected to FreeToon master %s\n", settings.master_host);
            snprintf(url, sizeof url, "http://%s:%d/api/state/stream",
                     settings.master_host, MASTER_PORT);
            /* With the session cookie; when it expires the master redirects,
               the stream ends, and the probe above signs in again.
               The master sends something every 10 s: 40 s of nothing is a
               line that died without a word (Wi-Fi away). Without the speed
               limit curl waited up to ten minutes, with old values on the
               screen all that time. */
            snprintf(cmd, sizeof cmd,
                     "curl -s -N --connect-timeout 8 --speed-limit 1 --speed-time 40 -b %s -A freetoon-client '%s' 2>/dev/null",
                     master_jar(), url);
            FILE * f = popen(cmd, "r");
            if (!f) { toon_state.connected = 0; sleep(5); continue; }
            /* A frame is one "data:" line with the whole state; it grew past
             * the 8 KB of `line` (14 KB seen: HA, Domoticz, Z-Wave), and
             * then everything after 8 KB was lost - the Z-Wave, Domoticz and
             * socket lists at the end. So a line is gathered in pieces into a
             * buffer that grows (up to SSE_LINE_MAX; a longer one is
             * dropped). */
            static char * sse = NULL;
            static size_t sse_cap = 0;
            size_t sse_len = 0;
            int sse_drop = 0;
            while (fgets(line, sizeof line, f)) {
                size_t n = strlen(line);
                if (!sse_drop) {
                    if (sse_len + n + 1 > sse_cap) {
                        size_t want = sse_cap ? sse_cap : 16384;
                        while (want < sse_len + n + 1) want *= 2;
                        char * nb = want <= SSE_LINE_MAX ? realloc(sse, want) : NULL;
                        if (nb) { sse = nb; sse_cap = want; }
                        else    { sse_drop = 1; }
                    }
                    if (!sse_drop) { memcpy(sse + sse_len, line, n + 1); sse_len += n; }
                }
                if (n == 0 || line[n - 1] != '\n') continue;     /* the line goes on */
                if (!sse_drop && strncmp(sse, "data:", 5) == 0) {
                    char * j = sse + 5;
                    while (*j == ' ') j++;
                    if (*j == '{') client_link_apply_state(j);
                } else if (sse_drop) {
                    fprintf(stderr, "[client_link] state frame over %d KB dropped\n", SSE_LINE_MAX / 1024);
                }
                sse_len = 0;
                sse_drop = 0;
            }
            pclose(f);
            fprintf(stderr, "[client_link] the line to the master ended: connecting again\n");
            toon_state.connected = 0;
            sleep(5);
            continue;
        }

        /* Check if master is a stock Toon with happ_thermstat on port 80 */
        get_stock_url(url, sizeof url, "happ_thermstat?action=getThermostatInfo");
        if (http_fetch_to(url, probe_buf, sizeof probe_buf, 2) == 0 && strstr(probe_buf, "currentTemp")) {
            g_is_stock_master = 1;
            g_master_freetoon = 0;
            poll_stock_master();
            sleep(5);
            continue;
        }

        toon_state.connected = 0;
        sleep(10);
    }
    return NULL;
}

/* POST once; returns the HTTP status (0 = no answer). */
static int post_json_once(const char * path, const char * qjson) {
    char cmd[1024];
    snprintf(cmd, sizeof cmd,
        "curl -s -m 6 -o /dev/null -w '%%{http_code}' -b %s -X POST "
        "-H 'Content-Type: application/json' --data %s 'http://%s:%d%s' 2>/dev/null",
        master_jar(), qjson, settings.master_host, MASTER_PORT, path);
    FILE * f = popen(cmd, "r");
    if (!f) return 0;
    char out[16] = "";
    if (!fgets(out, sizeof out, f)) out[0] = 0;
    pclose(f);
    return atoi(out);
}

static int post_json(const char * path, const char * json) {
    if (!host_ok(settings.master_host)) return -1;
    char qjson[600];
    if (!sh_quote(qjson, sizeof qjson, json)) return -1;
    int code = post_json_once(path, qjson);
    /* 302 = the master wants its web login (no or expired session). */
    if (code == 302 && master_login() == 0) code = post_json_once(path, qjson);
    return (code >= 200 && code < 300) ? 0 : -1;
}

int client_link_setpoint(float temp) {
    if (g_is_stock_master) {
        int centi = (int)(temp * 100.0f + 0.5f);
        char url[512], buf[256];
        get_stock_url(url, sizeof url, "happ_thermstat?action=roomSetpoint&Setpoint=%d", centi);
        int rc = http_fetch_to(url, buf, sizeof buf, 3);
        return rc;                           /* boxtalk_set_setpoint shows it */
    }
    char b[48];
    snprintf(b, sizeof b, "{\"value\":\"%.2f\"}", (double)temp);
    return post_json("/api/setpoint", b);
}

int client_link_program(int state) {
    if (g_is_stock_master) {
        char url[512], buf[256];
        int rc;
        if (state < 0) {
            /* Manual hold */
            int ts = (toon_state.active_state >= 0 && toon_state.active_state <= 3) ? toon_state.active_state : 1;
            get_stock_url(url, sizeof url, "happ_thermstat?action=changeSchemeState&state=0&temperatureState=%d", ts);
            rc = http_fetch_to(url, buf, sizeof buf, 3);
            if (rc == 0) {
                toon_state.program_state = 0;
                toon_state.active_state  = -1;
            }
            return rc;
        }
        /* Presets 0..3: 0=Comfort 1=Home 2=Sleep 3=Away */
        int mode;
        if (toon_state.program_state == 8) mode = 2;       /* LOCKEDBASE -> TEMPOVERRIDE */
        else if (toon_state.program_state == 0) mode = 0;  /* MANUAL -> MANUAL */
        else if (toon_state.active_state == state) mode = 8;/* tap same -> LOCKEDBASE */
        else mode = 2;                                     /* TEMPOVERRIDE */

        get_stock_url(url, sizeof url, "happ_thermstat?action=changeSchemeState&state=%d&temperatureState=%d", mode, state);
        rc = http_fetch_to(url, buf, sizeof buf, 3);
        if (rc == 0) {
            toon_state.active_state  = state;
            toon_state.program_state = mode;
        }
        return rc;
    }
    char b[32];
    snprintf(b, sizeof b, "{\"state\":%d}", state);
    return post_json("/api/program", b);
}

/* Heating settings on a FreeToon master (/api/heating, 1.0.30+): the room
 * temperature correction, pre-heating and the Verwarmingsinstallatie. A
 * stock master has no such interface (happ_thermstat's HTTP has no handler
 * for them, only BoxTalk inside the Toon). */
int client_link_master_is_freetoon(void) { return !g_is_stock_master; }
int client_link_heating_set(const char * json) {
    if (g_is_stock_master || !json) return -1;
    int rc = post_json("/api/heating", json);
    fprintf(stderr, "[client_link] heating %s via the master rc=%d\n", json, rc);
    return rc;
}

/* Hold a preset until changed (LOCKEDBASE) on the master, in one command. */
int client_link_hold_preset(int preset) {
    if (preset < 0 || preset > 3) return -1;
    if (g_is_stock_master) {
        char url[512], buf[256];
        get_stock_url(url, sizeof url, "happ_thermstat?action=changeSchemeState&state=8&temperatureState=%d", preset);
        return http_fetch_to(url, buf, sizeof buf, 3);
    }
    char b[32];
    snprintf(b, sizeof b, "{\"hold\":%d}", preset);
    if (post_json("/api/program", b) == 0) return 0;
    /* A master older than 1.0.30 answers 400 to "hold": then straight to its
     * happ_thermstat, as boxtalk_set_state_value does for a client. */
    if (!host_ok(settings.master_host)) return -1;
    char url[256], buf[256];
    snprintf(url, sizeof url,
             "http://%s:10080/happ_thermstat?action=changeSchemeState&state=8&temperatureState=%d",
             settings.master_host, preset);
    int rc = http_fetch_to(url, buf, sizeof buf, 3);
    fprintf(stderr, "[client_link] hold preset %d via the master's happ_thermstat rc=%d\n", preset, rc);
    return rc;
}

int client_link_manual_preset(int preset) {
    if (preset < 0 || preset > 3) return -1;
    if (g_is_stock_master) {
        char url[512], buf[256];
        get_stock_url(url, sizeof url, "happ_thermstat?action=changeSchemeState&state=0&temperatureState=%d", preset);
        int rc = http_fetch_to(url, buf, sizeof buf, 3);
        if (rc == 0) {
            toon_state.program_state = 0;
            toon_state.active_state  = preset;
        }
        return rc;
    }
    /* {"preset":n}: on a master in manual mode, manual at that preset's
     * temperature. ({"mode":0,"state":n} was sent before, but the master
     * ignores "mode" and runs the preset-tap logic, which turns the
     * programme on from manual.) */
    char b[32];
    snprintf(b, sizeof b, "{\"preset\":%d}", preset);
    return post_json("/api/program", b);
}

int client_link_resume_schedule(void) {
    if (g_is_stock_master) {
        char url[512], buf[256];
        int now_state = toon_state.active_state >= 0 ? toon_state.active_state : 1;
        get_stock_url(url, sizeof url, "happ_thermstat?action=changeSchemeState&state=1&temperatureState=%d", now_state);
        int rc = http_fetch_to(url, buf, sizeof buf, 3);
        if (rc == 0) toon_state.program_state = 1;
        return rc;
    }
    /* {"resume":1}: handle_program's own "back to the weekly programme". It
     * used to send {"state":-2}, which the master reads as a negative state
     * = Manual, so "Programma" on a client put the master in manual mode. */
    return post_json("/api/program", "{\"resume\":1}");
}

/* HomeWizard Energy Socket on the master (#37). post_json blocks on curl, and
 * this is called from the Devices screen (UI thread) — so off-thread. */
typedef struct { int i, on; } sock_req_t;
static void * socket_set_thread(void * arg) {
    sock_req_t r = *(sock_req_t *)arg;
    free(arg);
    char b[48];
    snprintf(b, sizeof b, "{\"i\":%d,\"on\":%d}", r.i, r.on ? 1 : 0);
    if (post_json("/api/hw/socket", b) != 0)
        fprintf(stderr, "[client] socket %d switch via master failed\n", r.i);
    return NULL;
}
int client_link_socket_set(int i, int on) {
    sock_req_t * r = malloc(sizeof *r);
    if (!r) return -1;
    r->i = i; r->on = on;
    pthread_t t;
    if (pthread_create(&t, NULL, socket_set_thread, r) != 0) { free(r); return -1; }
    pthread_detach(t);
    return 0;
}

int client_link_start(void) {
    if (!settings.client_mode) return 0;
    toon_state.connected = 0;
    pthread_t t;
    if (pthread_create(&t, NULL, reader_thread, NULL) != 0) {
        fprintf(stderr, "[client_link] thread create failed\n");
        return -1;
    }
    pthread_detach(t);
    fprintf(stderr, "[client_link] slave mode → master %s\n", settings.master_host);
    return 0;
}

/* A Z-Wave switch of the master (#118 follow-up): the master switches it on
 * its own controller. Off-thread like the socket above. The uuid comes from
 * the master's own list; only hex digits and '-' are passed on. */
typedef struct { char uuid[40]; int on; } zw_req_t;
static void * zwave_set_thread(void * arg) {
    zw_req_t r = *(zw_req_t *)arg;
    free(arg);
    char b[96];
    snprintf(b, sizeof b, "{\"uuid\":\"%s\",\"on\":%d}", r.uuid, r.on ? 1 : 0);
    if (post_json("/api/zwave/switch", b) != 0)
        fprintf(stderr, "[client] Z-Wave %s switch via master failed\n", r.uuid);
    return NULL;
}
int client_link_zwave_set(const char * uuid, int on) {
    if (!uuid || !uuid[0] || strlen(uuid) >= 40) return -1;
    for (const char * c = uuid; *c; c++)
        if (!((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f') || (*c >= 'A' && *c <= 'F') || *c == '-'))
            return -1;
    zw_req_t * r = malloc(sizeof *r);
    if (!r) return -1;
    snprintf(r->uuid, sizeof r->uuid, "%s", uuid);
    r->on = on;
    pthread_t t;
    if (pthread_create(&t, NULL, zwave_set_thread, r) != 0) { free(r); return -1; }
    pthread_detach(t);
    return 0;
}

/* ==== Client mode without Eneco software (#121 step 9) ====
 * What a client used to do on its master's Eneco interfaces (happ_thermstat
 * on :10080 for the preset temperatures, hcb_config on :80 / :10080 and
 * BoxTalk on :1337 for the weekly program) goes to a FreeToon master's own
 * API on :10081, so it also works with a master on ReToon (which has none of
 * those). A stock Toon master (Eneco's own UI) keeps the old route: the
 * callers fall back to it when these return -1 and
 * client_link_master_known_freetoon() is 0. */

/* 1 once the master answered as FreeToon (its /api/state), 0 while unknown
 * or when it is a stock Toon. client_link_master_is_freetoon() stays "not a
 * stock master" for the heating settings. */
int client_link_master_known_freetoon(void) { return g_master_freetoon && !g_is_stock_master; }

/* POST a body of any size (the weekly program is several KB, too long for
 * a command line): curl reads it from stdin, the HTTP status goes to a
 * file. Returns the status, 0 = no answer. */
static int post_body_once(const char * path, const char * body) {
    static volatile int seq;
    char codef[96], cmd[400];
    snprintf(codef, sizeof codef, "%s/ft_client_post.%d.%d", cl_tmpdir(), (int)getpid(),
             __sync_fetch_and_add(&seq, 1));
    snprintf(cmd, sizeof cmd,
        "curl -s -m 8 -o /dev/null -w '%%{http_code}' -b %s -X POST "
        "-H 'Content-Type: application/json' --data-binary @- 'http://%s:%d%s' > %s 2>/dev/null",
        master_jar(), settings.master_host, MASTER_PORT, path, codef);
    FILE * f = popen(cmd, "w");
    if (!f) return 0;
    fputs(body, f);
    pclose(f);
    int code = 0;
    FILE * c = fopen(codef, "r");
    if (c) { if (fscanf(c, "%d", &code) != 1) code = 0; fclose(c); }
    unlink(codef);
    return code;
}

/* POST to the FreeToon master; signs in once on a redirect. The HTTP status
 * (0 = no answer). */
static int post_body(const char * path, const char * body) {
    if (!host_ok(settings.master_host) || g_is_stock_master) return 0;
    int code = post_body_once(path, body);
    if (code == 302 && master_login() == 0) code = post_body_once(path, body);
    return code;
}

static int master_api_get(const char * path, char * buf, size_t sz) {
    if (!host_ok(settings.master_host) || g_is_stock_master) return -1;
    char url[200];
    snprintf(url, sizeof url, "http://%s:%d%s", settings.master_host, MASTER_PORT, path);
    return master_get(url, buf, sz);
}

/* Preset temperatures (Comfort / Home / Sleep / Away) on the master:
 * GET /api/presets -> {"presets":[2000,1900,1500,1200]} (centi-degrees,
 * -1 = unknown). 0 = all four read. */
int client_link_presets_get(int centi[4]) {
    char buf[512];
    if (master_api_get("/api/presets", buf, sizeof buf) != 0) return -1;
    const char * p = find_array(buf, "presets");
    if (!p) return -1;               /* a master from before this API: 404 "no" */
    for (int i = 0; i < 4; i++) {
        char * e;
        long v = strtol(p, &e, 10);
        if (e == p) return -1;
        centi[i] = (int)v;
        p = e;
        while (*p == ',' || *p == ' ') p++;
    }
    return 0;
}

/* POST /api/presets {"state":n,"centi":v}. 0 = the master took it. */
int client_link_preset_set(int state, int centi) {
    if (g_is_stock_master) return -1;        /* its happ_thermstat (boxtalk.c) */
    char b[64];
    snprintf(b, sizeof b, "{\"state\":%d,\"centi\":%d}", state, centi);
    int code = post_body("/api/presets", b);
    fprintf(stderr, "[client_link] preset %d = %d via the master: HTTP %d\n", state, centi, code);
    return (code >= 200 && code < 300) ? 0 : -1;
}

/* The master's weekly program (GET /api/schedule) into schedule_entries.
 * Returns the number of entries, or -1. */
int client_link_schedule_load(void) {
    static char buf[16384];
    if (master_api_get("/api/schedule", buf, sizeof buf) != 0) return -1;
    const char * p = find_array(buf, "entries");
    if (!p) return -1;
    schedule_entry_t tmp[SCHEDULE_MAX];
    int n = 0;
    char obj[200];
    while (n < SCHEDULE_MAX && walk_object(&p, obj, sizeof obj)) {
        schedule_entry_t * e = &tmp[n];
        memset(e, 0, sizeof *e);
        if (!jint(obj, "state", &e->target_state) || !jint(obj, "start_day", &e->start_day) ||
            !jint(obj, "start_hour", &e->start_hour) || !jint(obj, "start_min", &e->start_min))
            continue;
        jint(obj, "end_day", &e->end_day);
        jint(obj, "end_hour", &e->end_hour);
        jint(obj, "end_min", &e->end_min);
        n++;
    }
    if (n == 0) return -1;           /* the master always has a program */
    schedule_set_all(tmp, n);        /* only a real change moves the open screen (#125) */
    return n;
}

/* schedule_entries to the master (POST /api/schedule, which replaces its
 * whole program and saves it in its own thermostat). 0 = saved. */
int client_link_schedule_save(void) {
    if (g_is_stock_master) return -1;        /* its hcb_config (schedule.c) */
    static char body[SCHEDULE_MAX * 120 + 32];
    size_t o = (size_t)snprintf(body, sizeof body, "{\"entries\":[");
    for (int i = 0; i < schedule_count && i < SCHEDULE_MAX; i++) {
        const schedule_entry_t * e = &schedule_entries[i];
        o += (size_t)snprintf(body + o, sizeof body - o,
            "%s{\"state\":%d,\"start_day\":%d,\"start_hour\":%d,\"start_min\":%d,"
            "\"end_day\":%d,\"end_hour\":%d,\"end_min\":%d}",
            i ? "," : "", e->target_state, e->start_day, e->start_hour, e->start_min,
            e->end_day, e->end_hour, e->end_min);
        if (o >= sizeof body) return -1;
    }
    snprintf(body + o, sizeof body - o, "]}");
    int code = post_body("/api/schedule", body);
    fprintf(stderr, "[client_link] weekly program (%d entries) to the master: HTTP %d\n",
            schedule_count, code);
    if (code >= 200 && code < 300) return 0;
    /* A FreeToon master older than this route (1.0.32 and before) answers
     * 404: it still runs the stock thermostat, so schedule.c may take the
     * old hcb_config route. Any other failure stays a failure. */
    if (code == 404 || code == 405) return -2;
    return -1;
}

/* Delete one of the master's messages (the Inbox on a client shows the
 * master's list): POST /api/inbox/delete, off the UI thread. */
typedef struct { char uuid[64], type[48], sub[48]; } inbox_del_t;
static int json_safe(const char * s) {
    for (; *s; s++) if (*s == '"' || *s == '\\' || (unsigned char)*s < 0x20) return 0;
    return 1;
}
static void * inbox_delete_thread(void * arg) {
    inbox_del_t r = *(inbox_del_t *)arg;
    free(arg);
    char b[220];
    snprintf(b, sizeof b, "{\"uuid\":\"%s\",\"type\":\"%s\",\"sub\":\"%s\"}", r.uuid, r.type, r.sub);
    int code = post_body("/api/inbox/delete", b);
    fprintf(stderr, "[client_link] message %s deleted on the master: HTTP %d\n", r.uuid, code);
    return NULL;
}
int client_link_inbox_delete(const char * uuid, const char * type, const char * sub) {
    if (!uuid || !uuid[0] || strlen(uuid) >= 64 || !json_safe(uuid)) return -1;
    if (!type) type = "";
    if (!sub) sub = "";
    if (strlen(type) >= 48 || strlen(sub) >= 48 || !json_safe(type) || !json_safe(sub)) return -1;
    if (g_is_stock_master) return -1;    /* a stock master has no such interface */
    inbox_del_t * r = malloc(sizeof *r);
    if (!r) return -1;
    snprintf(r->uuid, sizeof r->uuid, "%s", uuid);
    snprintf(r->type, sizeof r->type, "%s", type);
    snprintf(r->sub, sizeof r->sub, "%s", sub);
    pthread_t t;
    if (pthread_create(&t, NULL, inbox_delete_thread, r) != 0) { free(r); return -1; }
    pthread_detach(t);
    return 0;
}

/* The master's smart plugs for the Stats screen (GET /api/plugs): Z-Wave
 * plugs and HomeWizard sockets with their history logger, name and live
 * watts. Read again at most every 5 s (the Stats screen asks on every
 * redraw of a plug). Returns the count, 0 with a stock or older master. */
int client_link_plugs(plug_t * out, int max) {
    static plug_t cache[PLUG_MAX];
    static int cn;
    static time_t at;
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu);
    time_t now = time(NULL);
    if (!at || now - at >= 5) {
        static char buf[PLUG_MAX * 600 + 64];
        int n = 0;
        const char * p = NULL;
        if (master_api_get("/api/plugs", buf, sizeof buf) == 0) p = find_array(buf, "plugs");
        char obj[700];
        while (p && n < PLUG_MAX && walk_object(&p, obj, sizeof obj)) {
            plug_t * pl = &cache[n];
            memset(pl, 0, sizeof *pl);
            double w;
            if (!jstr(obj, "logger", pl->logger, sizeof pl->logger) || !pl->logger[0]) continue;
            jstr(obj, "q", pl->logger_q, sizeof pl->logger_q);
            jstr(obj, "dev", pl->dev_uuid, sizeof pl->dev_uuid);
            jstr(obj, "name", pl->name, sizeof pl->name);
            if (!jint(obj, "hw", &pl->hw_slot)) pl->hw_slot = -1;
            jint(obj, "hp", &pl->have_power);
            if (jnum(obj, "w", &w)) pl->power_w = (float)w;
            n++;
        }
        cn = p ? n : 0;
        /* A failed read waits its 5 s too: with an unreachable or older
         * master every redraw used to block on a new request. */
        at = now;
    }
    int n = cn < max ? cn : max;
    memcpy(out, cache, (size_t)n * sizeof *out);
    pthread_mutex_unlock(&mu);
    return n;
}
